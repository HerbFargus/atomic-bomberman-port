// bmport -- stage 2.8b2: the platform API's winmm part. See plat.h.
//
// BM95.EXE imports 9 functions from winmm, and the rewrites reach all of them (through their IAT slots):
//
//   time        timeGetTime (rw_gnw_dinput.cpp gnw_process_messages, rw_gnw_input.cpp gnw_get_time),
//               timeGetDevCaps timeBeginPeriod timeEndPeriod (rw_gnw_dinput.cpp gnw_set_timer_resolution)
//   the timer   timeSetEvent timeKillEvent (rw_sound_play.cpp sound_timer_start / sound_timer_stop: the sound
//               library's fade timer, 40 ms periodic, which kills itself from its own callback)
//   joysticks   joyGetNumDevs joyGetDevCapsA joyGetPosEx (rw_joy.cpp)
//
// Everything below the "OS primitives" line is the only OS-specific code. The rest is shared and runs on
// Windows too. Semantics (checked against real winmm by test/plat_test.cpp):
//   - timeGetTime: milliseconds of std::chrono::steady_clock, cut to 32 bits (wraps every 49.7 days, as
//     winmm's). Its epoch is the OS's boot on both systems (QueryPerformanceCounter on Windows,
//     CLOCK_MONOTONIC on Linux), so the values are as large as winmm's (which counts from boot too: GNW keeps
//     timestamps that start at 0 and compares them with "now", and `then > now` reads as a wrapped clock);
//     a few ms off winmm's own count (QPC and the interrupt time differ by that). Sessions are unaffected:
//     session.cpp records / replays timeGetTime on top of this shim.
//   - timeGetDevCaps: {1, 1000000} in the first 8 bytes; a null pointer or a size under 8: TIMERR_NOCANDO.
//   - timeBeginPeriod / timeEndPeriod: per-period counts as winmm keeps them: Begin(0) -> TIMERR_NOCANDO, any
//     other period -> 0; End(p) -> 0 only for a period begun and not yet ended, else TIMERR_NOCANDO; a period
//     over 1000000 is accepted by both and not counted (End always 0). Each successful one also begins / ends the OS's fine timer resolution (Windows: the
//     real timeBeginPeriod(1), so Sleep and the timer thread's waits keep to the millisecond; Linux: nothing).
//   - timeSetEvent / timeKillEvent: one timer thread for the process (as winmm: callbacks never overlap),
//     started by the first timeSetEvent and kept to the end (its state is never destroyed). A callback is
//     called (id, 0, dwUser, 0, 0), stdcall, on that thread, without any lock held, so it may set and kill
//     timers, its own included. Periodic timers are due at start + n * delay: a late tick is caught up
//     (fired at once, as winmm does when a callback overruns). delay 0 or > 1000000: 0 (failure); the
//     resolution is not checked; flags outside 0x1f1: 0; ids start at 1 and count up (never 0; winmm's are
//     other numbers -- the game only stores them and tests 0 / -1). A one-shot fires once, its id valid
//     until its callback returns (killing it from inside answers 0), then gone (TIMERR_NOCANDO). Kill of an
//     unknown or finished id: TIMERR_NOCANDO; of id 0: TIMERR_NOCANDO until some timer has been killed or has
//     finished, then 0 (winmm's quirk; the game kills 0 after a failed timeSetEvent and ignores the result). A killed timer is never called again once timeKillEvent
//     returns, except a callback already running on the timer thread: TIME_KILL_SYNCHRONOUS waits for that
//     one to return (unless the kill comes from the timer thread itself); without it, the kill doesn't wait
//     (port.cpp's shadow check holds a lock the sound callback takes: a waiting kill would deadlock it).
//     A null callback: the timer runs, nothing is called (as winmm). NOT supported: TIME_CALLBACK_EVENT_SET /
//     _PULSE (the callback is a Win32 event handle -- none on Linux; the game never asks): 0.
//     While any timer exists the OS's fine resolution is held (as winmm's timer does).
//   - The joysticks: SDL2 game controllers (plat::pads_update / plat::pad, see plat.h). joyGetNumDevs: 16
//     (what winmm says with no joystick configured; the game uses min(n, 10)). A pad in slot 0..9:
//     joyGetDevCapsA gives its name, X/Y 0..65535, 8 buttons, 2 axes, periods 10..1000 (size under 0x194:
//     JOYERR_PARMS, nothing written); joyGetPosEx the left stick (the d-pad, held, wins) as 0..65535, buttons A B X Y LB RB Back
//     Start as bits 0..7, flags JOY_RETURNX | Y | BUTTONS, dwSize kept, the rest 0; centred and no buttons
//     while the host's window is not in front. No pad there: JOYERR_PARMS (165) from both, as winmm with
//     nothing plugged in, and joyGetDevCapsA zeroes the struct; id 16 and up: joyGetDevCapsA MMSYSERR_NODRIVER
//     (6), joyGetPosEx JOYERR_PARMS; joyGetDevCapsA(-1) ("re-read the joystick configuration"): 0.
//     The session recorder (input.cpp) wraps these three: a replay hands back the recorded answers and
//     never reaches SDL.
#define _CRT_SECURE_NO_WARNINGS
#include "plat.h"
#include <string.h>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>
#include "SDL.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#endif

namespace plat {

namespace {
using Clock = std::chrono::steady_clock;

const UINT k_period_min = 1, k_delay_max = 1000000;
const UINT k_flags_valid = 0x1f1;                 // what winmm accepts (bits 1..3 and 9 up refused)

// ---- the periods ------------------------------------------------------------------------------------------
std::mutex g_period_lock;
std::map<UINT, uint32_t>* g_periods;              // period -> begun and not yet ended (leaked: see the timer)

// ---- the multimedia timer ----------------------------------------------------------------------------------
struct Timer {
    TIMECALLBACK proc;
    DWORD_PTR user;
    UINT delay, flags;
    Clock::time_point due;
    bool fired;                                   // a one-shot whose callback has been started
};
struct TimerState {
    std::mutex lock;
    std::condition_variable wake;                 // the timer list changed / a callback returned
    std::map<UINT, Timer> timers;
    UINT next_id = 1;
    UINT running = 0;                             // the id whose callback runs now (0: none)
    std::thread::id thread;
    bool started = false;
    bool any_gone = false;                        // a timer has been killed or has finished (see timeKillEvent)
};

void timer_loop(TimerState* s) {
    os::timer_thread_setup();
    std::unique_lock<std::mutex> l(s->lock);
    for (;;) {
        if (s->timers.empty()) { s->wake.wait(l); continue; }
        auto next = s->timers.end();
        for (auto it = s->timers.begin(); it != s->timers.end(); ++it)
            if (!it->second.fired && (next == s->timers.end() || it->second.due < next->second.due)) next = it;
        if (next == s->timers.end()) { s->wake.wait(l); continue; }
        if (Clock::now() < next->second.due) { s->wake.wait_until(l, next->second.due); continue; }
        const UINT id = next->first;
        Timer& t = next->second;
        const TIMECALLBACK proc = t.proc;
        const DWORD_PTR user = t.user;
        if (t.flags & PLAT_TIME_PERIODIC) t.due += std::chrono::milliseconds(t.delay);
        else t.fired = true;
        s->running = id;
        l.unlock();
        if (proc) proc(id, 0, user, 0, 0);
        l.lock();
        s->running = 0;
        auto it = s->timers.find(id);
        if (it != s->timers.end() && it->second.fired) {          // a one-shot that didn't kill itself
            s->timers.erase(it);
            s->any_gone = true;
            if (s->timers.empty()) os::timer_resolution(false);
        }
        s->wake.notify_all();
    }
}

// created on first use and never destroyed: the thread runs until the process ends, past static destructors
TimerState* timer_state() {
    static TimerState* s = new TimerState;
    return s;
}

// ---- the gamepads ------------------------------------------------------------------------------------------
Host g_host;
_SDL_GameController* g_pad[PAD_SLOTS];
SDL_JoystickID g_pad_id[PAD_SLOTS];
bool g_sdl;                                       // SDL's game controllers are up
uint64_t g_pumped_at;                             // host frame of the last event pump

#define PLAT_LOG(...) do { if (g_host.log) g_host.log(__VA_ARGS__); } while (0)
void pads_init() {
    static bool tried;
    if (tried) return;
    tried = true;
    if (!os::sdl_available()) { PLAT_LOG("input: no SDL2 library (SDL2.dll next to the game), so no gamepads"); return; }
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_GAMECONTROLLER) != 0) { PLAT_LOG("input: SDL_Init failed: %s", SDL_GetError()); return; }
    SDL_version v;
    SDL_GetVersion(&v);
    PLAT_LOG("input: SDL %d.%d.%d game controllers ready", v.major, v.minor, v.patch);
    g_sdl = true;
}
}  // namespace

// ======================================================================================================
// the shims
// ======================================================================================================

// ---- time ---------------------------------------------------------------------------------------------
DWORD PLAT_API timeGetTime() {
    return (DWORD)(uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

MMRESULT PLAT_API timeGetDevCaps(TIMECAPS* caps, UINT size) {
    if (!caps || size < sizeof(TIMECAPS)) return PLAT_TIMERR_NOCANDO;
    caps->wPeriodMin = k_period_min;
    caps->wPeriodMax = k_delay_max;
    return PLAT_TIMERR_NOERROR;
}

MMRESULT PLAT_API timeBeginPeriod(UINT period) {
    if (period < k_period_min) return PLAT_TIMERR_NOCANDO;
    if (period > k_delay_max) return PLAT_TIMERR_NOERROR;         // (winmm: accepted, not counted)
    {
        std::lock_guard<std::mutex> g(g_period_lock);
        if (!g_periods) g_periods = new std::map<UINT, uint32_t>;
        (*g_periods)[period]++;
    }
    os::timer_resolution(true);
    return PLAT_TIMERR_NOERROR;
}

MMRESULT PLAT_API timeEndPeriod(UINT period) {
    if (period < k_period_min) return PLAT_TIMERR_NOCANDO;
    if (period > k_delay_max) return PLAT_TIMERR_NOERROR;
    {
        std::lock_guard<std::mutex> g(g_period_lock);
        if (!g_periods) return PLAT_TIMERR_NOCANDO;
        auto it = g_periods->find(period);
        if (it == g_periods->end()) return PLAT_TIMERR_NOCANDO;
        if (--it->second == 0) g_periods->erase(it);
    }
    os::timer_resolution(false);
    return PLAT_TIMERR_NOERROR;
}

// ---- the multimedia timer ----------------------------------------------------------------------------------
MMRESULT PLAT_API timeSetEvent(UINT delay, UINT, TIMECALLBACK proc, DWORD_PTR user, UINT flags) {
    if (delay < k_period_min || delay > k_delay_max) return 0;
    if (flags & ~k_flags_valid) return 0;
    if (flags & (PLAT_TIME_CALLBACK_EVENT_SET | PLAT_TIME_CALLBACK_EVENT_PULSE)) return 0;   // (not supported)
    TimerState* s = timer_state();
    std::lock_guard<std::mutex> g(s->lock);
    if (!s->started) {
        s->started = true;
        std::thread th(timer_loop, s);
        s->thread = th.get_id();
        th.detach();
    }
    UINT id = s->next_id;
    while (id == 0 || id == 0xffffffffu || s->timers.count(id)) id++;
    s->next_id = id + 1;
    if (s->timers.empty()) os::timer_resolution(true);
    s->timers[id] = Timer{proc, user, delay, flags, Clock::now() + std::chrono::milliseconds(delay), false};
    s->wake.notify_all();
    return id;
}

MMRESULT PLAT_API timeKillEvent(UINT id) {
    TimerState* s = timer_state();
    std::unique_lock<std::mutex> l(s->lock);
    // (winmm's quirk: once a timer has gone, its emptied slot answers to id 0)
    if (id == 0) return s->any_gone ? PLAT_TIMERR_NOERROR : PLAT_TIMERR_NOCANDO;
    auto it = s->timers.find(id);
    if (it == s->timers.end()) return PLAT_TIMERR_NOCANDO;
    const bool sync = (it->second.flags & PLAT_TIME_KILL_SYNCHRONOUS) != 0;
    s->timers.erase(it);
    s->any_gone = true;
    if (s->timers.empty()) os::timer_resolution(false);
    s->wake.notify_all();
    if (sync && std::this_thread::get_id() != s->thread)
        s->wake.wait(l, [&] { return s->running != id; });
    return PLAT_TIMERR_NOERROR;
}

// ---- the joysticks -----------------------------------------------------------------------------------------
void set_host(const Host& h) { g_host = h; }
const Host& host() { return g_host; }

void pads_update() {
    pads_init();
    if (!g_sdl) return;
    const uint64_t f = g_host.frame ? g_host.frame() : 0;
    if (f == g_pumped_at && f) return;
    g_pumped_at = f;
    SDL_Event e;
    SDL_PumpEvents();
    while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_CONTROLLERDEVICEADDED, SDL_CONTROLLERDEVICEREMOVED) > 0) {
        if (e.type == SDL_CONTROLLERDEVICEADDED) {
            SDL_GameController* c = SDL_GameControllerOpen(e.cdevice.which);
            if (!c) continue;
            SDL_JoystickID id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(c));
            bool have = false;
            for (int i = 0; i < PAD_SLOTS; i++) if (g_pad[i] && g_pad_id[i] == id) have = true;
            int slot = -1;
            for (int i = 0; i < PAD_SLOTS && slot < 0 && !have; i++) if (!g_pad[i]) slot = i;
            if (slot < 0) { SDL_GameControllerClose(c); continue; }
            g_pad[slot] = c;
            g_pad_id[slot] = id;
            const char* name = SDL_GameControllerName(c);
            PLAT_LOG("input: gamepad '%s' is joystick %d", name ? name : "?", slot + 1);
        } else if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
            for (int i = 0; i < PAD_SLOTS; i++)
                if (g_pad[i] && g_pad_id[i] == e.cdevice.which) {
                    const char* name = SDL_GameControllerName(g_pad[i]);
                    PLAT_LOG("input: joystick %d ('%s') unplugged", i + 1, name ? name : "?");
                    SDL_GameControllerClose(g_pad[i]);
                    g_pad[i] = 0;
                }
        }
    }
    SDL_GameControllerUpdate();
}

_SDL_GameController* pad(int slot) { return slot >= 0 && slot < PAD_SLOTS ? g_pad[slot] : 0; }

UINT PLAT_API joyGetNumDevs() {
    pads_update();
    return 16;
}

MMRESULT PLAT_API joyGetDevCapsA(UINT id, JOYCAPSA* caps, UINT size) {
    pads_update();
    if (id == 0xffffffffu) return PLAT_JOYERR_NOERROR;                // ("re-read the configuration": nothing to do)
    if (id >= 16) return PLAT_MMSYSERR_NODRIVER;
    if (size < sizeof(JOYCAPSA)) return PLAT_JOYERR_PARMS;
    if (id >= (UINT)PAD_SLOTS || !g_pad[id]) {
        memset(caps, 0, sizeof(JOYCAPSA));                            // (winmm zeroes it)
        return PLAT_JOYERR_PARMS;
    }
    JOYCAPSA c;
    memset(&c, 0, sizeof c);
    c.wMid = 1;
    c.wPid = 1;
    const char* name = SDL_GameControllerName(g_pad[id]);
    strncpy(c.szPname, name ? name : "Gamepad", sizeof c.szPname - 1);
    c.wXmax = c.wYmax = 65535;
    c.wNumButtons = c.wMaxButtons = 8;
    c.wNumAxes = c.wMaxAxes = 2;
    c.wPeriodMin = 10;
    c.wPeriodMax = 1000;
    memcpy(caps, &c, sizeof c);
    return PLAT_JOYERR_NOERROR;
}

MMRESULT PLAT_API joyGetPosEx(UINT id, JOYINFOEX* info) {
    pads_update();
    if (id >= (UINT)PAD_SLOTS || !g_pad[id]) return PLAT_JOYERR_PARMS;
    SDL_GameController* c = g_pad[id];
    const bool in_front = g_host.in_front ? g_host.in_front() : true;    // in the background pads don't steer
    // the left stick, as winmm's 0..65535; the d-pad, when held, wins
    int x = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX) + 32768;
    int y = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY) + 32768;
    if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) x = 0;
    if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) x = 65535;
    if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_UP)) y = 0;
    if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) y = 65535;
    if (!in_front) x = y = 32768;
    static const SDL_GameControllerButton order[8] = {
        SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
        SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
        SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_START};
    DWORD buttons = 0, count = 0;
    for (int b = 0; b < 8; b++)
        if (in_front && SDL_GameControllerGetButton(c, order[b])) { buttons |= 1u << b; count++; }
    const DWORD size = info->dwSize;
    memset(info, 0, size);
    info->dwSize = size;
    info->dwFlags = PLAT_JOY_RETURNX | PLAT_JOY_RETURNY | PLAT_JOY_RETURNBUTTONS;
    info->dwXpos = (DWORD)(x > 65535 ? 65535 : x);
    info->dwYpos = (DWORD)(y > 65535 ? 65535 : y);
    info->dwButtons = buttons;
    info->dwButtonNumber = count;
    return PLAT_JOYERR_NOERROR;
}

// ======================================================================================================
// the OS primitives
// ======================================================================================================
namespace os {
#if defined(_WIN32)
void timer_resolution(bool fine) {
    if (fine) ::timeBeginPeriod(1);
    else ::timeEndPeriod(1);
}
void timer_thread_setup() { ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); }   // (winmm's)
bool sdl_available() {
    static int have = -1;                         // SDL2.dll is delay-loaded: is it there (next to the game)?
    if (have < 0) have = ::LoadLibraryA("SDL2.dll") != 0;
    return have == 1;
}
#else
void timer_resolution(bool) {}
// (a real-time priority needs privileges: the default.) The x87 control word a new Windows thread starts with, 0x27f
// (53-bit precision, all exceptions masked) -- a Linux thread inherits its creator's -- as the callbacks it runs are
// the game's.
void timer_thread_setup() {
    const uint16_t cw = 0x27f;
    __asm__ volatile("fldcw %0" : : "m"(cw));
}
bool sdl_available() { return true; }             // (linked)
#endif
}  // namespace os
}  // namespace plat

// ======================================================================================================
// installing: BM95.EXE's winmm imports -> the shims (the hook DLL; right after kernel32, under every other
// patch: session.cpp's timeGetTime recorder, input.cpp's joystick recorder, port.cpp's timer lock)
// ======================================================================================================
#if !defined(PLAT_STANDALONE)   // (the game's builds: the hook DLL, bmport.exe, the Linux bmport)
void* iat_patch(const char* dll, const char* function, void* replacement);
void logf(const char* fmt, ...);
uint64_t frame_count();
bool display_in_front();

void plat_install_winmm() {
    plat::set_host(plat::Host{&frame_count, &display_in_front, &logf});
    static const struct { const char* name; void* fn; } k[] = {
        {"joyGetDevCapsA", (void*)&plat::joyGetDevCapsA},
        {"joyGetNumDevs", (void*)&plat::joyGetNumDevs},
        {"joyGetPosEx", (void*)&plat::joyGetPosEx},
        {"timeBeginPeriod", (void*)&plat::timeBeginPeriod},
        {"timeEndPeriod", (void*)&plat::timeEndPeriod},
        {"timeGetDevCaps", (void*)&plat::timeGetDevCaps},
        {"timeGetTime", (void*)&plat::timeGetTime},
        {"timeKillEvent", (void*)&plat::timeKillEvent},
        {"timeSetEvent", (void*)&plat::timeSetEvent},
    };
    int n = 0;
    const int total = (int)(sizeof k / sizeof k[0]);
    for (const auto& e : k)
        if (iat_patch("winmm.dll", e.name, e.fn)) n++;
        else logf("plat: winmm!%s not imported?", e.name);
    logf("plat: %d of %d winmm imports on the platform API (stage 2.8b2)", n, total);
}
#endif
