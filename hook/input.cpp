// bmport -- input: the mouse follows the Windows pointer, and gamepads come from SDL2.
//
// The game reads three devices:
//  - the keyboard: a DirectInput device (non-exclusive, buffered) that GNW turns into key events, and a
//    scancode state table (0x4a2ba0) the player controls test. It works as is and is passed through.
//  - the mouse: a DirectInput device in exclusive+foreground mode -- it captured the pointer whenever
//    the game was in front. GNW adds each reading's deltas, times a sensitivity (a double at 0x45c360,
//    1.0), to its cursor (top-left 0x49d7cc/0x49d7c8, hotspot 0x49d7f0/0x49d7ec) and draws the cursor
//    itself. Here the mouse is a device of our own: each reading reports exactly the movement that puts
//    GNW's hotspot under the Windows pointer, mapped into the game's 4:3 picture, plus the real buttons.
//    Nothing is captured; the Windows arrow is hidden only over the picture (display.cpp).
//  - joysticks: winmm joyGetNumDevs/joyGetDevCapsA/joyGetPosEx, up to 10. The game scales X/Y to
//    0..100 through each device's caps (under 30 / over 70 is a direction); button 1 drops a bomb and
//    button 2 is the special. Here SDL2's game controllers answer those three calls: each controller
//    (Xbox, PlayStation, Switch... hot-plugged) takes the first free of the 10 slots; the left stick or
//    the d-pad steers, A/Cross = button 1, B/Circle = button 2, then X, Y, LB, RB, Back, Start.
//    SDL2.dll is delay-loaded: without it there are just no gamepads.
#define _CRT_SECURE_NO_WARNINGS
#define DIRECTINPUT_VERSION 0x0300
#include "bmport.h"
#include <dinput.h>
#include <mmsystem.h>
#include <math.h>
#include <string.h>
#include "SDL.h"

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
        DIMOUSESTATE* s = (DIMOUSESTATE*)out;
        memset(out, 0, size);
        int gx, gy;
        if (!display_pointer(&gx, &gy)) return DI_OK;           // not over the game: no movement, no buttons
        double sens = mouse_sens > 0.01 ? mouse_sens : 1.0;
        s->lX = (LONG)lround((gx - (mouse_x + mouse_hot_x)) / sens);
        s->lY = (LONG)lround((gy - (mouse_y + mouse_hot_y)) / sens);
        bool swap = GetSystemMetrics(SM_SWAPBUTTON) != 0;      // GetAsyncKeyState reads physical buttons
        if (GetAsyncKeyState(swap ? VK_RBUTTON : VK_LBUTTON) & 0x8000) s->rgbButtons[0] = 0x80;
        if (GetAsyncKeyState(swap ? VK_LBUTTON : VK_RBUTTON) & 0x8000) s->rgbButtons[1] = 0x80;
        return DI_OK;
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

// The game's DirectInput: the real one, except that the system mouse is ours.
struct DirectInput : IDirectInputA {
    IDirectInputA* real;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, LPVOID* o) override { return real->QueryInterface(r, o); }
    ULONG STDMETHODCALLTYPE AddRef() override { return real->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return real->Release(); }
    HRESULT STDMETHODCALLTYPE CreateDevice(REFGUID g, LPDIRECTINPUTDEVICEA* out, LPUNKNOWN outer) override {
        if (g == GUID_SysMouse) {
            logf("input: the game's mouse is the Windows pointer (not captured)");
            *out = &g_mouse;
            return DI_OK;
        }
        return real->CreateDevice(g, out, outer);
    }
    HRESULT STDMETHODCALLTYPE EnumDevices(DWORD t, LPDIENUMDEVICESCALLBACKA cb, LPVOID ref, DWORD f) override {
        return real->EnumDevices(t, cb, ref, f);
    }
    HRESULT STDMETHODCALLTYPE GetDeviceStatus(REFGUID g) override { return real->GetDeviceStatus(g); }
    HRESULT STDMETHODCALLTYPE RunControlPanel(HWND w, DWORD f) override { return real->RunControlPanel(w, f); }
    HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE i, DWORD v) override { return real->Initialize(i, v); }
};
static DirectInput g_dinput;

// The one export: BM95.EXE imports DirectInputCreateA from DINPUT.dll, which is this DLL.
typedef HRESULT(WINAPI* DirectInputCreateA_t)(HINSTANCE, DWORD, LPDIRECTINPUTA*, LPUNKNOWN);
extern "C" HRESULT WINAPI DirectInputCreateA(HINSTANCE inst, DWORD version, LPDIRECTINPUTA* out, LPUNKNOWN outer) {
    static HMODULE real_dll;
    if (!real_dll) {
        char path[MAX_PATH];
        GetSystemDirectoryA(path, MAX_PATH);                    // WOW64 redirects this to SysWOW64 for us
        lstrcatA(path, "\\dinput.dll");
        real_dll = LoadLibraryA(path);
    }
    DirectInputCreateA_t real = real_dll ? (DirectInputCreateA_t)GetProcAddress(real_dll, "DirectInputCreateA") : 0;
    if (!real) return E_FAIL;
    HRESULT hr = real(inst, version, &g_dinput.real, outer);
    if (FAILED(hr)) return hr;
    *out = &g_dinput;
    return hr;
}

// The game hides the Windows cursor for good and sets its own; display.cpp decides instead (hidden over
// the picture, an arrow elsewhere), so these two do nothing.
static int WINAPI my_ShowCursor(BOOL show) { return show ? 0 : -1; }
static HCURSOR WINAPI my_SetCursor(HCURSOR) { return 0; }

// ---- gamepads ------------------------------------------------------------------------------------
static const int k_slots = 10;                                  // the game reads at most 10 joysticks
static SDL_GameController* g_pad[k_slots];
static SDL_JoystickID g_pad_id[k_slots];
static bool g_sdl;                                              // SDL2 loaded and the controllers up
static uint64_t g_pumped_at;                                    // game frame of the last event pump

static void pads_init() {
    static bool tried;
    if (tried) return;
    tried = true;
    if (!LoadLibraryA("SDL2.dll")) { logf("input: no SDL2.dll next to the game, so no gamepads"); return; }
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_GAMECONTROLLER) != 0) { logf("input: SDL_Init failed: %s", SDL_GetError()); return; }
    SDL_version v; SDL_GetVersion(&v);
    logf("input: SDL %d.%d.%d game controllers ready", v.major, v.minor, v.patch);
    g_sdl = true;
}

// Open new controllers into free slots and close removed ones; at most once per game frame.
static void pads_pump() {
    if (!g_sdl) return;
    uint64_t f = frame_count();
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
            for (int i = 0; i < k_slots; i++) if (g_pad[i] && g_pad_id[i] == id) have = true;
            int slot = -1;
            for (int i = 0; i < k_slots && slot < 0 && !have; i++) if (!g_pad[i]) slot = i;
            if (slot < 0) { SDL_GameControllerClose(c); continue; }
            g_pad[slot] = c; g_pad_id[slot] = id;
            logf("input: gamepad '%s' is joystick %d", SDL_GameControllerName(c), slot + 1);
        } else if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
            for (int i = 0; i < k_slots; i++)
                if (g_pad[i] && g_pad_id[i] == e.cdevice.which) {
                    logf("input: joystick %d ('%s') unplugged", i + 1, SDL_GameControllerName(g_pad[i]));
                    SDL_GameControllerClose(g_pad[i]);
                    g_pad[i] = 0;
                }
        }
    }
    SDL_GameControllerUpdate();
}

static UINT WINAPI my_joyGetNumDevs() { pads_init(); pads_pump(); return k_slots; }

static MMRESULT WINAPI my_joyGetDevCapsA(UINT_PTR id, LPJOYCAPSA caps, UINT size) {
    pads_init(); pads_pump();
    if (id >= k_slots || !g_pad[id]) return JOYERR_UNPLUGGED;
    JOYCAPSA c = {};
    c.wMid = 1; c.wPid = 1;
    lstrcpynA(c.szPname, SDL_GameControllerName(g_pad[id]) ? SDL_GameControllerName(g_pad[id]) : "Gamepad", MAXPNAMELEN);
    c.wXmax = c.wYmax = 65535;
    c.wNumButtons = c.wMaxButtons = 8;
    c.wNumAxes = c.wMaxAxes = 2;
    c.wPeriodMin = 10; c.wPeriodMax = 1000;
    memcpy(caps, &c, size < sizeof c ? size : sizeof c);
    return JOYERR_NOERROR;
}

static MMRESULT WINAPI my_joyGetPosEx(UINT id, LPJOYINFOEX info) {
    pads_init(); pads_pump();
    if (id >= k_slots || !g_pad[id]) return JOYERR_UNPLUGGED;
    SDL_GameController* c = g_pad[id];
    // the left stick, as winmm's 0..65535; the d-pad, when held, wins
    int x = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX) + 32768;
    int y = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY) + 32768;
    if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) x = 0;
    if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) x = 65535;
    if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_UP)) y = 0;
    if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) y = 65535;
    static const SDL_GameControllerButton order[8] = {
        SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
        SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
        SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_START};
    DWORD buttons = 0, count = 0;
    for (int b = 0; b < 8; b++)
        if (SDL_GameControllerGetButton(c, order[b])) { buttons |= 1u << b; count++; }
    DWORD size = info->dwSize;
    memset(info, 0, size);
    info->dwSize = size;
    info->dwFlags = JOY_RETURNX | JOY_RETURNY | JOY_RETURNBUTTONS;
    info->dwXpos = (DWORD)(x > 65535 ? 65535 : x);
    info->dwYpos = (DWORD)(y > 65535 ? 65535 : y);
    info->dwButtons = buttons;
    info->dwButtonNumber = count;
    return JOYERR_NOERROR;
}

void input_init() {
    bool ok = iat_patch("winmm.dll", "joyGetNumDevs", (void*)my_joyGetNumDevs) &&
              iat_patch("winmm.dll", "joyGetDevCapsA", (void*)my_joyGetDevCapsA) &&
              iat_patch("winmm.dll", "joyGetPosEx", (void*)my_joyGetPosEx);
    bool cur = iat_patch("user32.dll", "ShowCursor", (void*)my_ShowCursor) &&
               iat_patch("user32.dll", "SetCursor", (void*)my_SetCursor);
    logf("input: joysticks %s, cursor calls %s", ok ? "redirected to SDL2 gamepads" : "NOT redirected",
         cur ? "redirected" : "NOT redirected");
}
