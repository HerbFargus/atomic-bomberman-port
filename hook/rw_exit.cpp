// bmport -- stage 2.1g: the runtime's way out, and what the game sets up on the way: exit/_exit/__exit,
// atexit, the fini routines, signal/raise and the console Ctrl handler, _control87, the fatal errors.
//
// The startup (_wstart_, __WinMainStartup, __NTInit, __InitRtns and the init routines), the runtime's
// threads, console input and spawn/system are left to 2.8, where the native main and the platform
// layer replace them (the game reaches threads and spawn only through paths it doesn't take).
//
//   thread data +0x54 the runtime's SEH registration   +0x58 signal table: 8 bytes per signal (handler,
//   then a word signal() looks at for SIGFPE); handlers 1/2/3 are SIG_ERR/SIG_DFL/SIG_IGN's values here
//   0x45ce34 / 0x45ce64 the init and fini tables: 6 bytes each {done=2, priority, routine}
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline uint32_t* td() { return (uint32_t*)watcall(G(uint32_t, 0x45c630)); }
inline uint32_t& sig_handler(int sig) { return *(uint32_t*)((uint8_t*)td() + 0x58 + sig * 8); }
inline void hook(uint32_t at) { watcall(G(uint32_t, at)); }
typedef int(__stdcall* SetConsoleCtrlHandler_f)(uint32_t, int);
typedef void(__stdcall* ExitProcess_f)(uint32_t);
const uint32_t k_ctrl_handler = 0x44b6dc;           // the runtime's console Ctrl routine (an OS callback)
uint8_t& g_ctrl_installed = G(uint8_t, 0x45c628);

// __FiniRtns: the fini table's routines with priority lo..hi, highest first (those above hi are marked
// done without running)
void fini_rtns_(uint8_t lo, uint8_t hi) {
    for (;;) {
        uint8_t* best = 0;
        uint8_t prio = lo;
        for (uint8_t* e = (uint8_t*)0x45ce64; e < (uint8_t*)0x45ce76; e += 6)
            if (e[0] != 2 && prio <= e[1]) { best = e; prio = e[1]; }
        if (!best) return;
        if (prio <= hi) {
            uint32_t fn = *(uint32_t*)(best + 2);
            if (fn) watcall(fn, fn);
        }
        best[0] = 2;
    }
}
// __run_atexit: the atexit functions, last registered first, once
void run_atexit_() {
    uint32_t n = G(uint32_t, 0x4a3e90);
    if (n == 0x21) return;
    G(uint32_t, 0x4a3e90) = 0x21;
    for (; n; n--) watcall(G(uint32_t, 0x4a3e0c + n * 4));
}
uint32_t atexit_(uint32_t fn) {
    G(uint32_t, 0x45c678) = game::__run_atexit_addr;
    uint32_t n = G(uint32_t, 0x4a3e90);
    if ((int32_t)n >= 0x20) return 0xffffffff;
    G(uint32_t, 0x4a3e10 + n * 4) = fn;
    G(uint32_t, 0x4a3e90) = n + 1;
    return 0;
}
[[noreturn]] void exit_low_(uint32_t code) {          // __exit
    watcall(game::__DoneExceptionFilter_addr);
    watcall(game::__FiniRtns_addr, 0, 0xff);
    hook(0x45c66c);
    ((ExitProcess_f)game::ExitProcess_addr)(code);
    for (;;) {}
}
[[noreturn]] void exit_mid_(uint32_t code) {          // _exit
    hook(0x45c67c);
    hook(0x45c680);
    if (G(uint32_t, 0x45c9a8)) hook(0x45c9a8);
    watcall(game::__exit_addr, code);
    for (;;) {}
}
[[noreturn]] void exit_(uint32_t code) {
    hook(0x45c678);
    hook(0x45c67c);
    watcall(game::_exit_addr, code);
    for (;;) {}
}

// ---- signals --------------------------------------------------------------------------------------
uint32_t sig_need_ctrl_handler_() {
    uint32_t a = sig_handler(4), b = sig_handler(7);   // SIGINT and SIGBREAK
    if ((a == 2 || a == 3) && (b == 2 || b == 3)) return 0;
    return 1;
}
uint32_t install_ctrl_handler_() {
    if (!g_ctrl_installed && ((SetConsoleCtrlHandler_f)game::SetConsoleCtrlHandler_addr)(k_ctrl_handler, 1))
        g_ctrl_installed = 1;
    return g_ctrl_installed;
}
uint32_t remove_ctrl_handler_() {
    if (g_ctrl_installed && ((SetConsoleCtrlHandler_f)game::SetConsoleCtrlHandler_addr)(k_ctrl_handler, 0))
        g_ctrl_installed = 0;
    return g_ctrl_installed == 0;
}
// __DoneExceptionFilter: the runtime's SEH registration unhooked, the Ctrl handler removed
uint32_t done_exception_filter_() {
    uint32_t reg = td()[0x54 / 4];
    if (reg) {
        uint32_t next = *(uint32_t*)reg;
#if defined(_MSC_VER)
        __asm mov eax, next
        __asm mov dword ptr fs:[0], eax
#else
        // (Linux: the same store; only reached when the original start-up's __NewExceptionFilter made a record, which
        // standalone.cpp's --check runs with FS on a TEB of its own)
        __asm__ volatile("movl %0, %%fs:0" : : "r"(next) : "memory");
#endif
    }
    td()[0x54 / 4] = 0;
    if (!watcall(game::__sig_need_ctrl_handler_addr)) return 0;   // (EAX is what that said)
    watcall(game::__remove_ctrl_handler_addr);
    sig_handler(4) = 2;
    sig_handler(7) = 2;
    return u(td());
}
uint32_t control87_(uint32_t value, uint32_t mask) {
    uint32_t cw = 0;
    if (G(uint8_t, 0x45c9ac)) {
        uint16_t w;
#if defined(_MSC_VER)
        __asm fnstcw w
#else
        __asm__ volatile("fnstcw %0" : "=m"(w));
#endif
        cw = w;
        if (mask) {
            cw = (cw & ~mask) | (value & mask);
            w = (uint16_t)cw;
#if defined(_MSC_VER)
            __asm fldcw w
            __asm fnstcw w
#else
            __asm__ volatile("fldcw %0\n\tfnstcw %0" : "+m"(w));
#endif
            cw = w;
        }
    }
    return cw & 0xffff;
}
uint32_t signal_(int32_t sig, uint32_t fn) {
    if (sig < 1 || sig > 12) { watcall(game::__set_errno_addr, 9); return 3; }
    G(uint32_t, 0x45c8a8) = 0x44b7d7;
    if (fn != 2 && fn != 3 && *((uint32_t*)((uint8_t*)td() + 0x5c + sig * 8)) && sig == 2)
        watcall(game::_control87_addr, 0, 0x9f);    // a SIGFPE handler: the FPU's exceptions unmasked
    uint32_t old = sig_handler(sig);
    sig_handler(sig) = fn;
    if (watcall(game::__sig_need_ctrl_handler_addr)) watcall(game::__install_ctrl_handler_addr);
    else watcall(game::__remove_ctrl_handler_addr);
    return old;
}
uint32_t sigfpe_handler_(uint32_t) {
    uint32_t h = td()[0x68 / 4];
    if (h == 1 || h == 2 || h == 3) return 0xffffffff;
    td()[0x68 / 4] = 2;
    watcall(h, 2);
    return 0;
}
uint32_t raise_(uint32_t sig) {
    uint32_t h = sig_handler((int)sig);
    if (sig == 2) { watcall(game::__sigfpe_handler_addr, 0x8c); return 0; }
    if (sig == 0 || sig > 12) return 0xffffffff;
    if (sig == 1 && h == 2) watcall(game::__terminate_addr);
    if (h != 1 && h != 2 && h != 3) {
        sig_handler((int)sig) = 2;
        watcall(h, sig);
    }
    if (!watcall(game::__sig_need_ctrl_handler_addr)) watcall(game::__remove_ctrl_handler_addr);
    return 0;
}

// ---- fatal errors -----------------------------------------------------------------------------------
// __EnterWVIDEO: with the Watcom debugger present, an int 3 it recognises (the "WVIDEO" mark after it)
// with the message on the stack
uint32_t enter_wvideo_(uint32_t msg, uint32_t selector) {
    if (!G(uint8_t, 0x45c9cc)) return 0;
    selector &= 0xffff;
#if defined(_MSC_VER)
    __asm {
        push selector
        push msg
        int 3
        jmp wvideo_after
        _emit 0x57
        _emit 0x56
        _emit 0x49
        _emit 0x44
        _emit 0x45
        _emit 0x4f
    wvideo_after:
        add esp, 8
    }
#else
    __asm__ volatile(
        "pushl %0\n\t"
        "pushl %1\n\t"
        "int3\n\t"
        "jmp 1f\n\t"
        ".ascii \"WVIDEO\"\n"
        "1:\n\t"
        "add $8, %%esp"
        : : "r"(selector), "r"(msg) : "memory");
#endif
    return 1;
}
[[noreturn]] void exit_with_msg_(const char* msg, uint32_t code) {
    uint32_t n = (uint32_t)strlen(msg), written;
    uint32_t h = G(uint32_t*, 0x4a5e64)[2];
    ((int(__stdcall*)(uint32_t, const void*, uint32_t, uint32_t*, void*))game::WriteFile_addr)(h, msg, n, &written, 0);
    watcall(game::__exit_addr, code);
    for (;;) {}
}
uint32_t fatal_runtime_error_(const char* msg, uint32_t code) {
    uint16_t ds_;
#if defined(_MSC_VER)
    __asm mov ds_, ds
#else
    __asm__ volatile("movw %%ds, %0" : "=rm"(ds_));
#endif
    if (!watcall(game::__EnterWVIDEO_addr, u(msg), ds_)) watcall(game::__exit_with_msg_addr, u(msg), code);
    return 1;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(exit) { exit_(a.eax); }
ADAPTER(exit_mid) { exit_mid_(a.eax); }
ADAPTER(exit_low) { exit_low_(a.eax); }
ADAPTER(fini_rtns) { fini_rtns_((uint8_t)a.eax, (uint8_t)a.edx); return a.eax; }
ADAPTER(run_atexit) { (void)a; run_atexit_(); return 0; }
ADAPTER(atexit) { return atexit_(a.eax); }
ADAPTER(done_filter) { (void)a; return done_exception_filter_(); }
ADAPTER(need_ctrl) { (void)a; return sig_need_ctrl_handler_(); }
ADAPTER(install_ctrl) { (void)a; return install_ctrl_handler_(); }
ADAPTER(remove_ctrl) { (void)a; return remove_ctrl_handler_(); }
ADAPTER(raise) { return raise_(a.eax); }
ADAPTER(sigfpe) { return sigfpe_handler_(a.eax); }
ADAPTER(signal) { return signal_((int32_t)a.eax, a.edx); }
ADAPTER(control87) { return control87_(a.eax, a.edx); }
ADAPTER(terminate) { (void)a; return watcall(game::__fatal_runtime_error_addr, 0x45b178, 0xff); }
ADAPTER(fatal) { return fatal_runtime_error_((const char*)a.eax, a.edx); }
ADAPTER(exit_with_msg) { exit_with_msg_((const char*)a.eax, a.edx); }
ADAPTER(wvideo) { return enter_wvideo_(a.eax, a.edx); }

}  // namespace

static int fp_fini(const WatcomArgs&, PortRegion* r, int) { r[0] = {(void*)0x45ce64, 0x12}; return 1; }
static int fp_td(const WatcomArgs&, PortRegion* r, int) {
    r[0] = {(void*)watcall(G(uint32_t, 0x45c630)), 0xc0};
    return 1;
}

// the ways out end the process: run once, checked by the replays (the fuzz traps __exit and exit)
PORT_FN(exit, exit_in, 0, 0, PORT_NO_SHADOW, 0x52, 0x89, 0xc2, 0xff, 0x15)
PORT_FN(_exit, exit_mid_in, 0, 0, PORT_NO_SHADOW, 0x52, 0x89, 0xc2, 0xff, 0x15)
PORT_FN(__exit, exit_low_in, 0, 0, PORT_NO_SHADOW, 0x89, 0xc3, 0xe8, 0xc1, 0xf5)
PORT_FN(__exit_with_msg, exit_with_msg_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x83)
PORT_FN(__fatal_runtime_error, fatal_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x89, 0xc3, 0x89)
PORT_FN(__terminate, terminate_in, 0, 0, PORT_NO_SHADOW, 0x52, 0xba, 0xff, 0x00, 0x00)
PORT_FN(__EnterWVIDEO, wvideo_in, 0, 0, 0, 0x80, 0x3d, 0xcc, 0xc9, 0x45)
// (the fini routines close files and free memory: replays check them)
PORT_FN(__FiniRtns, fini_rtns_in, 0, fp_fini, PORT_NO_SHADOW | PORT_VOID, 0x56, 0x57, 0x53, 0x06, 0x88)
PORT_FN(__run_atexit, run_atexit_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x52, 0x83, 0xec, 0x04)
PORT_FN(atexit, atexit_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x89, 0xc3)
// (__DoneExceptionFilter rewrites FS:[0] -- only on the way out)
PORT_FN(__DoneExceptionFilter, done_filter_in, 0, fp_td, PORT_NO_SHADOW, 0x52, 0xff, 0x15, 0x30, 0xc6)
PORT_FN(__sig_need_ctrl_handler, need_ctrl_in, 0, 0, 0, 0xff, 0x15, 0x30, 0xc6, 0x45)
PORT_FN(__install_ctrl_handler, install_ctrl_in, 0, 0, 0, 0x51, 0x52, 0x80, 0x3d, 0x28)
PORT_FN(__remove_ctrl_handler, remove_ctrl_in, 0, 0, 0, 0x51, 0x52, 0x80, 0x3d, 0x28)
PORT_FN(raise, raise_in, 0, fp_td, 0, 0x53, 0x51, 0x52, 0x83, 0xec)
PORT_FN(__sigfpe_handler, sigfpe_in, 0, fp_td, 0, 0x52, 0x83, 0xec, 0x04, 0x89)
PORT_FN(signal, signal_in, 0, fp_td, 0, 0x53, 0x51, 0x89, 0xc3, 0x89)
PORT_FN(_control87, control87_in, 0, 0, 0, 0x55, 0x89, 0xe5, 0x53, 0x51)
