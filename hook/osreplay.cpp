// bmport -- the OS replayed to a rewrite during a shadow check (port.cpp).
//
// A shadow check runs the original and then the rewrite from the same start. Anything they ask of
// Windows can't simply happen twice: a file would be read twice (the second read gets the next bytes),
// written twice, a heap region allocated twice. So while a check runs, the game's imports listed below go
// through one wrapper each:
//
//   the original's turn  the call is made for real and recorded: its arguments, the bytes it was given
//                        (a file name, the data to write), the bytes it handed back (the data read, a
//                        find record), its result and the thread's last error;
//   the rewrite's turn   each call must match the next record -- the same import, the same values, the
//                        same bytes given -- and gets the recorded bytes, result and last error back
//                        without anything happening. A different call is reported.
//
// The game's Winsock calls (imported by number from WSOCK32, answered by net.cpp) go through it too, installed
// after net.cpp has taken them over (os_replay_install_net): a shadow check never sends a datagram twice, and the
// rewrite gets the datagrams the original read.
//
// The last error a call leaves is the platform API's (plat::GetLastError / plat::SetLastError: the thread's error
// the kernel32 shim keeps, which the game reads through GetLastError and, the same one, WSAGetLastError), not the
// OS's: every import listed here ends in a shim.
//
// Two need more: VirtualAlloc's new region is zeroed again for the rewrite (as the OS handed it over) and
// compared after it; VirtualFree is put off until the check is over (the original's results, copied back
// into the region afterwards, still point into it). Calls outside a check, or from another thread, go
// straight through.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "osreplay.h"
#include "plat.h"
#include <stdio.h>
#include <string.h>
#include <vector>

namespace {

enum Kind : uint8_t {
    VAL,        // a value: compared
    PTR,        // a pointer whose bytes don't matter (an optional struct that's always null): only null-ness
    STRZ,       // a NUL-terminated string given: compared
    IN_N,       // bytes given, as many as argument `aux` says: compared
    IN_FIX,     // `aux` bytes given: compared
    OUT_FIX,    // `aux` bytes handed back
    OUT_READ,   // bytes handed back, as many as the count argument `aux` points at says afterwards
    OUT_U32,    // a 32-bit value handed back (pointer may be null)
    INOUT_U32,  // a 32-bit value given and handed back (pointer may be null)
    OUT_U16,
    OUT_RET,    // bytes handed back, as many as the call's result says (when it is above 0)
};
struct Arg { Kind kind; uint16_t aux; };
enum { ZERO_NEW = 1, DEFER_FREE = 2, WINMM = 4, WSOCK = 8 };   // WINMM: winmm.dll's; WSOCK: wsock32.dll's by
                                                                 // number (`ordinal`); else kernel32's by name

struct Import {
    const char* name;
    int nargs;
    Arg a[8];
    uint32_t flags;
    int ordinal;
    void* real;
    uint64_t calls;
};

Import g_imports[] = {
    {"CreateFileA", 7, {{STRZ}, {VAL}, {VAL}, {PTR}, {VAL}, {VAL}, {VAL}}},
    {"ReadFile", 5, {{VAL}, {OUT_READ, 3}, {VAL}, {OUT_U32}, {PTR}}},
    {"WriteFile", 5, {{VAL}, {IN_N, 2}, {VAL}, {OUT_U32}, {PTR}}},
    {"SetFilePointer", 4, {{VAL}, {VAL}, {INOUT_U32}, {VAL}}},
    {"CloseHandle", 1, {{VAL}}},
    {"GetFileType", 1, {{VAL}}},
    {"DeleteFileA", 1, {{STRZ}}},
    {"GetFileAttributesA", 1, {{STRZ}}},
    {"SetCurrentDirectoryA", 1, {{STRZ}}},
    {"FindFirstFileA", 2, {{STRZ}, {OUT_FIX, 320}}},
    {"FindNextFileA", 2, {{VAL}, {OUT_FIX, 320}}},
    {"FindClose", 1, {{VAL}}},
    {"GetLocalTime", 1, {{OUT_FIX, 16}}},
    {"GetTimeZoneInformation", 1, {{OUT_FIX, 172}}},
    {"FileTimeToLocalFileTime", 2, {{IN_FIX, 8}, {OUT_FIX, 8}}},
    {"LocalFileTimeToFileTime", 2, {{IN_FIX, 8}, {OUT_FIX, 8}}},
    {"FileTimeToDosDateTime", 3, {{IN_FIX, 8}, {OUT_U16}, {OUT_U16}}},
    {"DosDateTimeToFileTime", 3, {{VAL}, {VAL}, {OUT_FIX, 8}}},
    {"GetLastError", 0, {}},
    {"Sleep", 1, {{VAL}}},
    {"GetCurrentProcessId", 0, {}},
    {"GetStdHandle", 1, {{VAL}}},
    {"SetStdHandle", 2, {{VAL}, {VAL}}},
    {"VirtualAlloc", 4, {{VAL}, {VAL}, {VAL}, {VAL}}, ZERO_NEW},
    {"VirtualFree", 3, {{VAL}, {VAL}, {VAL}}, DEFER_FREE},
    {"timeGetTime", 0, {}, WINMM},             // GNW's clock (the session's recorder is under it)
    // the IPX socket (net.cpp answers these; a session's recorder is inside them)
    {"socket", 3, {{VAL}, {VAL}, {VAL}}, WSOCK, 23},
    {"bind", 3, {{VAL}, {IN_N, 2}, {VAL}}, WSOCK, 2},
    {"getsockname", 3, {{VAL}, {OUT_FIX, 14}, {INOUT_U32}}, WSOCK, 6},
    {"setsockopt", 5, {{VAL}, {VAL}, {VAL}, {IN_N, 4}, {VAL}}, WSOCK, 21},
    {"ioctlsocket", 3, {{VAL}, {VAL}, {INOUT_U32}}, WSOCK, 12},
    {"sendto", 6, {{VAL}, {IN_N, 2}, {VAL}, {VAL}, {IN_N, 5}, {VAL}}, WSOCK, 20},
    {"recvfrom", 6, {{VAL}, {OUT_RET}, {VAL}, {VAL}, {OUT_FIX, 14}, {INOUT_U32}}, WSOCK, 17},
    {"closesocket", 1, {{VAL}}, WSOCK, 3},
};
const int k_imports = sizeof g_imports / sizeof g_imports[0];

struct Rec {
    Import* imp;
    uint32_t v[8];
    uint32_t in_at, in_len, out_at, out_len;   // into g_blob
    uint32_t result, error;
    uint8_t* region_copy;                      // VirtualAlloc: the new region as the original left it
};
std::vector<Rec> g_recs;
std::vector<uint8_t> g_blob;
size_t g_next;
int g_phase;                                   // 1 the original's turn, 2 the rewrite's
bool g_bad;
char g_bad_what[160];
DWORD g_main_thread;
uint8_t* g_stubs;                              // one 32-byte stub per import
uint64_t g_checks, g_calls;

inline uint32_t pages(uint32_t n) { return (n + 0xfff) & ~0xfffu; }

#if defined(_MSC_VER)
uint32_t stdcall_call(void* fn, int n, const uint32_t* args) {
    uint32_t r;
    __asm {
        mov ecx, n
        mov esi, args
    push_loop:
        test ecx, ecx
        jz call_it
        dec ecx
        push dword ptr [esi + ecx * 4]
        jmp push_loop
    call_it:
        call fn
        mov r, eax
    }
    return r;
}
#else
// (GCC: the same pushes and call; ESP is aligned first so the stdcall callee -- a shim, C++ -- gets GCC's 16 bytes,
// and put back from EDI, which the callee keeps)
uint32_t stdcall_call(void* fn, int n, const uint32_t* args) {
    uint32_t r;
    __asm__ volatile(
        "mov %%esp, %%edi\n\t"
        "lea (,%%ecx,4), %%eax\n\t"
        "sub %%eax, %%esp\n\t"
        "and $-16, %%esp\n\t"
        "add %%eax, %%esp\n"
        "1:\n\t"
        "test %%ecx, %%ecx\n\t"
        "jz 2f\n\t"
        "dec %%ecx\n\t"
        "pushl (%%esi,%%ecx,4)\n\t"
        "jmp 1b\n"
        "2:\n\t"
        "call *%%edx\n\t"
        "mov %%edi, %%esp"
        : "=a"(r), "+c"(n), "+S"(args), "+d"(fn)
        :
        : "edi", "memory", "cc");
    return r;
}
#endif

// the bytes a call is given, in argument order (each with its length first)
void gather_in(Import* imp, const uint32_t* v, std::vector<uint8_t>& out) {
    auto put = [&](const void* p, uint32_t n) {
        out.insert(out.end(), (const uint8_t*)&n, (const uint8_t*)&n + 4);
        if (p && n) out.insert(out.end(), (const uint8_t*)p, (const uint8_t*)p + n);
    };
    for (int i = 0; i < imp->nargs; i++) {
        const Arg& a = imp->a[i];
        const void* p = (const void*)v[i];
        switch (a.kind) {
        case STRZ: put(p, p ? (uint32_t)strlen((const char*)p) + 1 : 0); break;
        case IN_N: put(p, p ? v[a.aux] : 0); break;
        case IN_FIX: put(p, p ? a.aux : 0); break;
        case INOUT_U32: put(p, p ? 4 : 0); break;
        case PTR: put(0, p ? 1 : 0); break;
        default: break;
        }
    }
}
// the bytes it hands back
void gather_out(Import* imp, const uint32_t* v, uint32_t result, std::vector<uint8_t>& out) {
    auto put = [&](const void* p, uint32_t n) {
        out.insert(out.end(), (const uint8_t*)&n, (const uint8_t*)&n + 4);
        if (p && n) out.insert(out.end(), (const uint8_t*)p, (const uint8_t*)p + n);
    };
    for (int i = 0; i < imp->nargs; i++) {
        const Arg& a = imp->a[i];
        const void* p = (const void*)v[i];
        switch (a.kind) {
        case OUT_FIX: put(p, p ? a.aux : 0); break;
        case OUT_READ: put(p, p && v[a.aux] ? *(const uint32_t*)v[a.aux] : 0); break;
        case OUT_U32: case INOUT_U32: put(p, p ? 4 : 0); break;
        case OUT_U16: put(p, p ? 2 : 0); break;
        case OUT_RET: put(p, p && (int32_t)result > 0 ? result : 0); break;
        default: break;
        }
    }
}
void scatter_out(Import* imp, const uint32_t* v, const uint8_t* blob) {
    for (int i = 0; i < imp->nargs; i++) {
        Kind k = imp->a[i].kind;
        if (k != OUT_FIX && k != OUT_READ && k != OUT_U32 && k != INOUT_U32 && k != OUT_U16 && k != OUT_RET) continue;
        uint32_t n = *(const uint32_t*)blob;
        blob += 4;
        if (v[i] && n) memcpy((void*)v[i], blob, n);
        blob += n;
    }
}

void bad(const char* fmt, const char* name) {
    if (!g_bad) _snprintf(g_bad_what, sizeof g_bad_what, fmt, name);
    g_bad = true;
}

}  // namespace

extern "C" uint32_t __cdecl os_entry(Import* imp, uint32_t* args) {
    imp->calls++;
    if (!g_phase || GetCurrentThreadId() != g_main_thread) return stdcall_call(imp->real, imp->nargs, args);
    if (g_phase == 1) {
        Rec r = {imp};
        memcpy(r.v, args, imp->nargs * 4);
        std::vector<uint8_t> in;
        gather_in(imp, args, in);
        uint32_t result;
        if (imp->flags & DEFER_FREE) result = TRUE;   // (a successful VirtualFree leaves the error alone)
        else result = stdcall_call(imp->real, imp->nargs, args);
        r.error = plat::GetLastError();
        r.result = result;
        r.in_at = (uint32_t)g_blob.size();
        r.in_len = (uint32_t)in.size();
        g_blob.insert(g_blob.end(), in.begin(), in.end());
        std::vector<uint8_t> out;
        gather_out(imp, args, result, out);
        r.out_at = (uint32_t)g_blob.size();
        r.out_len = (uint32_t)out.size();
        g_blob.insert(g_blob.end(), out.begin(), out.end());
        g_recs.push_back(r);
        plat::SetLastError(r.error);
        return result;
    }
    // the rewrite's turn
    if (g_next >= g_recs.size()) { bad("an extra call to %s", imp->name); return 0; }
    Rec& r = g_recs[g_next];
    if (r.imp != imp) { bad("%s where the original called something else", imp->name); return 0; }
    for (int i = 0; i < imp->nargs; i++)
        if (imp->a[i].kind == VAL && r.v[i] != args[i]) { bad("%s with a different value", imp->name); return 0; }
    std::vector<uint8_t> in;
    gather_in(imp, args, in);
    if (in.size() != r.in_len || memcmp(in.data(), g_blob.data() + r.in_at, in.size())) {
        bad("%s given different bytes", imp->name);
        return 0;
    }
    g_next++;
    scatter_out(imp, args, g_blob.data() + r.out_at);
    if ((imp->flags & ZERO_NEW) && r.result) memset((void*)r.result, 0, pages(r.v[1]));
    plat::SetLastError(r.error);
    return r.result;
}

void os_replay_install() {
    g_main_thread = GetCurrentThreadId();
    uint8_t* code = (uint8_t*)VirtualAlloc(0, 32 * k_imports, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!code) return;
    int n = 0;
    for (int i = 0; i < k_imports; i++) {
        Import* imp = &g_imports[i];
        uint8_t* s = code + 32 * i;
        s[0] = 0xB8; *(uint32_t*)(s + 1) = (uint32_t)imp;                     // mov eax, imp
        s[5] = 0x8D; s[6] = 0x54; s[7] = 0x24; s[8] = 0x04;                    // lea edx, [esp+4]
        s[9] = 0x52; s[10] = 0x50;                                             // push edx; push eax
        s[11] = 0xE8; *(int32_t*)(s + 12) = (int32_t)((uint8_t*)os_entry - (s + 16));   // call os_entry
        s[16] = 0x83; s[17] = 0xC4; s[18] = 0x08;                              // add esp, 8
        s[19] = 0xC2; *(uint16_t*)(s + 20) = (uint16_t)(imp->nargs * 4);       // ret n*4
        if (imp->flags & WSOCK) continue;      // (os_replay_install_net, once net.cpp has them)
        imp->real = iat_patch(imp->flags & WINMM ? "winmm.dll" : "kernel32.dll", imp->name, s);
        if (imp->real) n++;
    }
    FlushInstructionCache(GetCurrentProcess(), code, 32 * k_imports);
    g_stubs = code;
    logf("port: %d of the game's OS calls are replayed to rewrites in shadow checks", n);
}

void os_replay_install_net() {
    if (!g_stubs) return;                       // nothing shadowed
    int n = 0;
    for (int i = 0; i < k_imports; i++) {
        Import* imp = &g_imports[i];
        if (!(imp->flags & WSOCK)) continue;
        imp->real = iat_patch_ordinal("wsock32.dll", imp->ordinal, g_stubs + 32 * i);
        if (imp->real) n++;
    }
    logf("port: %d Winsock calls are replayed to rewrites in shadow checks", n);
}

void os_replay_original() {
    g_recs.clear();
    g_blob.clear();
    g_next = 0;
    g_bad = false;
    g_phase = 1;
}
void os_replay_rewrite() {
    g_phase = 0;
    for (Rec& r : g_recs)                       // what the original left in new regions
        if ((r.imp->flags & ZERO_NEW) && r.result) {
            uint32_t n = pages(r.v[1]);
            r.region_copy = (uint8_t*)VirtualAlloc(0, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (r.region_copy) memcpy(r.region_copy, (void*)r.result, n);
        }
    g_next = 0;
    g_phase = 2;
}
int os_replay_compare(char* msg, int n) {
    g_phase = 0;
    if (g_bad || g_next != g_recs.size()) {
        if (g_bad) _snprintf(msg, n, "OS calls: %s (call %u of the original's %u)", g_bad_what, (unsigned)g_next + 1,
                             (unsigned)g_recs.size());
        else _snprintf(msg, n, "OS calls: made %u of the original's %u (the next: %s)", (unsigned)g_next,
                       (unsigned)g_recs.size(), g_recs[g_next].imp->name);
        return 1;
    }
    for (Rec& r : g_recs) {
        if (!r.region_copy) continue;
        uint32_t len = pages(r.v[1]);
        const uint8_t* now = (const uint8_t*)r.result;
        if (memcmp(now, r.region_copy, len)) {
            uint32_t k = 0;
            while (now[k] == r.region_copy[k]) k++;
            _snprintf(msg, n, "the new region at 0x%x differs at +%u: 0x%02x, the original 0x%02x", r.result, k,
                      now[k], r.region_copy[k]);
            return 1;
        }
    }
    return 0;
}
void os_replay_finish() {
    g_phase = 0;
    for (Rec& r : g_recs) {
        if (r.region_copy) {                    // new regions as the original left them
            memcpy((void*)r.result, r.region_copy, pages(r.v[1]));
            VirtualFree(r.region_copy, 0, MEM_RELEASE);
        }
        if (r.imp->flags & DEFER_FREE) stdcall_call(r.imp->real, r.imp->nargs, r.v);
    }
    if (!g_recs.empty()) { g_checks++; g_calls += g_recs.size(); }
    g_recs.clear();
    g_blob.clear();
}
void os_replay_report() {
    if (!g_checks) return;
    logf("port: %llu shadow check(s) called the OS (%llu calls), replayed to the rewrite", g_checks, g_calls);
}
