// bmport -- rewrites from the menu module (stage 2.6a, see menu_lib.h): the net key queue and the input flush,
// misc_data_path (file name -> data path), and misc.c's dialog helpers: the progress box, the debug output
// setup, the blinking cursor, the ticker delay, the quit question, the message / yes-no boxes, the list
// select wrapper, the help browser, the team colour, the help hint, the glue background, the watermark and
// the empty misc_noop.
//
// Every call goes through the original addresses (GNW, the CRT, the font procs at 0x45c378..0x45c380 called
// indirectly with the original's registers). Every gnw_window_create costs 2 rand() calls inside GNW: the call
// order here is the original's. menu_get_key is input.cpp's hook: called through its address like any other.
//
// Registers: misc_message_box / misc_yes_no_box / misc_list_select save only ESI, EDI, EBP in the original
// (EBX, ECX, EDX come back as leftovers) and misc_draw_cursor does not save EDX; the thunk keeps them all,
// which no caller can tell from the original (they reload what they use). misc_data_path keeps every register
// but EAX, as the thunk does.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "menu_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
// (v - (v >> 31)) >> 1: the original's signed halving
inline int32_t half_(int32_t v) { return (int32_t)((uint32_t)v - (uint32_t)(v >> 31)) >> 1; }
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
inline int32_t sub_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }

// string literals (menu_lib.h)
const uint32_t k_nm_fmt = 0x458ebe;       // "NM: '%s' --> "
const uint32_t k_nm_done = 0x458f7c;      // "'%s'\n"
const uint32_t k_rb = 0x458f31;           // "rb"
const uint32_t k_pct_fmt = 0x45910d;      // "%d%%"
const uint32_t k_wt = 0x45915f;           // "wt"
const uint32_t k_cursor1 = 0x459162;      // "cursor1"
const uint32_t k_glue_fmt = 0x45916a;     // "glue%u.plt"
const uint32_t k_gnw_win_debug = 0x42f7cc;

// the colours (rgb555_to_index bytes, zero-extended)
inline uint32_t white_() { return flow_col_white; }
inline uint32_t black_() { return flow_col_black; }

// the current font's procs, called through the stored address with the original's registers
uint32_t text_height_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    return watcall(graf_text_height_proc, eax, edx, ebx, ecx);
}
uint32_t text_width_(uint32_t s, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    return watcall(graf_text_width_proc, s, edx, ebx, ecx);
}
uint32_t msg_(uint32_t n, uint32_t edx = 0, uint32_t ebx = 0, uint32_t ecx = 0) {
    return watcall(game::misc_get_message_addr, n, edx, ebx, ecx);
}
uint32_t value_(uint32_t n) { return watcall(game::value_get_addr, n); }
uint32_t click_() { return watcall(game::tunes_play_addr, FLOW_SND_CLICK); }
// gnw_window_create(x, y, w, h; colour, flags): 2 rand() calls inside
uint32_t window_create_(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t colour, uint32_t flags) {
    const uint32_t args[2] = {colour, flags};
    return watcall_stack(game::gnw_window_create_addr, 2, args, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
}
// graf_print(win, s, width, x; y, colour, outline)
uint32_t graf_print_(uint32_t win, uint32_t s, int32_t w, int32_t x, int32_t y, uint32_t colour, uint32_t outline) {
    const uint32_t args[3] = {(uint32_t)y, colour, outline};
    return watcall_stack(game::graf_print_addr, 3, args, win, s, (uint32_t)w, (uint32_t)x);
}
// graf_print_centered_v(win, s, x, y; colour, outline)
uint32_t print_centered_(uint32_t win, uint32_t s, int32_t x, int32_t y, uint32_t colour, uint32_t outline) {
    const uint32_t args[2] = {colour, outline};
    return watcall_stack(game::graf_print_centered_v_addr, 2, args, win, s, (uint32_t)x, (uint32_t)y);
}
// gnw_button_create_text(win, x, y, enter -1; exit -1, press -1, release, title, flags 0)
uint32_t button_(uint32_t win, int32_t x, int32_t y, uint32_t release, uint32_t title) {
    const uint32_t args[5] = {0xffffffffu, 0xffffffffu, release, title, 0};
    return watcall_stack(game::gnw_button_create_text_addr, 5, args, win, (uint32_t)x, (uint32_t)y, 0xffffffffu);
}

// ---- input ----------------------------------------------------------------------------------------------
// menu_queue_key 0x410401 (k): count < 10 (signed) -> queue[count++] = k; else dropped. EAX = k.
uint32_t menu_queue_key_(uint32_t k) {
    if (menu_key_count < (int32_t)MENU_KEY_QUEUE_LEN) {
        const int32_t i = menu_key_count;
        ++menu_key_count;
        menu_key_queue[i] = (int32_t)k;
    }
    return k;
}

// menu_flush_input 0x41043c: gnw_flush_input_buffer; gnw_kb_clear; count = 0. EAX = gnw_kb_clear's leftover.
uint32_t menu_flush_input_(const WatcomArgs& a) {
    watcall(game::gnw_flush_input_buffer_addr, a.eax, a.edx, a.ebx, a.ecx);
    const uint32_t r = watcall(game::gnw_kb_clear_addr, 0, a.edx, a.ebx, a.ecx);
    menu_key_count = 0;
    return r;
}

// ---- paths ----------------------------------------------------------------------------------------------
// misc_data_path's frame (0x80 bytes from ebp-0x80): copy overflows (strcpy, unchecked) into ext and the
// pointers; ext is strncpy'd 9 bytes and may be unterminated (the 3-char compares stop before its end).
#pragma pack(push, 1)
struct PathFrame {
    uint32_t f;              // -0x80 the "snd" probe's FILE*
    char copy[0x64];         // -0x7c
    char ext[0xc];           // -0x18 (9 used)
    uint32_t name;           // -0xc
    uint32_t p;              // -8
    uint32_t result;         // -4
};
#pragma pack(pop)
static_assert(sizeof(PathFrame) == 0x80, "path frame");

// the slot's buffer, re-read at every use (a long sprintf from slot 4 lands on menu_path_slot itself)
inline uint32_t path_out_() { return u(menu_path_buf) + ((uint32_t)menu_path_slot << 7); }
uint32_t path_sprintf_(uint32_t fmt, uint32_t home, uint32_t dir, const PathFrame& fr) {
    const uint32_t args[5] = {path_out_(), fmt, home, dir, u(fr.copy)};
    return cdecl_call(game::sprintf_addr, 5, args);
}

// misc_data_path 0x411d17 (name): the path after the last '\\' (backslash kept), lower-cased, its extension
// mapped to a data directory (and sometimes a new extension); unknown extension -> the name without it.
// Result in the next of 5 rotating 0x80-byte slots (++ before use). EAX = the slot.
uint32_t misc_data_path_(uint32_t name) {
    PathFrame fr = {};
    fr.name = name;
    fr.p = watcall(game::strrchr_addr, fr.name, '\\');
    if (fr.p) fr.name = fr.p;
    {
        const uint32_t args[2] = {k_nm_fmt, fr.name};
        cdecl_call(game::gnw_debug_print_addr, 2, args);
    }
    ++menu_path_slot;
    if (menu_path_slot >= (int32_t)MENU_PATH_SLOTS) menu_path_slot = 0;
    watcall(game::strcpy_addr, u(fr.copy), fr.name);
    watcall(game::misc_strlwr_addr, u(fr.copy));
    fr.p = watcall(game::strchr_addr, u(fr.copy), '.');
    if (fr.p == 0) {
        watcall(game::strcpy_addr, path_out_(), u(fr.copy), u(menu_path_buf));
    } else {
        const uint32_t dot = fr.p;
        ++fr.p;
        *(char*)dot = 0;
        watcall(game::strncpy_addr, u(fr.ext), fr.p, 9);
        const uint32_t hd = u(menu_hdhome), cd = u(menu_cdhome);
        const uint32_t d_res = 0x458ed0, d_ani = 0x458eee, d_sound = 0x458f19, d_schemes = 0x458f62;
        const uint32_t f_pcx = 0x458ed9, f_ani = 0x458ef7, f_ali = 0x458f08, f_rss = 0x458f24, f_res = 0x458f40,
                       f_cam = 0x458f51, f_sch = 0x458f6f;
        auto is_ = [&](uint32_t lit) { return watcall(game::strcmp_addr, u(fr.ext), lit) == 0; };
        if (is_(0x458ecc)) path_sprintf_(f_pcx, hd, d_res, fr);              // "plt"
        else if (is_(0x458ee6)) path_sprintf_(f_pcx, hd, d_res, fr);         // "but"
        else if (is_(0x458eea)) path_sprintf_(f_ani, hd, d_ani, fr);         // "ani"
        else if (is_(0x458f04)) path_sprintf_(f_ali, hd, d_ani, fr);         // "ali"
        else if (is_(0x458f15)) {                                            // "snd": hd, else cd
            path_sprintf_(f_rss, hd, d_sound, fr);
            fr.f = watcall(game::fopen_addr, path_out_(), k_rb, u(menu_path_buf));
            if (fr.f) watcall(game::fclose_addr, fr.f);
            else path_sprintf_(f_rss, cd, d_sound, fr);
        }
        else if (is_(0x458f34)) path_sprintf_(f_rss, hd, d_sound, fr);       // "hds"
        else if (is_(0x458f38)) path_sprintf_(f_rss, cd, d_sound, fr);       // "cds"
        else if (is_(0x458f3c)) path_sprintf_(f_res, hd, d_res, fr);         // "res"
        else if (is_(0x458f4d)) path_sprintf_(f_cam, hd, d_res, fr);         // "cam"
        else if (is_(0x458f5e)) path_sprintf_(f_sch, hd, d_schemes, fr);     // "sch"
        else watcall(game::strcpy_addr, path_out_(), u(fr.copy), u(menu_path_buf));   // QUIRK: extension lost
    }
    watcall(game::misc_normalize_path_addr, path_out_(), u(menu_path_buf));
    {
        const uint32_t args[2] = {k_nm_done, path_out_()};
        cdecl_call(game::gnw_debug_print_addr, 2, args);
    }
    fr.result = path_out_();
    return fr.result;
}

// ---- misc.c ---------------------------------------------------------------------------------------------
// misc_confirm_quit 0x412987: mouse shown; yes / no "quit?"; mouse hidden. Yes -> music stopped, (no KWD ->
// the quit stream and a 4 s Sleep), misc_fatal_exit(0) (does not return). No: EAX = gnw_mouse_hide's.
uint32_t misc_confirm_quit_() {
    watcall(game::gnw_mouse_show_addr);
    const uint32_t col = flow_col_7fea, red = flow_col_red;
    const uint32_t m = msg_(MENU_MSG_QUIT, 0, red, col);
    const int32_t a = (int32_t)watcall(game::misc_yes_no_box_addr, m, 0, red, col);
    uint32_t r = watcall(game::gnw_mouse_hide_addr);
    if (a != 1) return r;
    watcall(game::tunes_stop_music_addr);
    if (watcall(game::misc_get_kwd_addr) == 0) {
        watcall(game::tunes_play_stream_random_addr, MENU_STREAM_QUIT);
        watcall(game::delay_addr, 4000);
    }
    return watcall(game::misc_fatal_exit_addr, 0);
}

// misc_progress_title 0x412e0c (s): strcpy(title, s) (unchecked: 100+ chars run over menu_progress_win).
// EAX = strcpy's (the title buffer).
uint32_t misc_progress_title_(uint32_t s) {
    return watcall(game::strcpy_addr, u(menu_progress_title), s);
}

// misc_progress 0x412e33 (pct): the progress box. No window -> create (0x96, 0xc8, 0x168 x 8h); still none ->
// EAX -1. pct clamped 0..100; frame, title, outline rect, "pct%", the bar (grey / black), refresh; 100 ->
// destroyed. EAX = refresh's / destroy's.
uint32_t misc_progress_(const WatcomArgs& a) {
    int32_t pct = (int32_t)a.eax;
    const int32_t h = (int32_t)text_height_(a.eax, a.edx, a.ebx, a.ecx);
    const int32_t half = half_(h);
    if (menu_progress_win == -1) {
        menu_progress_win = (int32_t)window_create_(0x96, 0xc8, 0x168, h << 3, 0x100, 4);
        if (menu_progress_win == -1) return 0xffffffffu;
    }
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    watcall(game::graf_window_fill_frame_addr, (uint32_t)menu_progress_win);
    const int32_t tw = (int32_t)text_width_(u(menu_progress_title), 0, 0, 0);
    const int32_t x = half_(sub_(0x168, tw));
    graf_print_((uint32_t)menu_progress_win, u(menu_progress_title), tw, x, add_(h, half), white_(), black_());
    {
        const uint32_t args[2] = {(uint32_t)add_(mul_(h, 6), half), white_()};
        watcall_stack(game::gnw_window_draw_rect_addr, 2, args, (uint32_t)menu_progress_win, 0x1e,
                      (uint32_t)add_(mul_(h, 5), half), 0x14b);
    }
    char num[12];
    {
        const uint32_t args[3] = {u(num), k_pct_fmt, (uint32_t)pct};
        cdecl_call(game::sprintf_addr, 3, args);
    }
    const int32_t tw2 = (int32_t)text_width_(u(num), 0, 0, 0);
    const int32_t x2 = half_(sub_(0x168, tw2));
    graf_print_((uint32_t)menu_progress_win, u(num), tw2, x2, add_(mul_(h, 3), half), flow_col_7fea, black_());
    const int32_t bar_y = add_(half, add_(mul_(h, 5), 1));
    {
        const uint32_t args[2] = {(uint32_t)sub_(h, 1), flow_col_grey};
        watcall_stack(game::gnw_window_fill_addr, 2, args, (uint32_t)menu_progress_win, 0x1f, (uint32_t)bar_y,
                      (uint32_t)(pct * 3));
    }
    {
        const uint32_t args[2] = {(uint32_t)sub_(h, 1), black_()};
        watcall_stack(game::gnw_window_fill_addr, 2, args, (uint32_t)menu_progress_win, (uint32_t)(pct * 3 + 0x1f),
                      (uint32_t)bar_y, (uint32_t)((100 - pct) * 3));
    }
    uint32_t r = watcall(game::gnw_window_refresh_addr, (uint32_t)menu_progress_win);
    if (pct >= 100) {
        r = watcall(game::gnw_window_destroy_addr, (uint32_t)menu_progress_win);
        menu_progress_win = -1;
    }
    return r;
}

// misc_debug_init 0x413b1c: once (armed): mode = atoi(the cfg "debug" setting), unsigned: 1 mono; 2 the GNW
// window (gnw_win_debug); 3 pending = 1 + log to the file named after the digit ("wt"); else pending = 1 +
// no output. Not armed: EAX untouched. EAX = the register call's.
uint32_t misc_debug_init_(uint32_t eax) {
    if (menu_debug_armed == 0) return eax;
    menu_debug_armed = 0;
    const uint32_t m = watcall(game::atoi_addr, u(menu_debug_setting));
    if (m == 1) return watcall(game::gnw_debug_register_mono_addr);
    if (m == 2) return watcall(game::gnw_debug_register_func_addr, k_gnw_win_debug);
    menu_debug_pending = 1;
    if (m == 3) return watcall(game::gnw_debug_register_log_addr, u(menu_debug_setting) + 1, k_wt);
    return watcall(game::gnw_debug_register_func_addr, 0);
}

// misc_debug_reset 0x413bb0: armed = 1; gnw_debug_register_func(0) (output off). EAX = its.
uint32_t misc_debug_reset_() {
    menu_debug_armed = 1;
    return watcall(game::gnw_debug_register_func_addr, 0);
}

// misc_draw_cursor 0x413bd6 (x, y): the "cursor1" blink. time() >= next (unsigned) -> frame 1, next = t +
// rand() % max(value 0x2b3, 1) + value 0x2b2; else a running blink advances and ends at the state count.
// Queues the frame at (x, y) (ECX passed through). EAX = graf_queue_frame's. (EDX isn't saved by the original.)
uint32_t misc_draw_cursor_(const WatcomArgs& a) {
    const uint32_t seq = watcall(game::ani_find_sequence_addr, k_cursor1, a.edx, a.ebx, a.ecx);
    uint32_t t = 0;   // written by time()
    watcall(game::time_addr, u(&t), a.edx, a.ebx, a.ecx);
    if (t >= menu_cursor_next) {
        menu_cursor_frame = 1;
        int32_t n;
        if ((int32_t)value_(MENU_VAL_BLINK_RAND) > 1) n = (int32_t)value_(MENU_VAL_BLINK_RAND);
        else n = 1;
        const int32_t r = (int32_t)watcall(game::rand_addr);
        const int32_t rem = r % n;
        const uint32_t base = value_(MENU_VAL_BLINK_BASE);
        menu_cursor_next = (uint32_t)rem + t + base;
    } else if (menu_cursor_frame != 0) {
        ++menu_cursor_frame;
        const int32_t count = (int32_t)watcall(game::ani_sequence_state_count_by_name_addr, k_cursor1);
        if (count <= menu_cursor_frame) menu_cursor_frame = 0;
    }
    const uint32_t frameno = watcall(game::ani_seqno_to_frameno_addr, seq, (uint32_t)menu_cursor_frame, a.ebx, a.ecx);
    return watcall(game::graf_queue_frame_addr, a.eax, a.edx, frameno, a.ecx);
}

// misc_delay 0x413cb0 (ms): ms / 100 (signed, re-done each pass) times { Sleep(100); gnw_run_tickers }.
// EAX = ms / 100.
uint32_t misc_delay_(const WatcomArgs& a) {
    const int32_t ms = (int32_t)a.eax;
    for (int32_t i = 0;; ++i) {
        const int32_t q = ms / 100;
        if (!(q > i)) return (uint32_t)q;
        watcall(game::delay_addr, 100, (uint32_t)(ms % 100), 100, a.ecx);
        watcall(game::gnw_run_tickers_addr, 0, (uint32_t)(ms % 100), 100, a.ecx);
    }
}

// misc_draw_help_hint 0x413fb9: the F1 hint centred at (value 0x316, value 0x317) in the 0x2bff colour.
// Order: value 0x317, value 0x316, the message. EAX = graf_print_centered_v's.
uint32_t misc_draw_help_hint_() {
    const uint32_t colour = flow_col_winner, outline = black_();
    const int32_t y = (int32_t)value_(MENU_VAL_HINT_Y);
    const int32_t x = (int32_t)value_(MENU_VAL_HINT_X);
    const uint32_t m = msg_(MENU_MSG_HELP_HINT, 0, (uint32_t)x, (uint32_t)y);
    return print_centered_((uint32_t)graf_main_window, m, x, y, colour, outline);
}

// misc_team_color 0x4141f8 (team): team != 0 ? rgb555_to_index[0x7d4a] : white, zero-extended.
uint32_t misc_team_color_(uint32_t team) {
    const uint8_t c = team != 0 ? menu_col_7d4a : flow_col_white;
    return c;
}

// misc_help_browser 0x414235 (pattern): help disabled (value 0xf) -> box(0x5f, 5); no files -> box(0x5f, 4);
// else list select / text viewer until cancelled, then the list freed. EAX = the box's / free_list's.
uint32_t misc_help_browser_(const WatcomArgs& a) {
    const uint32_t pattern = a.eax;
    if (value_(MENU_VAL_HELP_ENABLED) == 0) {
        const uint32_t col = flow_col_7fea, c2 = menu_col_7d4a;
        const uint32_t l2 = msg_(MENU_MSG_NO_HELP, 0, c2, col);
        const uint32_t l1 = msg_(0x5f, l2, c2, col);
        return watcall(game::misc_message_box_addr, l1, l2, c2, col);
    }
    int32_t count = 0;   // written by misc_list_files
    const uint32_t list = watcall(game::misc_list_files_addr, pattern, u(&count), a.ebx, a.ecx);
    if (list == 0) {
        const uint32_t col = flow_col_7fea, c2 = menu_col_7d4a;
        const uint32_t l2 = msg_(MENU_MSG_NO_HELP_FILES, 0, c2, col);
        const uint32_t l1 = msg_(0x5f, l2, c2, col);
        return watcall(game::misc_message_box_addr, l1, l2, c2, col);
    }
    int32_t sel;
    do {
        const uint32_t title = msg_(MENU_MSG_HELP_FILES, list, (uint32_t)count, 0);
        const uint32_t args[3] = {0x64, 0x64, white_()};
        sel = (int32_t)watcall_stack(game::misc_list_select_addr, 3, args, title, list, (uint32_t)count, 0);
        if (sel != -1) watcall(game::misc_text_viewer_addr, ((const uint32_t*)list)[sel]);
    } while (sel != -1);
    return watcall(game::misc_free_list_addr, list, (uint32_t)count);
}

// misc_show_help 0x41431c: misc_help_browser(msg 0x262 "*.BM"). EAX = its.
uint32_t misc_show_help_(const WatcomArgs& a) {
    const uint32_t p = msg_(MENU_MSG_HELP_PATTERN, a.edx, a.ebx, a.ecx);
    return watcall(game::misc_help_browser_addr, p, a.edx, a.ebx, a.ecx);
}

// The two boxes' size: w = max(widths, 0x50) + 0x40; h = lines * height + 4 height + 0x40.
void box_size_(uint32_t l1, uint32_t l2, uint32_t edx, uint32_t ebx, uint32_t ecx, int32_t& w, int32_t& h) {
    w = 0;
    if (l1 != 0 && l2 != 0) {
        const int32_t w1 = (int32_t)text_width_(l1, edx, ebx, ecx);
        const int32_t w2 = (int32_t)text_width_(l2, (uint32_t)w1, ebx, ecx);
        int32_t m;
        if (w1 > w2) m = (int32_t)text_width_(l1, (uint32_t)w1, ebx, ecx);
        else m = (int32_t)text_width_(l2, (uint32_t)w1, ebx, ecx);
        w = m;
        h = (int32_t)((uint32_t)text_height_(0, 0, ebx, ecx) * 2);
    } else {
        if (l1 != 0) w = (int32_t)text_width_(l1, edx, ebx, ecx);
        if (l2 != 0) w = (int32_t)text_width_(l2, edx, ebx, ecx);
        h = (int32_t)text_height_(0, edx, ebx, ecx);
    }
    if (w < 0x50) w = 0x50;
    w = add_(w, 0x40);
    h = add_(h, (int32_t)(((uint32_t)text_height_(0, 0, ebx, ecx) << 2) + 0x40));
}

// The boxes' window and text: centred window (flags 0x14); -1 -> false. Frame; l1 / l2 centred from
// y = height + 0x20, step height + 2.
bool box_open_(uint32_t l1, uint32_t l2, uint32_t colour, uint32_t outline, int32_t w, int32_t h, int32_t& win) {
    const int32_t x = half_(sub_(graf_screen_w, w));
    const int32_t y = half_(sub_(graf_screen_h, h));
    win = (int32_t)window_create_(x, y, w, h, 0x100, 0x14);
    if (win == -1) return false;
    watcall(game::graf_window_fill_frame_addr, (uint32_t)win);
    int32_t ty = add_((int32_t)text_height_(0, 0, 0, 0), 0x20);
    const int32_t cx = half_(w);
    if (l1 != 0) print_centered_((uint32_t)win, l1, cx, ty, colour, outline);
    ty = add_(ty, add_((int32_t)text_height_(0, 0, 0, 0), 2));
    if (l2 != 0) print_centered_((uint32_t)win, l2, cx, ty, colour, outline);
    ty = add_(ty, add_((int32_t)text_height_(0, 0, 0, 0), 2));   // (dead)
    return true;
}
// a box button's y: h - 0x20 - height - 6 (the title message fetched before the height)
int32_t button_y_(int32_t h) {
    const int32_t th = (int32_t)text_height_(0, 0, 0, 0xffffffffu);
    return sub_(sub_(sub_(h, 0x20), th), 6);
}

// misc_message_box 0x414340 (l1, l2, colour, outline): the modal " Ok " box. Every real key clicks; ESC /
// Enter / Space close it. EAX = gnw_window_destroy's, or -1 (no window).
uint32_t misc_message_box_(const WatcomArgs& a) {
    const uint32_t l1 = a.eax, l2 = a.edx, colour = a.ebx, outline = a.ecx;
    int32_t w, h, win;
    box_size_(l1, l2, a.edx, a.ebx, a.ecx, w, h);
    if (!box_open_(l1, l2, colour, outline, w, h, win)) return 0xffffffffu;
    const uint32_t ok = msg_(MENU_MSG_OK);
    const int32_t by = button_y_(h);
    button_((uint32_t)win, sub_(half_(w), 0x20), by, 0x1b, ok);
    watcall(game::gnw_window_refresh_addr, (uint32_t)win);
    int32_t done = 0;
    do {
        const uint32_t key = watcall(game::menu_get_key_addr);
        if ((int32_t)key != -1 && (int32_t)key != -2) click_();
        if (key == 0x1b || key == 0x20 || key == 0x0d) done = 1;
    } while (done == 0);
    return watcall(game::gnw_window_destroy_addr, (uint32_t)win);
}

// misc_yes_no_box 0x41456c (l1, l2, colour, outline) -> 1 / 0: as the message box, buttons " Yes " (release
// 'Y') and " No " (release 'N'). Y y Space Enter -> 1; N n Q q ESC -> 0; others loop. No window -> 0.
uint32_t misc_yes_no_box_(const WatcomArgs& a) {
    const uint32_t l1 = a.eax, l2 = a.edx, colour = a.ebx, outline = a.ecx;
    int32_t w, h, win;
    box_size_(l1, l2, a.edx, a.ebx, a.ecx, w, h);
    if (!box_open_(l1, l2, colour, outline, w, h, win)) return 0;
    {
        const uint32_t yes = msg_(MENU_MSG_YES);
        const int32_t by = button_y_(h);
        button_((uint32_t)win, sub_(half_(w), 0x50), by, 0x59, yes);
    }
    {
        const uint32_t no = msg_(MENU_MSG_NO);
        const int32_t by = button_y_(h);
        button_((uint32_t)win, add_(half_(w), 0x16), by, 0x4e, no);
    }
    watcall(game::gnw_window_refresh_addr, (uint32_t)win);
    int32_t done = 0, result = 0;
    do {
        const uint32_t key = watcall(game::menu_get_key_addr);
        if ((int32_t)key != -1 && (int32_t)key != -2) click_();
        switch (key) {
        case 0x0d: case 0x20: case 0x59: case 0x79: done = 1; result = 1; break;
        case 0x1b: case 0x4e: case 0x51: case 0x6e: case 0x71: done = 1; result = 0; break;
        default: break;
        }
    } while (done == 0);
    watcall(game::gnw_window_destroy_addr, (uint32_t)win);
    return (uint32_t)result;
}

// misc_list_select 0x41485a (title, list, count, cb; x, y, colour) ret 0xc: mouse shown, GNW's list box, mouse
// hidden. EAX = the index or -1.
uint32_t misc_list_select_(const WatcomArgs& a) {
    watcall(game::gnw_mouse_show_addr, a.eax, a.edx, a.ebx, a.ecx);
    const uint32_t args[3] = {a.stack[0], a.stack[1], a.stack[2]};
    const uint32_t r = watcall_stack(game::gnw_win_list_select_addr, 3, args, a.eax, a.edx, a.ebx, a.ecx);
    watcall(game::gnw_mouse_hide_addr);
    return r;
}

// misc_load_glue_background 0x4148e5: "glue%u.plt" of rand() % max(value 0x10, 1) loaded into the
// background (graf_target_background, graf_load_to_target(misc_data_path), graf_target_window). EAX = the
// last's. (ECX into the loaders is sprintf's leftover in the original: passed as 0 here, nothing reads it.)
uint32_t misc_load_glue_background_() {
    int32_t n;
    if ((int32_t)value_(MENU_VAL_GLUE_COUNT) > 1) n = (int32_t)value_(MENU_VAL_GLUE_COUNT);
    else n = 1;
    const int32_t r = (int32_t)watcall(game::rand_addr);
    char name[0x64];
    {
        const uint32_t args[3] = {u(name), k_glue_fmt, (uint32_t)(r % n)};
        cdecl_call(game::sprintf_addr, 3, args);
    }
    watcall(game::graf_target_background_addr);
    const uint32_t path = watcall(game::misc_data_path_addr, u(name));
    watcall(game::graf_load_to_target_addr, path);
    return watcall(game::graf_target_window_addr);
}

// misc_draw_watermark 0x429f1a: first call atbash-decodes menu_watermark in place ('a'..'z' mirrored, then
// the new byte checked against 'A'..'Z'). Empty (retail) -> EAX 0; frame_no bit 6 clear -> EAX = the length;
// else printed at (0, 0x1e0 - height - 4), width 0x280. EAX = graf_print's.
uint32_t misc_draw_watermark_() {
    if (menu_watermark_decoded == 0) {
        menu_watermark_decoded = 1;
        for (uint8_t* p = (uint8_t*)menu_watermark; *p != 0; ++p) {
            if (*p >= 0x61 && *p <= 0x7a) *p = (uint8_t)(0x7a - *p + 0x61);
            if (*p >= 0x41 && *p <= 0x5a) *p = (uint8_t)(0x5a - *p + 0x41);
        }
    }
    const uint32_t len = watcall(game::strlen_addr, u(menu_watermark));
    if (len == 0) return len;
    if ((world_frame_no & 0x40) == 0) return len;
    const uint32_t outline = black_(), colour = white_();
    const int32_t y = sub_(sub_(0x1e0, (int32_t)text_height_(len, 0, 0, 0)), 4);
    return graf_print_((uint32_t)graf_main_window, u(menu_watermark), 0x280, 0, y, colour, outline);
}

// misc_draw_watermark_now 0x429ff1: world_frame_no = 0x40 (clobbers the arena counter); misc_draw_watermark.
uint32_t misc_draw_watermark_now_(const WatcomArgs& a) {
    world_frame_no = 0x40;
    return watcall(game::misc_draw_watermark_addr, a.eax, a.edx, a.ebx, a.ecx);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(queue_key) { return menu_queue_key_(a.eax); }
ADAPTER(flush_input) { return menu_flush_input_(a); }
ADAPTER(data_path) { return misc_data_path_(a.eax); }
ADAPTER(confirm_quit) { (void)a; return misc_confirm_quit_(); }
ADAPTER(progress_title) { return misc_progress_title_(a.eax); }
ADAPTER(progress) { return misc_progress_(a); }
ADAPTER(debug_init) { return misc_debug_init_(a.eax); }
ADAPTER(debug_reset) { (void)a; return misc_debug_reset_(); }
ADAPTER(draw_cursor) { return misc_draw_cursor_(a); }
ADAPTER(delay) { return misc_delay_(a); }
ADAPTER(draw_help_hint) { (void)a; return misc_draw_help_hint_(); }
ADAPTER(team_color) { return misc_team_color_(a.eax); }
ADAPTER(help_browser) { return misc_help_browser_(a); }
ADAPTER(show_help) { return misc_show_help_(a); }
ADAPTER(message_box) { return misc_message_box_(a); }
ADAPTER(yes_no_box) { return misc_yes_no_box_(a); }
ADAPTER(list_select) { return misc_list_select_(a); }
ADAPTER(load_glue_background) { (void)a; return misc_load_glue_background_(); }
ADAPTER(draw_watermark) { (void)a; return misc_draw_watermark_(); }
ADAPTER(draw_watermark_now) { return misc_draw_watermark_now_(a); }
ADAPTER(noop) { return a.eax; }   // sub esp 0x14, nothing else: EAX untouched

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_background_heap(const WatcomArgs& a, PortRegion* r, int max) {   // the background W*H, the heap
    if (max < 1) return 0;
    const int32_t n = graf_screen_w * graf_screen_h;
    r[0] = {(void*)graf_background, n > 0 ? (uint32_t)n : 0};
    return 1 + heap_footprint(a, r + 1, max - 1);
}

PORT_FN(menu_queue_key, queue_key_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(menu_flush_input, flush_input_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_data_path, data_path_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_confirm_quit, confirm_quit_in, 0, fp_heap, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_progress_title, progress_title_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_progress, progress_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_debug_init, debug_init_in, 0, fp_heap, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_debug_reset, debug_reset_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_draw_cursor, draw_cursor_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(misc_delay, delay_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_draw_help_hint, draw_help_hint_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_team_color, team_color_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_help_browser, help_browser_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_show_help, show_help_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_message_box, message_box_in, 0, fp_heap, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(misc_yes_no_box, yes_no_box_in, 0, fp_heap, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(misc_list_select, list_select_in, 0xc, fp_heap, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(misc_load_glue_background, load_glue_background_in, 0, fp_background_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_draw_watermark, draw_watermark_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_draw_watermark_now, draw_watermark_now_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_noop, noop_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
