// bmport -- stage 2.2d: GNW's modal list box: a window with a title, up to 10 rows of a list of strings (fewer
// when the window can't be made), up/down arrows, a scroll bar with a thumb, and a Done button; it loops on
// get_input until a row is chosen (with no callback) or Escape / Done.
//
//   Keys: the mouse over row i gives 0x200+i (moves the highlight there); a press on any row (0x400+i) and
//   Return choose the highlighted row (with a callback: it is called (list, index) and the loop goes on;
//   without: the window closes and the index is returned). Up/Down (0x148/0x150, also the arrow buttons)
//   move the highlight, scrolling at the ends; PgUp/PgDn (0x149/0x151, also a click above/below the thumb)
//   a page; Home/End (0x147/0x14f) the first/last page; a letter (only when the list scrolls) jumps to the
//   first string starting with it. Escape (0x1b, the Done button) closes and returns -1.
//
//   0x45c468 GNW set up; 0x45c378/0x45c37c/0x45c380 the font's draw-into-buffer, height and string width;
//   0x45c46c-0x45c478 GNW's colours (15-bit, through the inverse table at 0x495390); 0x45c068 the colour
//   table a colour argument with bits 8-15 set picks from. 0x45aaac/0x45aab0/0x45aab4 the button labels.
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
};
uint8_t inv(uint32_t c15) { return G(uint8_t, 0x495390 + c15); }
uint8_t gnw_color(uint32_t which) { return inv(G(uint32_t, which)); }
int32_t fh() { return (int32_t)watcall(G(uint32_t, 0x45c37c)); }
int32_t str_width(uint32_t s) { return (int32_t)watcall(G(uint32_t, 0x45c380), s); }
int32_t imul(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
void to_buf(uint8_t* buf, uint32_t s, int32_t w, int32_t pitch, uint32_t c) {
    const uint32_t st[1] = {c};
    watcall_stack(G(uint32_t, 0x45c378), 1, st, u(buf), s, (uint32_t)w, (uint32_t)pitch);
}
void fill(uint8_t* buf, int32_t w, int32_t h, int32_t pitch, uint32_t c) {
    const uint32_t st[1] = {c};
    watcall_stack(game::gnw_buf_fill_addr, 1, st, u(buf), (uint32_t)w, (uint32_t)h, (uint32_t)pitch);
}
void lighten(uint8_t* buf, int32_t w, int32_t h, int32_t pitch) {
    watcall(game::gnw_lighten_buf_addr, u(buf), (uint32_t)w, (uint32_t)h, (uint32_t)pitch);
}
void shaded(uint8_t* buf, int32_t pitch, int32_t l, int32_t t, int32_t r, int32_t b, uint32_t c1, uint32_t c2) {
    const uint32_t st[4] = {(uint32_t)r, (uint32_t)b, c1, c2};
    watcall_stack(game::gnw_draw_shaded_box_addr, 4, st, u(buf), (uint32_t)pitch, (uint32_t)l, (uint32_t)t);
}
void text(int32_t id, uint32_t* strs, int32_t n, int32_t w, int32_t x, int32_t y, uint32_t c) {
    const uint32_t st[3] = {(uint32_t)x, (uint32_t)y, c};
    watcall_stack(game::gnw_win_text_addr, 3, st, (uint32_t)id, u(strs), (uint32_t)n, (uint32_t)w);
}
void text_button(int32_t id, int32_t x, int32_t y, uint32_t s0, uint32_t s1, uint32_t s2, uint32_t label) {
    const uint32_t st[5] = {s0, s1, s2, label, 0};
    watcall_stack(game::gnw_button_create_text_addr, 5, st, (uint32_t)id, (uint32_t)x, (uint32_t)y, 0xffffffff);
}
void button(int32_t id, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t enter, uint32_t exit, uint32_t down,
            uint32_t up, uint32_t flags) {
    const uint32_t st[9] = {(uint32_t)h, enter, exit, down, up, 0, 0, 0, flags};
    watcall_stack(game::gnw_button_create_addr, 9, st, (uint32_t)id, (uint32_t)x, (uint32_t)y, (uint32_t)w);
}
void refresh(Win* w, const Rect* r) { watcall(game::gnw_win_refresh_addr, u(w), u(r), 0); }

// The list box at (x, y): `title`, `count` strings at `list`, `cb` (list, index) called on a choice (0: a
// choice closes the box), the strings' colour, the string to start highlighted. The chosen index, else -1.
int32_t win_list_select_at_(uint32_t title, uint32_t* list, int32_t count, uint32_t cb, int32_t x, int32_t y,
                            uint32_t color, int32_t start) {
    int32_t chosen = -1;
    int32_t prev = -1;   // the row highlighted before the last move (-1 none yet; never reset after)
    if (!G(int32_t, 0x45c468)) return -1;
    int32_t text_w = (int32_t)watcall(game::gnw_win_width_needed_addr, u(list), (uint32_t)count);
    int32_t w = text_w + 16;
    const int32_t tw = str_width(title);
    if (tw > w) {   // a title wider than the list widens the list by the difference
        text_w += tw - w;
        w = tw;
    }
    w += 20;
    // 10 rows in a window 13 font lines tall; while it can't be made, one row fewer, down to 6 rows
    int32_t rows = 10, lines = 13, h, id;
    for (;;) {
        h = fh() * lines + 0x16;
        const uint32_t st[2] = {0x100, 0x14};
        id = (int32_t)watcall_stack(game::gnw_window_create_addr, 2, st, (uint32_t)x, (uint32_t)y, (uint32_t)w,
                                    (uint32_t)h);
        if (id != -1) break;
        rows--;
        lines--;
        if (lines <= 8) break;
    }
    if (id == -1) return -1;
    Win* win = (Win*)watcall(game::gnw_window_get_window_addr, (uint32_t)id);
    Rect* wr = &win->rect;
    uint8_t* buf = win->buf;
    {
        const uint32_t st[3] = {(uint32_t)(w - 1), (uint32_t)(h - 1), inv(0)};
        watcall_stack(game::gnw_draw_box_addr, 3, st, u(buf), (uint32_t)w, 0, 0);
    }
    shaded(buf, w, 1, 1, w - 2, h - 2, gnw_color(0x45c470), gnw_color(0x45c474));
    // the title, centred on pixel row 8, on a bar
    int32_t title_at = w * 8 + w / 2;
    title_at -= str_width(title) / 2;
    {
        const int32_t bar_h = fh() + 3;
        fill(buf + w * 5 + 5, w - 11, bar_h, w, gnw_color(0x45c46c));
    }
    to_buf(buf + title_at, title, w, w, gnw_color(0x45c478) | 0x10000);
    shaded(buf, w, 5, 5, w - 6, fh() + 8, gnw_color(0x45c474), gnw_color(0x45c470));
    // the list area: rows from `top`, 8 in
    const int32_t top = fh() + 16;
    const int32_t bottom = top + fh() * rows;
    uint8_t* area = buf + 8 + top * w;
    const int32_t tx = 8;
    fill(area - 3 - w * 2, text_w + 6, bottom - top + 2, w, gnw_color(0x45c46c));
    int32_t first = start;   // the string in the top row
    if (first < 0 || first >= count) first = 0;
    int32_t sel;             // the highlighted row
    if (count - first < rows) {
        int32_t f = count - rows;
        if (f < 0) f = 0;
        sel = first - f;
        first = f;
    } else {
        sel = 0;
    }
    text(id, list + first, count < rows ? count : rows, text_w, tx, top, color | 0x2000000);
    {
        const int32_t lh = fh();
        lighten(area + imul(imul(fh(), sel), w), text_w, lh, w);
    }
    shaded(buf, w, 5, top - 3, text_w + 10, bottom, gnw_color(0x45c474), gnw_color(0x45c470));
    const int32_t arrow_x = w - 25;
    text_button(id, arrow_x, top - 3, 0xffffffff, 0x148, 0xffffffff, 0x45aaac);
    text_button(id, arrow_x, bottom - fh() - 5, 0xffffffff, 0x150, 0xffffffff, 0x45aab0);
    text_button(id, w / 2 - 32, h - 8 - fh() - 6, 0xffffffff, 0xffffffff, 0x1b, 0x45aab4);
    // the scroll bar (one button giving 0x800 on a press) and its 14x14 thumb at the top. They are made
    // even when the list fits, and the thumb then never moves.
    const int32_t bar_x = w - 21;
    int32_t thumb_y = fh() + top + 7;
    const int32_t thumb_h = 14;
    const int32_t bar_h = bottom - thumb_y;
    {
        uint8_t* thumb_buf = buf + bar_x + thumb_y * w;
        fill(thumb_buf, 15, bar_h - fh() - 8, w, gnw_color(0x45c46c));
        button(id, bar_x, thumb_y, 15, bar_h - fh() - 8, 0xffffffff, 0xffffffff, 0x800, 0xffffffff, 0);
        shaded(buf, w, bar_x - 1, thumb_y - 1, bar_x + 15, bottom - fh() - 9, gnw_color(0x45c474),
               gnw_color(0x45c470));
        shaded(buf, w, bar_x, thumb_y, bar_x + 14, thumb_y + 14, gnw_color(0x45c470), gnw_color(0x45c474));
        lighten(thumb_buf, 14, 14, w);
    }
    // a button per row (also rows past the end of a short list), and the title bar drags the window
    for (int32_t i = 0; i < rows; i++) {
        const int32_t lh = fh();
        button(id, 8, top + imul(fh(), i), text_w, lh, 0x200 + i, 0xffffffff, 0x400 + i, 0xffffffff, 0);
    }
    button(id, 0, 0, w, fh() + 8, 0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff, 0x10);
    watcall(game::gnw_window_refresh_addr, (uint32_t)id);

    const int32_t thumb_size = thumb_h + 1;
    uint8_t* bar_buf = buf + bar_x;
    const int32_t list_h = bottom - top;
    const int32_t last_first = count - rows;
    const int32_t thumb_r = bar_x + thumb_h;
    const uint32_t text_color = color | 0x2000000;
    const uint32_t color_ofs = (color & 0xffff) << 2;
    const uint32_t color_hi = color & 0xffff0000;
    const int32_t last = count - 1;
    const int32_t last_row = rows - 1;
    const int32_t hover_end = rows + 0x200;
    const int32_t press_end = rows + 0x400;
    Rect r;
    for (;;) {
        const int32_t key = (int32_t)watcall(game::gnw_get_input_addr);
        int32_t mx, my;
        watcall(game::gnw_mouse_get_position_addr, u(&mx), u(&my));
        if (key == 0xd || (key >= 0x400 && key < press_end)) {
            // a press on any row chooses the highlighted one, not the row pressed
            if (sel == -1) continue;
            chosen = first + sel;
            if (chosen < count) {
                if (!cb) goto done;
                watcall(cb, u(list), (uint32_t)chosen, (uint32_t)key, (uint32_t)key);
            }
            chosen = -1;
            continue;
        }
        int32_t k = key;
        if (k == 0x800) {   // the scroll bar: above the thumb a page up, below it a page down
            if (thumb_y + wr->t > my) {
                k = 0x149;
            } else {
                if (thumb_y + thumb_h + wr->t >= my) continue;
                k = 0x151;
            }
        }
        if (k == 0x1b) goto done;
        // k becomes -3 when the highlight moved (from `prev` to `sel`), -4 when the list scrolled
        if (k >= 0x200 && k < hover_end) {
            k -= 0x200;
            // (the row against the count, not first + row: rows past the end only exist when first is 0)
            if (k == sel || k >= count) continue;
            prev = sel;
            sel = k;
            k = -3;
        } else {
            switch ((uint32_t)(k - 0x147)) {
            case 0:   // Home
                if (first > 0) {
                    k = -4;
                    first = 0;
                }
                break;
            case 1:   // Up
                if (sel > 0) {
                    k = -3;
                    prev = sel;
                    sel--;
                } else if (first > 0) {
                    k = -4;
                    first--;
                }
                break;
            case 2:   // PgUp (the highlighted row stays where it is on screen)
                if (first > 0) {
                    first -= rows;
                    if (first < 0) first = 0;
                    k = -4;
                }
                break;
            case 8:   // End
                if (first < last_first) {
                    k = -4;
                    first = last_first;
                }
                break;
            case 9:   // Down
                if (sel < last_row && sel < last) {
                    k = -3;
                    prev = sel;
                    sel++;
                } else if (rows + first < count) {
                    k = -4;
                    first++;
                }
                break;
            case 10:   // PgDn
                if (first < last_first) {
                    first += rows;
                    if (first > last_first) first = last_first;
                    k = -4;
                }
                break;
            default:   // a letter, only when the list scrolls: the first string starting with it
                if (count > rows && ((k >= 'a' && k <= 'z') || (k >= 'A' && k <= 'Z'))) {
                    const int32_t f = (int32_t)watcall(game::gnw_find_first_letter_addr, (uint32_t)k, u(list),
                                                       (uint32_t)count, (uint32_t)k);
                    k = f;
                    if (f != -1) {
                        first = f;
                        if (f > last_first) first = last_first;
                        sel = f - first;
                        k = -4;
                    }
                }
                break;
            }
        }
        if (k == -4) {   // redraw the rows, the highlight and the thumb
            fill(area, text_w, list_h, w, gnw_color(0x45c46c));
            text(id, list + first, count < rows ? count : rows, text_w, tx, top, text_color);
            {
                const int32_t lh = fh();
                lighten(area + imul(imul(fh(), sel), w), text_w, lh, w);
            }
            if (count > rows) {
                // the old thumb is cleared 15x15, the new one drawn 15x15 (box to +14) and lightened 14x14
                fill(bar_buf + imul(thumb_y, w), thumb_size, thumb_size, w, gnw_color(0x45c46c));
                const int32_t span = list_h - fh() * 2 - 16 - thumb_h - 1;
                const int32_t q = imul(span, first) / last_first;
                thumb_y = fh() + top + 7 + q;
                shaded(buf, w, bar_x, thumb_y, thumb_r, thumb_y + thumb_h, gnw_color(0x45c470),
                       gnw_color(0x45c474));
                lighten(bar_buf + imul(thumb_y, w), thumb_h, thumb_h, w);
            }
            refresh(win, wr);
            continue;
        }
        if (k != -3) continue;
        // the highlight moved: redraw the old row plain and lighten the new one, refreshing each row
        r.l = wr->l + tx;
        r.r = r.l + text_w;
        if (prev != -1) {
            r.t = wr->t + top + imul(fh(), prev);
            r.b = r.t + fh();
            {
                const int32_t lh = fh();
                fill(area + imul(imul(fh(), prev), w), text_w, lh, w, gnw_color(0x45c46c));
            }
            // the colour resolved as win_text does (bits 8-15: a GNW colour number) but without 0x2000000,
            // and the string drawn with the whole window's width as its limit
            const uint32_t c = (color & 0xff00) ? (inv(G(uint32_t, 0x45c068 + color_ofs)) | color_hi) : color;
            const uint32_t s = list[prev + first];
            to_buf(area + imul(imul(fh(), prev), w), s, w, w, c);
            refresh(win, &r);
        }
        if (sel == -1) continue;
        r.t = wr->t + top + imul(fh(), sel);
        r.b = r.t + fh();
        {
            const int32_t lh = fh();
            lighten(area + imul(imul(fh(), sel), w), text_w, lh, w);
        }
        refresh(win, &r);
    }
done:
    watcall(game::gnw_window_destroy_addr, (uint32_t)id);
    return chosen;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
// list_select: list_select_at with the highlight starting on string 0
ADAPTER(list_select) {
    const uint32_t st[4] = {a.stack[0], a.stack[1], a.stack[2], 0};
    return watcall_stack(game::gnw_win_list_select_at_addr, 4, st, a.eax, a.edx, a.ebx, a.ecx);
}
ADAPTER(list_select_at) {
    return (uint32_t)win_list_select_at_(a.eax, (uint32_t*)a.edx, (int32_t)a.ebx, a.ecx, (int32_t)a.stack[0],
                                         (int32_t)a.stack[1], a.stack[2], (int32_t)a.stack[3]);
}

}  // namespace

PORT_FN(gnw_win_list_select, list_select_in, 0xc, 0, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x6a, 0x00)
PORT_FN(gnw_win_list_select_at, list_select_at_in, 0x10, 0, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x81, 0xec)
