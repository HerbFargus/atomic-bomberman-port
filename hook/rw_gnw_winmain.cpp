// bmport -- stage 2.8c: GNW95's WinMain and its helpers -- the last original code the start-up runs, rewritten so
// the standalone exe (standalone.cpp) runs none: gnw_winmain (the single-instance mutex, the window class, the
// Windows version check, argv from the command line, the signal handlers, then game_main), gnw_register_class,
// gnw_check_windows_version and the argv builder / clearer / freer.
//
// The hook DLL runs these too (the original start-up calls WinMain through 0x4a5e68 -> gnw_winmain's hook), so every
// session checks them. Win32 is called the way the original does: `call cs:[IAT slot]`, the slot read at call time
// (CreateMutexA / GetLastError / ShowCursor / CloseHandle, LoadIconA / GetStockObject / RegisterClassA, GetVersionExA
// / MessageBoxA, GetModuleFileNameA: all platform-API shims, plat_kernel32.cpp / plat_user32.cpp).
//
// Kept from the original:
//   - gnw_argv_build copies each command-line word with ONE `movsd` (not `rep movsd`) and then `repne movsb` with
//     ECX = (len >> 2 with its low byte replaced by len & 3): the first 4 bytes and then len & 3 (plus 256 * the
//     high bytes of len / 4) more, so a word of 4+ characters keeps only its first 4 + len % 4 bytes, the rest of its
//     len + 1 block uninitialised, and a word of 1-3 characters is copied 4 bytes wide into its 2-4 byte block.
//   - a failed realloc of argv leaves argv = 0 (the old block and its strings leak); gnw_argv_free then frees nothing.
//   - WinMain returns 0 without closing the mutex when GetLastError() says it already existed.
//   - the three signal handlers (SIGABRT, SIGINT... 1, 3, 5) are 0x443e34, a `jmp gnw_win_exit` after
//     gnw_check_windows_version (the standalone exe writes that jump itself).
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "gnw_platform_lib.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }

// the slots (KERNEL32.dll / USER32.dll / GDI32.dll descriptors) the original calls through
#define wm_iat_GetStockObject      G(uint32_t, 0x4a70e4)
#define wm_iat_LoadIconA           G(uint32_t, 0x4a7168)
#define wm_iat_MessageBoxA         G(uint32_t, 0x4a716c)
#define wm_iat_RegisterClassA      G(uint32_t, 0x4a7174)
#define wm_iat_ShowCursor          G(uint32_t, 0x4a7188)
#define wm_iat_CloseHandle         G(uint32_t, 0x4a7264)
#define wm_iat_GetModuleFileNameA  G(uint32_t, 0x4a7288)
#define wm_iat_GetVersionExA       G(uint32_t, 0x4a7294)

const uint32_t k_mutex_name = 0x45adac;         // "GNW95MUTEX"
const uint32_t k_class_name = 0x45adb8;         // "GNW95 Class"
const uint32_t k_version_caption = 0x45adc4;    // "Wrong Windows Version"
const uint32_t k_version_text = 0x45addc;       // "This program requires Windows 95 or Windows NT version 4.0 or greater."
const uint32_t k_window_proc = 0x443e3c;        // gnw_window_proc
const uint32_t k_signal_handler = 0x443e34;     // jmp gnw_win_exit
#define wm_mutex                   G(uint32_t, 0x45c4e4)   // GNW95MUTEX's handle
#define wm_cmdline                 G(uint32_t, 0x45c4d8)
#define wm_show                    G(uint32_t, 0x45c4dc)

inline bool is_space(uint8_t c) { return (G(uint8_t, 0x45b608 + (uint8_t)(c + 1)) & 2) != 0; }   // ctype bit 2

struct Argv { int32_t argc; uint32_t* argv; };

// gnw_argv_clear 0x44b4a0: s != 0 -> both fields 0. EAX = s.
uint32_t argv_clear_(Argv* s) {
    if (s) { s->argc = 0; s->argv = 0; }
    return u(s);
}

// gnw_argv_free 0x44b688: argv != 0 -> free the strings last to first (counting argc down), then argv. Both 0.
uint32_t argv_free_(Argv* s) {
    if (s->argv) {
        while (s->argc) {
            const uint32_t p = s->argv[s->argc - 1];
            if (p) watcall(game::free_addr, p);
            s->argc--;
        }
        watcall(game::free_addr, u(s->argv));
    }
    s->argc = 0;
    s->argv = 0;
    return u(s);
}

// gnw_argv_build 0x44b4b4: argc = 1, argv = {the module's file name}, then one entry per word of the command line
// (words split at the runtime's ctype spaces). 1, or 0 (everything freed) when anything fails.
uint32_t argv_build_(Argv* s, const uint8_t* cmd) {
    char path[0x104];
    s->argc = 1;
    s->argv = (uint32_t*)watcall(game::malloc_addr, 4);
    if (!s->argv) { argv_free_(s); return 0; }
    const uint32_t n = gnwp_stdcall(wm_iat_GetModuleFileNameA, 0u, u(path), 0x100u);
    if (!n) { argv_free_(s); return 0; }
    s->argv[0] = watcall(game::malloc_addr, n + 1);
    if (!s->argv[0]) { argv_free_(s); return 0; }
    {
        const char* src = path;
        char* dst = (char*)s->argv[0];
        for (;;) {                                   // two bytes a pass, up to and including the 0
            if (!(*dst++ = *src++)) break;
            if (!(*dst++ = *src++)) break;
        }
    }
    const uint8_t* p = cmd;
    if (!*p) return 1;
    bool in_word = false;
    do {
        if (is_space(*p)) {
            in_word = false;
        } else if (!in_word) {
            s->argc++;
            s->argv = (uint32_t*)watcall(game::realloc_addr, u(s->argv), (uint32_t)s->argc * 4);
            if (!s->argv) { argv_free_(s); return 0; }
            uint32_t len = 0;
            for (const uint8_t* q = p; !is_space(*q);) {
                const uint8_t next = q[1];
                q++;
                len++;
                if (!next) break;
            }
            const uint32_t word = watcall(game::malloc_addr, len + 1);
            s->argv[s->argc - 1] = word;
            if (!s->argv[s->argc - 1]) { argv_free_(s); return 0; }
            // movsd (one dword), then repne movsb with ECX = ((len >> 2) & ~0xff) | (len & 3)
            memcpy((void*)word, p, 4);
            const uint32_t more = ((len >> 2) & 0xffffff00u) | (len & 3);
            for (uint32_t i = 0; i < more; i++) ((uint8_t*)word)[4 + i] = p[4 + i];
            ((uint8_t*)s->argv[s->argc - 1])[len] = 0;
            in_word = true;
        }
        p++;
    } while (*p);
    return 1;
}

// gnw_register_class 0x443d58 (hInstance): RegisterClassA({CS_HREDRAW | CS_VREDRAW, gnw_window_proc, 0, 0, hInstance,
// LoadIconA(hInstance, 99), cursor 0, GetStockObject(BLACK_BRUSH), menu 0, "GNW95 Class"}); EAX = the atom (16 bits).
uint32_t register_class_(uint32_t inst) {
    uint32_t wc[10];
    wc[0] = 3;
    wc[1] = k_window_proc;
    wc[2] = 0;
    wc[3] = 0;
    wc[4] = inst;
    wc[5] = gnwp_stdcall(wm_iat_LoadIconA, inst, 0x63u);
    wc[6] = 0;
    wc[7] = gnwp_stdcall(wm_iat_GetStockObject, 4u);
    wc[8] = 0;
    wc[9] = k_class_name;
    return gnwp_stdcall(wm_iat_RegisterClassA, u(wc)) & 0xffff;
}

// gnw_check_windows_version 0x443dc8: GetVersionExA({0x94}) == 1 -> Win32s (platform 0), or NT (2) before 4.0, are
// refused with a message box (EAX 0); anything else (or GetVersionExA != 1) EAX 1.
uint32_t check_windows_version_() {
    uint32_t vi[0x94 / 4];
    vi[0] = 0x94;
    uint32_t ok = 1;
    if (gnwp_stdcall(wm_iat_GetVersionExA, u(vi)) == 1) {
        const uint32_t platform = vi[4], major = vi[1];
        if (platform == 0) ok = 0;
        else if (platform == 2 && major < 4) ok = 0;
        if (!ok) gnwp_stdcall(wm_iat_MessageBoxA, 0u, k_version_text, k_version_caption, 0x10u);
    }
    return ok;
}

// gnw_winmain 0x443c70 (WinMain, __stdcall: hInstance, hPrev, lpCmdLine, nCmdShow): the GNW95MUTEX (already there:
// 0), ShowCursor(0), the window class and the version check, gnw_hinstance / the command line / nCmdShow kept, argv
// built, gnw_win_exit as the handler of signals 1, 3 and 5, "in front" = 1, game_main(argc, argv), argv freed: 1.
// Any failure after the mutex: CloseHandle(mutex), 0.
uint32_t winmain_(uint32_t inst, uint32_t cmdline, uint32_t show) {
    wm_mutex = gnwp_stdcall(iat_CreateMutexA, 0u, 1u, k_mutex_name);
    if (gnwp_stdcall(iat_GetLastError) != 0) return 0;
    gnwp_stdcall(wm_iat_ShowCursor, 0u);
    Argv args;
    if (watcall(game::gnw_register_class_addr, inst) && watcall(game::gnw_check_windows_version_addr)) {
        gnw_hinstance = inst;
        wm_cmdline = cmdline;
        wm_show = show;
        watcall(game::gnw_argv_clear_addr, u(&args), cmdline);
        if (watcall(game::gnw_argv_build_addr, u(&args), cmdline)) {
            watcall(game::signal_addr, 1, k_signal_handler);
            watcall(game::signal_addr, 3, k_signal_handler);
            watcall(game::signal_addr, 5, k_signal_handler, 1);
            gnw_program_active = 1;
            watcall(game::game_main_addr, (uint32_t)args.argc, u(args.argv));
            watcall(game::gnw_argv_free_addr, u(&args));
            return 1;
        }
    }
    gnwp_stdcall(wm_iat_CloseHandle, wm_mutex);
    return 0;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(winmain) { return winmain_(a.stack[0], a.stack[2], a.stack[3]); }
ADAPTER(register_class) { return register_class_(a.eax); }
ADAPTER(check_windows_version) { (void)a; return check_windows_version_(); }
ADAPTER(argv_clear) { return argv_clear_((Argv*)a.eax); }
ADAPTER(argv_build) { return argv_build_((Argv*)a.eax, (const uint8_t*)a.edx); }
ADAPTER(argv_free) { return argv_free_((Argv*)a.eax); }

}  // namespace

// all run once, at start-up (and argv_free at the end): the sessions check them
PORT_FN(gnw_winmain, winmain_in, 16, 0, PORT_NO_SHADOW, 0x53, 0x56, 0x83, 0xec, 0x08)
PORT_FN(gnw_register_class, register_class_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_check_windows_version, check_windows_version_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x81, 0xec)
PORT_FN(gnw_argv_clear, argv_clear_in, 0, 0, PORT_NO_SHADOW, 0x85, 0xc0, 0x74, 0x0d, 0xc7)
PORT_FN(gnw_argv_build, argv_build_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(gnw_argv_free, argv_free_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x89)
