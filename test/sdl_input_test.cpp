// sdl_input_test -- the platform API's window and input over SDL (hook/plat_user32.cpp, stage 2.8b4).
//
// Everything runs against HIDDEN SDL windows (nothing shows on screen, nothing takes the focus): the events a real
// window would get are made with SDL_PushEvent, and what the shims make of them is checked:
//   - the SDL scancode <-> DIK table: a round trip for every key either way, and every DIK_* of dinput.h against
//     the SDL scancode it must come from (the ones SDL has no key for listed apart)
//   - the window's messages: creation, focus gained / lost (WM_ACTIVATEAPP 1 / 0 and their neighbours, in Windows'
//     order, once per change), exposure -> WM_PAINT until validated, UpdateWindow / GetUpdateRect, close ->
//     WM_SYSCOMMAND(SC_CLOSE) -> WM_CLOSE -> WM_DESTROY, key messages (VK, lParam bits, Alt -> WM_SYSKEYDOWN),
//     TranslateMessage's WM_CHAR, mouse WM_SETCURSOR + WM_MOUSEMOVE, the keyboard hook (the game's global one
//     fails as on NT; a thread hook is called and may swallow a key)
//   - DirectInput's keyboard: acquire only with the focus, DI_NOEFFECT when acquired, GetDeviceData's records
//     (DIK, 0x80 / 0, time stamp, sequence) at any stride, PEEK, the 32-event buffer overflowing
//     (DI_BUFFEROVERFLOW once, the oldest kept), repeats not buffered, GetDeviceState, focus loss -> INPUTLOST
//   - the mouse: relative motion and wheel summed between reads, a click between two reads reported once
//   - GetKeyState / GetAsyncKeyState, wsprintfA, LoadCursorA, GetStockObject, GetSystemMetrics
//
//   test\build\sdl_input_test.exe [-v]
// Exit code: the number of failed checks.
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define DIRECTINPUT_VERSION 0x0300
#include <windows.h>
#include <dinput.h>
#include "../hook/plat.h"
#define SDL_MAIN_HANDLED
#include "SDL.h"
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

static int g_fail, g_checks;
static bool g_verbose;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } else if (g_verbose) { printf("ok   "); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---- the table ------------------------------------------------------------------------------------------------
struct Pair { int dik; SDL_Scancode sc; const char* name; };
static const Pair k_pairs[] = {
#define P(d, s) {d, s, #d}
    P(DIK_ESCAPE, SDL_SCANCODE_ESCAPE), P(DIK_1, SDL_SCANCODE_1), P(DIK_2, SDL_SCANCODE_2), P(DIK_3, SDL_SCANCODE_3),
    P(DIK_4, SDL_SCANCODE_4), P(DIK_5, SDL_SCANCODE_5), P(DIK_6, SDL_SCANCODE_6), P(DIK_7, SDL_SCANCODE_7),
    P(DIK_8, SDL_SCANCODE_8), P(DIK_9, SDL_SCANCODE_9), P(DIK_0, SDL_SCANCODE_0), P(DIK_MINUS, SDL_SCANCODE_MINUS),
    P(DIK_EQUALS, SDL_SCANCODE_EQUALS), P(DIK_BACK, SDL_SCANCODE_BACKSPACE), P(DIK_TAB, SDL_SCANCODE_TAB),
    P(DIK_Q, SDL_SCANCODE_Q), P(DIK_W, SDL_SCANCODE_W), P(DIK_E, SDL_SCANCODE_E), P(DIK_R, SDL_SCANCODE_R),
    P(DIK_T, SDL_SCANCODE_T), P(DIK_Y, SDL_SCANCODE_Y), P(DIK_U, SDL_SCANCODE_U), P(DIK_I, SDL_SCANCODE_I),
    P(DIK_O, SDL_SCANCODE_O), P(DIK_P, SDL_SCANCODE_P), P(DIK_LBRACKET, SDL_SCANCODE_LEFTBRACKET),
    P(DIK_RBRACKET, SDL_SCANCODE_RIGHTBRACKET), P(DIK_RETURN, SDL_SCANCODE_RETURN), P(DIK_LCONTROL, SDL_SCANCODE_LCTRL),
    P(DIK_A, SDL_SCANCODE_A), P(DIK_S, SDL_SCANCODE_S), P(DIK_D, SDL_SCANCODE_D), P(DIK_F, SDL_SCANCODE_F),
    P(DIK_G, SDL_SCANCODE_G), P(DIK_H, SDL_SCANCODE_H), P(DIK_J, SDL_SCANCODE_J), P(DIK_K, SDL_SCANCODE_K),
    P(DIK_L, SDL_SCANCODE_L), P(DIK_SEMICOLON, SDL_SCANCODE_SEMICOLON), P(DIK_APOSTROPHE, SDL_SCANCODE_APOSTROPHE),
    P(DIK_GRAVE, SDL_SCANCODE_GRAVE), P(DIK_LSHIFT, SDL_SCANCODE_LSHIFT), P(DIK_BACKSLASH, SDL_SCANCODE_BACKSLASH),
    P(DIK_Z, SDL_SCANCODE_Z), P(DIK_X, SDL_SCANCODE_X), P(DIK_C, SDL_SCANCODE_C), P(DIK_V, SDL_SCANCODE_V),
    P(DIK_B, SDL_SCANCODE_B), P(DIK_N, SDL_SCANCODE_N), P(DIK_M, SDL_SCANCODE_M), P(DIK_COMMA, SDL_SCANCODE_COMMA),
    P(DIK_PERIOD, SDL_SCANCODE_PERIOD), P(DIK_SLASH, SDL_SCANCODE_SLASH), P(DIK_RSHIFT, SDL_SCANCODE_RSHIFT),
    P(DIK_MULTIPLY, SDL_SCANCODE_KP_MULTIPLY), P(DIK_LMENU, SDL_SCANCODE_LALT), P(DIK_SPACE, SDL_SCANCODE_SPACE),
    P(DIK_CAPITAL, SDL_SCANCODE_CAPSLOCK), P(DIK_F1, SDL_SCANCODE_F1), P(DIK_F2, SDL_SCANCODE_F2),
    P(DIK_F3, SDL_SCANCODE_F3), P(DIK_F4, SDL_SCANCODE_F4), P(DIK_F5, SDL_SCANCODE_F5), P(DIK_F6, SDL_SCANCODE_F6),
    P(DIK_F7, SDL_SCANCODE_F7), P(DIK_F8, SDL_SCANCODE_F8), P(DIK_F9, SDL_SCANCODE_F9), P(DIK_F10, SDL_SCANCODE_F10),
    P(DIK_NUMLOCK, SDL_SCANCODE_NUMLOCKCLEAR), P(DIK_SCROLL, SDL_SCANCODE_SCROLLLOCK), P(DIK_NUMPAD7, SDL_SCANCODE_KP_7),
    P(DIK_NUMPAD8, SDL_SCANCODE_KP_8), P(DIK_NUMPAD9, SDL_SCANCODE_KP_9), P(DIK_SUBTRACT, SDL_SCANCODE_KP_MINUS),
    P(DIK_NUMPAD4, SDL_SCANCODE_KP_4), P(DIK_NUMPAD5, SDL_SCANCODE_KP_5), P(DIK_NUMPAD6, SDL_SCANCODE_KP_6),
    P(DIK_ADD, SDL_SCANCODE_KP_PLUS), P(DIK_NUMPAD1, SDL_SCANCODE_KP_1), P(DIK_NUMPAD2, SDL_SCANCODE_KP_2),
    P(DIK_NUMPAD3, SDL_SCANCODE_KP_3), P(DIK_NUMPAD0, SDL_SCANCODE_KP_0), P(DIK_DECIMAL, SDL_SCANCODE_KP_PERIOD),
    P(DIK_OEM_102, SDL_SCANCODE_NONUSBACKSLASH), P(DIK_F11, SDL_SCANCODE_F11), P(DIK_F12, SDL_SCANCODE_F12),
    P(DIK_F13, SDL_SCANCODE_F13), P(DIK_F14, SDL_SCANCODE_F14), P(DIK_F15, SDL_SCANCODE_F15),
    P(DIK_KANA, SDL_SCANCODE_INTERNATIONAL2), P(DIK_ABNT_C1, SDL_SCANCODE_INTERNATIONAL1),
    P(DIK_CONVERT, SDL_SCANCODE_INTERNATIONAL4), P(DIK_NOCONVERT, SDL_SCANCODE_INTERNATIONAL5),
    P(DIK_YEN, SDL_SCANCODE_INTERNATIONAL3), P(DIK_NUMPADEQUALS, SDL_SCANCODE_KP_EQUALS),
    P(DIK_PREVTRACK, SDL_SCANCODE_AUDIOPREV), P(DIK_NEXTTRACK, SDL_SCANCODE_AUDIONEXT),
    P(DIK_NUMPADENTER, SDL_SCANCODE_KP_ENTER), P(DIK_RCONTROL, SDL_SCANCODE_RCTRL), P(DIK_MUTE, SDL_SCANCODE_AUDIOMUTE),
    P(DIK_CALCULATOR, SDL_SCANCODE_CALCULATOR), P(DIK_PLAYPAUSE, SDL_SCANCODE_AUDIOPLAY),
    P(DIK_MEDIASTOP, SDL_SCANCODE_AUDIOSTOP), P(DIK_VOLUMEDOWN, SDL_SCANCODE_VOLUMEDOWN),
    P(DIK_VOLUMEUP, SDL_SCANCODE_VOLUMEUP), P(DIK_WEBHOME, SDL_SCANCODE_AC_HOME), P(DIK_NUMPADCOMMA, SDL_SCANCODE_KP_COMMA),
    P(DIK_DIVIDE, SDL_SCANCODE_KP_DIVIDE), P(DIK_SYSRQ, SDL_SCANCODE_PRINTSCREEN), P(DIK_RMENU, SDL_SCANCODE_RALT),
    P(DIK_PAUSE, SDL_SCANCODE_PAUSE), P(DIK_HOME, SDL_SCANCODE_HOME), P(DIK_UP, SDL_SCANCODE_UP),
    P(DIK_PRIOR, SDL_SCANCODE_PAGEUP), P(DIK_LEFT, SDL_SCANCODE_LEFT), P(DIK_RIGHT, SDL_SCANCODE_RIGHT),
    P(DIK_END, SDL_SCANCODE_END), P(DIK_DOWN, SDL_SCANCODE_DOWN), P(DIK_NEXT, SDL_SCANCODE_PAGEDOWN),
    P(DIK_INSERT, SDL_SCANCODE_INSERT), P(DIK_DELETE, SDL_SCANCODE_DELETE), P(DIK_LWIN, SDL_SCANCODE_LGUI),
    P(DIK_RWIN, SDL_SCANCODE_RGUI), P(DIK_APPS, SDL_SCANCODE_APPLICATION), P(DIK_POWER, SDL_SCANCODE_POWER),
    P(DIK_SLEEP, SDL_SCANCODE_SLEEP), P(DIK_WEBSEARCH, SDL_SCANCODE_AC_SEARCH),
    P(DIK_WEBFAVORITES, SDL_SCANCODE_AC_BOOKMARKS), P(DIK_WEBREFRESH, SDL_SCANCODE_AC_REFRESH),
    P(DIK_WEBSTOP, SDL_SCANCODE_AC_STOP), P(DIK_WEBFORWARD, SDL_SCANCODE_AC_FORWARD), P(DIK_WEBBACK, SDL_SCANCODE_AC_BACK),
    P(DIK_MYCOMPUTER, SDL_SCANCODE_COMPUTER), P(DIK_MAIL, SDL_SCANCODE_MAIL), P(DIK_MEDIASELECT, SDL_SCANCODE_MEDIASELECT),
#undef P
};
// DIK_* keys SDL2 has no scancode for (Japanese NEC PC-98 keys, the Brazilian keypad '.', Wake)
static const int k_unmapped[] = {DIK_AT, DIK_COLON, DIK_UNDERLINE, DIK_KANJI, DIK_STOP, DIK_AX, DIK_UNLABELED,
                                 DIK_ABNT_C2, DIK_WAKE};

static void test_table() {
    int mapped_sc = 0, mapped_dik = 0;
    for (int sc = 0; sc < SDL_NUM_SCANCODES; sc++) {
        const uint8_t dik = plat::dik_from_scancode(sc);
        if (!dik) continue;
        mapped_sc++;
        const int back = plat::scancode_from_dik(dik);
        CHECK(back && plat::dik_from_scancode(back) == dik, "scancode %d -> DIK 0x%02x -> scancode %d", sc, dik, back);
    }
    for (int d = 0; d < 256; d++) {
        const int sc = plat::scancode_from_dik((uint8_t)d);
        if (!sc) continue;
        mapped_dik++;
        CHECK(plat::dik_from_scancode(sc) == d, "DIK 0x%02x -> scancode %d -> DIK 0x%02x", d, sc, plat::dik_from_scancode(sc));
    }
    for (const Pair& p : k_pairs) {
        CHECK(plat::dik_from_scancode(p.sc) == p.dik, "%s (0x%02x) from %s: got 0x%02x", p.name, p.dik,
              SDL_GetScancodeName(p.sc), plat::dik_from_scancode(p.sc));
        CHECK(plat::scancode_from_dik((uint8_t)p.dik) == p.sc, "%s -> %s: got %d", p.name, SDL_GetScancodeName(p.sc),
              plat::scancode_from_dik((uint8_t)p.dik));
    }
    for (int d : k_unmapped) CHECK(plat::scancode_from_dik((uint8_t)d) == 0, "DIK 0x%02x has no SDL key", d);
    CHECK(plat::dik_from_scancode(SDL_SCANCODE_NONUSHASH) == DIK_BACKSLASH, "ISO '#' is DIK_BACKSLASH");
    CHECK(plat::dik_from_scancode(SDL_SCANCODE_MUTE) == DIK_MUTE, "SDL's second mute is DIK_MUTE");
    CHECK(plat::dik_from_scancode(0) == 0 && plat::dik_from_scancode(SDL_NUM_SCANCODES) == 0 &&
              plat::dik_from_scancode(-1) == 0, "out-of-range scancodes: no DIK");
    printf("table: %d SDL scancodes -> %d DIK codes (%d named DIK_* checked, %d without an SDL key)\n", mapped_sc,
           mapped_dik, (int)(sizeof k_pairs / sizeof k_pairs[0]), (int)(sizeof k_unmapped / sizeof k_unmapped[0]));
}

// ---- a window procedure that logs ------------------------------------------------------------------------------
struct Msg { plat::HWND hwnd; plat::UINT msg; plat::WPARAM wp; plat::LPARAM lp; };
static std::vector<Msg> g_log;
static bool g_default = true;                    // pass everything on to DefWindowProcA
static plat::LRESULT PLAT_API test_proc(plat::HWND h, plat::UINT m, plat::WPARAM wp, plat::LPARAM lp) {
    g_log.push_back(Msg{h, m, wp, lp});
    if (m == plat::PLAT_WM_PAINT) {
        plat::RECT r;
        plat::GetUpdateRect(h, &r, 0);
    }
    return g_default ? plat::DefWindowProcA(h, m, wp, lp) : 0;
}

// the messages of interest, in order (others the window system might add are dropped)
static std::vector<Msg> only(const std::vector<plat::UINT>& kinds) {
    std::vector<Msg> r;
    for (const Msg& m : g_log)
        for (plat::UINT k : kinds) if (m.msg == k) { r.push_back(m); break; }
    return r;
}
static std::string describe(const std::vector<Msg>& v) {
    std::string s;
    char b[64];
    for (const Msg& m : v) { sprintf(b, "%s%x(%x,%x)", s.empty() ? "" : " ", m.msg, (unsigned)m.wp, (unsigned)m.lp); s += b; }
    return s;
}

// drain the queue the way the game does (Peek / Translate / Dispatch)
static int pump() {
    plat::MSG m;
    int n = 0;
    while (plat::PeekMessageA(&m, 0, 0, 0, plat::PLAT_PM_REMOVE)) {
        plat::TranslateMessage(&m);
        plat::DispatchMessageA(&m);
        if (++n > 1000) break;
    }
    return n;
}

static void push_window(SDL_Window* w, Uint8 what, int d1 = 0, int d2 = 0) {
    SDL_Event e = {};
    e.type = SDL_WINDOWEVENT;
    e.window.windowID = SDL_GetWindowID(w);
    e.window.event = what;
    e.window.data1 = d1;
    e.window.data2 = d2;
    SDL_PushEvent(&e);
}
static void push_key(SDL_Window* w, SDL_Scancode sc, bool down, bool repeat = false) {
    SDL_Event e = {};
    e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    e.key.windowID = SDL_GetWindowID(w);
    e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    e.key.repeat = repeat ? 1 : 0;
    e.key.keysym.scancode = sc;
    e.key.keysym.sym = SDL_GetKeyFromScancode(sc);
    SDL_PushEvent(&e);
}
static void push_motion(SDL_Window* w, int x, int y, int dx, int dy) {
    SDL_Event e = {};
    e.type = SDL_MOUSEMOTION;
    e.motion.windowID = SDL_GetWindowID(w);
    e.motion.x = x; e.motion.y = y; e.motion.xrel = dx; e.motion.yrel = dy;
    SDL_PushEvent(&e);
}
static void push_button(SDL_Window* w, int button, bool down, int x = 10, int y = 10) {
    SDL_Event e = {};
    e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    e.button.windowID = SDL_GetWindowID(w);
    e.button.button = (Uint8)button;
    e.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    e.button.x = x; e.button.y = y;
    SDL_PushEvent(&e);
}
static void push_wheel(SDL_Window* w, int y) {
    SDL_Event e = {};
    e.type = SDL_MOUSEWHEEL;
    e.wheel.windowID = SDL_GetWindowID(w);
    e.wheel.y = y;
    e.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
    SDL_PushEvent(&e);
}

static plat::HHOOK g_hook;
static int g_hook_calls;
static bool g_hook_swallow;
static plat::LRESULT PLAT_API test_hook(int code, plat::WPARAM wp, plat::LPARAM lp) {
    g_hook_calls++;
    if (g_hook_swallow && code == (int)plat::PLAT_HC_ACTION && wp == 'Q') return 1;
    return plat::CallNextHookEx(g_hook, code, wp, lp);
}

namespace plat {           // (inside it, plat's Win32 names win over windows.h's)
static void test_window() {
    CHECK(video_init(), "SDL video up");

    // the class
    WNDCLASSA wc = {};
    wc.style = 3;
    wc.lpfnWndProc = test_proc;
    wc.lpszClassName = "Test Class";
    const ATOM atom = RegisterClassA(&wc);
    CHECK(atom != 0, "RegisterClassA");
    SetLastError(0);
    CHECK(RegisterClassA(&wc) == 0 && GetLastError() == PLAT_ERROR_CLASS_ALREADY_EXISTS, "a second RegisterClassA: %u",
          GetLastError());
    SetLastError(0);
    CHECK(CreateWindowExA(0, "No Such Class", "", 0, 0, 0, 10, 10, 0, 0, 0, 0) == 0 &&
              GetLastError() == PLAT_ERROR_CANNOT_FIND_WND_CLASS, "unknown class: %u", GetLastError());

    // creation (hidden: no WS_VISIBLE): WM_NCCREATE then WM_CREATE, nothing to paint
    g_log.clear();
    HWND hwnd = CreateWindowExA(0, "test class", "sdl_input_test", PLAT_WS_POPUP, PLAT_CW_USEDEFAULT, 0, 320, 240, 0, 0,
                                0, 0);
    CHECK(hwnd != 0, "CreateWindowExA (class name in another case)");
    if (!hwnd) return;
    SDL_Window* sdl = window_sdl(hwnd);
    CHECK(sdl && (SDL_GetWindowFlags(sdl) & SDL_WINDOW_HIDDEN), "a hidden SDL window behind it");
    CHECK(g_log.size() >= 2 && g_log[0].msg == PLAT_WM_NCCREATE && g_log[1].msg == PLAT_WM_CREATE,
          "creation: %s", describe(g_log).c_str());
    CHECK(CreateWindowExA(0, (LPCSTR)(uintptr_t)atom, "by atom", 0, 0, 0, 8, 8, 0, 0, 0, 0) != 0, "class by atom");
    MSG m;
    pump();
    CHECK(!PeekMessageA(&m, 0, 0, 0, PLAT_PM_REMOVE), "nothing queued after creation");
    RECT r = {1, 1, 1, 1};
    CHECK(!GetUpdateRect(hwnd, &r, 0) && r.right == 0, "hidden: nothing to paint");
    CHECK(SetWindowTextA(hwnd, "renamed") && !strcmp(SDL_GetWindowTitle(sdl), "renamed"), "SetWindowTextA");
    CHECK(GetActiveWindow() == 0 && !window_focused(hwnd), "not focused yet");

    // focus: gained, gained again (no change), lost
    const std::vector<UINT> focus = {PLAT_WM_ACTIVATEAPP, PLAT_WM_ACTIVATE, PLAT_WM_SETFOCUS, PLAT_WM_KILLFOCUS};
    g_log.clear();
    push_window(sdl, SDL_WINDOWEVENT_FOCUS_GAINED);
    pump();
    auto f = only(focus);
    CHECK(f.size() == 3 && f[0].msg == PLAT_WM_ACTIVATEAPP && f[0].wp == 1 && f[1].msg == PLAT_WM_ACTIVATE &&
              f[1].wp == PLAT_WA_ACTIVE && f[2].msg == PLAT_WM_SETFOCUS, "focus gained: %s", describe(f).c_str());
    CHECK(window_focused(hwnd) && window_focused(0) && GetActiveWindow() == hwnd, "focused");
    g_log.clear();
    push_window(sdl, SDL_WINDOWEVENT_FOCUS_GAINED);
    pump();
    CHECK(only(focus).empty(), "focus gained twice: one activation (%s)", describe(only(focus)).c_str());
    g_log.clear();
    push_window(sdl, SDL_WINDOWEVENT_FOCUS_LOST);
    pump();
    f = only(focus);
    CHECK(f.size() == 3 && f[0].msg == PLAT_WM_ACTIVATE && f[0].wp == PLAT_WA_INACTIVE &&
              f[1].msg == PLAT_WM_ACTIVATEAPP && f[1].wp == 0 && f[2].msg == PLAT_WM_KILLFOCUS,
          "focus lost: %s", describe(f).c_str());
    CHECK(!window_focused(hwnd) && GetActiveWindow() == 0, "not focused");
    // the sent messages are delivered inside PeekMessageA, which returns nothing for them
    push_window(sdl, SDL_WINDOWEVENT_FOCUS_GAINED);
    g_log.clear();
    CHECK(!PeekMessageA(&m, 0, 0, 0, PLAT_PM_REMOVE) && only(focus).size() == 3,
          "focus messages are sent, not posted: %s", describe(g_log).c_str());

    // exposure: WM_PAINT until DefWindowProcA validates; GetUpdateRect the whole client area; UpdateWindow sends it
    g_log.clear();
    push_window(sdl, SDL_WINDOWEVENT_EXPOSED);
    CHECK(PeekMessageA(&m, 0, 0, 0, PLAT_PM_REMOVE) && m.message == PLAT_WM_PAINT && m.hwnd == hwnd, "exposed: WM_PAINT");
    CHECK(PeekMessageA(&m, 0, 0, 0, PLAT_PM_REMOVE) && m.message == PLAT_WM_PAINT, "WM_PAINT stays until validated");
    CHECK(GetUpdateRect(hwnd, &r, 0) && r.left == 0 && r.top == 0 && r.right == 320 && r.bottom == 240,
          "GetUpdateRect: %ld %ld %ld %ld", r.left, r.top, r.right, r.bottom);
    CHECK(PeekMessageA(&m, 0, PLAT_WM_KEYDOWN, PLAT_WM_KEYUP, PLAT_PM_NOREMOVE) == 0, "WM_PAINT outside a filter");
    DispatchMessageA(&m);
    CHECK(!PeekMessageA(&m, 0, 0, 0, PLAT_PM_REMOVE) && !GetUpdateRect(hwnd, &r, 0), "validated by DefWindowProcA");
    push_window(sdl, SDL_WINDOWEVENT_EXPOSED);
    pump_events();
    g_log.clear();
    CHECK(UpdateWindow(hwnd) && g_log.size() == 1 && g_log[0].msg == PLAT_WM_PAINT, "UpdateWindow sends WM_PAINT");
    g_log.clear();
    CHECK(UpdateWindow(hwnd) && g_log.empty(), "UpdateWindow on a valid window sends nothing");

    // keys: messages
    g_log.clear();
    push_key(sdl, SDL_SCANCODE_A, true);
    push_key(sdl, SDL_SCANCODE_A, true, true);                 // auto-repeat
    push_key(sdl, SDL_SCANCODE_A, false);
    push_key(sdl, SDL_SCANCODE_KP_ENTER, true);
    push_key(sdl, SDL_SCANCODE_KP_ENTER, false);
    push_key(sdl, SDL_SCANCODE_LALT, true);
    push_key(sdl, SDL_SCANCODE_RETURN, true);
    push_key(sdl, SDL_SCANCODE_RETURN, false);
    push_key(sdl, SDL_SCANCODE_LALT, false);
    pump();
    const WPARAM a = (SDL_GetModState() & KMOD_CAPS) ? 'A' : 'a';     // (Caps Lock as the real keyboard has it)
    auto k = only({PLAT_WM_KEYDOWN, PLAT_WM_KEYUP, PLAT_WM_SYSKEYDOWN, PLAT_WM_SYSKEYUP, PLAT_WM_CHAR, PLAT_WM_SYSCHAR});
    const Msg want[] = {
        {hwnd, PLAT_WM_KEYDOWN, 'A', 0x001e0001}, {hwnd, PLAT_WM_CHAR, a, 0x001e0001},
        {hwnd, PLAT_WM_KEYDOWN, 'A', 0x401e0001}, {hwnd, PLAT_WM_CHAR, a, 0x401e0001},
        {hwnd, PLAT_WM_KEYUP, 'A', (LPARAM)0xc01e0001u},
        {hwnd, PLAT_WM_KEYDOWN, PLAT_VK_RETURN, 0x011c0001}, {hwnd, PLAT_WM_CHAR, '\r', 0x011c0001},
        {hwnd, PLAT_WM_KEYUP, PLAT_VK_RETURN, (LPARAM)0xc11c0001u},
        {hwnd, PLAT_WM_SYSKEYDOWN, PLAT_VK_MENU, 0x20380001},
        {hwnd, PLAT_WM_SYSKEYDOWN, PLAT_VK_RETURN, 0x201c0001}, {hwnd, PLAT_WM_SYSCHAR, '\r', 0x201c0001},
        {hwnd, PLAT_WM_SYSKEYUP, PLAT_VK_RETURN, (LPARAM)0xe01c0001u},
        {hwnd, PLAT_WM_SYSKEYUP, PLAT_VK_MENU, (LPARAM)0xe0380001u},
    };
    bool same = k.size() == sizeof want / sizeof want[0];
    for (size_t i = 0; same && i < k.size(); i++)
        same = k[i].hwnd == want[i].hwnd && k[i].msg == want[i].msg && k[i].wp == want[i].wp && k[i].lp == want[i].lp;
    CHECK(same, "key messages: %s", describe(k).c_str());

    // the keyboard hook: the game's (global, no module) fails as on NT; a thread hook sees keys and may swallow one
    SetLastError(0);
    CHECK(SetWindowsHookExA(PLAT_WH_KEYBOARD, test_hook, 0, 0) == 0 && GetLastError() == PLAT_ERROR_HOOK_NEEDS_HMOD,
          "global hook without a module: %u", GetLastError());
    SetLastError(0);
    CHECK(!UnhookWindowsHookEx(0) && GetLastError() == PLAT_ERROR_INVALID_HOOK_HANDLE, "UnhookWindowsHookEx(0)");
    g_hook = SetWindowsHookExA(PLAT_WH_KEYBOARD, test_hook, 0, (DWORD)SDL_ThreadID());
    CHECK(g_hook != 0, "thread hook");
    g_hook_calls = 0;
    g_hook_swallow = true;
    g_log.clear();
    push_key(sdl, SDL_SCANCODE_Q, true);
    push_key(sdl, SDL_SCANCODE_W, true);
    pump();
    k = only({PLAT_WM_KEYDOWN});
    CHECK(g_hook_calls == 2 && k.size() == 1 && k[0].wp == 'W', "hook called twice, swallowed Q: %d %s", g_hook_calls,
          describe(k).c_str());
    CHECK(UnhookWindowsHookEx(g_hook), "unhook");
    push_key(sdl, SDL_SCANCODE_Q, false);
    push_key(sdl, SDL_SCANCODE_W, false);
    pump();

    // DirectInput's keyboard
    CHECK(kbd_get_data(16, 0, 0, 0) == (int32_t)PLAT_DIERR_INVALIDPARAM, "GetDeviceData without a count");
    DWORD n = 32;
    CHECK(kbd_get_data(16, 0, &n, 0) == (int32_t)PLAT_DIERR_NOTBUFFERED, "unbuffered until DIPROP_BUFFERSIZE");
    CHECK(kbd_set_buffer_size(32) == 0, "buffer size 32");
    push_window(sdl, SDL_WINDOWEVENT_FOCUS_LOST);
    pump();
    CHECK(kbd_acquire() == (int32_t)PLAT_DIERR_OTHERAPPHASPRIO, "acquire without the focus fails");
    n = 32;
    CHECK(kbd_get_data(16, 0, &n, 0) == (int32_t)PLAT_DIERR_NOTACQUIRED, "not acquired");
    push_window(sdl, SDL_WINDOWEVENT_FOCUS_GAINED);
    pump();
    CHECK(kbd_acquire() == 0, "acquire with the focus");
    CHECK(kbd_acquire() == (int32_t)PLAT_DI_NOEFFECT, "acquire again: DI_NOEFFECT");
    CHECK(kbd_set_buffer_size(32) == (int32_t)PLAT_DIERR_INVALIDPARAM, "no buffer size change while acquired");
    const DWORD t0 = timeGetTime();
    push_key(sdl, SDL_SCANCODE_LEFT, true);
    push_key(sdl, SDL_SCANCODE_LEFT, true, true);              // a repeat: no event
    push_key(sdl, SDL_SCANCODE_SPACE, true);
    uint8_t state[256];
    pump_events();
    CHECK(kbd_get_state(256, state) == 0 && state[DIK_LEFT] == 0x80 && state[DIK_SPACE] == 0x80 && state[DIK_A] == 0,
          "GetDeviceState: left and space down");
    CHECK(kbd_get_state(255, state) == (int32_t)PLAT_DIERR_INVALIDPARAM, "GetDeviceState wants 256 bytes");
    push_key(sdl, SDL_SCANCODE_LEFT, false);
    struct Rec20 { DIOBJECTDATA d; DWORD extra; } r20[8];
    memset(r20, 0xcc, sizeof r20);
    n = 8;
    CHECK(kbd_get_data(sizeof(Rec20), r20, &n, PLAT_DIGDD_PEEK) == 0 && n == 3, "peek: 3 events (got %u)", (unsigned)n);
    DIOBJECTDATA d[64];
    n = 64;
    CHECK(kbd_get_data(16, d, &n, 0) == 0 && n == 3, "read: the same 3 (got %u)", (unsigned)n);
    CHECK(d[0].dwOfs == DIK_LEFT && d[0].dwData == 0x80 && d[1].dwOfs == DIK_SPACE && d[1].dwData == 0x80 &&
              d[2].dwOfs == DIK_LEFT && d[2].dwData == 0, "records: %x/%x %x/%x %x/%x", d[0].dwOfs, d[0].dwData,
          d[1].dwOfs, d[1].dwData, d[2].dwOfs, d[2].dwData);
    CHECK(d[1].dwSequence > d[0].dwSequence && d[2].dwSequence > d[1].dwSequence, "sequence counts up");
    CHECK(d[0].dwTimeStamp - t0 < 1000 && d[2].dwTimeStamp >= d[0].dwTimeStamp, "time stamps: timeGetTime's");
    CHECK(!memcmp(&r20[0].d, &d[0], 16) && !memcmp(&r20[2].d, &d[2], 16) && r20[0].extra == 0xccccccccu,
          "a 20-byte stride: records at 20-byte steps, the rest untouched");
    n = 64;
    CHECK(kbd_get_data(16, d, &n, 0) == 0 && n == 0, "then empty");
    // overflow: 40 events into a 32-event buffer -> the first 32 kept, DI_BUFFEROVERFLOW once
    for (int i = 0; i < 20; i++) {
        push_key(sdl, (SDL_Scancode)(SDL_SCANCODE_A + i), true);
        push_key(sdl, (SDL_Scancode)(SDL_SCANCODE_A + i), false);
    }
    n = 64;
    const int32_t over = kbd_get_data(16, d, &n, 0);
    CHECK(over == (int32_t)PLAT_DI_BUFFEROVERFLOW && n == 32, "overflow: DI_BUFFEROVERFLOW with 32 (%d, %u)", over,
          (unsigned)n);
    bool oldest = true;
    for (int i = 0; i < 32 && i < (int)n; i++)
        oldest &= d[i].dwOfs == plat::dik_from_scancode(SDL_SCANCODE_A + i / 2) && d[i].dwData == (i & 1 ? 0u : 0x80u);
    CHECK(oldest, "overflow: the oldest 32 kept");
    n = 64;
    CHECK(kbd_get_data(16, d, &n, 0) == 0 && n == 0, "after an overflow: DI_OK and empty");
    // flush (the game's gnw_keyboard_device_reset): no buffer, INFINITE
    push_key(sdl, SDL_SCANCODE_B, true);
    push_key(sdl, SDL_SCANCODE_B, false);
    n = INFINITE;
    CHECK(kbd_get_data(16, 0, &n, 0) == 0 && n == 2, "flush: 2 removed");
    n = 64;
    CHECK(kbd_get_data(16, d, &n, 0) == 0 && n == 0, "flushed");
    // GetKeyState / GetAsyncKeyState
    push_key(sdl, SDL_SCANCODE_RCTRL, true);
    pump_events();
    CHECK((uint16_t)GetKeyState(PLAT_VK_CONTROL) == 0xff80 && (uint16_t)GetAsyncKeyState(PLAT_VK_CONTROL) == 0x8000 &&
              GetAsyncKeyState(PLAT_VK_RCONTROL) != 0 && GetAsyncKeyState(PLAT_VK_LCONTROL) == 0,
          "Ctrl down: %04x %04x", (uint16_t)GetKeyState(PLAT_VK_CONTROL), (uint16_t)GetAsyncKeyState(PLAT_VK_CONTROL));
    CHECK((GetKeyState(PLAT_VK_SPACE) & 0x8000) && (GetKeyState('Z') & 0x8000) == 0, "space down, Z up");
    push_key(sdl, SDL_SCANCODE_RCTRL, false);
    push_key(sdl, SDL_SCANCODE_SPACE, false);
    // losing the focus: unacquired, the next read INPUTLOST, then NOTACQUIRED
    push_key(sdl, SDL_SCANCODE_C, true);
    push_window(sdl, SDL_WINDOWEVENT_FOCUS_LOST);
    n = 64;
    CHECK(kbd_get_data(16, d, &n, 0) == (int32_t)PLAT_DIERR_INPUTLOST, "focus lost: DIERR_INPUTLOST");
    n = 64;
    CHECK(kbd_get_data(16, d, &n, 0) == (int32_t)PLAT_DIERR_NOTACQUIRED, "then DIERR_NOTACQUIRED");
    CHECK(kbd_unacquire() == (int32_t)PLAT_DI_NOEFFECT, "unacquire when not acquired: DI_NOEFFECT");
    push_key(sdl, SDL_SCANCODE_C, false);
    push_window(sdl, SDL_WINDOWEVENT_FOCUS_GAINED);
    pump();
    CHECK(kbd_acquire() == 0 && kbd_unacquire() == 0, "acquire / unacquire");

    // the mouse: motion and wheel summed, a click between two reads reported once, a held button every time
    MouseState ms;
    pump();
    mouse_read(&ms);
    g_log.clear();
    push_motion(sdl, 30, 40, 3, 4);
    push_motion(sdl, 35, 38, 5, -2);
    push_wheel(sdl, 1);
    push_button(sdl, SDL_BUTTON_LEFT, true);
    push_button(sdl, SDL_BUTTON_LEFT, false);
    push_button(sdl, SDL_BUTTON_RIGHT, true);
    pump();
    mouse_read(&ms);
    CHECK(ms.dx == 8 && ms.dy == 2 && ms.wheel == 120, "motion summed: %ld %ld %ld", ms.dx, ms.dy, ms.wheel);
    CHECK(ms.buttons[0] == 0x80 && ms.buttons[1] == 0x80 && ms.buttons[2] == 0 && ms.buttons[3] == 0,
          "click + held: %x %x %x %x", ms.buttons[0], ms.buttons[1], ms.buttons[2], ms.buttons[3]);
    mouse_read(&ms);
    CHECK(ms.dx == 0 && ms.dy == 0 && ms.wheel == 0 && ms.buttons[0] == 0 && ms.buttons[1] == 0x80,
          "next read: no motion, the click gone, the held button still down");
    CHECK((GetAsyncKeyState(PLAT_VK_RBUTTON) & 0x8000) && !(GetAsyncKeyState(PLAT_VK_LBUTTON) & 0x8000),
          "GetAsyncKeyState(VK_RBUTTON)");
    push_button(sdl, SDL_BUTTON_RIGHT, false);
    push_button(sdl, SDL_BUTTON_MIDDLE, true);
    pump();
    mouse_read(&ms);
    CHECK(ms.buttons[1] == 0 && ms.buttons[2] == 0x80, "right up, middle down");
    push_button(sdl, SDL_BUTTON_MIDDLE, false);
    pump();
    auto mm = only({PLAT_WM_SETCURSOR, PLAT_WM_MOUSEMOVE, PLAT_WM_LBUTTONDOWN, PLAT_WM_LBUTTONUP});
    // the sent WM_SETCURSORs (motion, motion, left down, right down) come first, inside PeekMessageA; then the
    // posted moves and clicks
    CHECK(mm.size() >= 7 && mm[0].msg == PLAT_WM_SETCURSOR && mm[0].wp == (WPARAM)hwnd &&
              mm[0].lp == (LPARAM)(PLAT_HTCLIENT | PLAT_WM_MOUSEMOVE << 16) && mm[1].msg == PLAT_WM_SETCURSOR &&
              mm[2].msg == PLAT_WM_SETCURSOR && mm[2].lp == (LPARAM)(PLAT_HTCLIENT | PLAT_WM_LBUTTONDOWN << 16) &&
              mm[3].msg == PLAT_WM_SETCURSOR && mm[4].msg == PLAT_WM_MOUSEMOVE && mm[4].lp == (LPARAM)(30 | 40 << 16) &&
              mm[5].msg == PLAT_WM_MOUSEMOVE && mm[6].msg == PLAT_WM_LBUTTONDOWN && mm[6].wp == 1,
          "WM_SETCURSOR (sent) before WM_MOUSEMOVE (posted): %s", describe(mm).c_str());

    // close: WM_SYSCOMMAND(SC_CLOSE) -> WM_CLOSE -> WM_DESTROY, WM_NCDESTROY; then the window is gone
    g_log.clear();
    push_window(sdl, SDL_WINDOWEVENT_CLOSE);
    pump();
    auto c = only({PLAT_WM_SYSCOMMAND, PLAT_WM_CLOSE, PLAT_WM_DESTROY, PLAT_WM_NCDESTROY});
    CHECK(c.size() == 4 && c[0].msg == PLAT_WM_SYSCOMMAND && c[0].wp == PLAT_SC_CLOSE && c[1].msg == PLAT_WM_CLOSE &&
              c[2].msg == PLAT_WM_DESTROY && c[3].msg == PLAT_WM_NCDESTROY, "close: %s", describe(c).c_str());
    CHECK(window_sdl(hwnd) == 0 && !window_focused(hwnd), "destroyed");
    SetLastError(0);
    CHECK(!SetWindowTextA(hwnd, "x") && GetLastError() == PLAT_ERROR_INVALID_WINDOW_HANDLE, "a destroyed HWND");
    CHECK(kbd_acquire() == (int32_t)PLAT_DIERR_OTHERAPPHASPRIO, "no focused window left: no acquire");
}

static void test_misc() {
    char buf[2048];
    CHECK(wsprintfA(buf, "%s=%d %u %x %5.2s|%-3c|%ld", "a", -5, 7u, 0xbeef, "xyz", 'q', 12L) == 24 &&
              !strcmp(buf, "a=-5 7 beef    xy|q  |12"), "wsprintfA: '%s'", buf);
    std::string big(1500, 'z');
    CHECK(wsprintfA(buf, "%s", big.c_str()) == 1023 && strlen(buf) == 1023, "wsprintfA stops at 1024 bytes");
    CHECK(LoadCursorA(0, (LPCSTR)(uintptr_t)PLAT_IDC_ARROW) != 0, "LoadCursorA(0, IDC_ARROW)");
    SetLastError(0);
    CHECK(LoadCursorA((HINSTANCE)0x400000, (LPCSTR)(uintptr_t)PLAT_IDC_ARROW) == 0 &&
              GetLastError() == PLAT_ERROR_RESOURCE_NAME_NOT_FOUND, "LoadCursorA from the game: none");
    CHECK(LoadIconA((HINSTANCE)0x400000, (LPCSTR)(uintptr_t)99) != 0, "LoadIconA(game, 99)");
    CHECK(GetStockObject(4) != 0 && GetStockObject(9) == 0 && GetStockObject(4) != GetStockObject(5), "GetStockObject");
    CHECK(GetSystemMetrics(PLAT_SM_CXSCREEN) >= 640 && GetSystemMetrics(PLAT_SM_CYSCREEN) >= 480 &&
              GetSystemMetrics(PLAT_SM_SWAPBUTTON) == 0, "GetSystemMetrics: %d x %d", GetSystemMetrics(PLAT_SM_CXSCREEN),
          GetSystemMetrics(PLAT_SM_CYSCREEN));
    CHECK(ShowCursor(0) == -1 && ShowCursor(1) == 0, "ShowCursor counts");
    HCURSOR arrow = LoadCursorA(0, (LPCSTR)(uintptr_t)PLAT_IDC_ARROW);
    HCURSOR prev = SetCursor(0);
    CHECK(prev == arrow && SetCursor(arrow) == 0, "SetCursor returns the previous one");
}
}  // namespace plat

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "-v")) g_verbose = true;
    if (!plat::os::sdl_available()) { printf("no SDL2.dll\n"); return 1; }
    test_table();
    plat::test_window();
    plat::test_misc();
    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail;
}
