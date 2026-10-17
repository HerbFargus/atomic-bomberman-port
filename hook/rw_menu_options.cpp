// bmport -- rewrites from options.c (stage 2.6b, see menu_lib.h): the field preview and the match setup screen
// (field + points to win), the options screen and its sub-screens (node name, scheme chooser, play time ladder,
// keyboard config, small-memory toggle), the 8-setting save / restore block the net menus use, and cfg_get_info
// (cfg.ini, read once, prefix-matched keys).
//
// Every call to another game function goes through its original address (menu_get_key is hooked in input.cpp:
// called through game::menu_get_key_addr like the rest; options_modem_setup / options_choose_protocol are 2.7's).
// The modal screens keep their stack frames as the original laid them out (the *Frame structs) wherever a
// sprintf / strcpy of message or user text can run past a buffer into the locals above it.
// EAX at each return is what the original leaves there.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "menu_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }

// string literals (options.c / cfg)
const uint32_t k_field_plt = 0x458ad9;   // "field%u.plt"
const uint32_t k_options_c = 0x458ae5;   // "options.c"
const uint32_t k_solid = 0x458aef;       // "solid"
const uint32_t k_brick = 0x458af5;       // "brick"
const uint32_t k_tile_fmt = 0x458afb;    // "tile %u %s"
const uint32_t k_pct_u = 0x458b06;       // "%u"
const uint32_t k_question = 0x458b09;    // "?"
const uint32_t k_sch_pattern = 0x458b0b; // "*.SCH"
const uint32_t k_name_title = 0x458b11;  // "%s: %s"
const uint32_t k_modifying = 0x458b18;   // "modifying key%u, offset %u\n"
const uint32_t k_cfg_ini = 0x4592be;     // "cfg.ini"
const uint32_t k_mbcfg = 0x4592c6;       // "MBCFG"
const uint32_t k_rt = 0x4592cc;          // "rt"
const uint32_t k_no_cfg = 0x4592cf;      // "cfg_get_info: no cfg.ini file (CHCFG=='%s')"

uint32_t vget(uint32_t n) { return watcall(game::value_get_addr, n); }
uint32_t msg(uint32_t n) { return watcall(game::misc_get_message_addr, n); }
uint32_t sprintf2(uint32_t dst, uint32_t fmt) {
    const uint32_t args[2] = {dst, fmt};
    return cdecl_call(game::sprintf_addr, 2, args);
}
uint32_t sprintf3(uint32_t dst, uint32_t fmt, uint32_t a) {
    const uint32_t args[3] = {dst, fmt, a};
    return cdecl_call(game::sprintf_addr, 3, args);
}
uint32_t sprintf4(uint32_t dst, uint32_t fmt, uint32_t a, uint32_t b) {
    const uint32_t args[4] = {dst, fmt, a, b};
    return cdecl_call(game::sprintf_addr, 4, args);
}
uint32_t sprintf6(uint32_t dst, uint32_t fmt, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    const uint32_t args[6] = {dst, fmt, a, b, c, d};
    return cdecl_call(game::sprintf_addr, 6, args);
}
uint32_t strcpy_(uint32_t dst, uint32_t src) { return watcall(game::strcpy_addr, dst, src); }
uint32_t strchr_(uint32_t s, uint32_t c) { return watcall(game::strchr_addr, s, c); }
uint32_t rand_() { return watcall(game::rand_addr); }
uint32_t net_mode() { return watcall(game::net1_get_mode_addr); }
uint32_t net_service() { return watcall(game::net1_service_addr); }
uint32_t get_time() { return watcall(game::gnw_get_time_addr); }
uint32_t get_key() { return watcall(game::menu_get_key_addr); }
uint32_t tunes_play_(uint32_t n) { return watcall(game::tunes_play_addr, n); }
uint32_t mouse_show() { return watcall(game::gnw_mouse_show_addr); }
uint32_t mouse_hide() { return watcall(game::gnw_mouse_hide_addr); }
uint32_t col_white() { return flow_col_white; }
uint32_t col_black() { return flow_col_black; }
uint32_t col_red() { return flow_col_red; }
uint32_t col_7fea() { return flow_col_7fea; }
// graf_print(win, str, max_w, x; y, colour, outline)
uint32_t print_(uint32_t win, uint32_t s, uint32_t w, uint32_t x, uint32_t y, uint32_t col, uint32_t outline) {
    const uint32_t args[3] = {y, col, outline};
    return watcall_stack(game::graf_print_addr, 3, args, win, s, w, x);
}
// gnw_button_create_text(win, x, y, enter; exit, press, release, title, flags)
uint32_t button_(uint32_t win, uint32_t x, uint32_t y, uint32_t press, uint32_t title) {
    const uint32_t args[5] = {0xffffffff, press, 0xffffffff, title, 0};
    return watcall_stack(game::gnw_button_create_text_addr, 5, args, win, x, y, 0xffffffff);
}
// rand() % max(value(0x23), 1) (value_get twice when > 1); signed idiv, the remainder
int32_t random_field() {
    int32_t n;
    if ((int32_t)vget(0x23) > 1) n = (int32_t)vget(0x23);
    else n = 1;
    return (int32_t)rand_() % n;
}

// ---- options_draw_field_preview 0x406aa3 ---------------------------------------------------------------------
// The match setup's field picture, drawn into the BACKGROUND: a white frame, the field picture from its row 48 (the
// offset is SCREEN width * 48, the pitch the picture's own width), then per tile solid (odd col and odd row) or, off
// the top-left 2x2, brick when rand() % 5 != 0 -- with a NEW random field per drawn tile when the field is random.
// EAX = graf_target_window's.
uint32_t options_draw_field_preview_() {
    const int32_t x0 = (int32_t)vget(0x2da);
    const int32_t y0 = (int32_t)vget(0x2db);
    const int32_t cols = (int32_t)vget(0x2dc);
    const int32_t rows = (int32_t)vget(0x2dd);
    watcall(game::graf_target_background_addr);
    char name[0x64];
    if (menu_ms_field >= 0) sprintf3(u(name), k_field_plt, (uint32_t)menu_ms_field);
    else sprintf3(u(name), k_field_plt, (uint32_t)random_field());
    int32_t w = 0, h = 0;   // written by graf_load_picture (read only when it loaded)
    // misc_data_path keeps EDX / EBX: graf_load_picture(path, &w, &h)
    const uint32_t path = watcall(game::misc_data_path_addr, u(name), u(&w), u(&h));
    const uint32_t pic = watcall(game::graf_load_picture_addr, path, u(&w), u(&h));
    if (pic) {
        {
            const uint32_t args[1] = {col_white()};
            watcall_stack(game::graf_fill_rect_addr, 1, args, (uint32_t)(x0 - 0x16), (uint32_t)(y0 - 0x14),
                          (uint32_t)add_(mul_(cols, map_cell_w), 0x18), (uint32_t)add_(mul_(rows, map_cell_h), 0x16));
        }
        {
            const uint32_t args[2] = {(uint32_t)add_(mul_(rows, map_cell_h), 0x12), (uint32_t)w};
            watcall_stack(game::graf_blit_addr, 2, args, pic + (uint32_t)mul_(graf_screen_w, 0x30),
                          (uint32_t)(x0 - 0x14), (uint32_t)(y0 - 0x12), (uint32_t)add_(mul_(cols, map_cell_w), 0x14));
        }
        watcall(game::mem_free_addr, pic, k_options_c, 0x15d);
    }
    for (int32_t row = 0; row < rows; row++) {
        for (int32_t col = 0; col < cols; col++) {
            uint32_t tile = 0;
            if ((col & 1) && (row & 1)) tile = k_solid;
            else if (col > 1 || row > 1) {
                if ((int32_t)rand_() % 5 != 0) tile = k_brick;
            }
            if (!tile) continue;
            const int32_t f2 = menu_ms_field >= 0 ? menu_ms_field : random_field();
            char text[0x64];
            sprintf4(u(text), k_tile_fmt, (uint32_t)f2, tile);
            const uint32_t seq = watcall(game::ani_find_sequence_addr, u(text));
            const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, seq, 0);
            int32_t fw = 0, fh = 0, hx = 0, hy = 0;   // ani_frame_info outs (unused)
            const uint32_t fargs[1] = {u(&hy)};
            const uint32_t bmp = watcall_stack(game::ani_frame_info_addr, 1, fargs, frame, u(&fw), u(&fh), u(&hx));
            const uint32_t bargs[2] = {(uint32_t)map_cell_h, (uint32_t)map_cell_w};
            watcall_stack(game::graf_blit_trans_addr, 2, bargs, bmp, (uint32_t)add_(mul_(col, map_cell_w), x0),
                          (uint32_t)add_(mul_(row, map_cell_h), y0), (uint32_t)map_cell_w);
        }
    }
    return watcall(game::graf_target_window_addr);
}

// ---- options_match_setup 0x406dde ----------------------------------------------------------------------------
// FIELD + POINTS TO WIN (modal). The frame as the original lays it out (line overflows upward into the locals).
struct MatchFrame {
    char num[0x14];          // -0x94 "%u" / "?" (computed, never used)
    char line[0x64];         // -0x80
    int32_t key;             // -0x1c
    int32_t sel;             // -0x18
    int32_t done;            // -0x14
    int32_t items;           // -0x10 = 2
    int32_t redraw;          // -0xc
    uint32_t t0;             // -8
    uint32_t now;            // -4
};
static_assert(sizeof(MatchFrame) == 0x94, "match frame");

uint32_t options_match_setup_(uint32_t eax) {
    MatchFrame f;
    f.items = 2;
    if (flow_campaign_active) return eax;
    watcall(game::misc_load_glue_background_addr);
    watcall(game::graf_restore_background_addr);
    watcall(game::graf_present_addr);
    menu_ms_field = flow_opt_levelno;
    menu_ms_wins = flow_opt_num_to_win;
    if (net_mode() == 2) {
        watcall(game::net1_set_win_count_addr, (uint32_t)menu_ms_wins);
        watcall(game::net1_set_scheme_choice_addr, (uint32_t)menu_ms_field);
        net_service();
    }
    f.t0 = get_time();
    f.done = 0;
    f.sel = 0;
    f.redraw = 1;
    watcall(game::menu_flush_input_addr);
    do {
        watcall(game::graf_restore_background_addr);
        net_service();
        watcall(game::joy_poll_addr);
        if (menu_ms_field >= 0) sprintf3(u(f.num), k_pct_u, (uint32_t)menu_ms_field);
        else strcpy_(u(f.num), k_question);
        {
            const uint32_t m = msg((uint32_t)add_(menu_ms_field, 0x96));
            sprintf3(u(f.line), msg(0xd2), m);
        }
        {
            vget(0x2e1);   // read and discarded
            const uint32_t y = vget(0x2e0);
            const uint32_t x = vget(0x2df);
            const uint32_t w = vget(0x2e2);
            print_((uint32_t)flow_main_window, u(f.line), w, x, y, col_white(), col_black());
        }
        {
            const uint32_t m = msg((uint32_t)add_(you_opt_win_by_kills, 0xd0));
            const uint32_t wins = (uint32_t)menu_ms_wins;
            sprintf4(u(f.line), msg(0xd3), wins, m);
        }
        {
            const uint32_t a = vget(0x2e0);
            const uint32_t y = vget(0x2e1) + a;
            const uint32_t x = vget(0x2df);
            const uint32_t w = vget(0x2e2);
            print_((uint32_t)flow_main_window, u(f.line), w, x, y, col_white(), col_black());
        }
        if (net_mode() != 1) {
            const int32_t dy = (int32_t)vget(0x2e1);
            const int32_t y = add_(mul_(f.sel, dy), add_((int32_t)vget(0x2e0), 0x10));
            const int32_t x = (int32_t)vget(0x2df) - 0x14;
            watcall(game::misc_draw_cursor_addr, (uint32_t)x, (uint32_t)y);
        }
        if (f.redraw) {
            watcall(game::options_draw_field_preview_addr);
            f.redraw = 0;
        }
        if (net_mode() != 1) watcall(game::misc_draw_help_hint_addr);
        watcall(game::graf_present_addr);
        net_service();
        if (net_mode() == 1 && watcall(game::net1_get_host_node_addr) == 0) {
            f.done = 1;
            eax = watcall(game::match_server_bailed_addr);
            flow_game_state = FLOW_STATE_QUIT;
            break;                                    // (skips the game_state test: done already)
        }
        if (net_mode() == 1) {
            if ((int32_t)watcall(game::net1_get_win_count_addr) != menu_ms_wins) {
                menu_ms_wins = (int32_t)watcall(game::net1_get_win_count_addr);
                f.t0 = get_time();
            }
            if ((int32_t)watcall(game::net1_get_scheme_choice_addr) != menu_ms_field) {
                menu_ms_field = (int32_t)watcall(game::net1_get_scheme_choice_addr);
                f.redraw++;
                f.t0 = get_time();
            }
        }
        f.key = (int32_t)get_key();
        eax = (uint32_t)f.key;
        if (f.key != FLOW_KEY_NONE && f.key != FLOW_KEY_CLICK) eax = tunes_play_(FLOW_SND_CLICK);
        bool start = false;
        switch ((uint32_t)f.key) {
        case MENU_KEY_UP:
            if ((eax = net_mode()) == 1) { eax = tunes_play_(FLOW_SND_BUZZ); break; }
            eax = (uint32_t)f.sel;
            if (--f.sel < 0) {
                eax = (uint32_t)(f.items - 1);
                f.sel = (int32_t)eax;
            }
            break;
        case MENU_KEY_DOWN:
            if ((eax = net_mode()) == 1) { eax = tunes_play_(FLOW_SND_BUZZ); break; }
            eax = (uint32_t)++f.sel;
            if (f.sel >= f.items) f.sel = 0;
            break;
        case MENU_KEY_CTRL_RIGHT:
            if ((eax = net_mode()) == 1) { eax = tunes_play_(FLOW_SND_BUZZ); break; }
            if (f.sel == 1) {
                menu_ms_wins = add_(menu_ms_wins, 5);
                if (menu_ms_wins > 100) menu_ms_wins = 100;
                watcall(game::net1_set_win_count_addr, (uint32_t)menu_ms_wins);
                net_service();
                eax = f.t0 = get_time();
            }
            break;
        case MENU_KEY_CTRL_LEFT:
            if ((eax = net_mode()) == 1) { eax = tunes_play_(FLOW_SND_BUZZ); break; }
            if (f.sel == 1) {
                menu_ms_wins = add_(menu_ms_wins, -5);
                if (menu_ms_wins < 1) menu_ms_wins = 1;
                watcall(game::net1_set_win_count_addr, (uint32_t)menu_ms_wins);
                net_service();
                eax = f.t0 = get_time();
            }
            break;
        case MENU_KEY_RIGHT:
            if ((eax = net_mode()) == 1) { eax = tunes_play_(FLOW_SND_BUZZ); break; }
            if ((uint32_t)f.sel == 0) {
                menu_ms_field = add_(menu_ms_field, 1);
                if ((int32_t)vget(0x23) <= menu_ms_field) menu_ms_field = -1;
                f.redraw++;
                watcall(game::net1_set_scheme_choice_addr, (uint32_t)menu_ms_field);
                net_service();
                eax = f.t0 = get_time();
            } else if (f.sel == 1) {
                menu_ms_wins = add_(menu_ms_wins, 1);
                if (menu_ms_wins > 100) menu_ms_wins = 100;
                watcall(game::net1_set_win_count_addr, (uint32_t)menu_ms_wins);
                net_service();
                eax = f.t0 = get_time();
            }
            break;
        case MENU_KEY_LEFT:
            if ((eax = net_mode()) == 1) { eax = tunes_play_(FLOW_SND_BUZZ); break; }
            if ((uint32_t)f.sel == 0) {
                menu_ms_field = add_(menu_ms_field, -1);
                if (menu_ms_field < -1) menu_ms_field = (int32_t)vget(0x23) - 1;
                f.redraw++;
                watcall(game::net1_set_scheme_choice_addr, (uint32_t)menu_ms_field);
                net_service();
                eax = f.t0 = get_time();
            } else if (f.sel == 1) {
                menu_ms_wins = add_(menu_ms_wins, -1);
                if (menu_ms_wins < 1) menu_ms_wins = 1;
                watcall(game::net1_set_win_count_addr, (uint32_t)menu_ms_wins);
                net_service();
                eax = f.t0 = get_time();
            }
            break;
        case FLOW_KEY_ENTER:
        case FLOW_KEY_SPACE:
            if (net_mode() == 1) { eax = tunes_play_(FLOW_SND_BUZZ); break; }
            f.now = get_time();
            if (f.now < f.t0) f.t0 = f.now;
            eax = watcall(game::misc_net_start_delay_addr) * 1000u + f.t0;
            if (eax >= f.now) break;                  // (Enter inside the start delay only clicks)
            start = true;
            break;
        case MENU_KEY_NET_MATCH_START:
            start = true;
            break;
        case FLOW_KEY_ESC:
            flow_goldman_winner = -1;
            flow_game_state = FLOW_STATE_QUIT;
            f.done = 1;
            break;
        case FLOW_KEY_F1:
            if (net_mode() == 1) { eax = tunes_play_(FLOW_SND_BUZZ); break; }
            eax = watcall(game::misc_show_help_addr);
            break;
        case FLOW_KEY_ALT_D:
            if (net_mode() == 1) { eax = tunes_play_(FLOW_SND_BUZZ); break; }
            eax = watcall(game::misc_show_info_addr);
            break;
        default:
            break;
        }
        if (start) {
            tunes_play_(FLOW_SND_ADVANCE);
            flow_opt_levelno = menu_ms_field;
            flow_opt_num_to_win = menu_ms_wins;
            f.done = 1;
            eax = net_mode();
            if (eax == 2) {
                watcall(game::net1_send_key_addr, MENU_KEY_NET_MATCH_START);
                eax = net_service();
            }
        }
        if (flow_game_state != 0) f.done = 1;
    } while (!f.done);
    return eax;
}

// ---- options_edit_node_name 0x4074dc -------------------------------------------------------------------------
// The net player name in a GNW string box (30 chars); OK (0) -> net1_set_player_name. EAX = its / mouse_hide's.
struct NodeNameFrame {
    char name[0x64];         // -0x68
    int32_t r;               // -4
};
static_assert(sizeof(NodeNameFrame) == 0x68, "node name frame");

uint32_t options_edit_node_name_() {
    NodeNameFrame f;
    strcpy_(u(f.name), watcall(game::net1_get_player_name_addr));
    mouse_show();
    {
        const uint32_t m = msg(0x122);
        const uint32_t args[1] = {0xb4};
        f.r = (int32_t)watcall_stack(game::gnw_win_get_str_addr, 1, args, u(f.name), 0x1e, m, 0x19);
    }
    uint32_t eax = mouse_hide();
    if (f.r == 0) eax = watcall(game::net1_set_player_name_addr, u(f.name));
    return eax;
}

// ---- options_show_info 0x407542 ------------------------------------------------------------------------------
// misc_message_box(msg 0x5e, msg 0x140, red, 0x7fea) (line 2's message fetched first). Unreachable from the menu.
uint32_t options_show_info_() {
    const uint32_t m2 = msg(0x140);
    const uint32_t m1 = msg(0x5e);
    return watcall(game::misc_message_box_addr, m1, m2, col_red(), col_7fea());
}

// ---- options_choose_scheme 0x407582 --------------------------------------------------------------------------
// The *.SCH list as "FILE: title" lines in GNW's list box; the pick's file name (cut at the first ':', upper-cased)
// becomes flow_scheme_filename. No files: a message box. EAX = misc_free_list's / the box's.
struct SchemeFrame {
    char text[0x64];         // -0x74 "%s: %s" (a long title runs into list / count / sel)
    uint32_t list;           // -0x10
    int32_t count;           // -0xc
    int32_t sel;             // -8 (the loop counter, then the pick)
    uint32_t p;              // -4
};
static_assert(sizeof(SchemeFrame) == 0x74, "scheme frame");

uint32_t options_choose_scheme_() {
    SchemeFrame f;
    f.count = 0;   // written by misc_list_files (read only when it returned a list)
    // misc_data_path keeps EDX: misc_list_files(path, &count)
    const uint32_t path = watcall(game::misc_data_path_addr, k_sch_pattern, u(&f.count));
    f.list = watcall(game::misc_list_files_addr, path, u(&f.count));
    if (!f.list) {
        const uint32_t m2 = msg(0x2d0);
        const uint32_t m1 = msg(0x5f);
        return watcall(game::misc_message_box_addr, m1, m2, col_red(), col_7fea());
    }
    for (f.sel = 0; f.sel < f.count; f.sel++) {
        const uint32_t t = watcall(game::scheme_read_title_addr, ((uint32_t*)f.list)[f.sel]);
        sprintf4(u(f.text), k_name_title, ((uint32_t*)f.list)[f.sel], t);
        watcall(game::mem_free_addr, ((uint32_t*)f.list)[f.sel], k_options_c, 0x2b2);
        const uint32_t s = watcall(game::mem_strdup_addr, u(f.text), k_options_c, 0x2b3);
        ((uint32_t*)f.list)[f.sel] = s;
    }
    mouse_show();
    {
        const uint32_t args[3] = {0x64, 0x64, col_white() | 0x10000};
        const uint32_t m = msg(0x2d1);
        f.sel = (int32_t)watcall_stack(game::misc_list_select_addr, 3, args, m, f.list, (uint32_t)f.count, 0);
    }
    mouse_hide();
    if (f.sel != -1 && f.sel >= 0 && f.sel < f.count) {
        f.p = strchr_(((uint32_t*)f.list)[f.sel], ':');
        if (f.p) *(char*)f.p = 0;
        strcpy_(u(flow_scheme_filename), ((uint32_t*)f.list)[f.sel]);
        watcall(game::misc_strupr_addr, u(flow_scheme_filename));
    }
    return watcall(game::misc_free_list_addr, f.list, (uint32_t)f.count);
}

// ---- options_cycle_playtime 0x4076fe -------------------------------------------------------------------------
// The play time ladder 60, 90, 120, 150, 180, 240, 300, 600, 1001 (no limit), wrapping: dir > 0 (signed) up, else
// down. EAX = dir; a value off the ladder -> value_get(0x64), and EAX = it.
uint32_t options_cycle_playtime_(int32_t dir) {
    static const int32_t ladder[9] = {60, 90, 120, 150, 180, 240, 300, 600, 1001};
    int32_t& t = world_opt_playtime;
    // the original compares from the top of the ladder down (1001, 600, ... 60) either way
    for (int i = 8; i >= 0; i--) {
        if (t == ladder[i]) {
            if (dir > 0) t = ladder[i == 8 ? 0 : i + 1];
            else t = ladder[i == 0 ? 8 : i - 1];
            return (uint32_t)dir;
        }
    }
    t = (int32_t)vget(0x64);
    return (uint32_t)t;
}

// ---- options_playtime_text 0x4078fe --------------------------------------------------------------------------
// 1001 -> msg 0x118 (EAX = it); else sprintf(menu_playtime_text, msg 0x119, t / 60, t % 60) (signed), EAX = the
// buffer.
uint32_t options_playtime_text_() {
    const int32_t t = world_opt_playtime;
    if (t == MENU_PLAYTIME_UNLIMITED) return msg(0x118);
    const int32_t sec = t % 60;
    const int32_t min = t / 60;
    sprintf4(u(menu_playtime_text), msg(0x119), (uint32_t)min, (uint32_t)sec);
    return u(menu_playtime_text);
}

// ---- options_wait_key 0x407ad9 -------------------------------------------------------------------------------
// The "press a key for <name>" progress box: half a second of misc_delay, then menu_get_key until ESC or any
// scancode held in GNW's key state -- the HIGHEST held one wins (ESC itself is a held scancode too: 1). EAX = it.
struct WaitKeyFrame {
    char text[0x64];         // -0x7c
    uint32_t name;           // -0x18
    int32_t key;             // -0x14
    int32_t done;            // -0x10
    int32_t i;               // -0xc
    int32_t r;               // -8
    int32_t ret;             // -4
};
static_assert(sizeof(WaitKeyFrame) == 0x7c, "wait key frame");

uint32_t options_wait_key_(uint32_t name) {
    WaitKeyFrame f;
    f.name = name;
    f.r = 0;
    {
        const uint32_t n = f.name;
        sprintf3(u(f.text), msg(0x451), n);
    }
    watcall(game::misc_progress_title_addr, u(f.text));
    watcall(game::misc_progress_addr, 0);
    f.done = 0;
    watcall(game::misc_delay_addr, 500);
    watcall(game::menu_flush_input_addr);
    do {
        f.key = (int32_t)get_key();
        if (f.key == FLOW_KEY_ESC) f.done = 1;
        for (f.i = 0; f.i < 0x100; f.i++) {
            if (you_key_state[f.i]) {
                f.r = f.i;
                f.done = 1;
            }
        }
    } while (!f.done);
    watcall(game::misc_progress_addr, 100);
    f.ret = f.r;
    return (uint32_t)f.ret;
}

// ---- options_keyboard_config 0x407b9d ------------------------------------------------------------------------
// Two keyboard sets x 6 actions as GNW buttons (made once, on the first pass) with the key names beside them; a
// button -> options_wait_key -> keydefs[set][action]; the defaults button -> options_default_keys + a box.
// menu_flush_input runs ONCE, before the loop. No click sound. EAX = gnw_mouse_hide's.
struct KeyCfgFrame {
    int32_t sc;              // -0xb8
    char text[0x64];         // -0xb4
    int32_t btn[2][6];       // -0x50
    int32_t k;               // -0x20
    int32_t a;               // -0x1c
    int32_t reset;           // -0x18
    int32_t done;            // -0x14
    int32_t made;            // -0x10
    int32_t x;               // -0xc
    int32_t y;               // -8
    int32_t key;             // -4
};
static_assert(sizeof(KeyCfgFrame) == 0xb8, "keyboard config frame");

uint32_t options_keyboard_config_() {
    KeyCfgFrame f;
    f.made = 0;
    mouse_show();
    f.done = 0;
    watcall(game::menu_flush_input_addr);
    do {
        watcall(game::graf_restore_background_addr);
        print_((uint32_t)flow_main_window, msg(0x44c), 0x190, 0x14, 0x14, col_7fea(), col_black());
        for (f.k = 0; f.k < 2; f.k++) {
            for (f.a = 0; f.a < 6; f.a++) {
                f.x = add_(mul_(f.k, 0x140), 0x64);
                f.y = add_(mul_(f.a, 0x3c), 0x3c);
                if (!f.made) {
                    const uint32_t am = msg((uint32_t)add_(f.a, 0x460));
                    const uint32_t k = (uint32_t)f.k;
                    sprintf4(u(f.text), msg(0x456), k, am);
                    const uint32_t code = (uint32_t)add_(add_(mul_(f.k, 0x3e8), 0x3e8), f.a);
                    f.btn[f.k][f.a] = (int32_t)button_((uint32_t)flow_main_window, (uint32_t)f.x, (uint32_t)f.y, code,
                                                       u(f.text));
                }
                f.sc = menu_keydefs[f.k][f.a] & 0x7f;
                if (f.sc >= 0 && (uint32_t)f.sc < 0x59) {
                    const uint32_t kn = (uint32_t)menu_key_names[f.sc];
                    sprintf3(u(f.text), msg(0x474), kn);
                    print_((uint32_t)flow_main_window, u(f.text), 0xc8, (uint32_t)f.x, (uint32_t)add_(f.y, 0x16),
                           col_white(), col_black());
                }
            }
        }
        if (!f.made)
            f.reset = (int32_t)button_((uint32_t)flow_main_window, 0x28, 0x1ae, MENU_KEY_KEYCFG_RESET, msg(0x46a));
        f.made = 1;
        watcall(game::graf_present_addr);
        f.key = (int32_t)get_key();
        if (f.key >= MENU_KEY_KEYCFG_BASE && f.key < 0xbb7) {
            const int32_t d = f.key - 0x3e8;
            f.k = d / 1000;
            f.a = d - f.k * 1000;
            const uint32_t args[3] = {k_modifying, (uint32_t)f.k, (uint32_t)f.a};
            cdecl_call(game::gnw_debug_print_addr, 3, args);
            if (f.k >= 0 && f.k <= 1 && f.a >= 0 && f.a < 6) {
                const uint32_t am = msg((uint32_t)add_(f.a, 0x460));
                const uint32_t k = (uint32_t)f.k;
                sprintf4(u(f.text), msg(0x456), k, am);
                const uint32_t r = watcall(game::options_wait_key_addr, u(f.text));
                menu_keydefs[f.k][f.a] = (int32_t)r;
            }
        }
        switch ((uint32_t)f.key) {
        case FLOW_KEY_SPACE:
        case FLOW_KEY_ENTER:
        case FLOW_KEY_ESC:
            f.done = 1;
            break;
        case FLOW_KEY_F1:
            watcall(game::misc_show_help_addr);
            break;
        case MENU_KEY_KEYCFG_RESET: {
            watcall(game::options_default_keys_addr);
            const uint32_t m2 = msg(0x46b);
            const uint32_t m1 = msg(0x5f);
            watcall(game::misc_message_box_addr, m1, m2, col_white(), col_black());
            break;
        }
        default:
            break;
        }
    } while (!f.done);
    if (f.made) {
        for (f.k = 0; f.k < 2; f.k++)
            for (f.a = 0; f.a < 6; f.a++) watcall(game::gnw_button_destroy_addr, (uint32_t)f.btn[f.k][f.a]);
        watcall(game::gnw_button_destroy_addr, (uint32_t)f.reset);
    }
    return mouse_hide();
}

// ---- options_toggle_memory 0x407fee --------------------------------------------------------------------------
// Small-memory mode: the question (worded for the current mode), and "yes" -> a restart box, the flag flipped and
// misc_fatal_exit(0x14) (options.ini is written by its exit handler). EAX = mouse_hide's / misc_fatal_exit's.
uint32_t options_toggle_memory_() {
    mouse_show();
    int32_t a;
    if (menu_opt_smallmemory) {
        const uint32_t m2 = msg(0x529);
        const uint32_t m1 = msg(0x528);
        a = (int32_t)watcall(game::misc_yes_no_box_addr, m1, m2, col_red(), col_white());
    } else {
        const uint32_t m2 = msg(0x52b);
        const uint32_t m1 = msg(0x52a);
        a = (int32_t)watcall(game::misc_yes_no_box_addr, m1, m2, col_red(), col_white());
    }
    uint32_t eax = mouse_hide();
    if (a == 1) {
        mouse_show();
        const uint32_t m2 = msg(0x52e);
        const uint32_t m1 = msg(0x52d);
        watcall(game::misc_message_box_addr, m1, m2, col_red(), col_white());
        mouse_hide();
        menu_opt_smallmemory = menu_opt_smallmemory == 0 ? 1 : 0;
        eax = watcall(game::misc_fatal_exit_addr, 0x14);
    }
    return eax;
}

// ---- options_menu 0x4080dc -----------------------------------------------------------------------------------
// THE OPTIONS SCREEN (modal): 18 lines, a blinking cursor, Up / Down to move, Enter / Space / Right and Left through
// two 19-entry jump tables (0x408a6b / 0x408d33; sel > 18 unsigned: nothing). menu_flush_input runs ONCE, before
// the loop. At the end clock_set_limit(opt_playtime). EAX = its.
struct OptionsFrame {
    char text[0x64];         // -0x74 (line 14's modem dial string runs past it into key / sel / done / items)
    int32_t key;             // -0x10
    int32_t sel;             // -0xc
    int32_t done;            // -8
    int32_t items;           // -4 = 18
};
static_assert(sizeof(OptionsFrame) == 0x74, "options frame");

// line i of the screen: graf_print(main, text, v(0x2ec), v(0x2e9); v(0x2ea) + i * v(0x2eb), white, black), with
// the original's value_get order per line
void options_line(OptionsFrame& f, int32_t i) {
    uint32_t y;
    if (i == 0) {
        vget(0x2eb);   // read and discarded
        y = vget(0x2ea);
    } else if (i == 1) {
        const uint32_t a = vget(0x2ea);
        y = vget(0x2eb) + a;
    } else {
        const uint32_t d = (uint32_t)mul_((int32_t)vget(0x2eb), i);
        y = vget(0x2ea) + d;
    }
    const uint32_t x = vget(0x2e9);
    const uint32_t w = vget(0x2ec);
    print_((uint32_t)flow_main_window, u(f.text), w, x, y, col_white(), col_black());
}
// sprintf(text, msg M, msg(base + v)) (the argument's message fetched first), then the line
void options_msg_line(OptionsFrame& f, int32_t i, uint32_t m, uint32_t base, int32_t v) {
    const uint32_t a = msg((uint32_t)add_(v, (int32_t)base));
    sprintf3(u(f.text), msg(m), a);
    options_line(f, i);
}
inline int32_t not_(int32_t v) { return v == 0 ? 1 : 0; }

void options_table(OptionsFrame& f, bool right) {
    switch ((uint32_t)f.sel) {
    case 0:
        you_opt_team_play = not_(you_opt_team_play);
        flow_goldman_winner = -1;
        if (you_opt_team_play) you_opt_win_by_kills = 0;
        break;
    case 1: flow_opt_random_start = not_(flow_opt_random_start); break;
    case 2: watcall(game::options_edit_node_name_addr); break;
    case 3:
        if (right) {
            bomb_opt_conveyor_speed = add_(bomb_opt_conveyor_speed, 1);
            if ((int32_t)vget(0xbd) - 1 < bomb_opt_conveyor_speed) bomb_opt_conveyor_speed = 0;
        } else {
            bomb_opt_conveyor_speed = add_(bomb_opt_conveyor_speed, -1);
            if (bomb_opt_conveyor_speed < 0) bomb_opt_conveyor_speed = (int32_t)vget(0xbd) - 1;
        }
        break;
    case 4: flow_opt_stomped_detonate = not_(flow_opt_stomped_detonate); break;
    case 5:
        you_opt_win_by_kills = not_(you_opt_win_by_kills);
        if (you_opt_team_play) you_opt_win_by_kills = 0;
        break;
    case 6:
        you_opt_goldman = not_(you_opt_goldman);
        flow_goldman_winner = -1;
        break;
    case 7:
        if (right) {
            flow_opt_enclosement_depth = add_(flow_opt_enclosement_depth, 1);
            if ((int32_t)vget(0x1c) - 1 < flow_opt_enclosement_depth) flow_opt_enclosement_depth = 0;
        } else {
            flow_opt_enclosement_depth = add_(flow_opt_enclosement_depth, -1);
            if (flow_opt_enclosement_depth < 0) flow_opt_enclosement_depth = (int32_t)vget(0x1c) - 1;
        }
        break;
    case 8: watcall(game::options_choose_scheme_addr); break;
    case 9: watcall(game::options_cycle_playtime_addr, right ? 1u : 0xffffffffu); break;
    case 10: you_opt_assign_keyboards = not_(you_opt_assign_keyboards); break;
    case 11: bomb_opt_diseases_destroyable = not_(bomb_opt_diseases_destroyable); break;
    case 12: you_opt_lost_net_revert_ai = not_(you_opt_lost_net_revert_ai); break;
    case 13: flow_opt_disable_music = not_(flow_opt_disable_music); break;
    case 14: watcall(game::options_modem_setup_addr); break;          // 2.7
    case 15: watcall(game::options_keyboard_config_addr); break;
    case 16: watcall(game::options_choose_protocol_addr); break;      // 2.7
    case 17: watcall(game::options_toggle_memory_addr); break;        // "yes" exits the game
    case 18: watcall(game::options_show_info_addr); break;            // unreachable (sel < 18)
    default: break;
    }
}

uint32_t options_menu_() {
    OptionsFrame f;
    f.items = MENU_OPTIONS_ITEMS;
    watcall(game::misc_load_glue_background_addr);
    watcall(game::graf_restore_background_addr);
    watcall(game::graf_present_addr);
    f.done = 0;
    f.sel = 0;
    watcall(game::menu_flush_input_addr);
    do {
        watcall(game::graf_restore_background_addr);
        watcall(game::joy_poll_addr);
        options_msg_line(f, 0, 0xfa, 0x19, you_opt_team_play);
        options_msg_line(f, 1, 0xfb, 0x19, flow_opt_random_start);
        {
            const uint32_t n = watcall(game::net1_get_player_name_addr);
            sprintf3(u(f.text), msg(0xfc), n);
            options_line(f, 2);
        }
        options_msg_line(f, 3, 0xfd, 0x127, bomb_opt_conveyor_speed);
        options_msg_line(f, 4, 0xfe, 0x19, flow_opt_stomped_detonate);
        options_msg_line(f, 5, 0xff, 0x19, you_opt_win_by_kills);
        options_msg_line(f, 6, 0x100, 0x19, you_opt_goldman);
        options_msg_line(f, 7, 0x101, 0x13b, flow_opt_enclosement_depth);
        sprintf3(u(f.text), msg(0x102), u(flow_scheme_filename));
        options_line(f, 8);
        {
            const uint32_t t = watcall(game::options_playtime_text_addr);
            sprintf3(u(f.text), msg(0x103), t);
            options_line(f, 9);
        }
        options_msg_line(f, 10, 0x104, 0x19, you_opt_assign_keyboards);
        options_msg_line(f, 11, 0x105, 0x19, bomb_opt_diseases_destroyable);
        options_msg_line(f, 12, 0x106, 0x19, you_opt_lost_net_revert_ai);
        options_msg_line(f, 13, 0x107, 0x19, flow_opt_disable_music);
        {
            // pushed dial, baud, irq, port (read before the message): args port, irq, baud, dial
            const uint32_t dial = u(menu_opt_modemdial);
            const uint32_t baud = (uint32_t)menu_opt_modembaud;
            const uint32_t irq = (uint32_t)menu_opt_modemirq;
            const uint32_t port = (uint32_t)menu_opt_modemport;
            sprintf6(u(f.text), msg(0x108), port, irq, baud, dial);
            options_line(f, 14);
        }
        sprintf2(u(f.text), msg(0x109));
        options_line(f, 15);
        sprintf2(u(f.text), msg(0x10a));
        options_line(f, 16);
        options_msg_line(f, 17, 0x10b, 0x19, not_(menu_opt_smallmemory));
        {
            const int32_t dy = (int32_t)vget(0x2eb);
            const int32_t y = add_(mul_(f.sel, dy), add_((int32_t)vget(0x2ea), 0x10));
            const int32_t x = (int32_t)vget(0x2e9) - 0x14;
            watcall(game::misc_draw_cursor_addr, (uint32_t)x, (uint32_t)y);
        }
        watcall(game::misc_draw_help_hint_addr);
        watcall(game::graf_present_addr);
        f.key = (int32_t)get_key();
        if (f.key != FLOW_KEY_NONE && f.key != FLOW_KEY_CLICK) tunes_play_(FLOW_SND_CLICK);
        switch ((uint32_t)f.key) {
        case MENU_KEY_UP:
            if (--f.sel < 0) f.sel = f.items - 1;
            break;
        case MENU_KEY_DOWN:
            if (++f.sel >= f.items) f.sel = 0;
            break;
        case FLOW_KEY_ESC:
            f.done = 1;
            break;
        case FLOW_KEY_F1:
            watcall(game::misc_show_help_addr);
            break;
        case FLOW_KEY_ENTER:
        case FLOW_KEY_SPACE:
        case MENU_KEY_RIGHT:
            options_table(f, true);
            break;
        case MENU_KEY_LEFT:
            options_table(f, false);
            break;
        default:
            break;
        }
    } while (!f.done);
    return watcall(game::clock_set_limit_addr, (uint32_t)world_opt_playtime);
}

// ---- game_settings_save 0x40ff57 / game_settings_restore 0x40ffbc --------------------------------------------
// Eight settings to / from menu_saved_settings (win_by_kills, stomped, conveyor, team_play, enclosement, playtime,
// diseases_destroyable, lost_net_revert_ai). EAX = the last one copied.
uint32_t game_settings_save_() {
    int32_t* s = menu_saved_settings;
    s[0] = you_opt_win_by_kills;
    s[1] = flow_opt_stomped_detonate;
    s[2] = bomb_opt_conveyor_speed;
    s[3] = you_opt_team_play;
    s[4] = flow_opt_enclosement_depth;
    s[5] = world_opt_playtime;
    s[6] = bomb_opt_diseases_destroyable;
    s[7] = you_opt_lost_net_revert_ai;
    return (uint32_t)s[7];
}
uint32_t game_settings_restore_() {
    const int32_t* s = menu_saved_settings;
    you_opt_win_by_kills = s[0];
    flow_opt_stomped_detonate = s[1];
    bomb_opt_conveyor_speed = s[2];
    you_opt_team_play = s[3];
    flow_opt_enclosement_depth = s[4];
    world_opt_playtime = s[5];
    bomb_opt_diseases_destroyable = s[6];
    you_opt_lost_net_revert_ai = s[7];
    return (uint32_t)s[7];
}

// ---- cfg_get_info 0x41739c -----------------------------------------------------------------------------------
// cfg.ini (or $MBCFG) read on the first call into menu_cfg_lines (no bound on the count), '~' / '|' substituted
// when menu_cfg_tilde_char is set; no file: printf + exit(1). Then key == 0 -> 0; else the first "key...=value"
// line whose start matches key for strlen(key) characters (strnicmp: a PREFIX match) -> out = value, 0; none ->
// out = "", 1. (The original doesn't save EDX; the thunk does -- no caller reads it.)
struct CfgFrame {
    char name[0x64];         // -0xe4 "cfg.ini" or $MBCFG (a long one runs into line and the locals)
    char line[0x64];         // -0x80 fgets 0x63
    uint32_t out;            // -0x1c
    uint32_t key;            // -0x18
    uint32_t p;              // -0x14
    int32_t i;               // -0x10
    int32_t len;             // -0xc
    uint32_t f;              // -8
    int32_t ret;             // -4
};
static_assert(sizeof(CfgFrame) == 0xe4, "cfg frame");

uint32_t cfg_get_info_(uint32_t key, uint32_t out) {
    CfgFrame fr;
    fr.key = key;
    fr.out = out;
    if (!menu_cfg_loaded) {
        menu_cfg_loaded = 1;
        strcpy_(u(fr.name), k_cfg_ini);
        fr.p = watcall(game::getenv_addr, k_mbcfg);
        if (fr.p) strcpy_(u(fr.name), fr.p);
        fr.f = watcall(game::fopen_addr, u(fr.name), k_rt);
        if (fr.f) {
            do {
                fr.line[0] = 0;
                watcall(game::fgets_addr, u(fr.line), 0x63, fr.f);
                if (fr.line[0]) {
                    fr.p = strchr_(u(fr.line), '\n');
                    if (fr.p) *(char*)fr.p = 0;
                    strcpy_(u(menu_cfg_lines[menu_cfg_count]), u(fr.line));
                    menu_cfg_count++;
                }
            } while (!(*(uint8_t*)(fr.f + 0xc) & 0x10));
            watcall(game::fclose_addr, fr.f);
            if (menu_cfg_tilde_char) {
                for (fr.i = 0; fr.i < menu_cfg_count; fr.i++) {
                    fr.p = strchr_(u(menu_cfg_lines[fr.i]), '~');
                    if (fr.p) *(char*)fr.p = menu_cfg_tilde_char;
                    fr.p = strchr_(u(menu_cfg_lines[fr.i]), '|');
                    if (fr.p) *(char*)fr.p = menu_cfg_bar_char;
                }
            }
        } else {
            const uint32_t args[2] = {k_no_cfg, u(fr.name)};
            cdecl_call(game::printf_addr, 2, args);
            watcall(game::exit_addr, 1);
        }
    }
    if (!fr.key) {
        fr.ret = 0;
        return (uint32_t)fr.ret;
    }
    fr.len = (int32_t)watcall(game::strlen_addr, fr.key);
    for (fr.i = 0; fr.i < menu_cfg_count; fr.i++) {
        fr.p = strchr_(u(menu_cfg_lines[fr.i]), '=');
        if (!fr.p) continue;
        fr.p++;
        if (watcall(game::strnicmp_addr, u(menu_cfg_lines[fr.i]), fr.key, (uint32_t)fr.len) != 0) continue;
        if (fr.out) strcpy_(fr.out, fr.p);
        fr.ret = 0;
        return (uint32_t)fr.ret;
    }
    if (fr.out) *(char*)fr.out = 0;
    fr.ret = 1;
    return (uint32_t)fr.ret;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(draw_field_preview) { (void)a; return options_draw_field_preview_(); }
ADAPTER(match_setup) { return options_match_setup_(a.eax); }
ADAPTER(edit_node_name) { (void)a; return options_edit_node_name_(); }
ADAPTER(show_info) { (void)a; return options_show_info_(); }
ADAPTER(choose_scheme) { (void)a; return options_choose_scheme_(); }
ADAPTER(cycle_playtime) { return options_cycle_playtime_((int32_t)a.eax); }
ADAPTER(playtime_text) { (void)a; return options_playtime_text_(); }
ADAPTER(wait_key) { return options_wait_key_(a.eax); }
ADAPTER(keyboard_config) { (void)a; return options_keyboard_config_(); }
ADAPTER(toggle_memory) { (void)a; return options_toggle_memory_(); }
ADAPTER(menu) { (void)a; return options_menu_(); }
ADAPTER(settings_save) { (void)a; return game_settings_save_(); }
ADAPTER(settings_restore) { (void)a; return game_settings_restore_(); }
ADAPTER(cfg_info) { return cfg_get_info_(a.eax, a.edx); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_cfg(const WatcomArgs& a, PortRegion* r, int max) {     // out (a line's value: < 0x64), the heap (fopen)
    int n = 0;
    if (a.edx) r[n++] = {(void*)a.edx, 0x64};
    return n + heap_footprint(a, r + n, max - n);
}

// (sound -- the click / buzz / select through tunes_play, directly or in the boxes --, modal input, windows and
// the exits make every screen NO_SHADOW; the field preview draws into the heap background and loads files only)
PORT_FN(options_draw_field_preview, draw_field_preview_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_match_setup, match_setup_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_edit_node_name, edit_node_name_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_show_info, show_info_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_choose_scheme, choose_scheme_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_cycle_playtime, cycle_playtime_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_playtime_text, playtime_text_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_wait_key, wait_key_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_keyboard_config, keyboard_config_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_toggle_memory, toggle_memory_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_menu, menu_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(game_settings_save, settings_save_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(game_settings_restore, settings_restore_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(cfg_get_info, cfg_info_in, 0, fp_cfg, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
