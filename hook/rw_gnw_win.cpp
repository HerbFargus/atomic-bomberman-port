// bmport -- stage 2.2d: GNW's window manager: setting up and closing down (the video mode, colours, input,
// the screen window), the windows (made, freed, moved, shown, drawn on: text, rectangles, fills, borders),
// and putting them on the screen -- each window's part not covered by the ones above it, composited into
// a buffer or blitted, with the cursor kept on top.
//
//   0x45c468 set up; 0x4a38c8 the windows bottom to top (0x4a3994 of them, 50 at most; window 0 is the
//   screen), 0x4a3800 each id's place in that list (-1 none). A window (0x44 bytes): id, flags (2 stays
//   put, 4 on top, 8 hidden, 0x10 modal, 0x20 its own blit, 0x100 4-aligned), its rectangle (l, t, r, b),
//   width, height, colour, a texture offset (x, y), the pixels, its buttons, the last button, the
//   menu bar (+0x3c), the blit (+0x40). 0x4a3c08 the screen blit; 0x45c484 a copy of the screen (flag 1 of
//   0x4a3998); 0x4a399c composite through that copy; 0x4a39a8 inside refresh_all; 0x4a39a0 the screen's
//   colour, 0x4a39ac the texture. 0x45c46c-0x45c480 GNW's colours (15-bit, through the inverse table).
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
struct Rect { int32_t l, t, r, b; };
struct RectNode { int32_t l, t, r, b; RectNode* next; };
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
Win** list() { return (Win**)0x4a38c8; }
int32_t* place() { return (int32_t*)0x4a3800; }
int32_t& count() { return G(int32_t, 0x4a3994); }
uint32_t& composite() { return G(uint32_t, 0x4a399c); }
uint32_t& in_refresh_all() { return G(uint32_t, 0x4a39a8); }
uint8_t*& screen_copy() { return G(uint8_t*, 0x45c484); }
const int32_t* screen() { return (const int32_t*)0x4a3be0; }
int32_t screen_w() { return screen()[2] - screen()[0] + 1; }
int32_t screen_h() { return screen()[3] - screen()[1] + 1; }
uint8_t inv(uint32_t c15) { return G(uint8_t, 0x495390 + c15); }
uint8_t gnw_color(uint32_t which) { return inv(G(uint32_t, which)); }
// A colour argument: with bits 8-15 set, the low 16 bits are a GNW colour number (0x45c068's table)
uint32_t resolve(uint32_t c) {
    if (!(c & 0xff00)) return c;
    return (c & 0xffff0000) | inv(G(uint32_t, 0x45c068 + (c & 0xffff) * 4));
}
Win* get(uint32_t id) { return (Win*)watcall(game::gnw_window_get_window_addr, id); }
void refresh(Win* w, const void* r, uint32_t buf) { watcall(game::gnw_win_refresh_addr, u(w), u(r), buf); }
void refresh_all(const void* r, uint32_t buf) { watcall(game::gnw_refresh_all_addr, u(r), buf); }
uint32_t blit9(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6,
               uint32_t a7, uint32_t a8) {
    const uint32_t st[9] = {a0, a1, a2, a3, a4, a5, a6, a7, a8};
    return cdecl_call(G(uint32_t, 0x4a3c08), 9, st);
}
uint32_t copy6(uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5) {
    const uint32_t st[6] = {a0, a1, a2, a3, a4, a5};
    return cdecl_call(fn, 6, st);
}
uint32_t height() { return watcall(G(uint32_t, 0x45c37c)); }
void close_handle(uint32_t h) { ((uint32_t(__stdcall*)(uint32_t))G(uint32_t, 0x4a7264))(h); }
void video_exit() {
    if (G(uint32_t, 0x4a3990)) watcall(G(uint32_t, 0x4a3990));
    else watcall(game::gnw_dd_exit_addr);
}

// ---- the window list -------------------------------------------------------------------------------------
Win* window_get_window_(int32_t id) {
    if (id == -1) return 0;
    const int32_t i = place()[id];
    return i == -1 ? 0 : list()[i];
}
uint32_t window_get_buffer_(uint32_t id) {
    Win* w = get(id);
    return inited() && w ? u(w->buf) : 0;
}
int32_t window_get_width_(uint32_t id) {
    Win* w = get(id);
    return inited() && w ? w->w : -1;
}
int32_t window_get_height_(uint32_t id) {
    Win* w = get(id);
    return inited() && w ? w->h : -1;
}
int32_t window_get_rect_(uint32_t id, Rect* out) {
    Win* w = get(id);
    if (!inited() || !w) return -1;
    *out = w->rect;
    return 0;
}

// Set up: the video mode (through `mode`), the screen copy, colours, input, timed messages and window 0
// (the screen). 0 when it worked, else why not.
int32_t win_init_(uint32_t mode, uint32_t flags) {
    close_handle(G(uint32_t, 0x45c4e4));
    G(uint32_t, 0x45c4e4) = 0xffffffff;
    if (G(uint32_t, 0x45c460)) return 9;
    if (G(int32_t, 0x45c464) == -1) return 10;
    if (inited()) return 4;
    for (int k = 0; k < 50; k++) place()[k] = -1;
    if (watcall(game::gnw_db_total_addr) == 0 &&
        watcall(game::gnw_db_init_addr, 0, 0, 0x45ad4c, 1) == 0xffffffff)
        return 7;
    if (watcall(game::gnw_text_init_addr) == 0xffffffff) return 3;
    watcall(game::gnw_get_start_mode_addr);
    G(uint32_t, 0x4a39a4) = mode;
    G(uint32_t, 0x4a3990) = game::gnw_dd_exit_addr;
    const uint32_t r = watcall(mode);
    if (r == 0xffffffff) return 1;
    if (r == 8) return 8;
    if (flags & 1) {
        screen_copy() = (uint8_t*)watcall(game::gnw_mem_malloc_addr, (uint32_t)(screen_w() * screen_h()));
        if (!screen_copy()) {
            video_exit();
            return 2;
        }
    }
    composite() = 0;
    in_refresh_all() = 0;
    watcall(game::gnw_color_init_io_addr, 0x43e668, 0x43e6dc, 0x43e6d4, 0);
    watcall(game::gnw_color_set_memory_procs_addr, game::gnw_mem_malloc_addr, game::gnw_mem_realloc_addr,
            game::gnw_internal_free_addr);
    if (watcall(game::gnw_init_colors_addr) == 0) {
        const uint32_t pal = watcall(game::gnw_mem_malloc_addr, 0x300);
        if (!pal) {
            video_exit();
            if (screen_copy()) watcall(game::gnw_internal_free_addr, u(screen_copy()));
            return 2;
        }
        const uint32_t st[1] = {0};
        watcall_stack(game::gnw_buf_fill_addr, 1, st, pal, 0x300, 1, 0x300);
        const uint32_t sys = watcall(game::gnw_get_system_palette_addr, 0, pal);
        watcall(game::gnw_color_build_inverse_table_addr, sys, pal);
        watcall(game::gnw_internal_free_addr, pal);
    }
    watcall(game::gnw_debug_init_addr);
    if (watcall(game::gnw_input_init_addr, flags & 0x200) == 0xffffffff) return 0xb;
    watcall(game::gnw_intr_init_addr);
    Win* w = list()[0] = (Win*)watcall(game::gnw_mem_malloc_addr, 0x44);
    if (!w) {
        video_exit();
        if (screen_copy()) watcall(game::gnw_internal_free_addr, u(screen_copy()));
        return 2;
    }
    w->buf = 0;
    w->id = 0;
    w->flags = 0;
    w->buttons = 0;
    w->last_button = 0;
    w->x38 = 0;
    w->menu_bar = 0;
    w->tx = 0;
    w->ty = 0;
    w->rect = {screen()[0], screen()[1], screen()[2], screen()[3]};
    count() = 1;
    inited() = 1;
    G(uint32_t, 0x45c478) = 0x5294;
    w->w = screen_w();
    G(uint32_t, 0x45c47c) = 0x7feb;
    G(uint32_t, 0x45c480) = 0x7c00;
    w->h = screen_h();
    place()[0] = 0;
    G(uint32_t, 0x4a39ac) = 0;
    G(uint32_t, 0x4a39a0) = 0;
    G(uint32_t, 0x45c46c) = 0x294a;
    G(uint32_t, 0x4a3998) = flags;
    G(uint32_t, 0x45c474) = 0x2108;
    G(uint32_t, 0x45c470) = 0x3def;
    watcall(game::atexit_addr, 0x43c668);
    return 0;
}
// Closing down (once, at exit): the windows, the buffers, the video mode, input, rects, fonts, colours
void win_exit_() {
    if (G(int32_t, 0x45c488)) return;
    G(int32_t, 0x45c488) = 1;
    if (inited()) {
        watcall(game::gnw_intr_exit_addr);
        for (int32_t i = count() - 1; i >= 0; i--) watcall(game::gnw_window_free_addr, list()[i]->id);
        if (G(uint32_t, 0x4a39ac)) watcall(game::gnw_internal_free_addr, G(uint32_t, 0x4a39ac));
        if (screen_copy()) watcall(game::gnw_internal_free_addr, u(screen_copy()));
        if (G(uint32_t, 0x4a3990)) watcall(G(uint32_t, 0x4a3990));
        watcall(game::gnw_input_exit_addr);
        watcall(game::gnw_rect_exit_addr);
        watcall(game::gnw_text_exit_addr);
        watcall(game::gnw_colors_close_addr);
        inited() = 0;
        close_handle(G(uint32_t, 0x45c464));
        G(uint32_t, 0x45c464) = 0xffffffff;
    }
    G(int32_t, 0x45c488) = 0;
}

// A new window: the lowest free id, its pixels filled with its colour (0x100: GNW's background colour, or the
// texture), placed, and put in the list above the others -- below the on-top ones unless it's one
int32_t window_create_(int32_t x, int32_t y, int32_t width, int32_t h, uint32_t color, uint32_t flags) {
    if (!inited() || count() == 50 || width > screen_w() || h > screen_h()) return -1;
    Win* w = list()[count()] = (Win*)watcall(game::gnw_mem_malloc_addr, 0x44);
    if (!w) return -1;
    w->buf = (uint8_t*)watcall(game::gnw_mem_malloc_addr, (uint32_t)(width * h));
    if (!w->buf) {
        watcall(game::gnw_internal_free_addr, u(w));
        return -1;
    }
    int32_t id = 1;
    while (get(id)) id++;
    w->id = id;
    if (flags & 1) flags |= G(uint32_t, 0x4a3998);
    w->w = width;
    w->h = h;
    w->flags = flags;
    w->tx = (int32_t)(watcall(game::rand_addr) & 0xfffe);
    w->ty = (int32_t)(watcall(game::rand_addr) & 0xfffe);
    if (color == 0x100) {
        if (!G(uint32_t, 0x4a39ac)) color = gnw_color(0x45c46c);
    } else color = resolve(color);
    w->buttons = 0;
    w->last_button = 0;
    w->x38 = 0;
    w->menu_bar = 0;
    w->blit = game::gnw_trans_buf_to_buf_addr;
    w->color = color;
    place()[id] = count();
    count()++;
    const uint32_t st[2] = {(uint32_t)h, color};
    watcall_stack(game::gnw_window_fill_addr, 2, st, (uint32_t)id, 0, 0, (uint32_t)width);
    *(uint8_t*)&w->flags |= 8;
    watcall(game::gnw_window_move_addr, (uint32_t)id, (uint32_t)x, (uint32_t)y);
    w->flags = flags;
    if (flags & 4) return id;
    int32_t i = count() - 2;
    while (i > 0 && (list()[i]->flags & 4)) i--;
    if (i == count() - 2) return id;
    i++;
    for (int32_t j = count() - 1; j > i; j--) {
        list()[j] = list()[j - 1];
        place()[list()[j]->id] = j;
    }
    list()[i] = w;
    place()[id] = i;
    return id;
}
void window_free_(uint32_t id) {
    Win* w = get(id);
    if (!w) return;
    if (w->buf) watcall(game::gnw_internal_free_addr, u(w->buf));
    if (w->menu_bar) watcall(game::gnw_internal_free_addr, u(w->menu_bar));
    for (uint8_t* b = w->buttons; b;) {
        uint8_t* const next = *(uint8_t**)(b + 0x78);
        watcall(game::gnw_button_free_addr, u(b));
        b = next;
    }
    watcall(game::gnw_internal_free_addr, u(w));
}
// Gone: the ones above move down a place, and what it covered is drawn again
void window_destroy_(uint32_t id) {
    Win* w = get(id);
    if (!inited() || !w) return;
    const Rect was = w->rect;
    int32_t i = place()[w->id];
    watcall(game::gnw_window_free_addr, id);
    place()[id] = -1;
    const int32_t n = count() - 1;
    for (; i < n; i++) {
        list()[i] = list()[i + 1];
        place()[list()[i]->id] = i;
    }
    count() = n;
    if (inited()) refresh_all(&was, 0);
}

// ---- drawing in a window -----------------------------------------------------------------------------------
// The border: the edges lightened, a dark outline, two bevels
void window_draw_border_(uint32_t id) {
    Win* w = get(id);
    if (!inited() || !w) return;
    const uint32_t buf = u(w->buf);
    watcall(game::gnw_lighten_buf_addr, buf + 5, (uint32_t)(w->w - 10), 5, (uint32_t)w->w);
    watcall(game::gnw_lighten_buf_addr, buf, 5, (uint32_t)w->h, (uint32_t)w->w);
    watcall(game::gnw_lighten_buf_addr, buf + w->w - 5, 5, (uint32_t)w->h, (uint32_t)w->w);
    watcall(game::gnw_lighten_buf_addr, buf + (w->h - 5) * w->w + 5, (uint32_t)(w->w - 10), 5, (uint32_t)w->w);
    const uint32_t box[3] = {(uint32_t)(w->w - 1), (uint32_t)(w->h - 1), inv(0)};
    watcall_stack(game::gnw_draw_box_addr, 3, box, buf, (uint32_t)w->w, 0, 0);
    const uint32_t s1[4] = {(uint32_t)(w->w - 2), (uint32_t)(w->h - 2), gnw_color(0x45c470), gnw_color(0x45c474)};
    watcall_stack(game::gnw_draw_shaded_box_addr, 4, s1, buf, (uint32_t)w->w, 1, 1);
    const uint32_t s2[4] = {(uint32_t)(w->w - 6), (uint32_t)(w->h - 6), gnw_color(0x45c474), gnw_color(0x45c470)};
    watcall_stack(game::gnw_draw_shaded_box_addr, 4, s2, buf, (uint32_t)w->w, 5, 5);
}
// Text at (x, y), `width` wide (0: the string's): its background first unless 0x2000000, cut at the right
// edge with 0x4000000 (else not drawn), shown at once with 0x1000000
void window_draw_text_(uint32_t id, uint32_t s, int32_t width, int32_t x, int32_t y, uint32_t color) {
    Win* w = get(id);
    if (!inited() || !w) return;
    if (!width) width = (int32_t)watcall(G(uint32_t, color & 0x40000 ? 0x45c388 : 0x45c380), s);
    if (x + width > w->w) {
        if (!(color & 0x4000000)) return;
        width = w->w - x;
    }
    const uint32_t at = u(w->buf) + x + y * w->w;
    if ((int32_t)height() + y > w->h) return;
    if (!(color & 0x2000000)) {
        if (w->color == 0x100 && G(uint32_t, 0x4a39ac)) {
            const uint32_t st[3] = {G(uint32_t, 0x4a39ac), (uint32_t)(w->tx + x), (uint32_t)(w->ty + y)};
            const uint32_t h = height();
            watcall_stack(game::gnw_buf_texture_addr, 3, st, at, (uint32_t)width, h, (uint32_t)w->w);
        } else {
            const uint32_t st[1] = {w->color};
            const uint32_t h = height();
            watcall_stack(game::gnw_buf_fill_addr, 1, st, at, (uint32_t)width, h, (uint32_t)w->w);
        }
    }
    const uint32_t ink = resolve(color);
    const uint32_t st[1] = {ink};
    watcall_stack(G(uint32_t, 0x45c378), 1, st, at, s, (uint32_t)width, (uint32_t)w->w);
    if (ink & 0x1000000) {
        Rect r;
        r.l = x + w->rect.l;
        r.t = y + w->rect.t;
        r.r = r.l + width;
        r.b = r.t + (int32_t)height();
        refresh(w, &r, 0);
    }
}
// Lines of text, one per font height from (x, y); an empty one a two-tone rule `width` wide
void win_text_(uint32_t id, const uint32_t* strs, int32_t n, int32_t width, int32_t x, int32_t y, uint32_t color) {
    Win* w = get(id);
    if (!inited() || !w) return;
    const int32_t ww = w->w;
    uint32_t at = u(w->buf) + x + y * ww;
    const int32_t h = (int32_t)height();
    if (n <= 0) return;
    const int32_t step = h * ww, half = h / 2;
    for (int32_t i = 0; i < n; i++, strs++, at += (uint32_t)step, y += h) {
        const uint32_t s = *strs;
        if (*(const uint8_t*)s) {
            const uint32_t st[2] = {(uint32_t)y, color};
            watcall_stack(game::gnw_window_draw_text_addr, 2, st, id, s, (uint32_t)width, (uint32_t)x);
        } else if (width) {
            const uint32_t l1[3] = {(uint32_t)(width - 1), (uint32_t)half, gnw_color(0x45c474)};
            watcall_stack(game::gnw_draw_line_addr, 3, l1, at, (uint32_t)ww, 0, (uint32_t)half);
            const uint32_t l2[3] = {(uint32_t)(width - 1), (uint32_t)(half + 1), gnw_color(0x45c470)};
            watcall_stack(game::gnw_draw_line_addr, 3, l2, at, (uint32_t)ww, 0, (uint32_t)(half + 1));
        }
    }
}
void window_draw_rect_(uint32_t id, int32_t l, int32_t t, int32_t r, int32_t b, uint32_t color) {
    Win* w = get(id);
    if (!inited() || !w) return;
    color = resolve(color);
    if (r < l) { const int32_t k = l; l = r; r = k; }
    if (b < t) { const int32_t k = t; t = b; b = k; }
    const uint32_t st[3] = {(uint32_t)r, (uint32_t)b, color};
    watcall_stack(game::gnw_draw_box_addr, 3, st, u(w->buf), (uint32_t)w->w, (uint32_t)l, (uint32_t)t);
}
// A rectangle of the window filled: a colour (0x100: GNW's background, or the texture)
void window_fill_(uint32_t id, int32_t x, int32_t y, int32_t width, int32_t h, uint32_t color) {
    Win* w = get(id);
    if (!inited() || !w) return;
    if (color == 0x100) {
        if (G(uint32_t, 0x4a39ac)) {
            const uint32_t st[3] = {G(uint32_t, 0x4a39ac), (uint32_t)(w->tx + x), (uint32_t)(w->ty + y)};
            watcall_stack(game::gnw_buf_texture_addr, 3, st, u(w->buf) + y * w->w + x, (uint32_t)width, (uint32_t)h,
                          (uint32_t)w->w);
        } else color = gnw_color(0x45c46c);
    } else color = resolve(color);
    if ((int32_t)color >= 0x100) return;
    const uint32_t st[1] = {color};
    watcall_stack(game::gnw_buf_fill_addr, 1, st, u(w->buf) + y * w->w + x, (uint32_t)width, (uint32_t)h, (uint32_t)w->w);
}

// ---- placing windows -----------------------------------------------------------------------------------
// Shown, and brought to the top (under the on-top ones; one that stays put stays)
void window_show_(uint32_t id) {
    Win* w = get(id);
    int32_t i = place()[w->id];
    if (!inited()) return;
    if (w->flags & 8) {
        *(uint8_t*)&w->flags &= 0xf7;
        if (i == count() - 1) refresh(w, &w->rect, 0);
    }
    const int32_t top = count() - 1;
    if (i >= top) return;
    if (w->flags & 2) return;
    for (; i < top; i++) {
        if (!(w->flags & 4) && (list()[i + 1]->flags & 4)) break;
        list()[i] = list()[i + 1];
        place()[list()[i]->id] = i;
    }
    list()[i] = w;
    place()[w->id] = i;
    refresh(w, &w->rect, 0);
}
// To (x, y), kept on the screen (4-aligned with flag 0x100); what it left drawn again
void window_move_(uint32_t id, int32_t x, int32_t y) {
    Win* w = get(id);
    if (!inited() || !w) return;
    const Rect was = w->rect;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (w->flags & 0x100) x += 2;
    if (w->w + x - 1 > screen()[2]) x = screen()[2] - w->w + 1;
    if (w->h + y - 1 > screen()[3]) y = screen()[3] - w->h + 1;
    if (w->flags & 0x100) x &= ~3;
    w->rect.l = x;
    w->rect.t = y;
    w->rect.r = x + w->w - 1;
    w->rect.b = y + w->h - 1;
    if (w->flags & 8) return;
    refresh(w, &w->rect, 0);
    if (inited()) refresh_all(&was, 0);
}
void window_refresh_(uint32_t id) {
    Win* w = get(id);
    if (inited() && w) refresh(w, &w->rect, 0);
}
void window_refresh_rect_(uint32_t id, const Rect* r) {
    Win* w = get(id);
    if (!inited() || !w) return;
    const Rect s = {r->l + w->rect.l, r->t + w->rect.t, r->r + w->rect.l, r->b + w->rect.t};
    refresh(w, &s, 0);
}

// ---- to the screen ---------------------------------------------------------------------------------------
// What's still to draw of a window: its rectangle less the windows above it (and the cursor, drawing to the
// screen); one above that composites itself is drawn first
void win_clip_(Win* w, RectNode** rects, uint32_t buf) {
    for (int32_t i = place()[w->id] + 1; i < count() && *rects; i++) {
        Win* o = list()[i];
        if (o->flags & 8) continue;
        if (composite() && (o->flags & 0x20) && !in_refresh_all()) refresh(o, &o->rect, 0);
        watcall(game::gnw_rect_clip_list_addr, u(rects), u(&list()[i]->rect));
    }
    if ((buf == u(screen_copy()) || !buf) && !watcall(game::gnw_mouse_hidden_addr)) {
        Rect m;
        watcall(game::gnw_mouse_get_rect_addr, u(&m), u(&m));
        watcall(game::gnw_rect_clip_list_addr, u(rects), u(&m));
    }
}
bool cursor_over(const Rect* r) {
    return !watcall(game::gnw_mouse_hidden_addr) &&
           watcall(game::gnw_mouse_in_addr, (uint32_t)r->l, (uint32_t)r->t, (uint32_t)r->r, (uint32_t)r->b);
}
// A window's part of `rect` drawn: to the screen (buf 0), or into buf (rect-sized). The screen window paints
// the background; the others their pixels, through their own blit when compositing. A compositing window
// drawn straight to the screen goes through the whole stack into the screen copy first.
void win_refresh_(Win* w, const Rect* rect, uint32_t buf) {
    if (w->flags & 8) return;
    const int32_t W = screen_w();
    if ((w->flags & 0x20) && composite() && !in_refresh_all()) {
        refresh_all(rect, u(screen_copy()));
        const int32_t cw = rect->r - rect->l + 1, ch = rect->b - rect->t + 1;
        if (cursor_over(rect)) {
            watcall(game::gnw_mouse_show_addr);
            Rect m;
            watcall(game::gnw_mouse_get_rect_addr, u(&m), u(&m));
            for (RectNode* r = (RectNode*)watcall(game::gnw_rect_clip_addr, u(rect), u(&m)); r;) {
                RectNode* const next = r->next;
                watcall(game::gnw_button_refresh_addr, u(w), u(r));
                const int32_t rh = r->b - r->t + 1;
                blit9(u(screen_copy()) + (r->l - rect->l) + cw * (r->t - rect->t), (uint32_t)cw, (uint32_t)rh, 0, 0,
                      (uint32_t)(r->r - r->l + 1), (uint32_t)rh, (uint32_t)r->l, (uint32_t)r->t);
                watcall(game::gnw_rect_free_addr, u(r));
                r = next;
            }
            return;
        }
        watcall(game::gnw_button_refresh_addr, u(w), u(rect));
        blit9(u(screen_copy()), (uint32_t)cw, (uint32_t)ch, 0, 0, (uint32_t)cw, (uint32_t)ch, (uint32_t)rect->l,
              (uint32_t)rect->t);
        return;
    }
    RectNode* rects = (RectNode*)watcall(game::gnw_rect_malloc_addr);
    if (!rects) return;
    rects->next = 0;
    rects->l = w->rect.l < rect->l ? rect->l : w->rect.l;
    rects->t = w->rect.t < rect->t ? rect->t : w->rect.t;
    rects->r = w->rect.r > rect->r ? rect->r : w->rect.r;
    rects->b = w->rect.b > rect->b ? rect->b : w->rect.b;
    if (rects->l > rects->r || rects->t > rects->b) {
        watcall(game::gnw_rect_free_addr, u(rects));
        return;
    }
    int32_t pitch = 0;
    if (buf) pitch = rect->r - rect->l + 1;
    watcall(game::gnw_win_clip_addr, u(w), u(&rects), buf);
    if (w->id == 0) {
        for (RectNode* r = rects; r; r = r->next) {
            const int32_t rw = r->r - r->l + 1, rh = r->b - r->t + 1;
            const uint32_t tmp = watcall(game::gnw_mem_malloc_addr, (uint32_t)(rh * rw));
            if (!tmp) continue;
            const uint32_t st[1] = {G(uint32_t, 0x4a39a0)};
            watcall_stack(game::gnw_buf_fill_addr, 1, st, tmp, (uint32_t)rw, (uint32_t)rh, (uint32_t)rw);
            if (!buf) {
                if (composite())
                    copy6(game::gnw_buf_to_buf_addr, tmp, (uint32_t)rw, (uint32_t)rh, (uint32_t)rw,
                          u(screen_copy()) + (uint32_t)(W * r->t) + (uint32_t)r->l, (uint32_t)W);
                else
                    blit9(tmp, (uint32_t)rw, (uint32_t)rh, 0, 0, (uint32_t)rw, (uint32_t)rh, (uint32_t)r->l, (uint32_t)r->t);
            } else
                copy6(game::gnw_buf_to_buf_addr, tmp, (uint32_t)rw, (uint32_t)rh, (uint32_t)rw,
                      buf + (uint32_t)((r->t - rect->t) * pitch) + (uint32_t)(r->l - rect->l), (uint32_t)pitch);
            watcall(game::gnw_internal_free_addr, tmp);
        }
    } else {
        for (RectNode* r = rects; r;) {
            RectNode* const next = r->next;
            watcall(game::gnw_button_refresh_addr, u(w), u(r));
            const int32_t rw = r->r - r->l + 1, rh = r->b - r->t + 1;
            const uint32_t src = u(w->buf) + (uint32_t)(r->l - w->rect.l) + (uint32_t)(w->w * (r->t - w->rect.t));
            if (!buf) {
                const uint32_t dst = u(screen_copy()) + (uint32_t)(W * r->t) + (uint32_t)r->l;
                if (composite()) {
                    const uint32_t fn = w->flags & 0x20 ? w->blit : game::gnw_buf_to_buf_addr;
                    copy6(fn, src, (uint32_t)rw, (uint32_t)rh, (uint32_t)w->w, dst, (uint32_t)W);
                } else
                    blit9(src, (uint32_t)w->w, (uint32_t)rh, 0, 0, (uint32_t)rw, (uint32_t)rh, (uint32_t)r->l, (uint32_t)r->t);
            } else {
                const uint32_t dst = buf + (uint32_t)((r->t - rect->t) * pitch) + (uint32_t)(r->l - rect->l);
                const uint32_t fn = composite() && (w->flags & 0x20) ? w->blit : game::gnw_buf_to_buf_addr;
                copy6(fn, src, (uint32_t)rw, (uint32_t)rh, (uint32_t)w->w, dst, (uint32_t)pitch);
            }
            r = next;
        }
    }
    for (RectNode* r = rects; r;) {
        RectNode* const next = r->next;
        if (composite() && !buf) {
            const int32_t rw = r->r - r->l + 1, rh = r->b - r->t + 1;
            blit9(u(screen_copy()) + (uint32_t)r->l + (uint32_t)(r->t * W), (uint32_t)W, (uint32_t)rh, 0, 0,
                  (uint32_t)rw, (uint32_t)rh, (uint32_t)r->l, (uint32_t)r->t);
        }
        watcall(game::gnw_rect_free_addr, u(r));
        r = next;
    }
    if (!in_refresh_all() && !buf && cursor_over(rect)) watcall(game::gnw_mouse_show_addr);
}
// Every window's part of rect (into buf, or the screen; the cursor after)
void refresh_all_(const Rect* rect, uint32_t buf) {
    in_refresh_all() = 1;
    for (int32_t i = 0; i < count(); i++) refresh(list()[i], rect, buf);
    in_refresh_all() = 0;
    if (!buf && cursor_over(rect)) watcall(game::gnw_mouse_show_addr);
}
void window_refresh_all_(const Rect* rect) {
    if (inited()) refresh_all(rect, 0);
}
void win_get_mouse_buf_(uint32_t buf) {
    Rect m;
    watcall(game::gnw_mouse_get_rect_addr, u(&m));
    refresh_all(&m, buf);
}

// ---- input through the windows ------------------------------------------------------------------------------
// The windows' buttons, top down until one takes the mouse or a modal window
uint32_t win_check_all_buttons_() {
    uint32_t key = 0xffffffff;
    if (!inited()) return key;
    for (int32_t i = count() - 1; i >= 1; i--) {
        if (!watcall(game::gnw_check_buttons_addr, u(list()[i]), u(&key))) break;
        if (list()[i]->flags & 0x10) break;
    }
    return key;
}
// The button with this id, and its window
uint32_t button_get_button_(uint32_t id, Win** out) {
    const int32_t n = count();
    for (int32_t i = 0; i < n; i++)
        for (uint8_t* b = list()[i]->buttons; b; b = *(uint8_t**)(b + 0x78))
            if (*(uint32_t*)b == id) {
                if (out) *out = list()[i];
                return u(b);
            }
    return 0;
}
// A key that opens a menu bar's menu (top down, until a modal window): the menu's answer instead
uint32_t check_menu_bars_(uint32_t key) {
    if (!inited()) return 0xffffffff;
    for (int32_t i = count() - 1; i >= 1; i--) {
        if (list()[i]->menu_bar) {
            for (int32_t j = 0; j < *(int32_t*)(list()[i]->menu_bar + 0x14); j++)
                if (key == *(uint32_t*)(list()[i]->menu_bar + 0x28 + j * 0x24)) {
                    key = watcall(game::gnw_process_menu_addr, u(list()[i]->menu_bar), (uint32_t)j, (uint32_t)(j * 0x24));
                    break;
                }
        }
        if (list()[i]->flags & 0x10) break;
    }
    return key;
}
// Dragging a window with the mouse until the button comes up (the tickers running meanwhile)
void win_drag_(uint32_t id) {
    Win* w = get(id);
    int32_t dx = 0, dy = 0;
    if (!inited() || !w) return;
    watcall(game::gnw_window_show_addr, id);
    Rect was = w->rect;
    watcall(game::gnw_process_bk_addr);
    if (watcall(game::gnw_vcr_update_addr) != 3) watcall(game::gnw_mouse_info_addr);
    for (;;) {
        if (watcall(game::gnw_mouse_get_buttons_addr) & 0x30) break;
        if (dx || dy) {
            w->rect.l += dx;
            w->rect.t += dy;
            w->rect.r += dx;
            w->rect.b += dy;
            refresh(w, &w->rect, 0);
            for (RectNode* r = (RectNode*)watcall(game::gnw_rect_clip_addr, u(&was), u(&w->rect)); r;) {
                RectNode* const next = r->next;
                if (inited()) refresh_all(r, 0);
                watcall(game::gnw_rect_free_addr, u(r));
                r = next;
            }
            was = w->rect;
        }
        int32_t px, py;
        watcall(game::gnw_mouse_get_position_addr, u(&px), u(&py));
        watcall(game::gnw_process_bk_addr);
        if (watcall(game::gnw_vcr_update_addr) != 3) watcall(game::gnw_mouse_info_addr);
        const int32_t ox = px, oy = py;
        watcall(game::gnw_mouse_get_position_addr, u(&px), u(&py));
        dx = px - ox;
        dy = py - oy;
        if (w->rect.l + dx < screen()[0]) dx = screen()[0] - w->rect.l;
        if (w->rect.r + dx > screen()[2]) dx = screen()[2] - w->rect.r;
        if (w->rect.t + dy < screen()[1]) dy = screen()[1] - w->rect.t;
        if (w->rect.b + dy > screen()[3]) dy = screen()[3] - w->rect.b;
    }
    if ((w->flags & 0x100) && (w->rect.l & 3)) watcall(game::gnw_window_move_addr, (uint32_t)w->id, (uint32_t)w->rect.l, (uint32_t)w->rect.t);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(get_window) { return u(window_get_window_((int32_t)a.eax)); }
ADAPTER(get_buffer) { return window_get_buffer_(a.eax); }
ADAPTER(get_width) { return (uint32_t)window_get_width_(a.eax); }
ADAPTER(get_height) { return (uint32_t)window_get_height_(a.eax); }
ADAPTER(get_rect) { return (uint32_t)window_get_rect_(a.eax, (Rect*)a.edx); }
ADAPTER(init) { return (uint32_t)win_init_(a.eax, a.ebx); }
ADAPTER(exit) { (void)a; win_exit_(); return 0; }
ADAPTER(create) {
    return (uint32_t)window_create_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, a.stack[0], a.stack[1]);
}
ADAPTER(free) { window_free_(a.eax); return 0; }
ADAPTER(destroy) { window_destroy_(a.eax); return 0; }
ADAPTER(draw_border) { window_draw_border_(a.eax); return 0; }
ADAPTER(draw_text) {
    window_draw_text_(a.eax, a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0], a.stack[1]);
    return 0;
}
ADAPTER(win_text) {
    win_text_(a.eax, (const uint32_t*)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0], (int32_t)a.stack[1], a.stack[2]);
    return 0;
}
ADAPTER(draw_rect) {
    window_draw_rect_(a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0], a.stack[1]);
    return 0;
}
ADAPTER(fill) {
    window_fill_(a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0], a.stack[1]);
    return 0;
}
ADAPTER(show) { window_show_(a.eax); return 0; }
ADAPTER(move) { window_move_(a.eax, (int32_t)a.edx, (int32_t)a.ebx); return 0; }
ADAPTER(refresh) { window_refresh_(a.eax); return 0; }
ADAPTER(refresh_rect) { window_refresh_rect_(a.eax, (const Rect*)a.edx); return 0; }
ADAPTER(win_refresh) { win_refresh_((Win*)a.eax, (const Rect*)a.edx, a.ebx); return 0; }
ADAPTER(refresh_all_w) { window_refresh_all_((const Rect*)a.eax); return 0; }
ADAPTER(clip) { win_clip_((Win*)a.eax, (RectNode**)a.edx, a.ebx); return 0; }
ADAPTER(drag) { win_drag_(a.eax); return 0; }
ADAPTER(mouse_buf) { win_get_mouse_buf_(a.eax); return 0; }
ADAPTER(refresh_all) { refresh_all_((const Rect*)a.eax, a.edx); return 0; }
ADAPTER(check_all) { (void)a; return win_check_all_buttons_(); }
ADAPTER(get_button) { return button_get_button_(a.eax, (Win**)a.edx); }
ADAPTER(menu_bars) { return check_menu_bars_(a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_rect_out(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, 16}; return 1; }
static int fp_out(const WatcomArgs& a, PortRegion* r, int) {
    if (!a.edx) return 0;
    r[0] = {(void*)a.edx, 4};
    return 1;
}
static int fp_list(const WatcomArgs& a, PortRegion* r, int max) {   // the list head, in the caller's frame
    r[0] = {(void*)a.edx, 4};
    return 1 + heap_footprint(a, r + 1, max - 1);
}

// (the video mode, the clock and the mouse loop: not shadowed; the rest draws into the heap's windows and
// through the screen blit)
PORT_FN(gnw_window_get_window, get_window_in, 0, 0, 0, 0x52, 0x83, 0xf8, 0xff, 0x75)
PORT_FN(gnw_window_get_buffer, get_buffer_in, 0, 0, 0, 0xe8, 0xd3, 0xff, 0xff, 0xff)
PORT_FN(gnw_window_get_width, get_width_in, 0, 0, 0, 0xe8, 0x6b, 0xff, 0xff, 0xff)
PORT_FN(gnw_window_get_height, get_height_in, 0, 0, 0, 0xe8, 0x4f, 0xff, 0xff, 0xff)
PORT_FN(gnw_window_get_rect, get_rect_in, 0, fp_rect_out, 0, 0x56, 0x57, 0xe8, 0x31, 0xff)
PORT_FN(gnw_win_init, init_in, 0, 0, PORT_NO_SHADOW, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(gnw_win_exit, exit_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_window_create, create_in, 8, fp_heap, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_window_free, free_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0xe8, 0x70)
PORT_FN(gnw_window_destroy, destroy_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_window_draw_border, draw_border_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0xe8)
PORT_FN(gnw_window_draw_text, draw_text_in, 8, fp_heap, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_win_text, win_text_in, 12, fp_heap, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_window_draw_rect, draw_rect_in, 8, fp_heap, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_window_fill, fill_in, 8, fp_heap, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_window_show, show_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0xe8)
PORT_FN(gnw_window_move, move_in, 0, fp_heap, PORT_VOID, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(gnw_window_refresh, refresh_in, 0, fp_heap, PORT_VOID, 0x53, 0x52, 0xe8, 0x21, 0x09)
PORT_FN(gnw_window_refresh_rect, refresh_rect_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x83)
PORT_FN(gnw_win_refresh, win_refresh_in, 0, fp_heap, PORT_VOID, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(gnw_window_refresh_all, refresh_all_w_in, 0, fp_heap, PORT_VOID, 0x52, 0x83, 0x3d, 0x68, 0xc4)
PORT_FN(gnw_win_clip, clip_in, 0, fp_list, PORT_VOID, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(gnw_win_drag, drag_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_win_get_mouse_buf, mouse_buf_in, 0, fp_heap, PORT_VOID, 0x52, 0x83, 0xec, 0x10, 0x89)
PORT_FN(gnw_refresh_all, refresh_all_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(gnw_win_check_all_buttons, check_all_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x83, 0xec)
PORT_FN(gnw_button_get_button, get_button_in, 0, fp_out, 0, 0x53, 0x51, 0x56, 0x57, 0x89)
PORT_FN(gnw_check_menu_bars, menu_bars_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
