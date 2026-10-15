// bmport -- rewrites from graf.c (see graf_lib.h): the player colour remaps (graf_make_remap and its "<n>.rmp"
// cache), the player colours, the remap debug window (its draw, its arrow/player/reset buttons, open / close /
// toggle), and text and boxes (graf_print and its wrappers, the nine-slice blit and the dialog frame fill).
//
// Every call to another game function goes through its address (the C library's file I/O, sprintf and memset
// too; the font procs through the pointers at 0x45c378..). The debug window's buttons get the ORIGINAL
// addresses of the graf_remap_* callbacks, as the original passes them.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "graf_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline uint8_t rgb555(uint32_t i) { return graf_rgb555_to_index[i]; }
const uint32_t k_white = 0x7fff;            // rgb555_to_index[0x7fff]

uint32_t sprintf_(uint32_t buf, uint32_t fmt, int n, const uint32_t* rest) {
    uint32_t args[8] = {buf, fmt};
    for (int i = 0; i < n; i++) args[2 + i] = rest[i];
    return cdecl_call(game::sprintf_addr, 2 + n, args);
}
// gnw_window_draw_text(win, str, w, x, [y, colour]) (callee pops 8)
uint32_t draw_text_(uint32_t win, uint32_t str, uint32_t w, uint32_t x, uint32_t y, uint32_t colour) {
    const uint32_t st[2] = {y, colour};
    return watcall_stack(game::gnw_window_draw_text_addr, 2, st, win, str, w, x);
}
// gnw_buf_to_buf / gnw_trans_buf_to_buf (cdecl: src, w, h, src_pitch, dst, dst_pitch)
uint32_t blit_(uint32_t fn, uint32_t src, int32_t w, int32_t h, int32_t sp, uint32_t dst, int32_t dp) {
    const uint32_t args[6] = {src, (uint32_t)w, (uint32_t)h, (uint32_t)sp, dst, (uint32_t)dp};
    return cdecl_call(fn, 6, args);
}

// graf_make_remap 0x414a65 (n, r, g, b, [no_cache]; ret 4): player n's three percentages stored (low bytes).
// Unless no_cache, "<n>.rmp" ("rb", cwd): fread 256 bytes into the table, three fgetc into the percentages
// (EOF -> 0xff), fclose, then every 0 entry becomes its own index; EAX = 255 (the loop's last i). Otherwise
// (or when it won't open) the table is computed from the system palette, with the FULL 32-bit r/g/b arguments
// (not the stored bytes): entry i (palette bytes R,G,B) keeps i unless G > R && G > B (unsigned); then avg =
// (R+B)/2, t_c = avg + (G-avg)*pct_c/100 (signed), and the nearest of the 256 entries (squared distance, int32
// wrapping, strict '<' against 99999 to start, best index starts at i; gnw_get_system_palette is re-called
// for each searched entry). Then "<n>.rmp" ("wb"): fwrite 256, fputc r, g, b (the stored bytes), fclose;
// EAX = fclose's, or 0 when "wb" won't open.
uint32_t make_remap_(int32_t n, int32_t r, int32_t g, int32_t b, int32_t no_cache) {
    char name[0x50];
    graf_remap_red[n] = (uint8_t)r;
    graf_remap_green[n] = (uint8_t)g;
    graf_remap_blue[n] = (uint8_t)b;
    const uint32_t nn = (uint32_t)n;
    sprintf_(u(name), 0x45917f, 1, &nn);
    if (no_cache == 0) {
        const uint32_t fp = watcall(game::fopen_addr, u(name), 0x459186);   // "rb"
        if (fp) {
            watcall(game::fread_addr, u(graf_remap_tables[n]), 0x100, 1, fp);
            graf_remap_red[n] = (uint8_t)watcall(game::fgetc_addr, fp);
            graf_remap_green[n] = (uint8_t)watcall(game::fgetc_addr, fp);
            graf_remap_blue[n] = (uint8_t)watcall(game::fgetc_addr, fp);
            watcall(game::fclose_addr, fp);
            for (int32_t i = 0; i < 0x100; i++)
                if (graf_remap_tables[n][i] == 0) graf_remap_tables[n][i] = (uint8_t)i;
            return 0xff;
        }
    }
    uint8_t* out = graf_remap_tables[n];
    const uint8_t* p = (const uint8_t*)watcall(game::gnw_get_system_palette_addr, u(out));
    for (int32_t i = 0; i < 0x100; i++, p += 3, out++) {
        if (!(p[1] > p[0] && p[1] > p[2])) {
            *out = (uint8_t)i;
            continue;
        }
        const int32_t gg = p[1];
        const int32_t avg = ((int32_t)p[2] + (int32_t)p[0]) / 2;
        const int32_t tr = avg + (int32_t)((uint32_t)(gg - avg) * (uint32_t)r) / 100;
        const int32_t tg = avg + (int32_t)((uint32_t)(gg - avg) * (uint32_t)g) / 100;
        const int32_t tb = avg + (int32_t)((uint32_t)(gg - avg) * (uint32_t)b) / 100;
        int32_t best = 99999, best_i = i;
        const uint8_t* q = (const uint8_t*)watcall(game::gnw_get_system_palette_addr);
        for (int32_t j = 0; j < 0x100; j++, q += 3) {
            const uint32_t dg = (uint32_t)((int32_t)q[1] - tg);
            const uint32_t dr = (uint32_t)((int32_t)q[0] - tr);
            const uint32_t db = (uint32_t)((int32_t)q[2] - tb);
            const int32_t d = (int32_t)(dg * dg + dr * dr + db * db);
            if (d < best) {
                best = d;
                best_i = j;
            }
        }
        *out = (uint8_t)best_i;
    }
    const uint32_t fp = watcall(game::fopen_addr, u(name), 0x459189);       // "wb"
    if (!fp) return 0;
    watcall(game::fwrite_addr, u(graf_remap_tables[n]), 0x100, 1, fp);
    watcall(game::fputc_addr, graf_remap_red[n], fp);
    watcall(game::fputc_addr, graf_remap_green[n], fp);
    watcall(game::fputc_addr, graf_remap_blue[n], fp);
    return watcall(game::fclose_addr, fp);
}

// graf_player_color 0x41672f: team play -> misc_team_color(you_get_team(player)); else
// rgb555_to_index[min(r/3,31) << 10 | min(g/3,31) << 5 | min(b/3,31)] of the player's percentage bytes.
uint32_t player_color_(int32_t player, const WatcomArgs& a) {
    if (graf_opt_team_play != 0) {
        const uint32_t team = watcall(game::you_get_team_addr, (uint32_t)player, a.edx, a.ebx, a.ecx);
        return watcall(game::misc_team_color_addr, team, a.edx, a.ebx, a.ecx);
    }
    int32_t r = graf_remap_red[player] / 3, g = graf_remap_green[player] / 3, b = graf_remap_blue[player] / 3;
    if (r >= 0x1f) r = 0x1f;
    if (g >= 0x1f) g = 0x1f;
    if (b >= 0x1f) b = 0x1f;
    return rgb555((uint32_t)(r << 10 | g << 5 | b));
}

// graf_player_text_color 0x416867: team play -> rgb555_to_index[0]; player 1 -> [0x7fff]; else [0].
uint32_t player_text_color_(int32_t player) {
    if (graf_opt_team_play != 0) return rgb555(0);
    if (player == 1) return rgb555(k_white);
    return rgb555(0);
}

// graf_remap_print_value 0x415e81 (x, y, value, colour): "%u" drawn in the debug window, width 0x3c.
uint32_t remap_print_value_(int32_t x, int32_t y, uint32_t value, uint32_t colour) {
    char s[0x68];
    sprintf_(u(s), 0x4591de, 1, &value);
    return draw_text_((uint32_t)graf_remap_win, u(s), 0x3c, (uint32_t)x, (uint32_t)y, colour);
}

// graf_remap_debug_draw 0x415ed1: closed -> nothing (EAX as it came). Open: title (0x4591e1, player twice) at
// (0xa, 0xa) w 0xc8 white; the three percentages at (0x32, 0x28/0x50/0x78) in rgb555 [0x7d4a]/[0x2bea]/[0x2bff];
// a 0x32 x 0x32 swatch at (0xc8, 0x3c) of rgb555[(r*31/100) << 10 | (g*31/100) << 5 | b*31/100] (ORed, not
// clamped: percentages above 100 overlap fields / index past 0x7fff); gnw_window_refresh's EAX.
uint32_t remap_debug_draw_(uint32_t eax_in) {
    if (graf_remap_win_open == 0) return eax_in;
    char s[0x68];
    const uint32_t pl[2] = {(uint32_t)graf_remap_player, (uint32_t)graf_remap_player};
    sprintf_(u(s), 0x4591e1, 2, pl);
    draw_text_((uint32_t)graf_remap_win, u(s), 0xc8, 0xa, 0xa, rgb555(k_white));
    watcall(game::graf_remap_print_value_addr, 0x32, 0x28, graf_remap_red[graf_remap_player], rgb555(0x7d4a));
    watcall(game::graf_remap_print_value_addr, 0x32, 0x50, graf_remap_green[graf_remap_player], rgb555(0x2bea));
    watcall(game::graf_remap_print_value_addr, 0x32, 0x78, graf_remap_blue[graf_remap_player], rgb555(0x2bff));
    const int32_t pr = graf_remap_red[graf_remap_player] * 0x1f / 100;
    const int32_t pg = graf_remap_green[graf_remap_player] * 0x1f / 100;
    const int32_t pb = graf_remap_blue[graf_remap_player] * 0x1f / 100;
    const uint32_t colour = rgb555((uint32_t)(pr << 10 | pg << 5 | pb));
    const uint32_t st[2] = {0x32, colour};
    watcall_stack(game::gnw_window_fill_addr, 2, st, (uint32_t)graf_remap_win, 0xc8, 0x3c, 0x32);
    return watcall(game::gnw_window_refresh_addr, (uint32_t)graf_remap_win);
}

// graf_remap_rebuild 0x41604c: graf_make_remap(player, r, g, b, no_cache 1) from the stored bytes; its EAX.
uint32_t remap_rebuild_() {
    const int32_t p = graf_remap_player;
    const uint32_t st[1] = {1};
    return watcall_stack(game::graf_make_remap_addr, 1, st, (uint32_t)p, graf_remap_red[p], graf_remap_green[p],
                         graf_remap_blue[p]);
}

// The arrow callbacks (0x416094..0x4161de): byte arithmetic on the current player's percentage, then
// graf_remap_rebuild (its EAX). down: > 5 (unsigned) -> -5 else 0; blue down: != 0 -> -5 (1..4 wrap to
// 252..255) else 0; up: < 100 -> +5 (96..99 give 101..104) else 100.
uint32_t pct_down_(uint8_t* pct) {
    uint8_t& v = pct[graf_remap_player];
    if (v > 5) v = (uint8_t)(v - 5);
    else v = 0;
    return watcall(game::graf_remap_rebuild_addr);
}
uint32_t blue_down_() {
    uint8_t& v = graf_remap_blue[graf_remap_player];
    if (v != 0) v = (uint8_t)(v - 5);
    else v = 0;
    return watcall(game::graf_remap_rebuild_addr);
}
uint32_t pct_up_(uint8_t* pct) {
    uint8_t& v = pct[graf_remap_player];
    if (v < 100) v = (uint8_t)(v + 5);
    else v = 100;
    return watcall(game::graf_remap_rebuild_addr);
}

// graf_remap_prev_player 0x416220 / next 0x41624e: wrap 0..9; no rebuild, no redraw; EAX as it came.
uint32_t remap_prev_player_(uint32_t eax_in) {
    graf_remap_player--;
    if (graf_remap_player < 0) graf_remap_player = 9;
    return eax_in;
}
uint32_t remap_next_player_(uint32_t eax_in) {
    graf_remap_player++;
    if (graf_remap_player >= 10) graf_remap_player = 0;
    return eax_in;
}

// graf_remap_reset 0x41627c: the player's percentages from value_get(0xc8 + 5p, +1, +2) (low bytes, the
// player re-read for each), then graf_remap_rebuild (its EAX).
uint32_t remap_reset_() {
    graf_remap_red[graf_remap_player] =
        (uint8_t)watcall(game::value_get_addr, (uint32_t)(graf_remap_player * 5 + GRAF_VALUE_REMAP_BASE));
    graf_remap_green[graf_remap_player] =
        (uint8_t)watcall(game::value_get_addr, (uint32_t)(graf_remap_player * 5 + GRAF_VALUE_REMAP_BASE + 1));
    graf_remap_blue[graf_remap_player] =
        (uint8_t)watcall(game::value_get_addr, (uint32_t)(graf_remap_player * 5 + GRAF_VALUE_REMAP_BASE + 2));
    return watcall(game::graf_remap_rebuild_addr);
}

// A text button in the debug window (gnw_button_create_text(win, x, y, 0, [0, 0, 0, text, 0])) and its
// mouse callback (gnw_button_set_mouse_callbacks(btn, 0, 0, 0, [fn])).
void remap_button_(int32_t x, int32_t y, uint32_t text, uint32_t fn) {
    const uint32_t st[5] = {0, 0, 0, text, 0};
    const uint32_t btn = watcall_stack(game::gnw_button_create_text_addr, 5, st, (uint32_t)graf_remap_win,
                                       (uint32_t)x, (uint32_t)y, 0);
    watcall_stack(game::gnw_button_set_mouse_callbacks_addr, 1, &fn, btn, 0, 0, 0);
}

// graf_remap_window_open 0x4162f0: already open -> nothing (EAX as it came). Else open = 1 (before the
// create), window (0x28, 0x28, 0x12c x 0x100, rgb555[0x294a], flags 0x84) -> graf_remap_win (not checked),
// border, the eight arrow buttons, the label, the reset button, gnw_mouse_show's EAX.
uint32_t remap_window_open_(uint32_t eax_in) {
    if (graf_remap_win_open != 0) return eax_in;
    graf_remap_win_open = 1;
    const uint32_t st[2] = {rgb555(0x294a), 0x84};
    graf_remap_win = (int32_t)watcall_stack(game::gnw_window_create_addr, 2, st, 0x28, 0x28, 0x12c, 0x100);
    watcall(game::gnw_window_draw_border_addr, (uint32_t)graf_remap_win);
    remap_button_(0xa, 0x28, 0x4591fa, game::graf_remap_red_up_addr);
    remap_button_(0x5a, 0x28, 0x4591fc, game::graf_remap_red_down_addr);
    remap_button_(0xa, 0x50, 0x4591fa, game::graf_remap_green_up_addr);
    remap_button_(0x5a, 0x50, 0x4591fc, game::graf_remap_green_down_addr);
    remap_button_(0xa, 0x78, 0x4591fa, game::graf_remap_blue_up_addr);
    remap_button_(0x5a, 0x78, 0x4591fc, game::graf_remap_blue_down_addr);
    remap_button_(0xa, 0xe2, 0x4591fa, game::graf_remap_next_player_addr);
    remap_button_(0x28, 0xe2, 0x4591fc, game::graf_remap_prev_player_addr);
    draw_text_((uint32_t)graf_remap_win, 0x4591fe, 0xc8, 0x46, 0xe2, rgb555(k_white));
    remap_button_(0xa, 0xba, 0x459214, game::graf_remap_reset_addr);
    return watcall(game::gnw_mouse_show_addr);
}

// graf_remap_window_close 0x416591: open -> open = 0, destroy, graf_remap_win = 0, gnw_mouse_hide's EAX;
// closed -> EAX as it came.
uint32_t remap_window_close_(uint32_t eax_in) {
    if (graf_remap_win_open == 0) return eax_in;
    graf_remap_win_open = 0;
    watcall(game::gnw_window_destroy_addr, (uint32_t)graf_remap_win);
    graf_remap_win = 0;
    return watcall(game::gnw_mouse_hide_addr);
}

// graf_remap_window_toggle 0x4165d2: close if open else open (both get the caller's registers; their EAX).
uint32_t remap_window_toggle_(const WatcomArgs& a) {
    if (graf_remap_win_open != 0) return watcall(game::graf_remap_window_close_addr, a.eax, a.edx, a.ebx, a.ecx);
    return watcall(game::graf_remap_window_open_addr, a.eax, a.edx, a.ebx, a.ecx);
}

// graf_print_boxed 0x4168ff (win, str, w, x, [y, colour, bg]; ret 0xc): text_width(str) called and dropped;
// h = text_height(); graf_fill_rect(x, y, w, h, bg) on the DRAW TARGET; gnw_window_draw_text(win, str, w, x, y,
// colour | 0x2000000); its EAX.
uint32_t print_boxed_(uint32_t win, uint32_t str, int32_t w, int32_t x, int32_t y, uint32_t colour, uint32_t bg) {
    watcall(graf_text_width_proc, str, str, (uint32_t)w, (uint32_t)x);
    const int32_t h = (int32_t)watcall(graf_text_height_proc, (uint32_t)w, str, (uint32_t)w, (uint32_t)x);
    watcall_stack(game::graf_fill_rect_addr, 1, &bg, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
    return draw_text_(win, str, (uint32_t)w, (uint32_t)x, (uint32_t)y, colour | GRAF_TEXT_NO_BG);
}

// graf_print 0x41696c (win, str, max_w, x, [y, colour, outline]; ret 0xc): tw = text_width < max_w ?
// text_width (called again) : max_w; box tw+2 x text_height+4, mem_malloc'd (line 0x3bd) and memset 0. The
// outline at offsets 0, 2*bw+2, 2*bw, 2 then the text at bw+1 (text_to_buf(buf+off, str, bw-2, bw, colour |
// 0x2000000)). Off the window (x+bw > width, then y+bh > height; signed): sprintf 0x45924e (x, y, bw, bh),
// clue, misc_fatal_exit(0x69) -- and on, if it returns. gnw_trans_buf_to_buf into the window buffer at
// y*width + x (width read twice, then the buffer); mem_free (line 0x3ce); its EAX. No refresh.
uint32_t print_(uint32_t win, uint32_t str, int32_t max_w, int32_t x, int32_t y, uint32_t colour, uint32_t outline) {
    int32_t tw;
    if ((int32_t)watcall(graf_text_width_proc, str, str, (uint32_t)max_w, (uint32_t)x) < max_w)
        tw = (int32_t)watcall(graf_text_width_proc, str, str, (uint32_t)max_w, (uint32_t)x);
    else
        tw = max_w;
    const int32_t bw = tw + 2;
    const int32_t bh = (int32_t)watcall(graf_text_height_proc, (uint32_t)bw, str, (uint32_t)max_w, (uint32_t)x) + 4;
    const uint32_t buf = watcall(game::mem_malloc_addr, (uint32_t)(bw * bh), GRAF_FILE_TAG, 0x3bd, (uint32_t)x);
    watcall(game::memset_addr, buf, 0, (uint32_t)(bw * bh), (uint32_t)x);
    const uint32_t offs[4] = {0, (uint32_t)(bw * 2 + 2), (uint32_t)(bw * 2), 2};
    const uint32_t oc = outline | GRAF_TEXT_NO_BG;
    for (uint32_t off : offs)
        watcall_stack(graf_text_to_buf_proc, 1, &oc, buf + off, str, (uint32_t)(bw - 2), (uint32_t)bw);
    const uint32_t cc = colour | GRAF_TEXT_NO_BG;
    watcall_stack(graf_text_to_buf_proc, 1, &cc, buf + (uint32_t)bw + 1, str, (uint32_t)(bw - 2), (uint32_t)bw);
    if (x + bw > (int32_t)watcall(game::gnw_window_get_width_addr, win, (uint32_t)(x + bw)) ||
        y + bh > (int32_t)watcall(game::gnw_window_get_height_addr, win, (uint32_t)(y + bh))) {
        char msg[0x68];
        const uint32_t v[4] = {(uint32_t)x, (uint32_t)y, (uint32_t)bw, (uint32_t)bh};
        sprintf_(u(msg), 0x45924e, 4, v);
        watcall(game::clue_addr, u(msg));
        watcall(game::misc_fatal_exit_addr, GRAF_FATAL_BAD_IMAGE);
    }
    const int32_t pitch = (int32_t)watcall(game::gnw_window_get_width_addr, win);
    const uint32_t row = (uint32_t)y * watcall(game::gnw_window_get_width_addr, win);
    const uint32_t dst = watcall(game::gnw_window_get_buffer_addr, win, row) + row + (uint32_t)x;
    blit_(game::gnw_trans_buf_to_buf_addr, buf, bw, bh, bw, dst, pitch);
    return watcall(game::mem_free_addr, buf, GRAF_FILE_TAG, 0x3ce);
}

// graf_print_centered_v 0x4172ba (win, str, cx, y, [colour, outline]; ret 8): centres horizontally:
// bw = text_width(str) + 2; graf_print(win, str, bw, cx - bw/2, [y, colour, outline]); its EAX.
uint32_t print_centered_v_(uint32_t win, uint32_t str, int32_t cx, int32_t y, uint32_t colour, uint32_t outline) {
    const int32_t bw = (int32_t)watcall(graf_text_width_proc, str, str, (uint32_t)cx, (uint32_t)y) + 2;
    const uint32_t st[3] = {(uint32_t)y, colour, outline};
    return watcall_stack(game::graf_print_addr, 3, st, win, str, (uint32_t)bw, (uint32_t)(cx - bw / 2));
}

// graf_blit_nine_slice 0x416b43 (src, src_w, src_h, dst, [dst_w, dst_h]; ret 8): cells cw = src_w/3,
// ch = src_h/3 (signed). Each piece: source cell (sx, sy) (pitch src_w), dest rect from (dx, dy) to (dx2, dy2),
// cut to w = (dx2 < dst_w ? dx2 : dst_w) - dx, h likewise; gnw_buf_to_buf. Order: the centre cell tiled
// (x outer, y inner, steps cw / ch), the top and bottom edges per x step, the left and right edges per y step,
// then the corners TL, TR, BL, BR. cw or ch 0 with a positive dst size loops forever. EAX: the last blit's.
struct NineSlice {
    uint32_t src, dst;
    int32_t src_w, dst_w, dst_h;
    uint32_t piece(int32_t sx, int32_t sy, int32_t dx, int32_t dy, int32_t dx2, int32_t dy2) const {
        const int32_t w = (dx2 < dst_w ? dx2 : dst_w) - dx;
        const int32_t h = (dy2 < dst_h ? dy2 : dst_h) - dy;
        return blit_(game::gnw_buf_to_buf_addr, (uint32_t)(sy * src_w) + src + (uint32_t)sx, w, h, src_w,
                     (uint32_t)(dy * dst_w) + dst + (uint32_t)dx, dst_w);
    }
};
uint32_t blit_nine_slice_(uint32_t src, int32_t src_w, int32_t src_h, uint32_t dst, int32_t dst_w, int32_t dst_h) {
    const NineSlice s = {src, dst, src_w, dst_w, dst_h};
    const int32_t cw = src_w / 3, ch = src_h / 3;
    for (int32_t i = 0; dst_w > i; i += cw)
        for (int32_t j = 0; dst_h > j; j += ch) s.piece(cw, ch, i, j, i + cw, j + ch);
    for (int32_t i = 0; dst_w > i; i += cw) {
        s.piece(cw, 0, i, 0, i + cw, ch);
        s.piece(cw, ch * 2, i, dst_h - ch, i + cw, dst_h);
    }
    for (int32_t j = 0; dst_h > j; j += ch) {
        s.piece(0, ch, 0, j, cw, j + ch);
        s.piece(cw * 2, ch, dst_w - cw, j, dst_w, j + ch);
    }
    s.piece(0, 0, 0, 0, cw, ch);
    s.piece(cw * 2, 0, dst_w - cw, 0, dst_w, ch);
    s.piece(0, ch * 2, 0, dst_h - ch, cw, dst_h);
    return s.piece(cw * 2, ch * 2, dst_w - cw, dst_h - ch, dst_w, dst_h);
}

// graf_window_fill_frame 0x41726b (win): graf_blit_nine_slice(graf_dialog_pic, _w, _h, window buffer,
// [width, height]) -- height, width, buffer read in that order; its EAX.
uint32_t window_fill_frame_(const WatcomArgs& a) {
    const uint32_t win = a.eax;
    const uint32_t h = watcall(game::gnw_window_get_height_addr, win, a.edx, a.ebx, a.ecx);
    const uint32_t w = watcall(game::gnw_window_get_width_addr, win, a.edx, a.ebx, a.ecx);
    const uint32_t buf = watcall(game::gnw_window_get_buffer_addr, win, a.edx, a.ebx, a.ecx);
    const uint32_t st[2] = {w, h};
    return watcall_stack(game::graf_blit_nine_slice_addr, 2, st, u(graf_dialog_pic), (uint32_t)graf_dialog_pic_w,
                         (uint32_t)graf_dialog_pic_h, buf);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(make_remap) {
    return make_remap_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0]);
}
ADAPTER(player_color) { return player_color_((int32_t)a.eax, a); }
ADAPTER(player_text_color) { return player_text_color_((int32_t)a.eax); }
ADAPTER(remap_print_value) { return remap_print_value_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(remap_debug_draw) { return remap_debug_draw_(a.eax); }
ADAPTER(remap_rebuild) { (void)a; return remap_rebuild_(); }
ADAPTER(remap_red_down) { (void)a; return pct_down_(graf_remap_red); }
ADAPTER(remap_red_up) { (void)a; return pct_up_(graf_remap_red); }
ADAPTER(remap_green_down) { (void)a; return pct_down_(graf_remap_green); }
ADAPTER(remap_green_up) { (void)a; return pct_up_(graf_remap_green); }
ADAPTER(remap_blue_down) { (void)a; return blue_down_(); }
ADAPTER(remap_blue_up) { (void)a; return pct_up_(graf_remap_blue); }
ADAPTER(remap_prev_player) { return remap_prev_player_(a.eax); }
ADAPTER(remap_next_player) { return remap_next_player_(a.eax); }
ADAPTER(remap_reset) { (void)a; return remap_reset_(); }
ADAPTER(remap_window_open) { return remap_window_open_(a.eax); }
ADAPTER(remap_window_close) { return remap_window_close_(a.eax); }
ADAPTER(remap_window_toggle) { return remap_window_toggle_(a); }
ADAPTER(print) {
    return print_(a.eax, a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0], a.stack[1], a.stack[2]);
}
ADAPTER(print_boxed) {
    return print_boxed_(a.eax, a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0], a.stack[1], a.stack[2]);
}
ADAPTER(print_centered_v) {
    return print_centered_v_(a.eax, a.edx, (int32_t)a.ebx, (int32_t)a.ecx, a.stack[0], a.stack[1]);
}
ADAPTER(blit_nine_slice) {
    return blit_nine_slice_(a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx, (int32_t)a.stack[0], (int32_t)a.stack[1]);
}
ADAPTER(window_fill_frame) { return window_fill_frame_(a); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
// the destination (dst_w x dst_h at ecx; a dst_w below cw puts the right pieces before it), and the heap
static int fp_nine_slice(const WatcomArgs& a, PortRegion* r, int max) {
    const int32_t w = (int32_t)a.stack[0], h = (int32_t)a.stack[1];
    int n = 0;
    if (a.ecx && w > 0 && h > 0) r[n++] = {(void*)a.ecx, (uint32_t)(w * h)};
    return n + heap_footprint(a, r + n, max - n);
}

// (C-library file I/O is replayed by the shadow check; the GNW window/button/mouse calls write only GNW's heap
// and the screen, as the gnw_window_* rewrites that are shadowed)
PORT_FN(graf_make_remap, make_remap_in, 4, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_player_color, player_color_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_player_text_color, player_text_color_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_print_value, remap_print_value_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_remap_debug_draw, remap_debug_draw_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_rebuild, remap_rebuild_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_red_down, remap_red_down_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_red_up, remap_red_up_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_green_down, remap_green_down_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_green_up, remap_green_up_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_blue_down, remap_blue_down_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_blue_up, remap_blue_up_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_prev_player, remap_prev_player_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_next_player, remap_next_player_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_reset, remap_reset_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_window_open, remap_window_open_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_window_close, remap_window_close_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_remap_window_toggle, remap_window_toggle_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_print, print_in, 0xc, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_print_boxed, print_boxed_in, 0xc, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_print_centered_v, print_centered_v_in, 8, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_blit_nine_slice, blit_nine_slice_in, 8, fp_nine_slice, PORT_VOID, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_window_fill_frame, window_fill_frame_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
