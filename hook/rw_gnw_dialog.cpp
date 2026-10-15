// bmport -- stage 2.2d: GNW's dialogs: a line of text asked for (a title, a field, Done and Cancel), yes or
// no, a message shown until Escape, the debug window (debug output pointed at it: each string appended,
// wrapped and scrolled) and the line editor the string dialog uses (typed into a field of a window, an
// underscore for the cursor).
//
//   Windows (0x44 bytes) as in rw_gnw_win.cpp: +0x08 the rectangle, +0x18 the width, +0x2c the pixels.
//   The current font's functions: 0x45c378 a string into a buffer, 0x45c37c the height, 0x45c380 a
//   string's width, 0x45c384 a glyph's width, 0x45c38c the spacing, 0x45c394 the widest glyph. GNW's
//   colours (15-bit, through the inverse table at 0x495390): 0x45c46c the background, 0x45c470/0x45c474
//   the bevels, 0x45c478 text, 0x45c47c the titles. The debug window: 0x45c300 its id (-1 none; its
//   Close button's release callback, 0x42fb1c, destroys it and puts the -1 back), 0x49d7ac/0x49d7a8 where
//   its next character goes (x, y).
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
struct Rect { int32_t l, t, r, b; };
struct Win {
    int32_t id;
    uint32_t flags;
    Rect rect;
    int32_t w, h;
    uint32_t color;
    int32_t tx, ty;
    uint8_t* buf;
    uint8_t* buttons;
    uint32_t last_button, x38;
    uint8_t* menu_bar;
    uint32_t blit;
};
int32_t& inited() { return G(int32_t, 0x45c468); }
int32_t& debug_win() { return G(int32_t, 0x45c300); }
int32_t& debug_x() { return G(int32_t, 0x49d7ac); }
int32_t& debug_y() { return G(int32_t, 0x49d7a8); }
uint8_t inv(uint32_t c15) { return G(uint8_t, 0x495390 + c15); }
uint8_t gnw_color(uint32_t which) { return inv(G(uint32_t, which)); }
// A colour argument: with bits 8-15 set, the low 16 bits are a GNW colour number (0x45c068's table)
uint32_t resolve(uint32_t c) {
    if (!(c & 0xff00)) return c;
    return (c & 0xffff0000) | inv(G(uint32_t, 0x45c068 + (c & 0xffff) * 4));
}
Win* get(uint32_t id) { return (Win*)watcall(game::gnw_window_get_window_addr, id); }
int32_t height() { return (int32_t)watcall(G(uint32_t, 0x45c37c)); }
int32_t width(uint32_t s) { return (int32_t)watcall(G(uint32_t, 0x45c380), s); }
int32_t widest() { return (int32_t)watcall(G(uint32_t, 0x45c394)); }
void to_buf(uint32_t at, uint32_t s, int32_t w, int32_t pitch, uint32_t color) {
    const uint32_t st[1] = {color};
    watcall_stack(G(uint32_t, 0x45c378), 1, st, at, s, (uint32_t)w, (uint32_t)pitch);
}
void buf_fill(uint32_t at, int32_t w, int32_t h, int32_t pitch, uint32_t color) {
    const uint32_t st[1] = {color};
    watcall_stack(game::gnw_buf_fill_addr, 1, st, at, (uint32_t)w, (uint32_t)h, (uint32_t)pitch);
}
int32_t create(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color, uint32_t flags) {
    const uint32_t st[2] = {color, flags};
    return (int32_t)watcall_stack(game::gnw_window_create_addr, 2, st, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
}
void window_fill(uint32_t id, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    const uint32_t st[2] = {(uint32_t)h, color};
    watcall_stack(game::gnw_window_fill_addr, 2, st, id, (uint32_t)x, (uint32_t)y, (uint32_t)w);
}
void shaded_box(uint32_t buf, int32_t pitch, int32_t l, int32_t t, int32_t r, int32_t b, uint32_t c1, uint32_t c2) {
    const uint32_t st[4] = {(uint32_t)r, (uint32_t)b, c1, c2};
    watcall_stack(game::gnw_draw_shaded_box_addr, 4, st, buf, (uint32_t)pitch, (uint32_t)l, (uint32_t)t);
}
// A text button that gives `key` when released (no enter/exit keys)
uint32_t text_button(uint32_t win, int32_t x, int32_t y, uint32_t key, uint32_t label) {
    const uint32_t st[5] = {0xffffffff, 0xffffffff, key, label, 0};
    return watcall_stack(game::gnw_button_create_text_addr, 5, st, win, (uint32_t)x, (uint32_t)y, 0xffffffff);
}
uint32_t get_input() { return watcall(game::gnw_get_input_addr); }
// The editor's text shown: from (x, y) of the window, w wide and h high (the rectangle one wider and one
// higher than that)
void show_field(Win* w, int32_t x, int32_t y, int32_t tw, int32_t h) {
    Rect r;
    r.l = w->rect.l + x;
    r.t = w->rect.t + y;
    r.r = r.l + tw;
    r.b = r.t + h;
    watcall(game::gnw_win_refresh_addr, u(w), u(&r), 0);
}

// ---- the dialogs ---------------------------------------------------------------------------------------
// A string asked for at (x, y): the title, a field for `length` characters, "Done" (Enter) and "Cancel"
// (Escape) under it. The line editor's answer: 0 entered, -1 cancelled (-1 too when it can't open).
int32_t win_get_str_(uint32_t dest, int32_t length, uint32_t title, int32_t x, int32_t y) {
    if (!inited()) return -1;
    int32_t w = width(title) + 12;
    if (w < widest() * (length + 1)) w = (length + 1) * widest();   // (the widest glyph asked for again)
    w += 16;
    if (w < 0xa0) w = 0xa0;
    const int32_t wh = height() * 5 + 16;
    const int32_t win = create(x, y, w, wh, 0x100, 0x14);
    if (win == -1) return -1;
    watcall(game::gnw_window_draw_border_addr, (uint32_t)win);
    const uint32_t buf = u(get((uint32_t)win)->buf);
    {   // the field: (14, height + 14), w - 28 by height + 2, in the background colour
        const uint32_t paper = gnw_color(0x45c46c);
        const int32_t fh = height() + 2;
        const uint32_t at = (uint32_t)((height() + 14) * w) + buf + 14;
        buf_fill(at, w - 28, fh, w, paper);
    }
    to_buf(buf + (uint32_t)(w * 8) + 8, title, w, w, gnw_color(0x45c47c));
    {   // its bevel, from (14, height + 14) to (w - 14, 2 * height + 16)
        const uint32_t c2 = gnw_color(0x45c470), c1 = gnw_color(0x45c474);
        const int32_t b = height() * 2 + 16;
        const int32_t t = height() + 14;
        shaded_box(buf, w, 14, t, w - 14, b, c1, c2);
    }
    const int32_t by = wh - 8;
    const int32_t bx = w / 2;
    text_button((uint32_t)win, bx - 0x48, by - height() - 6, 0xd, 0x45aab4);     // "Done"
    text_button((uint32_t)win, bx + 8, by - height() - 6, 0x1b, 0x45aabc);       // "Cancel"
    watcall(game::gnw_window_refresh_addr, (uint32_t)win);
    // the editor in the field: (16, height + 16), text in 0x45c478 on the background
    const uint32_t paper = gnw_color(0x45c46c), ink = gnw_color(0x45c478);
    const uint32_t st[3] = {(uint32_t)(height() + 16), ink, paper};
    const uint32_t r = watcall_stack(game::gnw_win_input_str_addr, 3, st, (uint32_t)win, dest, (uint32_t)length, 16);
    watcall(game::gnw_window_destroy_addr, (uint32_t)win);
    return (int32_t)r;
}

// A question at (x, y) in `color`, "Yes" and "No" under it. 1 for y, Y, Enter or Space; 0 for n, N or
// Escape (-1 when it can't open)
int32_t win_yes_no_(uint32_t q, int32_t x, int32_t y, uint32_t color) {
    if (!inited()) return -1;
    const int32_t wh = height() * 3 + 16;
    int32_t w = width(q) + 16;
    if (w < 0x90) w = 0x90;
    w += 16;
    const int32_t win = create(x, y, w, wh, 0x100, 0x14);
    if (win == -1) return -1;
    watcall(game::gnw_window_draw_border_addr, (uint32_t)win);
    const uint32_t buf = u(get((uint32_t)win)->buf);
    to_buf(buf + (uint32_t)(w * 8) + 16, q, w, w, resolve(color));
    const int32_t by = wh - 8;
    const int32_t bx = w / 2;
    text_button((uint32_t)win, bx - 0x40, by - height() - 6, 'y', 0x45aac4);     // "Yes"
    text_button((uint32_t)win, bx + 0x10, by - height() - 6, 'n', 0x45aac8);     // "No"
    watcall(game::gnw_window_refresh_addr, (uint32_t)win);
    int32_t r;
    for (;;) {
        const uint32_t key = get_input();
        if (key == 0x1b || key == 'n' || key == 'N') { r = 0; break; }
        if (key == 0xd || key == ' ' || key == 'y' || key == 'Y') { r = 1; break; }
    }
    watcall(game::gnw_window_destroy_addr, (uint32_t)win);
    return r;
}

// A message at (x, y) in `color` and a "Done" button, until Escape: 0 (-1 when it can't open)
int32_t win_msg_(uint32_t msg, int32_t x, int32_t y, uint32_t color) {
    if (!inited()) return -1;
    const int32_t wh = height() * 3 + 16;
    int32_t w = width(msg) + 16;
    if (w < 0x50) w = 0x50;
    w += 16;
    const int32_t win = create(x, y, w, wh, 0x100, 0x14);
    if (win == -1) return -1;
    watcall(game::gnw_window_draw_border_addr, (uint32_t)win);
    const uint32_t buf = u(get((uint32_t)win)->buf);
    to_buf((uint32_t)(w * 8 + 16) + buf, msg, w, w, resolve(color));
    const int32_t by = wh - 8 - height() - 6;
    text_button((uint32_t)win, w / 2 - 0x20, by, 0x1b, 0x45aab4);                // "Done"
    watcall(game::gnw_window_refresh_addr, (uint32_t)win);
    while (get_input() != 0x1b) {}
    watcall(game::gnw_window_destroy_addr, (uint32_t)win);
    return 0;
}

// Debug output into GNW's debug window, made the first time: 300 x 192 at (80, 80), on top, "Debug" in a
// title bar that drags it, a text area 282 x 135 at (9, 26), "Close". Each character goes at the next place
// (a new line for '\n' or when it would pass x 291); a line that won't fit above y 160 scrolls the area up a
// line and clears the bottom one. 0 (-1 when GNW isn't up or the window can't be made).
int32_t win_debug_(const uint8_t* s) {
    if (!inited()) return -1;
    const int32_t h = height();
    if (debug_win() == -1) {
        debug_win() = create(0x50, 0x50, 0x12c, 0xc0, 0x100, 4);
        if (debug_win() == -1) return -1;
        watcall(game::gnw_window_draw_border_addr, (uint32_t)debug_win());
        const uint32_t buf = u(get((uint32_t)debug_win())->buf);
        window_fill((uint32_t)debug_win(), 8, 8, 0x11c, h, 0x101);
        const int32_t tx = (0x12c - width(0x45aacc)) / 2;                       // "Debug"
        const uint32_t st[2] = {8, 0x2000104};
        watcall_stack(game::gnw_window_draw_text_addr, 2, st, (uint32_t)debug_win(), 0x45aacc, 0, (uint32_t)tx);
        shaded_box(buf, 0x12c, 8, 8, 0x123, h + 8, gnw_color(0x45c474), gnw_color(0x45c470));
        window_fill((uint32_t)debug_win(), 9, 0x1a, 0x11a, 0x87, 0x101);
        shaded_box(buf, 0x12c, 8, 0x19, 0x123, h + 0x91, gnw_color(0x45c474), gnw_color(0x45c470));
        debug_x() = 9;
        debug_y() = 0x1a;
        const int32_t cx = (0x12c - width(0x45aad4)) / 2;                       // "Close"
        const uint32_t close = text_button((uint32_t)debug_win(), cx, 0xb8 - h - 6, 0xffffffff, 0x45aad4);
        const uint32_t cb[1] = {0x42fb1c};
        watcall_stack(game::gnw_button_set_mouse_callbacks_addr, 1, cb, close, 0, 0, 0);
        const uint32_t bar[9] = {(uint32_t)h, 0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff, 0, 0, 0, 0x10};
        watcall_stack(game::gnw_button_create_addr, 9, bar, (uint32_t)debug_win(), 8, 8, 0x11c);
    }
    uint8_t ch[2];
    ch[1] = 0;
    if (*s) {
        const int32_t rows = 0x85 - h;
        const int32_t step = h * 0x12c;
        do {
            const int32_t cw = (int32_t)watcall(G(uint32_t, 0x45c384), *s, u(s));
            if (*s == '\n' || cw + debug_x() > 0x123) {
                debug_x() = 9;
                debug_y() = debug_y() + h;
            }
            while (0xa0 - debug_y() < h) {
                const uint32_t area = u(get((uint32_t)debug_win())->buf) + 0x1e81;   // (9, 26)
                const uint32_t st[6] = {area + (uint32_t)step, 0x11a, (uint32_t)rows, 0x12c, area, 0x12c};
                cdecl_call(game::gnw_buf_to_buf_addr, 6, st);
                debug_y() = debug_y() - h;
                window_fill((uint32_t)debug_win(), 9, debug_y(), 0x11a, h, 0x101);
            }
            if (*s != '\n') {
                ch[0] = *s;
                const uint32_t st[2] = {(uint32_t)debug_y(), 0x2000104};
                watcall_stack(game::gnw_window_draw_text_addr, 2, st, (uint32_t)debug_win(), u(ch), 0, (uint32_t)debug_x());
                debug_x() = debug_x() + (int32_t)watcall(G(uint32_t, 0x45c38c)) + cw;
            }
            s++;
        } while (*s);
    }
    watcall(game::gnw_window_refresh_addr, (uint32_t)debug_win());
    return 0;
}

// The line editor: dest (up to `max` characters, what's there already kept) typed into window `id` at
// (x, y), in `ink` on `paper`, an underscore after it. Characters 1-255 add one (ignored when full);
// Backspace takes one away -- the first key, if it's Backspace, clears the lot; Enter ends it (0); Escape
// too (-1). The cursor is taken off dest at the end.
int32_t win_input_str_(uint32_t id, uint8_t* dest, int32_t max, int32_t x, int32_t y, uint32_t ink, uint32_t paper) {
    Win* w = get(id);                   // (no check that the window exists, or that GNW is up)
    const uint32_t at = u(w->buf) + (uint32_t)x + (uint32_t)(y * w->w);
    int32_t first = 1;
    const int32_t h = height();
    int32_t i = (int32_t)strlen((const char*)dest);
    dest[i] = '_';
    dest[i + 1] = 0;
    int32_t tw = width(u(dest));
    buf_fill(at, tw, h, w->w, paper);
    to_buf(at, u(dest), tw, w->w, ink);
    show_field(w, x, y, tw, h);
    while (i <= max) {                  // (already longer than max: straight out, 0)
        const int32_t key = (int32_t)get_input();
        if (key == -1) continue;
        if (key == 0x1b) {
            dest[i] = 0;
            return -1;
        }
        if (key == 8) {
            if (i <= 0) continue;
            tw = width(u(dest));        // (the width before: cleared and drawn over)
            if (first) {
                buf_fill(at, tw, h, w->w, paper);
                show_field(w, x, y, tw, h);
                dest[0] = '_';
                dest[1] = 0;
                i = 1;
            } else {
                dest[i - 1] = '_';
                dest[i] = ' ';
            }
            buf_fill(at, tw, h, w->w, paper);
            to_buf(at, u(dest), tw, w->w, ink);
            show_field(w, x, y, tw, h);
            dest[i] = 0;
            i--;
            first = 0;
            continue;
        }
        if (key == 0xd) break;
        if (i == max) continue;
        if (key <= 0 || key >= 0x100) continue;
        dest[i] = (uint8_t)key;
        dest[i + 1] = '_';
        dest[i + 2] = 0;
        tw = width(u(dest));
        buf_fill(at, tw, h, w->w, paper);
        to_buf(at, u(dest), tw, w->w, ink);
        show_field(w, x, y, tw, h);
        first = 0;
        i++;
    }
    dest[i] = 0;
    return 0;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(get_str) { return (uint32_t)win_get_str_(a.eax, (int32_t)a.edx, a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0]); }
ADAPTER(yes_no) { return (uint32_t)win_yes_no_(a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx); }
ADAPTER(msg) { return (uint32_t)win_msg_(a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx); }
ADAPTER(debug) { return (uint32_t)win_debug_((const uint8_t*)a.eax); }
ADAPTER(input_str) {
    return (uint32_t)win_input_str_(a.eax, (uint8_t*)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0], a.stack[1],
                                    a.stack[2]);
}

// The debug window's Close button (its release callback): the window gone, none open
ADAPTER(debug_close) {
    (void)a;
    watcall(game::gnw_window_destroy_addr, G(uint32_t, 0x45c300), 0xffffffff);
    G(int32_t, 0x45c300) = -1;
    return 0;
}
}  // namespace

// (all open windows and wait on get_input, or are debug output: not shadowed)
PORT_FN(gnw_win_get_str, get_str_in, 4, 0, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_win_yes_no, yes_no_in, 0, 0, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_win_msg, msg_in, 0, 0, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_win_debug, debug_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_win_input_str, input_str_in, 0xc, 0, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_win_debug_close, debug_close_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0xa1, 0x00, 0xc3, 0x45, 0x00)
