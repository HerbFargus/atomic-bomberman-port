// bmport -- stage 2.8b4: the platform API's user32 part (and gdi32's one import). See plat.h.
//
// BM95.EXE imports 23 functions from user32 (21 through USER32.dll, GetActiveWindow and wsprintfA through a
// second USER32.DLL descriptor) and GetStockObject from gdi32. Who calls each (tools/imports.py):
//
//   the rewrites (rw_gnw_dd.cpp, rw_gnw_dinput.cpp, rw_gnw_kb.cpp; through their IAT slots, read at call time)
//     CreateWindowExA GetSystemMetrics UpdateWindow SetFocus   gnw_create_window
//     DefWindowProcA GetUpdateRect SetCursor                   gnw_window_proc
//     PeekMessageA TranslateMessage DispatchMessageA           gnw_process_messages
//     SetWindowsHookExA UnhookWindowsHookEx                    gnw_hook_input
//     CallNextHookEx GetAsyncKeyState                          gnw_keyboard_hook (never called: see the hook)
//     SetWindowTextA                                           gnw_win_set_minimized_title
//     GetKeyState                                              gnw_kb_init_lock_status
//   WinMain and its helpers (rewritten in 2.8c: rw_gnw_winmain.cpp)
//     ShowCursor                                               gnw_winmain (ShowCursor(0))
//     RegisterClassA LoadIconA GetStockObject                  gnw_register_class
//     MessageBoxA                                              gnw_check_windows_version (only on a too-old OS)
//   original code that is never reached in practice
//     LoadCursorA SetCursor ShowCursor MessageBoxA             gnw_show_message_box (no caller)
//     PeekMessageA TranslateMessage DispatchMessageA           comm_pump_messages (the serial library)
//     wsprintfA GetActiveWindow                                the runtime's floating-point error report, and
//                                                              the serial library's status dumps
//
// The model: Win32's, as far as the game can tell, over SDL2.
//   - RegisterClassA keeps the class (its WNDPROC: the game's gnw_window_proc 0x443e3c). CreateWindowExA makes an
//     SDL window and hands out a fake HWND (0x10010 + 0x10n); it sends WM_NCCREATE, WM_CREATE and, for a
//     WS_VISIBLE window, WM_SHOWWINDOW, WM_SIZE and WM_MOVE to the class's procedure, and the window starts
//     needing a paint (as Windows: the UpdateWindow that follows paints it). Styles: WS_CAPTION -> decorated
//     (else borderless), WS_THICKFRAME -> resizable, WS_VISIBLE -> shown, WS_EX_TOPMOST -> always on top; the size
//     is the CLIENT size (SDL has no portable frame); x == CW_USEDEFAULT: centred. Child windows: not supported.
//   - Messages. SDL's events are taken (pump_events: from PeekMessageA, and from the keyboard's GetDeviceData so
//     key events aren't a frame late) and turned into what Windows would deliver. SENT messages (Windows calls the
//     window procedure itself, inside the thread's next PeekMessage) are queued and delivered at the start of the
//     next PeekMessageA; POSTED ones are queued and returned by PeekMessageA for TranslateMessage /
//     DispatchMessageA:
//       SDL event                     message(s)                                           how
//       window FOCUS_GAINED           WM_ACTIVATEAPP(1, 0), WM_ACTIVATE(WA_ACTIVE, 0),     sent (only when the
//                                     WM_SETFOCUS(0, 0)                                    focus changes)
//       window FOCUS_LOST             WM_ACTIVATE(WA_INACTIVE, 0), WM_ACTIVATEAPP(0, 0),   sent (likewise)
//                                     WM_KILLFOCUS(0, 0)
//       window EXPOSED                the window needs a paint: PeekMessageA returns       generated
//                                     WM_PAINT when nothing else is queued, until
//                                     DefWindowProcA(WM_PAINT) validates it; GetUpdateRect
//                                     gives the whole client area
//       window SIZE_CHANGED           WM_SIZE(SIZE_RESTORED / SIZE_MAXIMIZED, w | h << 16)  sent
//       window MINIMIZED              WM_SIZE(SIZE_MINIMIZED, 0)                            sent
//       window MOVED                  WM_MOVE(0, x | y << 16)                               sent
//       window CLOSE (the close box,  WM_SYSCOMMAND(SC_CLOSE, 0) -> DefWindowProcA: WM_CLOSE  sent
//       Alt+F4), SDL_QUIT             -> DefWindowProcA: DestroyWindow: WM_DESTROY (the game
//                                     exits there, as it always has), WM_NCDESTROY
//       key down / up                 WM_KEYDOWN / WM_KEYUP (WM_SYSKEYDOWN / UP while Alt    posted
//                                     is held, or F10): wParam the VK, lParam repeat 1, scan
//                                     code << 16, extended << 24, Alt << 29, previous state
//                                     << 30, transition << 31; and a DirectInput event
//       mouse motion                  WM_SETCURSOR(hwnd, HTCLIENT | WM_MOUSEMOVE << 16)      sent
//                                     then WM_MOUSEMOVE(MK_* flags, x | y << 16)           posted
//       mouse button down / up        WM_SETCURSOR (downs) then WM_[LRMX]BUTTONDOWN / UP     sent / posted
//       mouse wheel                   WM_MOUSEWHEEL(delta * 120 << 16, x | y << 16)        posted
//     WM_SYSCOMMAND SC_SCREENSAVE / SC_MONITORPOWER never come (SDL keeps the screen saver off while it runs).
//     The game's window procedure handles WM_ACTIVATEAPP, WM_SETCURSOR, WM_SYSCOMMAND, WM_DESTROY and WM_PAINT;
//     display.cpp's subclass (window_set_proc) sees everything first.
//   - DefWindowProcA: WM_NCCREATE TRUE; WM_CLOSE -> DestroyWindow; WM_SYSCOMMAND SC_CLOSE -> WM_CLOSE, SC_MINIMIZE /
//     SC_MAXIMIZE / SC_RESTORE -> SDL; WM_PAINT validates; WM_ERASEBKGND 1; WM_SETCURSOR over the client area sets
//     the class's cursor if it has one (the game's has none); everything else 0.
//   - TranslateMessage posts WM_CHAR / WM_SYSCHAR for letters, digits, space, Return, Escape, Backspace and Tab
//     (US layout; nothing reads them); it returns non-zero for the four key messages, as Windows.
//   - The keyboard hook: gnw_hook_input installs a GLOBAL WH_KEYBOARD hook (thread 0) with module handle 0, which
//     fails on every NT Windows (ERROR_HOOK_NEEDS_HMOD): the handle the game keeps is 0, gnw_keyboard_hook is never
//     called, and UnhookWindowsHookEx(0) fails quietly. So does the shim: the game sees exactly what it saw when
//     the sessions were recorded, and Alt+Tab / Ctrl+Esc are never swallowed. A hook that Windows would accept (a
//     module or a thread given) is kept and called for this thread's key messages as PeekMessageA returns them
//     (HC_ACTION with PM_REMOVE -- non-zero drops the message -- or HC_NOREMOVE), and CallNextHookEx calls the
//     next older one.
//   - The cursor: Win32's display count (ShowCursor) and current cursor (SetCursor): visible when the count is
//     >= 0 and the cursor isn't 0. LoadCursorA(0, IDC_*) gives a handle on an SDL system cursor; from a module
//     (the game's own, which has none) NULL with ERROR_RESOURCE_NAME_NOT_FOUND. (input.cpp turns the game's own
//     ShowCursor / SetCursor calls into no-ops on top; display.cpp decides: hidden over the picture.)
//   - GetKeyState / GetAsyncKeyState: from the keys SDL reported (high bit: down; GetKeyState's low bit: Caps /
//     Num / Scroll Lock on, from SDL's modifier state); VK_[LR]BUTTON etc. from the mouse buttons; letter and
//     digit VKs through the current layout (SDL_GetScancodeFromKey).
//   - GetSystemMetrics: SM_CX/CYSCREEN the desktop's size (640x480 without a display), SM_MOUSEPRESENT 1,
//     SM_CMOUSEBUTTONS 3, SM_SWAPBUTTON 0 (SDL already reports logical buttons), everything else 0.
//   - MessageBoxA: SDL_ShowMessageBox (the MB_* buttons and icon kind); no SDL: os::error_box. wsprintfA: the C
//     library's formatting, cut to wsprintf's 1024 bytes. LoadIconA: a handle (no icon is loaded).
//     GetStockObject: a handle per stock object (nothing draws with GDI).
//
// The keyboard and mouse behind input.cpp's DirectInput devices come from the same events: the keyboard's buffer
// (DIDEVICEOBJECTDATA: dwOfs the DIK code, dwData 0x80 / 0, dwTimeStamp timeGetTime, dwSequence counting) fills
// only while it is acquired, which needs one of our windows to have the focus; when full (DIPROP_BUFFERSIZE, the
// game's 32) newer events are lost and the next read returns DI_BUFFEROVERFLOW (as DirectInput). SDL's key
// repeats are not events (DirectInput has none; GNW repeats keys itself). Losing the focus unacquires it and
// drops its buffer.
//
// Threads: everything runs on the game's main thread (the one that made the window: SDL's events come from its
// message queue on Windows), except window_focused, which any thread may call (the audio mixer, the joysticks).
#define _CRT_SECURE_NO_WARNINGS
#include "plat.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <atomic>
#include <deque>
#include <string>
#include <vector>
#include "SDL.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace plat {

namespace {
#define LOG(...) do { if (host().log) host().log(__VA_ARGS__); } while (0)

inline LPARAM make_lparam(int lo, int hi) { return (LPARAM)(uint32_t)((uint16_t)lo | (uint32_t)(uint16_t)hi << 16); }
inline bool is_int_resource(LPCSTR s) { return ((uintptr_t)s >> 16) == 0; }

// ---- the scan codes: SDL_Scancode, DirectInput's DIK_* (= the set-1 scan code, | 0x80 when extended) and the
//      US-layout virtual key (0: none; and its left / right variant for the modifiers) ------------------------
struct Key { uint16_t sdl; uint8_t dik, vk, vk_lr; };
const Key k_keys[] = {
    {SDL_SCANCODE_ESCAPE, 0x01, 0x1b}, {SDL_SCANCODE_1, 0x02, '1'}, {SDL_SCANCODE_2, 0x03, '2'},
    {SDL_SCANCODE_3, 0x04, '3'}, {SDL_SCANCODE_4, 0x05, '4'}, {SDL_SCANCODE_5, 0x06, '5'},
    {SDL_SCANCODE_6, 0x07, '6'}, {SDL_SCANCODE_7, 0x08, '7'}, {SDL_SCANCODE_8, 0x09, '8'},
    {SDL_SCANCODE_9, 0x0a, '9'}, {SDL_SCANCODE_0, 0x0b, '0'}, {SDL_SCANCODE_MINUS, 0x0c, 0xbd},
    {SDL_SCANCODE_EQUALS, 0x0d, 0xbb}, {SDL_SCANCODE_BACKSPACE, 0x0e, 0x08}, {SDL_SCANCODE_TAB, 0x0f, 0x09},
    {SDL_SCANCODE_Q, 0x10, 'Q'}, {SDL_SCANCODE_W, 0x11, 'W'}, {SDL_SCANCODE_E, 0x12, 'E'},
    {SDL_SCANCODE_R, 0x13, 'R'}, {SDL_SCANCODE_T, 0x14, 'T'}, {SDL_SCANCODE_Y, 0x15, 'Y'},
    {SDL_SCANCODE_U, 0x16, 'U'}, {SDL_SCANCODE_I, 0x17, 'I'}, {SDL_SCANCODE_O, 0x18, 'O'},
    {SDL_SCANCODE_P, 0x19, 'P'}, {SDL_SCANCODE_LEFTBRACKET, 0x1a, 0xdb}, {SDL_SCANCODE_RIGHTBRACKET, 0x1b, 0xdd},
    {SDL_SCANCODE_RETURN, 0x1c, 0x0d}, {SDL_SCANCODE_LCTRL, 0x1d, 0x11, 0xa2}, {SDL_SCANCODE_A, 0x1e, 'A'},
    {SDL_SCANCODE_S, 0x1f, 'S'}, {SDL_SCANCODE_D, 0x20, 'D'}, {SDL_SCANCODE_F, 0x21, 'F'},
    {SDL_SCANCODE_G, 0x22, 'G'}, {SDL_SCANCODE_H, 0x23, 'H'}, {SDL_SCANCODE_J, 0x24, 'J'},
    {SDL_SCANCODE_K, 0x25, 'K'}, {SDL_SCANCODE_L, 0x26, 'L'}, {SDL_SCANCODE_SEMICOLON, 0x27, 0xba},
    {SDL_SCANCODE_APOSTROPHE, 0x28, 0xde}, {SDL_SCANCODE_GRAVE, 0x29, 0xc0}, {SDL_SCANCODE_LSHIFT, 0x2a, 0x10, 0xa0},
    {SDL_SCANCODE_BACKSLASH, 0x2b, 0xdc}, {SDL_SCANCODE_Z, 0x2c, 'Z'}, {SDL_SCANCODE_X, 0x2d, 'X'},
    {SDL_SCANCODE_C, 0x2e, 'C'}, {SDL_SCANCODE_V, 0x2f, 'V'}, {SDL_SCANCODE_B, 0x30, 'B'},
    {SDL_SCANCODE_N, 0x31, 'N'}, {SDL_SCANCODE_M, 0x32, 'M'}, {SDL_SCANCODE_COMMA, 0x33, 0xbc},
    {SDL_SCANCODE_PERIOD, 0x34, 0xbe}, {SDL_SCANCODE_SLASH, 0x35, 0xbf}, {SDL_SCANCODE_RSHIFT, 0x36, 0x10, 0xa1},
    {SDL_SCANCODE_KP_MULTIPLY, 0x37, 0x6a}, {SDL_SCANCODE_LALT, 0x38, 0x12, 0xa4}, {SDL_SCANCODE_SPACE, 0x39, 0x20},
    {SDL_SCANCODE_CAPSLOCK, 0x3a, 0x14}, {SDL_SCANCODE_F1, 0x3b, 0x70}, {SDL_SCANCODE_F2, 0x3c, 0x71},
    {SDL_SCANCODE_F3, 0x3d, 0x72}, {SDL_SCANCODE_F4, 0x3e, 0x73}, {SDL_SCANCODE_F5, 0x3f, 0x74},
    {SDL_SCANCODE_F6, 0x40, 0x75}, {SDL_SCANCODE_F7, 0x41, 0x76}, {SDL_SCANCODE_F8, 0x42, 0x77},
    {SDL_SCANCODE_F9, 0x43, 0x78}, {SDL_SCANCODE_F10, 0x44, 0x79}, {SDL_SCANCODE_NUMLOCKCLEAR, 0x45, 0x90},
    {SDL_SCANCODE_SCROLLLOCK, 0x46, 0x91}, {SDL_SCANCODE_KP_7, 0x47, 0x67}, {SDL_SCANCODE_KP_8, 0x48, 0x68},
    {SDL_SCANCODE_KP_9, 0x49, 0x69}, {SDL_SCANCODE_KP_MINUS, 0x4a, 0x6d}, {SDL_SCANCODE_KP_4, 0x4b, 0x64},
    {SDL_SCANCODE_KP_5, 0x4c, 0x65}, {SDL_SCANCODE_KP_6, 0x4d, 0x66}, {SDL_SCANCODE_KP_PLUS, 0x4e, 0x6b},
    {SDL_SCANCODE_KP_1, 0x4f, 0x61}, {SDL_SCANCODE_KP_2, 0x50, 0x62}, {SDL_SCANCODE_KP_3, 0x51, 0x63},
    {SDL_SCANCODE_KP_0, 0x52, 0x60}, {SDL_SCANCODE_KP_PERIOD, 0x53, 0x6e},
    {SDL_SCANCODE_NONUSBACKSLASH, 0x56, 0xe2},                       // DIK_OEM_102: the ISO '<>' key
    {SDL_SCANCODE_F11, 0x57, 0x7a}, {SDL_SCANCODE_F12, 0x58, 0x7b}, {SDL_SCANCODE_F13, 0x64, 0x7c},
    {SDL_SCANCODE_F14, 0x65, 0x7d}, {SDL_SCANCODE_F15, 0x66, 0x7e},
    {SDL_SCANCODE_INTERNATIONAL2, 0x70, 0x15},                       // DIK_KANA
    {SDL_SCANCODE_INTERNATIONAL1, 0x73, 0xc1},                       // DIK_ABNT_C1 (the Japanese / Brazilian '/?')
    {SDL_SCANCODE_INTERNATIONAL4, 0x79, 0x1c},                       // DIK_CONVERT
    {SDL_SCANCODE_INTERNATIONAL5, 0x7b, 0x1d},                       // DIK_NOCONVERT
    {SDL_SCANCODE_INTERNATIONAL3, 0x7d, 0xdc},                       // DIK_YEN
    {SDL_SCANCODE_KP_EQUALS, 0x8d, 0x92},                            // DIK_NUMPADEQUALS
    {SDL_SCANCODE_AUDIOPREV, 0x90, 0xb1}, {SDL_SCANCODE_AUDIONEXT, 0x99, 0xb0},
    {SDL_SCANCODE_KP_ENTER, 0x9c, 0x0d}, {SDL_SCANCODE_RCTRL, 0x9d, 0x11, 0xa3},
    {SDL_SCANCODE_AUDIOMUTE, 0xa0, 0xad}, {SDL_SCANCODE_CALCULATOR, 0xa1, 0xb7}, {SDL_SCANCODE_AUDIOPLAY, 0xa2, 0xb3},
    {SDL_SCANCODE_AUDIOSTOP, 0xa4, 0xb2}, {SDL_SCANCODE_VOLUMEDOWN, 0xae, 0xae}, {SDL_SCANCODE_VOLUMEUP, 0xb0, 0xaf},
    {SDL_SCANCODE_AC_HOME, 0xb2, 0xac}, {SDL_SCANCODE_KP_COMMA, 0xb3, 0x6c}, {SDL_SCANCODE_KP_DIVIDE, 0xb5, 0x6f},
    {SDL_SCANCODE_PRINTSCREEN, 0xb7, 0x2c}, {SDL_SCANCODE_RALT, 0xb8, 0x12, 0xa5}, {SDL_SCANCODE_PAUSE, 0xc5, 0x13},
    {SDL_SCANCODE_HOME, 0xc7, 0x24}, {SDL_SCANCODE_UP, 0xc8, 0x26}, {SDL_SCANCODE_PAGEUP, 0xc9, 0x21},
    {SDL_SCANCODE_LEFT, 0xcb, 0x25}, {SDL_SCANCODE_RIGHT, 0xcd, 0x27}, {SDL_SCANCODE_END, 0xcf, 0x23},
    {SDL_SCANCODE_DOWN, 0xd0, 0x28}, {SDL_SCANCODE_PAGEDOWN, 0xd1, 0x22}, {SDL_SCANCODE_INSERT, 0xd2, 0x2d},
    {SDL_SCANCODE_DELETE, 0xd3, 0x2e}, {SDL_SCANCODE_LGUI, 0xdb, 0x5b}, {SDL_SCANCODE_RGUI, 0xdc, 0x5c},
    {SDL_SCANCODE_APPLICATION, 0xdd, 0x5d}, {SDL_SCANCODE_POWER, 0xde, 0}, {SDL_SCANCODE_SLEEP, 0xdf, 0x5f},
    {SDL_SCANCODE_AC_SEARCH, 0xe5, 0xaa}, {SDL_SCANCODE_AC_BOOKMARKS, 0xe6, 0xab}, {SDL_SCANCODE_AC_REFRESH, 0xe7, 0xa8},
    {SDL_SCANCODE_AC_STOP, 0xe8, 0xa9}, {SDL_SCANCODE_AC_FORWARD, 0xe9, 0xa7}, {SDL_SCANCODE_AC_BACK, 0xea, 0xa6},
    {SDL_SCANCODE_COMPUTER, 0xeb, 0xb6}, {SDL_SCANCODE_MAIL, 0xec, 0xb4}, {SDL_SCANCODE_MEDIASELECT, 0xed, 0xb5},
    // second SDL names for a key above (one DIK each; the reverse lookup gives the first)
    {SDL_SCANCODE_NONUSHASH, 0x2b, 0xdc},                            // ISO '#~': the same key as '\|' to Windows
    {SDL_SCANCODE_MUTE, 0xa0, 0xad},
};
const int k_nkeys = (int)(sizeof k_keys / sizeof k_keys[0]);

const Key* key_of(int sc) {
    static const Key* by_sc[SDL_NUM_SCANCODES];
    static bool built;
    if (!built) {
        for (const Key& k : k_keys) if (!by_sc[k.sdl]) by_sc[k.sdl] = &k;
        built = true;
    }
    return sc > 0 && sc < SDL_NUM_SCANCODES ? by_sc[sc] : 0;
}

// ---- the state the events leave ------------------------------------------------------------------------------
bool g_video;                                    // SDL's video is up
bool g_opengl;                                   // the next window gets SDL_WINDOW_OPENGL
bool g_down[SDL_NUM_SCANCODES];                  // keys down, as the events reported them
uint32_t g_buttons;                              // mouse buttons down: bit b-1 = SDL_BUTTON b
uint32_t g_clicked;                              // ... went down since the last mouse_read
LONG g_dx, g_dy, g_wheel;                        // motion since the last mouse_read

struct Class {
    std::string name;
    WNDCLASSA wc;
    ATOM atom;
};
std::vector<Class> g_classes;

struct Window {
    HWND hwnd;
    SDL_Window* sdl;
    uint32_t sdl_id;
    WNDPROC proc;
    const Class* cls;
    DWORD style;
    std::atomic<bool> focused;
    bool alive, needs_paint;
};
const int k_max_windows = 16;
Window* g_windows[k_max_windows];                // never freed: window_focused may be reading one
std::atomic<int> g_nwindows;

struct Pending { HWND hwnd; UINT msg; WPARAM wp; LPARAM lp; };
std::deque<Pending> g_sends;                     // sent messages, delivered by the next PeekMessageA
std::deque<MSG> g_posted;                        // posted messages, returned by PeekMessageA

Window* window_of(HWND h) {
    const uintptr_t v = (uintptr_t)h;
    if (v < 0x10010 || (v - 0x10010) % 0x10) return 0;
    const uintptr_t i = (v - 0x10010) / 0x10;
    if (i >= (uintptr_t)g_nwindows.load()) return 0;
    Window* w = g_windows[i];
    return w && w->alive ? w : 0;
}
Window* window_by_sdl_id(uint32_t id) {
    for (int i = 0; i < g_nwindows.load(); i++)
        if (g_windows[i]->alive && g_windows[i]->sdl_id == id) return g_windows[i];
    return 0;
}
Window* focused_window() {
    for (int i = 0; i < g_nwindows.load(); i++)
        if (g_windows[i]->alive && g_windows[i]->focused.load()) return g_windows[i];
    return 0;
}

LRESULT call(Window* w, UINT msg, WPARAM wp, LPARAM lp) {
    return w && w->proc ? w->proc(w->hwnd, msg, wp, lp) : 0;
}
void send_later(Window* w, UINT msg, WPARAM wp, LPARAM lp) { g_sends.push_back(Pending{w->hwnd, msg, wp, lp}); }
void post(Window* w, UINT msg, WPARAM wp, LPARAM lp) {
    MSG m = {w->hwnd, msg, wp, lp, timeGetTime(), {0, 0}};
    int x = 0, y = 0;
    if (g_video) SDL_GetGlobalMouseState(&x, &y);
    m.pt.x = x; m.pt.y = y;
    g_posted.push_back(m);
}
void invalidate(Window* w) { w->needs_paint = true; }
void client_size(Window* w, int* cw, int* ch) {
    *cw = *ch = 0;
    if (w->sdl) SDL_GetWindowSize(w->sdl, cw, ch);
}

// ---- DirectInput's keyboard ------------------------------------------------------------------------------------
struct Keyboard {
    bool acquired, lost, overflow;
    DWORD size;                                  // DIPROP_BUFFERSIZE
    std::deque<DIOBJECTDATA> buf;
    DWORD seq = 1;
} g_kbd;

void kbd_event(uint8_t dik, bool down) {
    if (!g_kbd.acquired) return;
    if (g_kbd.buf.size() >= g_kbd.size) { g_kbd.overflow = true; return; }   // full: the newer event is lost
    g_kbd.buf.push_back(DIOBJECTDATA{dik, down ? 0x80u : 0u, timeGetTime(), g_kbd.seq++});
}
void kbd_focus_lost() {
    if (g_kbd.acquired) { g_kbd.acquired = false; g_kbd.lost = true; }
    g_kbd.buf.clear();
    g_kbd.overflow = false;
}

// ---- the keyboard hooks ----------------------------------------------------------------------------------------
struct Hook { HHOOK h; HOOKPROC proc; };
std::vector<Hook> g_hooks;                       // oldest first; the newest is called first
uint32_t g_next_hook = 0x40010;

// ---- the cursor ------------------------------------------------------------------------------------------------
int g_show_count;                                // ShowCursor's display count
HCURSOR g_cursor = (HCURSOR)(uintptr_t)(0x20000 | PLAT_IDC_ARROW);   // the arrow, until something sets another
bool g_cursor_applied, g_cursor_shown;
HCURSOR g_cursor_set;

SDL_SystemCursor system_cursor(uint32_t id) {
    switch (id) {
    case 32513: return SDL_SYSTEM_CURSOR_IBEAM;
    case 32514: return SDL_SYSTEM_CURSOR_WAIT;
    case 32515: return SDL_SYSTEM_CURSOR_CROSSHAIR;
    case 32642: return SDL_SYSTEM_CURSOR_SIZENWSE;
    case 32643: return SDL_SYSTEM_CURSOR_SIZENESW;
    case 32644: return SDL_SYSTEM_CURSOR_SIZEWE;
    case 32645: return SDL_SYSTEM_CURSOR_SIZENS;
    case 32646: return SDL_SYSTEM_CURSOR_SIZEALL;
    case 32648: return SDL_SYSTEM_CURSOR_NO;
    case 32649: return SDL_SYSTEM_CURSOR_HAND;
    case 32650: return SDL_SYSTEM_CURSOR_WAITARROW;
    default: return SDL_SYSTEM_CURSOR_ARROW;
    }
}
bool is_system_cursor(uint32_t id) {
    return (id >= 32512 && id <= 32516) || (id >= 32640 && id <= 32650 && id != 32647);
}
void apply_cursor() {
    if (!g_video) return;
    const bool shown = g_show_count >= 0 && g_cursor != 0;
    if (g_cursor_applied && shown == g_cursor_shown && (!shown || g_cursor == g_cursor_set)) return;
    if (shown && g_cursor != g_cursor_set) {
        static SDL_Cursor* made[24];
        static uint32_t made_id[24];
        const uint32_t id = (uint32_t)(uintptr_t)g_cursor & 0xffff;
        SDL_Cursor* c = 0;
        for (int i = 0; i < 24 && made_id[i]; i++) if (made_id[i] == id) c = made[i];
        if (!c) {
            c = SDL_CreateSystemCursor(system_cursor(id));
            for (int i = 0; i < 24; i++) if (!made_id[i]) { made_id[i] = id; made[i] = c; break; }
        }
        if (c) SDL_SetCursor(c);
        g_cursor_set = g_cursor;
    }
    SDL_ShowCursor(shown ? SDL_ENABLE : SDL_DISABLE);
    g_cursor_shown = shown;
    g_cursor_applied = true;
}

// ---- the events ------------------------------------------------------------------------------------------------
UINT vk_of(const Key* k, SDL_Keycode sym) {
    if (sym >= 'a' && sym <= 'z') return (UINT)(sym - 'a' + 'A');     // letters and digits: the layout's
    if (sym >= '0' && sym <= '9') return (UINT)sym;
    return k ? k->vk : 0;
}
bool alt_down() { return g_down[SDL_SCANCODE_LALT] || g_down[SDL_SCANCODE_RALT]; }
WPARAM mk_flags() {
    WPARAM f = 0;
    if (g_buttons & 1) f |= 1;                                        // MK_LBUTTON
    if (g_buttons & 4) f |= 2;                                        // MK_RBUTTON (SDL_BUTTON_RIGHT = 3)
    if (g_down[SDL_SCANCODE_LSHIFT] || g_down[SDL_SCANCODE_RSHIFT]) f |= 4;
    if (g_down[SDL_SCANCODE_LCTRL] || g_down[SDL_SCANCODE_RCTRL]) f |= 8;
    if (g_buttons & 2) f |= 0x10;                                     // MK_MBUTTON
    if (g_buttons & 8) f |= 0x20;
    if (g_buttons & 16) f |= 0x40;
    return f;
}

void on_key(const SDL_KeyboardEvent& e) {
    const int sc = e.keysym.scancode;
    if (sc <= 0 || sc >= SDL_NUM_SCANCODES) return;
    const bool down = e.state == SDL_PRESSED;
    const bool was = g_down[sc];
    const bool alt_before = alt_down();
    g_down[sc] = down;
    const Key* k = key_of(sc);
    if (k && !e.repeat && was != down) kbd_event(k->dik, down);
    Window* w = e.windowID ? window_by_sdl_id(e.windowID) : focused_window();
    if (!w) return;
    const UINT vk = vk_of(k, e.keysym.sym);
    if (!vk) return;
    const bool alt = down ? alt_down() : alt_before;
    const UINT msg = (alt || vk == PLAT_VK_F10) ? (down ? PLAT_WM_SYSKEYDOWN : PLAT_WM_SYSKEYUP)
                                                : (down ? PLAT_WM_KEYDOWN : PLAT_WM_KEYUP);
    const uint8_t dik = k ? k->dik : 0;
    uint32_t lp = 1u | (uint32_t)(dik & 0x7f) << 16;
    if (dik & 0x80) lp |= 1u << 24;
    if (alt) lp |= 1u << 29;
    if (was || !down) lp |= 1u << 30;
    if (!down) lp |= 1u << 31;
    post(w, msg, vk, (LPARAM)lp);
}

void on_button(const SDL_MouseButtonEvent& e) {
    if (e.button < 1 || e.button > 5) return;
    const uint32_t bit = 1u << (e.button - 1);
    const bool down = e.state == SDL_PRESSED;
    if (down) { g_buttons |= bit; g_clicked |= bit; }
    else g_buttons &= ~bit;
    Window* w = window_by_sdl_id(e.windowID);
    if (!w) return;
    static const UINT downs[5] = {PLAT_WM_LBUTTONDOWN, PLAT_WM_MBUTTONDOWN, PLAT_WM_RBUTTONDOWN, PLAT_WM_XBUTTONDOWN,
                                  PLAT_WM_XBUTTONDOWN};
    static const UINT ups[5] = {PLAT_WM_LBUTTONUP, PLAT_WM_MBUTTONUP, PLAT_WM_RBUTTONUP, PLAT_WM_XBUTTONUP,
                                PLAT_WM_XBUTTONUP};
    const UINT msg = down ? downs[e.button - 1] : ups[e.button - 1];
    if (down) send_later(w, PLAT_WM_SETCURSOR, (WPARAM)w->hwnd, make_lparam(PLAT_HTCLIENT, (int)msg));
    WPARAM wp = mk_flags();
    if (e.button >= 4) wp |= (WPARAM)(e.button - 3) << 16;            // XBUTTON1 / 2
    post(w, msg, wp, make_lparam(e.x, e.y));
}

void on_window(const SDL_WindowEvent& e, bool* closed) {
    Window* w = window_by_sdl_id(e.windowID);
    if (!w) return;
    switch (e.event) {
    case SDL_WINDOWEVENT_FOCUS_GAINED:
        if (w->focused.load()) break;
        w->focused = true;
        send_later(w, PLAT_WM_ACTIVATEAPP, 1, 0);
        send_later(w, PLAT_WM_ACTIVATE, PLAT_WA_ACTIVE, 0);
        send_later(w, PLAT_WM_SETFOCUS, 0, 0);
        break;
    case SDL_WINDOWEVENT_FOCUS_LOST:
        if (!w->focused.load()) break;
        w->focused = false;
        kbd_focus_lost();
        send_later(w, PLAT_WM_ACTIVATE, PLAT_WA_INACTIVE, 0);
        send_later(w, PLAT_WM_ACTIVATEAPP, 0, 0);
        send_later(w, PLAT_WM_KILLFOCUS, 0, 0);
        break;
    case SDL_WINDOWEVENT_EXPOSED:
        invalidate(w);
        break;
    case SDL_WINDOWEVENT_SIZE_CHANGED: {
        const bool max = w->sdl && (SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_MAXIMIZED);
        send_later(w, PLAT_WM_SIZE, max ? PLAT_SIZE_MAXIMIZED : PLAT_SIZE_RESTORED, make_lparam(e.data1, e.data2));
        break;
    }
    case SDL_WINDOWEVENT_MINIMIZED:
        send_later(w, PLAT_WM_SIZE, PLAT_SIZE_MINIMIZED, 0);
        break;
    case SDL_WINDOWEVENT_MOVED:
        send_later(w, PLAT_WM_MOVE, 0, make_lparam(e.data1, e.data2));
        break;
    case SDL_WINDOWEVENT_CLOSE:
        send_later(w, PLAT_WM_SYSCOMMAND, PLAT_SC_CLOSE, 0);
        *closed = true;
        break;
    }
}

void on_event(const SDL_Event& e, bool* closed) {
    switch (e.type) {
    case SDL_WINDOWEVENT: on_window(e.window, closed); break;
    case SDL_KEYDOWN:
    case SDL_KEYUP: on_key(e.key); break;
    case SDL_MOUSEMOTION: {
        g_dx += e.motion.xrel;
        g_dy += e.motion.yrel;
        Window* w = window_by_sdl_id(e.motion.windowID);
        if (!w) break;
        send_later(w, PLAT_WM_SETCURSOR, (WPARAM)w->hwnd, make_lparam(PLAT_HTCLIENT, PLAT_WM_MOUSEMOVE));
        post(w, PLAT_WM_MOUSEMOVE, mk_flags(), make_lparam(e.motion.x, e.motion.y));
        break;
    }
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP: on_button(e.button); break;
    case SDL_MOUSEWHEEL: {
        const int dy = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
        g_wheel += dy * 120;
        Window* w = window_by_sdl_id(e.wheel.windowID);
        int x = 0, y = 0;
        SDL_GetGlobalMouseState(&x, &y);
        if (w) post(w, PLAT_WM_MOUSEWHEEL, mk_flags() | (WPARAM)(uint16_t)(int16_t)(dy * 120) << 16, make_lparam(x, y));
        break;
    }
    case SDL_QUIT:                                // (a signal on Linux; after the last window's CLOSE on Windows)
        if (*closed) break;
        for (int i = 0; i < g_nwindows.load(); i++)
            if (g_windows[i]->alive) send_later(g_windows[i], PLAT_WM_SYSCOMMAND, PLAT_SC_CLOSE, 0);
        *closed = true;
        break;
    }
}

void deliver_sends() {
    while (!g_sends.empty()) {
        const Pending p = g_sends.front();
        g_sends.pop_front();
        if (Window* w = window_of(p.hwnd)) call(w, p.msg, p.wp, p.lp);
    }
}

bool in_filter(const MSG& m, HWND hwnd, UINT first, UINT last) {
    if (hwnd == (HWND)(intptr_t)-1) { if (m.hwnd) return false; }
    else if (hwnd && m.hwnd != hwnd) return false;
    return (first == 0 && last == 0) || (m.message >= first && m.message <= last);
}
bool is_key_message(UINT m) { return m == PLAT_WM_KEYDOWN || m == PLAT_WM_KEYUP || m == PLAT_WM_SYSKEYDOWN || m == PLAT_WM_SYSKEYUP; }

const char* k_no_sdl = "SDL2 (SDL2.dll next to the game) is needed for the game's window.";
}  // namespace

// ======================================================================================================
// the port's hooks into the window layer
// ======================================================================================================
bool video_init() {
    static int state;                            // 0 not tried, 1 up, -1 failed
    if (state) return state > 0;
    state = -1;
    if (!os::sdl_available()) { LOG("window: no SDL2 library"); return false; }
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");    // real pixels on high-DPI screens
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) { LOG("window: SDL video failed: %s", SDL_GetError()); return false; }
    SDL_StopTextInput();                         // key events only: no text input, no IME windows
    LOG("window: SDL video (%s)", SDL_GetCurrentVideoDriver());
    g_video = true;
    state = 1;
    return true;
}

void window_use_opengl(bool on) { g_opengl = on; }
SDL_Window* window_sdl(HWND hwnd) { Window* w = window_of(hwnd); return w ? w->sdl : 0; }
WNDPROC window_set_proc(HWND hwnd, WNDPROC proc) {
    Window* w = window_of(hwnd);
    if (!w) { SetLastError(PLAT_ERROR_INVALID_WINDOW_HANDLE); return 0; }
    WNDPROC old = w->proc;
    w->proc = proc;
    return old;
}
bool window_focused(HWND hwnd) {
    const int n = g_nwindows.load();
    for (int i = 0; i < n; i++) {
        Window* w = g_windows[i];
        if (w && w->alive && (!hwnd || w->hwnd == hwnd) && w->focused.load()) return true;
    }
    return false;
}

void pump_events() {
    if (!g_video) return;
    SDL_PumpEvents();
    SDL_Event e;
    bool closed = false;
    // everything but the game controllers' plug / unplug events, which plat_winmm.cpp's pads_update takes
    while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_CONTROLLERDEVICEADDED - 1) > 0) on_event(e, &closed);
    while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_CONTROLLERDEVICEREMAPPED, SDL_LASTEVENT) > 0) on_event(e, &closed);
}

// ======================================================================================================
// the shims
// ======================================================================================================
ATOM PLAT_API RegisterClassA(const WNDCLASSA* wc) {
    if (!wc || !wc->lpszClassName || is_int_resource(wc->lpszClassName)) {
        SetLastError(PLAT_ERROR_INVALID_PARAMETER);
        return 0;
    }
    for (const Class& c : g_classes)
        if (!SDL_strcasecmp(c.name.c_str(), wc->lpszClassName)) { SetLastError(PLAT_ERROR_CLASS_ALREADY_EXISTS); return 0; }
    if (g_classes.capacity() == 0) g_classes.reserve(16);        // (windows keep pointers to their class)
    if (g_classes.size() >= 16) { SetLastError(PLAT_ERROR_NOT_ENOUGH_MEMORY); return 0; }
    Class c;
    c.name = wc->lpszClassName;
    c.wc = *wc;
    c.wc.lpszClassName = 0;
    c.wc.lpszMenuName = 0;
    c.atom = (ATOM)(0xc000 + g_classes.size());
    g_classes.push_back(c);
    return c.atom;
}

HWND PLAT_API CreateWindowExA(DWORD ex_style, LPCSTR cls_name, LPCSTR title, DWORD style, int x, int y, int w, int h,
                              HWND parent, HMENU menu, HINSTANCE inst, void* param) {
    const Class* cls = 0;
    for (const Class& c : g_classes)
        if (is_int_resource(cls_name) ? c.atom == (ATOM)(uintptr_t)cls_name : !SDL_strcasecmp(c.name.c_str(), cls_name))
            cls = &c;
    if (!cls) { SetLastError(PLAT_ERROR_CANNOT_FIND_WND_CLASS); return 0; }
    if (parent) { LOG("window: a child window isn't supported"); SetLastError(PLAT_ERROR_INVALID_PARAMETER); return 0; }
    if (g_nwindows.load() >= k_max_windows) { SetLastError(PLAT_ERROR_NOT_ENOUGH_MEMORY); return 0; }
    if (!video_init()) {
        if (!os::sdl_available()) os::error_box("Atomic Bomberman", k_no_sdl);
        SetLastError(PLAT_ERROR_INVALID_FUNCTION);
        return 0;
    }
    if (w <= 0 || w == PLAT_CW_USEDEFAULT) w = 640;
    if (h <= 0 || h == PLAT_CW_USEDEFAULT) h = 480;
    uint32_t flags = SDL_WINDOW_ALLOW_HIGHDPI;
    if (g_opengl) flags |= SDL_WINDOW_OPENGL;
    if ((style & PLAT_WS_CAPTION) != PLAT_WS_CAPTION) flags |= SDL_WINDOW_BORDERLESS;
    if (style & PLAT_WS_THICKFRAME) flags |= SDL_WINDOW_RESIZABLE;
    flags |= (style & PLAT_WS_VISIBLE) ? SDL_WINDOW_SHOWN : SDL_WINDOW_HIDDEN;
    if (style & PLAT_WS_MAXIMIZE) flags |= SDL_WINDOW_MAXIMIZED;
    if (style & PLAT_WS_MINIMIZE) flags |= SDL_WINDOW_MINIMIZED;
    if (ex_style & PLAT_WS_EX_TOPMOST) flags |= SDL_WINDOW_ALWAYS_ON_TOP;
    const int sx = x == PLAT_CW_USEDEFAULT ? (int)SDL_WINDOWPOS_CENTERED : x;
    const int sy = x == PLAT_CW_USEDEFAULT ? (int)SDL_WINDOWPOS_CENTERED : y;
    SDL_Window* sdl = SDL_CreateWindow(title ? title : "", sx, sy, w, h, flags);
    if (!sdl) {
        LOG("window: SDL_CreateWindow failed: %s", SDL_GetError());
        SetLastError(PLAT_ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    const int i = g_nwindows.load();
    Window* win = new Window;
    win->hwnd = (HWND)(uintptr_t)(0x10010 + 0x10 * i);
    win->sdl = sdl;
    win->sdl_id = SDL_GetWindowID(sdl);
    win->proc = cls->wc.lpfnWndProc;
    win->cls = cls;
    win->style = style;
    win->focused = false;
    win->alive = true;
    win->needs_paint = false;
    g_windows[i] = win;
    g_nwindows = i + 1;

    // the creation messages, sent to the class's procedure
    int cw = 0, ch = 0;
    SDL_GetWindowSize(sdl, &cw, &ch);
    CREATESTRUCTA cs = {param, inst, menu, parent, ch, cw, y, x, (LONG)style, title, cls_name, ex_style};
    if (!call(win, PLAT_WM_NCCREATE, 0, (LPARAM)&cs) || call(win, PLAT_WM_CREATE, 0, (LPARAM)&cs) == -1) {
        win->alive = false;
        SDL_DestroyWindow(sdl);
        return 0;
    }
    if (style & PLAT_WS_VISIBLE) {
        call(win, PLAT_WM_SHOWWINDOW, 1, 0);
        call(win, PLAT_WM_SIZE, PLAT_SIZE_RESTORED, make_lparam(cw, ch));
        int px = 0, py = 0;
        SDL_GetWindowPosition(sdl, &px, &py);
        call(win, PLAT_WM_MOVE, 0, make_lparam(px, py));
        invalidate(win);                         // a shown window needs its first paint (UpdateWindow does it)
    }
    // what SDL said while making it (shown, exposed -- merged into that first paint --, focus): into the queues
    pump_events();
    return win->hwnd;
}

LRESULT PLAT_API DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Window* w = window_of(hwnd);
    switch (msg) {
    case PLAT_WM_NCCREATE: return 1;
    case PLAT_WM_CLOSE: DestroyWindow(hwnd); return 0;
    case PLAT_WM_SYSCOMMAND:
        if (!w) return 0;
        switch (wp & 0xfff0) {
        case PLAT_SC_CLOSE: call(w, PLAT_WM_CLOSE, 0, 0); break;
        case PLAT_SC_MINIMIZE: SDL_MinimizeWindow(w->sdl); break;
        case PLAT_SC_MAXIMIZE: SDL_MaximizeWindow(w->sdl); break;
        case PLAT_SC_RESTORE: SDL_RestoreWindow(w->sdl); break;
        }
        return 0;
    case PLAT_WM_PAINT: if (w) w->needs_paint = false; return 0;
    case PLAT_WM_ERASEBKGND: return 1;
    case PLAT_WM_SETCURSOR:
        if (w && (lp & 0xffff) == PLAT_HTCLIENT && w->cls->wc.hCursor) { SetCursor(w->cls->wc.hCursor); return 1; }
        return 0;
    }
    (void)lp;
    return 0;
}

BOOL PLAT_API PeekMessageA(MSG* m, HWND hwnd, UINT first, UINT last, UINT flags) {
    pump_events();
    deliver_sends();
    for (size_t i = 0; i < g_posted.size();) {
        const MSG cand = g_posted[i];
        if (cand.hwnd && !window_of(cand.hwnd)) { g_posted.erase(g_posted.begin() + i); continue; }   // (gone)
        if (!in_filter(cand, hwnd, first, last)) { i++; continue; }
        if (flags & PLAT_PM_REMOVE) g_posted.erase(g_posted.begin() + i);
        else i++;
        if (is_key_message(cand.message) && !g_hooks.empty()) {
            const int code = (flags & PLAT_PM_REMOVE) ? PLAT_HC_ACTION : PLAT_HC_NOREMOVE;
            const Hook top = g_hooks.back();
            if (top.proc(code, cand.wParam, cand.lParam) && (flags & PLAT_PM_REMOVE)) continue;   // swallowed
        }
        if (m) *m = cand;
        return 1;
    }
    // nothing posted: a window that needs painting gets WM_PAINT (left in place until it is validated)
    if ((first == 0 && last == 0) || (PLAT_WM_PAINT >= first && PLAT_WM_PAINT <= last))
        for (int i = 0; i < g_nwindows.load(); i++) {
            Window* w = g_windows[i];
            if (!w->alive || !w->needs_paint) continue;
            if (hwnd == (HWND)(intptr_t)-1 || (hwnd && hwnd != w->hwnd)) continue;
            if (m) {
                MSG p = {w->hwnd, PLAT_WM_PAINT, 0, 0, timeGetTime(), {0, 0}};
                *m = p;
            }
            return 1;
        }
    return 0;
}

BOOL PLAT_API TranslateMessage(const MSG* m) {
    if (!m || !is_key_message(m->message)) return 0;
    if (m->message == PLAT_WM_KEYDOWN || m->message == PLAT_WM_SYSKEYDOWN) {
        const UINT vk = (UINT)m->wParam;
        const bool shift = g_down[SDL_SCANCODE_LSHIFT] || g_down[SDL_SCANCODE_RSHIFT];
        const bool caps = g_video && (SDL_GetModState() & KMOD_CAPS);
        int c = 0;
        if (vk >= 'A' && vk <= 'Z') c = (shift != caps) ? (int)vk : (int)vk + 32;
        else if (vk >= '0' && vk <= '9' && !shift) c = (int)vk;
        else if (vk == PLAT_VK_SPACE || vk == PLAT_VK_RETURN || vk == PLAT_VK_ESCAPE || vk == PLAT_VK_BACK ||
                 vk == PLAT_VK_TAB) c = (int)vk;
        Window* w = window_of(m->hwnd);
        if (c && w) {                            // (next in line, as Windows retrieves it)
            post(w, m->message == PLAT_WM_KEYDOWN ? PLAT_WM_CHAR : PLAT_WM_SYSCHAR, (WPARAM)c, m->lParam);
            g_posted.push_front(g_posted.back());
            g_posted.pop_back();
        }
    }
    return 1;
}

LRESULT PLAT_API DispatchMessageA(const MSG* m) {
    if (!m) return 0;
    Window* w = window_of(m->hwnd);
    if (!w) { if (m->hwnd) SetLastError(PLAT_ERROR_INVALID_WINDOW_HANDLE); return 0; }
    return call(w, m->message, m->wParam, m->lParam);
}

BOOL PLAT_API GetUpdateRect(HWND hwnd, RECT* r, BOOL) {
    Window* w = window_of(hwnd);
    if (!w) { SetLastError(PLAT_ERROR_INVALID_WINDOW_HANDLE); return 0; }
    if (!w->needs_paint) { if (r) *r = RECT{0, 0, 0, 0}; return 0; }
    int cw, ch;
    client_size(w, &cw, &ch);
    if (r) *r = RECT{0, 0, cw, ch};
    return cw > 0 && ch > 0;
}

BOOL PLAT_API UpdateWindow(HWND hwnd) {
    Window* w = window_of(hwnd);
    if (!w) { SetLastError(PLAT_ERROR_INVALID_WINDOW_HANDLE); return 0; }
    if (w->needs_paint) call(w, PLAT_WM_PAINT, 0, 0);
    return 1;
}

HWND PLAT_API SetFocus(HWND hwnd) {
    Window* before = focused_window();
    HWND prev = before ? before->hwnd : 0;
    if (!hwnd) return prev;
    Window* w = window_of(hwnd);
    if (!w) { SetLastError(PLAT_ERROR_INVALID_WINDOW_HANDLE); return 0; }
    if (!(SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_HIDDEN)) SDL_RaiseWindow(w->sdl);   // the focus follows (events)
    return prev;
}

HWND PLAT_API GetActiveWindow() {
    Window* w = focused_window();
    return w ? w->hwnd : 0;
}

BOOL PLAT_API SetWindowTextA(HWND hwnd, LPCSTR text) {
    Window* w = window_of(hwnd);
    if (!w) { SetLastError(PLAT_ERROR_INVALID_WINDOW_HANDLE); return 0; }
    SDL_SetWindowTitle(w->sdl, text ? text : "");
    return 1;
}

int PLAT_API GetSystemMetrics(int index) {
    switch (index) {
    case PLAT_SM_CXSCREEN:
    case PLAT_SM_CYSCREEN: {
        SDL_DisplayMode mode;
        if (video_init() && SDL_GetDesktopDisplayMode(0, &mode) == 0)
            return index == PLAT_SM_CXSCREEN ? mode.w : mode.h;
        return index == PLAT_SM_CXSCREEN ? 640 : 480;
    }
    case PLAT_SM_MOUSEPRESENT: return 1;
    case PLAT_SM_CMOUSEBUTTONS: return 3;
    default: return 0;
    }
}

// ---- the keyboard hook ------------------------------------------------------------------------------------------
HHOOK PLAT_API SetWindowsHookExA(int id, HOOKPROC proc, HINSTANCE mod, DWORD thread) {
    if (id != (int)PLAT_WH_KEYBOARD) { SetLastError(PLAT_ERROR_INVALID_HOOK_FILTER); return 0; }
    if (!proc) { SetLastError(PLAT_ERROR_INVALID_FILTER_PROC); return 0; }
    if (!mod && !thread) { SetLastError(PLAT_ERROR_HOOK_NEEDS_HMOD); return 0; }   // NT: a global hook needs a DLL
    Hook h = {(HHOOK)(uintptr_t)g_next_hook, proc};
    g_next_hook += 4;
    g_hooks.push_back(h);
    return h.h;
}

BOOL PLAT_API UnhookWindowsHookEx(HHOOK h) {
    for (size_t i = 0; i < g_hooks.size(); i++)
        if (g_hooks[i].h == h) { g_hooks.erase(g_hooks.begin() + i); return 1; }
    SetLastError(PLAT_ERROR_INVALID_HOOK_HANDLE);
    return 0;
}

LRESULT PLAT_API CallNextHookEx(HHOOK h, int code, WPARAM wp, LPARAM lp) {
    for (size_t i = g_hooks.size(); i-- > 0;)
        if (g_hooks[i].h == h) return i > 0 ? g_hooks[i - 1].proc(code, wp, lp) : 0;
    return 0;
}

// ---- keys --------------------------------------------------------------------------------------------------------
namespace {
bool vk_down(int vk) {
    switch (vk) {
    case PLAT_VK_LBUTTON: return (g_buttons & 1) != 0;
    case PLAT_VK_RBUTTON: return (g_buttons & 4) != 0;
    case PLAT_VK_MBUTTON: return (g_buttons & 2) != 0;
    case PLAT_VK_XBUTTON1: return (g_buttons & 8) != 0;
    case PLAT_VK_XBUTTON2: return (g_buttons & 16) != 0;
    }
    if (((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) && g_video) {
        const SDL_Scancode sc = SDL_GetScancodeFromKey(vk >= 'A' && vk <= 'Z' ? vk + 32 : vk);
        if (sc != SDL_SCANCODE_UNKNOWN) return g_down[sc];
    }
    for (const Key& k : k_keys)
        if ((k.vk == vk || (k.vk_lr && k.vk_lr == vk)) && g_down[k.sdl]) return true;
    return false;
}
}  // namespace

SHORT PLAT_API GetAsyncKeyState(int vk) { return vk_down(vk) ? (SHORT)0x8000 : 0; }

SHORT PLAT_API GetKeyState(int vk) {
    SHORT r = vk_down(vk) ? (SHORT)0xff80 : 0;
    const SDL_Keymod mod = g_video ? SDL_GetModState() : KMOD_NONE;
    if ((vk == PLAT_VK_CAPITAL && (mod & KMOD_CAPS)) || (vk == PLAT_VK_NUMLOCK && (mod & KMOD_NUM)) ||
        (vk == PLAT_VK_SCROLL && (mod & KMOD_SCROLL)))
        r |= 1;
    return r;
}

// ---- the cursor, icons, boxes -------------------------------------------------------------------------------------
HCURSOR PLAT_API SetCursor(HCURSOR c) {
    HCURSOR prev = g_cursor;
    g_cursor = c;
    apply_cursor();
    return prev;
}

int PLAT_API ShowCursor(BOOL show) {
    g_show_count += show ? 1 : -1;
    apply_cursor();
    return g_show_count;
}

HCURSOR PLAT_API LoadCursorA(HINSTANCE inst, LPCSTR name) {
    const uint32_t id = (uint32_t)(uintptr_t)name;
    if (inst || !is_int_resource(name) || !is_system_cursor(id)) {
        SetLastError(PLAT_ERROR_RESOURCE_NAME_NOT_FOUND);
        return 0;
    }
    return (HCURSOR)(uintptr_t)(0x20000 | id);
}

HICON PLAT_API LoadIconA(HINSTANCE inst, LPCSTR name) {
    if (!is_int_resource(name)) return (HICON)(uintptr_t)0x30000;
    const uint32_t id = (uint32_t)(uintptr_t)name;
    if (!inst && !(id >= 32512 && id <= 32518)) { SetLastError(PLAT_ERROR_RESOURCE_NAME_NOT_FOUND); return 0; }
    return (HICON)(uintptr_t)(0x30000 | id);
}

int PLAT_API MessageBoxA(HWND hwnd, LPCSTR text, LPCSTR caption, UINT type) {
    if (!caption) caption = "Error";
    if (!text) text = "";
    if (!os::sdl_available()) { os::error_box(caption, text); return PLAT_IDOK; }
    struct B { int id; const char* label; };
    static const B ok[] = {{PLAT_IDOK, "OK"}};
    static const B okc[] = {{PLAT_IDOK, "OK"}, {PLAT_IDCANCEL, "Cancel"}};
    static const B ari[] = {{PLAT_IDABORT, "Abort"}, {PLAT_IDRETRY, "Retry"}, {PLAT_IDIGNORE, "Ignore"}};
    static const B ync[] = {{PLAT_IDYES, "Yes"}, {PLAT_IDNO, "No"}, {PLAT_IDCANCEL, "Cancel"}};
    static const B yn[] = {{PLAT_IDYES, "Yes"}, {PLAT_IDNO, "No"}};
    static const B rc[] = {{PLAT_IDRETRY, "Retry"}, {PLAT_IDCANCEL, "Cancel"}};
    const B* set = ok;
    int n = 1;
    switch (type & 0xf) {
    case PLAT_MB_OKCANCEL: set = okc; n = 2; break;
    case PLAT_MB_ABORTRETRYIGNORE: set = ari; n = 3; break;
    case PLAT_MB_YESNOCANCEL: set = ync; n = 3; break;
    case PLAT_MB_YESNO: set = yn; n = 2; break;
    case PLAT_MB_RETRYCANCEL: set = rc; n = 2; break;
    }
    SDL_MessageBoxButtonData buttons[3];
    for (int i = 0; i < n; i++) {
        buttons[i].flags = i == 0 ? SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT : 0;
        if (set[i].id == PLAT_IDCANCEL || (n == 1)) buttons[i].flags |= SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
        buttons[i].buttonid = set[i].id;
        buttons[i].text = set[i].label;
    }
    SDL_MessageBoxData box = {};
    switch (type & 0xf0) {
    case PLAT_MB_ICONHAND: box.flags = SDL_MESSAGEBOX_ERROR; break;
    case PLAT_MB_ICONEXCLAMATION: box.flags = SDL_MESSAGEBOX_WARNING; break;
    default: box.flags = SDL_MESSAGEBOX_INFORMATION; break;
    }
    Window* w = window_of(hwnd);
    box.window = w ? w->sdl : 0;
    box.title = caption;
    box.message = text;
    box.numbuttons = n;
    box.buttons = buttons;
    // (the cursor may be hidden over our window: show it while the box is up)
    const int shown = g_video ? SDL_ShowCursor(SDL_QUERY) : 1;
    if (g_video) SDL_ShowCursor(SDL_ENABLE);
    int hit = -1;
    const int r = SDL_ShowMessageBox(&box, &hit);
    if (g_video) SDL_ShowCursor(shown);
    if (r != 0) { LOG("window: message box failed (%s): %s: %s", SDL_GetError(), caption, text); return 0; }
    return hit < 0 ? (n == 1 ? PLAT_IDOK : PLAT_IDCANCEL) : hit;
}

int PLAT_CDECL wsprintfA(char* out, const char* fmt, ...) {
    char tmp[1025];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if (n > 1023) n = 1023;                      // wsprintf's limit: 1024 bytes with the terminator
    memcpy(out, tmp, (size_t)n);
    out[n] = 0;
    return n;
}

HGDIOBJ PLAT_API GetStockObject(int index) {
    if (index < 0 || index > 19 || index == 9) return 0;
    return (HGDIOBJ)(uintptr_t)(0x01900010 + index);
}

// ---- the port's own -------------------------------------------------------------------------------------------
LRESULT PLAT_API CallWindowProcA(WNDPROC proc, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return proc ? proc(hwnd, msg, wp, lp) : 0;
}

LRESULT PLAT_API SendMessageA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Window* w = window_of(hwnd);
    if (!w) { SetLastError(PLAT_ERROR_INVALID_WINDOW_HANDLE); return 0; }
    return call(w, msg, wp, lp);
}

BOOL PLAT_API DestroyWindow(HWND hwnd) {
    Window* w = window_of(hwnd);
    if (!w) { SetLastError(PLAT_ERROR_INVALID_WINDOW_HANDLE); return 0; }
    call(w, PLAT_WM_DESTROY, 0, 0);              // (the game exits here)
    call(w, PLAT_WM_NCDESTROY, 0, 0);
    w->alive = false;
    w->focused = false;
    SDL_DestroyWindow(w->sdl);
    w->sdl = 0;
    if (!focused_window()) kbd_focus_lost();
    return 1;
}

// ======================================================================================================
// DirectInput's keyboard and mouse
// ======================================================================================================
int32_t kbd_acquire() {
    if (!focused_window()) return (int32_t)PLAT_DIERR_OTHERAPPHASPRIO;
    if (g_kbd.acquired) return (int32_t)PLAT_DI_NOEFFECT;
    g_kbd.acquired = true;
    g_kbd.lost = false;
    g_kbd.buf.clear();
    g_kbd.overflow = false;
    return (int32_t)PLAT_DI_OK;
}

int32_t kbd_unacquire() {
    if (!g_kbd.acquired) return (int32_t)PLAT_DI_NOEFFECT;
    g_kbd.acquired = false;
    return (int32_t)PLAT_DI_OK;
}

int32_t kbd_set_buffer_size(DWORD n) {
    if (g_kbd.acquired) return (int32_t)PLAT_DIERR_INVALIDPARAM;      // (DIERR_ACQUIRED: not while acquired)
    g_kbd.size = n;
    return (int32_t)PLAT_DI_OK;
}

int32_t kbd_get_data(DWORD stride, void* data, DWORD* n, DWORD flags) {
    if (!n || stride < sizeof(DIOBJECTDATA)) return (int32_t)PLAT_DIERR_INVALIDPARAM;
    if (!g_kbd.size) return (int32_t)PLAT_DIERR_NOTBUFFERED;
    pump_events();                               // what has come in since the last pump, now
    if (!g_kbd.acquired) {
        if (g_kbd.lost) { g_kbd.lost = false; return (int32_t)PLAT_DIERR_INPUTLOST; }
        return (int32_t)PLAT_DIERR_NOTACQUIRED;
    }
    const DWORD k = *n < g_kbd.buf.size() ? *n : (DWORD)g_kbd.buf.size();
    if (data)
        for (DWORD i = 0; i < k; i++) memcpy((uint8_t*)data + (size_t)i * stride, &g_kbd.buf[i], sizeof(DIOBJECTDATA));
    const bool peek = (flags & PLAT_DIGDD_PEEK) != 0;
    if (!peek) g_kbd.buf.erase(g_kbd.buf.begin(), g_kbd.buf.begin() + k);
    *n = k;
    const bool over = g_kbd.overflow;
    if (!peek) g_kbd.overflow = false;
    return (int32_t)(over ? PLAT_DI_BUFFEROVERFLOW : PLAT_DI_OK);
}

int32_t kbd_get_state(DWORD size, void* out) {
    if (size != 256 || !out) return (int32_t)PLAT_DIERR_INVALIDPARAM;
    if (!g_kbd.acquired) return (int32_t)PLAT_DIERR_NOTACQUIRED;
    uint8_t* s = (uint8_t*)out;
    memset(s, 0, 256);
    for (const Key& k : k_keys) if (g_down[k.sdl]) s[k.dik] = 0x80;
    return (int32_t)PLAT_DI_OK;
}

void mouse_read(MouseState* out) {
    out->dx = g_dx; out->dy = g_dy; out->wheel = g_wheel;
    g_dx = g_dy = g_wheel = 0;
    // SDL's buttons 1 left, 2 middle, 3 right, 4 / 5 X -> DirectInput's 0 left, 1 right, 2 middle, 3 X1
    static const int order[4] = {0, 2, 1, 3};
    const uint32_t b = g_buttons | g_clicked;
    for (int i = 0; i < 4; i++) out->buttons[i] = (b >> order[i]) & 1 ? 0x80 : 0;
    g_clicked = 0;
}

bool mouse_position(HWND hwnd, int* x, int* y) {
    Window* w = window_of(hwnd);
    if (!w || !g_video || SDL_GetMouseFocus() != w->sdl) return false;
    SDL_GetMouseState(x, y);
    return true;
}

uint8_t dik_from_scancode(int scancode) {
    const Key* k = key_of(scancode);
    return k ? k->dik : 0;
}

int scancode_from_dik(uint8_t dik) {
    for (const Key& k : k_keys) if (k.dik == dik) return k.sdl;
    return 0;
}

// ======================================================================================================
// the OS primitives
// ======================================================================================================
namespace os {
#if defined(_WIN32)
void error_box(const char* title, const char* text) { ::MessageBoxA(0, text, title, MB_OK | MB_ICONERROR); }
#else
void error_box(const char* title, const char* text) { fprintf(stderr, "%s: %s\n", title, text); }
#endif
}  // namespace os
}  // namespace plat

// ======================================================================================================
// installing: BM95.EXE's user32 + gdi32 imports -> the shims (the hook DLL; after kernel32, winmm and wsock32,
// under session.cpp's PeekMessageA / DispatchMessageA / GetKeyState wrappers, display.cpp's CreateWindowExA and
// input.cpp's ShowCursor / SetCursor)
// ======================================================================================================
#if !defined(PLAT_STANDALONE)   // (the game's builds: the hook DLL, bmport.exe, the Linux bmport)
void* iat_patch(const char* dll, const char* function, void* replacement);
void logf(const char* fmt, ...);

void plat_install_user32() {
    static const struct { const char* dll; const char* name; void* fn; } k[] = {
        {"user32.dll", "CallNextHookEx", (void*)&plat::CallNextHookEx},
        {"user32.dll", "CreateWindowExA", (void*)&plat::CreateWindowExA},
        {"user32.dll", "DefWindowProcA", (void*)&plat::DefWindowProcA},
        {"user32.dll", "DispatchMessageA", (void*)&plat::DispatchMessageA},
        {"user32.dll", "GetActiveWindow", (void*)&plat::GetActiveWindow},
        {"user32.dll", "GetAsyncKeyState", (void*)&plat::GetAsyncKeyState},
        {"user32.dll", "GetKeyState", (void*)&plat::GetKeyState},
        {"user32.dll", "GetSystemMetrics", (void*)&plat::GetSystemMetrics},
        {"user32.dll", "GetUpdateRect", (void*)&plat::GetUpdateRect},
        {"user32.dll", "LoadCursorA", (void*)&plat::LoadCursorA},
        {"user32.dll", "LoadIconA", (void*)&plat::LoadIconA},
        {"user32.dll", "MessageBoxA", (void*)&plat::MessageBoxA},
        {"user32.dll", "PeekMessageA", (void*)&plat::PeekMessageA},
        {"user32.dll", "RegisterClassA", (void*)&plat::RegisterClassA},
        {"user32.dll", "SetCursor", (void*)&plat::SetCursor},
        {"user32.dll", "SetFocus", (void*)&plat::SetFocus},
        {"user32.dll", "SetWindowTextA", (void*)&plat::SetWindowTextA},
        {"user32.dll", "SetWindowsHookExA", (void*)&plat::SetWindowsHookExA},
        {"user32.dll", "ShowCursor", (void*)&plat::ShowCursor},
        {"user32.dll", "TranslateMessage", (void*)&plat::TranslateMessage},
        {"user32.dll", "UnhookWindowsHookEx", (void*)&plat::UnhookWindowsHookEx},
        {"user32.dll", "UpdateWindow", (void*)&plat::UpdateWindow},
        {"user32.dll", "wsprintfA", (void*)&plat::wsprintfA},
        {"gdi32.dll", "GetStockObject", (void*)&plat::GetStockObject},
    };
    int n = 0;
    const int total = (int)(sizeof k / sizeof k[0]);
    for (const auto& e : k)
        if (iat_patch(e.dll, e.name, e.fn)) n++;
        else logf("plat: %s!%s not imported?", e.dll, e.name);
    logf("plat: %d of %d user32 + gdi32 imports on the platform API (stage 2.8b4)", n, total);
}
#endif
