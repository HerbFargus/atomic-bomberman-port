// bmport -- stage 2.8: GNW95's platform layer, the input half (see gnw_platform_lib.h): input set-up and
// teardown, the focus / idle callbacks, the normalized key table, the keyboard hook, the multimedia-timer
// resolution, the Windows message pump and the inactive wait; and the DirectInput object with its mouse and
// keyboard devices (create, acquire / unacquire, the mouse state, the buffered keyboard events, free).
//
// Every Win32 import is called through its IAT slot, read at call time (iat_* / gnwp_stdcall), and
// DirectInputCreateA through its thunk, so the port's replacements (session.cpp's PeekMessageA /
// DispatchMessageA / timeGetTime, input.cpp's DirectInput) are reached exactly as from the original. Every
// COM call goes through the object's vtable (gnwp_com_call). The recorded calls (keyboard Acquire and
// GetDeviceData, mouse GetDeviceState, timeGetTime) are made in the original's number and order.
//
// Registers the original leaves untouched on the way into a callee are passed through; where a Win32 /
// COM call (stdcall) has just clobbered ECX / EDX, the value handed on is noted (the callees don't read them).
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "gnw_platform_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }

// ---- input ----------------------------------------------------------------------------------------

// gnw_input_init 0x43a400: DirectInput, GNW keyboard, GNW mouse, the timer resolution, input activated, the
// key table, the time stamps; then the GNW input globals. Any failure -> -1 (nothing cleaned up). EDX = flags
// is handed to every callee (they keep it); EBX / ECX passed through.
uint32_t gnw_input_init_(uint32_t flags, uint32_t ebx, uint32_t ecx) {
    if (watcall(game::gnw_dinput_init_addr, flags, flags, ebx, ecx) != 1) return 0xffffffff;
    const uint32_t kb = watcall(game::gnw_kb_init_addr, 1, flags, ebx, ecx);
    if (kb == 0xffffffff) return 0xffffffff;
    if (watcall(game::gnw_mouse_init_addr, kb, flags, ebx, ecx) == 0xffffffff) return 0xffffffff;
    if (watcall(game::gnw_set_timer_resolution_addr, 1, flags, ebx, ecx) == 0xffffffff) return 0xffffffff;
    const uint32_t act = watcall(game::gnw_input_activate_addr, 1, flags, ebx, ecx);
    const uint32_t nk = watcall(game::gnw_build_normalized_keys_addr, act, flags, ebx, ecx);
    watcall(game::gnw_clear_time_stamps_addr, nk, flags, ebx, ecx);
    gnw_using_msec_timer = flags;
    gnw_bk_list = 0;
    gnw_inbuf_in = 0;
    gnw_inbuf_out = -1;
    gnw_input_mouse_x = -1;
    gnw_input_mouse_y = -1;
    gnw_bk_disabled = 0;
    gnw_game_paused = 0;
    gnw_pause_key = GNWP_PAUSE_KEY;
    gnw_pause_win_func = GNWP_DEFAULT_PAUSE_WINDOW;
    gnw_screendump_func = GNWP_DEFAULT_SCREENDUMP;
    gnw_screendump_key = GNWP_SCREENDUMP_KEY;
    return 0;
}

// gnw_input_exit 0x43a4d0: unhook, timer off, mouse / keyboard closed, DirectInput released, the ticker list
// freed (gnw_bk_list left dangling). EAX 0 (the loop ends on a 0 next / an empty list).
uint32_t gnw_input_exit_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    uint32_t r = watcall(game::gnw_hook_input_addr, 0, edx, ebx, ecx);
    r = watcall(game::gnw_set_timer_resolution_addr, 0, edx, ebx, ecx);
    r = watcall(game::gnw_mouse_exit_addr, r, edx, ebx, ecx);
    r = watcall(game::gnw_kb_close_addr, r, edx, ebx, ecx);
    watcall(game::gnw_dinput_exit_addr, r, edx, ebx, ecx);
    uint32_t t = gnw_bk_list;
    while (t) {
        const uint32_t next = G(uint32_t, t + 8);
        watcall(game::gnw_internal_free_addr, t, next, ebx, ecx);
        t = next;
    }
    return 0;
}

// gnw_set_focus_func 0x43adc0: gnw_focus_func = fn; EAX = fn.
uint32_t gnw_set_focus_func_(uint32_t fn) {
    gnw_focus_func = fn;
    return fn;
}

// gnw_build_normalized_keys 0x43ae28: straight-line byte stores into gnw_norm_keys (the entries the original
// never writes keep their values), the layout read once and written back. EAX 0xd0cf for every layout.
uint32_t gnw_build_normalized_keys_() {
    const uint32_t L = gnw_kb_layout;
    for (int k = 0; k < 256; ++k)
        if (gnwp_norm_keys_fixed[k] >= 0) gnw_norm_keys[k] = (uint8_t)gnwp_norm_keys_fixed[k];
    const int c = gnwp_norm_keys_column(L);
    for (int i = 0; i < 17; ++i) gnw_norm_keys[gnwp_norm_keys_by_layout[i][0]] = gnwp_norm_keys_by_layout[i][c];
    gnw_kb_layout = L;
    return 0xd0cf;
}

// gnw_input_activate 0x43b430: gnw_hook_input(on) (EDX = on), then the mouse acquired (on) / unacquired (0),
// entered with EAX = hook_input's result; EAX = that one's.
uint32_t gnw_input_activate_(uint32_t on, uint32_t ebx, uint32_t ecx) {
    const uint32_t r = watcall(game::gnw_hook_input_addr, on, on, ebx, ecx);
    return watcall(on ? game::gnw_mouse_device_acquire_addr : game::gnw_mouse_device_unacquire_addr, r, on, ebx, ecx);
}

// gnw_hook_input 0x43b44c: on == gnw_input_hooked -> 0. on: keyboard acquire (fail -> -1, nothing changed),
// SetWindowsHookExA(WH_KEYBOARD, 0x43b548, 0, 0) -> gnw_kb_hook_handle. off: keyboard unacquire,
// UnhookWindowsHookEx(handle). Then gnw_kb_clear (EAX = the Win32 call's result; ECX / EDX clobbered by it:
// the entry values are handed on), gnw_input_hooked = on. EAX 0.
uint32_t gnw_hook_input_(uint32_t on, uint32_t edx, uint32_t ecx) {
    if (on == (uint32_t)gnw_input_hooked) return 0;
    uint32_t r;
    if (on) {
        if (watcall(game::gnw_keyboard_device_acquire_addr, on, edx, on, ecx) == 0) return 0xffffffff;
        r = gnwp_stdcall(iat_SetWindowsHookExA, (uint32_t)GNWP_WH_KEYBOARD, (uint32_t)GNWP_KEYBOARD_HOOK, 0u, 0u);
        gnw_kb_hook_handle = r;
    } else {
        watcall(game::gnw_keyboard_device_unacquire_addr, on, edx, on, ecx);
        r = gnwp_stdcall(iat_UnhookWindowsHookEx, gnw_kb_hook_handle);
    }
    watcall(game::gnw_kb_clear_addr, r, edx, on, ecx);
    gnw_input_hooked = (int32_t)on;
    return 0;
}

// gnw_set_timer_resolution 0x43b518 (+ its tails at 0x43b4ac / 0x43b4f1): off -> timeEndPeriod(gnw_timer_period),
// 0. on -> timeGetDevCaps(&caps, 8) != 0 -> -1; p = max(min, 1) clamped to max (unsigned), stored, timeBeginPeriod(p),
// 0.
uint32_t gnw_set_timer_resolution_(uint32_t on) {
    gnw_timecaps caps;
    if (on == 0) {
        gnwp_stdcall(iat_timeEndPeriod, gnw_timer_period);
        return 0;
    }
    if (gnwp_stdcall(iat_timeGetDevCaps, u(&caps), (uint32_t)GNWP_TIMECAPS_SIZE) != 0) return 0xffffffff;
    uint32_t p = caps.period_min > 1 ? caps.period_min : 1;
    if (p >= caps.period_max) p = caps.period_max;
    gnw_timer_period = p;
    gnwp_stdcall(iat_timeBeginPeriod, p);
    return 0;
}

// gnw_keyboard_hook 0x43b548 (HOOKPROC, __stdcall, ret 0xc): swallows Ctrl+Alt+Del, Ctrl+Esc, Alt+Tab (0), passes
// Num / Caps / Scroll Lock and nCode < 0 on (CallNextHookEx), eats everything else (1).
uint32_t gnw_keyboard_hook_(int32_t ncode, uint32_t vk, uint32_t lparam) {
    if (ncode >= 0) {
        if (vk == GNWP_VK_DELETE && (lparam & GNWP_KF_ALTDOWN) &&
            (int16_t)gnwp_stdcall(iat_GetAsyncKeyState, (uint32_t)GNWP_VK_CONTROL) < 0)
            return 0;
        if (vk == GNWP_VK_ESCAPE && (int16_t)gnwp_stdcall(iat_GetAsyncKeyState, (uint32_t)GNWP_VK_CONTROL) < 0)
            return 0;
        if (vk == GNWP_VK_TAB && (lparam & GNWP_KF_ALTDOWN)) return 0;
        if (vk != GNWP_VK_NUMLOCK && vk != GNWP_VK_CAPITAL && vk != GNWP_VK_SCROLL) return 1;
    }
    return gnwp_stdcall(iat_CallNextHookEx, gnw_kb_hook_handle, (uint32_t)ncode, vk, lparam);
}

// gnw_process_messages 0x43b5ec: (active and keyboard enabled) the DirectInput key events -> gnw_keyboard_event,
// one timeGetTime, the synthetic repeats from gnw_key_stamps (the count read back AFTER gnw_keyboard_event reset
// it); then always the Windows message loop. EAX 0. No frame pacing here (bmport.cpp's / rw_gnw_input.cpp's job).
uint32_t gnw_process_messages_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    uint32_t msg[7];                 // MSG, 0x1c bytes (PeekMessageA fills it)
    gnw_kb_raw_event ev;             // [esp+0x1c]: filled by read_event / below before every use
    if (gnw_program_active != 0 && watcall(game::gnw_kb_is_disabled_addr, eax, edx, ebx, ecx) == 0) {
        while (watcall(game::gnw_keyboard_read_event_addr, u(&ev), edx, ebx, ecx) == 1)
            watcall(game::gnw_keyboard_event_addr, u(&ev), edx, ebx, ecx);
        const uint32_t now = gnwp_stdcall(iat_timeGetTime);
        for (uint32_t i = 0; i < 256; ++i) {
            const uint32_t t = gnw_key_stamps[i].time;
            if (t == GNWP_NO_STAMP) continue;
            const uint32_t el = t > now ? (uint32_t)GNWP_TICKS_WRAPPED : now - t;
            const uint32_t lim = gnw_key_stamps[i].count != 0 ? gnw_key_repeat_rate : gnw_key_repeat_delay;
            if (el <= lim) continue;
            ev.down = 1;
            ev.scan = (uint8_t)i;
            watcall(game::gnw_keyboard_event_addr, u(&ev), i * 8, i, now);
            const uint16_t c = gnw_key_stamps[i].count;
            gnw_key_stamps[i].time = now;
            gnw_key_stamps[i].count = (uint16_t)(c + 1);
        }
    }
    while (gnwp_stdcall(iat_PeekMessageA, u(msg), 0u, 0u, 0u, (uint32_t)GNWP_PM_REMOVE)) {
        gnwp_stdcall(iat_TranslateMessage, u(msg));
        gnwp_stdcall(iat_DispatchMessageA, u(msg));
    }
    return 0;
}

// gnw_wait_while_inactive 0x43b7d8: focus func(0); pump (+ idle func) while inactive; focus func(1). EAX = the
// last call's result, else the entry EAX.
uint32_t gnw_wait_while_inactive_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (gnw_focus_func) eax = watcall(gnw_focus_func, 0, edx, ebx, ecx);
    while (gnw_program_active == 0) {
        eax = watcall(game::gnw_process_messages_addr, eax, edx, ebx, ecx);
        if (gnw_idle_func) eax = watcall(gnw_idle_func, eax, edx, ebx, ecx);
    }
    if (gnw_focus_func) eax = watcall(gnw_focus_func, 1, edx, ebx, ecx);
    return eax;
}

// ---- DirectInput ----------------------------------------------------------------------------------

// Unacquire + Release + clear, the device-cleanup block every init / free shares. EAX = Release's.
uint32_t free_device_(uint32_t addr) {
    gnwp_com_call(G(uint32_t, addr), GNWP_DID_UNACQUIRE);
    const uint32_t r = gnwp_com_call(G(uint32_t, addr), GNWP_COM_RELEASE);
    G(uint32_t, addr) = 0;
    return r;
}

// gnw_dinput_init 0x444760: already there -> 0. DirectInputCreateA(hinst, 0x300, &gnw_direct_input, 0) (thunk);
// mouse and keyboard devices (both always tried); failure -> keyboard / mouse freed, DirectInput released, 0.
// The callees get EBX = gnw_hinstance; ECX (clobbered by the stdcall) handed on as the entry value; EDX on the
// DirectInputCreateA-failed path (clobbered) as 0.
uint32_t gnw_dinput_init_(uint32_t ecx) {
    if (gnw_direct_input != 0) return 0;
    const uint32_t hinst = gnw_hinstance;
    uint32_t r = gnwp_stdcall(game::DirectInputCreateA_addr, hinst, (uint32_t)GNWP_DI_VERSION, u(&gnw_direct_input), 0u);
    uint32_t ok = 0;
    if (r == 0) {
        ok = 1;
        r = watcall(game::gnw_dinput_mouse_init_addr, r, ok, hinst, ecx);
        if (r != ok) ok = 0;
        r = watcall(game::gnw_dinput_keyboard_init_addr, r, ok, hinst, ecx);
        if (r != 1) ok = 0;
        if (ok == 1) return 1;
    }
    r = watcall(game::gnw_keyboard_device_free_addr, r, ok, hinst, ecx);
    watcall(game::gnw_mouse_device_free_addr, r, ok, hinst, ecx);
    const uint32_t di = gnw_direct_input;
    if (di) {
        gnwp_com_call(di, GNWP_COM_RELEASE);
        gnw_direct_input = 0;
    }
    return 0;
}

// gnw_dinput_exit 0x4447d8: keyboard (Unacquire, Release, 0), mouse (the same), DirectInput (Release, 0), each
// only if there. EAX = the last COM call's, else the entry EAX.
uint32_t gnw_dinput_exit_(uint32_t eax) {
    if (gnw_keyboard_device) eax = free_device_(0x45c51c);
    if (gnw_mouse_device) eax = free_device_(0x45c518);
    const uint32_t di = gnw_direct_input;
    if (di) {
        eax = gnwp_com_call(di, GNWP_COM_RELEASE);
        gnw_direct_input = 0;
    }
    return eax;
}

// Acquire: S_OK / S_FALSE -> 1, else 0. Unacquire: S_OK -> 1, else 0 (asymmetric). No device -> 0.
uint32_t acquire_(uint32_t dev) {
    if (!dev) return 0;
    const uint32_t r = gnwp_com_call(dev, GNWP_DID_ACQUIRE);
    return (r == 0 || r == GNWP_S_FALSE) ? 1 : 0;
}
uint32_t unacquire_(uint32_t dev) {
    if (!dev) return 0;
    return gnwp_com_call(dev, GNWP_DID_UNACQUIRE) == 0 ? 1 : 0;
}

// gnw_mouse_device_acquire 0x444848 / gnw_mouse_device_unacquire 0x444874.
uint32_t gnw_mouse_device_acquire_() { return acquire_(gnw_mouse_device); }
uint32_t gnw_mouse_device_unacquire_() { return unacquire_(gnw_mouse_device); }
// gnw_keyboard_device_acquire 0x444908 (RECORDED) / gnw_keyboard_device_unacquire 0x444934.
uint32_t gnw_keyboard_device_acquire_() { return acquire_(gnw_keyboard_device); }
uint32_t gnw_keyboard_device_unacquire_() { return unacquire_(gnw_keyboard_device); }

// gnw_mouse_read 0x44489c: no device / acquire fails / GetDeviceState(0x10) fails -> 0. out = {lX, lY, button 0
// down, button 1 down}; 1.
uint32_t gnw_mouse_read_(gnw_mouse_raw* out, uint32_t edx, uint32_t ecx) {
    uint8_t st[GNWP_DIMOUSESTATE_SIZE];
    if (gnw_mouse_device == 0) return 0;
    if (watcall(game::gnw_mouse_device_acquire_addr, u(out), edx, u(out), ecx) != 1) return 0;
    if (gnwp_com_call(gnw_mouse_device, GNWP_DID_GET_DEVICE_STATE, (uint32_t)GNWP_DIMOUSESTATE_SIZE, u(st)) != 0) return 0;
    out->dx = *(int32_t*)(st + 0);
    out->dy = *(int32_t*)(st + 4);
    out->left = (st[0xc] & 0x80) != 0;
    out->right = (st[0xd] & 0x80) != 0;
    return 1;
}

// gnw_keyboard_device_reset 0x44495c: no device / acquire fails -> 0. GetDeviceData(0x10, NULL, &count = -1, 0)
// flushes the buffer; S_OK / S_FALSE -> 1, else 0. The event index / count are left alone.
uint32_t gnw_keyboard_device_reset_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (gnw_keyboard_device == 0) return 0;
    if (watcall(game::gnw_keyboard_device_acquire_addr, eax, edx, ebx, ecx) != 1) return 0;
    uint32_t count = 0xffffffff;
    const uint32_t r = gnwp_com_call(gnw_keyboard_device, GNWP_DID_GET_DEVICE_DATA, (uint32_t)GNWP_DI_EVENT_SIZE, 0u,
                                     u(&count), 0u);
    return (r == 0 || r == GNWP_S_FALSE) ? 1 : 0;
}

// gnw_keyboard_read_event 0x4449b0: no device / out == 0 / acquire fails (Acquire on EVERY call) -> 0. Buffer used
// up (index >= count, signed) -> GetDeviceData(0x10, gnw_kb_event_buf, &32, 0), on S_OK / S_FALSE index = 0,
// count = what came. Then an event left -> out = {scan, down}, index + 1, 1; else 0.
uint32_t gnw_keyboard_read_event_(gnw_kb_raw_event* out, uint32_t edx, uint32_t ecx) {
    if (gnw_keyboard_device == 0 || out == 0) return 0;
    if (watcall(game::gnw_keyboard_device_acquire_addr, u(out), edx, u(out), ecx) != 1) return 0;
    if (gnw_kb_event_index >= gnw_kb_event_count) {
        uint32_t count = GNWP_KB_EVENTS;
        const uint32_t r = gnwp_com_call(gnw_keyboard_device, GNWP_DID_GET_DEVICE_DATA, (uint32_t)GNWP_DI_EVENT_SIZE,
                                         u(gnw_kb_event_buf), u(&count), 0u);
        if (r == 0 || r == GNWP_S_FALSE) {
            gnw_kb_event_index = 0;
            gnw_kb_event_count = (int32_t)count;
        }
    }
    const int32_t i = gnw_kb_event_index;
    if (i >= gnw_kb_event_count) return 0;
    const gnw_di_event* e = (const gnw_di_event*)((uint32_t)gnw_kb_event_buf + ((uint32_t)i << 4));
    out->scan = (uint8_t)e->ofs;
    gnw_kb_event_index = gnw_kb_event_index + 1;
    out->down = (e->data & 0x80) != 0;
    return 1;
}

// gnw_dinput_mouse_init 0x444a68: CreateDevice(GUID_SysMouse), SetCooperativeLevel(hwnd, 5),
// SetDataFormat(c_dfDIMouse) -> 1; any failure -> the device (if any) unacquired + released + 0; 0.
uint32_t gnw_dinput_mouse_init_() {
    if (gnwp_com_call(gnw_direct_input, GNWP_DI_CREATE_DEVICE, (uint32_t)GNWP_GUID_SYSMOUSE, u(&gnw_mouse_device), 0u) == 0 &&
        gnwp_com_call(gnw_mouse_device, GNWP_DID_SET_COOPERATIVE_LEVEL, gnw_hwnd, (uint32_t)GNWP_DISCL_MOUSE) == 0 &&
        gnwp_com_call(gnw_mouse_device, GNWP_DID_SET_DATA_FORMAT, (uint32_t)GNWP_DF_DIMOUSE) == 0)
        return 1;
    if (gnw_mouse_device) free_device_(0x45c518);
    return 0;
}

// gnw_mouse_device_free 0x444ae8: device -> Unacquire, Release, 0. EAX = Release's, else the entry EAX.
uint32_t gnw_mouse_device_free_(uint32_t eax) {
    if (gnw_mouse_device) eax = free_device_(0x45c518);
    return eax;
}

// gnw_dinput_keyboard_init 0x444b14: CreateDevice(GUID_SysKeyboard), SetCooperativeLevel(hwnd, 6),
// SetDataFormat(c_dfDIKeyboard), SetProperty(DIPROP_BUFFERSIZE, {0x14, 0x10, 0, 0, 32}) -> 1; failure -> cleanup, 0.
uint32_t gnw_dinput_keyboard_init_() {
    gnw_dipropdword p;
    if (gnwp_com_call(gnw_direct_input, GNWP_DI_CREATE_DEVICE, (uint32_t)GNWP_GUID_SYSKEYBOARD, u(&gnw_keyboard_device),
                      0u) == 0 &&
        gnwp_com_call(gnw_keyboard_device, GNWP_DID_SET_COOPERATIVE_LEVEL, gnw_hwnd, (uint32_t)GNWP_DISCL_KEYBOARD) == 0 &&
        gnwp_com_call(gnw_keyboard_device, GNWP_DID_SET_DATA_FORMAT, (uint32_t)GNWP_DF_DIKEYBOARD) == 0) {
        p.obj = 0;
        p.how = 0;
        p.size = sizeof p;
        p.data = GNWP_KB_EVENTS;
        p.header_size = 0x10;
        if (gnwp_com_call(gnw_keyboard_device, GNWP_DID_SET_PROPERTY, (uint32_t)GNWP_DIPROP_BUFFERSIZE, u(&p)) == 0)
            return 1;
    }
    if (gnw_keyboard_device) free_device_(0x45c51c);
    return 0;
}

// gnw_keyboard_device_free 0x444bd0: as the mouse's.
uint32_t gnw_keyboard_device_free_(uint32_t eax) {
    if (gnw_keyboard_device) eax = free_device_(0x45c51c);
    return eax;
}

}  // namespace

// ---- adapters -------------------------------------------------------------------------------------
#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(input_init) { return gnw_input_init_(a.eax, a.ebx, a.ecx); }
ADAPTER(input_exit) { return gnw_input_exit_(a.edx, a.ebx, a.ecx); }
ADAPTER(set_focus_func) { return gnw_set_focus_func_(a.eax); }
ADAPTER(build_normalized_keys) { (void)a; return gnw_build_normalized_keys_(); }
ADAPTER(input_activate) { return gnw_input_activate_(a.eax, a.ebx, a.ecx); }
ADAPTER(hook_input) { return gnw_hook_input_(a.eax, a.edx, a.ecx); }
ADAPTER(set_timer_resolution) { return gnw_set_timer_resolution_(a.eax); }
ADAPTER(keyboard_hook) { return gnw_keyboard_hook_((int32_t)a.stack[0], a.stack[1], a.stack[2]); }
ADAPTER(process_messages) { return gnw_process_messages_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(wait_while_inactive) { return gnw_wait_while_inactive_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(dinput_init) { return gnw_dinput_init_(a.ecx); }
ADAPTER(dinput_exit) { return gnw_dinput_exit_(a.eax); }
ADAPTER(mouse_device_acquire) { (void)a; return gnw_mouse_device_acquire_(); }
ADAPTER(mouse_device_unacquire) { (void)a; return gnw_mouse_device_unacquire_(); }
ADAPTER(mouse_read) { return gnw_mouse_read_((gnw_mouse_raw*)a.eax, a.edx, a.ecx); }
ADAPTER(keyboard_device_acquire) { (void)a; return gnw_keyboard_device_acquire_(); }
ADAPTER(keyboard_device_unacquire) { (void)a; return gnw_keyboard_device_unacquire_(); }
ADAPTER(keyboard_device_reset) { return gnw_keyboard_device_reset_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(keyboard_read_event) { return gnw_keyboard_read_event_((gnw_kb_raw_event*)a.eax, a.edx, a.ecx); }
ADAPTER(dinput_mouse_init) { (void)a; return gnw_dinput_mouse_init_(); }
ADAPTER(mouse_device_free) { return gnw_mouse_device_free_(a.eax); }
ADAPTER(dinput_keyboard_init) { (void)a; return gnw_dinput_keyboard_init_(); }
ADAPTER(keyboard_device_free) { return gnw_keyboard_device_free_(a.eax); }

// ---- footprints -----------------------------------------------------------------------------------
int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_mouse_raw(const WatcomArgs& a, PortRegion* r, int max) {      // out: gnw_mouse_raw
    if (max < 1) return 0;
    r[0] = {(void*)a.eax, (uint32_t)sizeof(gnw_mouse_raw)};
    return 1;
}
static int fp_kb_event(const WatcomArgs& a, PortRegion* r, int max) {       // out: gnw_kb_raw_event (0 -> none)
    if (max < 1 || a.eax == 0) return 0;
    r[0] = {(void*)a.eax, (uint32_t)sizeof(gnw_kb_raw_event)};
    return 1;
}

PORT_FN(gnw_input_init, input_init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_input_exit, input_exit_in, 0, fp_heap, PORT_NO_SHADOW, 0x52, 0x31, 0xc0, 0xe8, 0x74)
PORT_FN(gnw_set_focus_func, set_focus_func_in, 0, 0, 0, 0xa3, 0xc8, 0xc3, 0x45, 0x00)
PORT_FN(gnw_build_normalized_keys, build_normalized_keys_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x8b, 0x15)
PORT_FN(gnw_input_activate, input_activate_in, 0, 0, PORT_NO_SHADOW, 0x52, 0x89, 0xc2, 0xe8, 0x14)
PORT_FN(gnw_hook_input, hook_input_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x89, 0xc3)
PORT_FN(gnw_set_timer_resolution, set_timer_resolution_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x83)
PORT_FN(gnw_keyboard_hook, keyboard_hook_in, 0xc, 0, PORT_NO_SHADOW, 0x53, 0x56, 0x8b, 0x5c, 0x24)
PORT_FN(gnw_process_messages, process_messages_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_wait_while_inactive, wait_while_inactive_in, 0, 0, PORT_NO_SHADOW, 0x83, 0x3d, 0xc8, 0xc3, 0x45)
PORT_FN(gnw_dinput_init, dinput_init_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x8b)
PORT_FN(gnw_dinput_exit, dinput_exit_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_mouse_device_acquire, mouse_device_acquire_in, 0, 0, PORT_NO_SHADOW, 0x51, 0x52, 0x8b, 0x15, 0x18)
PORT_FN(gnw_mouse_device_unacquire, mouse_device_unacquire_in, 0, 0, PORT_NO_SHADOW, 0x51, 0x52, 0x8b, 0x15, 0x18)
PORT_FN(gnw_mouse_read, mouse_read_in, 0, fp_mouse_raw, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x83, 0xec)
PORT_FN(gnw_keyboard_device_acquire, keyboard_device_acquire_in, 0, 0, PORT_NO_SHADOW, 0x51, 0x52, 0x8b, 0x15, 0x1c)
PORT_FN(gnw_keyboard_device_unacquire, keyboard_device_unacquire_in, 0, 0, PORT_NO_SHADOW, 0x51, 0x52, 0x8b, 0x15, 0x1c)
PORT_FN(gnw_keyboard_device_reset, keyboard_device_reset_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x83, 0xec)
PORT_FN(gnw_keyboard_read_event, keyboard_read_event_in, 0, fp_kb_event, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_dinput_mouse_init, dinput_mouse_init_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x6a)
PORT_FN(gnw_mouse_device_free, mouse_device_free_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x8b, 0x15)
PORT_FN(gnw_dinput_keyboard_init, dinput_keyboard_init_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x83)
PORT_FN(gnw_keyboard_device_free, keyboard_device_free_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x8b, 0x15)
