// bmport -- stage 2.2c: GNW's mouse: the cursor (its shape, a frame strip it can animate through, the hotspot,
// drawing it over the windows and taking it away), the clicks and double clicks the buttons make, and the
// moves, which keep it on the screen. gnw_mouse_info (the read and the x87 sensitivity sum) is in
// hook/gnw_asm.asm.
//
//   0x49d7dc the device is there; 0x49d7b4 hidden; 0x49d7d0 disabled. 0x49d7cc/0x49d7c8 the cursor's top
//   left, 0x49d7b8/0x49d7c0 the last place it was drawn; 0x49d7e4/0x49d7bc/0x49d7e0 width, height, pitch;
//   0x49d7f0/0x49d7ec the hotspot; 0x49d800 the see-through colour. 0x45c358 the shape, 0x45c354 the buffer
//   it's composited into (width x height). 0x45c35c the frame strip (0 = not animated), 0x49d7e8 frames,
//   0x49d7d8 the frame, 0x49d7b0 ms each, 0x45c368 when it last turned. 0x45c36c the buttons held,
//   0x49d7d4 the event (1/2 down, 4/8 held, 0x10/0x20 up), 0x49d80c the last one, 0x49d808/0x49d804 when
//   the left/right button went down. 0x45c350 idle since 0x49d7f4. 0x49d7f8/0x49d7fc the screen blits.
//   0x4a3be0.. the screen's rectangle.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
struct Rect { int32_t l, t, r, b; };
int32_t& present() { return G(int32_t, 0x49d7dc); }
int32_t& hidden() { return G(int32_t, 0x49d7b4); }
int32_t& mx() { return G(int32_t, 0x49d7cc); }
int32_t& my() { return G(int32_t, 0x49d7c8); }
int32_t& drawn_x() { return G(int32_t, 0x49d7b8); }
int32_t& drawn_y() { return G(int32_t, 0x49d7c0); }
int32_t& width() { return G(int32_t, 0x49d7e4); }
int32_t& height() { return G(int32_t, 0x49d7bc); }
int32_t& pitch() { return G(int32_t, 0x49d7e0); }
int32_t& hot_x() { return G(int32_t, 0x49d7f0); }
int32_t& hot_y() { return G(int32_t, 0x49d7ec); }
uint8_t& trans() { return G(uint8_t, 0x49d800); }
uint8_t*& shape() { return G(uint8_t*, 0x45c358); }
uint8_t*& buf() { return G(uint8_t*, 0x45c354); }
uint8_t*& strip() { return G(uint8_t*, 0x45c35c); }
uint32_t& event() { return G(uint32_t, 0x49d7d4); }
const int32_t* screen() { return (const int32_t*)0x4a3be0; }
const uint32_t k_anim = 0x431100;

void cursor_rect(Rect* r) { *r = {mx(), my(), mx() + width() - 1, my() + height() - 1}; }
void show() { watcall(game::gnw_mouse_show_addr); }
void clip() { watcall(game::gnw_mouse_clip_addr); }

// The default arrow's 0 (black), 1 (white) and 15 (outline) made palette colours
uint32_t mouse_colorize_() {
    uint8_t* arrow = (uint8_t*)0x45c310;
    for (int k = 0; k < 0x40; k++) {
        if (arrow[k] == 0xf) arrow[k] = G(uint8_t, 0x49d38f);
        else if (arrow[k] == 1) arrow[k] = G(uint8_t, 0x497498);
        else if (arrow[k] == 0) arrow[k] = G(uint8_t, 0x495390);
    }
    return 0x40;
}

// A new shape (0 = the 8x8 arrow): the buffer resized when the size changes, the animation stopped, the
// top left moved so the hotspot stays where it was
int32_t mouse_set_shape_(uint8_t* s, int32_t w, int32_t h, int32_t p, int32_t hx, int32_t hy, uint8_t key) {
    if (!s) {
        s = (uint8_t*)0x45c310;
        w = h = p = 8;
        hx = hy = 1;
        key = G(uint8_t, 0x495390);
    }
    const int32_t was_hidden = hidden();
    if (!was_hidden && present()) {
        hidden() = 1;
        Rect r;
        watcall(game::gnw_mouse_get_rect_addr, u(&r));
        watcall(game::gnw_window_refresh_all_addr, u(&r));
    }
    if (w != width() || h != height()) {
        uint8_t* n = (uint8_t*)watcall(game::gnw_mem_malloc_addr, (uint32_t)(w * h));
        if (!n) {
            if (!was_hidden) show();
            return -1;
        }
        if (buf()) watcall(game::gnw_internal_free_addr, u(buf()));
        buf() = n;
    }
    shape() = s;
    width() = w;
    height() = h;
    pitch() = p;
    trans() = key;
    if (strip()) watcall(game::gnw_remove_ticker_addr, k_anim);
    strip() = 0;
    mx() += hot_x() - hx;
    hot_x() = hx;
    my() += hot_y() - hy;
    hot_y() = hy;
    clip();
    if (!was_hidden) show();
    drawn_x() = mx();
    drawn_y() = my();
    return 0;
}

// The arrow, the device, the cursor in the middle of the screen
int32_t mouse_init_() {
    present() = 0;
    G(int32_t, 0x49d7d0) = 0;
    hidden() = 1;
    watcall(game::gnw_mouse_colorize_addr);
    const uint32_t st[3] = {0, 0, 0};
    if ((int32_t)watcall_stack(game::gnw_mouse_set_shape_addr, 3, st, 0, 0, 0, 0) == -1) return -1;
    const uint32_t ok = watcall(game::gnw_mouse_device_acquire_addr);
    if (ok != 1) return -1;
    present() = (int32_t)ok;
    mx() = screen()[2] / 2;
    my() = screen()[3] / 2;
    drawn_x() = mx();
    drawn_y() = my();
    G(uint32_t, 0x49d7f4) = watcall(game::gnw_get_time_addr);
    return 0;
}
void mouse_exit_() {
    watcall(game::gnw_mouse_device_unacquire_addr);
    if (buf()) watcall(game::gnw_internal_free_addr, u(buf()));
    buf() = 0;
    if (strip()) watcall(game::gnw_remove_ticker_addr, k_anim);
    strip() = 0;
}

// The ticker: the next frame of the strip once its time is up
void mouse_anim_() {
    if (watcall(game::gnw_ticks_since_addr, G(uint32_t, 0x45c368)) < G(uint32_t, 0x49d7b0)) return;
    G(uint32_t, 0x45c368) = watcall(game::gnw_get_time_addr);
    int32_t& frame = G(int32_t, 0x49d7d8);
    if (++frame == G(int32_t, 0x49d7e8)) frame = 0;
    shape() = strip() + frame * width() * height();
    if (!hidden()) show();
}

// Draw it: the shape over what the windows have under it (unless the screen blit does the keying itself),
// clipped to the screen
void mouse_show_() {
    if (!present()) return;
    const uint32_t keyed = G(uint32_t, 0x49d7f8);
    if (!keyed || !hidden()) {
        watcall(game::gnw_win_get_mouse_buf_addr, u(buf()));
        uint8_t* dst = buf();
        int32_t at = 0, src = 0;
        for (int32_t y = 0; y < height(); y++, src += pitch())
            for (int32_t x = 0; x < width(); x++, at++) {
                const uint8_t c = shape()[src + x];
                if (c != trans()) dst[at] = c;
            }
    }
    int32_t sx, cw, sy, ch;
    if (mx() < screen()[0]) {
        sx = screen()[0] - mx();
        cw = width() - sx;
    } else if (mx() + width() - 1 > screen()[2]) {
        sx = 0;
        cw = screen()[2] - mx() + 1;
    } else {
        sx = 0;
        cw = width();
    }
    if (my() < screen()[1]) {
        sy = screen()[1] - my();
        ch = height() - sy;
    } else if (my() + height() - 1 > screen()[3]) {
        sy = 0;
        ch = screen()[3] - my() + 1;
    } else {
        sy = 0;
        ch = height();
    }
    if (G(uint32_t, 0x49d7f8) && hidden()) {
        const uint32_t st[10] = {u(shape()), (uint32_t)pitch(), (uint32_t)height(), (uint32_t)sx, (uint32_t)sy,
                                 (uint32_t)cw, (uint32_t)ch, (uint32_t)(mx() + sx), (uint32_t)(my() + sy), trans()};
        cdecl_call(G(uint32_t, 0x49d7f8), 10, st);
    } else {
        const uint32_t st[9] = {u(buf()), (uint32_t)width(), (uint32_t)height(), (uint32_t)sx, (uint32_t)sy,
                                (uint32_t)cw, (uint32_t)ch, (uint32_t)(mx() + sx), (uint32_t)(my() + sy)};
        cdecl_call(G(uint32_t, 0x49d7fc), 9, st);
    }
    hidden() = 0;
}
void mouse_hide_() {
    if (!present() || hidden()) return;
    Rect r;
    cursor_rect(&r);
    hidden() = 1;
    watcall(game::gnw_window_refresh_all_addr, u(&r));
}

// A move and the buttons: nothing new starts the idle clock; else the vcr records it, the buttons become
// an event (a second press within 250 ms of the last counts again), and a move redraws it
void mouse_simulate_input_(int32_t dx, int32_t dy, uint32_t buttons) {
    if (!present() || hidden()) return;
    uint32_t& held = G(uint32_t, 0x45c36c);
    if (!dx && !dy && buttons == held) {
        if (!held) {
            if (!G(uint32_t, 0x45c350)) {
                G(uint32_t, 0x49d7f4) = watcall(game::gnw_get_time_addr);
                G(uint32_t, 0x45c350) = 1;
            }
            event() = 0;
            held = 0;
            G(uint32_t, 0x49d7c4) = 0;
            return;
        }
    } else if (G(uint32_t, 0x45c530) == 0) {
        if (G(uint32_t, 0x45c52c) == 0xfff) watcall(game::gnw_vcr_dump_addr);
        uint32_t* e = (uint32_t*)(G(uint32_t, 0x45c528) + G(uint32_t, 0x45c52c) * 0x18);
        e[0] = 3;
        e[3] = (uint32_t)dx;
        e[4] = (uint32_t)dy;
        e[5] = buttons;
        e[1] = G(uint32_t, 0x45c534);
        G(uint32_t, 0x45c52c)++;
        e[2] = G(uint32_t, 0x45c538);
    }
    G(uint32_t, 0x45c350) = 0;
    held = buttons;
    const uint32_t last = G(uint32_t, 0x49d80c) = event();
    event() = 0;
    if (last & 5) {
        if (buttons & 1) {
            event() = 4;
            if (watcall(game::gnw_ticks_since_addr, G(uint32_t, 0x49d808)) > 0xfa) {
                event() |= 1;
                G(uint32_t, 0x49d808) = watcall(game::gnw_get_time_addr);
            }
        } else
            event() = 0x10;
    } else if (buttons & 1) {
        event() = 1;
        G(uint32_t, 0x49d808) = watcall(game::gnw_get_time_addr);
    }
    if (last & 0xa) {
        if (buttons & 2) {
            event() |= 8;
            if (watcall(game::gnw_ticks_since_addr, G(uint32_t, 0x49d804)) > 0xfa) {
                event() |= 2;
                G(uint32_t, 0x49d804) = watcall(game::gnw_get_time_addr);
            }
        } else
            event() |= 0x20;
    } else if (buttons & 2) {
        event() |= 2;
        G(uint32_t, 0x49d804) = watcall(game::gnw_get_time_addr);
    }
    G(uint32_t, 0x49d7c4) = event();
    if (dx || dy) {
        Rect r;
        cursor_rect(&r);
        mx() += (int16_t)dx;
        my() += (int16_t)dy;
        clip();
        watcall(game::gnw_window_refresh_all_addr, u(&r));
        show();
        drawn_x() = mx();
        drawn_y() = my();
    }
}

// Does the cursor's rectangle touch the rectangle; is the hotspot in it
int32_t mouse_in_(int32_t l, int32_t t, int32_t r, int32_t b) {
    if (!present()) return 0;
    return (mx() + width() > l) & (r >= mx()) & (my() + height() > t) & (b >= my());
}
int32_t mouse_click_in_(int32_t l, int32_t t, int32_t r, int32_t b) {
    if (!present()) return 0;
    const int32_t px = mx() + hot_x(), py = my() + hot_y();
    return (px >= l) & (px <= r) & (py >= t) & (py <= b);
}
int32_t mouse_get_position_(int32_t* px, int32_t* py) {
    *px = mx() + hot_x();
    return *py = my() + hot_y();
}
// The hotspot kept on the screen (the result: the top edge, or the hotspot's y if it didn't move)
int32_t mouse_clip_() {
    const int32_t* s = screen();
    const int32_t px = mx() + hot_x();
    if (px < s[0]) mx() = s[0] - hot_x();
    else if (px > s[2]) mx() = s[2] - hot_x();
    const int32_t py = my() + hot_y();
    if (py < s[1]) return my() = s[1] - hot_y();
    if (py > s[3]) return my() = s[3] - hot_y();
    return py;
}
int32_t mouse_set_position_(int32_t px, int32_t py) {
    mx() = px - hot_x();
    my() = py - hot_y();
    drawn_y() = my();
    drawn_x() = mx();
    return (int32_t)watcall(game::gnw_mouse_clip_addr);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(init) { (void)a; return (uint32_t)mouse_init_(); }
ADAPTER(exit) { (void)a; mouse_exit_(); return 0; }
ADAPTER(colorize) { (void)a; return mouse_colorize_(); }
ADAPTER(set_shape) {
    return (uint32_t)mouse_set_shape_((uint8_t*)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx,
                                      (int32_t)a.stack[0], (int32_t)a.stack[1], (uint8_t)a.stack[2]);
}
ADAPTER(anim) { (void)a; mouse_anim_(); return 0; }
ADAPTER(show) { (void)a; mouse_show_(); return 0; }
ADAPTER(hide) { (void)a; mouse_hide_(); return 0; }
ADAPTER(simulate_input) { mouse_simulate_input_((int32_t)a.eax, (int32_t)a.edx, a.ebx); return 0; }
ADAPTER(in) { return (uint32_t)mouse_in_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx); }
ADAPTER(click_in) { return (uint32_t)mouse_click_in_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx); }
ADAPTER(get_rect) { cursor_rect((Rect*)a.eax); return a.eax; }
ADAPTER(get_position) { return (uint32_t)mouse_get_position_((int32_t*)a.eax, (int32_t*)a.edx); }
ADAPTER(set_position) { return (uint32_t)mouse_set_position_((int32_t)a.eax, (int32_t)a.edx); }
ADAPTER(clip) { (void)a; return (uint32_t)mouse_clip_(); }
ADAPTER(get_buttons) { (void)a; return event(); }
ADAPTER(hidden) { (void)a; return (uint32_t)hidden(); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_buf(const WatcomArgs&, PortRegion* r, int) {        // the composited cursor
    if (!buf()) return 0;
    r[0] = {(void*)buf(), (uint32_t)(width() * height())};
    return 1;
}
// (the cursor composited, and the heap: drawing it goes through the windows' rect lists)
static int fp_shape(const WatcomArgs& a, PortRegion* r, int max) {
    const int n = fp_buf(a, r, max);
    return n + heap_footprint(a, r + n, max - n);
}
static int fp_rect(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, 16}; return 1; }
static int fp_position(const WatcomArgs& a, PortRegion* r, int) {
    r[0] = {(void*)a.eax, 4};
    r[1] = {(void*)a.edx, 4};
    return 2;
}

PORT_FN(gnw_mouse_init, init_in, 0, fp_shape, 0, 0x53, 0x51, 0x52, 0x31, 0xd2)
PORT_FN(gnw_mouse_exit, exit_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0xe8)
PORT_FN(gnw_mouse_colorize, colorize_in, 0, 0, 0, 0x52, 0x31, 0xc0, 0x8a, 0x90)
PORT_FN(gnw_mouse_set_shape, set_shape_in, 12, fp_shape, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_mouse_anim, anim_in, 0, fp_shape, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x55)
PORT_FN(gnw_mouse_show, show_in, 0, fp_shape, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_mouse_hide, hide_in, 0, fp_heap, PORT_VOID, 0x51, 0x56, 0x57, 0x83, 0xec)
PORT_FN(gnw_mouse_simulate_input, simulate_input_in, 0, fp_shape, PORT_VOID, 0x51, 0x56, 0x55, 0x83, 0xec)
PORT_FN(gnw_mouse_in, in_in, 0, 0, 0, 0x56, 0x57, 0x55, 0x89, 0xc6)
PORT_FN(gnw_mouse_click_in, click_in_in, 0, 0, 0, 0x56, 0x55, 0x89, 0xc6, 0x83)
PORT_FN(gnw_mouse_get_rect, get_rect_in, 0, fp_rect, 0, 0x53, 0x51, 0x52, 0x8b, 0x15)
PORT_FN(gnw_mouse_get_position, get_position_in, 0, fp_position, 0, 0x53, 0x56, 0x89, 0xc3, 0xa1)
PORT_FN(gnw_mouse_set_position, set_position_in, 0, 0, 0, 0x53, 0x8b, 0x1d, 0xf0, 0xd7)
PORT_FN(gnw_mouse_clip, clip_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x55, 0xa1)
PORT_FN(gnw_mouse_get_buttons, get_buttons_in, 0, 0, 0, 0xa1, 0xd4, 0xd7, 0x49, 0x00)
PORT_FN(gnw_mouse_hidden, hidden_in, 0, 0, 0, 0xa1, 0xb4, 0xd7, 0x49, 0x00)
