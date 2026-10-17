// bmport -- stage 2.8: GNW95's display side (see gnw_platform_lib.h): the minimised title / single-instance
// mutex, the 640x480x8 mode chain (mode -> init_mode -> set_video_mode -> create_window + dd_init), the window,
// DirectDraw start-up and shut-down, the palette in and out, the four show-rect blitters onto the locked primary
// surface, and the window procedure.
//
// Every Win32 import is called through its IAT slot (read at call time) and DirectDrawCreate through its thunk,
// so the port's replacements (display.cpp, net.cpp, input.cpp) are reached exactly as from the original. COM
// methods go through the object's vtable, `this` first, __stdcall. Calls into other GNW functions go through
// their original addresses.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "gnw_platform_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }

// gnw_win_set_minimized_title 0x43e5cc: title == 0 -> 0. While gnw_mutex == -1: gnw_mutex = CreateMutexA(0, TRUE,
// title); GetLastError() != 0 -> gnw_already_running = 1, EAX = that error (no title copied). Then strncpy(gnw_title,
// title, 0x100) (ECX passed through); EAX = its result with AH cleared; gnw_title[0xff] = 0 (that AH);
// gnw_hwnd != 0 -> EAX = SetWindowTextA(gnw_hwnd, gnw_title).
uint32_t win_set_minimized_title_(uint32_t title, uint32_t ecx) {
    if (!title) return 0;
    if (gnw_mutex == 0xffffffffu) {
        gnw_mutex = gnwp_stdcall(iat_CreateMutexA, 0u, 1u, title);
        const uint32_t err = gnwp_stdcall(iat_GetLastError);
        if (err) {
            gnw_already_running = 1;
            return err;
        }
    }
    uint32_t eax = watcall(game::strncpy_addr, u(gnw_title), title, GNWP_TITLE_LEN, ecx);
    eax &= 0xffff00ffu;                       // xor ah, ah
    const uint32_t hwnd = gnw_hwnd;
    gnw_title[0xff] = (char)((eax >> 8) & 0xff);   // AH = 0
    if (hwnd) eax = gnwp_stdcall(iat_SetWindowTextA, hwnd, u(gnw_title));
    return eax;
}

// gnw_mode_640x480x8 0x442e24: EAX = gnw_init_mode(640, 480) (EBX, ECX passed through).
uint32_t mode_640x480x8_(uint32_t ebx, uint32_t ecx) {
    return watcall(game::gnw_init_mode_addr, 640, 480, ebx, ecx);
}

// gnw_init_mode 0x442f68: EAX = gnw_set_video_mode(w, h, 8) (ECX passed through).
uint32_t init_mode_(uint32_t w, uint32_t h, uint32_t ecx) {
    return watcall(game::gnw_set_video_mode_addr, w, h, 8, ecx);
}

// gnw_set_video_mode 0x442ecc: gnw_create_window() (EAX w, EBX bpp, ECX w) == -1 -> -1; gnw_dd_init(w, h, bpp)
// == -1 -> -1. gnw_scr_rect = {0, 0, w - 1, h - 1}; gnw_mmx_set_enabled(1); the blit pointers by depth (the
// ORIGINAL addresses). EAX 0.
uint32_t set_video_mode_(uint32_t w, uint32_t h, uint32_t bpp) {
    if (watcall(game::gnw_create_window_addr, w, h, bpp, w) == 0xffffffffu) return 0xffffffffu;
    if (watcall(game::gnw_dd_init_addr, w, h, bpp, w) == 0xffffffffu) return 0xffffffffu;
    gnw_scr_rect[0] = 0;
    gnw_scr_rect[1] = 0;
    gnw_scr_rect[2] = (int32_t)(w - 1);
    gnw_scr_rect[3] = (int32_t)(h - 1);
    watcall(game::gnw_mmx_set_enabled_addr, 1, 0, bpp, w - 1);
    if (bpp == 8) {
        gnw_mouse_blit_trans = 0;
        gnw_mouse_blit = GNWP_SHOW_RECT_8;
        gnw_scr_blit = GNWP_SHOW_RECT_8;
    } else {
        gnw_scr_blit = GNWP_SHOW_RECT_8TO16_STACK;
        gnw_mouse_blit = GNWP_SHOW_RECT_8TO16;
        gnw_mouse_blit_trans = GNWP_SHOW_RECT_8TO16_KEY;
    }
    return 0;
}

// gnw_create_window 0x442f78: gnw_hwnd != 0 -> 0. hInst read first; GetSystemMetrics(SM_CYSCREEN) THEN
// (SM_CXSCREEN); gnw_hwnd = CreateWindowExA(WS_EX_TOPMOST, "GNW95 Class", gnw_title, popup|visible|sysmenu, 0, 0,
// w, h, 0, 0, hInst, 0) (stored before the test); 0 -> -1. UpdateWindow(the result); SetFocus(gnw_hwnd); EAX 0.
uint32_t create_window_() {
    if (gnw_hwnd) return 0;
    const uint32_t hinst = gnw_hinstance;
    const uint32_t h = gnwp_stdcall(iat_GetSystemMetrics, (uint32_t)GNWP_SM_CYSCREEN);
    const uint32_t w = gnwp_stdcall(iat_GetSystemMetrics, (uint32_t)GNWP_SM_CXSCREEN);
    const uint32_t hwnd = gnwp_stdcall(iat_CreateWindowExA, (uint32_t)GNWP_WS_EX_TOPMOST, (uint32_t)GNWP_CLASS_NAME,
                                       u(gnw_title), (uint32_t)GNWP_WINDOW_STYLE, 0u, 0u, w, h, 0u, 0u, hinst, 0u);
    gnw_hwnd = hwnd;
    if (!hwnd) return 0xffffffffu;
    gnwp_stdcall(iat_UpdateWindow, hwnd);
    gnwp_stdcall(iat_SetFocus, (uint32_t)gnw_hwnd);
    return 0;
}

// gnw_get_shift_for_bit_mask 0x442fec: the index of the highest set bit (0 for 0), by halving.
uint32_t get_shift_for_bit_mask_(uint32_t m) {
    uint32_t r = 0, v = m;
    if (m & 0xffff0000u) { v = m & 0xffff0000u; r = 16; }
    if (v & 0xff00ff00u) { v &= 0xff00ff00u; r |= 8; }
    if (v & 0xf0f0f0f0u) { v &= 0xf0f0f0f0u; r |= 4; }
    if (v & 0xccccccccu) { v &= 0xccccccccu; r |= 2; }
    if (v & 0xaaaaaaaau) r |= 1;
    return r;
}

// gnw_dd_init 0x443038: re-init (gnw_ddraw != 0): pal = gnw_dd_get_palette(); gnw_dd_exit(); r = gnw_dd_init(w, h,
// bpp); r == 0 -> gnw_dd_set_palette(pal); EAX r. Else DirectDrawCreate, SetCooperativeLevel(hwnd, 0x11),
// SetDisplayMode(w, h, bpp), CreateSurface (primary; surface2 copied before the test), the grey-ramp entries,
// then 8-bit: CreatePalette + SetPalette; other: palette = 0, GetPixelFormat, masks and shifts. Any failure -> -1,
// nothing released.
uint32_t dd_init_(uint32_t w, uint32_t h, uint32_t bpp, uint32_t ecx) {
    if (gnw_ddraw) {
        const uint32_t ddraw = gnw_ddraw;
        const uint32_t pal = watcall(game::gnw_dd_get_palette_addr, w, ddraw, bpp, ecx);
        watcall(game::gnw_dd_exit_addr, pal, ddraw, bpp, pal);
        const uint32_t r = watcall(game::gnw_dd_init_addr, w, h, bpp, pal);
        if (r == 0) watcall(game::gnw_dd_set_palette_addr, pal, r, bpp, pal);
        return r;
    }
    if (gnwp_stdcall(game::DirectDrawCreate_addr, 0u, (uint32_t)0x45c4b0, 0u) != 0) return 0xffffffffu;
    {
        const uint32_t hwnd = gnw_hwnd;
        if (gnwp_com_call(gnw_ddraw, GNWP_DD_SET_COOPERATIVE_LEVEL, hwnd, (uint32_t)GNWP_DDSCL_EXCL_FULLSCREEN) != 0)
            return 0xffffffffu;
    }
    if (gnwp_com_call(gnw_ddraw, GNWP_DD_SET_DISPLAY_MODE, w, h, bpp) != 0) return 0xffffffffu;

    uint8_t desc[GNWP_DDSURFACEDESC_SIZE];
    for (uint32_t i = 0; i < GNWP_DDSURFACEDESC_SIZE; ++i) desc[i] = 0;   // rep stos of SetDisplayMode's 0
    *(uint32_t*)(desc + GNWP_DESC_CAPS) = GNWP_DDSCAPS_PRIMARYSURFACE;
    *(uint32_t*)(desc + GNWP_DESC_SIZE) = GNWP_DDSURFACEDESC_SIZE;
    *(uint32_t*)(desc + GNWP_DESC_FLAGS) = GNWP_DDSD_CAPS;
    const uint32_t r = gnwp_com_call(gnw_ddraw, GNWP_DD_CREATE_SURFACE, u(desc), (uint32_t)0x45c4b4, 0u);
    gnw_dd_surface2 = gnw_dd_surface;
    if (r != 0) return 0xffffffffu;

    uint8_t ent[256 * 4];
    for (uint32_t i = 0; i < 256; ++i) {
        ent[i * 4 + 0] = (uint8_t)i;
        ent[i * 4 + 1] = (uint8_t)i;
        ent[i * 4 + 2] = (uint8_t)i;
        ent[i * 4 + 3] = 0;
    }
    if (bpp == 8) {
        if (gnwp_com_call(gnw_ddraw, GNWP_DD_CREATE_PALETTE, (uint32_t)GNWP_DDPCAPS_8BIT_ALLOW256, u(ent),
                          (uint32_t)0x45c4bc, 0u) != 0)
            return 0xffffffffu;
        const uint32_t pal = gnw_dd_palette;
        if (gnwp_com_call(gnw_dd_surface, GNWP_DDS_SET_PALETTE, pal) != 0) return 0xffffffffu;
        return 0;
    }
    // Only dwSize is set by the original; the rest is uninitialised stack that GetPixelFormat fills (0 here).
    uint8_t pf[GNWP_DDPIXELFORMAT_SIZE];
    for (uint32_t i = 0; i < GNWP_DDPIXELFORMAT_SIZE; ++i) pf[i] = 0;
    const uint32_t surf = gnw_dd_surface;
    *(uint32_t*)(pf + GNWP_PF_SIZE) = GNWP_DDPIXELFORMAT_SIZE;
    gnw_dd_palette = 0;
    if (gnwp_com_call(surf, GNWP_DDS_GET_PIXEL_FORMAT, u(pf)) != 0) return 0xffffffffu;
    gnw_red_mask = *(uint32_t*)(pf + GNWP_PF_RMASK);
    gnw_green_mask = *(uint32_t*)(pf + GNWP_PF_GMASK);
    gnw_blue_mask = *(uint32_t*)(pf + GNWP_PF_BMASK);
    gnw_red_shift = (int32_t)(watcall(game::gnw_get_shift_for_bit_mask_addr, *(uint32_t*)(pf + GNWP_PF_RMASK)) - 7);
    gnw_green_shift = (int32_t)(watcall(game::gnw_get_shift_for_bit_mask_addr, gnw_green_mask) - 7);
    gnw_blue_shift = (int32_t)(watcall(game::gnw_get_shift_for_bit_mask_addr, gnw_blue_mask) - 7);
    return 0;
}

// gnw_dd_exit 0x44324c: gnw_ddraw == 0 -> entry EAX. RestoreDisplayMode; surface Release, both surface globals 0;
// palette Release, 0; ddraw Release, 0. EAX 0.
uint32_t dd_exit_(uint32_t eax) {
    const uint32_t ddraw = gnw_ddraw;
    if (!ddraw) return eax;
    gnwp_com_call(ddraw, GNWP_DD_RESTORE_DISPLAY_MODE);
    const uint32_t surf = gnw_dd_surface;
    if (surf) {
        gnwp_com_call(surf, GNWP_COM_RELEASE);
        gnw_dd_surface = 0;
        gnw_dd_surface2 = 0;
    }
    const uint32_t pal = gnw_dd_palette;
    if (pal) {
        gnwp_com_call(pal, GNWP_COM_RELEASE);
        gnw_dd_palette = 0;
    }
    gnwp_com_call(gnw_ddraw, GNWP_COM_RELEASE);
    gnw_ddraw = 0;
    return 0;
}

// A 16-bit channel: s > 0 -> v << (s & 31), else v >> ((-s) & 31) (x86 shift counts).
inline uint32_t chan_out(uint32_t v, int32_t s) {
    return s > 0 ? v << ((uint32_t)s & 31) : v >> ((uint32_t)(-s) & 31);
}
inline uint32_t chan_in(uint32_t v, int32_t s) {
    return s > 0 ? v >> ((uint32_t)s & 31) : v << ((uint32_t)(-s) & 31);
}

// gnw_dd_set_palette 0x443608: 8-bit (palette object): entries {r << 2, g << 2, b << 2 (8-bit shifts), 4};
// r = SetEntries(0, 0, 256, ent). 16-bit: gnw_rgb16_table from the 32-bit << 2 channels shifted and masked;
// r = gnw_window_refresh_all(&gnw_scr_rect). Then the (never set) update callback. EAX r.
uint32_t dd_set_palette_(const uint8_t* pal) {
    uint32_t r;
    if (gnw_dd_palette) {
        uint8_t ent[256 * 4];
        for (uint32_t i = 0; i < 256; ++i) {
            ent[i * 4 + 0] = (uint8_t)(pal[i * 3 + 0] << 2);
            ent[i * 4 + 1] = (uint8_t)(pal[i * 3 + 1] << 2);
            ent[i * 4 + 3] = GNWP_PC_NOCOLLAPSE;
            ent[i * 4 + 2] = (uint8_t)(pal[i * 3 + 2] << 2);
        }
        r = gnwp_com_call(gnw_dd_palette, GNWP_DDP_SET_ENTRIES, 0u, 0u, 256u, u(ent));
    } else {
        for (uint32_t i = 0; i < 256; ++i) {
            const uint32_t R = (uint32_t)pal[i * 3 + 0] << 2;
            const uint32_t Gc = (uint32_t)pal[i * 3 + 1] << 2;
            const uint32_t B = (uint32_t)pal[i * 3 + 2] << 2;
            const uint32_t rr = chan_out(R, gnw_red_shift) & gnw_red_mask;
            const uint32_t gg = chan_out(Gc, gnw_green_shift) & gnw_green_mask;
            const uint32_t bb = chan_out(B, gnw_blue_shift) & gnw_blue_mask;
            gnw_rgb16_table[i] = (uint16_t)(bb | (rr | gg));
        }
        r = watcall(game::gnw_window_refresh_all_addr, u(gnw_scr_rect));
    }
    if (gnw_update_palette_func) r = watcall(gnw_update_palette_func, r);   // dead: never set
    return r;
}

// gnw_dd_get_palette 0x44372c: 8-bit: GetEntries(0, 0, 256, ent) != 0 -> 0; else gnw_palette_cache = entries >> 2;
// EAX 0x4a3c10. 16-bit: each channel of gnw_rgb16_table masked, shifted by shift + 2 the other way, then >> 2 again
// (the double >> 2); EAX 0x4a3c10. gnw_red_mask is written back (unchanged) at every exit.
uint32_t dd_get_palette_() {
    uint32_t rm = gnw_red_mask;
    uint32_t ret;
    const uint32_t palobj = gnw_dd_palette;
    if (palobj) {
        uint8_t ent[256 * 4];
        const uint32_t r = gnwp_com_call(palobj, GNWP_DDP_GET_ENTRIES, 0u, 0u, 256u, u(ent));
        rm = gnw_red_mask;
        if (r != 0) {
            ret = 0;
        } else {
            for (uint32_t i = 0; i < 256; ++i) {
                gnw_palette_cache[i * 3 + 0] = (uint8_t)(ent[i * 4 + 0] >> 2);
                gnw_palette_cache[i * 3 + 1] = (uint8_t)(ent[i * 4 + 1] >> 2);
                gnw_palette_cache[i * 3 + 2] = (uint8_t)(ent[i * 4 + 2] >> 2);
            }
            ret = u(gnw_palette_cache);
        }
    } else {
        const int32_t sr = (int32_t)((uint32_t)gnw_red_shift + 2);
        const int32_t sg = (int32_t)((uint32_t)gnw_green_shift + 2);
        const int32_t sb = (int32_t)((uint32_t)gnw_blue_shift + 2);
        for (uint32_t i = 0; i < 256; ++i) {
            const uint32_t c = gnw_rgb16_table[i];
            gnw_palette_cache[i * 3 + 0] = (uint8_t)(chan_in(c & rm, sr) >> 2);
            gnw_palette_cache[i * 3 + 1] = (uint8_t)(chan_in(c & gnw_green_mask, sg) >> 2);
            gnw_palette_cache[i * 3 + 2] = (uint8_t)(chan_in(c & gnw_blue_mask, sb) >> 2);
        }
        ret = u(gnw_palette_cache);
    }
    *(volatile uint32_t*)0x4a3bf8 = rm;   // gnw_red_mask written back
    return ret;
}

// The show-rects' common Lock: desc.dwSize = 0x6c (the rest uninitialised stack in the original: 0 here), then
// gnw_dd_surface->Lock(NULL, &desc, DDLOCK_WAIT, 0).
inline uint32_t lock_(uint8_t* desc) {
    *(uint32_t*)(desc + GNWP_DESC_SIZE) = GNWP_DDSURFACEDESC_SIZE;
    return gnwp_com_call(gnw_dd_surface, GNWP_DDS_LOCK, 0u, u(desc), (uint32_t)GNWP_DDLOCK_WAIT, 0u);
}

// gnw_show_rect_8 0x4438f0 (cdecl: src, src_pitch, unused, sx, sy, w, h, dx, dy): inactive -> entry EAX. Lock;
// 0 -> gnw_buf_to_buf(src + sy * sp + sx, w, h, sp, surf + dy * pitch + dx, pitch), EAX = Unlock(surf).
// SURFACELOST -> Restore on surface2; 0 -> Lock again (no limit), else EAX its. Other errors: EAX r.
uint32_t show_rect_8_(uint32_t eax, const uint32_t* s) {
    if (gnw_program_active == 0) return eax;
    uint8_t desc[GNWP_DDSURFACEDESC_SIZE] = {};
    for (;;) {
        const uint32_t r = lock_(desc);
        if (r == 0) {
            const uint32_t pitch = *(uint32_t*)(desc + GNWP_DESC_PITCH);
            const uint32_t surf = *(uint32_t*)(desc + GNWP_DESC_SURFACE);
            const uint32_t dst = s[7] + (s[8] * pitch + surf);
            const uint32_t src = s[0] + (s[4] * s[1] + s[3]);
            const uint32_t args[6] = {src, s[5], s[6], s[1], dst, pitch};
            cdecl_call(game::gnw_buf_to_buf_addr, 6, args);
            return gnwp_com_call(gnw_dd_surface, GNWP_DDS_UNLOCK, *(uint32_t*)(desc + GNWP_DESC_SURFACE));
        }
        if (r != GNWP_DDERR_SURFACELOST) return r;
        const uint32_t r2 = gnwp_com_call(gnw_dd_surface2, GNWP_DDS_RESTORE);
        if (r2 != 0) return r2;
    }
}

// gnw_show_rect_8to16 0x4439dc / gnw_show_rect_8to16_key 0x443b50 (cdecl; the key one has a 10th argument):
// as show_rect_8, but the copy is inline through gnw_rgb16_table: d = surf + dy * pitch + 2 * dx; h is counted
// down IN ITS OWN STACK ARGUMENT (ends -1); w unsigned (0 copies nothing). The keyed one skips key pixels.
uint32_t show_rect_8to16_(uint32_t eax, uint32_t* s, bool keyed) {
    if (gnw_program_active == 0) return eax;
    uint8_t desc[GNWP_DDSURFACEDESC_SIZE] = {};
    for (;;) {
        const uint32_t r = lock_(desc);
        if (r == 0) {
            const uint32_t pitch = *(uint32_t*)(desc + GNWP_DESC_PITCH);
            const uint32_t surf = *(uint32_t*)(desc + GNWP_DESC_SURFACE);
            uint32_t d = s[7] * 2 + (s[8] * pitch + surf);
            uint32_t sp = s[0] + (s[4] * s[1] + s[3]);
            for (;;) {
                const uint32_t h = s[6] - 1;
                s[6] = h;
                if (h == 0xffffffffu) break;
                const uint32_t w = s[5];
                const uint8_t key = keyed ? (uint8_t)s[9] : 0;   // the key's low byte (re-read every row)
                const uint8_t* sr = (const uint8_t*)sp;
                uint16_t* dr = (uint16_t*)d;
                for (uint32_t n = w; n != 0; --n, ++sr, ++dr) {
                    if (keyed && *sr == key) continue;
                    *dr = gnw_rgb16_table[*sr];
                }
                sp += s[1];
                d += pitch;
            }
            return gnwp_com_call(gnw_dd_surface, GNWP_DDS_UNLOCK, *(uint32_t*)(desc + GNWP_DESC_SURFACE));
        }
        if (r != GNWP_DDERR_SURFACELOST) return r;
        const uint32_t r2 = gnwp_com_call(gnw_dd_surface2, GNWP_DDS_RESTORE);
        if (r2 != 0) return r2;
    }
}

// gnw_show_rect_8to16_stack 0x443ae4: pushes its 9 arguments again and calls gnw_show_rect_8to16 (which counts
// down the COPY of h); EAX = its.
uint32_t show_rect_8to16_stack_(const uint32_t* s) {
    // (the pushes go through EAX last with argument 2, the unused one: the callee's entry EAX, which it hands back
    // when the program isn't active)
    return cdecl_call_eax(game::gnw_show_rect_8to16_addr, 9, s, s[2]);
}

// gnw_window_proc 0x443e3c (__stdcall hwnd, msg, wParam, lParam; ret 0x10): WM_ACTIVATEAPP -> gnw_program_active =
// wParam; gnw_input_activate(1) + gnw_window_refresh_all(&gnw_scr_rect) / gnw_input_activate(0); EAX 0.
// WM_SETCURSOR on gnw_hwnd -> SetCursor(0), 1. WM_SYSCOMMAND screen saver / monitor power -> 0. WM_DESTROY ->
// exit(0). WM_PAINT -> GetUpdateRect(hwnd, &upd, 0) == 1 -> refresh_all(upd with right/bottom - 1); then default.
// Default: DefWindowProcA(hwnd, msg, wParam, lParam).
uint32_t window_proc_(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    switch (msg) {
    case GNWP_WM_ACTIVATEAPP:
        gnw_program_active = (int32_t)wp;
        if (wp) {
            watcall(game::gnw_input_activate_addr, 1, 0, msg, 0);
            watcall(game::gnw_window_refresh_all_addr, u(gnw_scr_rect));
        } else {
            watcall(game::gnw_input_activate_addr, 0, 0, msg, 0);
        }
        return 0;
    case GNWP_WM_SETCURSOR:
        if (wp == gnw_hwnd) {
            gnwp_stdcall(iat_SetCursor, 0u);
            return 1;
        }
        break;
    case GNWP_WM_SYSCOMMAND: {
        const uint32_t c = wp & GNWP_SC_MASK;
        if (c == GNWP_SC_SCREENSAVE || c == GNWP_SC_MONITORPOWER) return 0;
        break;
    }
    case GNWP_WM_DESTROY:
        watcall(game::exit_addr, 0);   // never returns
        break;
    case GNWP_WM_PAINT: {
        int32_t upd[4] = {0, 0, 0, 0};   // filled by GetUpdateRect (uninitialised stack in the original)
        if (gnwp_stdcall(iat_GetUpdateRect, hwnd, u(upd), 0u) == 1) {
            int32_t rc[4] = {upd[0], upd[1], (int32_t)((uint32_t)upd[2] - 1), (int32_t)((uint32_t)upd[3] - 1)};
            watcall(game::gnw_window_refresh_all_addr, u(rc));
        }
        break;
    }
    default:
        break;
    }
    return gnwp_stdcall(iat_DefWindowProcA, hwnd, msg, wp, lp);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(win_set_minimized_title) { return win_set_minimized_title_(a.eax, a.ecx); }
ADAPTER(mode_640x480x8) { return mode_640x480x8_(a.ebx, a.ecx); }
ADAPTER(get_start_mode) { return a.eax; }
ADAPTER(set_video_mode) { return set_video_mode_(a.eax, a.edx, a.ebx); }
ADAPTER(init_mode) { return init_mode_(a.eax, a.edx, a.ecx); }
ADAPTER(create_window) { (void)a; return create_window_(); }
ADAPTER(get_shift_for_bit_mask) { return get_shift_for_bit_mask_(a.eax); }
ADAPTER(dd_init) { return dd_init_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(dd_exit) { return dd_exit_(a.eax); }
ADAPTER(dd_set_palette) { return dd_set_palette_((const uint8_t*)a.eax); }
ADAPTER(dd_get_palette) { (void)a; return dd_get_palette_(); }
ADAPTER(show_rect_8) { return show_rect_8_(a.eax, a.stack); }
ADAPTER(show_rect_8to16) { return show_rect_8to16_(a.eax, (uint32_t*)a.stack, false); }
ADAPTER(show_rect_8to16_stack) { return show_rect_8to16_stack_(a.stack); }
ADAPTER(show_rect_8to16_key) { return show_rect_8to16_(a.eax, (uint32_t*)a.stack, true); }
ADAPTER(window_proc) { return window_proc_(a.stack[0], a.stack[1], a.stack[2], a.stack[3]); }

}  // namespace

// footprints. The show-rects' copies write the LOCKED SURFACE, whose address only Lock gives (not knowable from the
// arguments); the 8to16 / key ones also count h down in the caller's stack slot (argument 6).
static int fp_h_slot(const WatcomArgs& a, PortRegion* r, int) {
    r[0] = {(void*)&a.stack[6], 4};
    return 1;
}

PORT_FN(gnw_win_set_minimized_title, win_set_minimized_title_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x89)
PORT_FN(gnw_mode_640x480x8, mode_640x480x8_in, 0, 0, PORT_NO_SHADOW, 0x52, 0xba, 0xe0, 0x01, 0x00)
// (one `ret`: the 5 bytes a shadow trampoline would relocate run into the next instruction)
PORT_FN(gnw_get_start_mode, get_start_mode_in, 0, 0, PORT_NO_SHADOW, 0xc3, 0x8d, 0x40, 0x00, 0xa3)
PORT_FN(gnw_set_video_mode, set_video_mode_in, 0, 0, PORT_NO_SHADOW, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(gnw_init_mode, init_mode_in, 0, 0, PORT_NO_SHADOW, 0x53, 0xbb, 0x08, 0x00, 0x00)
PORT_FN(gnw_create_window, create_window_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x8b, 0x15, 0xd0)
PORT_FN(gnw_get_shift_for_bit_mask, get_shift_for_bit_mask_in, 0, 0, 0, 0x53, 0x52, 0x89, 0xc2, 0x66)
PORT_FN(gnw_dd_init, dd_init_in, 0, 0, PORT_NO_SHADOW, 0x51, 0x56, 0x57, 0x55, 0x81)
PORT_FN(gnw_dd_exit, dd_exit_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x57, 0x55)
PORT_FN(gnw_dd_set_palette, dd_set_palette_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_dd_get_palette, dd_get_palette_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_show_rect_8, show_rect_8_in, 0, 0, PORT_NO_SHADOW | PORT_CDECL, 0x53, 0x56, 0x57, 0x55, 0x83)
PORT_FN(gnw_show_rect_8to16, show_rect_8to16_in, 0, fp_h_slot, PORT_NO_SHADOW | PORT_CDECL, 0x53, 0x56, 0x57, 0x55, 0x83)
PORT_FN(gnw_show_rect_8to16_stack, show_rect_8to16_stack_in, 0, 0, PORT_NO_SHADOW | PORT_CDECL, 0x53, 0x56, 0x57, 0x55, 0x8b)
PORT_FN(gnw_show_rect_8to16_key, show_rect_8to16_key_in, 0, fp_h_slot, PORT_NO_SHADOW | PORT_CDECL, 0x53, 0x56, 0x57, 0x55, 0x83)
PORT_FN(gnw_window_proc, window_proc_in, 0x10, 0, PORT_NO_SHADOW, 0x53, 0x56, 0x57, 0x55, 0x83)
