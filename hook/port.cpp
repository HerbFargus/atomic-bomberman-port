// bmport -- the per-function switch (port.h): installing each rewrite in its mode, and the shadow check.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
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
static const int k_max_regions = 256;
static const uint32_t k_region_pool = 96u << 20;     // bytes of footprint a shadow check can save
                                                     // (the whole heap: ~20 MB in a match)

// ---- the OS's memory during a check -------------------------------------------------------------------
// The heap gets regions from VirtualAlloc and gives them back with VirtualFree (the game's imports). A
// check can't let the original and the rewrite each get their own region, or give one back while the
// original's results still point into it: while the original runs its calls are recorded (frees
// deferred, the region stays); the rewrite gets the same answers, a new region zeroed again as the OS
// would hand it over; the new regions are compared too; the deferred frees happen after the check.
struct OsCall { bool alloc; uint32_t a, n, result; uint8_t* copy; };
static OsCall g_os[16];
static int g_os_n, g_os_next, g_os_phase;    // phase: 1 the original runs, 2 the rewrite
static bool g_os_bad;
static uint64_t g_os_checks, g_os_calls;     // checks that went to the OS, and its calls in them
typedef LPVOID(WINAPI* VirtualAlloc_t)(LPVOID, SIZE_T, DWORD, DWORD);
typedef BOOL(WINAPI* VirtualFree_t)(LPVOID, SIZE_T, DWORD);
static VirtualAlloc_t real_VirtualAlloc;
static VirtualFree_t real_VirtualFree;
static inline uint32_t pages(uint32_t n) { return (n + 0xfff) & ~0xfffu; }

static LPVOID WINAPI game_VirtualAlloc(LPVOID addr, SIZE_T n, DWORD type, DWORD prot) {
    if (g_os_phase == 1) {
        LPVOID r = real_VirtualAlloc(addr, n, type, prot);
        if (g_os_n < 16) g_os[g_os_n++] = {true, (uint32_t)addr, (uint32_t)n, (uint32_t)r, 0};
        else g_os_bad = true;
        return r;
    }
    if (g_os_phase == 2) {
        OsCall* c = g_os_next < g_os_n ? &g_os[g_os_next] : 0;
        if (!c || !c->alloc || c->a != (uint32_t)addr || c->n != (uint32_t)n) { g_os_bad = true; return 0; }
        g_os_next++;
        if (c->result) memset((void*)c->result, 0, pages(c->n));
        return (LPVOID)c->result;
    }
    return real_VirtualAlloc(addr, n, type, prot);
}
static BOOL WINAPI game_VirtualFree(LPVOID addr, SIZE_T n, DWORD type) {
    if (g_os_phase == 1) {
        if (g_os_n < 16) g_os[g_os_n++] = {false, (uint32_t)addr, (uint32_t)n, type, 0};
        else g_os_bad = true;
        return TRUE;
    }
    if (g_os_phase == 2) {
        OsCall* c = g_os_next < g_os_n ? &g_os[g_os_next] : 0;
        if (!c || c->alloc || c->a != (uint32_t)addr || c->n != (uint32_t)n) { g_os_bad = true; return FALSE; }
        g_os_next++;
        return TRUE;
    }
    return real_VirtualFree(addr, n, type);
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
    PortRegion regions[k_max_regions + 1];
    int nr = f->footprint ? f->footprint(a, regions, k_max_regions) : 0;
    // (before the runtime has set up the thread data it's an offset from a null pointer)
    uint32_t rs = watcall(game::__get_rand_state_addr);
    regions[nr].p = rs >= 0x10000 ? (void*)rs : 0;
    regions[nr].n = regions[nr].p ? 4 : 0;
    nr++;
    // whole regions: a partial copy would hand the rewrite a half-restored input (qsort sorting an array
    // the original already half sorted). Checks don't nest (g_depth), so two static pools do.
    static uint8_t* pool_before = (uint8_t*)VirtualAlloc(0, k_region_pool, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    static uint8_t* pool_after = (uint8_t*)VirtualAlloc(0, k_region_pool, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint8_t* region_before[k_max_regions + 1];
    uint8_t* region_after[k_max_regions + 1];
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

    g_os_n = g_os_next = 0;
    g_os_bad = false;
    g_os_phase = 1;
    uint32_t r_orig = call_original(f, a);
    g_os_phase = 0;
    for (int i = 0; i < g_os_n; i++)                // what the original left in new regions
        if (g_os[i].alloc && g_os[i].result) {
            uint32_t n = pages(g_os[i].n);
            g_os[i].copy = (uint8_t*)VirtualAlloc(0, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (g_os[i].copy) memcpy(g_os[i].copy, (void*)g_os[i].result, n);
        }
    memcpy(g_after, (void*)k_static_lo, k_static_n);
    for (int i = 0; i < nr; i++) if (regions[i].p) memcpy(region_after[i], regions[i].p, regions[i].n);

    memcpy((void*)k_static_lo, g_before, k_static_n);
    for (int i = 0; i < nr; i++) if (regions[i].p) memcpy(regions[i].p, region_before[i], regions[i].n);

    g_os_phase = 2;
    uint32_t r_new = f->impl(a);
    g_os_phase = 0;

    char msg[256], where[96];
    if (g_os_bad || g_os_next != g_os_n) {
        _snprintf(msg, sizeof msg, "made %d of the original's %d VirtualAlloc/VirtualFree calls%s", g_os_next, g_os_n,
                  g_os_bad ? ", then a different one" : "");
        report(f, msg);
    }
    for (int i = 0; i < g_os_n; i++)
        if (g_os[i].copy) {
            uint32_t n = pages(g_os[i].n);
            const uint8_t* now = (const uint8_t*)g_os[i].result;
            if (memcmp(now, g_os[i].copy, n)) {
                uint32_t k = 0;
                while (now[k] == g_os[i].copy[k]) k++;
                _snprintf(msg, sizeof msg, "the new region at 0x%x differs at +%u: 0x%02x, the original 0x%02x",
                          g_os[i].result, k, now[k], g_os[i].copy[k]);
                report(f, msg);
            }
        }
    if (!(f->flags & PORT_VOID) && r_new != r_orig) {
        _snprintf(msg, sizeof msg, "returned 0x%x, the original 0x%x", r_new, r_orig);
        report(f, msg);
    }
    const uint8_t* now = (const uint8_t*)k_static_lo;
    if (memcmp(now, g_after, k_static_n)) {
        uint32_t first = 0, count = 0;
        for (uint32_t i = 0; i < k_static_n; i++)
            if (now[i] != g_after[i]) { if (!count) first = i; count++; }
        name_of(k_static_lo + first, where, sizeof where);
        _snprintf(msg, sizeof msg, "%u static byte(s) differ, the first at %s: 0x%02x, the original 0x%02x",
                  count, where, now[first], g_after[first]);
        report(f, msg);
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
    for (int i = 0; i < g_os_n; i++) {
        if (g_os[i].copy) {                         // new regions as the original left them
            memcpy((void*)g_os[i].result, g_os[i].copy, pages(g_os[i].n));
            VirtualFree(g_os[i].copy, 0, MEM_RELEASE);
        }
        if (!g_os[i].alloc) real_VirtualFree((void*)g_os[i].a, g_os[i].n, g_os[i].result);   // deferred
    }
    if (g_os_n) { g_os_checks++; g_os_calls += g_os_n; }
    g_os_n = 0;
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
        if (f->mode == 2 && (f->flags & PORT_NO_SHADOW)) {
            logf("port: %s can't be shadowed (outside effects): new instead", f->name);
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
        real_VirtualAlloc = (VirtualAlloc_t)iat_patch("kernel32.dll", "VirtualAlloc", (void*)game_VirtualAlloc);
        real_VirtualFree = (VirtualFree_t)iat_patch("kernel32.dll", "VirtualFree", (void*)game_VirtualFree);
        if (!real_VirtualAlloc) real_VirtualAlloc = VirtualAlloc;
        if (!real_VirtualFree) real_VirtualFree = VirtualFree;
    }
    logf("port: %d rewrite(s) new, %d shadowed, %d original", counts[1], counts[2], counts[0]);
}

void port_report() {
    if (g_os_checks)
        logf("port: %llu shadow check(s) called VirtualAlloc/VirtualFree (%llu calls), replayed to the rewrite",
             g_os_checks, g_os_calls);
    for (PortFn* f = g_fns; f; f = f->next)
        if (f->mode == 2)
            logf("port: %s (shadow): %llu calls, %llu checked, %llu %s", f->name, f->calls, f->checked,
                 f->mismatches, f->mismatches ? "DIFFERENT" : "different");
}

// A crash report: which shadow check was running (if one was) when the game went down.
const char* port_current_check() { return g_current ? g_current->name : 0; }
