// bmport -- rewrites of the scheme editor (stage 2.6d, see menu_lib.h): the empty init / enter / leave hooks,
// the tile frames and grid, the title, the power-up screens and the editor itself (mouse-driven painting and
// start moving, a key map, the save prompt), the editor menu and its entry from the main menu (Ctrl-E x6).
//
// Every local that a string can overflow lives in a packed struct laid out as the original's frame (the
// sprintf / strcpy / gnw_win_get_str buffers spill upward into the locals after them), and every local is
// read back from that struct after each call, as the original re-reads [ebp - n]: an overflow inside the
// frame changes the same locals as in the original. (Beyond the frame, the original's saved registers and
// return address get MSVC's frame instead.)
//
// menu_get_key is hooked in input.cpp: called through its address like every other game function.
// The font's height proc (0x45c37c) is called through its stored address.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "menu_lib.h"

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }

const uint32_t k_fmt_blank = 0x4580c0;      // "tile %d blank"
const uint32_t k_fmt_solid = 0x4580ce;      // "tile %d solid"
const uint32_t k_fmt_brick = 0x4580dc;      // "tile %d brick"
const uint32_t k_fmt_u = 0x4580ea;          // "%u"
const uint32_t k_fmt_d = 0x4580ed;          // "%d"
const uint32_t k_fmt_teamring = 0x4580f0;   // "teamring%u"

uint32_t msg_(uint32_t n) { return watcall(game::misc_get_message_addr, n); }
uint32_t sprintf2_(uint32_t buf, uint32_t fmt) {
    const uint32_t a[2] = {buf, fmt};
    return cdecl_call(game::sprintf_addr, 2, a);
}
uint32_t sprintf3_(uint32_t buf, uint32_t fmt, uint32_t x) {
    const uint32_t a[3] = {buf, fmt, x};
    return cdecl_call(game::sprintf_addr, 3, a);
}
uint32_t sprintf4_(uint32_t buf, uint32_t fmt, uint32_t x, uint32_t y) {
    const uint32_t a[4] = {buf, fmt, x, y};
    return cdecl_call(game::sprintf_addr, 4, a);
}
// graf_print(win, str, width, x; y, colour, outline) -- the window re-read at each call, as the original
uint32_t print_(uint32_t str, uint32_t w, uint32_t x, uint32_t y, uint32_t colour, uint32_t outline) {
    const uint32_t st[3] = {y, colour, outline};
    return watcall_stack(game::graf_print_addr, 3, st, (uint32_t)flow_main_window, str, w, x);
}
// gnw_win_get_str(buf, max, title, x; y)
uint32_t get_str_(uint32_t buf, uint32_t max, uint32_t title, uint32_t x, uint32_t y) {
    const uint32_t st[1] = {y};
    return watcall_stack(game::gnw_win_get_str_addr, 1, st, buf, max, title, x);
}
uint32_t get_key_() { return watcall(game::menu_get_key_addr); }
// The help line both screens draw: graf_print(main, msg 0x2e1, 0x1f4, 0x14; 0x1dc - text_height(), white, black).
// text_height (indirect) runs BEFORE the message is fetched, with EAX = the white byte the original had loaded.
uint32_t help_line_() {
    const uint32_t black = flow_col_black, white = flow_col_white;
    const uint32_t h = watcall(graf_text_height_proc, white);
    const uint32_t y = 0x1dc - h;
    const uint32_t m = msg_(MENU_MSG_ED_HELP);
    return print_(m, 0x1f4, 0x14, y, white, black);
}

// ---- editor_shutdown / editor_enter / editor_leave 0x4021a8 / 0x4021dc / 0x4021f1 ----------------------------
// Empty: EAX = entry EAX.
uint32_t editor_nothing_(uint32_t eax) { return eax; }

// ---- editor_init 0x4021bd ------------------------------------------------------------------------------------
// misc_register_deinit(editor_shutdown); its EAX. EDX / EBX / ECX passed through.
uint32_t editor_init_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    return watcall(game::misc_register_deinit_addr, game::editor_shutdown_addr, edx, ebx, ecx);
}

// ---- editor_tile_frame 0x402206 ------------------------------------------------------------------------------
// type (unsigned) 0 / 1 / 2 -> sprintf(name, "tile %d blank|solid|brick", menu_editor_field); other: no sprintf
// (the name is uninitialised stack in the original -- unreachable; zeroed here). EAX = ani_seqno_to_frameno(
// ani_find_sequence(name), 0). QUIRK: field -1 -> ani_find_sequence never returns (kept).
#pragma pack(push, 1)
struct TileFrame {
    char name[0x64];        // -0x70
    int32_t seq;            // -0xc
    uint32_t type;          // -8
    int32_t result;         // -4
};
#pragma pack(pop)
static_assert(sizeof(TileFrame) == 0x70, "TileFrame");
uint32_t editor_tile_frame_(uint32_t type, uint32_t ebx, uint32_t ecx) {
    TileFrame f = {};       // uninitialised in the original (only the unreachable type > 2 path reads it)
    f.type = type;
    if (f.type == 0) sprintf3_(u(f.name), k_fmt_blank, (uint32_t)menu_editor_field);
    else if (f.type == 1) sprintf3_(u(f.name), k_fmt_solid, (uint32_t)menu_editor_field);
    else if (f.type == 2) sprintf3_(u(f.name), k_fmt_brick, (uint32_t)menu_editor_field);
    f.seq = (int32_t)watcall(game::ani_find_sequence_addr, u(f.name), 0, ebx, ecx);
    f.result = (int32_t)watcall(game::ani_seqno_to_frameno_addr, (uint32_t)f.seq, 0, ebx, ecx);
    return (uint32_t)f.result;
}

// ---- editor_draw_grid 0x4022a1 -------------------------------------------------------------------------------
// Every cell: the blank tile at (col_to_px, row_to_px), then the cell's tile if not 0 (ECX = px into
// graf_queue_frame). EAX = the row counter at the end (map_arena_h, or 0 when h <= 0).
uint32_t editor_draw_grid_() {
    int32_t row = 0;
    for (; row < map_arena_h; row++) {
        for (int32_t col = 0; col < map_arena_w; col++) {
            const uint32_t px = watcall(game::map_col_to_px_addr, (uint32_t)col);
            const uint32_t py = watcall(game::map_row_to_px_addr, (uint32_t)row);
            uint32_t fr = watcall(game::editor_tile_frame_addr, 0);
            watcall(game::graf_queue_frame_addr, px, py, fr, px);
            const uint32_t t = watcall(game::scheme_get_cell_addr, (uint32_t)col, (uint32_t)row);
            if (t != 0) {
                fr = watcall(game::editor_tile_frame_addr, t);
                watcall(game::graf_queue_frame_addr, px, py, fr, px);
            }
        }
    }
    return (uint32_t)row;
}

// ---- editor_draw_title 0x40234e ------------------------------------------------------------------------------
// graf_print_centered_v(main, msg 0x2bc, screen_w / 2 (signed), 10; white, black). EAX = its.
uint32_t editor_draw_title_() {
    const uint32_t black = flow_col_black, white = flow_col_white;
    const int32_t w = graf_screen_w;
    const uint32_t cx = (uint32_t)((int32_t)((uint32_t)w - (uint32_t)(w >> 31)) >> 1);
    const uint32_t m = msg_(MENU_MSG_ED_TITLE);
    const uint32_t st[2] = {white, black};
    return watcall_stack(game::graf_print_centered_v_addr, 2, st, (uint32_t)flow_main_window, m, cx, 10);
}

// ---- editor_edit_powerup 0x4023a2 ----------------------------------------------------------------------------
// Four prompts for power-up i (no range checks): born-with (get_str "%u" -> atoi), forbidden (yes / no),
// has-override (yes / no), then the override value (get_str "%d" -> atoi) or override = 0. The power-up's name
// (msg 0x352 + i) is fetched fresh before each question's format message. -1 (cancel) keeps a value.
// EAX: the override path -> atoi's or -1; else i * 4.
#pragma pack(push, 1)
struct PowerupFrame {
    char buf[0x64];         // -0xd8
    char title[0x64];       // -0x74  (sprintf with the message + name: spills into i, r, x, y)
    int32_t i;              // -0x10
    int32_t r;              // -0xc
    int32_t x;              // -8   0x19
    int32_t y;              // -4   0x190
};
#pragma pack(pop)
static_assert(sizeof(PowerupFrame) == 0xd8, "PowerupFrame");
uint32_t editor_edit_powerup_(uint32_t i) {
    PowerupFrame f;
    f.i = (int32_t)i;
    f.x = 0x19;
    f.y = 0x190;
    // 1. born with
    {
        const uint32_t name = msg_(MENU_MSG_POWERUP_NAMES + (uint32_t)f.i);
        const uint32_t fmt = msg_(MENU_MSG_PU_BORNWITH_Q);
        sprintf3_(u(f.title), fmt, name);
    }
    sprintf3_(u(f.buf), k_fmt_u, (uint32_t)menu_scheme_bornwith[f.i]);
    f.r = (int32_t)get_str_(u(f.buf), 0x14, u(f.title), (uint32_t)f.x, (uint32_t)f.y);
    if (f.r != -1) {
        const uint32_t v = watcall(game::atoi_addr, u(f.buf));
        menu_scheme_bornwith[f.i] = (int32_t)v;
    }
    // 2. forbidden
    {
        const uint32_t name = msg_(MENU_MSG_POWERUP_NAMES + (uint32_t)f.i);
        const uint32_t fmt = msg_(MENU_MSG_PU_FORBID_Q);
        sprintf3_(u(f.title), fmt, name);
    }
    f.r = (int32_t)watcall(game::gnw_win_yes_no_addr, u(f.title), (uint32_t)f.x, (uint32_t)f.y, flow_col_white);
    if (f.r != -1) menu_scheme_forbidden[f.i] = f.r;
    // 3. has override
    {
        const uint32_t name = msg_(MENU_MSG_POWERUP_NAMES + (uint32_t)f.i);
        const uint32_t fmt = msg_(MENU_MSG_PU_HAS_OVERRIDE_Q);
        sprintf3_(u(f.title), fmt, name);
    }
    f.r = (int32_t)watcall(game::gnw_win_yes_no_addr, u(f.title), (uint32_t)f.x, (uint32_t)f.y, flow_col_white);
    if (f.r != -1) menu_scheme_has_override[f.i] = f.r;
    // 4. the override value
    if (menu_scheme_has_override[f.i] != 0) {
        {
            const uint32_t name = msg_(MENU_MSG_POWERUP_NAMES + (uint32_t)f.i);
            const uint32_t fmt = msg_(MENU_MSG_PU_OVERRIDE_Q);
            sprintf3_(u(f.title), fmt, name);
        }
        sprintf3_(u(f.buf), k_fmt_d, (uint32_t)menu_scheme_override[f.i]);
        f.r = (int32_t)get_str_(u(f.buf), 0x14, u(f.title), (uint32_t)f.x, (uint32_t)f.y);
        if (f.r == -1) return (uint32_t)f.r;
        const uint32_t v = watcall(game::atoi_addr, u(f.buf));
        menu_scheme_override[f.i] = (int32_t)v;
        return v;
    }
    menu_scheme_override[f.i] = 0;
    return (uint32_t)f.i << 2;
}

// ---- editor_powerup_screen 0x402595 --------------------------------------------------------------------------
// The 13 power-up lines with a "Modify" button each (created once, key 0x1388 + i -> editor_edit_powerup(i)).
// No click sound. Ends on Space / Enter / ESC / 'Q' / 'q'; F1 -> help (then the mouse shown again).
// The 13 buttons destroyed; EAX 12 (the destroy loop's counter before its last increment).
#pragma pack(push, 1)
struct PowerupScreenFrame {
    char text[0x64];        // -0xac  (spills into y, x, btn[], i, done, key)
    int32_t y;              // -0x48
    int32_t x;              // -0x44
    int32_t btn[13];        // -0x40
    int32_t i;              // -0xc
    int32_t done;           // -8
    int32_t key;            // -4
};
#pragma pack(pop)
static_assert(sizeof(PowerupScreenFrame) == 0xac, "PowerupScreenFrame");
uint32_t editor_powerup_screen_() {
    PowerupScreenFrame f;
    for (f.i = 0; f.i < 13; f.i++) f.btn[f.i] = -1;
    watcall(game::gnw_mouse_show_addr);
    watcall(game::menu_flush_input_addr);
    f.done = 0;
    do {
        watcall(game::graf_restore_background_addr);
        {
            const uint32_t black = flow_col_black, col = flow_col_winner;   // 0x2bff
            const uint32_t m = msg_(MENU_MSG_PU_TITLE);
            print_(m, 0x12c, 0x1e, 0x1e, col, black);
        }
        help_line_();
        for (f.i = 0; f.i < 13; f.i++) {
            f.x = 10;
            f.y = f.i * 0x18 + 0x3c;
            if (f.btn[f.i] == -1) {
                const uint32_t m = msg_(MENU_MSG_PU_MODIFY);
                const uint32_t st[5] = {0xffffffffu, MENU_KEY_POWERUP_BASE + (uint32_t)f.i, 0xffffffffu, m, 0};
                const uint32_t b = watcall_stack(game::gnw_button_create_text_addr, 5, st, (uint32_t)flow_main_window,
                                                 (uint32_t)f.x, (uint32_t)(f.y - 4), 0xffffffffu);
                f.btn[f.i] = (int32_t)b;
            }
            {
                const uint32_t name = msg_(MENU_MSG_POWERUP_NAMES + (uint32_t)f.i);
                const uint32_t fmt = msg_(MENU_MSG_PU_NAME);
                sprintf3_(u(f.text), fmt, name);
            }
            print_(u(f.text), 0x64, (uint32_t)(f.x + 0x50), (uint32_t)f.y, flow_col_7fea, flow_col_black);
            {
                const uint32_t yn = msg_(MENU_MSG_NO + (uint32_t)menu_scheme_forbidden[f.i]);
                const uint32_t born = (uint32_t)menu_scheme_bornwith[f.i];
                const uint32_t fmt = msg_(MENU_MSG_PU_LINE);
                sprintf4_(u(f.text), fmt, born, yn);
            }
            print_(u(f.text), 0x12c, (uint32_t)(f.x + 0xc8), (uint32_t)f.y, flow_col_white, flow_col_black);
            if (menu_scheme_has_override[f.i] != 0) {
                const uint32_t v = (uint32_t)menu_scheme_override[f.i];
                const uint32_t fmt = msg_(MENU_MSG_PU_OVERRIDE);
                sprintf3_(u(f.text), fmt, v);
            } else {
                const uint32_t fmt = msg_(MENU_MSG_PU_NO_OVERRIDE);
                sprintf2_(u(f.text), fmt);
            }
            print_(u(f.text), 0xa0, (uint32_t)(f.x + 0x1b8), (uint32_t)f.y, flow_col_white, flow_col_black);
        }
        watcall(game::graf_present_addr);
        f.key = (int32_t)get_key_();
        if (f.key >= (int32_t)MENU_KEY_POWERUP_BASE && f.key < (int32_t)MENU_KEY_POWERUP_BASE + 13)
            watcall(game::editor_edit_powerup_addr, (uint32_t)(f.key - (int32_t)MENU_KEY_POWERUP_BASE));
        switch ((uint32_t)f.key) {   // unsigned compare chain
        case 0x20: case 0x0d: case 0x1b: case 'Q': case 'q':
            f.done = 1;
            break;
        case 0x13b:
            watcall(game::misc_show_help_addr);
            watcall(game::gnw_mouse_show_addr);
            break;
        default:
            break;
        }
    } while (f.done == 0);
    uint32_t eax = 0;
    for (f.i = 0; f.i < 13; f.i++) {
        watcall(game::gnw_button_destroy_addr, (uint32_t)f.btn[f.i]);
        eax = (uint32_t)f.i;
    }
    return eax;
}

// ---- editor_edit_scheme 0x4028d2 -----------------------------------------------------------------------------
// THE EDITOR (menu_lib.h). The frame is menu_editor_frame (0x118 bytes): the file / name sprintf and the 'n'
// strcpy (name 0xa0 into text 0x64) spill into saved_name and the locals after it, which are re-read from the
// frame as the original does. The key dispatch: k = key - 2; k > 0x139 (unsigned) -> nothing; else the
// original's scan table (25 words at 0x402cb0, targets at 0x402ce2; no match -> nothing) as a switch over the
// same codes. QUIRKS kept: '0' -> field -1 (the next tile frame hangs), team rings 2+ hang, quitting saves even
// when the file-name dialog is cancelled, 'p' and Ctrl-B always count as changes. EAX = gnw_mouse_hide's.
uint32_t editor_edit_scheme_(uint32_t is_new) {
    menu_editor_frame f = {};   // (every local is written before it is read)
    f.is_new = (int32_t)is_new;
    watcall(game::misc_load_glue_background_addr);
    watcall(game::strcpy_addr, u(f.saved_name), u(flow_scheme_filename));
    if (f.is_new != 0) {
        watcall(game::scheme_set_default_addr);
        const uint32_t m = msg_(MENU_MSG_ED_NEWFILE);
        watcall(game::strcpy_addr, u(flow_scheme_filename), m);
    } else {
        watcall(game::options_choose_scheme_addr);
        const uint32_t path = watcall(game::misc_data_path_addr, u(flow_scheme_filename));
        watcall(game::scheme_load_addr, path);
    }
    watcall(game::gnw_mouse_show_addr);
    f.tile = 0;
    for (f.i = 0; f.i < 10; f.i++) {
        get_key_();
        watcall(game::misc_delay_addr, 10);
    }
    watcall(game::menu_flush_input_addr);
    f.player = 0;
    f.changes = 0;
    f.done = 0;
    do {
        // ---- draw ----
        watcall(game::graf_restore_background_addr);
        watcall(game::editor_draw_grid_addr);
        watcall(game::gnw_mouse_get_position_addr, u(&f.mx), u(&f.my));
        f.mbuttons = watcall(game::gnw_mouse_get_buttons_addr);
        {
            const uint32_t fr = watcall(game::editor_tile_frame_addr, (uint32_t)f.tile);
            watcall(game::graf_queue_frame_addr, (uint32_t)f.mx, (uint32_t)f.my, fr, (uint32_t)f.mx);
        }
        watcall(game::graf_flush_queue_addr);
        {
            const uint32_t fmt = msg_(MENU_MSG_ED_FILE);
            sprintf4_(u(f.text), fmt, u(flow_scheme_filename), u(menu_scheme_name));
        }
        print_(u(f.text), 0x1f4, 0x14, 5, flow_col_white, flow_col_black);
        {
            const uint32_t d = (uint32_t)world_brick_density;
            const uint32_t fmt = msg_(MENU_MSG_ED_DENSITY);
            sprintf3_(u(f.text), fmt, d);
        }
        print_(u(f.text), 0x1f4, 0x14, 0x17, flow_col_white, flow_col_black);
        {
            const uint32_t p = (uint32_t)(f.player + 1);
            const uint32_t fmt = msg_(MENU_MSG_ED_PLAYER);
            sprintf3_(u(f.text), fmt, p);
        }
        print_(u(f.text), 0xc8, 0x14, 0x29, flow_col_white, flow_col_black);
        help_line_();
        for (f.i = 0; f.i < 10; f.i++) {
            sprintf3_(u(f.text), k_fmt_u, (uint32_t)(f.i + 1));
            const uint32_t tc = watcall(game::graf_player_text_color_addr, (uint32_t)f.i);
            const uint32_t pc = watcall(game::graf_player_color_addr, (uint32_t)f.i);
            uint32_t starts = u(menu_scheme_starts);
            const uint32_t y = watcall(game::map_row_to_px_addr, (uint32_t)((menu_scheme_start*)starts)[f.i].y,
                                       starts) - 0x24;
            starts = u(menu_scheme_starts);
            const uint32_t x = watcall(game::map_col_to_px_addr, (uint32_t)((menu_scheme_start*)starts)[f.i].x,
                                       starts) - 0x14;
            {
                const uint32_t st[3] = {y, pc, tc};
                watcall_stack(game::graf_print_addr, 3, st, (uint32_t)flow_main_window, u(f.text), 0x28, x);
            }
            starts = u(menu_scheme_starts);
            sprintf3_(u(f.text), k_fmt_teamring, (uint32_t)((menu_scheme_start*)starts)[f.i].team);
            starts = u(menu_scheme_starts);
            const uint32_t y2 = watcall(game::map_row_to_px_addr, (uint32_t)((menu_scheme_start*)starts)[f.i].y,
                                        starts, u(f.text)) - 0x24;
            starts = u(menu_scheme_starts);
            const uint32_t x2 = watcall(game::map_col_to_px_addr, (uint32_t)((menu_scheme_start*)starts)[f.i].x,
                                        y2, u(f.text), starts) - 0x14;
            // ECX = the starts pointer (left over); team not 0 / 1 -> "teamring2.." never found: HANGS
            watcall(game::graf_draw_sequence_by_name_addr, x2, y2, u(f.text), starts);
        }
        watcall(game::graf_present_addr);
        // ---- mouse ----
        if (f.mbuttons & 1) {   // left: paint (row first)
            const uint32_t tile = (uint32_t)f.tile;
            const uint32_t r = watcall(game::map_px_to_row_addr, (uint32_t)f.my, 0, tile);
            const uint32_t c = watcall(game::map_px_to_col_addr, (uint32_t)f.mx, r, tile);
            watcall(game::scheme_set_cell_addr, c, r, tile);
            f.changes++;
        }
        if (f.mbuttons & 2) {   // right: move the current player's start (col first), clamped
            f.col = (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)f.mx);
            f.row = (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)f.my);
            if (f.col < 0) f.col = 0;
            if (f.col >= map_arena_w) f.col = map_arena_w - 1;
            if (f.row < 0) f.row = 0;
            if (f.row >= map_arena_h) f.row = map_arena_h - 1;
            menu_scheme_starts[f.player].x = f.col;
            menu_scheme_starts[f.player].y = f.row;
            f.changes++;
        }
        // ---- keys ----
        f.key = (int32_t)get_key_();
        f.k = (uint32_t)f.key - 2;
        if (f.k > 0x139) continue;   // default (0x40311b)
        switch (f.k) {                // the scan table's 25 words (key - 2)
        case 0x13b - 2:               // F1 -> 0x402d89
            watcall(game::misc_show_help_addr);
            watcall(game::gnw_mouse_show_addr);
            break;
        case '=' - 2: case '+' - 2:   // 0x402d98
            f.player++;
            if (f.player >= 10) f.player = 0;
            break;
        case '-' - 2: case '_' - 2:   // 0x402db0
            f.player--;
            if (f.player < 0) f.player = 9;
            break;
        case '1' - 2: f.tile = 0; break;   // 0x402dc8
        case '2' - 2: f.tile = 1; break;   // 0x402dd4
        case '3' - 2: f.tile = 2; break;   // 0x402de0
        case '0' - 2:                 // 0x402dec: the field 0 -> -1 (HANG at the next tile frame), -1 -> 0
            menu_editor_field++;
            if (menu_editor_field > 0) menu_editor_field = -1;
            break;
        case 'p' - 2: case 'P' - 2:   // 0x402e0a
            watcall(game::editor_powerup_screen_addr);
            f.changes++;
            break;
        case 'n' - 2: case 'N' - 2: { // 0x402e1a: the name (strcpy 0xa0 into 0x64: may spill)
            watcall(game::strcpy_addr, u(f.text), u(menu_scheme_name));
            const uint32_t m = msg_(MENU_MSG_ED_NAME);
            f.name_r = (int32_t)get_str_(u(f.text), 0x1e, m, 0x19, 0xb4);
            if (f.name_r != -1) {
                watcall(game::strcpy_addr, u(menu_scheme_name), u(f.text));
                f.changes++;
            }
            break;
        }
        case 't' - 2: case 'T' - 2:   // 0x402e7a
            f.team_new = menu_scheme_starts[f.player].team == 0 ? 1 : 0;
            menu_scheme_starts[f.player].team = f.team_new;
            f.changes++;
            break;
        case 'd' - 2: case 'D' - 2: { // 0x402ec2
            sprintf3_(u(f.text), k_fmt_u, (uint32_t)world_brick_density);
            const uint32_t m = msg_(MENU_MSG_ED_DENSITY_Q);
            f.density_r = (int32_t)get_str_(u(f.text), 0x1e, m, 0x19, 0xb4);
            if (f.density_r != -1) {
                world_brick_density = (int32_t)watcall(game::atoi_addr, u(f.text));
                if (world_brick_density < 0) world_brick_density = 0;
                if (world_brick_density > 100) world_brick_density = 100;
                f.changes++;
            }
            break;
        }
        case 0x20 - 2: case 0x0d - 2: case 0x09 - 2:   // 0x402f53
            f.tile++;
            if (f.tile > 2) f.tile = 0;
            break;
        case MENU_KEY_CTRL_F - 2: {   // 0x402f6b: fill
            const uint32_t l2 = msg_(MENU_MSG_ED_FILL);
            const uint32_t l1 = msg_(MENU_MSG_WARNING);
            f.key = (int32_t)watcall(game::misc_yes_no_box_addr, l1, l2, flow_col_red, flow_col_7fea);
            if (f.key == 1) {
                for (f.fill_row = 0; f.fill_row < map_arena_h; f.fill_row++)
                    for (f.fill_col = 0; f.fill_col < map_arena_w; f.fill_col++)
                        watcall(game::scheme_set_cell_addr, (uint32_t)f.fill_col, (uint32_t)f.fill_row,
                                (uint32_t)f.tile);
                f.changes++;
            }
            break;
        }
        case MENU_KEY_CTRL_B - 2:     // 0x403016: reset (counts as a change always)
            if (f.changes != 0) {
                const uint32_t l2 = msg_(MENU_MSG_ED_OVERWRITE);
                const uint32_t l1 = msg_(MENU_MSG_WARNING);
                f.key = (int32_t)watcall(game::misc_yes_no_box_addr, l1, l2, flow_col_red, flow_col_7fea);
                if (f.key == 1) watcall(game::scheme_set_default_addr);
            } else {
                watcall(game::scheme_set_default_addr);
            }
            f.changes++;
            break;
        case 0x1b - 2: case 'q' - 2: case 'Q' - 2:   // 0x403067: quit (save prompt)
            if (f.changes != 0) {
                const uint32_t l2 = msg_(MENU_MSG_ED_SAVE);
                const uint32_t l1 = msg_(FLOW_MSG_BOX_TITLE);
                f.save_yn = (int32_t)watcall(game::misc_yes_no_box_addr, l1, l2, flow_col_white, flow_col_black);
                if (f.save_yn == 1) {
                    watcall(game::strcpy_addr, u(f.text), u(flow_scheme_filename));
                    const uint32_t m = msg_(MENU_MSG_ED_FILENAME);
                    f.save_name_r = (int32_t)get_str_(u(f.text), 0x1e, m, 0x19, 0xb4);
                    if (f.save_name_r != -1) {
                        watcall(game::strcpy_addr, u(flow_scheme_filename), u(f.text));
                        watcall(game::scheme_fix_filename_addr);
                    }
                    // QUIRK: saved also when the name dialog was cancelled
                    const uint32_t path = watcall(game::misc_data_path_addr, u(flow_scheme_filename));
                    watcall(game::scheme_save_addr, path);
                }
            }
            f.done = 1;
            break;
        default:                      // no match (ECX 0) -> 0x40311b
            break;
        }
    } while (f.done == 0);
    {
        const uint32_t fmt = msg_(MENU_MSG_ED_MAKE_CURRENT);
        sprintf3_(u(f.text), fmt, u(flow_scheme_filename));
    }
    const int32_t r = (int32_t)watcall(game::misc_yes_no_box_addr, u(f.text), 0, flow_col_white, flow_col_black);
    if (r <= 0) watcall(game::strcpy_addr, u(flow_scheme_filename), u(f.saved_name));
    return watcall(game::gnw_mouse_hide_addr);
}

// ---- editor_menu 0x403184 ------------------------------------------------------------------------------------
// glue background; menu_flush_input ONCE (before the loop); LOOP: restore, title, heading (msg 0x2da), the 3
// items (msg 0x2db + i), present, key, click unless -1 / -2; '1' edit existing, '2' new, ESC / 'Q' / 'q' done,
// F1 help + mouse shown. EAX = the last callee's (the click on the closing key).
uint32_t editor_menu_() {
    watcall(game::misc_load_glue_background_addr);
    int32_t done = 0;
    watcall(game::menu_flush_input_addr);
    uint32_t eax = 0;
    do {
        watcall(game::graf_restore_background_addr);
        watcall(game::editor_draw_title_addr);
        {
            const uint32_t black = flow_col_black, col = flow_col_7fea;
            const uint32_t y = watcall(game::value_get_addr, MENU_VAL_ED_HEAD_Y);
            const uint32_t x = watcall(game::value_get_addr, MENU_VAL_ED_HEAD_X);
            const uint32_t w = watcall(game::value_get_addr, MENU_VAL_ED_HEAD_W);
            const uint32_t m = msg_(MENU_MSG_ED_MENU);
            const uint32_t st[3] = {y, col, black};
            watcall_stack(game::graf_print_addr, 3, st, (uint32_t)flow_main_window, m, w, x);
        }
        for (int32_t i = 0; i < 3; i++) {
            const uint32_t black = flow_col_black, white = flow_col_white;
            const uint32_t dy = watcall(game::value_get_addr, MENU_VAL_ED_ITEM_DY);
            const uint32_t off = (uint32_t)i * dy;
            const uint32_t y = watcall(game::value_get_addr, MENU_VAL_ED_ITEM_Y) + off;
            const uint32_t x = watcall(game::value_get_addr, MENU_VAL_ED_ITEM_X);
            const uint32_t w = watcall(game::value_get_addr, MENU_VAL_ED_ITEM_W);
            const uint32_t m = msg_(MENU_MSG_ED_ITEMS + (uint32_t)i);
            const uint32_t st[3] = {y, white, black};
            watcall_stack(game::graf_print_addr, 3, st, (uint32_t)flow_main_window, m, w, x);
        }
        watcall(game::graf_present_addr);
        const int32_t key = (int32_t)get_key_();
        eax = (uint32_t)key;
        if (key != -1 && key != -2) eax = watcall(game::tunes_play_addr, FLOW_SND_CLICK);
        switch ((uint32_t)key) {   // unsigned compare chain
        case '1': eax = watcall(game::editor_edit_scheme_addr, 0); break;
        case '2': eax = watcall(game::editor_edit_scheme_addr, 1); break;
        case 0x1b: case 'Q': case 'q': done = 1; break;
        case 0x13b:
            watcall(game::misc_show_help_addr);
            eax = watcall(game::gnw_mouse_show_addr);
            break;
        default: break;
        }
    } while (done == 0);
    return eax;
}

// ---- editor_run 0x40330e -------------------------------------------------------------------------------------
// saved = team_play; team_play = 0; editor_enter (EAX = saved); editor_menu; editor_leave; team_play = saved.
// EAX = saved.
uint32_t editor_run_() {
    const int32_t saved = you_opt_team_play;
    you_opt_team_play = 0;
    watcall(game::editor_enter_addr, (uint32_t)saved);
    watcall(game::editor_menu_addr);
    watcall(game::editor_leave_addr);
    you_opt_team_play = saved;
    return (uint32_t)saved;
}

}  // namespace

static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(editor_shutdown) { return editor_nothing_(a.eax); }
ADAPTER(editor_init) { return editor_init_(a.edx, a.ebx, a.ecx); }
ADAPTER(editor_enter) { return editor_nothing_(a.eax); }
ADAPTER(editor_leave) { return editor_nothing_(a.eax); }
ADAPTER(editor_tile_frame) { return editor_tile_frame_(a.eax, a.ebx, a.ecx); }
ADAPTER(editor_draw_grid) { (void)a; return editor_draw_grid_(); }
ADAPTER(editor_draw_title) { (void)a; return editor_draw_title_(); }
ADAPTER(editor_edit_powerup) { return editor_edit_powerup_(a.eax); }
ADAPTER(editor_powerup_screen) { (void)a; return editor_powerup_screen_(); }
ADAPTER(editor_edit_scheme) { return editor_edit_scheme_(a.eax); }
ADAPTER(editor_menu) { (void)a; return editor_menu_(); }
ADAPTER(editor_run) { (void)a; return editor_run_(); }

// Modal parts (get_str / yes-no / message boxes / the key loops, the click sound) are NO_SHADOW: the session
// replay checks them. editor_init registers an exit handler: NO_SHADOW.
PORT_FN(editor_shutdown, editor_shutdown_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(editor_init, editor_init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(editor_enter, editor_enter_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(editor_leave, editor_leave_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(editor_tile_frame, editor_tile_frame_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(editor_draw_grid, editor_draw_grid_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(editor_draw_title, editor_draw_title_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(editor_edit_powerup, editor_edit_powerup_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(editor_powerup_screen, editor_powerup_screen_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(editor_edit_scheme, editor_edit_scheme_in, 0, fp_heap, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(editor_menu, editor_menu_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(editor_run, editor_run_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
