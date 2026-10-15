// bmport -- stage 2.2d: GNW's pull-down menus: one made (a window listing the items), one run (the item
// under the mouse lightened, the arrow keys, Enter and Escape, a click; in a menu bar, Left/Right and a click
// on another title move to the next menu), and a menu bar's menu opened from its key; the widest item and the
// first item starting with a letter.
//
//   A menu bar (0x23c bytes, a window's +0x3c): its window, its rectangle (l, t, r, b), how many menus (15 at
//   most), the menus, its colours (+0x234 text, +0x238 background; GNW colour numbers allowed). A menu (0x24
//   bytes, from +0x18): its title's rectangle on the bar, its key (+0x10), how many items (+0x14), the items
//   (+0x18, strings; an empty one is a rule), its colours (+0x1c text, +0x20 background).
//   A pull-down window: the items' widest + 4 wide, a font height per item + 16 high, the items from (2, 8),
//   a dark outline and a frame in the text colour. 0x45c304 the menu bar being run (one at a time).
//   An open menu answers the item (-1 none), or -2 - k to move to the bar's menu k.
#include "bmport.h"
#include "game_api.h"
#include "port.h"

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
struct Menu {
    Rect rect;
    uint32_t key;
    int32_t n;
    const uint32_t* items;
    uint32_t fg, bg;
};
struct MenuBar {
    int32_t win;
    Rect rect;
    int32_t n;
    Menu menus[15];
    uint32_t fg, bg;
};
static_assert(sizeof(Menu) == 0x24 && sizeof(MenuBar) == 0x23c, "menu layout");

uint8_t inv(uint32_t c15) { return G(uint8_t, 0x495390 + c15); }
// A colour argument: with bits 8-15 set, the low 16 bits are a GNW colour number (0x45c068's table)
uint32_t resolve(uint32_t c) {
    if (!(c & 0xff00)) return c;
    return (c & 0xffff0000) | inv(G(uint32_t, 0x45c068 + (c & 0xffff) * 4));
}
Win* get(uint32_t id) { return (Win*)watcall(game::gnw_window_get_window_addr, id); }
uint32_t height() { return watcall(G(uint32_t, 0x45c37c)); }
uint32_t click_in(int32_t l, int32_t t, int32_t r, int32_t b) {
    return watcall(game::gnw_mouse_click_in_addr, (uint32_t)l, (uint32_t)t, (uint32_t)r, (uint32_t)b);
}
void mouse_pos(int32_t* x, int32_t* y) { watcall(game::gnw_mouse_get_position_addr, u(x), u(y)); }
uint32_t buttons() { return watcall(game::gnw_mouse_get_buttons_addr); }
int32_t get_input() { return (int32_t)watcall(game::gnw_get_input_addr); }

// The widest of n strings in the current font (0 for none)
int32_t win_width_needed_(const uint32_t* items, int32_t n) {
    int32_t widest = 0;
    for (int32_t i = 0; i < n; i++) {
        const int32_t w = (int32_t)watcall(G(uint32_t, 0x45c380), items[i]);
        if (w > widest) widest = w;
    }
    return widest;
}
// The first of n strings starting with this letter, either case (-1 none). A capital is lowered first; the
// other case is always the code 0x20 below, so a non-letter also matches the character 0x20 below it.
int32_t find_first_letter_(uint32_t c, const uint32_t* items, int32_t n) {
    if ((int32_t)c >= 'A' && (int32_t)c <= 'Z') c += 0x20;
    for (int32_t i = 0; i < n; i++) {
        const uint32_t first = *(const uint8_t*)items[i];
        if (first == c || first == c - 0x20) return i;
    }
    return -1;
}

// The pull-down window at (x, y), its background `bg` (flags 0x14), the items in `fg`, outlined; shown, and
// its rectangle in *out. The window, or -1 (too small, or no window).
int32_t create_pull_down_(const uint32_t* items, int32_t n, int32_t x, int32_t y, uint32_t fg, uint32_t bg,
                          Rect* out) {
    const int32_t wh = (int32_t)height() * n + 16;
    const int32_t ww = (int32_t)watcall(game::gnw_win_width_needed_addr, u(items), (uint32_t)n) + 4;
    if (wh < 2 || ww < 2) return -1;
    const uint32_t cs[2] = {bg, 0x14};
    const int32_t id = (int32_t)watcall_stack(game::gnw_window_create_addr, 2, cs, (uint32_t)x, (uint32_t)y,
                                              (uint32_t)ww, (uint32_t)wh);
    if (id == -1) return -1;
    const uint32_t ts[3] = {2, 8, fg};
    watcall_stack(game::gnw_win_text_addr, 3, ts, (uint32_t)id, u(items), (uint32_t)n, (uint32_t)(ww - 4));
    const uint32_t r1[2] = {(uint32_t)(wh - 1), inv(0)};
    watcall_stack(game::gnw_window_draw_rect_addr, 2, r1, (uint32_t)id, 0, 0, (uint32_t)(ww - 1));
    const uint32_t r2[2] = {(uint32_t)(wh - 2), fg};
    watcall_stack(game::gnw_window_draw_rect_addr, 2, r2, (uint32_t)id, 1, 1, (uint32_t)(ww - 2));
    watcall(game::gnw_window_refresh_addr, (uint32_t)id);
    watcall(game::gnw_window_get_rect_addr, (uint32_t)id, u(out));
    return id;
}

// Menu j's title on the bar with the bar's two colours swapped (once on opening, again on closing)
void swap_title(const MenuBar* bar, int32_t j) {
    uint8_t* const buf = get((uint32_t)bar->win)->buf;
    const Rect& m = bar->menus[j].rect;
    const int32_t l = m.l, t = m.t;
    const int32_t h = m.b - t + 1, w = m.r - l + 1;
    const int32_t pitch = (int32_t)watcall(game::gnw_window_get_width_addr, (uint32_t)bar->win);
    const uint32_t fg = resolve(bar->fg), bg = resolve(bar->bg);
    const uint32_t st[2] = {fg, bg};
    watcall_stack(game::gnw_swap_color_buf_addr, 2, st, u(buf) + l + t * pitch, (uint32_t)w, (uint32_t)h,
                  (uint32_t)pitch);
    watcall(game::gnw_window_refresh_rect_addr, (uint32_t)bar->win, u(&m));
}

// Runs the open pull-down `win` (its rectangle *r, n items; fg/bg its colours) until an answer: nothing is
// lit until a key comes or the mouse moves more than 4 pixels. The item under the moving mouse is lit (none
// over a rule), Up/Down step over rules, Enter answers the lit item and Escape -1; a left or right press
// (left: unless right is also down) answers the lit item when the mouse is over the items, else -1. In menu
// bar `bar` (menu j), Left/Right and a press (input -2) on another title answer -2 - that menu. The window
// is gone afterwards.
//   Kept: Up from a rule-only run stops on item 0 even when it is a rule (Down likewise on the last); Up/Down
// with nothing lit and Up at item 0 still redraw; the mouse is only followed while it moves over the items
// (its last position is kept only then); the item under it is (y - top - 8) / font height, unchecked.
int32_t process_pull_down_(uint32_t win, const Rect* r, const uint32_t* items, int32_t n, uint32_t fg, uint32_t bg,
                           const MenuBar* bar, int32_t j) {
    const int32_t never = -1;   // the item last lit by the mouse: never updated, so the test always passes
    int32_t sel = -1;
    if (bar) swap_title(bar, j);
    uint8_t* const buf = get(win)->buf;
    const int32_t ww = r->r - r->l + 1;
    const int32_t wh = r->b - r->t + 1;
    int32_t x, y, mx, my;
    mouse_pos(&x, &y);
    int32_t input;
    for (;;) {
        input = get_input();
        if (input != -1) break;
        mouse_pos(&mx, &my);
        if (x - 4 > mx || x + 4 < mx || y - 4 > my || y + 4 < my) break;
    }
    uint8_t* const at = buf + 2;
    const int32_t last = n - 1;
    for (;;) {
        mouse_pos(&mx, &my);
        if (input == -2 && bar && click_in(bar->rect.l, bar->rect.t, bar->rect.r, bar->rect.b)) {
            int32_t k = 0;
            for (; k < bar->n; k++) {
                const Rect& m = bar->menus[k].rect;
                if (click_in(m.l, m.t, m.r, m.b)) break;
            }
            if (k < bar->n && k != j) {
                sel = -2 - k;
                break;
            }
        }
        if ((buttons() & 0x10) || ((buttons() & 1) && !(buttons() & 4))) {
            if (!click_in(r->l, r->t + 8, r->r, r->b - 9)) sel = -1;
            break;
        }
        if (input == 0x1b) {
            sel = -1;
            break;
        }
        if (input == 0xd) break;
        if (input == 0x14b) {
            if (bar && j > 0) {
                sel = -2 - (j - 1);
                break;
            }
        } else if (input == 0x14d) {
            if (bar && bar->n - 1 > j) {
                sel = -2 - (j + 1);
                break;
            }
        } else if (input == 0x148) {
            while (sel > 0) {
                sel--;
                if (*(const uint8_t*)items[sel]) break;
            }
            input = -3;
        } else if (input == 0x150) {
            while (sel < last) {
                sel++;
                if (*(const uint8_t*)items[sel]) break;
            }
            input = -3;
        } else if ((mx != x || my != y) && click_in(r->l, r->t + 8, r->r, r->b - 9)) {
            const int32_t dy = my - r->t;
            const int32_t idx = (dy - 8) / (int32_t)height();
            input = idx;
            if (idx != never) {
                sel = *(const uint8_t*)items[idx] ? idx : -1;
                input = -3;
            }
            x = mx;
            y = my;
        }
        if (input == -3) {
            const uint32_t fs[2] = {(uint32_t)(wh - 16), bg};
            watcall_stack(game::gnw_window_fill_addr, 2, fs, win, 2, 8, (uint32_t)(ww - 4));
            const uint32_t ts[3] = {2, 8, fg};
            watcall_stack(game::gnw_win_text_addr, 3, ts, win, u(items), (uint32_t)n, (uint32_t)(ww - 4));
            if (sel != -1) {
                const uint32_t h = height();
                const int32_t row = (int32_t)height() * sel + 8;
                watcall(game::gnw_lighten_buf_addr, u(at) + row * ww, (uint32_t)(ww - 4), h, (uint32_t)ww);
            }
            watcall(game::gnw_window_refresh_addr, win);
        }
        input = get_input();
    }
    watcall(game::gnw_window_destroy_addr, win);
    if (bar) swap_title(bar, j);
    return sel;
}

// Opens menu j of a menu bar under its title, moving along the bar as asked, until an answer: the item is
// queued as the next input (the queue flushed first) and the menu's key returned; -1 when cancelled, when
// its window can't be made, or when a menu bar is already being run.
uint32_t process_menu_(MenuBar* bar, int32_t j) {
    if (G(uint32_t, 0x45c304)) return 0xffffffff;
    G(MenuBar*, 0x45c304) = bar;
    Rect rect;
    int32_t got;
    do {
        const Menu& m = bar->menus[j];
        const uint32_t cs[3] = {m.fg, m.bg, u(&rect)};
        const uint32_t id = watcall_stack(game::gnw_create_pull_down_addr, 3, cs, u(m.items), (uint32_t)m.n,
                                          (uint32_t)m.rect.l, (uint32_t)(bar->rect.b + 1));
        if (id == 0xffffffff) {
            G(uint32_t, 0x45c304) = 0;
            return id;
        }
        const uint32_t ps[4] = {m.fg, m.bg, u(bar), (uint32_t)j};
        got = (int32_t)watcall_stack(game::gnw_process_pull_down_addr, 4, ps, id, u(&rect), u(m.items),
                                     (uint32_t)m.n);
        if (got < -1) j = -2 - got;
    } while (got < -1);
    uint32_t key = (uint32_t)got;
    if (got != -1) {
        watcall(game::gnw_flush_input_buffer_addr);
        watcall(game::gnw_add_input_buffer_addr, (uint32_t)got);
        key = bar->menus[j].key;
    }
    G(uint32_t, 0x45c304) = 0;
    return key;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(create_pull_down) {
    return (uint32_t)create_pull_down_((const uint32_t*)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx,
                                       a.stack[0], a.stack[1], (Rect*)a.stack[2]);
}
ADAPTER(process_pull_down) {
    return (uint32_t)process_pull_down_(a.eax, (const Rect*)a.edx, (const uint32_t*)a.ebx, (int32_t)a.ecx, a.stack[0],
                                        a.stack[1], (const MenuBar*)a.stack[2], (int32_t)a.stack[3]);
}
ADAPTER(process_menu) { return process_menu_((MenuBar*)a.eax, (int32_t)a.edx); }
ADAPTER(find_first_letter) {
    return (uint32_t)find_first_letter_(a.eax, (const uint32_t*)a.edx, (int32_t)a.ebx);
}
ADAPTER(win_width_needed) { return (uint32_t)win_width_needed_((const uint32_t*)a.eax, (int32_t)a.edx); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_create(const WatcomArgs& a, PortRegion* r, int max) {   // the rectangle out, and the heap
    r[0] = {(void*)a.stack[2], 16};
    return 1 + heap_footprint(a, r + 1, max - 1);
}

// (the two loops on get_input: not shadowed)
PORT_FN(gnw_create_pull_down, create_pull_down_in, 12, fp_create, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_process_pull_down, process_pull_down_in, 16, 0, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_process_menu, process_menu_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(gnw_find_first_letter, find_first_letter_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x89, 0xc1)
PORT_FN(gnw_win_width_needed, win_width_needed_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x89, 0xd6)
