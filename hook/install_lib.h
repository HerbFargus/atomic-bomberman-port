// install_lib.h -- shared description of BM95's hard-drive installer (install.c, stage 2.8): the text cursor helpers
// and install_main, so every transcription of these 11 functions uses the same names. Builds on graf_lib.h (the font
// procs) and menu_lib.h (the cfg globals that share these buffers).
//   install_printf 0x4175db (320, ends 0x41771b), install_set_cursor 0x41771b, install_cursor_home 0x417746,
//   install_set_home 0x41776f, install_set_color 0x41779a, install_set_window 0x4177bc, install_set_cursor_x 0x4177de,
//   install_set_cursor_y 0x417800, install_get_cursor_x 0x417822, install_get_cursor_y 0x417844, install_main 0x417866
//   (2495, ends 0x418225). No x87, no jump tables, no rand().
//
// DEAD CODE: nothing in the EXE calls install_main (and only install_main calls the rest).
//
// NOT A TEXT CONSOLE. Despite "install_printf", nothing here touches the Win32 console (no getch / putch / cprintf;
// WriteConsoleA / ReadConsoleInputA / Get/SetConsoleMode are never reached). The installer is a GNW window: text is
// drawn into the window's pixel buffer with gnw_window_draw_text through the current font's procs, input comes from
// menu_get_key (GNW buttons + keyboard), dialogs are GNW (gnw_win_get_str, gnw_win_yes_no, misc_text_viewer,
// misc_progress). The ONLY stdio is: printf to stdout (0x45ca6e: the title, "cfg.ini file missing", "Unable to open
// cfg file", "install done"), fflush(stdout), fopen/fclose/fprintf on cfg.ini, system() x 14 (DOS commands) and chdir.
//
// CODE STYLE: unoptimised Watcom (ebp frames, every local in memory, each function saves every register it doesn't
//   take an argument in). install_set_cursor / install_set_home take EAX, EDX and do NOT save EDX. install_printf is
//   __cdecl varargs (fmt at stack[0], args from stack[1]); its va_list is &stack[1] handed to vsprintf by address.
//
// THE TEXT CURSOR (install_printf):
//   vsprintf(text[0x100], fmt, &ap) (UNBOUNDED: > 255 chars overrun the original's stack frame); then walks text
//   collecting chars into line[0x100]: 0, '\n' and '\r' FLUSH the line; '\t' is stored as '>'; every other byte
//   (incl. 1..8, >= 0x0e, high bytes) is stored. Flush: strlen(line) != 0 -> w = [graf_text_width_proc](line);
//   [gnw_window_draw_text](install_win, line, w, install_cursor_x; install_cursor_y, install_color | 0x4000000);
//   install_cursor_x += [graf_text_width_proc](line) (measured TWICE); line emptied. Then '\n' -> install_cursor_y +=
//   [graf_text_height_proc](); install_cursor_x = install_home_x ('\r' and 0 do not move the cursor). Stops after the 0.
//   Reads install_screen_w then install_screen_h into a local that is overwritten at once (dead reads).
//   EAX at ret: the final flush leaves either strlen's 0 (empty line) or the address of the stack line -> VOID.
//
// install_main(cd_path) -- the step by step (stack: arg [ebp-0x20], buttons_made [ebp-4], redraw [ebp-8], key
//   [ebp-0xc], text_y [ebp-0x10], line_y [ebp-0x14], f [ebp-0x18], need_install [ebp-0x1c], r [ebp-0x24], perform
//   [ebp-0x28], p [ebp-0x2c], buf [ebp-0x90] (0x64), x [ebp-0x98], pic [ebp-0x94], w [ebp-0xa0], h [ebp-0x9c], tmp
//   [ebp-0x104] (0x64), saved [ebp-0x108], bx [ebp-0x10c], by [ebp-0x110]):
//   1. [strcpy](install_cd_path, cd_path) (UNBOUNDED into 0x64). install_src_path[0] == 0 -> strcpy(install_src_path,
//      install_cd_path) (install_src_path is never read here again).
//   2. [printf]("%s\n\n", install_title); [fflush](stdout).
//   3. f = [fopen]("cfg.ini", "rt"); f == 0 -> [printf]("cfg.ini file missing.  please reinstall from original
//      CD.\n"); [exit](1) (FATAL). Else [fclose](f).
//   4. f = fopen("cfg.ini", "ab") (a WRITE test: the CD is read-only). Opens -> fclose(f); [cfg_get_info](0, 0)
//      (loads cfg.ini; with key 0 it returns 0); [fflush](stdout); [misc_delay](1000); RETURN (EAX = misc_delay's).
//   5. Doesn't open (installing from CD): [sprintf](buf, "%s%s\\cfg.ini", install_drive, install_dir) (built and
//      never used); f = 0; `if (f)` {fclose; cfg_get_info(0, 0); -> step 4's tail} is DEAD (f is the constant 0).
//   6. [gnw_win_init](gnw_mode_640x480x8, gnw_dd_exit, 0) (result ignored); install_window = [gnw_window_create](0, 0,
//      640, 480, install_col_bg, 1); [install_set_window](it); [gnw_window_draw_border](it).
//   7. tmp = cd_path (strcpy); p = [strrchr](tmp, '\\') -> *p = 0; [strcat](tmp, "\\instpic.pcx"); pic =
//      [datafile_read](tmp, &w, &h) (NOT checked for 0; NEVER freed); x = (640 - w) / 2 (signed);
//      [gnw_buf_to_buf](pic, w, h, w, [gnw_window_get_buffer](win) + x * 641, 640) (cdecl) -- QUIRK: x * 641 puts the
//      picture x rows down AND x across (the horizontal margin used as the top margin too).
//   8. text_y = x * 2 + h; [gnw_text_font](0); [install_set_home](40, text_y); [install_cursor_home]();
//      [install_set_color](flow_col_white); [install_printf]("%s\n\n\n", install_title); text_y += 60;
//      install_printf("This program needs to install to a hard drive.") (no newline: flushed by the 0); text_y += 20;
//      perform = 0; redraw = 1; [gnw_mouse_show](); line_y = text_y.
//   9. THE LOOP, while perform == 0:
//      redraw -> cursor_home; [install_set_cursor_y](line_y); set_color(white); install_printf("Current install
//        directory: "); set_color(flow_col_7fea); clear the rest of the line: [gnw_buf_fill](buffer + cx + cy * ww,
//        ww - cx - 10, text_height(), ww; install_col_bg) (call order: get_width(win) -> ECX, [graf_text_height_proc]()
//        -> EBX, get_width -> EDX, install_get_cursor_x, gnw_window_get_buffer, install_get_cursor_x,
//        install_get_cursor_y, get_width); install_printf("%s%s\n\n", install_drive, install_dir);
//        buttons_made == 0 (once): bx = 40, by = install_get_cursor_y() + 16; buttons_made = 1; four
//        [gnw_button_create_text](win, x, y, -1; -1, -1, key, text, 0): (bx, by) " CHANGE DIRECTORY " 0x2711; (bx, by +
//        32) " PERFORM INSTALL " 0x2713; (bx + 200, by) " F1 - HELP " 0x2714; (bx + 200, by + 32) " ESC - QUIT " 0x2715.
//        redraw = 0; [gnw_window_refresh](win).
//      key = [menu_get_key]() (UNSIGNED compares):
//        0x2711 CHANGE: sprintf(buf, "%s%s", drive, dir); r = [gnw_win_get_str](buf, 40, "Enter new install
//          directory:", 50; line_y); r < 0 (cancel) -> nothing. Else p = [strchr](buf, ':') -> install_drive[0] =
//          buf[0] (ONE byte: install_drive[1] stays ':'), [strcpy](install_dir, p + 1); no ':' -> strcpy(install_dir,
//          buf). [misc_normalize_path](install_dir); install_dir[0] != '\\' -> strcpy(buf, dir); sprintf(install_dir,
//          "\\%s", buf). [strlen](dir) and dir[len - 1] == '\\' -> dir[strlen(dir) - 1] = 0 (only ONE trailing '\\'; "\\"
//          becomes ""). redraw = 1. (A cancelled edit does not redraw.)
//        0x2713 PERFORM or 0x0d Enter: perform = 1.
//        0x2714 HELP or 0x13b F1: sprintf(buf, "%c:\\readme.txt", install_cd_path[0]); misc_normalize_path(buf);
//          [misc_text_viewer](buf). (No redraw: the viewer's window goes away on its own.)
//        0x2715 QUIT or 0x1b Esc: [gnw_win_yes_no]("Are you sure you want to exit?", 100, 100, flow_col_white) == 1 ->
//          [exit](0x63) (FATAL). Else nothing.
//        anything else (incl. -1, mouse keys): nothing.
//   10. INSTALL (never returns): [misc_progress_title]("Installing..."); [misc_progress](0); then system() of, in
//      order (progress after): "md %s%s > nul" (drive, dir) [1]; "copy *.* %s%s\\*.* > nul" (drive, dir) [5];
//      "%s > nul" (drive: switches the DOS drive -- a no-op in the child shell) ; [chdir](install_dir) (the game
//      process's cwd; relative to the CURRENT drive); "md data > nul"; "md data\\res > nul"; "md data\\res\\csg >
//      nul"; "md data\\res\\sound > nul"; "md data\\res\\int > nul" [10]; "copy %c:\\data\\res\\*.* data\\res > nul"
//      (cd[0]) [20]; "copy %c:\\data\\res\\csg\\*.* data\\res\\csg > nul" [30]; "copy %c:\\data\\res\\sound\\mainmenu.rss
//      data\\res\\sound > nul" [45]; "... happy.rss ..." [60]; "... ambient3.rss ..." [70] [85]; "copy
//      %c:\\data\\res\\int\\*.* data\\res\\int > nul" [90]. Every command is sprintf'd into buf (0x64; the longest is
//      ~60 chars + dir: a long install_dir OVERRUNS buf). system() results are ignored.
//      f = fopen("cfg.ini", "wt") (in the new cwd) -> [fprintf](f, "cdhome=%c:\\\n", cd[0]); fprintf(f,
//      "hdhome=%s%s\\\n", drive, dir); fprintf(f, "sound=sb16,16,1\n"); fprintf(f, "fidgethold=0\n"); fclose(f).
//      Doesn't open -> printf("\nUnable to open cfg file for modification.\n"); exit(1) (FATAL).
//      misc_progress(95); misc_progress(100); [gnw_win_exit](); printf("install done... now running program.\n");
//      [exit](0) (FATAL). ("now running program" is a lie: exit ends the process.)
//
// GLOBALS (all .data/.bss, inside the shadow range)
//   0x45bcd8 install_drive  char[10] "c:" (initial)            0x45bce2 install_dir   char[100] "\\delirium" (initial)
//   0x45bd46 install_home_x int32 0                             0x45bd4a install_home_y int32 0
//   0x45bd4e install_screen_w int32 640 (read, dead)            0x45bd52 install_screen_h int32 480 (read, dead)
//   0x45bd56 install_title  const char* -> 0x459284 "Delirium, Copyright (C) 1997, Interplay Productions, Inc."
//   0x460bf0 install_win    int32 the GNW window text goes to   0x460bf4 install_color int32 (| 0x4000000 when drawn)
//   0x460bf8 install_cursor_x int32                             0x460bfc install_cursor_y int32
//   0x460c00 install_window int32 install_main's window id
//   0x460c0c install_src_path char[100] -- ITS FIRST BYTE is menu_cfg_bar_char (menu_lib.h)
//   0x460c70 install_cd_path  char[100] (argv-style exe path; [0] = CD drive letter) -- ITS FIRST BYTE is
//            menu_cfg_tilde_char (menu_lib.h): cfg_get_info replaces '~' / '|' in cfg.ini lines with these first
//            bytes. Since install_main is dead, both stay 0 in the shipped game and the replacement never runs.
//   Read: flow_col_white 0x49d38f, flow_col_7fea 0x49d37a, install_col_bg 0x497498 (= rgb555_to_index[0x2108], dark
//   grey; window fill and line clear), graf_text_height_proc 0x45c37c, graf_text_width_proc 0x45c380.
//
// CALLS, IN ORDER (all through their game addresses; the Watcom CRT ones stay original until the platform layer):
//   install_printf: [vsprintf], then per flush [strlen], [graf_text_width_proc], [gnw_window_draw_text],
//     [graf_text_width_proc], per '\n' [graf_text_height_proc].
//   install_main: strcpy, (strcpy), printf (cdecl), fflush, fopen, fclose | printf + exit, fopen, (fclose,
//     cfg_get_info, fflush, misc_delay, ret) | sprintf (cdecl), gnw_win_init, gnw_window_create, install_set_window,
//     gnw_window_draw_border, strcpy, strrchr, strcat, datafile_read, gnw_window_get_buffer, gnw_buf_to_buf (cdecl),
//     gnw_text_font, install_set_home, install_cursor_home, install_set_color, install_printf x2, gnw_mouse_show; loop:
//     [redraw block above], menu_get_key, [key actions above]; install: misc_progress_title, misc_progress, 14 x
//     {sprintf, system} with chdir after the 3rd, fopen, 4 x fprintf (cdecl), fclose | printf + exit, misc_progress
//     x2, gnw_win_exit, printf, exit.
//   CRT -> Win32 underneath: printf/fprintf/fflush -> WriteFile (stdout's handle from GetStdHandle at CRT init);
//     fopen -> CreateFileA, fclose -> CloseHandle; system -> spawnlp -> spawnve -> _dospawn: getenv("COMSPEC"),
//     CreateProcessA, WaitForSingleObject, GetExitCodeProcess; chdir -> SetCurrentDirectoryA; exit -> exit hooks
//     (incl. the game's misc deinit list, gnw_debug_exit, ...) then ExitProcess.
//
// SHADOW-ABILITY
//   The 10 helpers write only the globals above (install_printf also the window's pixel buffer in the heap through
//   gnw_window_draw_text, which is itself shadowed with a heap footprint): shadow-able. install_printf: PORT_CDECL |
//   PORT_VOID, footprint = the heap. install_main: PORT_NO_SHADOW (file I/O, stdout, system(), chdir, exit, modal
//   input loops).
//
// QUIRKS TO KEEP: the dead "ab" re-check (f = 0); x * 641 picture placement; pic never freed / unchecked; two width
//   measurements per flush; '\t' -> '>'; '\r' flushes without moving; install_drive gets one byte; one trailing '\\'
//   stripped; buttons created once; unbounded strcpy / sprintf into 0x64 buffers; system() results ignored; the
//   cfg.ini path sprintf'd and unused.
//
// FOR THE FUZZ AUTHOR
//   - No console is needed: a fake console (ReadConsoleInputA, WriteConsoleA, Get/SetConsoleMode) is never reached.
//     What IS needed: stdout as a writable handle (or a stub WriteFile), CreateFileA / CloseHandle for cfg.ini,
//     CreateProcessA / WaitForSingleObject / GetExitCodeProcess for system() (STUB THEM: real ones run cmd.exe "md"
//     / "copy" commands against the host's drives), SetCurrentDirectoryA (stub: changes the fuzzer's cwd), and
//     ExitProcess must be trapped (exit(0x63) / exit(1) / exit(0) end every path but one).
//   - The helpers: plant install_win = a live GNW window id (e.g. graf_main_window) and any cursor/colour; mutate
//     cursor x/y (negative / off-window: draw_text clips) and the fmt args. install_printf with fmt strings using
//     \n \r \t, empty strings, and lines > 255 chars (KEEP them < 256: longer overruns the stack in both). The font
//     procs (0x45c37c / 0x45c380) must be set (gnw_text_font was called at init -- true in any mid-game snapshot).
//   - install_main's only RETURNING path: cfg.ini exists in the cwd AND opens for "ab" (writable) -> cfg_get_info(0,
//     0), misc_delay(1000) (1 s, runs GNW tickers). Everything else ends in exit() or loops on GNW input:
//       cfg.ini missing -> exit(1). cfg.ini read-only (fopen "ab" fails) -> the installer screen: it re-inits GNW
//       (gnw_win_init on an initialised GNW) and loops on menu_get_key until Enter/PERFORM (-> 14 system() calls,
//       chdir, writes cfg.ini, exit(0)) or Esc + yes (exit(0x63)); CHANGE and F1 open modal GNW loops of their own
//       (gnw_win_get_str, misc_text_viewer) that also wait for input. Feed keys through menu_get_key's replay queue
//       (menu_queue_key) or the input layer: e.g. 0x2711 + a typed path + Enter, 0x13b + Esc, 0x1b + 'n', then 0x0d.
//       With no key the loop spins forever (menu_get_key returns -1).
//   - Paths that call system()/spawn: only the PERFORM path (step 10). Paths that exit: missing cfg.ini, quit + yes,
//     cfg write failure, the end of PERFORM.
#pragma once
#include <stdint.h>
#include "graf_lib.h"
#include "menu_lib.h"

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

// ---- key codes (menu_get_key) and the buttons ----
enum : uint32_t {
    INSTALL_KEY_CHANGE = 0x2711, INSTALL_KEY_PERFORM = 0x2713, INSTALL_KEY_HELP = 0x2714, INSTALL_KEY_QUIT = 0x2715,
    INSTALL_KEY_ENTER = 0x0d, INSTALL_KEY_ESC = 0x1b, INSTALL_KEY_F1 = 0x13b,
};

// ---- layout / limits ----
enum : int32_t {
    INSTALL_WIN_W = 640, INSTALL_WIN_H = 480, INSTALL_PIC_ROW = 641,      // x * 641: x rows down and x across
    INSTALL_TEXT_X = 40, INSTALL_TITLE_GAP = 60, INSTALL_LINE_GAP = 20,
    INSTALL_BUTTON_X = 40, INSTALL_BUTTON_DY = 16, INSTALL_BUTTON_COL2 = 200, INSTALL_BUTTON_ROW2 = 32,
    INSTALL_FILL_MARGIN = 10,                                             // line clear stops 10 px before the edge
    INSTALL_DIR_MAX = 40, INSTALL_GETSTR_X = 50,                          // gnw_win_get_str(buf, 40, title, 50; y)
    INSTALL_YESNO_X = 100, INSTALL_YESNO_Y = 100,
    INSTALL_BUF = 0x64, INSTALL_TEXT_BUF = 0x100,
    INSTALL_EXIT_QUIT = 0x63, INSTALL_DELAY_MS = 1000,
};
enum : uint32_t { INSTALL_DRAW_FLAG = 0x4000000 };                        // or'd into the colour for draw_text

// ---- string literals (addresses) ----
enum : uint32_t {
    INSTALL_S_TITLE_FMT = 0x4592fb,   // "%s\n\n"
    INSTALL_S_CFG = 0x4592be,         // "cfg.ini"
    INSTALL_S_RT = 0x4592cc,          // "rt"
    INSTALL_S_CFG_MISSING = 0x459300, // "cfg.ini file missing.  please reinstall from original CD.\n"
    INSTALL_S_AB = 0x45933b,          // "ab"
    INSTALL_S_CFG_PATH = 0x45933e,    // "%s%s\\cfg.ini"
    INSTALL_S_PIC = 0x45934b,         // "\\instpic.pcx"
    INSTALL_S_TITLE3 = 0x459358,      // "%s\n\n\n"
    INSTALL_S_NEEDS = 0x45935e,       // "This program needs to install to a hard drive."
    INSTALL_S_CURRENT = 0x45938d,     // "Current install directory: "
    INSTALL_S_DIR_LINE = 0x4593a9,    // "%s%s\n\n"
    INSTALL_S_B_CHANGE = 0x4593b0,    // " CHANGE DIRECTORY "
    INSTALL_S_B_PERFORM = 0x4593c3,   // " PERFORM INSTALL "
    INSTALL_S_B_HELP = 0x4593d5,      // " F1 - HELP "
    INSTALL_S_B_QUIT = 0x4593e1,      // " ESC - QUIT "
    INSTALL_S_DRIVE_DIR = 0x4593ee,   // "%s%s"
    INSTALL_S_ENTER_DIR = 0x4593f3,   // "Enter new install directory:"
    INSTALL_S_BSLASH = 0x459410,      // "\\%s"
    INSTALL_S_README = 0x459414,      // "%c:\\readme.txt"
    INSTALL_S_SURE = 0x459423,        // "Are you sure you want to exit?"
    INSTALL_S_INSTALLING = 0x459442,  // "Installing..."
    INSTALL_S_MD_HOME = 0x459450,     // "md %s%s > nul"
    INSTALL_S_COPY_ROOT = 0x45945e,   // "copy *.* %s%s\\*.* > nul"
    INSTALL_S_DRIVE_NUL = 0x459476,   // "%s > nul"
    INSTALL_S_MD_DATA = 0x45947f,     // "md data > nul"
    INSTALL_S_MD_RES = 0x45948d,      // "md data\\res > nul"
    INSTALL_S_MD_CSG = 0x45949f,      // "md data\\res\\csg > nul"
    INSTALL_S_MD_SOUND = 0x4594b5,    // "md data\\res\\sound > nul"
    INSTALL_S_MD_INT = 0x4594cd,      // "md data\\res\\int > nul"
    INSTALL_S_CP_RES = 0x4594e3,      // "copy %c:\\data\\res\\*.* data\\res > nul"
    INSTALL_S_CP_CSG = 0x459508,      // "copy %c:\\data\\res\\csg\\*.* data\\res\\csg > nul"
    INSTALL_S_CP_MAINMENU = 0x459535, // "copy %c:\\data\\res\\sound\\mainmenu.rss data\\res\\sound > nul"
    INSTALL_S_CP_HAPPY = 0x45956f,    // "copy %c:\\data\\res\\sound\\happy.rss data\\res\\sound > nul"
    INSTALL_S_CP_AMBIENT = 0x4595a6,  // "copy %c:\\data\\res\\sound\\ambient3.rss data\\res\\sound > nul"
    INSTALL_S_CP_INT = 0x4595e0,      // "copy %c:\\data\\res\\int\\*.* data\\res\\int > nul"
    INSTALL_S_WT = 0x45960d,          // "wt"
    INSTALL_S_CDHOME = 0x459610,      // "cdhome=%c:\\\n"
    INSTALL_S_HDHOME = 0x45961d,      // "hdhome=%s%s\\\n"
    INSTALL_S_SOUND = 0x45962b,       // "sound=sb16,16,1\n"
    INSTALL_S_FIDGET = 0x45963c,      // "fidgethold=0\n"
    INSTALL_S_CFG_FAIL = 0x45964a,    // "\nUnable to open cfg file for modification.\n"
    INSTALL_S_DONE = 0x459676,        // "install done... now running program.\n"
    INSTALL_STDOUT = 0x45ca6e,        // the CRT's stdout FILE
};

// ---- globals ----
#define install_drive             ((char*)0x45bcd8)          // [10] "c:"; CHANGE writes only [0]
#define install_dir               ((char*)0x45bce2)          // [100] "\\delirium"; no trailing '\\'
#define install_home_x            G(int32_t, 0x45bd46)       // install_cursor_home / '\n' return here
#define install_home_y            G(int32_t, 0x45bd4a)
#define install_screen_w          G(int32_t, 0x45bd4e)       // 640: read by install_printf, dead
#define install_screen_h          G(int32_t, 0x45bd52)       // 480: read by install_printf, dead
#define install_title             G(uint32_t, 0x45bd56)      // -> "Delirium, Copyright (C) 1997, Interplay ..."
#define install_win               G(int32_t, 0x460bf0)       // GNW window install_printf draws into
#define install_color             G(int32_t, 0x460bf4)       // text colour index (| INSTALL_DRAW_FLAG when drawn)
#define install_cursor_x          G(int32_t, 0x460bf8)
#define install_cursor_y          G(int32_t, 0x460bfc)
#define install_window            G(int32_t, 0x460c00)       // install_main's 640x480 window
#define install_src_path          ((char*)0x460c0c)          // [100]; [0] = menu_cfg_bar_char
#define install_cd_path           ((char*)0x460c70)          // [100] install_main's argument; [0] = CD drive letter
                                                             // = menu_cfg_tilde_char
#define install_col_bg            G(uint8_t, 0x497498)       // rgb555_to_index[0x2108] dark grey
