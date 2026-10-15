// bmport -- stage 2.2d: GNW's buttons: made (from images, or drawn with a text label), freed, drawn in their
// state, and the mouse over them each pass -- enter, exit, press, release, the toggles and radio groups,
// the callbacks and the key each event gives.
//
//   A button (0x7c bytes): id, flags (1 toggles, 2 toggles on press, 4 radio stays down, 8 disabled, 0x10
//   drags its window, 0x20 transparent, 0x40 keeps the key after its callback; 0x10000 images not its own,
//   0x20000 down, 0x40000 radio, 0x80000 right button), its rectangle in the window, the keys for enter,
//   exit, press, release, right press, right release (+0x18..), the images normal, pressed, hover and their
//   disabled ones (+0x30..), the image shown (+0x48), a hit mask (+0x4c), the callbacks for enter, exit,
//   press, release, right press, right release (+0x50..), press and release sounds (+0x68), its radio group
//   (+0x70), and the window's list (+0x74 the one before, +0x78 after). A window's +0x34 is the button the
//   mouse is over, +0x38 the one pressed. 0x45c398 the window the mouse was last over.
//   A radio group: the most down, how many are, a callback when full, the count and the buttons.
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
    struct Button* buttons;
    struct Button* over;
    struct Button* pressed;
    uint8_t* menu_bar;
    uint32_t blit;
};
struct Group { int32_t max, down; uint32_t full; int32_t n; struct Button* buttons[1]; };
struct Button {
    int32_t id;
    uint32_t flags;
    Rect rect;
    int32_t enter, exit, down, up, rdown, rup;
    uint8_t *normal, *pressed, *hover, *dnormal, *dpressed, *dhover, *shown, *mask;
    uint32_t on_enter, on_exit, on_down, on_up, on_rdown, on_rup, snd_down, snd_up;
    Group* group;
    Button *prev, *next;
};
static_assert(sizeof(Button) == 0x7c, "the game's button");
int32_t& inited() { return G(int32_t, 0x45c468); }
int32_t& last_win() { return G(int32_t, 0x45c398); }
uint8_t inv(uint32_t c15) { return G(uint8_t, 0x495390 + c15); }
uint8_t gnw_color(uint32_t which) { return inv(G(uint32_t, which)); }
Win* get(uint32_t id) { return (Win*)watcall(game::gnw_window_get_window_addr, id); }
Button* find(uint32_t id, Win** w) { return (Button*)watcall(game::gnw_button_get_button_addr, id, u(w)); }
void draw(Button* b, Win* w, uint8_t* image, uint32_t now, const Rect* r, uint32_t sound) {
    const uint32_t st[2] = {u(r), sound};
    watcall_stack(game::gnw_button_draw_addr, 2, st, u(b), u(w), u(image), now);
}
void callback(uint32_t fn, uint32_t a, uint32_t b) { watcall(fn, a, b); }

// A button in the window's list (first), if it fits the window; flags 2 and 4 only for toggles
Button* button_create_internal_(uint32_t win, int32_t x, int32_t y, int32_t w, const uint32_t* st) {
    Win* wn = get(win);
    if (!wn) return 0;
    const int32_t h = (int32_t)st[0];
    if (x < 0 || y < 0 || w + x > (int32_t)watcall(game::gnw_window_get_width_addr, win) ||
        h + y > (int32_t)watcall(game::gnw_window_get_height_addr, win))
        return 0;
    Button* b = (Button*)watcall(game::gnw_mem_malloc_addr, 0x7c);
    if (!b) return 0;
    uint32_t flags = st[5];
    if (!(flags & 1)) {
        if (flags & 2) flags &= ~2u;
        if (flags & 4) flags &= ~4u;
    }
    int32_t id = 1;
    while (find(id, 0)) id++;
    b->rdown = -1;
    b->rup = -1;
    b->dnormal = b->dpressed = b->dhover = b->shown = b->mask = 0;
    b->on_enter = b->on_exit = b->on_down = b->on_up = b->on_rdown = b->on_rup = 0;
    b->snd_down = b->snd_up = 0;
    b->group = 0;
    b->prev = 0;
    b->id = id;
    b->rect.l = x;
    b->rect.t = y;
    b->flags = flags;
    b->rect.r = x + w - 1;
    b->enter = (int32_t)st[1];
    b->exit = (int32_t)st[2];
    b->down = (int32_t)st[3];
    b->up = (int32_t)st[4];
    b->normal = (uint8_t*)st[6];
    b->pressed = (uint8_t*)st[7];
    b->hover = (uint8_t*)st[8];
    b->rect.b = y + h - 1;
    b->next = wn->buttons;
    if (b->next) b->next->prev = b;
    wn->buttons = b;
    return b;
}
// From images (the caller's: flag 0x10000), drawn at once; its id
int32_t button_create_(uint32_t win, int32_t x, int32_t y, int32_t w, const uint32_t* st) {
    Win* wn = get(win);
    const uint32_t flags = st[8] | 0x10000;
    if (!inited() || !wn) return -1;
    if (!st[5] && (st[6] || st[7])) return -1;
    const uint32_t in[9] = {st[0], st[1], st[2], st[3], st[4], flags, st[5], st[6], st[7]};
    Button* b = (Button*)watcall_stack(game::gnw_button_create_internal_addr, 9, in, win, (uint32_t)x, (uint32_t)y, (uint32_t)w);
    if (!b) return -1;
    draw(b, wn, b->normal, 0, 0, 0);
    return b->id;
}
// A text button: its two images drawn here (the window's colour or texture, lightened, the label, bevels)
int32_t button_create_text_(uint32_t win, int32_t x, int32_t y, int32_t enter, const uint32_t* st) {
    Win* wn = get(win);
    if (!inited() || !wn) return -1;
    const uint32_t title = st[3];
    const int32_t bw = (int32_t)watcall(G(uint32_t, 0x45c380), title) + 0x10;
    const int32_t bh = (int32_t)watcall(G(uint32_t, 0x45c37c)) + 6;
    const uint32_t size = (uint32_t)(bw * bh);
    const uint32_t normal = watcall(game::gnw_mem_malloc_addr, size);
    if (!normal) return -1;
    const uint32_t pressed = watcall(game::gnw_mem_malloc_addr, size);
    if (!pressed) {
        watcall(game::gnw_internal_free_addr, normal);
        return -1;
    }
    if (wn->color == 0x100 && G(uint32_t, 0x4a39ac)) {
        const uint32_t t1[3] = {G(uint32_t, 0x4a39ac), (uint32_t)(wn->tx + x + 1), (uint32_t)(wn->ty + y + 1)};
        watcall_stack(game::gnw_buf_texture_addr, 3, t1, normal, (uint32_t)bw, (uint32_t)bh, (uint32_t)bw);
        const uint32_t t2[3] = {G(uint32_t, 0x4a39ac), (uint32_t)(wn->tx + x), (uint32_t)(wn->ty + y)};
        watcall_stack(game::gnw_buf_texture_addr, 3, t2, pressed, (uint32_t)bw, (uint32_t)bh, (uint32_t)bw);
    } else {
        const uint32_t f1[1] = {wn->color};
        watcall_stack(game::gnw_buf_fill_addr, 1, f1, normal, (uint32_t)bw, (uint32_t)bh, (uint32_t)bw);
        const uint32_t f2[1] = {wn->color};
        watcall_stack(game::gnw_buf_fill_addr, 1, f2, pressed, (uint32_t)bw, (uint32_t)bh, (uint32_t)bw);
    }
    watcall(game::gnw_lighten_buf_addr, normal, (uint32_t)bw, (uint32_t)bh, (uint32_t)bw);
    const uint32_t ink1[1] = {gnw_color(0x45c478) | 0x10000u};
    watcall_stack(G(uint32_t, 0x45c378), 1, ink1, normal + 8 + (uint32_t)(bw * 3), title, (uint32_t)bw, (uint32_t)bw);
    const uint32_t n1[4] = {(uint32_t)(bw - 3), (uint32_t)(bh - 3), gnw_color(0x45c470), gnw_color(0x45c474)};
    watcall_stack(game::gnw_draw_shaded_box_addr, 4, n1, normal, (uint32_t)bw, 2, 2);
    const uint32_t n2[4] = {(uint32_t)(bw - 2), (uint32_t)(bh - 2), gnw_color(0x45c470), gnw_color(0x45c474)};
    watcall_stack(game::gnw_draw_shaded_box_addr, 4, n2, normal, (uint32_t)bw, 1, 1);
    const uint32_t n3[3] = {(uint32_t)(bw - 1), (uint32_t)(bh - 1), inv(0)};
    watcall_stack(game::gnw_draw_box_addr, 3, n3, normal, (uint32_t)bw, 0, 0);
    const uint32_t ink2[1] = {gnw_color(0x45c478) | 0x10000u};
    watcall_stack(G(uint32_t, 0x45c378), 1, ink2, pressed + 9 + (uint32_t)(bw * 4), title, (uint32_t)bw, (uint32_t)bw);
    const uint32_t p1[4] = {(uint32_t)(bw - 3), (uint32_t)(bh - 3), gnw_color(0x45c474), gnw_color(0x45c470)};
    watcall_stack(game::gnw_draw_shaded_box_addr, 4, p1, pressed, (uint32_t)bw, 2, 2);
    const uint32_t p2[4] = {(uint32_t)(bw - 2), (uint32_t)(bh - 2), gnw_color(0x45c474), gnw_color(0x45c470)};
    watcall_stack(game::gnw_draw_shaded_box_addr, 4, p2, pressed, (uint32_t)bw, 1, 1);
    const uint32_t p3[3] = {(uint32_t)(bw - 1), (uint32_t)(bh - 1), inv(0)};
    watcall_stack(game::gnw_draw_box_addr, 3, p3, pressed, (uint32_t)bw, 0, 0);
    const uint32_t in[9] = {(uint32_t)bh, (uint32_t)enter, st[0], st[1], st[2], st[4], normal, pressed, 0};
    Button* b = (Button*)watcall_stack(game::gnw_button_create_internal_addr, 9, in, win, (uint32_t)x, (uint32_t)y, (uint32_t)bw);
    if (!b) {
        watcall(game::gnw_internal_free_addr, normal);
        watcall(game::gnw_internal_free_addr, pressed);
        return -1;
    }
    draw(b, wn, b->normal, 0, 0, 0);
    return b->id;
}
int32_t button_set_mouse_callbacks_(uint32_t id, uint32_t enter, uint32_t exit, uint32_t down, uint32_t up) {
    if (!inited()) return -1;
    Button* b = find(id, 0);
    if (!b) return -1;
    b->on_enter = enter;
    b->on_exit = exit;
    b->on_down = down;
    b->on_up = up;
    return 0;
}

// Drawn with an image (the pressed one for a toggle that's down; the disabled ones while disabled), within
// `clip` (window coordinates) or whole; on the screen at once with `now`; the press/release sound when the
// image changes, with `sound`
void button_draw_(Button* b, Win* w, uint8_t* image, uint32_t now, const Rect* clip, uint32_t sound) {
    uint8_t* was = 0;
    Rect r;
    if (!image) goto sounds;
    {
        Rect s = {b->rect.l + w->rect.l, b->rect.t + w->rect.t, b->rect.r + w->rect.l, b->rect.b + w->rect.t};
        if (clip) {
            if ((int32_t)watcall(game::gnw_rect_intersection_addr, u(&s), u(clip), u(&s)) == -1) return;
            r = {s.l - w->rect.l, s.t - w->rect.t, s.r - w->rect.l, s.b - w->rect.t};
        } else r = b->rect;
        if (image == b->normal && (b->flags & 0x20000)) image = b->pressed;
        if (b->flags & 8) {
            if (image == b->normal) image = b->dnormal;
            else if (image == b->pressed) image = b->dpressed;
            else if (image == b->hover) image = b->dhover;
        } else {
            if (image == b->dnormal) image = b->normal;
            else if (image == b->dpressed) image = b->pressed;
            else if (image == b->dhover) image = b->hover;
        }
        if (!image) goto sounds;
        if (!now) {
            const int32_t bw = b->rect.r - b->rect.l + 1;
            const int32_t cw = r.r - r.l + 1, ch = r.b - r.t + 1;
            const uint32_t st[6] = {u(image) + (uint32_t)(bw * (r.t - b->rect.t)) + (uint32_t)(r.l - b->rect.l), (uint32_t)cw,
                                    (uint32_t)ch, (uint32_t)bw, u(w->buf) + (uint32_t)r.l + (uint32_t)(r.t * w->w), (uint32_t)w->w};
            cdecl_call(b->flags & 0x20 ? game::gnw_trans_buf_to_buf_addr : game::gnw_buf_to_buf_addr, 6, st);
        }
        was = b->shown;
        b->shown = image;
        if (now) watcall(game::gnw_win_refresh_addr, u(w), u(&s), 0);
    }
sounds:
    if (!sound || was == image) return;
    if (image == b->pressed && b->snd_down) callback(b->snd_down, (uint32_t)b->id, (uint32_t)b->down);
    else if (image == b->normal && b->snd_up) callback(b->snd_up, (uint32_t)b->id, (uint32_t)b->up);
}
// The window's buttons drawn within a rectangle (screen coordinates), last made first
void button_refresh_(Win* w, const Rect* r) {
    Button* b = w->buttons;
    if (!b) return;
    while (b->next) b = b->next;
    for (; b; b = b->prev) draw(b, w, b->shown, 0, r, 0);
}
// Is the mouse over it (in its rectangle, and on its mask if it has one)
uint32_t button_under_mouse_(Button* b, const Rect* r) {
    const uint32_t in = watcall(game::gnw_mouse_click_in_addr, (uint32_t)r->l, (uint32_t)r->t, (uint32_t)r->r, (uint32_t)r->b);
    if (!in || !b->mask) return in;
    int32_t x, y;
    watcall(game::gnw_mouse_get_position_addr, u(&x), u(&y));
    x -= r->l;
    y -= r->t;
    return b->mask[(b->rect.r - b->rect.l + 1) * y + x];
}
int32_t button_get_window_id_(uint32_t id) {
    if (!inited()) return -1;
    Win* w;
    if (!find(id, &w)) return -1;
    return w->id;
}
// A radio button going down: the others up (a radio set: flag 0x40000), or refused when the group's full
int32_t button_check_group_(Button* b) {
    if (!b->group) return 0;
    if (b->flags & 0x40000) {
        if (b->group->down > 0)
            for (int32_t i = 0; i < b->group->n; i++) {
                Button* o = b->group->buttons[i];
                if (!(o->flags & 0x20000)) continue;
                o->flags &= ~0x20000u;
                Win* w;
                find(o->id, &w);
                draw(o, w, o->normal, 1, 0, 1);
                if (o->on_up) callback(o->on_up, (uint32_t)o->id, (uint32_t)o->up);
            }
    } else if (b->group->down >= b->group->max) {
        if (b->group->full) callback(b->group->full, (uint32_t)b->id, u(b->group));
        return -1;
    }
    if (!(b->flags & 0x20000)) b->group->down++;
    return 0;
}
// Freed: its images (unless the caller's), and out of its radio group (a button its group doesn't list
// stays allocated)
void button_free_(Button* b) {
    if (!(b->flags & 0x10000)) {
        uint8_t* const images[6] = {b->normal, b->pressed, b->hover, b->dnormal, b->dpressed, b->dhover};
        for (uint8_t* p : images)
            if (p) watcall(game::gnw_internal_free_addr, u(p));
    }
    if (b->group) {
        int32_t i = 0;
        for (; i < b->group->n; i++)
            if (b->group->buttons[i] == b) break;
        if (i == b->group->n) return;
        for (int32_t j = i + 1; j < b->group->n; j++) b->group->buttons[j - 1] = b->group->buttons[j];
        b->group->n--;
    }
    watcall(game::gnw_internal_free_addr, u(b));
}
int32_t button_destroy_(uint32_t id) {
    if (!inited()) return -1;
    Win* w;
    Button* b = find(id, &w);
    if (!b) return -1;
    if (!b->prev) w->buttons = b->next;
    else b->prev->next = b->next;
    if (b->next) b->next->prev = b->prev;
    const uint32_t st[2] = {(uint32_t)(b->rect.b - b->rect.t + 1), w->color};
    watcall_stack(game::gnw_window_fill_addr, 2, st, (uint32_t)w->id, (uint32_t)b->rect.l, (uint32_t)b->rect.t,
                  (uint32_t)(b->rect.r - b->rect.l + 1));
    if (b == w->over) w->over = 0;
    if (b == w->pressed) w->pressed = 0;
    watcall(game::gnw_button_free_addr, u(b));
    return 0;
}

// A pass of the mouse over a window's buttons: the key the event gives (enter, exit, press, release), the
// images, the callbacks. -1 when the window's hidden or nothing happened outside it.
uint8_t* look(Button* b) { return (b->flags & 1) && (b->flags & 0x20000) ? b->pressed : b->normal; }
int32_t check_buttons_(Win* w, int32_t* key) {
    Button* b = w->over;
    Button* scan = w->buttons;
    uint32_t cb = 0, btns = 0;
    Rect r;
    if (w->flags & 8) return -1;
    if (b) r = {b->rect.l + w->rect.l, b->rect.t + w->rect.t, b->rect.r + w->rect.l, b->rect.b + w->rect.t};
    else if (w->pressed) {
        Button* p = w->pressed;
        r = {p->rect.l + w->rect.l, p->rect.t + w->rect.t, p->rect.r + w->rect.l, p->rect.b + w->rect.t};
    }
    *key = -1;
    if (!watcall(game::gnw_mouse_click_in_addr, (uint32_t)w->rect.l, (uint32_t)w->rect.t, (uint32_t)w->rect.r, (uint32_t)w->rect.b)) {
        if (b) {
            *key = b->exit;
            draw(b, w, look(b), 1, 0, 1);
            w->over = 0;
        }
        if (*key == -1) return -1;
        last_win() = w->id;
        if (b->flags & 8) {
            *key = -1;
            return 0;
        }
        goto exit_callback;
    }
    btns = watcall(game::gnw_mouse_get_buttons_addr);
    if (!(w->flags & 0x40) && (btns & 1)) watcall(game::gnw_window_show_addr, (uint32_t)w->id);
    else if (!btns) w->pressed = 0;
    if (b) {
        if (!watcall(game::gnw_button_under_mouse_addr, u(b), u(&r))) {
            if (!(b->flags & 8)) *key = b->exit;
            draw(b, w, look(b), 1, 0, 1);
            w->over = 0;
            last_win() = w->id;
            if (b->flags & 8) return 0;
            goto exit_callback;
        }
        scan = b;
    } else if (w->pressed && watcall(game::gnw_button_under_mouse_addr, u(w->pressed), u(&r))) {
        Button* p = w->pressed;
        if (!(p->flags & 8)) *key = p->enter;
        draw(p, w, look(p), 1, 0, 1);
        w->over = p;
        last_win() = w->id;
        if (p->flags & 8) return 0;
        if (!p->on_enter) return 0;
        callback(p->on_enter, (uint32_t)p->id, (uint32_t)*key);
        if (p->flags & 0x40) return 0;
        *key = -1;
        return 0;
    }
    // the mouse left another window's button
    if (last_win() != -1 && last_win() != w->id) {
        Win* o = get((uint32_t)last_win());
        if (o) {
            last_win() = -1;
            Button* ob = o->over;
            if (ob) {
                if (!(ob->flags & 8)) *key = ob->exit;
                draw(ob, o, look(ob), 1, 0, 1);
                o->over = 0;
                o->pressed = 0;
                b = ob;
                if (b->flags & 8) return 0;
                goto exit_callback;
            }
        }
    }
    for (b = scan; b; b = b->next) {
        if (b->flags & 8) continue;
        r = {b->rect.l + w->rect.l, b->rect.t + w->rect.t, b->rect.r + w->rect.l, b->rect.b + w->rect.t};
        if (!watcall(game::gnw_button_under_mouse_addr, u(b), u(&r))) continue;
        if (b->flags & 8) goto hover;
        if (btns & 3) {                                                  // a press
            if ((btns & 2) && !(b->flags & 0x80000)) {
                b = 0;
                goto done;
            }
            if (b != w->over && b != w->pressed) goto done;
            w->over = b;
            w->pressed = b;
            if (b->flags & 1) {
                if (b->flags & 2) {
                    if (b->flags & 0x20000) {
                        if (!(b->flags & 4)) {
                            if (b->group) b->group->down--;
                            if (btns & 1) { *key = b->up; cb = b->on_up; }
                            else { *key = b->rup; cb = b->on_rup; }
                            b->flags &= ~0x20000u;
                        }
                    } else {
                        if ((int32_t)watcall(game::gnw_button_check_group_addr, u(b)) == -1) {
                            b = 0;
                            goto done;
                        }
                        if (btns & 1) { *key = b->down; cb = b->on_down; }
                        else { *key = b->rdown; cb = b->on_rdown; }
                        b->flags |= 0x20000;
                    }
                }
            } else {
                if ((int32_t)watcall(game::gnw_button_check_group_addr, u(b)) == -1) {
                    b = 0;
                    goto done;
                }
                if (btns & 1) { *key = b->down; cb = b->on_down; }
                else { *key = b->rdown; cb = b->on_rdown; }
            }
            draw(b, w, b->pressed, 1, 0, 1);
            goto done;
        }
        {                                                                // a release
            Button* p = w->pressed;
            if (b != p || !(btns & 0x30)) goto hover;
            w->pressed = 0;
            w->over = p;
            if (p->flags & 1) {
                if (!(p->flags & 2)) {
                    if (p->flags & 0x20000) {
                        if (!(p->flags & 4)) {
                            if (p->group) p->group->down--;
                            if (btns & 0x10) { *key = b->up; cb = b->on_up; }
                            else { *key = b->rup; cb = b->on_rup; }
                            b->flags &= ~0x20000u;
                        }
                    } else {
                        if ((int32_t)watcall(game::gnw_button_check_group_addr, u(p)) == -1) {
                            draw(p, w, p->normal, 1, 0, 1);
                            b = 0;
                            goto done;
                        }
                        if (btns & 0x10) { *key = p->down; cb = p->on_down; }
                        else { *key = p->rdown; cb = p->on_rdown; }
                        b->flags |= 0x20000;
                    }
                }
            } else {
                if ((p->flags & 0x20000) && p->group) p->group->down--;
                if (btns & 0x10) { *key = b->up; cb = b->on_up; }
                else { *key = b->rup; cb = b->on_rup; }
            }
            if (b->hover) draw(b, w, b->hover, 1, 0, 1);
            else draw(b, w, b->normal, 1, 0, 1);
            goto done;
        }
    hover:
        if (w->over || btns) goto done;
        w->over = b;
        if (!(b->flags & 8)) {
            *key = b->enter;
            cb = b->on_enter;
        }
        draw(b, w, b->hover, 1, 0, 1);
        goto done;
    }
done:
    if (!b) {
        if ((w->flags & 0x80) && (btns & 3) && !(btns & 0xc)) watcall(game::gnw_win_drag_addr, (uint32_t)w->id);
    } else if ((b->flags & 0x10) && (btns & 3) && !(btns & 0xc)) {
        watcall(game::gnw_win_drag_addr, (uint32_t)w->id);
        draw(b, w, b->normal, 1, 0, 1);
    }
    last_win() = w->id;
    if (b && cb) {
        callback(cb, (uint32_t)b->id, (uint32_t)*key);
        if (!(b->flags & 0x40)) *key = -1;
    }
    return 0;
exit_callback:
    if (!b->on_exit) return 0;
    callback(b->on_exit, (uint32_t)b->id, (uint32_t)*key);
    if (b->flags & 0x40) return 0;
    *key = -1;
    return 0;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(create) { return (uint32_t)button_create_(a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, a.stack); }
ADAPTER(create_text) { return (uint32_t)button_create_text_(a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, a.stack); }
ADAPTER(set_mouse_callbacks) { return (uint32_t)button_set_mouse_callbacks_(a.eax, a.edx, a.ebx, a.ecx, a.stack[0]); }
ADAPTER(create_internal) { return u(button_create_internal_(a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, a.stack)); }
ADAPTER(check_buttons) { return (uint32_t)check_buttons_((Win*)a.eax, (int32_t*)a.edx); }
ADAPTER(under_mouse) { return button_under_mouse_((Button*)a.eax, (const Rect*)a.edx); }
ADAPTER(get_window_id) { return (uint32_t)button_get_window_id_(a.eax); }
ADAPTER(destroy) { return (uint32_t)button_destroy_(a.eax); }
ADAPTER(free) { button_free_((Button*)a.eax); return 0; }
ADAPTER(check_group) { return (uint32_t)button_check_group_((Button*)a.eax); }
ADAPTER(draw) {
    button_draw_((Button*)a.eax, (Win*)a.edx, (uint8_t*)a.ebx, a.ecx, (const Rect*)a.stack[0], a.stack[1]);
    return 0;
}
ADAPTER(refresh) { button_refresh_((Win*)a.eax, (const Rect*)a.edx); return 0; }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_key(const WatcomArgs& a, PortRegion* r, int max) {   // the key, in the caller's frame
    r[0] = {(void*)a.edx, 4};
    return 1 + heap_footprint(a, r + 1, max - 1);
}

// (the callbacks are the game's; check_buttons can drag a window, which runs the mouse loop: not shadowed)
PORT_FN(gnw_button_create, create_in, 0x24, fp_heap, 0, 0x56, 0x57, 0x55, 0x8b, 0x6c)
PORT_FN(gnw_button_create_text, create_text_in, 0x14, fp_heap, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_button_set_mouse_callbacks, set_mouse_callbacks_in, 4, 0, 0, 0x56, 0x89, 0xd6, 0x83, 0x3d)
PORT_FN(gnw_button_create_internal, create_internal_in, 0x24, fp_heap, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_check_buttons, check_buttons_in, 0, fp_key, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(gnw_button_under_mouse, under_mouse_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x83)
PORT_FN(gnw_button_get_window_id, get_window_id_in, 0, 0, 0, 0x52, 0x83, 0xec, 0x04, 0x83)
PORT_FN(gnw_button_destroy, destroy_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_button_free, free_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_button_check_group, check_group_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_button_draw, draw_in, 8, fp_heap, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_button_refresh, refresh_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x55)
