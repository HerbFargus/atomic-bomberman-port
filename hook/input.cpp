// bmport -- input: DirectInput over SDL's key and mouse events; the mouse follows the system pointer, and gamepads
// come from SDL2.
//
// The game reads three devices:
//  - the keyboard: a DirectInput device (non-exclusive, foreground, buffered: 32 events) that GNW turns into key
//    events, and a scancode state table (0x4a2ba0) the player controls test. Since stage 2.8b4 there is no real
//    DirectInput: DirectInputCreateA (this DLL's export) hands out a DirectInput of our own whose keyboard is fed
//    by SDL's key events (plat_user32.cpp: DIK codes, the buffer, acquiring with the focus), wrapped here by the
//    session recorder.
//  - the mouse: a DirectInput device in exclusive+foreground mode -- it captured the pointer whenever
//    the game was in front. GNW adds each reading's deltas, times a sensitivity (a double at 0x45c360,
//    1.0), to its cursor (top-left 0x49d7cc/0x49d7c8, hotspot 0x49d7f0/0x49d7ec) and draws the cursor
//    itself. Here the mouse is a device of our own: each reading reports exactly the movement that puts
//    GNW's hotspot under the system pointer, mapped into the game's 4:3 picture, plus SDL's buttons (a click
//    between two readings still counts). Nothing is captured; the system arrow is hidden only over the picture
//    (display.cpp).
//  - joysticks: winmm joyGetNumDevs/joyGetDevCapsA/joyGetPosEx, up to 10. The game scales X/Y to
//    0..100 through each device's caps (under 30 / over 70 is a direction); button 1 drops a bomb and
//    button 2 is the special. Here SDL2's game controllers answer those three calls: each controller
//    (Xbox, PlayStation, Switch... hot-plugged) takes the first free of the 10 slots; the left stick or
//    the d-pad steers, A/Cross = button 1, B/Circle = button 2, then X, Y, LB, RB, Back, Start.
//    SDL2.dll is delay-loaded: without it there are just no gamepads. Those three calls are the platform
//    API's (plat_winmm.cpp, stage 2.8b2); this file records them to the session, on top.
#define _CRT_SECURE_NO_WARNINGS
#define DIRECTINPUT_VERSION 0x0300
#include "bmport.h"
#include <dinput.h>
#include <mmsystem.h>
#include <math.h>
#include <string.h>
#include "SDL.h"
#include "game_api.h"
#include "port.h"
#include "plat.h"

// ---- the mouse -----------------------------------------------------------------------------------
#define mouse_x       G(int, 0x49d7cc)
#define mouse_y       G(int, 0x49d7c8)
#define mouse_hot_x   G(int, 0x49d7f0)
#define mouse_hot_y   G(int, 0x49d7ec)
#define mouse_sens    G(double, 0x45c360)

struct Mouse : IDirectInputDeviceA {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* o) override { *o = 0; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 0; }
    HRESULT STDMETHODCALLTYPE GetCapabilities(LPDIDEVCAPS) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumObjects(LPDIENUMDEVICEOBJECTSCALLBACKA, LPVOID, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetProperty(REFGUID, LPDIPROPHEADER) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE SetProperty(REFGUID, LPCDIPROPHEADER) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Acquire() override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Unacquire() override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetDeviceState(DWORD size, LPVOID out) override {
        if (size < sizeof(DIMOUSESTATE)) return DIERR_INVALIDPARAM;
        if (!session_replaying()) read_state((DIMOUSESTATE*)out, size);
        session_io(SK_MOUSE, out, size);
        return DI_OK;
    }
    static void read_state(DIMOUSESTATE* s, DWORD size) {
        memset(s, 0, size);
        int gx, gy;
        if (!display_pointer(&gx, &gy)) return;                 // not over the game: no movement, no buttons
        double sens = mouse_sens > 0.01 ? mouse_sens : 1.0;
        s->lX = (LONG)lround((gx - (mouse_x + mouse_hot_x)) / sens);
        s->lY = (LONG)lround((gy - (mouse_y + mouse_hot_y)) / sens);
        plat::MouseState m;
        plat::mouse_read(&m);                                   // (SDL's buttons are the logical ones)
        s->rgbButtons[0] = m.buttons[0];
        s->rgbButtons[1] = m.buttons[1];
    }
    HRESULT STDMETHODCALLTYPE GetDeviceData(DWORD, LPDIDEVICEOBJECTDATA, LPDWORD n, DWORD) override {
        if (n) *n = 0;
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE SetDataFormat(LPCDIDATAFORMAT) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE SetEventNotification(HANDLE) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetObjectInfo(LPDIDEVICEOBJECTINSTANCEA, DWORD, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetDeviceInfo(LPDIDEVICEINSTANCEA) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { return DI_OK; }
};
static Mouse g_mouse;

// ---- the keyboard: SDL's keys, plus key events from the gamepads in menus ----------------------
// GNW reads the keyboard as buffered events (GetDeviceData); gamepad menu keys are appended to them.
static DWORD menu_inject(uint8_t* out, DWORD stride, DWORD room);

// The device: the platform API's keyboard (plat_user32.cpp), as DirectInput's COM object.
struct SdlKeyboard : IDirectInputDeviceA {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* o) override { *o = 0; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 0; }
    HRESULT STDMETHODCALLTYPE GetCapabilities(LPDIDEVCAPS) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumObjects(LPDIENUMDEVICEOBJECTSCALLBACKA, LPVOID, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetProperty(REFGUID, LPDIPROPHEADER) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE SetProperty(REFGUID g, LPCDIPROPHEADER p) override {
        if (&g == &DIPROP_BUFFERSIZE && p && p->dwSize >= sizeof(DIPROPDWORD))
            return (HRESULT)plat::kbd_set_buffer_size(((const DIPROPDWORD*)p)->dwData);
        return DI_OK;
    }
    HRESULT STDMETHODCALLTYPE Acquire() override { return (HRESULT)plat::kbd_acquire(); }
    HRESULT STDMETHODCALLTYPE Unacquire() override { return (HRESULT)plat::kbd_unacquire(); }
    HRESULT STDMETHODCALLTYPE GetDeviceState(DWORD n, LPVOID s) override { return (HRESULT)plat::kbd_get_state(n, s); }
    HRESULT STDMETHODCALLTYPE GetDeviceData(DWORD stride, LPDIDEVICEOBJECTDATA data, LPDWORD n, DWORD flags) override {
        return (HRESULT)plat::kbd_get_data(stride, data, (plat::DWORD*)n, flags);   // (DWORD: 32 bits either way)
    }
    HRESULT STDMETHODCALLTYPE SetDataFormat(LPCDIDATAFORMAT) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE SetEventNotification(HANDLE) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetObjectInfo(LPDIDEVICEOBJECTINSTANCEA, DWORD, DWORD) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetDeviceInfo(LPDIDEVICEINSTANCEA) override { return DIERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD, REFGUID) override { return DI_OK; }
};
static SdlKeyboard g_sdl_keyboard;

// The session recorder's wrapper around it (as it wrapped the real DirectInput keyboard before 2.8b4).

struct Keyboard : IDirectInputDeviceA {
    IDirectInputDeviceA* real;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, LPVOID* o) override { return real->QueryInterface(r, o); }
    ULONG STDMETHODCALLTYPE AddRef() override { return real->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return real->Release(); }
    HRESULT STDMETHODCALLTYPE GetCapabilities(LPDIDEVCAPS c) override { return real->GetCapabilities(c); }
    HRESULT STDMETHODCALLTYPE EnumObjects(LPDIENUMDEVICEOBJECTSCALLBACKA cb, LPVOID r, DWORD f) override { return real->EnumObjects(cb, r, f); }
    HRESULT STDMETHODCALLTYPE GetProperty(REFGUID g, LPDIPROPHEADER p) override { return real->GetProperty(g, p); }
    HRESULT STDMETHODCALLTYPE SetProperty(REFGUID g, LPCDIPROPHEADER p) override { return real->SetProperty(g, p); }
    // Windows only lets a foreground keyboard be acquired while the window is in front, and the game
    // reads the keyboard only when it got it. A recording keeps each answer; a replay gives it back
    // whatever its own window is doing. (Recordings from before that were all made in front: DI_OK.)
    HRESULT STDMETHODCALLTYPE Acquire() override {
        HRESULT hr = real->Acquire();
        if (session_replaying()) {
            const uint8_t next = session_peek_kind();
            if (next == SK_KBD_ACQUIRE) {
                int32_t v = DI_OK;
                session_io(SK_KBD_ACQUIRE, &v, sizeof v);
                return (HRESULT)v;
            }
            return DI_OK;
        }
        int32_t v = (int32_t)hr;
        session_io(SK_KBD_ACQUIRE, &v, sizeof v);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE Unacquire() override { return real->Unacquire(); }
    HRESULT STDMETHODCALLTYPE GetDeviceState(DWORD n, LPVOID s) override {
        HRESULT hr = session_replaying() ? DI_OK : real->GetDeviceState(n, s);
        session_io(SK_KBD_STATE, &hr, sizeof hr);
        session_io(SK_KBD_STATE, s, n);
        return hr;
    }
    // A session records what this hands the game (after the gamepad keys are added), and a replay hands
    // it back without reading the keyboard: the result, the count, then the events.
    HRESULT STDMETHODCALLTYPE GetDeviceData(DWORD stride, LPDIDEVICEOBJECTDATA data, LPDWORD n, DWORD flags) override {
        DWORD room = n ? *n : 0;
        HRESULT hr = DI_OK;
        if (!session_replaying()) {
            hr = real->GetDeviceData(stride, data, n, flags);
            if (SUCCEEDED(hr) && n && data && !(flags & DIGDD_PEEK))   // not in front: nothing added
                *n += menu_inject((uint8_t*)data + *n * stride, stride, room - *n);
        }
        struct { HRESULT hr; DWORD n; } head = {hr, n ? *n : 0};
        session_io(SK_KBD_DATA, &head, sizeof head);
        if (n) *n = head.n < room ? head.n : room;
        if (data && n && *n) session_io(SK_KBD_DATA, data, *n * stride);
        return head.hr;
    }
    HRESULT STDMETHODCALLTYPE SetDataFormat(LPCDIDATAFORMAT f) override { return real->SetDataFormat(f); }
    HRESULT STDMETHODCALLTYPE SetEventNotification(HANDLE e) override { return real->SetEventNotification(e); }
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND w, DWORD f) override { return real->SetCooperativeLevel(w, f); }
    HRESULT STDMETHODCALLTYPE GetObjectInfo(LPDIDEVICEOBJECTINSTANCEA o, DWORD a, DWORD b) override { return real->GetObjectInfo(o, a, b); }
    HRESULT STDMETHODCALLTYPE GetDeviceInfo(LPDIDEVICEINSTANCEA i) override { return real->GetDeviceInfo(i); }
    HRESULT STDMETHODCALLTYPE RunControlPanel(HWND w, DWORD f) override { return real->RunControlPanel(w, f); }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE i, DWORD v, REFGUID g) override { return real->Initialize(i, v, g); }
};
static Keyboard g_keyboard;

// The game's DirectInput: ours. The system mouse follows the pointer, the keyboard is SDL's (wrapped by the
// session recorder); there are no other devices (the game asks for none: its joysticks are winmm's).
struct DirectInput : IDirectInputA {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* o) override { *o = 0; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 0; }
    HRESULT STDMETHODCALLTYPE CreateDevice(REFGUID g, LPDIRECTINPUTDEVICEA* out, LPUNKNOWN) override {
        if (!out) return DIERR_INVALIDPARAM;
        *out = 0;
        if (g == GUID_SysMouse) {
            logf("input: the game's mouse is the system pointer (not captured)");
            *out = &g_mouse;
            return DI_OK;
        }
        if (g == GUID_SysKeyboard) {
            logf("input: the game's keyboard is SDL's key events");
            g_keyboard.real = &g_sdl_keyboard;
            *out = &g_keyboard;
            return DI_OK;
        }
        return DIERR_DEVICENOTREG;
    }
    HRESULT STDMETHODCALLTYPE EnumDevices(DWORD, LPDIENUMDEVICESCALLBACKA, LPVOID, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE GetDeviceStatus(REFGUID g) override {
        return g == GUID_SysMouse || g == GUID_SysKeyboard ? DI_OK : DIERR_DEVICENOTREG;
    }
    HRESULT STDMETHODCALLTYPE RunControlPanel(HWND, DWORD) override { return DI_OK; }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE, DWORD) override { return DI_OK; }
};
static DirectInput g_dinput;

// The one export: BM95.EXE imports DirectInputCreateA from DINPUT.dll, which is this DLL.
extern "C" HRESULT WINAPI DirectInputCreateA(HINSTANCE, DWORD, LPDIRECTINPUTA* out, LPUNKNOWN) {
    if (!out) return DIERR_INVALIDPARAM;
    *out = &g_dinput;
    return DI_OK;
}

// The game hides the system cursor for good and sets its own; display.cpp decides instead (hidden over
// the picture, an arrow elsewhere), so these two do nothing (on top of the platform API's).
static int WINAPI my_ShowCursor(BOOL show) { return show ? 0 : -1; }
static HCURSOR WINAPI my_SetCursor(HCURSOR) { return 0; }

// ---- gamepads ------------------------------------------------------------------------------------
// The joystick imports are the platform API's (hook/plat_winmm.cpp: SDL2 game controllers in 10 slots,
// installed first by plat_install_winmm). These wrappers go on top of them and record each answer to the
// session; a replay hands back the recorded answers and never reaches the pads.
static const int k_slots = plat::PAD_SLOTS;

// SDL2.dll is delay-loaded: is it there (next to the game)?
bool sdl_available() { return plat::os::sdl_available(); }

typedef UINT(WINAPI* joyGetNumDevs_t)();
typedef MMRESULT(WINAPI* joyGetDevCapsA_t)(UINT_PTR, LPJOYCAPSA, UINT);
typedef MMRESULT(WINAPI* joyGetPosEx_t)(UINT, LPJOYINFOEX);
static joyGetNumDevs_t real_joyGetNumDevs;
static joyGetDevCapsA_t real_joyGetDevCapsA;
static joyGetPosEx_t real_joyGetPosEx;

static UINT WINAPI my_joyGetNumDevs() {
    UINT n = session_replaying() ? (UINT)k_slots : real_joyGetNumDevs();
    session_io(SK_JOY_NUM, &n, sizeof n);
    return n;
}
static MMRESULT WINAPI my_joyGetDevCapsA(UINT_PTR id, LPJOYCAPSA caps, UINT size) {
    MMRESULT r = session_replaying() ? JOYERR_NOERROR : real_joyGetDevCapsA(id, caps, size);
    session_io(SK_JOY_CAPS, &r, sizeof r);
    session_io(SK_JOY_CAPS, caps, size);
    return r;
}
static MMRESULT WINAPI my_joyGetPosEx(UINT id, LPJOYINFOEX info) {
    DWORD size = info->dwSize;
    MMRESULT r = session_replaying() ? JOYERR_NOERROR : real_joyGetPosEx(id, info);
    session_io(SK_JOY_POS, &r, sizeof r);
    session_io(SK_JOY_POS, info, size);
    return r;
}

// ---- gamepads in the menus -----------------------------------------------------------------------
// The game's menu-key routine (0x4102b7) turns joystick edges into arrow keys and Enter itself, but
// only the screens that call it get them (not the player setup), and there is no way back and no Start.
// So the routine is rewritten without the joystick part (below), and every screen gets the pads as
// keyboard keys instead: d-pad/left stick = arrows, A = Enter, B = Escape, Start = Enter. Not in a
// match, where the pads are players and the arrows may be a keyboard player's. The game has no pause
// key -- in a match Escape only ends the attract demo (0x464938) -- but F1 opens the help screen and
// the (local) match waits under it, so there Start = F1, and A/B close it. The arena frame counter
// (0x464994) runs only while a match does (not under the help screen), which tells the two apart.
// Key repeat is GNW's own.
#define arena_frame_no G(int, 0x464994)
enum { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_ENTER, K_ESCAPE, K_F1, K_COUNT };
static const BYTE k_dik[K_COUNT] = {DIK_UP, DIK_DOWN, DIK_LEFT, DIK_RIGHT, DIK_RETURN, DIK_ESCAPE, DIK_F1};

// The menu-key routine, rewritten: the next queued key if any (a 10-entry queue at 0x460174, count at
// 0x46019c), else a joystick poll (kept: it updates the pads' previous states) and GNW's get_input.
static int menu_key() {
    int* queue = (int*)0x460174;
    int& queued = G(int, 0x46019c);
    if (queued > 0) {
        int k = queue[0];
        for (int i = 0; i < 9; i++) queue[i] = queue[i + 1];
        queued--;
        return k;
    }
    game::joy_poll();
    return (int)game::gnw_get_input(0);
}
static uint32_t __cdecl menu_key_in(const WatcomArgs&) { return (uint32_t)menu_key(); }
// no arguments; it pumps messages and runs the tickers (the arena frame), so it can't run twice to shadow
PORT_FN(menu_get_key, menu_key_in, 0, 0, PORT_NO_SHADOW,
        0x53, 0x51, 0x52, 0x56, 0x57, 0x55, 0x89, 0xe5, 0x81, 0xec, 0x24, 0, 0, 0)   // push ebx..ebp; mov ebp,esp; sub esp,0x24

static bool g_held[K_COUNT];                                    // what we have reported pressed
static DWORD g_inject_seq = 0x40000000;

static DWORD menu_inject(uint8_t* out, DWORD stride, DWORD room) {
    plat::pads_update();
    static int seen_frame_no;
    static ULONGLONG frame_moved_at;
    ULONGLONG now = GetTickCount64();
    if (arena_frame_no != seen_frame_no) { seen_frame_no = arena_frame_no; frame_moved_at = now; }
    bool in_match = now - frame_moved_at < 250;

    bool want[K_COUNT] = {};
    for (int i = 0; i < k_slots; i++) {
        SDL_GameController* c = plat::pad(i);
        if (!c) continue;
        bool start = SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_START) != 0;
        if (in_match) {
            want[K_F1] |= start;
            continue;
        }
        int x = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX);
        int y = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY);
        want[K_UP] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_UP) || y < -16000;
        want[K_DOWN] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_DOWN) || y > 16000;
        want[K_LEFT] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_LEFT) || x < -16000;
        want[K_RIGHT] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || x > 16000;
        want[K_ENTER] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_A) || start;
        want[K_ESCAPE] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_B) != 0;
    }

    DWORD n = 0;
    for (int k = 0; k < K_COUNT && n < room; k++) {
        if (want[k] == g_held[k]) continue;
        DIDEVICEOBJECTDATA e = {};
        e.dwOfs = k_dik[k];
        e.dwData = want[k] ? 0x80 : 0;
        e.dwTimeStamp = GetTickCount();
        e.dwSequence = g_inject_seq++;
        memcpy(out + n * stride, &e, stride < sizeof e ? stride : sizeof e);
        g_held[k] = want[k];
        n++;
    }
    return n;
}

void input_init() {
    real_joyGetNumDevs = (joyGetNumDevs_t)iat_patch("winmm.dll", "joyGetNumDevs", (void*)my_joyGetNumDevs);
    real_joyGetDevCapsA = (joyGetDevCapsA_t)iat_patch("winmm.dll", "joyGetDevCapsA", (void*)my_joyGetDevCapsA);
    real_joyGetPosEx = (joyGetPosEx_t)iat_patch("winmm.dll", "joyGetPosEx", (void*)my_joyGetPosEx);
    bool ok = real_joyGetNumDevs && real_joyGetDevCapsA && real_joyGetPosEx;
    bool cur = iat_patch("user32.dll", "ShowCursor", (void*)my_ShowCursor) &&
               iat_patch("user32.dll", "SetCursor", (void*)my_SetCursor);
    logf("input: joysticks %s, cursor calls %s", ok ? "recorded (SDL2 gamepads: the platform API)" : "NOT recorded",
         cur ? "redirected" : "NOT redirected");
}
