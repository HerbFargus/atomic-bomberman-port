// bmport -- the per-function switch (port.h): installing each rewrite in its mode, and the shadow check.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "osreplay.h"
#include "net_lib.h"
#include <stdio.h>
#include <string.h>
#include <mmsystem.h>

static PortFn* g_fns;
void port_register(PortFn* f) { f->next = g_fns; g_fns = f; }

// ---- naming addresses for reports ------------------------------------------------------------------
struct NamedGlobal { uint32_t addr; const char* name; };
static const NamedGlobal k_globals[] = {
#include "game_globals.inc"
};
static void name_of(uint32_t a, char* out, size_t n) {
    const NamedGlobal* best = 0;
    for (const NamedGlobal& g : k_globals) if (g.addr <= a) best = &g; else break;
    if (best && a - best->addr < 0x10000) _snprintf(out, n, "%s+0x%x (0x%x)", best->name, a - best->addr, a);
    else _snprintf(out, n, "0x%x", a);
    out[n - 1] = 0;
}

// ---- the shadow check -------------------------------------------------------------------------------
static const uint32_t k_static_lo = 0x458000, k_static_hi = 0x4a6200;   // DGROUP's data and .bss
static const uint32_t k_static_n = k_static_hi - k_static_lo;
static uint8_t* g_before;              // the static data before the call
static uint8_t* g_after;               // after the original
static int g_depth;
static PortFn* volatile g_current;            // the function a shadow check is running, for crash reports
static const int k_max_regions = 4096;    // (the game reaches 256+ mini heaps in a long session)
static const uint32_t k_region_pool = 96u << 20;     // bytes of footprint a shadow check can save
                                                     // (the whole heap: ~20 MB in a match)

// The two reliable ones (powers, disease) also leave it in their resend copies (heap): those bytes take the
// original's value before the footprint comparison.
static void resend_garbage_sync(PortRegion* regions, uint8_t** region_after, int nr) {
    const uint32_t tab = *(const uint32_t*)0x460014;
    if (!tab) return;
    auto sync = [&](uint32_t a) {
        for (int i = 0; i < nr; i++) {
            const uint32_t p = (uint32_t)regions[i].p;
            if (p && a >= p && a < p + regions[i].n) { *(uint8_t*)a = region_after[i][a - p]; return; }
        }
    };
    for (uint32_t k = 0; k < NET_RESENDS; k++) {
        const uint32_t copy = *(const uint32_t*)(tab + NET_RESEND_REC * k);
        if (!copy) continue;
        const int type = *(const int16_t*)(copy + 0xa), n = *(const int16_t*)(copy + 6);
        if (type == NET_MSG_PLAYER_POWERS && n > 0x11) sync(copy + 0xc + 0x11);
        if (type == NET_MSG_PLAYER_DISEASE && n > 0x15) { sync(copy + 0xc + 0x14); sync(copy + 0xc + 0x15); }
    }
}

// (for net.cpp, which can't take net_lib.h's names)
bool net_packet_defined(const uint8_t* pkt, int len, int off) { return net_packet_byte_defined(pkt, len, off); }

// Five network messages are only partly filled; the rest is the original's stack (net_lib.h). Those bytes of the
// packet being built (as the original left it) don't count.
static bool packet_garbage(uint32_t addr) {
    const uint32_t pkt = 0x45eff4, cap = 0x258;
    if (addr < pkt || addr >= pkt + cap) return false;
    const int32_t len = *(const int32_t*)(g_after + (0x460010 - k_static_lo)) + NET_PACKET_HEADER;
    if (len <= 0 || len > (int32_t)cap) return false;
    return !net_packet_byte_defined(g_after + (pkt - k_static_lo), len, (int)(addr - pkt)) && (int)(addr - pkt) < len;
}

static uint32_t call_original(PortFn* f, const WatcomArgs& a) {
    if (f->flags & PORT_CDECL) return cdecl_call((uint32_t)f->trampoline, k_cdecl_words, a.stack);
    if (f->pops)
        return watcall_stack((uint32_t)f->trampoline, f->pops / 4, a.stack, a.eax, a.edx, a.ebx, a.ecx);
    return watcall((uint32_t)f->trampoline, a.eax, a.edx, a.ebx, a.ecx);
}

static void report(PortFn* f, const char* what) {
    f->mismatches++;
    if (f->mismatches <= 5)
        logf("port: %s DIFFERS from the original (call %llu): %s", f->name, f->calls, what);
    else if (f->mismatches == 6)
        logf("port: %s: more differences; the count is in the summary at exit", f->name);
}

// Shadow checks save and restore the game's static data, so they run only on the game's main thread,
// and the one other thread that runs game code -- the sound streaming timer (timeSetEvent, 10 ms) --
// is held off while a check runs: its callback is wrapped to take the same lock.
static CRITICAL_SECTION g_game_lock;
static DWORD g_main_thread;

typedef MMRESULT(WINAPI* timeSetEvent_t)(UINT, UINT, LPTIMECALLBACK, DWORD_PTR, UINT);
static timeSetEvent_t real_timeSetEvent;
struct TimerHop { LPTIMECALLBACK cb; DWORD_PTR user; };
static void CALLBACK locked_timer(UINT id, UINT msg, DWORD_PTR user, DWORD_PTR d1, DWORD_PTR d2) {
    TimerHop* h = (TimerHop*)user;
    EnterCriticalSection(&g_game_lock);
    h->cb(id, msg, h->user, d1, d2);
    LeaveCriticalSection(&g_game_lock);
}
static MMRESULT WINAPI my_timeSetEvent(UINT delay, UINT res, LPTIMECALLBACK cb, DWORD_PTR user, UINT flags) {
    TimerHop* h = new TimerHop{cb, user};       // a few per run (one per stream): not freed
    return real_timeSetEvent(delay, res, locked_timer, (DWORD_PTR)h, flags);
}

extern "C" uint32_t __cdecl port_shadow_entry(const WatcomArgs& a, PortFn* f) {
    f->calls++;
    if (g_depth || GetCurrentThreadId() != g_main_thread || (f->every > 1 && f->calls % f->every))
        return call_original(f, a);
    EnterCriticalSection(&g_game_lock);
    g_depth++;
    g_current = f;
    f->checked++;

    // the footprint: the function's own, and the random generator's state (the runtime keeps it in
    // thread data, outside the static data)
    static PortRegion regions[k_max_regions + 1];      // (static: checks don't nest)
    int nr = f->footprint ? f->footprint(a, regions, k_max_regions) : 0;
    if (nr >= k_max_regions) {
        static bool told;
        if (!told) { told = true; logf("port: %s: a footprint of %d+ regions: the rest are neither restored nor compared", f->name, nr); }
    }
    // (before the runtime has set up the thread data it's an offset from a null pointer)
    uint32_t rs = watcall(game::__get_rand_state_addr);
    regions[nr].p = rs >= 0x10000 ? (void*)rs : 0;
    regions[nr].n = regions[nr].p ? 4 : 0;
    nr++;
    // whole regions: a partial copy would hand the rewrite a half-restored input (qsort sorting an array
    // the original already half sorted). Checks don't nest (g_depth), so two static pools do.
    static uint8_t* pool_before = (uint8_t*)VirtualAlloc(0, k_region_pool, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    static uint8_t* pool_after = (uint8_t*)VirtualAlloc(0, k_region_pool, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    static uint8_t* region_before[k_max_regions + 1];
    static uint8_t* region_after[k_max_regions + 1];
    uint32_t used = 0;
    for (int i = 0; i < nr; i++) {
        if (!regions[i].p) regions[i].n = 0;
        if (regions[i].n > k_region_pool - used) {
            logf("port: %s: a %u-byte footprint region is too big to check whole; cut short", f->name, regions[i].n);
            regions[i].n = k_region_pool - used;
        }
        if (!regions[i].n) { region_before[i] = region_after[i] = pool_before; continue; }
        region_before[i] = pool_before + used;
        region_after[i] = pool_after + used;
        used += regions[i].n;
        if (regions[i].p) memcpy(region_before[i], regions[i].p, regions[i].n);
    }
    static uint32_t most;
    if (used > most + (1u << 20)) { most = used; logf("port: shadow footprints reach %u KB (%s)", used >> 10, f->name); }
    memcpy(g_before, (void*)k_static_lo, k_static_n);

    os_replay_original();
    uint32_t r_orig = call_original(f, a);
    memcpy(g_after, (void*)k_static_lo, k_static_n);
    for (int i = 0; i < nr; i++) if (regions[i].p) memcpy(region_after[i], regions[i].p, regions[i].n);

    memcpy((void*)k_static_lo, g_before, k_static_n);
    for (int i = 0; i < nr; i++) if (regions[i].p) memcpy(regions[i].p, region_before[i], regions[i].n);

    os_replay_rewrite();
    uint32_t r_new = f->impl(a);

    char msg[256], where[96];
    if (os_replay_compare(msg, sizeof msg)) report(f, msg);
    if (!strncmp(f->name, "net1_", 5)) resend_garbage_sync(regions, region_after, nr);
    if (!(f->flags & PORT_VOID) && r_new != r_orig) {
        _snprintf(msg, sizeof msg, "returned 0x%x, the original 0x%x", r_new, r_orig);
        report(f, msg);
    }
    const uint8_t* now = (const uint8_t*)k_static_lo;
    if (memcmp(now, g_after, k_static_n)) {
        uint32_t first = 0, count = 0;
        for (uint32_t i = 0; i < k_static_n; i++)
            if (now[i] != g_after[i] && !packet_garbage(k_static_lo + i)) { if (!count) first = i; count++; }
        if (count) {
            name_of(k_static_lo + first, where, sizeof where);
            _snprintf(msg, sizeof msg, "%u static byte(s) differ, the first at %s: 0x%02x, the original 0x%02x",
                      count, where, now[first], g_after[first]);
            report(f, msg);
        }
    }
    for (int i = 0; i < nr; i++) {
        if (!regions[i].p || !memcmp(regions[i].p, region_after[i], regions[i].n)) continue;
        uint32_t k = 0;
        while (((uint8_t*)regions[i].p)[k] == region_after[i][k]) k++;
        _snprintf(msg, sizeof msg, "%s %d (%p) differs at +%u: 0x%02x, the original 0x%02x",
                  i == nr - 1 ? "the random state" : "footprint region", i, regions[i].p, k,
                  ((uint8_t*)regions[i].p)[k], region_after[i][k]);
        report(f, msg);
    }
    // the game carries on as the original left it
    memcpy((void*)k_static_lo, g_after, k_static_n);
    for (int i = 0; i < nr; i++) if (regions[i].p) memcpy(regions[i].p, region_after[i], regions[i].n);
    os_replay_finish();
    g_depth--;
    g_current = 0;
    LeaveCriticalSection(&g_game_lock);
    return r_orig;
}

// ---- installing ------------------------------------------------------------------------------------
// The trampoline is a whole copy of the original function with its calls/jumps out of it re-aimed
// (game_reloc.inc, from tools/gen_api.py); jumps within it are relative to each other and still work,
// and jump tables or other absolute references into it simply continue in the original, which only
// has its first 5 bytes changed.
static const uint32_t k_reloc[] = {
#include "game_reloc.inc"
};
static void* make_trampoline(PortFn* f) {
    const uint32_t* r = k_reloc;
    const uint32_t* end = k_reloc + sizeof k_reloc / sizeof k_reloc[0];
    while (r < end && r[0] != f->addr) r += 3 + r[2];
    if (r >= end) { logf("port: %s has no relocation entry (a short jump leaves it): can't be shadowed", f->name); return 0; }
    uint32_t size = r[1], nfix = r[2];
    uint8_t* t = (uint8_t*)VirtualAlloc(0, size + 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return 0;
    memcpy(t, f->prologue, f->prologue_len);                       // the bytes the hook replaces
    memcpy(t + f->prologue_len, (uint8_t*)f->addr + f->prologue_len, size - f->prologue_len);
    int32_t delta = (int32_t)(f->addr - (uint32_t)t);
    for (uint32_t i = 0; i < nfix; i++) *(int32_t*)(t + r[3 + i]) += delta;
    FlushInstructionCache(GetCurrentProcess(), t, size);
    return t;
}

void port_install_all() {
    InitializeCriticalSection(&g_game_lock);
    g_main_thread = GetCurrentThreadId();          // the DLL is loaded on the game's main thread
    char def[32];
    ini_str("port", "default", "new", def, sizeof def);
    int every_default = ini_int("port", "shadow_every", 1);
    int counts[3] = {0, 0, 0};
    for (PortFn* f = g_fns; f; f = f->next) {
        char mode[32], key[96];
        ini_str("port", f->name, def, mode, sizeof mode);
        f->mode = !_stricmp(mode, "original") ? 0 : !_stricmp(mode, "shadow") ? 2 : 1;
#ifdef BMPORT_STANDALONE
        // the standalone exe runs no original code: nothing to run as `original`, nothing to shadow against
        if (f->mode != 1) {
            static int told;
            if (told++ < 20)
                logf("port: %s = %s ignored: the standalone exe has no original code to run or shadow (new)", f->name, mode);
            else if (told == 21)
                logf("port: more [port] original / shadow settings ignored");
            f->mode = 1;
        }
#endif
        if (f->mode == 2 && (f->flags & PORT_NO_SHADOW)) {
            logf("port: %s can't be shadowed (%s): new instead", f->name, f->flags & PORT_ASM ? "assembly, no adapter" : "outside effects");
            f->mode = 1;
        }
        _snprintf(key, sizeof key, "%s_every", f->name);
        f->every = (uint32_t)ini_int("port", key, every_default);
        if (f->prologue_len < 5) { logf("port: %s: fewer than 5 prologue bytes, not installed", f->name); continue; }
        if (f->mode == 2) {
            if (!g_before) {
                g_before = (uint8_t*)VirtualAlloc(0, k_static_n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                g_after = (uint8_t*)VirtualAlloc(0, k_static_n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            }
            f->trampoline = make_trampoline(f);
            if (!f->trampoline || !g_before || !g_after) { logf("port: %s: no memory for the shadow check", f->name); continue; }
            if (!jmp_hook(f->addr, f->prologue, f->prologue_len, f->thunk_shadow, f->name)) continue;
        } else if (f->mode == 1) {
            if (!jmp_hook(f->addr, f->prologue, f->prologue_len, f->thunk_new, f->name)) continue;
        }
        counts[f->mode]++;
    }
    if (counts[2]) {
        real_timeSetEvent = (timeSetEvent_t)iat_patch("winmm.dll", "timeSetEvent", (void*)my_timeSetEvent);
        os_replay_install();
    }
    logf("port: %d rewrite(s) new, %d shadowed, %d original", counts[1], counts[2], counts[0]);
}

void port_report() {
    os_replay_report();
    for (PortFn* f = g_fns; f; f = f->next)
        if (f->mode == 2)
            logf("port: %s (shadow): %llu calls, %llu checked, %llu %s", f->name, f->calls, f->checked,
                 f->mismatches, f->mismatches ? "DIFFERENT" : "different");
}

// How a rewrite was installed: 0 original, 1 new, 2 shadow, -1 no such rewrite
int port_mode(const char* name) {
    for (PortFn* f = g_fns; f; f = f->next)
        if (!strcmp(f->name, name)) return f->mode;
    return -1;
}

// A crash report: which shadow check was running (if one was) when the game went down.
const char* port_current_check() { return g_current ? g_current->name : 0; }
