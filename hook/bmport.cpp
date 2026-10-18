// bmport -- the Atomic Bomberman port's hook DLL.
//
// A proxy DINPUT.dll: BM95.EXE imports one function from it (DirectInputCreateA), and Windows looks in
// the game's own folder before the system one, so a DLL of that name there loads with the game --
// BM95.EXE itself is never modified. The one export forwards to the real DirectInput; on load, the DLL
// replaces game functions with new C++.
//
// M0 (proof): the arena cell lookup. M1: frame pacing (below), the display (display.cpp) and input
// (input.cpp, which also holds the DirectInputCreateA export), sound (audio.cpp) and networking
// (net.cpp).
//
// The arena cell lookup (0x425fb9, in map.c's neighbourhood): the cell value at
// column x, row y of the arena grid, or 1 (solid) off the grid. Players, bombs, flames and the AI all
// ask it. The C++ below behaves exactly like the original and counts its calls in bmport.log.
//
// Watcom's register convention: arguments in EAX, EDX, EBX, ECX, then the stack (callee pops); the
// result in EAX. A function may clobber the registers it took arguments in, and must preserve every
// other register. MSVC code clobbers ECX and EDX, so each replaced function is entered through a naked
// thunk that keeps them.
//
// Safety: nothing is patched unless the host is the known BM95.EXE (by PE timestamp) and the function
// starts with exactly the bytes it should. Otherwise it logs why and stays out of the way.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "plat.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <string>

// ---- the game's image ----------------------------------------------------------------------------
// BM95.EXE at 0x400000: the process's own exe for the hook DLL; mapped there by the standalone exe (standalone.cpp).
uint8_t* game_image() {
#ifdef BMPORT_STANDALONE
    return (uint8_t*)0x400000;
#else
    return (uint8_t*)GetModuleHandleA(0);
#endif
}

// ---- logging -------------------------------------------------------------------------------------
static FILE* g_log;
void logf(const char* fmt, ...) {
    if (!g_log) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(g_log, "%02d:%02d:%02d.%03d  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fputc('\n', g_log); fflush(g_log);
}

static char g_ini[MAX_PATH];
int ini_int(const char* section, const char* key, int fallback) {
    return GetPrivateProfileIntA(section, key, fallback, g_ini);
}
void ini_str(const char* section, const char* key, const char* fallback, char* out, int size) {
    GetPrivateProfileStringA(section, key, fallback, out, size, g_ini);
}

// ---- imports -------------------------------------------------------------------------------------
// Point BM95.EXE's import of dll!function at a replacement; returns the original. The exe lists USER32
// twice (once as USER32.dll, once as USER32.DLL), so every matching slot in every descriptor is patched.
static void* iat_patch_where(const char* dll, const char* function, int ordinal, void* replacement) {
    uint8_t* base = game_image();
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    void* first = 0;
    for (IMAGE_IMPORT_DESCRIPTOR* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++) {
        if (_stricmp((const char*)base + d->Name, dll) != 0) continue;
        IMAGE_THUNK_DATA* names = (IMAGE_THUNK_DATA*)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA* slots = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) {
                if (function || (int)IMAGE_ORDINAL(names->u1.Ordinal) != ordinal) continue;
            } else {
                IMAGE_IMPORT_BY_NAME* n = (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
                if (!function || strcmp((const char*)n->Name, function) != 0) continue;
            }
            void* old = (void*)slots->u1.Function;
            DWORD prot;
            VirtualProtect(&slots->u1.Function, sizeof(void*), PAGE_READWRITE, &prot);
            slots->u1.Function = (DWORD)(uintptr_t)replacement;
            VirtualProtect(&slots->u1.Function, sizeof(void*), prot, &prot);
            if (!first) first = old;
        }
    }
    return first;
}
void* iat_patch(const char* dll, const char* function, void* replacement) {
    return iat_patch_where(dll, function, 0, replacement);
}
void* iat_patch_ordinal(const char* dll, int ordinal, void* replacement) {
    return iat_patch_where(dll, 0, ordinal, replacement);
}

// ---- the game ------------------------------------------------------------------------------------
static const uint32_t k_timestamp = 0x33c6e80c;           // BM95.EXE, Atomic Bomberman (USA) 1.0

// ---- frame pacing --------------------------------------------------------------------------------
// The game never limits its frame rate: on a modern PC it runs at ~800 fps and spins a core. It is a
// variable-timestep game -- each frame advances everything by the milliseconds since the last one
// (capped at VALUELST #31, 150 ms) -- and movement is speed * dt / 50 in integer maths (50 ms = the
// nominal 20 fps of VALUELST #30), so 1 ms frames also lose up to 2.5% of every speed to truncation.
// At 60 fps (16-17 ms frames) that loss is ~0.2%, near what the game was tuned on.
//
// Every loop in the game -- the arena, the menus, GNW's dialogs -- calls GNW's get_input (0x43a508)
// once per pass, and that is where it pumps messages and runs its tickers (the arena frame 0x42a191
// is one). So get_input is where a finished frame goes to the display (display.cpp) and where the game
// waits: by default until the display has shown it (vsync, so the game runs at the refresh rate), or,
// with [pacing] fps=N in bmport.ini -- or when vsync doesn't block -- until a timer deadline (N, or 60
// as the fallback; fps=0 = unlimited, as the original).
static int g_fps = 60;
static bool g_fps_set;                                      // fps= given: the timer, not the display
static HANDLE g_wait_timer;
static LARGE_INTEGER g_qpf, g_next;
static volatile LONG g_frames;
uint64_t frame_count() { return (uint64_t)g_frames; }
static int64_t g_period;                                    // in QPC ticks

static int64_t qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

// Speed probe: how fast moving players really go, in pixels per second of game time, whatever the
// frame rate. Players are 0x98-byte records from 0x461bc4, position in pixels at +0x1c/+0x20; the frame
// just run advanced the game by frame_ms (0x464958) milliseconds, and bumped frame_no (0x464994).
// A sample only counts when exactly one arena frame ran since the last probe, so the movement and the
// milliseconds belong to the same frame. A player's moving time is the game time between its pixel
// steps (gaps over 100 ms mean it stopped): at a high frame rate most 1 ms frames move no one a whole
// pixel, so counting only the frames with a step would overstate the speed.
#define frame_ms G(int, 0x464958)
#define frame_no G(int, 0x464994)
static int g_px[10], g_py[10], g_last_frame_no;
static int64_t g_game_ms, g_last_move_ms[10];
static int64_t g_moved_px, g_moving_ms, g_samples, g_skipped;

static void speed_probe() {
    int fn = frame_no, ran = fn - g_last_frame_no;
    g_last_frame_no = fn;
    if (ran == 1 && frame_ms > 0 && frame_ms <= 150) g_game_ms += frame_ms;
    for (int i = 0; i < 10; i++) {
        const uint8_t* p = (const uint8_t*)0x461bc4 + i * 0x98;
        int x = *(const int*)(p + 0x1c), y = *(const int*)(p + 0x20);
        int d = abs(x - g_px[i]) + abs(y - g_py[i]);
        g_px[i] = x; g_py[i] = y;
        if (d == 0 || d >= 40) continue;
        if (ran != 1) { g_skipped++; g_last_move_ms[i] = 0; continue; }
        int64_t gap = g_last_move_ms[i] ? g_game_ms - g_last_move_ms[i] : -1;
        g_last_move_ms[i] = g_game_ms;
        if (gap <= 0 || gap > 100) continue;               // first step after a stop: no interval yet
        g_moved_px += d; g_moving_ms += gap; g_samples++;
    }
}

void __cdecl frame_pace() {
    LONG n = InterlockedIncrement(&g_frames);
    static int64_t window_start, window_frames;
    int64_t now = qpc();
    speed_probe();
    if (!window_start) window_start = now;
    if (now - window_start >= 10 * g_qpf.QuadPart) {
        logf("pacing: %.1f fps over the last %.0f s; moving players averaged %.1f px/s "
             "(%lld px in %lld ms, %lld samples; %lld skipped)",
             (n - window_frames) * (double)g_qpf.QuadPart / (now - window_start),
             (double)(now - window_start) / g_qpf.QuadPart,
             g_moving_ms ? g_moved_px * 1000.0 / g_moving_ms : 0.0,
             g_moved_px, g_moving_ms, g_samples, g_skipped);
        window_start = now; window_frames = n;
        g_moved_px = g_moving_ms = g_samples = g_skipped = 0;
    }
    net_pump();
    // GNW stops the game while its "in front" flag is 0 (until the window is first activated, and when it
    // isn't in front): kept running from the first frame, so a session doesn't depend on when the window
    // happened to be clicked
    G(int, 0x45c4e0) = 1;
    session_frame();
    display_frame_done();
    if (session_replaying()) return;                          // a replay runs as fast as it can
    if (!g_fps_set && display_paces()) {
        display_wait_frame();
        return;
    }
    if (g_fps <= 0) return;
    if (!g_next.QuadPart || now - g_next.QuadPart > g_period) {  // first frame, or fell behind: no catch-up
        g_next.QuadPart = now + g_period;
        return;
    }
    int64_t left = g_next.QuadPart - now;
    // sleep all but the last ~1.5 ms on the high-resolution timer, then spin the rest
    int64_t sleep_us = left * 1000000 / g_qpf.QuadPart - 1500;
    if (sleep_us > 0 && g_wait_timer) {
        LARGE_INTEGER due; due.QuadPart = -sleep_us * 10;  // relative, 100 ns units
        if (SetWaitableTimer(g_wait_timer, &due, 0, 0, 0, FALSE)) WaitForSingleObject(g_wait_timer, INFINITE);
    } else if (sleep_us > 0) {
        Sleep((DWORD)(sleep_us / 1000));
    }
    while (qpc() < g_next.QuadPart) YieldProcessor();
    g_next.QuadPart += g_period;
}

// get_input begins `push edx; call 0x43b5ec` (6 bytes); the hook jumps here, paces, replays those two
// instructions and continues at 0x43a50e.
static const uint32_t k_pump = 0x43b5ec, k_get_input_rest = 0x43a50e;
#if defined(_MSC_VER)   // (the hook DLL's; the Linux build is the standalone engine only)
static __declspec(naked) void get_input_hook() {
    __asm {
        pushad
        pushfd
        call frame_pace
        popfd
        popad
        push edx
        call dword ptr [k_pump]
        jmp dword ptr [k_get_input_rest]
    }
}
#endif

static void pacing_init() {
    g_fps = ini_int("pacing", "fps", -1);
    g_fps_set = g_fps >= 0;
    if (!g_fps_set) g_fps = 60;
    QueryPerformanceFrequency(&g_qpf);
    g_period = g_fps > 0 ? g_qpf.QuadPart / g_fps : 0;
    // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803+): sub-ms sleeps without timeBeginPeriod
    g_wait_timer = CreateWaitableTimerExW(0, 0, 0x00000002, TIMER_ALL_ACCESS);
    if (g_fps_set)
        logf("pacing: %d fps%s from bmport.ini (%s timer)", g_fps, g_fps > 0 ? "" : " = unlimited",
             g_wait_timer ? "high-resolution" : "Sleep");
    else
        logf("pacing: by the display's vsync (fallback: the timer at 60 fps)");
}

// ---- hooking -------------------------------------------------------------------------------------
// Every entry jmp_hook has patched (the standalone exe keeps those 5 bytes when it traps the rest of the code).
static uint32_t g_hooked[4096];
static int g_nhooked;
int jmp_hook_list(const uint32_t** at) { *at = g_hooked; return g_nhooked; }

bool jmp_hook(uint32_t at, const uint8_t* expect, size_t n, void* to, const char* what) {
    if (memcmp((void*)at, expect, n) != 0) {
        logf("NOT hooking %s at %08x: its first bytes aren't the expected ones", what, at);
        return false;
    }
    uint8_t* p = (uint8_t*)at;
    DWORD old;
    VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
    p[0] = 0xE9;
    *(int32_t*)(p + 1) = (int32_t)((uint8_t*)to - (p + 5));
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    if (g_nhooked < (int)(sizeof g_hooked / sizeof g_hooked[0])) g_hooked[g_nhooked++] = at;
    logf("hooked %s at %08x", what, at);
    return true;
}

// game_dir: the game's folder, ending with a backslash. check (the standalone exe's --check): no session, no frame
// pacing -- only what patches the game's image and import table.
static bool install(const char* game_dir, bool check) {
    uint8_t* base = game_image();
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    if ((uint32_t)base != 0x400000 || nt->FileHeader.TimeDateStamp != k_timestamp) {
        logf("host is not the known BM95.EXE (timestamp %08x, base %p): nothing patched",
             nt->FileHeader.TimeDateStamp, base);
        return false;
    }
#ifdef BMPORT_STANDALONE
    logf("host is BM95.EXE 1.0 (timestamp %08x), mapped by bmport.exe", k_timestamp);
#else
    logf("host is BM95.EXE 1.0 (timestamp %08x)", k_timestamp);
    {
        char exe[MAX_PATH];                       // (the standalone exe sets the path of the BM95.EXE it mapped)
        GetModuleFileNameA(0, exe, MAX_PATH);
        plat::set_program_path(exe);
    }
#endif
    // The platform API's kernel32, winmm, wsock32 and user32 shims first: every later patch of those imports
    // (session.cpp, net.cpp's session recorder, osreplay.cpp, input.cpp's joystick recorder and cursor no-ops,
    // display.cpp's window, port.cpp's timer lock) then wraps a shim as "the real" function.
    plat_install_kernel32();
    plat_install_winmm();
    plat_install_wsock32();
    plat_install_user32();
    // push edx; call 0x43b5ec (GNW's message pump)
    static const uint8_t get_input_prologue[] = {0x52, 0xe8, 0xde, 0x10, 0x00, 0x00};
    if (!check) {
        session_init(game_dir);
        pacing_init();
    }
    display_init();
    input_init();
    audio_init();
    port_install_all();
    net_init();
    // (get_input's rewrite paces the frame itself)
    if (port_mode("gnw_get_input") == 1)
        logf("get_input: rewritten (stage 2.2c), paces the frame itself");
#ifdef BMPORT_STANDALONE
    else                                          // (port.cpp makes every rewrite new in the exe)
        logf("get_input: NOT rewritten -- impossible in the standalone exe");
    (void)get_input_prologue;
#else
    else
        jmp_hook(0x43a508, get_input_prologue, sizeof get_input_prologue, (void*)get_input_hook, "get_input (frame pacing)");
#endif
    return true;
}

// The game going down: what, where, and which shadow check was running -- to bmport.log. (Linux: standalone.cpp's
// signal handler reports instead.)
const char* port_current_check();
#if defined(_WIN32)
static LONG WINAPI crash_report(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    const CONTEXT* c = e->ContextRecord;
    const char* check = port_current_check();
    logf("CRASH: exception 0x%08lx at 0x%p (thread %lu)%s%s; eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx "
         "edi %08lx ebp %08lx esp %08lx", r->ExceptionCode, r->ExceptionAddress, GetCurrentThreadId(),
         check ? " during the shadow check of " : "", check ? check : "", c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi,
         c->Edi, c->Ebp, c->Esp);
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        logf("CRASH: %s 0x%08lx", r->ExceptionInformation[0] ? "writing" : "reading", (unsigned long)r->ExceptionInformation[1]);
    HMODULE mod = 0;
    char mname[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)r->ExceptionAddress, &mod))
        GetModuleFileNameA(mod, mname, sizeof mname);
    logf("CRASH: in %s +0x%lx", mname, (unsigned long)((uintptr_t)r->ExceptionAddress - (uintptr_t)mod));
    const uint32_t* sp = (const uint32_t*)c->Esp;
    char line[256] = "CRASH: stack:";
    for (int i = 0; i < 12; i++) sprintf(line + strlen(line), " %08x", sp[i]);
    logf("%s", line);
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

// ---- the start and the end -----------------------------------------------------------------------
// game_dir: the game's folder, ending with a backslash; bmport.ini and bmport.log are there (BMPORT_LOG names another
// log in it: a second copy in the same folder logs elsewhere). log_to: an open stream to log to instead (the
// standalone exe's --check logs to %TEMP%, so nothing is written into the game's folder).
bool bmport_attach(const char* game_dir, bool check, FILE* log_to) {
    std::string dir = game_dir;
    strcpy(g_ini, (dir + "bmport.ini").c_str());
    if (log_to) {
        g_log = log_to;
    } else {
        char env[MAX_PATH];
        std::string log = dir + (GetEnvironmentVariableA("BMPORT_LOG", env, MAX_PATH) ? env : "bmport.log");
        g_log = fopen(log.c_str(), "w");
    }
#if defined(_WIN32)
    SetUnhandledExceptionFilter(crash_report);
#endif
    return install(game_dir, check);
}

// the reports at exit (the DLL: DLL_PROCESS_DETACH; the standalone exe: its TLS callback at the same point, or a
// trap's report); once
void bmport_detach() {
    static bool done;
    if (done) return;
    done = true;
    session_exit();
    net_report();
    port_report();
    logf("exit: %ld cell lookups through the new code (%ld off the grid), %ld paced frames",
         rw_map_cell_calls(), rw_map_cell_off_grid(), g_frames);
    if (g_log && g_log != stdout && g_log != stderr) fclose(g_log);
    g_log = 0;
}

void log_flush() { if (g_log) fflush(g_log); }

#ifndef BMPORT_STANDALONE
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        char dir[MAX_PATH];
        GetModuleFileNameA(0, dir, MAX_PATH);
        char* slash = strrchr(dir, '\\');
        if (slash) slash[1] = 0;
        else dir[0] = 0;
        bmport_attach(dir, false, 0);
    } else if (reason == DLL_PROCESS_DETACH) {
        bmport_detach();
    }
    return TRUE;
}
#endif
