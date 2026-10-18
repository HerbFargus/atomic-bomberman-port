// bmport -- stage 2.8c: the standalone bmport.exe.
//
//   bmport.exe [--game <folder or BM95.EXE>] [game arguments...]
//   bmport.exe --check [<path to BM95.EXE>] [-v]
//
// The engine maps the player's own BM95.EXE (Atomic Bomberman 1.0) at 0x400000 and patches it: every function entry
// with a rewrite becomes a jump to it (port.cpp's PORT_FN / PORT_ASM, exactly as in the hook DLL), and everything
// else in the code section becomes int 3. The rewrites keep calling each other through the game's addresses, so the
// EXE supplies the data tables and the starting globals; its code bytes are loaded but never run. Anything that
// reaches original code -- a function without a rewrite, an import the platform API doesn't provide -- is trapped,
// named (hook/game_functions.inc) and reported (bmport.log and a message box), and the program ends.
//
// What is the same as the DLL: bmport.cpp's install() (the platform API's shims under the game's imports, the
// session recorder, display / input / audio / net, every rewrite as `new`), bmport.ini and bmport.log in the game's
// folder, the sessions. What differs (BMPORT_STANDALONE): the image is mapped here instead of loaded by Windows;
// DllMain is this file's main; `original` and `shadow` in [port] are refused (port.cpp: there is no original code to
// run); the runtime's start-up (_wstart_ -> __WinMainStartup -> __NTMainInit / __NTInit -> __InitRtns) is native
// code here (native_start below), which then calls the game's WinMain (0x443c70, rewritten in rw_gnw_winmain.cpp)
// through the pointer _wstart_ sets (0x4a5e68), and exit() through its game address.
//
// Where BM95.EXE is: --game, else [standalone] game= in a bmport.ini next to bmport.exe, else the current folder,
// else bmport.exe's folder. The game's folder becomes the current folder (the game opens its files relative to it).
// SDL2.dll is delay-loaded from bmport.exe's folder.
//
// Windows may have something at 0x400000 when a program starts (it is the classic exe base); then bmport.exe starts
// itself again suspended with the range reserved (as test/fuzz.cpp does), in a job that dies with it.
//
// --check maps and patches the image without starting the game, writes nothing into the game's folder (its log goes
// to %TEMP%\bmport-check.log), and prints: the import table (which slots the platform API fills, which are traps),
// the code section (entries hooked / stubbed / trapped, every kept data range checked against the file), and the
// start-up compared: the ORIGINAL start-up run on the mapped code (before the trap) against the native one (after
// it, under the trap), the static data, the thread data, the heap and WinMain's arguments compared byte for byte.
//
// Linux (stage 2.8d, the same file built by hook/build_linux.sh into an i386 ELF `bmport`): BM95.EXE is mapped at
// 0x400000 with mmap (MAP_FIXED_NOREPLACE, through the platform API's VirtualAlloc; the ELF is linked at 0x08048000, so
// the range is free), the import table filled the same way, the same int 3 trap. What differs (#if !defined(_WIN32)):
//   - the trap is SIGTRAP / SIGSEGV / SIGILL / SIGFPE / SIGBUS handlers (on an alternate stack) instead of the vectored
//     handler: an int 3 inside the image (the kernel reports the address after it) or a fault there is named and
//     reported the same way (bmport.log and an SDL message box), and the program ends with 3; a fault elsewhere is
//     logged as a CRASH (bmport.cpp's report, on Windows) and the default action follows.
//   - the game runs on a stack of its own, below the image as Windows puts a program's stack (0x100000-0x400000 when
//     free), and that stack's low end is the limit the start-up stores for __CHK (Windows: fs:[8], the TEB's
//     StackLimit; plat::os::stack_limit here, which stackavail reads too).
//   - there is no TEB: FS is the null selector glibc leaves it. --check runs the ORIGINAL start-up, which reads fs:[8]
//     and chains an SEH record at fs:[0], with FS on a TEB of its own (an LDT segment, modify_ldt) for that run only.
//   - the end: plat's ExitProcess calls the exit hook (bmport_detach, as the TLS callback does on Windows), then _exit.
//   - no relaunch: nothing is at 0x400000 in a fresh process (if something is, it is reported).
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "plat.h"
#if defined(_WIN32)
#include <intrin.h>
#include <malloc.h>
#define PATH_SEP '\\'
#else
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <asm/ldt.h>
#define PATH_SEP '/'
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <algorithm>

// input.cpp: the game's DirectInput (the hook DLL's one export)
extern "C" long __stdcall DirectInputCreateA(void* inst, unsigned long version, void** out, void* outer);
// port.cpp: the shadow check running, if one is (the Linux crash report names it, as bmport.cpp's does on Windows)
const char* port_current_check();

namespace {

const uint32_t k_base = 0x400000, k_timestamp = 0x33c6e80c;
const uint32_t k_text_lo = 0x401000, k_text_hi = 0x458000;      // BEGTEXT (the code ends at 0x457e3e; zeros to here)
const uint32_t k_static_lo = 0x458000, k_static_hi = 0x4a6200;  // DGROUP and .bss
const uint32_t k_iat_lo = 0x4a7000, k_iat_hi = 0x4a7e00;        // .idata
const uint32_t k_thunks_lo = 0x457b38, k_thunks_hi = 0x457e3e;  // the import thunks: `jmp [IAT slot]`, 6 bytes each
const uint32_t k_winmain = 0x443c70;                            // gnw_winmain, what _wstart_ puts in 0x4a5e68

inline uint32_t u(const void* p) { return (uint32_t)p; }
#if !defined(_MSC_VER)   // (GCC doesn't turn a function pointer into a void* by itself: WinMain's, for the capture)
inline uint32_t u(uint32_t(__stdcall* f)(uint32_t, uint32_t, uint32_t, uint32_t)) { return (uint32_t)f; }
#endif
#define G8(a) G(uint8_t, a)
#define G16(a) G(uint16_t, a)
#define G32(a) G(uint32_t, a)

// ---- the functions of BM95.EXE ----------------------------------------------------------------------------------
struct GameFn { uint32_t entry, end; const char* name; const char* module; };
const GameFn k_fns[] = {
#include "game_functions.inc"
};
const int k_nfns = (int)(sizeof k_fns / sizeof k_fns[0]);

const GameFn* fn_containing(uint32_t a) {
    int lo = 0, hi = k_nfns - 1, best = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (k_fns[mid].entry <= a) { best = mid; lo = mid + 1; } else hi = mid - 1;
    }
    return best >= 0 ? &k_fns[best] : 0;
}
std::string describe(uint32_t a) {
    char b[160];
    const GameFn* f = fn_containing(a);
    if (a >= k_thunks_lo && a < k_thunks_hi) _snprintf(b, sizeof b, "an import thunk at 0x%06x", a);
    else if (f && a < f->end) _snprintf(b, sizeof b, "%s+0x%x (0x%06x, %s)", f->name, a - f->entry, a, f->module);
    else if (f) _snprintf(b, sizeof b, "0x%06x (after %s, which ends at 0x%06x)", a, f->name, f->end);
    else _snprintf(b, sizeof b, "0x%06x", a);
    b[sizeof b - 1] = 0;
    return b;
}

// ---- the code section's data: byte ranges the rewrites READ (kept as the file has them) ---------------------------
struct Kept { uint32_t lo, hi; const char* what; };
const Kept k_kept[] = {
    {0x405dcf, 0x405de3, "options_modem_setup's 5 baud-string pointers (rw_net_menus.cpp, k_baud_list)"},
    {0x431af0, 0x431b1c, "GNW's built-in font manager {0, 9, 9 text routines}, copied by gnw_text_init (rw_gnw_text.cpp)"},
    {0x43ba40, 0x43ba46, "the IPX broadcast node ff ff ff ff ff ff (net_lib.h ipx_broadcast_node)"},
    {0x44ffbb, 0x44ffe0, "utoa's digits \"0123456789abcdefghijklmnopqrstuvwxyz\" (rw_misc.cpp)"},
    {0x45103b, 0x451060, "the second copy of the digits (rw_misc.cpp, utoa2)"},
    {0x45696a, 0x456a1a, "__fp_binexp's powers of ten (x87_math.asm reads them as data)"},
    {0x456a90, 0x457b38, "DirectInput's c_dfDIMouse / c_dfDIKeyboard and their object tables (rw_gnw_dinput.cpp: SetDataFormat)"},
};

// ---- loader-written code: the original's one-instruction routines that rewrites reach through pointers, and native
// replacements for the few runtime routines without a rewrite that the rewrites still reach ---------------------------
uint32_t __cdecl close_semaphore_in(const WatcomArgs& a);
uint32_t __cdecl fini_close_streams_in(const WatcomArgs& a);
uint32_t __cdecl fini_sema4s_in(const WatcomArgs& a);
WATCOM_ENTRY(close_semaphore_thunk, close_semaphore_in, 0)
WATCOM_ENTRY(fini_close_streams_thunk, fini_close_streams_in, 0)
WATCOM_ENTRY(fini_sema4s_thunk, fini_sema4s_in, 0)
// sscanf's string source: uncget steps the pointer back (`dec dword [edx + 8]; ret`)
// the default matherr: 0 (`xor eax, eax; ret`)
// __STKOVERFLOW: drop __STK's return address, "Stack Overflow!" through __fatal_runtime_error
const uint32_t k_fatal = game::__fatal_runtime_error_addr;
#if defined(_MSC_VER)
__declspec(naked) void uncget_string_native() {
    __asm dec dword ptr [edx + 8]
    __asm ret
}
__declspec(naked) void matherr_native() {
    __asm xor eax, eax
    __asm ret
}
__declspec(naked) void stack_overflow_native() {
    __asm pop eax
    __asm mov eax, 0x45c590
    __asm mov edx, 1
    __asm call dword ptr [k_fatal]
    __asm ret
}
#else
__attribute__((naked, used)) void uncget_string_native() { __asm__ volatile("decl 8(%edx)\n\tret"); }
__attribute__((naked, used)) void matherr_native() { __asm__ volatile("xor %eax, %eax\n\tret"); }
__attribute__((naked, used)) void stack_overflow_native() {
    __asm__ volatile(
        "pop %%eax\n\t"
        "mov $0x45c590, %%eax\n\t"
        "mov $1, %%edx\n\t"
        "call *%0\n\t"
        "ret"
        : : "m"(k_fatal));
}
#endif

enum StubKind { STUB_RET, STUB_JMP_GAME, STUB_JMP_NATIVE };
struct Stub { uint32_t at; StubKind kind; uint32_t target; void* native; const char* what; };
const Stub k_stubs[] = {
    {0x44c63d, STUB_RET, 0, 0, "__NullRtn (ret): the single-threaded runtime's lock / unlock routines 0x45c634..0x45c66c "
                               "(rw_io, rw_stdio, rw_heap, rw_exit call them through those pointers)"},
    {0x44c98a, STUB_RET, 0, 0, "__null_int23_exit (ret): exit / _exit's hooks 0x45c678..0x45c680"},
    {0x433b57, STUB_RET, 0, 0, "crt_null_fini_rtn (ret): the fini table's priority-1 routine (__FiniRtns at exit)"},
    {0x44f4c1, STUB_RET, 0, 0, "__null_sema4_rtn (ret): the semaphore routines 0x45c914..0x45c91c (__FiniSema4s)"},
    {0x43e6d4, STUB_JMP_GAME, 0x441e50, 0, "jmp gnw_db_fclose: gnw_color_init_io's close routine (rw_gnw_win.cpp)"},
    {0x443e34, STUB_JMP_GAME, 0x43c668, 0, "jmp gnw_win_exit: WinMain's handler for signals 1, 3, 5 (rw_gnw_winmain.cpp)"},
    {0x44f4c2, STUB_JMP_NATIVE, 0, (void*)close_semaphore_thunk, "__CloseSemaphore: every close (rw_io's __CloseFileSemaphore)"},
    {0x45402d, STUB_JMP_NATIVE, 0, (void*)fini_close_streams_thunk, "the fini table's priority-32 routine: the open streams "
                                                                    "shut down, then __purgefp"},
    {0x44f884, STUB_JMP_NATIVE, 0, (void*)fini_sema4s_thunk, "__FiniSema4s: the fini table's priority-10 routine"},
    {0x446803, STUB_JMP_NATIVE, 0, (void*)uncget_string_native, "sscanf's string uncget (rw_scanf.cpp hands __scnf its address)"},
    {0x451181, STUB_JMP_NATIVE, 0, (void*)matherr_native, "matherr (rw_misc.cpp's thunk_matherr, on a math error)"},
    {0x446670, STUB_JMP_NATIVE, 0, (void*)stack_overflow_native, "__STKOVERFLOW (rw_io.cpp's write when the stack runs low)"},
};

// __CloseSemaphore 0x44f4c2 (sem): a semaphore that was made ({handle, count, owner, ...}: +4 != 0) has its mutex
// closed; +4, +8, +0xc = 0. (The single-threaded runtime never makes one: only the zeros.)
uint32_t __cdecl close_semaphore_in(const WatcomArgs& a) {
    uint32_t eax = a.eax;
    if (G32(a.eax + 4)) eax = ((uint32_t(__stdcall*)(uint32_t))game::CloseHandle_addr)(G32(a.eax));
    G32(a.eax + 4) = 0;
    G32(a.eax + 8) = 0;
    G32(a.eax + 0xc) = 0;
    return eax;
}

// 0x45402d: 0x45403e(0) -- every stream on the open list (0x4a606c) shut down, the standard three (0x45ca54 ..
// 0x45caa2) without closing their handles unless they are marked 0x40 / 0x08 in the flags' high byte; a stream below
// the list's start (0x45ca54 + 0 * 0x1a: a heap FILE at a lower address) is skipped -- then __purgefp.
uint32_t __cdecl fini_close_streams_in(const WatcomArgs&) {
    const uint32_t start = 0x45ca54;
    for (uint32_t node = G32(0x4a606c); node;) {
        const uint32_t next = G32(node), fp = G32(node + 4);
        uint32_t close = 1;
        if (!(G8(fp + 0xd) & 0x40) && !(G8(fp + 0xd) & 8)) {
            if (fp < start) { node = next; continue; }
            if (fp < 0x45caa2) close = 0;
        }
        watcall(game::__shutdown_stream_addr, fp, close);
        node = next;
    }
    return watcall(game::__purgefp_addr);
}

// __FiniSema4s 0x44f884: every semaphore through the close routine (0x45c91c), the thread-data list freed
// (__FreeThreadDataList: {next, ?, data, owned}), the TLS slot freed (__NTThreadFini: never allocated here).
uint32_t __cdecl fini_sema4s_in(const WatcomArgs&) {
    auto close = [](uint32_t sem) { watcall(G32(0x45c91c), sem); };
    close(0x4a5f8c);
    close(0x4a5e7c);
    close(0x4a5e6c);
    for (uint32_t s = 0x4a5e8c; s != 0x4a5f8c; s += 0x10) close(s);
    close(0x4a5fbc);
    for (uint32_t node = G32(0x4a6060); node;) {
        const uint32_t next = G32(node);
        if (G32(node + 0xc)) watcall(game::free_addr, G32(node + 8));
        watcall(game::free_addr, node);
        node = next;
    }
    close(0x4a5fac);
    close(0x4a5f9c);
    if (G32(0x45c62c) != 0xffffffffu) {
        ((uint32_t(__stdcall*)(uint32_t))game::TlsFree_addr)(G32(0x45c62c));
        G32(0x45c62c) = 0xffffffffu;
    }
    return 0;
}

// ---- what the start-up asks the OS ------------------------------------------------------------------------------
std::string g_game_path;       // BM95.EXE, full path
std::string g_cmdline;         // the game's command line: its path, then the arguments bmport.exe didn't take
const char* g_env;             // the environment block (GetEnvironmentStrings, once)

uint32_t os_module_handle() { return k_base; }
const char* os_env_block() {
    if (!g_env) g_env = GetEnvironmentStrings();
    return g_env;
}
const char* os_command_line() { return g_cmdline.c_str(); }
uint32_t os_version() { return plat::version_word(); }
bool os_code_page_has_lead_bytes() {
    CPINFO ci;
    return GetCPInfo(CP_OEMCP, &ci) && (ci.LeadByte[0] || ci.LeadByte[1]);
}

// (the same answers for the original start-up in --check, through its import slots)
HMODULE __stdcall fake_GetModuleHandleA(LPCSTR) { return (HMODULE)os_module_handle(); }
LPCH __stdcall fake_GetEnvironmentStrings() { return (LPCH)os_env_block(); }
LPSTR __stdcall fake_GetCommandLineA() { return (LPSTR)os_command_line(); }
DWORD __stdcall fake_GetVersion() { return os_version(); }
BOOL __stdcall fake_GetCPInfo(UINT cp, LPCPINFO ci) { return GetCPInfo(cp, ci); }
DWORD __stdcall fake_GetCurrentThreadId() { return GetCurrentThreadId(); }

// ---- the native start-up ----------------------------------------------------------------------------------------
inline bool ctype_space(uint8_t c) { return (G8(0x45b608 + (uint8_t)(c + 1)) & 2) != 0; }

// past the program's name (quoted, or up to a space) and the spaces after it: __NTInit's and __WinMainStartup's loop
uint32_t skip_program(uint32_t s) {
    const uint8_t* p = (const uint8_t*)s;
    if (*p == '"') {
        do p++; while (*p != '"' && *p);
        if (*p) p++;
    } else {
        while (!ctype_space(*p) && *p) p++;
    }
    while (ctype_space(*p)) p++;
    return u(p);
}

// __x87id 0x450db6: 1/0 and -(1/0) compared (the same on a 287), then FNINIT and the given control word. 3 (a 387+).
uint32_t x87id(uint16_t cw) {
    uint16_t sw;
#if defined(_MSC_VER)
    __asm {
        _emit 0x9b    // finit
        _emit 0xdb
        _emit 0xe3
        _emit 0xd9    // fld1
        _emit 0xe8
        _emit 0xd9    // fldz
        _emit 0xee
        _emit 0xde    // fdivp st(1), st
        _emit 0xf9
        _emit 0xd9    // fld st(0)
        _emit 0xc0
        _emit 0xd9    // fchs
        _emit 0xe0
        _emit 0xde    // fcompp
        _emit 0xd9
        _emit 0xdf    // fnstsw ax
        _emit 0xe0
        mov sw, ax
        _emit 0x9b    // finit
        _emit 0xdb
        _emit 0xe3
        fldcw cw
    }
#else
    __asm__ volatile(
        ".byte 0x9b, 0xdb, 0xe3\n\t"   // finit
        ".byte 0xd9, 0xe8\n\t"         // fld1
        ".byte 0xd9, 0xee\n\t"         // fldz
        ".byte 0xde, 0xf9\n\t"         // fdivp st(1), st
        ".byte 0xd9, 0xc0\n\t"         // fld st(0)
        ".byte 0xd9, 0xe0\n\t"         // fchs
        ".byte 0xde, 0xd9\n\t"         // fcompp
        ".byte 0xdf, 0xe0\n\t"         // fnstsw ax
        "mov %%ax, %0\n\t"
        ".byte 0x9b, 0xdb, 0xe3\n\t"   // finit
        "fldcw %1"
        : "=m"(sw) : "m"(cw) : "eax", "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
#endif
    return (sw & 0x4000) ? 2 : 3;               // (sahf; je: ZF = C3 -> equal -> a 287)
}

// init routine 0x44f026 (priority 2): with no FPU type yet (0x45c9ac), 0x45c9ad = 0, FNINIT; a control word whose high
// byte is 3 means an FPU: __init_80x87 (the spawn save / restore hooks only when 0x45c9ad != 0 -- it is 0 here --
// then __x87id with the default control word 0x45c9e0 = 0x127f); unless 0x45c954 forbids it, 0x45c9ac / 0x45c9ad = the
// type (3).
void init_fpu() {
    if (G8(0x45c9ac)) return;
    G8(0x45c9ad) = 0;
    uint16_t cw;
#if defined(_MSC_VER)
    __asm {
        fninit
        fnstcw cw
    }
#else
    __asm__ volatile("fninit\n\tfnstcw %0" : "=m"(cw));
#endif
    uint8_t dl = 0, dh = 0;
    if ((cw >> 8) == 3) {
        if (G8(0x45c9ad)) { G32(0x45c9d8) = 0x44efe2; G32(0x45c9dc) = 0x44efe7; }
        const uint8_t t = (uint8_t)x87id(G16(0x45c9e0));
        dl = dh = t;
    }
    if (!G8(0x45c954)) { G8(0x45c9ac) = dl; G8(0x45c9ad) = dh; }
}

// init routine 0x44c9c8 (priority 3): the Pentium FDIV check (a 387+ only): 4195835 - 4195835 / 3145727 * 3145727
// above 0x45b104's tiny constant -> bit 0 of 0x45c564 (the x87 maths divide through the checked stubs).
void init_fdiv_check() {
    if (G8(0x45c9ad) < 3) return;
    static const uint64_t x = 0x4150017ec0000000ull, y = 0x4147ffff80000000ull;   // 4195835.0, 3145727.0
    uint16_t sw;
#if defined(_MSC_VER)
    __asm {
        fld qword ptr [x]
        _emit 0xd9    // fld st(0)
        _emit 0xc0
        fld qword ptr [y]
        _emit 0xd9    // fxch st(1)
        _emit 0xc9
        _emit 0xd8    // fdiv st, st(1)
        _emit 0xf1
        _emit 0xde    // fmulp st(1), st
        _emit 0xc9
        _emit 0xde    // fsubp st(1), st
        _emit 0xe9
        mov eax, 0x45b104
        fcomp qword ptr [eax]
        fnstsw ax
        mov sw, ax
    }
#else
    __asm__ volatile(
        "fldl %1\n\t"
        ".byte 0xd9, 0xc0\n\t"         // fld st(0)
        "fldl %2\n\t"
        ".byte 0xd9, 0xc9\n\t"         // fxch st(1)
        ".byte 0xd8, 0xf1\n\t"         // fdiv st, st(1)
        ".byte 0xde, 0xc9\n\t"         // fmulp st(1), st
        ".byte 0xde, 0xe9\n\t"         // fsubp st(1), st
        "mov $0x45b104, %%eax\n\t"
        "fcompl (%%eax)\n\t"
        "fnstsw %%ax\n\t"
        "mov %%ax, %0"
        : "=m"(sw) : "m"(x), "m"(y) : "eax", "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
#endif
    // (sahf; jbe: CF = C0, ZF = C3 -- above when neither)
    if (!(sw & 0x0100) && !(sw & 0x4000)) G8(0x45c564) |= 1;
}

// init routine __mbinit 0x455fb1 (priority 32): the OEM code page has lead bytes -> MBCS handling on (0x45cd2c)
void init_mbcs() {
    if (os_code_page_has_lead_bytes()) G32(0x45cd2c) = 1;
}

// init routine 0x453fb6 (priority 32): stderr unbuffered (its flags' high byte: & 0xf8 | 4), then every stream with
// flags in __iob (0x45ca54, 0x1a each) put on the open list (0x4a606c) in an 8-byte node {next, FILE*} (malloc, twice,
// then "Not enough memory" via __fatal_runtime_error); the free list (0x4a6064) = 0.
void init_streams() {
    G8(0x45ca95) = G8(0x45ca95) & 0xf8;
    G8(0x45ca95) = G8(0x45ca95) | 4;
    uint32_t fp = 0x45ca54;
    while (G32(fp + 0xc)) {
        uint32_t node = watcall(game::malloc_addr, 8);
        if (!node) node = watcall(game::malloc_addr, 8);
        if (!node) watcall(game::__fatal_runtime_error_addr, 0x45b590, 1);
        G32(node + 4) = fp;
        G32(node) = G32(0x4a606c);
        G32(0x4a606c) = node;
        fp += 0x1a;
    }
    G32(0x4a6064) = 0;
}

bool g_unknown_init;
void run_init_routine(uint32_t fn, uint32_t limit) {
    switch (fn) {
    case 0x433b56: case 0x446640: break;                       // crt_null_init_rtn, a bare ret
    case 0x44f026: init_fpu(); break;
    case 0x44c9c8: init_fdiv_check(); break;
    case 0x455fb1: init_mbcs(); break;
    case 0x453fb6: init_streams(); break;
    case 0x454c30: case 0x4534b9: watcall(fn, fn, limit); break;  // __setenvp, __setEFGfmt: rewritten
    default:
        g_unknown_init = true;
        logf("start-up: the init table names 0x%x, which the native start-up doesn't know", fn);
        watcall(fn, fn, limit);                                 // (trapped: reported)
    }
}

// __InitRtns 0x44f8f0: the init table (0x45ce34..0x45ce64, 6 bytes {done = 2, priority, routine}) by priority up to
// limit, lowest first (the last of equals first); each marked done.
void init_rtns(uint8_t limit) {
    uint8_t* const lo = (uint8_t*)0x45ce34;
    uint8_t* const hi = (uint8_t*)0x45ce64;
    for (;;) {
        uint8_t* best = hi;
        uint8_t prio = limit;
        for (uint8_t* e = lo; e < hi; e += 6)
            if (e[0] != 2 && e[1] <= prio) { best = e; prio = e[1]; }
        if (best == hi) return;
        const uint32_t fn = *(uint32_t*)(best + 2);
        if (fn) run_init_routine(fn, limit);
        best[0] = 2;
    }
}

// __AllocInitThreadData 0x44f61c (the block on the start-up's stack, so no calloc): rand's seed 1 (+0xc), the thread
// id (+0xda).
uint8_t* alloc_init_thread_data(uint8_t* td) {
    if (!td) {
        td = (uint8_t*)watcall(game::calloc_addr, 1, G32(0x45ca3c));
        if (td) td[0x52] = 1;
    }
    if (td) {
        *(uint32_t*)(td + 0xc) = 1;
        *(uint32_t*)(td + 0xda) = GetCurrentThreadId();
    }
    return td;
}

// __NTInit 0x44c648 (not a DLL): the thread data, the POSIX handles, the environment, the program's path
// (_LpPgmName 0x45c92c) and arguments (_LpCmdLine 0x45c928), the OS version (0x45c95f / 0x45c960 / 0x45c961).
void nt_init(uint8_t* td_block) {
    G32(0x4a5e24) = 0;
    uint8_t* td = alloc_init_thread_data(td_block);
    G32(0x4a5e28) = u(td);
    watcall(game::__initPOSIXHandles_addr);
    G32(0x45c959) = u(os_env_block());
    char path[0x104];
    ((uint32_t(__stdcall*)(uint32_t, char*, uint32_t))game::GetModuleFileNameA_addr)(0, path, 0x104);
    G32(0x45c92c) = watcall(game::strdup_addr, u(path));
    G32(0x45c928) = skip_program(watcall(game::strdup_addr, u(os_command_line())));
    const uint32_t v = os_version(), hi = (v >> 16) & 0xffff;
    G16(0x45c961) = (uint16_t)v;
    G8(0x45c95f) = (uint8_t)(hi >> 8);
    G8(0x45c960) = (uint8_t)(hi & 0xf);
}

// __sig_init_tls 0x44b941: the default signal table (0x45c5c8..0x45c628) into the thread data's (+0x60..+0xc0)
void sig_init_tls() {
    for (uint32_t i = 8; i != 0x68; i += 8) {
        uint8_t* td = (uint8_t*)watcall(G32(0x45c630));
        memcpy(td + i + 0x58, (const void*)(0x45c5c0 + i), 8);
    }
}

// __NTMainInit 0x44c76f: __NTInit, (the runtime's SEH filter: NOT installed -- see below), the signal table, the
// stack's low end into the thread data (+0: what __CHK checks against), the rest of the init routines.
//   __NewExceptionFilter would chain an SEH record on the start-up's stack whose handler (0x44b98c, original code)
//   turns faults into signals. The exe's own vectored handler reports any fault instead, and the thread data's
//   record pointer (+0x54) stays 0, which __DoneExceptionFilter (rewritten) skips.
void nt_main_init(uint8_t* td_block) {
    os_module_handle();
    nt_init(td_block);
    const uint32_t sig_init = G32(0x45c670);
    if (sig_init == 0x44b941) sig_init_tls();
    else watcall(sig_init);
#if defined(_WIN32)
    const uint32_t stack_low = __readfsdword(8);
#else
    const uint32_t stack_low = plat::os::stack_limit();         // (the game stack's low end: see main)
#endif
    *(uint32_t*)watcall(G32(0x45c630)) = stack_low;
    init_rtns(0xff);
}

// _wstart_ 0x44bdcc + __WinMainStartup 0x44f2ea: WinMain's address kept (0x4a5e68), the priority-1 init routines,
// the thread data on this stack, __NTMainInit, the stack-reserve pointer (0x45c944: ESP, BM95 reserves none),
// __init_amblksiz, the command line past the program's name, WinMain(hInstance 0x400000, 0, it, SW_SHOWDEFAULT), and
// exit() with what it returns. Never returns.
__declspec(noinline) void native_start(uint32_t winmain) {
    G32(0x4a5e68) = winmain;
    init_rtns(1);
    const uint32_t td_size = (G32(0x45ca3c) + 3) & ~3u;
    uint8_t* td = (uint8_t*)_alloca(td_size);
    watcall(game::memset_addr, u(td), 0, G32(0x45ca3c));       // (the size itself: the rounding's 2 bytes stay as they were)
    nt_main_init(td);
    const uint32_t reserve = (G32(0x45c940) + 3) & ~3u;
    const uint32_t avail = watcall(game::stackavail_addr);
    uint32_t esp_now;
#if defined(_MSC_VER)
    __asm mov esp_now, esp
#else
    __asm__ volatile("mov %%esp, %0" : "=rm"(esp_now));
#endif
    G32(0x45c944) = reserve < avail ? esp_now : reserve;      // (reserve is 0: no stack set aside)
    watcall(game::__init_amblksiz_addr);
    const uint32_t cmd = skip_program(watcall(game::strdup_addr, u(os_command_line())));
    typedef uint32_t(__stdcall * WinMain_f)(uint32_t, uint32_t, uint32_t, uint32_t);
    const uint32_t r = ((WinMain_f)G32(0x4a5e68))(os_module_handle(), 0, cmd, 10);
    watcall(game::exit_addr, r);
    for (;;) Sleep(INFINITE);
}

// ---- the image ----------------------------------------------------------------------------------------------------
uint32_t g_size;               // SizeOfImage
bool g_check, g_verbose, g_relaunched;
uint32_t g_trap_test;
std::vector<uint8_t> g_file;   // BM95.EXE as read
IMAGE_NT_HEADERS* file_nt() { return (IMAGE_NT_HEADERS*)(g_file.data() + ((IMAGE_DOS_HEADER*)g_file.data())->e_lfanew); }

const char* check_file() {
    if (g_file.size() < 0x400 || ((IMAGE_DOS_HEADER*)g_file.data())->e_magic != IMAGE_DOS_SIGNATURE) return "not an exe";
    const uint32_t pe = ((IMAGE_DOS_HEADER*)g_file.data())->e_lfanew;
    if (pe + sizeof(IMAGE_NT_HEADERS) > g_file.size() || file_nt()->Signature != IMAGE_NT_SIGNATURE) return "not a PE exe";
    IMAGE_NT_HEADERS* nt = file_nt();
    if (nt->FileHeader.TimeDateStamp != k_timestamp) return "not Atomic Bomberman 1.0's BM95.EXE (its PE time stamp differs)";
    if (nt->OptionalHeader.ImageBase != k_base || nt->OptionalHeader.SizeOfImage < k_iat_hi - k_base) return "an unexpected layout";
    return 0;
}

uint8_t* text_byte(uint32_t a) { return (uint8_t*)a; }
const uint8_t* file_byte(uint32_t a) { return g_file.data() + (a - k_text_lo) + 0x400; }   // BEGTEXT: file 0x400

bool map_image(std::string& err) {
    IMAGE_NT_HEADERS* nt = file_nt();
    g_size = nt->OptionalHeader.SizeOfImage;
    uint8_t* base = (uint8_t*)VirtualAlloc((void*)k_base, g_size, MEM_COMMIT, PAGE_EXECUTE_READWRITE);   // (reserved)
    if (!base) base = (uint8_t*)VirtualAlloc((void*)k_base, g_size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (base != (uint8_t*)k_base) {
        char b[128];
        sprintf(b, "0x%x isn't free in this process (error %lu)", k_base, GetLastError());
        err = b;
        return false;
    }
    if (nt->OptionalHeader.SizeOfHeaders > g_file.size() || nt->OptionalHeader.SizeOfHeaders > g_size) { err = "bad headers"; return false; }
    memcpy(base, g_file.data(), nt->OptionalHeader.SizeOfHeaders);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        // .bss: zero (committed pages are). Watcom gives it a raw size (0x48200) at file offset 0, which Windows'
        // loader ignores for uninitialised data -- copying it would fill .bss with the file's first bytes.
        if (!s[i].SizeOfRawData || !s[i].PointerToRawData || (s[i].Characteristics & IMAGE_SCN_CNT_UNINITIALIZED_DATA))
            continue;
        if ((uint64_t)s[i].PointerToRawData + s[i].SizeOfRawData > g_file.size() ||
            (uint64_t)s[i].VirtualAddress + s[i].SizeOfRawData > g_size) { err = "a section outside the file or image"; return false; }
        memcpy(base + s[i].VirtualAddress, g_file.data() + s[i].PointerToRawData, s[i].SizeOfRawData);
    }
    DWORD old;
    VirtualProtect(base, 0x1000, PAGE_READONLY, &old);                                        // the headers
    VirtualProtect(base + (k_static_lo - k_base), g_size - (k_static_lo - k_base), PAGE_READWRITE, &old);  // data, IAT
    return true;
}

// ---- the import table: every slot a trap, then the platform API fills its own -----------------------------------
std::vector<std::string> g_import_names;
uint8_t* g_import_stubs;
struct Slot { uint32_t* at; uint32_t index; };
std::vector<Slot> g_slots;

void trap_report(const std::string& what, const std::string& detail);

extern "C" void __cdecl import_trapped(uint32_t idx, uint32_t caller) {
    char b[512];
    _snprintf(b, sizeof b, "the original import %s was reached (called from %s)",
              idx < g_import_names.size() ? g_import_names[idx].c_str() : "?",
              caller >= k_base && caller < k_base + g_size ? describe(caller).c_str() : "the port");
    b[sizeof b - 1] = 0;
    trap_report(b, "");
}

bool fill_iat_traps() {
    uint8_t* base = (uint8_t*)k_base;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    g_import_stubs = (uint8_t*)VirtualAlloc(0, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!g_import_stubs) return false;
    uint8_t* sp = g_import_stubs;
    for (IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++) {
        IMAGE_THUNK_DATA* names = (IMAGE_THUNK_DATA*)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA* slots = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            char nm[160];
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                _snprintf(nm, sizeof nm, "%s!#%u", (const char*)base + d->Name, (unsigned)IMAGE_ORDINAL(names->u1.Ordinal));
            else
                _snprintf(nm, sizeof nm, "%s!%s", (const char*)base + d->Name, ((IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData))->Name);
            nm[sizeof nm - 1] = 0;
            const uint32_t idx = (uint32_t)g_import_names.size();
            g_import_names.push_back(nm);
            if (sp + 16 > g_import_stubs + 0x10000) return false;
            sp[0] = 0x68; *(uint32_t*)(sp + 1) = idx;                                         // push idx
            sp[5] = 0xe8; *(int32_t*)(sp + 6) = (int32_t)((uint8_t*)import_trapped - (sp + 10)); // call import_trapped
            sp[10] = 0xcc;
            slots->u1.Function = (DWORD)u(sp);
            g_slots.push_back({(uint32_t*)&slots->u1.Function, idx});
            sp += 16;
        }
    }
    DWORD old;
    VirtualProtect(g_import_stubs, 0x10000, PAGE_EXECUTE_READ, &old);
    return true;
}
bool is_trap_stub(uint32_t v) { return v >= u(g_import_stubs) && v < u(g_import_stubs) + 0x10000; }

// The end: the hook DLL reports at DLL_PROCESS_DETACH (the game's ExitProcess, after the rewritten exit / fini path,
// or session.cpp's own at the end of a replay). An exe's TLS callback gets the same call at the same point.
bool g_attached;
#if defined(_WIN32)
void NTAPI tls_callback(PVOID, DWORD reason, PVOID) {
    if (reason == DLL_PROCESS_DETACH && g_attached) bmport_detach();
}
#else
void exit_hook() {
    if (g_attached) bmport_detach();
}
#endif

// ---- the trap: the code section int 3, but for the hooks, the kept data, the thunks and the loader's stubs --------
enum : uint8_t { B_FREE, B_HOOK, B_KEPT, B_THUNK, B_STUB, B_ISLAND };
std::vector<uint8_t> g_class;   // per code byte
inline uint8_t& cls(uint32_t a) { return g_class[a - k_text_lo]; }
std::vector<bool> g_entry;      // per code byte: a function entry (functions.csv, a hook, a stub)
inline bool entry_at(uint32_t a) { return g_entry[a - k_text_lo]; }
struct Written { uint32_t at; std::vector<uint8_t> bytes; std::string what; };
std::vector<Written> g_written; // the stubs and islands as written
int g_hooks;

bool free_run(uint32_t a, uint32_t n, uint32_t own_entry) {
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t b = a + i;
        if (b < k_text_lo || b >= k_text_hi || cls(b) != B_FREE) return false;
        if (entry_at(b) && b != own_entry) return false;
    }
    return true;
}

std::vector<uint8_t> jmp_bytes(uint32_t from, uint32_t to) {
    std::vector<uint8_t> v(5);
    v[0] = 0xe9;
    *(int32_t*)&v[1] = (int32_t)(to - (from + 5));
    return v;
}

bool trap_text(std::string& err) {
    g_class.assign(k_text_hi - k_text_lo, B_FREE);
    g_entry.assign(k_text_hi - k_text_lo, false);
    for (const GameFn& f : k_fns)
        if (f.entry >= k_text_lo && f.entry < k_text_hi) g_entry[f.entry - k_text_lo] = true;
    // the hooks port.cpp (and bmport.cpp) installed
    const uint32_t* hooks;
    const int nh = jmp_hook_list(&hooks);
    for (int i = 0; i < nh; i++) {
        const uint32_t a = hooks[i];
        if (a < k_text_lo || a + 5 > k_text_hi || *text_byte(a) != 0xe9) { err = "a hook outside the code: " + describe(a); return false; }
        for (uint32_t k = 0; k < 5; k++) {
            if (cls(a + k) != B_FREE) { err = "two hooks overlap at " + describe(a + k); return false; }
            cls(a + k) = B_HOOK;
        }
        g_entry[a - k_text_lo] = true;
    }
    g_hooks = nh;
    // the kept data, as the file has it
    for (const Kept& k : k_kept)
        for (uint32_t a = k.lo; a < k.hi; a++) {
            if (cls(a) != B_FREE) { err = std::string("kept data under a hook: ") + k.what; return false; }
            if (*text_byte(a) != *file_byte(a)) { err = std::string("kept data changed before the trap: ") + k.what; return false; }
            cls(a) = B_KEPT;
        }
    // the import thunks: each `jmp dword ptr [slot]` into the import table
    for (uint32_t a = k_thunks_lo; a < k_thunks_hi; a += 6) {
        const uint32_t slot = *(const uint32_t*)file_byte(a + 2);
        if (file_byte(a)[0] != 0xff || file_byte(a)[1] != 0x25 || slot < k_iat_lo || slot >= k_iat_hi) {
            err = "the import thunks aren't all `jmp [IAT]`: " + describe(a);
            return false;
        }
        for (uint32_t k = 0; k < 6; k++) {
            if (cls(a + k) != B_FREE) { err = "an import thunk under a hook: " + describe(a); return false; }
            cls(a + k) = B_THUNK;
        }
    }
    for (const Stub& s : k_stubs) g_entry[s.at - k_text_lo] = true;
    // the stubs' bytes (and the islands for those with no room for a 5-byte jump)
    g_written.clear();
    for (const Stub& s : k_stubs) {
        if (cls(s.at) != B_FREE) { err = std::string("a stub's address is taken: ") + s.what; return false; }
        std::vector<uint8_t> bytes;
        if (s.kind == STUB_RET) {
            bytes = {0xc3};
        } else {
            const uint32_t to = s.kind == STUB_JMP_GAME ? s.target : u(s.native);
            if (free_run(s.at, 5, s.at)) {
                bytes = jmp_bytes(s.at, to);
            } else if (free_run(s.at, 2, s.at)) {
                // a short jump to a 5-byte island in the int 3 nearby (off every entry, so a stray call still traps)
                uint32_t island = 0;
                for (int d = -128; d <= 127 && !island; d++) {
                    const uint32_t c = s.at + 2 + d;
                    if (c + 5 <= s.at || c >= s.at + 2)
                        if (free_run(c, 5, 0)) island = c;
                }
                if (!island) { err = std::string("no room near a stub: ") + s.what; return false; }
                for (uint32_t k = 0; k < 5; k++) cls(island + k) = B_ISLAND;
                g_written.push_back({island, jmp_bytes(island, to), std::string("island for ") + describe(s.at)});
                bytes = {0xeb, (uint8_t)(int8_t)(island - (s.at + 2))};
            } else {
                err = std::string("no room for a stub: ") + s.what;
                return false;
            }
        }
        for (uint32_t k = 0; k < bytes.size(); k++) {
            if (!free_run(s.at + k, 1, s.at)) { err = std::string("a stub overlaps: ") + s.what; return false; }
            cls(s.at + k) = B_STUB;
        }
        g_written.push_back({s.at, bytes, s.what});
    }
    // the trap: everything else int 3
    DWORD old;
    VirtualProtect((void*)k_text_lo, k_text_hi - k_text_lo, PAGE_EXECUTE_READWRITE, &old);
    for (uint32_t a = k_text_lo; a < k_text_hi; a++) {
        const uint8_t c = cls(a);
        if (c == B_KEPT || c == B_THUNK) *text_byte(a) = *file_byte(a);      // (the thunks: their file bytes, checked)
        else if (c != B_HOOK) *text_byte(a) = 0xcc;
    }
    for (const Written& w : g_written) memcpy(text_byte(w.at), w.bytes.data(), w.bytes.size());
    VirtualProtect((void*)k_text_lo, k_text_hi - k_text_lo, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)k_text_lo, k_text_hi - k_text_lo);
    return true;
}

// ---- reaching original code ---------------------------------------------------------------------------------------
volatile LONG g_trapped;
void trap_report(const std::string& what, const std::string& detail) {
    if (InterlockedExchange(&g_trapped, 1)) for (;;) Sleep(INFINITE);   // (one report; other threads stop here)
    logf("TRAP: %s", what.c_str());
    if (!detail.empty()) logf("TRAP: %s", detail.c_str());
    log_flush();
    if (g_check) {
        printf("TRAP: %s\n%s%s", what.c_str(), detail.c_str(), detail.empty() ? "" : "\n");
        fflush(stdout);
        ExitProcess(3);
    }
    bmport_detach();
    std::string text = "Original game code was reached -- a part of Atomic Bomberman the port hasn't rewritten.\n\n" + what +
                       "\n\nThe game has to stop. bmport.log in the game's folder has the details.";
    MessageBoxA(0, text.c_str(), "bmport", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    ExitProcess(3);
}

// The report for code reached at `at` (an int 3 in the code section: original code; anything else: an exception with
// that code), from the registers there. Both OSes' handlers come here.
struct TrapRegs { uint32_t eax, ebx, ecx, edx, esi, edi, ebp, esp; };
void trap_at(uint32_t at, uint32_t code, const TrapRegs& c) {
    const uint32_t* sp = (const uint32_t*)c.esp;
    char what[512], detail[512];
    if (code == EXCEPTION_BREAKPOINT && at >= k_text_lo && at < k_text_hi) {
        const GameFn* f = fn_containing(at);
        const bool at_entry = f && f->entry == at;
        const uint32_t caller = sp[0];
        const bool serial = f && (!strcmp(f->module, "comm") || !strncmp(f->name, "modem_", 6) || !strncmp(f->name, "serial_", 7) ||
                                  !strncmp(f->name, "call_", 5));
        _snprintf(what, sizeof what, "%s %s, called from %s%s", at_entry ? "the original function" : "original code inside",
                  describe(at).c_str(),
                  caller >= k_base && caller < k_base + g_size ? describe(caller).c_str() : "the port",
                  serial ? ". (Serial and modem play aren't part of the port: use IPX, which runs over UDP.)" : "");
    } else {
        _snprintf(what, sizeof what, "exception 0x%08lx at %s", (unsigned long)code, describe(at).c_str());
    }
    what[sizeof what - 1] = 0;
    _snprintf(detail, sizeof detail, "eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx edi %08lx ebp %08lx esp %08lx; "
              "stack %08x %08x %08x %08x %08x %08x %08x %08x", (unsigned long)c.eax, (unsigned long)c.ebx,
              (unsigned long)c.ecx, (unsigned long)c.edx, (unsigned long)c.esi, (unsigned long)c.edi, (unsigned long)c.ebp,
              (unsigned long)c.esp, sp[0], sp[1], sp[2], sp[3], sp[4], sp[5], sp[6], sp[7]);
    detail[sizeof detail - 1] = 0;
    trap_report(what, detail);
}

#if defined(_WIN32)
LONG CALLBACK trap_handler(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    const uint32_t at = u(r->ExceptionAddress);
    if (at < k_base || at >= k_base + g_size) return EXCEPTION_CONTINUE_SEARCH;
    const CONTEXT* c = e->ContextRecord;
    trap_at(at, r->ExceptionCode, TrapRegs{c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp});
    return EXCEPTION_CONTINUE_SEARCH;
}
void install_trap_handler() { AddVectoredExceptionHandler(1, trap_handler); }
#else
// SIGTRAP from an int 3 (si_code SI_KERNEL: EIP is past it), or a fault. Inside the image: the trap's report (it ends
// the program). Elsewhere: the crash logged as bmport.cpp's Windows report does, then the default action.
void trap_signal(int sig, siginfo_t* si, void* ctx) {
    const greg_t* g = ((ucontext_t*)ctx)->uc_mcontext.gregs;
    const TrapRegs regs{(uint32_t)g[REG_EAX], (uint32_t)g[REG_EBX], (uint32_t)g[REG_ECX], (uint32_t)g[REG_EDX],
                        (uint32_t)g[REG_ESI], (uint32_t)g[REG_EDI], (uint32_t)g[REG_EBP], (uint32_t)g[REG_ESP]};
    const bool int3 = sig == SIGTRAP && si->si_code == SI_KERNEL;
    const uint32_t at = (uint32_t)g[REG_EIP] - (int3 ? 1 : 0);
    const uint32_t code = sig == SIGTRAP ? EXCEPTION_BREAKPOINT : sig == SIGILL ? EXCEPTION_ILLEGAL_INSTRUCTION
                          : sig == SIGFPE ? (si->si_code == FPE_INTDIV || si->si_code == FPE_INTOVF ? EXCEPTION_INT_DIVIDE_BY_ZERO
                                                                                                  : EXCEPTION_FLT_INVALID_OPERATION)
                                          : EXCEPTION_ACCESS_VIOLATION;
    if (at >= k_base && at < k_base + g_size) trap_at(at, code, regs);   // (doesn't return)
    const char* check = port_current_check();
    logf("CRASH: signal %d (as exception 0x%08x) at 0x%08x (thread %lu)%s%s; eax %08x ebx %08x ecx %08x edx %08x esi %08x "
         "edi %08x ebp %08x esp %08x", sig, code, at, (unsigned long)GetCurrentThreadId(), check ? " during the shadow check of " : "",
         check ? check : "", regs.eax, regs.ebx, regs.ecx, regs.edx, regs.esi, regs.edi, regs.ebp, regs.esp);
    if (sig == SIGSEGV || sig == SIGBUS) logf("CRASH: at address 0x%08x", (uint32_t)(uintptr_t)si->si_addr);
    const uint32_t* sp = (const uint32_t*)regs.esp;
    char line[256] = "CRASH: stack:";
    for (int i = 0; i < 12; i++) sprintf(line + strlen(line), " %08x", sp[i]);
    logf("%s", line);
    log_flush();
    signal(sig, SIG_DFL);                                    // (returning re-runs the instruction: the default action)
    if (si->si_code <= 0) raise(sig);                        // (a signal sent, not a fault: raised again)
}
void install_trap_handler() {
    static uint8_t alt[256 * 1024];                          // (a stack overflow still gets its report)
    stack_t ss = {};
    ss.ss_sp = alt;
    ss.ss_size = sizeof alt;
    sigaltstack(&ss, 0);
    struct sigaction sa = {};
    sa.sa_sigaction = trap_signal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (int sig : {SIGTRAP, SIGSEGV, SIGILL, SIGFPE, SIGBUS}) sigaction(sig, &sa, 0);
}
#endif

// ---- --check: the original start-up against the native one ---------------------------------------------------------
struct Ctx { uint32_t ebx, esi, edi, ebp, esp, eip; };
#if defined(_MSC_VER)
__declspec(naked) int __cdecl ctx_save(Ctx*) {
    __asm {
        mov eax, [esp + 4]
        mov [eax], ebx
        mov [eax + 4], esi
        mov [eax + 8], edi
        mov [eax + 12], ebp
        lea ecx, [esp + 4]
        mov [eax + 16], ecx
        mov ecx, [esp]
        mov [eax + 20], ecx
        xor eax, eax
        ret
    }
}
__declspec(naked) void __cdecl ctx_jump(Ctx*) {
    __asm {
        mov eax, [esp + 4]
        mov ebx, [eax]
        mov esi, [eax + 4]
        mov edi, [eax + 8]
        mov ebp, [eax + 12]
        mov esp, [eax + 16]
        mov ecx, [eax + 20]
        mov eax, 1
        jmp ecx
    }
}
#else
__attribute__((naked, noinline, returns_twice)) int __cdecl ctx_save(Ctx*) {
    __asm__ volatile(
        "mov 4(%esp), %eax\n\t"
        "mov %ebx, (%eax)\n\t"
        "mov %esi, 4(%eax)\n\t"
        "mov %edi, 8(%eax)\n\t"
        "mov %ebp, 12(%eax)\n\t"
        "lea 4(%esp), %ecx\n\t"
        "mov %ecx, 16(%eax)\n\t"
        "mov (%esp), %ecx\n\t"
        "mov %ecx, 20(%eax)\n\t"
        "xor %eax, %eax\n\t"
        "ret");
}
__attribute__((naked, noinline, noreturn)) void __cdecl ctx_jump(Ctx*) {
    __asm__ volatile(
        "mov 4(%esp), %eax\n\t"
        "mov (%eax), %ebx\n\t"
        "mov 4(%eax), %esi\n\t"
        "mov 8(%eax), %edi\n\t"
        "mov 12(%eax), %ebp\n\t"
        "mov 16(%eax), %esp\n\t"
        "mov 20(%eax), %ecx\n\t"
        "mov $1, %eax\n\t"
        "jmp *%ecx");
}
#endif

// FS:[0] (the SEH chain head) around the start-ups. Windows: the TEB's. Linux: the TEB --check makes for the original
// start-up (an LDT segment in FS while it runs, see run_original_startup); none otherwise (0).
#if defined(_WIN32)
uint32_t seh_head() { return __readfsdword(0); }
void set_seh_head(uint32_t v) { __writefsdword(0, v); }
#else
uint32_t* g_teb;                                             // while FS is on it
uint32_t seh_head() { return g_teb ? g_teb[0] : 0; }
void set_seh_head(uint32_t v) { if (g_teb) g_teb[0] = v; }
// a TEB for the original start-up: [0] the SEH chain (-1: none), [4] the stack's top, [8] its limit (what the native
// start-up reads, plat::os::stack_limit), [0x18] itself; FS on it through LDT entry 1. False: modify_ldt refused.
uint16_t g_fs_saved;
bool teb_install(uint32_t stack_top) {
    static uint32_t* teb = (uint32_t*)plat::VirtualAlloc(0, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!teb) return false;
    memset(teb, 0, 0x1000);
    teb[0] = 0xffffffffu;
    teb[1] = stack_top;
    teb[2] = plat::os::stack_limit();
    teb[0x18 / 4] = u(teb);
    teb[0x24 / 4] = GetCurrentThreadId();
    struct user_desc d = {};
    d.entry_number = 1;
    d.base_addr = u(teb);
    d.limit = 0xfff;
    d.seg_32bit = 1;
    d.useable = 1;
    if (syscall(SYS_modify_ldt, 1, &d, sizeof d) != 0) return false;
    const uint16_t sel = (1 << 3) | 4 | 3;                   // LDT entry 1, ring 3
    __asm__ volatile("movw %%fs, %0\n\tmovw %1, %%fs" : "=&r"(g_fs_saved) : "r"(sel) : "memory");
    g_teb = teb;
    return true;
}
void teb_remove() {
    if (!g_teb) return;
    __asm__ volatile("movw %0, %%fs" : : "r"(g_fs_saved) : "memory");
    g_teb = 0;
}
#endif

struct Snapshot {
    std::vector<uint8_t> statics, td;
    uint32_t td_addr = 0, args[4] = {}, seh = 0;
    std::string cmd;
    uint16_t cw = 0;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> heap;   // committed runs of the VirtualAlloc'd regions
};
Snapshot* g_snap;
Ctx g_ctx;
std::vector<std::pair<uint32_t, uint32_t>> g_regions;
typedef void*(__stdcall* VirtualAlloc_f)(void*, SIZE_T, DWORD, DWORD);
VirtualAlloc_f g_va;
void* __stdcall va_recorder(void* at, SIZE_T n, DWORD type, DWORD protect) {
    void* r = g_va(at, n, type, protect);
    if (r && !at) g_regions.push_back({u(r), (uint32_t)n});            // (a new region: reserved, maybe committed)
    return r;
}

uint32_t __stdcall capture_winmain(uint32_t inst, uint32_t prev, uint32_t cmd, uint32_t show) {
    Snapshot& s = *g_snap;
    uint16_t cw;
#if defined(_MSC_VER)
    __asm fnstcw cw
#else
    __asm__ volatile("fnstcw %0" : "=m"(cw));
#endif
    s.cw = cw;
    s.statics.assign((uint8_t*)k_static_lo, (uint8_t*)k_static_hi);
    s.td_addr = G32(0x4a5e28);
    s.td.assign((uint8_t*)s.td_addr, (uint8_t*)s.td_addr + G32(0x45ca3c));   // (the rounding's 2 bytes: stack leftovers)
    s.args[0] = inst; s.args[1] = prev; s.args[2] = cmd; s.args[3] = show;
    s.cmd = (const char*)cmd;
    s.seh = seh_head();
    for (auto& r : g_regions) {
        MEMORY_BASIC_INFORMATION mi;
        for (uint32_t a = r.first; a < r.first + r.second; a = u(mi.BaseAddress) + mi.RegionSize) {
            if (!VirtualQuery((void*)a, &mi, sizeof mi)) break;
            if (mi.State == MEM_COMMIT) s.heap.push_back({a, std::vector<uint8_t>((uint8_t*)a, (uint8_t*)a + mi.RegionSize)});
        }
    }
    ctx_jump(&g_ctx);
    return 0;
}

// the start-up's own imports (traps in the exe) answered as the native start-up answers itself
void fake_startup_imports() {
    static const struct { const char* name; void* fn; } k[] = {
        {"GetModuleHandleA", (void*)fake_GetModuleHandleA}, {"GetEnvironmentStrings", (void*)fake_GetEnvironmentStrings},
        {"GetCommandLineA", (void*)fake_GetCommandLineA}, {"GetVersion", (void*)fake_GetVersion},
        {"GetCPInfo", (void*)fake_GetCPInfo}, {"GetCurrentThreadId", (void*)fake_GetCurrentThreadId},
    };
    for (const auto& e : k) iat_patch("kernel32.dll", e.name, e.fn);
}
// the import table as it was (every slot), around a run
struct IatSave {
    std::vector<uint8_t> bytes;
    IatSave() : bytes((uint8_t*)k_iat_lo, (uint8_t*)k_iat_hi) {}
    ~IatSave() { memcpy((void*)k_iat_lo, bytes.data(), bytes.size()); }
};

void release_regions() {
    for (auto& r : g_regions) plat::VirtualFree((void*)r.first, 0, MEM_RELEASE);
    g_regions.clear();
}

// the original start-up, on the mapped code before the trap: _wstart_ would set 0x4a5e68 to WinMain; here it is the
// capture, and __WinMainStartup is called straight
// (false: it couldn't run here -- Linux without modify_ldt)
bool run_original_startup(Snapshot& s) {
    IatSave iat;
    g_snap = &s;
    fake_startup_imports();
    g_va = (VirtualAlloc_f)iat_patch("kernel32.dll", "VirtualAlloc", (void*)va_recorder);
    G32(0x4a5e68) = u(capture_winmain);
#if !defined(_WIN32)
    uint32_t top;
    __asm__ volatile("mov %%esp, %0" : "=r"(top));
    if (!teb_install((top + 0xfff) & ~0xfffu)) return false;
#endif
    const uint32_t seh = seh_head();
    if (ctx_save(&g_ctx) == 0) {
        watcall(0x44f2ea);
        printf("the original start-up returned without calling WinMain\n");
    }
    set_seh_head(seh);
#if !defined(_WIN32)
    teb_remove();
#endif
    return true;
}
void run_native_startup(Snapshot& s) {
    IatSave iat;
    g_snap = &s;
    g_va = (VirtualAlloc_f)iat_patch("kernel32.dll", "VirtualAlloc", (void*)va_recorder);
    const uint32_t seh = seh_head();
    if (ctx_save(&g_ctx) == 0) native_start(u(capture_winmain));
    set_seh_head(seh);
}

int compare_startups(const Snapshot& a, const Snapshot& b) {
    int bad = 0;
    printf("start-up, original vs native:\n");
    if (a.statics.empty()) {
        printf("  the original start-up couldn't run here (no LDT segment for its FS: modify_ldt refused): not compared\n");
        return 0;
    }
    // the static data, but for the thread data's pointer and the start-up's ESP (both on the stack)
    auto masked = [](uint32_t addr) { return (addr >= 0x4a5e28 && addr < 0x4a5e2c) || (addr >= 0x45c944 && addr < 0x45c948); };
    int ndiff = 0;
    for (uint32_t i = 0; i < a.statics.size(); i++) {
        const uint32_t addr = k_static_lo + i;
        if (a.statics[i] == b.statics[i] || masked(addr)) continue;
        if (ndiff++ < 12) printf("  static 0x%06x: original 0x%02x, native 0x%02x\n", addr, a.statics[i], b.statics[i]);
    }
    printf("  static data 0x%06x-0x%06x: %s (masked: the thread-data pointer 0x4a5e28 = %08x / %08x, the start-up's "
           "ESP 0x45c944 = %08x / %08x -- stack addresses)\n", k_static_lo, k_static_hi,
           ndiff ? "DIFFERENT" : "identical", a.td_addr, b.td_addr, *(const uint32_t*)&a.statics[0x45c944 - k_static_lo],
           *(const uint32_t*)&b.statics[0x45c944 - k_static_lo]);
    bad += ndiff != 0;
    int tdiff = 0;
    for (uint32_t i = 0; i < a.td.size() && i < b.td.size(); i++) {
        if (a.td[i] == b.td[i] || (i >= 0x54 && i < 0x58)) continue;
        if (tdiff++ < 8) printf("  thread data +0x%02x: original 0x%02x, native 0x%02x\n", i, a.td[i], b.td[i]);
    }
    printf("  thread data (0x%zx bytes): %s (but for +0x54, the runtime's SEH record: original %08x, native %08x -- "
           "the native start-up installs none)\n", a.td.size(), tdiff || a.td.size() != b.td.size() ? "DIFFERENT" : "identical",
           *(const uint32_t*)&a.td[0x54], *(const uint32_t*)&b.td[0x54]);
    bad += tdiff != 0 || a.td.size() != b.td.size();
    bool heap_same = a.heap.size() == b.heap.size();
    size_t heap_bytes = 0;
    for (size_t i = 0; heap_same && i < a.heap.size(); i++) {
        heap_same = a.heap[i].first == b.heap[i].first && a.heap[i].second == b.heap[i].second;
        heap_bytes += a.heap[i].second.size();
    }
    printf("  the heap: %s (%zu committed run(s), %zu bytes, at", heap_same ? "identical" : "DIFFERENT", a.heap.size(), heap_bytes);
    for (auto& h : a.heap) printf(" %08x", h.first);
    printf(" / native at");
    for (auto& h : b.heap) printf(" %08x", h.first);
    printf(")\n");
    bad += !heap_same;
    const bool args_same = !memcmp(a.args, b.args, sizeof a.args) && a.cmd == b.cmd;
    printf("  WinMain(%08x, %u, %08x \"%s\", %u): %s\n", b.args[0], b.args[1], b.args[2], b.cmd.c_str(), b.args[3],
           args_same ? "the same arguments" : "DIFFERENT arguments");
    bad += !args_same;
    printf("  the FPU control word: original %04x, native %04x\n", a.cw, b.cw);
    bad += a.cw != b.cw;
    if (g_unknown_init) { printf("  the init table named a routine the native start-up doesn't know\n"); bad++; }
    return bad;
}

// ---- --check: the stubs called (those that are safe to call outside the game) ------------------------------------
int test_stubs() {
    int bad = 0;
    for (const Stub& s : k_stubs)
        if (s.kind == STUB_RET) watcall(s.at, 0x11, 0x22, 0x33, 0x44);   // (each just returns)
    uint32_t sem[4] = {0, 0, 0x55, 0x66};
    watcall(0x44f4c2, u(sem));
    bad += sem[2] != 0 || sem[3] != 0;
    watcall(0x44f884);                                                         // (no semaphores, no thread list)
    uint32_t spec[4] = {0, 0, 5, 0};
    watcall(0x446803, 'x', u(spec));
    bad += spec[2] != 4;
    bad += watcall(0x451181, 0x1234) != 0;
    printf("  the stubs called: the %d rets, __CloseSemaphore, __FiniSema4s, sscanf's uncget, matherr: %s\n",
           (int)std::count_if(std::begin(k_stubs), std::end(k_stubs), [](const Stub& s) { return s.kind == STUB_RET; }),
           bad ? "WRONG" : "as the originals");
    return bad;
}

// ---- --check: what the loader did -----------------------------------------------------------------------------------
int report_imports() {
    int filled = 0, traps = 0, bad = 0;
    std::string trapped_list;
    for (const Slot& s : g_slots) {
        if (is_trap_stub(*s.at)) { traps++; trapped_list += " " + g_import_names[s.index].substr(g_import_names[s.index].find('!') + 1); }
        else filled++;
    }
    printf("import table: %zu slots; %d filled by the port (the platform API's shims, DirectInputCreateA, DirectDrawCreate, "
           "DirectSoundCreate; duplicates counted per slot), %d left as traps\n", g_slots.size(), filled, traps);
    if (g_verbose) {
        for (const Slot& s : g_slots)
            if (!is_trap_stub(*s.at)) printf("  filled  %-36s -> %08x\n", g_import_names[s.index].c_str(), *s.at);
        printf("  traps: %s\n", trapped_list.c_str());
    }
    // the names the platform API must fill
    static const char* k_must[] = {
        "CloseHandle", "CreateFileA", "CreateMutexA", "DeleteFileA", "DosDateTimeToFileTime", "ExitProcess",
        "FileTimeToDosDateTime", "FileTimeToLocalFileTime", "FindClose", "FindFirstFileA", "FindNextFileA",
        "GetCurrentProcessId", "GetFileAttributesA", "GetFileType", "GetLastError", "GetLocalTime", "GetModuleFileNameA",
        "GetStdHandle", "GetTimeZoneInformation", "GetVersionExA", "GlobalAlloc", "GlobalFree", "LocalFileTimeToFileTime",
        "ReadFile", "SetConsoleCtrlHandler", "SetCurrentDirectoryA", "SetFilePointer", "SetStdHandle", "Sleep",
        "VirtualAlloc", "VirtualFree", "WriteFile", "joyGetDevCapsA", "joyGetNumDevs", "joyGetPosEx", "timeBeginPeriod",
        "timeEndPeriod", "timeGetDevCaps", "timeGetTime", "timeKillEvent", "timeSetEvent", "#2", "#3", "#6", "#9", "#12",
        "#17", "#20", "#21", "#23", "#111", "#115", "#116", "CallNextHookEx", "CreateWindowExA", "DefWindowProcA",
        "DispatchMessageA", "GetActiveWindow", "GetAsyncKeyState", "GetKeyState", "GetSystemMetrics", "GetUpdateRect",
        "LoadCursorA", "LoadIconA", "MessageBoxA", "PeekMessageA", "RegisterClassA", "SetCursor", "SetFocus",
        "SetWindowTextA", "SetWindowsHookExA", "ShowCursor", "TranslateMessage", "UnhookWindowsHookEx", "UpdateWindow",
        "wsprintfA", "GetStockObject", "DirectInputCreateA", "DirectDrawCreate", "DirectSoundCreate",
    };
    int must_ok = 0;
    for (const char* m : k_must) {
        bool seen = false, all = true;
        for (const Slot& s : g_slots) {
            const std::string& n = g_import_names[s.index];
            if (n.substr(n.find('!') + 1) != m) continue;
            seen = true;
            if (is_trap_stub(*s.at)) all = false;
        }
        if (seen && all) must_ok++;
        else { printf("  %s: %s\n", m, seen ? "NOT filled in every slot" : "not imported"); bad++; }
    }
    printf("  the %d imports the rewrites reach (kernel32 32, winmm 9, wsock32 12, user32 23 + gdi32 1, DirectX 3): "
           "%d filled in every slot\n", (int)(sizeof k_must / sizeof k_must[0]), must_ok);
    return bad;
}

int report_text() {
    int bad = 0;
    int hooked = 0, stubbed = 0, thunks = 0, trapped = 0, other = 0;
    std::vector<int> per_module_trapped;
    struct Mod { std::string name; int n; };
    std::vector<Mod> mods;
    std::string trapped_names;
    for (const GameFn& f : k_fns) {
        if (f.entry < k_text_lo || f.entry >= k_text_hi) continue;
        const uint8_t c = cls(f.entry);
        if (c == B_HOOK) hooked++;
        else if (c == B_STUB) stubbed++;
        else if (c == B_THUNK) thunks++;
        else if (*text_byte(f.entry) == 0xcc && c == B_FREE) {
            trapped++;
            auto it = std::find_if(mods.begin(), mods.end(), [&](const Mod& m) { return m.name == f.module; });
            if (it == mods.end()) mods.push_back({f.module, 1}); else it->n++;
            if (g_verbose) trapped_names += std::string("    ") + f.name + " (" + f.module + ")\n";
        } else { other++; printf("  entry %s: neither hooked, stubbed nor trapped\n", describe(f.entry).c_str()); }
    }
    printf("code 0x%06x-0x%06x: %d hooks installed; of the %d function entries in functions.csv: %d hooked, %d loader "
           "stubs, %d import thunks, %d trapped (int 3)%s\n", k_text_lo, k_text_hi, g_hooks, k_nfns, hooked, stubbed,
           thunks, trapped, other ? ", OTHERS" : "");
    printf("  trapped by module:");
    for (auto& m : mods) printf(" %s %d", m.name.empty() ? "?" : m.name.c_str(), m.n);
    printf("\n");
    if (g_verbose) printf("%s", trapped_names.c_str());
    bad += other;
    // every byte accounted for
    uint32_t n_cc = 0, n_bad = 0, n_kept = 0, n_hook = 0, n_thunk = 0, n_stub = 0;
    for (uint32_t a = k_text_lo; a < k_text_hi; a++) {
        const uint8_t c = cls(a);
        if (c == B_FREE) { if (*text_byte(a) == 0xcc) n_cc++; else n_bad++; }
        else if (c == B_KEPT) { n_kept++; if (*text_byte(a) != *file_byte(a)) n_bad++; }
        else if (c == B_THUNK) { n_thunk++; if (*text_byte(a) != *file_byte(a)) n_bad++; }
        else if (c == B_HOOK) n_hook++;
        else n_stub++;
    }
    printf("  bytes: %u int 3, %u hook jumps, %u kept data, %u import thunks, %u loader stubs / islands, %u wrong\n",
           n_cc, n_hook, n_kept, n_thunk, n_stub, n_bad);
    bad += n_bad != 0;
    for (const Kept& k : k_kept) {
        int ptr_bad = 0;
        std::string ptrs;
        for (uint32_t a = k.lo; a + 4 <= k.hi; a++) {                  // code addresses inside the data: hooked?
            const uint32_t v = *(const uint32_t*)a;
            if (v < k_text_lo || v >= k_text_hi || (a - k.lo) % 4 || cls(v) == B_KEPT) continue;
            const uint8_t c = cls(v);
            if (c != B_HOOK && c != B_STUB) { ptr_bad++; ptrs += " " + describe(v); }
        }
        printf("  kept 0x%06x-0x%06x (%3u bytes) as in the file: %s%s\n", k.lo, k.hi, k.hi - k.lo, k.what,
               ptr_bad ? (" -- points at unhooked code:" + ptrs).c_str() : "");
        bad += ptr_bad;
    }
    printf("  import thunks 0x%06x-0x%06x: %u `jmp [IAT slot]`, kept\n", k_thunks_lo, k_thunks_hi, (k_thunks_hi - k_thunks_lo) / 6);
    for (const Written& w : g_written) {
        printf("  stub at %s:", describe(w.at).c_str());
        for (uint8_t b : w.bytes) printf(" %02x", b);
        printf("  %s\n", w.what.c_str());
    }
    // the runtime's pointer tables in the static data: where each points now
    static const struct { uint32_t lo, hi; const char* what; } k_tables[] = {
        {0x45c630, 0x45c684, "the runtime's hooks (thread data, locks, exit hooks)"},
        {0x45c914, 0x45c920, "the semaphore routines"},
        {0x45c9c4, 0x45c9cc, "the serial library's idle / pump hooks"},
        {0x45c9d8, 0x45c9e0, "spawn's FPU save / restore hooks"},
        {0x45ca48, 0x45ca54, "the thread hooks (_beginthread)"},
        {0x45c41c, 0x45c45c, "the modem and serial network drivers"},
    };
    for (const auto& t : k_tables) {
        printf("  %s:", t.what);
        for (uint32_t a = t.lo; a < t.hi; a += 4) {
            const uint32_t v = G32(a);
            if (v < k_text_lo || v >= k_text_hi) { printf(" -"); continue; }
            const uint8_t c = cls(v);
            printf(" %s", c == B_HOOK ? "hook" : c == B_STUB ? "stub" : "TRAP");
        }
        printf("\n");
    }
    return bad;
}

// ---- finding the game -------------------------------------------------------------------------------------------
std::string exe_dir() {
    char p[MAX_PATH];
    GetModuleFileNameA(0, p, MAX_PATH);
    char* s = strrchr(p, PATH_SEP);
    if (s) s[1] = 0;
    return p;
}
bool file_exists(const std::string& p) {
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
std::string full_path(const std::string& p) {
    char b[MAX_PATH], *name;
    return GetFullPathNameA(p.c_str(), MAX_PATH, b, &name) ? b : p;
}
std::string find_game(const std::string& given) {
    auto as_exe = [](const std::string& p) {
        const DWORD a = GetFileAttributesA(p.c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY))
            return p + (p.empty() || p.back() == '\\' || p.back() == '/' ? "" : std::string(1, PATH_SEP)) + "BM95.EXE";
        return p;
    };
    if (!given.empty()) return file_exists(as_exe(given)) ? full_path(as_exe(given)) : "";
    char ini[MAX_PATH];
    GetPrivateProfileStringA("standalone", "game", "", ini, MAX_PATH, (exe_dir() + "bmport.ini").c_str());
    if (ini[0]) return file_exists(as_exe(ini)) ? full_path(as_exe(ini)) : "";
    if (file_exists("BM95.EXE")) return full_path("BM95.EXE");
    if (file_exists(exe_dir() + "BM95.EXE")) return full_path(exe_dir() + "BM95.EXE");
    return "";
}

void fail(const std::string& text) {
    if (g_check) { printf("bmport: %s\n", text.c_str()); return; }
    MessageBoxA(0, text.c_str(), "bmport", MB_OK | MB_ICONERROR);
}

// ---- 0x400000 taken: start again with it reserved -----------------------------------------------------------------
int relaunch(uint32_t size) {
#if !defined(_WIN32)
    (void)size;
    fail("0x400000 isn't free in this process: something else is mapped there");
    return 2;
#else
    SetEnvironmentVariableA("BMPORT_EXE_CHILD", "1");
    STARTUPINFOA si = {sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(0, GetCommandLineA(), 0, 0, TRUE, CREATE_SUSPENDED, 0, 0, &si, &pi)) {
        fail("can't start bmport.exe again with 0x400000 kept free (error " + std::to_string(GetLastError()) + ")");
        return 2;
    }
    HANDLE job = CreateJobObjectA(0, 0);                        // (the child dies with this process)
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
        AssignProcessToJobObject(job, pi.hProcess);
    }
    if (!VirtualAllocEx(pi.hProcess, (void*)k_base, size, MEM_RESERVE, PAGE_NOACCESS)) {
        fail("0x400000 isn't free in a new bmport.exe either (error " + std::to_string(GetLastError()) + ")");
        TerminateProcess(pi.hProcess, 2);
        return 2;
    }
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD rc = 2;
    GetExitCodeProcess(pi.hProcess, &rc);
    return (int)rc;
#endif
}

std::string quote_arg(const std::string& a) {
    return a.find_first_of(" \t") == std::string::npos && !a.empty() ? a : "\"" + a + "\"";
}

}  // namespace

// the TLS callback (an exe's DllMain-like hook at process exit)
#if defined(_WIN32)
#pragma comment(linker, "/INCLUDE:__tls_used")
#pragma comment(linker, "/INCLUDE:_bmport_tls_callback")
#pragma data_seg(".CRT$XLB")
extern "C" PIMAGE_TLS_CALLBACK bmport_tls_callback = tls_callback;
#pragma data_seg()

int main(int argc, char** argv) {
#else
// Linux: main moves to the game's stack (see the top of the file) and runs bmport_main there.
static int bmport_main(int argc, char** argv);
static int g_argc;
static char** g_argv;
static int g_main_rc;
extern "C" __attribute__((used)) void bmport_on_game_stack() { g_main_rc = bmport_main(g_argc, g_argv); }

int main(int argc, char** argv) {
    // the stack: 3 MB below the image as Windows lays a program out (its 1 MB, with room for GCC's frames and for what
    // SDL and the GL driver run on the game's thread), else anywhere the platform API puts memory (below 2 GB)
    const uint32_t k_stack = 0x300000;
    uint8_t* lo = (uint8_t*)plat::VirtualAlloc((void*)0x100000, k_stack, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!lo) lo = (uint8_t*)plat::VirtualAlloc(0, k_stack, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!lo) { fprintf(stderr, "bmport: no memory for the game's stack\n"); return 2; }
    plat::os::set_stack_limit(u(lo));
    g_argc = argc;
    g_argv = argv;
    const uint32_t top = u(lo) + k_stack - 16;
    __asm__ volatile(
        "mov %%esp, %%ebx\n\t"                 // (EBX: kept by the call)
        "mov %0, %%esp\n\t"
        "call bmport_on_game_stack\n\t"
        "mov %%ebx, %%esp"
        : : "r"(top) : "eax", "ebx", "ecx", "edx", "memory", "cc");
    plat::os::set_stack_limit(0);
    return g_main_rc;
}

static int bmport_main(int argc, char** argv) {
#endif
    std::string given, args;
    bool check_given_path = false;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--check") {
            g_check = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') { given = argv[++i]; check_given_path = true; }
        } else if (a == "-v" && g_check) {
            g_verbose = true;
        } else if (a == "--trap-test" && g_check && i + 1 < argc) {
            g_trap_test = strtoul(argv[++i], 0, 16);
        } else if (a == "--game" && i + 1 < argc) {
            given = argv[++i];
        } else if (a == "--") {
            for (i++; i < argc; i++) args += (args.empty() ? "" : " ") + quote_arg(argv[i]);
        } else {
            args += (args.empty() ? "" : " ") + quote_arg(a);
        }
    }
    (void)check_given_path;
#if defined(_WIN32)
    if (g_check && GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_UNKNOWN && AttachConsole(ATTACH_PARENT_PROCESS))
        freopen("CONOUT$", "w", stdout);
#endif
    if (g_check) setvbuf(stdout, 0, _IONBF, 0);

    g_game_path = find_game(given);
#if !defined(_WIN32)
    if (!g_game_path.empty()) g_game_path = plat::path_resolve(g_game_path.c_str());   // (its on-disk spelling, '/')
#endif
    if (g_game_path.empty()) {
        fail(given.empty() ? "BM95.EXE isn't in the current folder or next to bmport.exe (give its folder with --game, or "
                             "[standalone] game= in a bmport.ini next to bmport.exe)"
                           : "no BM95.EXE at " + given);
        return 2;
    }
    {
        FILE* f = fopen(g_game_path.c_str(), "rb");
        if (!f) { fail("can't read " + g_game_path); return 2; }
        fseek(f, 0, SEEK_END);
        g_file.resize((size_t)ftell(f));
        fseek(f, 0, SEEK_SET);
        const size_t got = fread(g_file.data(), 1, g_file.size(), f);
        fclose(f);
        if (got != g_file.size()) { fail("can't read " + g_game_path); return 2; }
    }
    if (const char* why = check_file()) { fail(g_game_path + " is " + why); return 2; }
    const uint32_t size = file_nt()->OptionalHeader.SizeOfImage;
    if (!GetEnvironmentVariableA("BMPORT_EXE_CHILD", 0, 0)) {
        void* probe = VirtualAlloc((void*)k_base, size, MEM_RESERVE, PAGE_NOACCESS);
        if (probe != (void*)k_base) return relaunch(size);
    } else {
        SetEnvironmentVariableA("BMPORT_EXE_CHILD", 0);         // (not in the game's environment)
        g_relaunched = true;
    }
    std::string err;
    if (!map_image(err)) { fail("can't map " + g_game_path + ": " + err); return 2; }

    std::string game_dir = g_game_path.substr(0, g_game_path.find_last_of(PATH_SEP) + 1);
    std::string cmd = quote_arg(g_game_path);
    g_cmdline = cmd + (args.empty() ? "" : " " + args);
    plat::set_program_path(g_game_path.c_str());

    if (!fill_iat_traps()) { fail("can't build the import traps"); return 2; }
    FILE* check_log = 0;
    std::string check_log_path;
    if (g_check) {
        char tmp[MAX_PATH];
        GetTempPathA(MAX_PATH, tmp);
        check_log_path = std::string(tmp) + "bmport-check.log";
        check_log = fopen(check_log_path.c_str(), "w");
        printf("bmport --check %s (%zu bytes, BM95.EXE 1.0, mapped at 0x%x, %u bytes%s)\n", g_game_path.c_str(), g_file.size(),
               k_base, size, g_relaunched ? "; 0x400000 was taken: started again with it reserved" : "; 0x400000 was free");
    } else {
        SetCurrentDirectoryA(game_dir.c_str());
    }
    if (!bmport_attach(game_dir.c_str(), g_check, g_check ? (check_log ? check_log : stdout) : 0)) {
        fail("the port couldn't install itself on " + g_game_path + " (see the log)");
        return 2;
    }
    g_attached = true;
#if !defined(_WIN32)
    plat::os::set_exit_hook(exit_hook);
#endif
    if (!iat_patch("dinput.dll", "DirectInputCreateA", (void*)DirectInputCreateA)) logf("standalone: DINPUT!DirectInputCreateA not imported?");

    if (g_check) {
        int bad = report_imports();
        // the original start-up first, on the code as it is (the hooks in, nothing trapped yet)
        static Snapshot orig, native;
        std::vector<uint8_t> pristine((uint8_t*)k_static_lo, (uint8_t*)k_static_hi);
        uint16_t cw0;
#if defined(_MSC_VER)
        __asm fnstcw cw0
#else
        __asm__ volatile("fnstcw %0" : "=m"(cw0));
#endif
        if (!run_original_startup(orig)) orig = Snapshot();
        release_regions();
        memcpy((void*)k_static_lo, pristine.data(), pristine.size());
#if defined(_MSC_VER)
        __asm fninit
        __asm fldcw cw0
#else
        __asm__ volatile("fninit\n\tfldcw %0" : : "m"(cw0));
#endif
        if (!trap_text(err)) { printf("the trap: %s\n", err.c_str()); return 1; }
        install_trap_handler();
        bad += report_text();
        bad += test_stubs();
        // then the native one, under the trap
        run_native_startup(native);
        bad += compare_startups(orig, native);
        release_regions();
#if defined(_MSC_VER)
        __asm fninit
        __asm fldcw cw0
#else
        __asm__ volatile("fninit\n\tfldcw %0" : : "m"(cw0));
#endif
        printf("%s (the log: %s)\n", bad ? "CHECK FAILED" : "check passed: no original code runs, the start-up matches",
               check_log_path.c_str());
        if (g_trap_test) {                              // (developer: call a game address to see the trap report)
            printf("--trap-test: calling 0x%x\n", g_trap_test);
            watcall(g_trap_test);
            printf("--trap-test: 0x%x returned\n", g_trap_test);
        }
        fflush(stdout);
        ExitProcess(bad ? 1 : 0);                       // (the TLS callback writes the log's last lines and closes it)
    }

    if (!trap_text(err)) {
        logf("standalone: can't trap the original code: %s", err.c_str());
        fail("can't patch " + g_game_path + ": " + err);
        bmport_detach();
        return 2;
    }
    install_trap_handler();
    logf("standalone: %d hooks, %zu loader stubs, the rest of the code int 3; the game's command line: %s", g_hooks,
         g_written.size(), g_cmdline.c_str());
    log_flush();
    native_start(k_winmain);
    return 0;
}
