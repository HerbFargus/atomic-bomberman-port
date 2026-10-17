// bmport -- stage 2.8: install.c, the hard-drive installer (see install_lib.h). Dead code in the shipped game:
// nothing calls install_main. The text cursor helpers write only their globals; install_printf draws into the
// install window's buffer through gnw_window_draw_text; install_main is file I/O, system(), chdir, exit and modal
// GNW loops. Every CRT call (printf, sprintf, fopen, system, chdir, exit, ...) goes through the game's Watcom
// runtime at its original address.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "install_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
inline int32_t sub_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }

// varargs through the game's CRT (cdecl, the caller cleans)
uint32_t sprintf2_(uint32_t buf, uint32_t fmt) {
    const uint32_t args[2] = {buf, fmt};
    return cdecl_call(game::sprintf_addr, 2, args);
}
uint32_t sprintf3_(uint32_t buf, uint32_t fmt, uint32_t a0) {
    const uint32_t args[3] = {buf, fmt, a0};
    return cdecl_call(game::sprintf_addr, 3, args);
}
uint32_t sprintf4_(uint32_t buf, uint32_t fmt, uint32_t a0, uint32_t a1) {
    const uint32_t args[4] = {buf, fmt, a0, a1};
    return cdecl_call(game::sprintf_addr, 4, args);
}
uint32_t printf1_(uint32_t fmt) {
    const uint32_t args[1] = {fmt};
    return cdecl_call(game::printf_addr, 1, args);
}
uint32_t printf2_(uint32_t fmt, uint32_t a0) {
    const uint32_t args[2] = {fmt, a0};
    return cdecl_call(game::printf_addr, 2, args);
}
uint32_t fprintf2_(uint32_t f, uint32_t fmt) {
    const uint32_t args[2] = {f, fmt};
    return cdecl_call(game::fprintf_addr, 2, args);
}
uint32_t fprintf3_(uint32_t f, uint32_t fmt, uint32_t a0) {
    const uint32_t args[3] = {f, fmt, a0};
    return cdecl_call(game::fprintf_addr, 3, args);
}
uint32_t fprintf4_(uint32_t f, uint32_t fmt, uint32_t a0, uint32_t a1) {
    const uint32_t args[4] = {f, fmt, a0, a1};
    return cdecl_call(game::fprintf_addr, 4, args);
}
// install_printf through its address (cdecl varargs)
uint32_t iprintf1_(uint32_t fmt) {
    const uint32_t args[1] = {fmt};
    return cdecl_call(game::install_printf_addr, 1, args);
}
uint32_t iprintf2_(uint32_t fmt, uint32_t a0) {
    const uint32_t args[2] = {fmt, a0};
    return cdecl_call(game::install_printf_addr, 2, args);
}
uint32_t iprintf3_(uint32_t fmt, uint32_t a0, uint32_t a1) {
    const uint32_t args[3] = {fmt, a0, a1};
    return cdecl_call(game::install_printf_addr, 3, args);
}
// sprintf(buf, fmt, ...) then system(buf) -- the install steps
void run_(uint32_t buf, uint32_t fmt) {
    sprintf2_(buf, fmt);
    watcall(game::system_addr, buf);
}
void run_cd_(uint32_t buf, uint32_t fmt) {
    sprintf3_(buf, fmt, (uint8_t)install_cd_path[0]);
    watcall(game::system_addr, buf);
}

// install_printf 0x4175db (cdecl): vsprintf(text, fmt, &ap) into 0x100 bytes (unbounded, as the original), then
// the text walked into a line: 0 / '\n' / '\r' flush it (draw at the cursor, cursor x += its width, measured
// again); '\n' then moves down a font height and back to home x; '\t' is stored as '>'; every other byte is
// stored. EAX: strlen's 0 or a stack address -> VOID.
uint32_t install_printf_(const uint32_t* stack) {
    char text[INSTALL_TEXT_BUF];
    char line[INSTALL_TEXT_BUF];
    int32_t c = install_screen_w;   // two dead reads into the char local, as the original
    c = install_screen_h;
    uint32_t ap = u(stack + 1);
    watcall(game::vsprintf_addr, u(text), stack[0], u(&ap));
    line[0] = 0;
    char* q = line;
    const char* p = text;
    do {
        c = (uint8_t)*p++;
        if (c != 0 && c != '\n' && c != '\r') {
            if (c == '\t') c = '>';
            *q++ = (char)c;
            *q = 0;
            continue;   // c != 0
        }
        if (watcall(game::strlen_addr, u(line)) != 0) {
            const uint32_t w = watcall(graf_text_width_proc, u(line), 0, 0, (uint32_t)install_cursor_x);
            const uint32_t st[2] = {(uint32_t)install_cursor_y, (uint32_t)install_color | INSTALL_DRAW_FLAG};
            watcall_stack(game::gnw_window_draw_text_addr, 2, st, (uint32_t)install_win, u(line), w,
                          (uint32_t)install_cursor_x);
            install_cursor_x = add_(install_cursor_x,
                                    (int32_t)watcall(graf_text_width_proc, u(line), u(line), w,
                                                     (uint32_t)install_cursor_x));
            line[0] = 0;
            q = line;
        }
        if (c == '\n') {
            install_cursor_y = add_(install_cursor_y, (int32_t)watcall(graf_text_height_proc));
            install_cursor_x = install_home_x;
        }
    } while (c != 0);
    return 0;
}

// install_set_cursor 0x41771b: cursor = (x, y). EAX = y.
uint32_t install_set_cursor_(uint32_t x, uint32_t y) {
    install_cursor_x = (int32_t)x;
    install_cursor_y = (int32_t)y;
    return y;
}

// install_cursor_home 0x417746: cursor = home. EAX = home y.
uint32_t install_cursor_home_() {
    install_cursor_x = install_home_x;
    install_cursor_y = install_home_y;
    return (uint32_t)install_home_y;
}

// install_set_home 0x41776f: home = (x, y). EAX = y.
uint32_t install_set_home_(uint32_t x, uint32_t y) {
    install_home_x = (int32_t)x;
    install_home_y = (int32_t)y;
    return y;
}

// install_set_color / _window / _cursor_x / _cursor_y: one global = the argument; EAX = it.
uint32_t install_set_color_(uint32_t v) { install_color = (int32_t)v; return v; }
uint32_t install_set_window_(uint32_t v) { install_win = (int32_t)v; return v; }
uint32_t install_set_cursor_x_(uint32_t v) { install_cursor_x = (int32_t)v; return v; }
uint32_t install_set_cursor_y_(uint32_t v) { install_cursor_y = (int32_t)v; return v; }

// install_get_cursor_x / _y: EAX = the cursor coordinate.
uint32_t install_get_cursor_x_() { return (uint32_t)install_cursor_x; }
uint32_t install_get_cursor_y_() { return (uint32_t)install_cursor_y; }

// a text button on the install window (gnw_button_create_text(win, x, y, -1; -1, -1, key, text, 0))
void button_(int32_t x, int32_t y, uint32_t key, uint32_t text) {
    const uint32_t st[5] = {0xffffffff, 0xffffffff, key, text, 0};
    watcall_stack(game::gnw_button_create_text_addr, 5, st, (uint32_t)install_window, (uint32_t)x, (uint32_t)y,
                  0xffffffff);
}

// install_main 0x417866 (cd_path): see install_lib.h for the steps. Returns only when cfg.ini exists and is
// writable (EAX = misc_delay's); every other path ends in exit() (missing cfg.ini, quit, cfg write failure, or
// the end of the install).
uint32_t install_main_(uint32_t cd_path) {
    char buf[INSTALL_BUF];
    char tmp[INSTALL_BUF];
    int32_t w = 0, h = 0;   // written by datafile_read

    watcall(game::strcpy_addr, u(install_cd_path), cd_path);
    if (install_src_path[0] == 0) watcall(game::strcpy_addr, u(install_src_path), u(install_cd_path));
    printf2_(INSTALL_S_TITLE_FMT, install_title);
    watcall(game::fflush_addr, INSTALL_STDOUT);
    uint32_t f = watcall(game::fopen_addr, INSTALL_S_CFG, INSTALL_S_RT);
    if (!f) {
        printf1_(INSTALL_S_CFG_MISSING);
        watcall(game::exit_addr, 1);
    } else {
        watcall(game::fclose_addr, f);
    }
    f = watcall(game::fopen_addr, INSTALL_S_CFG, INSTALL_S_AB);
    int32_t need_install;
    if (f) {
        watcall(game::fclose_addr, f);
        need_install = 0;
    } else {
        need_install = 1;
    }
    if (!need_install) {
        watcall(game::cfg_get_info_addr, 0, 0);
    } else {
        sprintf4_(u(buf), INSTALL_S_CFG_PATH, u(install_drive), u(install_dir));   // built, never used
        f = 0;
        if (f) {   // DEAD in the original too (f is the constant 0)
            watcall(game::fclose_addr, f);
            watcall(game::cfg_get_info_addr, 0, 0);
        } else {
            // ---- the installer screen ----
            watcall(game::gnw_win_init_addr, game::gnw_mode_640x480x8_addr, game::gnw_dd_exit_addr, 0);
            {
                const uint32_t st[2] = {install_col_bg, 1};
                install_window = (int32_t)watcall_stack(game::gnw_window_create_addr, 2, st, 0, 0, INSTALL_WIN_W,
                                                        INSTALL_WIN_H);
            }
            watcall(game::install_set_window_addr, (uint32_t)install_window);
            watcall(game::gnw_window_draw_border_addr, (uint32_t)install_window);
            watcall(game::strcpy_addr, u(tmp), u(install_cd_path));
            const uint32_t sl = watcall(game::strrchr_addr, u(tmp), '\\');
            if (sl) *(char*)sl = 0;
            watcall(game::strcat_addr, u(tmp), INSTALL_S_PIC);
            const uint32_t pic = watcall(game::datafile_read_addr, u(tmp), u(&w), u(&h));   // unchecked, never freed
            const int32_t x = sub_(INSTALL_WIN_W, w) / 2;
            {
                const uint32_t fb = watcall(game::gnw_window_get_buffer_addr, (uint32_t)install_window);
                const uint32_t args[6] = {pic, (uint32_t)w, (uint32_t)h, (uint32_t)w,
                                          fb + (uint32_t)mul_(x, INSTALL_PIC_ROW), INSTALL_WIN_W};
                cdecl_call(game::gnw_buf_to_buf_addr, 6, args);
            }
            int32_t text_y = add_(add_(x, x), h);
            watcall(game::gnw_text_font_addr, 0);
            watcall(game::install_set_home_addr, INSTALL_TEXT_X, (uint32_t)text_y);
            watcall(game::install_cursor_home_addr);
            watcall(game::install_set_color_addr, flow_col_white);
            iprintf2_(INSTALL_S_TITLE3, install_title);
            text_y = add_(text_y, INSTALL_TITLE_GAP);
            iprintf1_(INSTALL_S_NEEDS);
            text_y = add_(text_y, INSTALL_LINE_GAP);
            int32_t perform = 0, redraw = 1, buttons_made = 0;
            watcall(game::gnw_mouse_show_addr);
            const int32_t line_y = text_y;
            while (!perform) {
                if (redraw) {
                    watcall(game::install_cursor_home_addr);
                    watcall(game::install_set_cursor_y_addr, (uint32_t)line_y);
                    watcall(game::install_set_color_addr, flow_col_white);
                    iprintf1_(INSTALL_S_CURRENT);
                    watcall(game::install_set_color_addr, flow_col_7fea);
                    // clear the rest of the line: buf_fill(buffer + cx + cy * ww, ww - cx - 10, text_height, ww; bg)
                    const uint32_t col = install_col_bg;
                    const uint32_t ww1 = watcall(game::gnw_window_get_width_addr, (uint32_t)install_window);
                    const uint32_t th = watcall(graf_text_height_proc, ww1, 0, 0, ww1);
                    const uint32_t ww2 = watcall(game::gnw_window_get_width_addr, (uint32_t)install_window);
                    const uint32_t cx1 = watcall(game::install_get_cursor_x_addr);
                    const int32_t fw = sub_(sub_((int32_t)ww2, (int32_t)cx1), INSTALL_FILL_MARGIN);
                    const uint32_t fb = watcall(game::gnw_window_get_buffer_addr, (uint32_t)install_window);
                    const uint32_t saved = fb + watcall(game::install_get_cursor_x_addr);
                    const uint32_t cy = watcall(game::install_get_cursor_y_addr);
                    const uint32_t ww3 = watcall(game::gnw_window_get_width_addr, (uint32_t)install_window);
                    const uint32_t st[1] = {col};
                    watcall_stack(game::gnw_buf_fill_addr, 1, st, ww3 * cy + saved, (uint32_t)fw, th, ww1);
                    iprintf3_(INSTALL_S_DIR_LINE, u(install_drive), u(install_dir));
                    if (!buttons_made) {
                        const int32_t bx = INSTALL_BUTTON_X;
                        const int32_t by = add_((int32_t)watcall(game::install_get_cursor_y_addr), INSTALL_BUTTON_DY);
                        buttons_made = 1;
                        button_(bx, by, INSTALL_KEY_CHANGE, INSTALL_S_B_CHANGE);
                        button_(bx, add_(by, INSTALL_BUTTON_ROW2), INSTALL_KEY_PERFORM, INSTALL_S_B_PERFORM);
                        button_(add_(bx, INSTALL_BUTTON_COL2), by, INSTALL_KEY_HELP, INSTALL_S_B_HELP);
                        button_(add_(bx, INSTALL_BUTTON_COL2), add_(by, INSTALL_BUTTON_ROW2), INSTALL_KEY_QUIT,
                                INSTALL_S_B_QUIT);
                    }
                    redraw = 0;
                    watcall(game::gnw_window_refresh_addr, (uint32_t)install_window);
                }
                const uint32_t key = watcall(game::menu_get_key_addr);
                if (key == INSTALL_KEY_CHANGE) {
                    sprintf4_(u(buf), INSTALL_S_DRIVE_DIR, u(install_drive), u(install_dir));
                    const uint32_t st[1] = {(uint32_t)line_y};
                    const int32_t r = (int32_t)watcall_stack(game::gnw_win_get_str_addr, 1, st, u(buf), INSTALL_DIR_MAX,
                                                             INSTALL_S_ENTER_DIR, INSTALL_GETSTR_X);
                    if (r >= 0) {
                        const uint32_t colon = watcall(game::strchr_addr, u(buf), ':');
                        if (colon) {
                            install_drive[0] = buf[0];   // one byte: [1] keeps its ':'
                            watcall(game::strcpy_addr, u(install_dir), colon + 1);
                        } else {
                            watcall(game::strcpy_addr, u(install_dir), u(buf));
                        }
                        watcall(game::misc_normalize_path_addr, u(install_dir));
                        if (install_dir[0] != '\\') {
                            watcall(game::strcpy_addr, u(buf), u(install_dir));
                            sprintf3_(u(install_dir), INSTALL_S_BSLASH, u(buf));
                        }
                        // dir[len - 1] (for "" that is install_drive[9]); one trailing '\\' stripped
                        const uint32_t n = watcall(game::strlen_addr, u(install_dir));
                        if (*(char*)(u(install_dir) - 1 + n) == '\\') {
                            const uint32_t n2 = watcall(game::strlen_addr, u(install_dir));
                            *(char*)(u(install_dir) - 1 + n2) = 0;
                        }
                        redraw = 1;
                    }
                } else if (key == INSTALL_KEY_PERFORM || key == INSTALL_KEY_ENTER) {
                    perform = 1;
                } else if (key == INSTALL_KEY_HELP || key == INSTALL_KEY_F1) {
                    sprintf3_(u(buf), INSTALL_S_README, (uint8_t)install_cd_path[0]);
                    watcall(game::misc_normalize_path_addr, u(buf));
                    watcall(game::misc_text_viewer_addr, u(buf));
                } else if (key == INSTALL_KEY_QUIT || key == INSTALL_KEY_ESC) {
                    const int32_t r = (int32_t)watcall(game::gnw_win_yes_no_addr, INSTALL_S_SURE, INSTALL_YESNO_X,
                                                       INSTALL_YESNO_Y, flow_col_white);
                    if (r == 1) watcall(game::exit_addr, INSTALL_EXIT_QUIT);
                }
            }
            // ---- the install (never returns) ----
            watcall(game::misc_progress_title_addr, INSTALL_S_INSTALLING);
            watcall(game::misc_progress_addr, 0);
            sprintf4_(u(buf), INSTALL_S_MD_HOME, u(install_drive), u(install_dir));
            watcall(game::system_addr, u(buf));
            watcall(game::misc_progress_addr, 1);
            sprintf4_(u(buf), INSTALL_S_COPY_ROOT, u(install_drive), u(install_dir));
            watcall(game::system_addr, u(buf));
            watcall(game::misc_progress_addr, 5);
            sprintf3_(u(buf), INSTALL_S_DRIVE_NUL, u(install_drive));
            watcall(game::system_addr, u(buf));
            watcall(game::chdir_addr, u(install_dir));
            run_(u(buf), INSTALL_S_MD_DATA);
            run_(u(buf), INSTALL_S_MD_RES);
            run_(u(buf), INSTALL_S_MD_CSG);
            run_(u(buf), INSTALL_S_MD_SOUND);
            run_(u(buf), INSTALL_S_MD_INT);
            watcall(game::misc_progress_addr, 10);
            run_cd_(u(buf), INSTALL_S_CP_RES);
            watcall(game::misc_progress_addr, 20);
            run_cd_(u(buf), INSTALL_S_CP_CSG);
            watcall(game::misc_progress_addr, 30);
            run_cd_(u(buf), INSTALL_S_CP_MAINMENU);
            watcall(game::misc_progress_addr, 45);
            run_cd_(u(buf), INSTALL_S_CP_HAPPY);
            watcall(game::misc_progress_addr, 60);
            run_cd_(u(buf), INSTALL_S_CP_AMBIENT);
            watcall(game::misc_progress_addr, 70);
            watcall(game::misc_progress_addr, 85);
            run_cd_(u(buf), INSTALL_S_CP_INT);
            watcall(game::misc_progress_addr, 90);
            f = watcall(game::fopen_addr, INSTALL_S_CFG, INSTALL_S_WT);
            if (f) {
                fprintf3_(f, INSTALL_S_CDHOME, (uint8_t)install_cd_path[0]);
                fprintf4_(f, INSTALL_S_HDHOME, u(install_drive), u(install_dir));
                fprintf2_(f, INSTALL_S_SOUND);
                fprintf2_(f, INSTALL_S_FIDGET);
                watcall(game::fclose_addr, f);
            } else {
                printf1_(INSTALL_S_CFG_FAIL);
                watcall(game::exit_addr, 1);
            }
            watcall(game::misc_progress_addr, 95);
            const uint32_t pr = watcall(game::misc_progress_addr, 100);
            watcall(game::gnw_win_exit_addr, pr);
            printf1_(INSTALL_S_DONE);
            watcall(game::exit_addr, 0);
            // (unreachable: the original's jmp to the fflush / delay tail)
        }
    }
    watcall(game::fflush_addr, INSTALL_STDOUT);
    return watcall(game::misc_delay_addr, INSTALL_DELAY_MS);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(printf_) { return install_printf_(a.stack); }
ADAPTER(set_cursor) { return install_set_cursor_(a.eax, a.edx); }
ADAPTER(cursor_home) { (void)a; return install_cursor_home_(); }
ADAPTER(set_home) { return install_set_home_(a.eax, a.edx); }
ADAPTER(set_color) { return install_set_color_(a.eax); }
ADAPTER(set_window) { return install_set_window_(a.eax); }
ADAPTER(set_cursor_x) { return install_set_cursor_x_(a.eax); }
ADAPTER(set_cursor_y) { return install_set_cursor_y_(a.eax); }
ADAPTER(get_cursor_x) { (void)a; return install_get_cursor_x_(); }
ADAPTER(get_cursor_y) { (void)a; return install_get_cursor_y_(); }
ADAPTER(main_) { return install_main_(a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// (the helpers write only their globals; install_printf draws into the window buffer in the heap; install_main is
// stdout, files, system(), chdir, exit and modal input: not shadowed)
PORT_FN(install_printf, printf__in, 0, fp_heap, PORT_CDECL | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(install_set_cursor, set_cursor_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(install_cursor_home, cursor_home_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(install_set_home, set_home_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(install_set_color, set_color_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(install_set_window, set_window_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(install_set_cursor_x, set_cursor_x_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(install_set_cursor_y, set_cursor_y_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(install_get_cursor_x, get_cursor_x_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(install_get_cursor_y, get_cursor_y_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(install_main, main__in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
