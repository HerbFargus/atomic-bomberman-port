// menu_lib.h -- shared description of BM95's menus, dialogs, option screens and the scheme editor (stage 2.6), so
// every transcription of these 55 functions uses the same names. Builds on flow_lib.h (which brings ai_lib.h,
// you_lib.h, bomb_lib.h, world_lib.h) and graf_lib.h.
//   2.6a input    menu_get_key 0x4102b7 (NOT TO BE REWRITTEN HERE, see below), menu_queue_key 0x410401,
//                 menu_flush_input 0x41043c (ends 0x410465)
//        paths    misc_data_path 0x411d17 (ends 0x412135)
//        misc.c   misc_confirm_quit 0x412987 (ends 0x4129fb); misc_progress_title 0x412e0c, misc_progress 0x412e33,
//                 misc_text_viewer 0x41302d (2.7 KB, ends 0x413aed); misc_debug_init 0x413b1c, misc_debug_reset
//                 0x413bb0, misc_draw_cursor 0x413bd6, misc_delay 0x413cb0 (ends 0x413d01); misc_show_info 0x413d45
//                 (x87 -> NASM), misc_draw_help_hint 0x413fb9 (ends 0x41400f); misc_team_color 0x4141f8,
//                 misc_help_browser 0x414235, misc_show_help 0x41431c, misc_message_box 0x414340, misc_yes_no_box
//                 0x41456c, misc_list_select 0x41485a (ends 0x4148ac); misc_load_glue_background 0x4148e5 (ends
//                 0x41495a); misc_draw_watermark 0x429f1a, misc_draw_watermark_now 0x429ff1 (ends 0x42a015);
//                 misc_noop 0x42be0b (ends 0x42be22)
//   2.6b options  options_draw_field_preview 0x406aa3, options_match_setup 0x406dde (1.8 KB), options_edit_node_name
//                 0x4074dc, options_show_info 0x407542, options_choose_scheme 0x407582, options_cycle_playtime
//                 0x4076fe, options_playtime_text 0x4078fe (ends 0x40798b); options_wait_key 0x407ad9,
//                 options_keyboard_config 0x407b9d (ends 0x407f4f); options_toggle_memory 0x407fee, options_menu
//                 0x4080dc (3.9 KB, ends 0x40902a); game_settings_save 0x40ff57, game_settings_restore 0x40ffbc
//                 (ends 0x410021); cfg_get_info 0x41739c (ends 0x4175c6)
//   2.6c menus    menu_player_setup 0x410f81 (3.4 KB, ends 0x411cf8); menu_show_splash 0x42a088 (ends 0x42a16f);
//                 intro_play 0x42b060 (ends 0x42b0ce); menu_main 0x42b9ce (ends 0x42be0b); game_main 0x42be22 (ends
//                 0x42be5c)
//   2.6d editor   editor_shutdown 0x4021a8, editor_init 0x4021bd, editor_enter 0x4021dc, editor_leave 0x4021f1,
//                 editor_tile_frame 0x402206, editor_draw_grid 0x4022a1, editor_draw_title 0x40234e,
//                 editor_edit_powerup 0x4023a2, editor_powerup_screen 0x402595, editor_edit_scheme 0x4028d2 (2.2 KB),
//                 editor_menu 0x403184, editor_run 0x40330e (ends 0x40334e)
//   NOT HERE (2.7 network, call through): menu_net_server 0x42b0ce, menu_net_client 0x42b47d, options_modem_setup
//     0x40798b, options_choose_protocol 0x407f4f, scheme_net_sync, menu_request_player_resend 0x411cf8,
//     misc_net_start_delay 0x4148ac, net1_*. Called from: menu_main (net server / client), options_menu (modem,
//     protocol), menu_player_setup (scheme_net_sync, misc_net_start_delay, net1_*), options_match_setup
//     (misc_net_start_delay, net1_*), misc_show_info (net1_get_my_node / _game_id / _service). NOT HERE (2.8):
//     install_*, formstring (none called from this module).
//
// x87: ONLY misc_show_info -- fild [0x464950] 0x413ece, fild [0x46495c] 0x413ed4, fdivp 0x413eda, fstp dword
//   [ebp-0x7c] 0x413edc, fld dword 0x413edf, fstp qword [esp] 0x413ee5 (range 0x413ece..0x413ee8; the integer store
//   of 0 = 0.0f at 0x413ebe feeds it). misc_show_info goes to the NASM path WHOLE. No other f* mnemonic in any range
//   (the `fimul` disrange shows at 0x408a9f is jump-table data).
// INLINE JUMP TABLES (data inside the code: disrange mis-decodes them; disassemble from the first real target):
//   0x42bd86 menu_main, 7 entries, index sel (`cmp [ebp-0x18], 6; ja` at 0x42bda2; data 0x42bd83..0x42bda2).
//   0x411341 menu_player_setup, 4 entries, index control type - 1 (`cmp ..., 3; ja 0x411399` at 0x411380; data
//     0x411340..0x411351).
//   0x408a6b options_menu Enter / Space / Right, 19 entries, index sel (`cmp [ebp-0xc], 0x12; ja` at 0x408ab7).
//   0x408d33 options_menu Left, 19 entries, index sel (`cmp [ebp-0xc], 0x12; ja` at 0x408d7f).
//   0x402cb0 / 0x402ce2 editor_edit_scheme: a Watcom SCAN TABLE -- k = key - 2; k > 0x139 (unsigned) -> default;
//     else `repne scasw` over 25 words at 0x402cb0 (ECX = 0x1a) then `jmp cs:[ecx*4 + 0x402ce2]` (26 dwords; word i
//     matched -> ECX = 25 - i; no match -> ECX 0 -> the default 0x40311b). Data 0x402cad..0x402d4a.
//   Every other switch is a compare chain.
// INDIRECT CALLS: only the current font's procs (graf_lib.h): [0x45c378] graf_text_to_buf_proc (eax dst, edx str,
//   ebx width, ecx pitch; 1 stack arg colour, callee pops), [0x45c37c] graf_text_height_proc (), [0x45c380]
//   graf_text_width_proc (str). Used by misc_progress, misc_text_viewer, misc_message_box, misc_yes_no_box,
//   misc_draw_watermark, menu_player_setup (0x41155d), editor_powerup_screen (0x402625), editor_edit_scheme
//   (0x402aaf). They are watcall and keep EBX/ECX/EDX: several callers load arguments BEFORE calling them.
// FUNCTION POINTERS: editor_init registers editor_shutdown (0x4021a8) with misc_register_deinit (exit list, no
//   args). misc_debug_init hands gnw_win_debug (0x42f7cc) to gnw_debug_register_func. GNW buttons here have NO
//   callbacks: every button only posts a key code (returned by gnw_get_input / menu_get_key). No tickers.
//
// menu_get_key 0x4102b7 -- NOT TO BE REWRITTEN HERE: hook/input.cpp:337 already hooks it (PORT_FN, NO_SHADOW) on
//   purpose WITHOUT the joystick part (the pads reach every screen as injected keyboard keys instead). Documented so
//   callers know what they call. ORIGINAL: (no args; saves ebx..ebp; locals [ebp-0x24..-4])
//   menu_key_count > 0 (signed) -> k = menu_key_queue[0]; for i < 9: queue[i] = queue[i + 1]; --count; EAX = k (no
//     joy_poll on this path).
//   else [joy_poll](); for j < 10: [joy_is_connected](j) -> [joy_get](j, &x, &y, &b); [joy_get_prev](j, &px, &py, &pb)
//     (EDX x, EBX y, ECX buttons); first edge wins (signed): x <= 30 && px > 30 -> 0x14b; x >= 70 && px < 70 ->
//     0x14d; y <= 30 && py > 30 -> 0x148; y >= 70 && py < 70 -> 0x150; (b & 1) && !(pb & 1) -> 0x0d.
//   no edge -> EAX = [gnw_get_input]() (one GNW pass: runs the tickers -- arena_frame if not paused).
//   Key codes: -1 none, -2 (mouse) nothing, ASCII, 0x100 + scancode (0x148 up, 0x150 down, 0x14b left, 0x14d right,
//   0x149 PgUp, 0x151 PgDn, 0x13b F1, 0x111 Alt-W, 0x118 Alt-O, 0x11e Alt-A, 0x120 Alt-D, 0x173 / 0x174 Ctrl-Left /
//   Ctrl-Right), button codes, and the net keys queued by menu_queue_key (0x385 / 0x386 / 0x387 / 0x388 / 0x1b).
//
// WHAT IT IS -- THE MENU FLOW
//  game_main: game_init_timing; intro_play (logos, title); menu_main (NEVER RETURNS: quitting is misc_confirm_quit ->
//  misc_fatal_exit(0)); gnw_win_exit (dead).
//  menu_main: a 7-item list (sel 0..6: start, net server, net client, options, credits, help, quit), a bomb sequence
//  as the cursor, "V1.0". Hidden: Ctrl-E (0x05) 6 times in a row -> editor_run; Alt-A or value 0x5c (30) s without a
//  key -> the ATTRACT DEMO (you_demo_mode = 1, then start: menu_player_setup sets 3..10 AI players and a random
//  field, the match runs, menu_main restores controls / levelno / team play on its next pass); Alt-O -> options;
//  ESC / Ctrl-Q -> quit; F1 -> help; Alt-D -> misc_show_info.
//  START (sel 0) -> misc_load_valuelst; arena_play (flow_lib.h) -> menu_player_setup (roulette, the controls screen;
//  'C' / 'c' 5 times (offline) -> campaign_choose; Enter -> options_match_setup (field + points to win) -> the match.
//  OPTIONS (sel 3) -> options_menu: 18 lines (team play, random start, node name, conveyor speed, stomped bombs,
//  win by kills, gold man, enclosement depth, scheme file, play time, assign keyboards, diseases destroyable, lost
//  net revert AI, disable music, modem (2.7), keyboard config, protocol (2.7), small memory (EXITS the game)).
//  Settings live in the option globals that options.ini holds (hook/rw_options_ini.cpp: options_save_ini is an exit
//  handler -- nothing here writes the file). game_settings_save / _restore copy 8 of them to / from a static block
//  (the net menus, 2.7, keep the local settings across a net game).
//  THE EDITOR (editor_run): editor_menu ('1' edit existing, '2' new) -> editor_edit_scheme: MOUSE driven (no cursor
//  keys): a brush frame at the mouse, left button paints the cell, right button moves the current player's start;
//  keys pick tile / player / team / density / name / power-ups (editor_powerup_screen) / fill / reset / quit (save
//  prompt -> scheme_save). Everything edits the LIVE scheme (rw_scheme.cpp globals); no undo.
//
// THE DIALOG PATTERN (misc_message_box, misc_yes_no_box; misc_show_info, misc_text_viewer, misc_progress variants)
//  - NO arena pause, NO mouse show / hide, NO screen save, NO menu_flush_input inside the boxes: callers do what
//    they need (match_server_bailed pauses + shows the mouse; misc_list_select is the one wrapper that shows / hides
//    the mouse; misc_show_info pauses AND unpauses itself). gnw_window_destroy repaints what was underneath.
//  - [gnw_window_create](x, y, w, h; colour 0x100 (texture), flags) CALLS rand() TWICE (the window's texture
//    offsets, hook/rw_gnw_win.cpp) -> every box / viewer / progress window costs 2 rands. Flags 0x14 modal boxes,
//    4 the rest.
//  - Size from the font procs: width = max(text widths, 0x50) + 0x40; height = lines * h + 4h + 0x40; centred on
//    graf_screen_w / _h (signed halves (v - (v >> 31)) >> 1). [graf_window_fill_frame](win); lines with
//    [graf_print_centered_v](win, s, w / 2, y; colour, outline) from y = h + 0x20, step h + 2.
//  - Buttons: [gnw_button_create_text](win, x, y, ECX enter -1; exit -1, press, release, title, flags 0) (ret 0x14):
//    the key code (press or release) comes back through gnw_get_input like a key.
//  - Wait: loop { key = menu_get_key(); key != -1 && != -2 -> [tunes_play](0x14) (click on EVERY key, closing or
//    not) } -> NO_SHADOW. They don't call net1_service (misc_show_info does).
//  - misc_message_box / misc_yes_no_box / misc_list_select save only ESI, EDI, EBP (EBX, ECX, EDX clobbered);
//    misc_data_path saves EVERY register but EAX (callers pass EDX / EBX / ECX through it); menu_show_splash does
//    NOT keep EDX; the rest save all but EAX.
//  - misc_message_box(line1, line2, colour, outline): EBX = text colour, ECX = outline colour. The messages a caller
//    passes are fetched EDX first (line 2's misc_get_message runs before line 1's). Usual colours: red / 0x7fea,
//    0x7d4a / 0x7fea, white / black.
//
// ---- 2.6a: input ----
// menu_queue_key(k) -> menu_key_count < 10 (signed) -> menu_key_queue[count++] = k (else DROPPED). EAX = k. Saves
//   all. Caller: net1_on_menu_key 0x40d4ba (2.7: the host's keys replayed on a client). Flags 0.
// menu_flush_input() -> [gnw_flush_input_buffer](); [gnw_kb_clear](); menu_key_count = 0. PORT_VOID (EAX = the void
//   gnw_kb_clear's leftover). Reads no argument (game_api.h's eax is unused). gnw_kb_clear is NO_SHADOW in its
//   rewrite -> NO_SHADOW | PORT_VOID.
//
// ---- 2.6a: paths ----
// misc_data_path(name) -- FILE NAME -> DATA PATH (stack: copy [ebp-0x7c] 0x64, ext [ebp-0x18] 9 (strncpy, may be
//   unterminated: harmless, a >= 9-char ext never equals a 3-char one), p [ebp-8], name [ebp-0xc], f [ebp-0x80]).
//   SAVES EBX, ECX, EDX, ESI, EDI, EBP: callers rely on it (campaign_choose EDX = &count into misc_list_files;
//   options_choose_scheme the same; misc_text_viewer / options_draw_field_preview EDX = &w, EBX = &h into
//   graf_load_picture).
//   p = [strrchr](name, '\\'); p -> name = p (KEEPS the backslash). [gnw_debug_print]("NM: '%s' --> ", name).
//   ++menu_path_slot; slot >= 5 (signed) -> 0 (BEFORE use: the first result lands in slot 1); out = menu_path_buf +
//   slot * 0x80 (re-read every use). [strcpy](copy, name) (unchecked); [misc_strlwr](copy); p = [strchr](copy, '.')
//   (FIRST dot). p == 0 -> strcpy(out, copy). Else *p = 0; [strncpy](ext, p + 1, 9); [strcmp] chain in this order:
//     "plt", "but" -> sprintf(out, "%s/%s/%s.pcx", hdhome, "data/res", copy)   (.plt asks for a .pcx)
//     "ani" -> ("%s/%s/%s.ani", hdhome, "data/ani")   "ali" -> ("%s/%s/%s.ali", hdhome, "data/ani")
//     "snd" -> ("%s/%s/%s.rss", hdhome, "data/sound"); f = [fopen](out, "rb"); f ? [fclose](f) : sprintf(out, ...,
//              cdhome, "data/sound", copy) (.rss)
//     "hds" -> hdhome .rss   "cds" -> cdhome .rss   "res" -> hdhome "data/res" .res   "cam" -> hdhome "data/res" .cam
//     "sch" -> hdhome "data/schemes" .sch
//     none  -> strcpy(out, copy) (QUIRK: the extension is LOST).
//   (sprintf is cdecl, unchecked: a long home spills into the next slot; from slot 4 onto menu_path_slot.)
//   [misc_normalize_path](out); gnw_debug_print("'%s'\n", out). EAX = out. No rand, no sound. File I/O: the "snd"
//   probe. gnw_debug_print is NO_SHADOW in its rewrite -> NO_SHADOW.
//
// ---- 2.6a: misc.c helpers ----
// misc_confirm_quit() -- (no args) [gnw_mouse_show](); a = [misc_yes_no_box](msg 10, 0, red, 0x7fea) (EDX/EBX/ECX
//   loaded before misc_get_message); [gnw_mouse_hide](). a == 1 -> [tunes_stop_music](); ![misc_get_kwd]() ->
//   [tunes_play_stream_random](0xa28), [delay](4000) (CRT Sleep); [misc_fatal_exit](0) (DOES NOT RETURN). Else EAX =
//   gnw_mouse_hide's (void leftover). MODAL. Caller: menu_main (quit).
// misc_progress_title(s) -> [strcpy](menu_progress_title, s). EAX = 0x45bc5c. UNCHECKED: 100+ chars overwrite
//   menu_progress_win. Flags 0.
// misc_progress(pct) -- the progress box (stack: pct [ebp-0xc], h [ebp-4], half [ebp-8], num [ebp-0x18] 12, tw
//   [ebp-0x24], x [ebp-0x28], tw2 [ebp-0x1c], x2 [ebp-0x20]). NON-modal.
//   h = text_height(); half = h / 2 (signed). menu_progress_win == -1 -> win = [gnw_window_create](0x96, 0xc8, 0x168,
//   h * 8; 0x100, 4) (2 rands); still -1 -> return (EAX -1). pct clamped 0..100 (signed). [graf_window_fill_frame];
//   tw = text_width(title); [graf_print](win, title, tw, (0x168 - tw) / 2; h + half, white, black);
//   [gnw_window_draw_rect](win, 0x1e, 5h + half, 0x14b; 6h + half, white); [sprintf](num, "%d%%", pct); tw2 =
//   text_width(num); graf_print(win, num, tw2, (0x168 - tw2) / 2; 3h + half, 0x7fea, black);
//   [gnw_window_fill](win, 0x1f, 5h + half + 1, pct * 3; h - 1, grey 0x5294); gnw_window_fill(win, pct * 3 + 0x1f,
//   5h + half + 1, (100 - pct) * 3; h - 1, black); [gnw_window_refresh](win); pct >= 100 -> [gnw_window_destroy](win),
//   win = -1. EAX = refresh's / destroy's (void leftovers). Heap (window). (A call with no window creates, draws and
//   at 100 destroys in one go.)
// misc_text_viewer(fname) -- MODAL TEXT VIEWER with <IMG name> pictures (help files, credits.bm, low/highmem.bm).
//   sub esp 0x400 -- see menu_viewer_frame offsets below (the frame layout matters for the overflow paths).
//   A. win = [gnw_window_create](0x14, 0x14, 0x258, 0x1b8; 0x100, 4) (2 rands); -1 -> return (EAX -1).
//   B. img_cap = 100; img_count = 0; imgs = img_cur = [mem_calloc](0x20, 100, "misc.c", 0x2b9). f = [fopen](fname,
//      "rt"). f == 0 -> lines = mem_calloc(4, 2, .., 0x30a); lines[0] = [mem_strdup]("unable to open file:", ..,
//      0x30b); lines[1] = mem_strdup(fname, .., 0x30c); count = 2.
//      f: for pass = 1..2: [rewind](f); n = 0; do { buf[0] = 0; [fgets](buf, 0xff, f); buf[0] -> { p = [strchr](buf,
//      '\n') -> *p = 0; pass == 2 -> PROCESS; ++n } } while !(f->flags (+0xc) & 0x10 EOF) (an error without EOF loops
//      forever); pass 1 -> count = n; lines = mem_calloc(4, count, .., 0x304). [fclose](f).
//      PROCESS: !buf[0] -> [strcat](buf, " "); col = 0; [memset](out, 0, 0x100); while *p && col < 0xff: '\t' ->
//      do { *o++ = ' '; ++col } while (col & 3); else *o++ = *p; ++p; ++col (QUIRK: a tab costs one extra column;
//      a 253-char line + tab leaves out unterminated). lines[n] = mem_strdup(out, .., 0x2e2).
//      q = [strstr](out, "<IMG"); while q: q += 4; p = strchr(q, '>') -> *p++ = 0; [strncpy](img_cur->name, q,
//      0x13); [sprintf](tmp, "%s.plt", q) (tmp 0x64: a > 95-char tag overflows); img_cur->pic =
//      [graf_load_picture]([misc_data_path](tmp), EDX &img_cur->w, EBX &img_cur->h) (ECX = sprintf's leftover,
//      through); pic -> ++img_cur; ++img_count >= 100 -> [clue]("numimgs >= maximgs"), [misc_fatal_exit](10)
//      (FATAL); q = p.
//   C. fb = [gnw_window_get_buffer](win); text_w = 0x214; visible = 0x158 / text_height() (signed idiv; 0 faults).
//      Buttons gnw_button_create_text(win, x, 0x184, -1; -1, PRESS code, -1, label, 0): x 0x1e "\x18" 0x148, x 0x3c
//      "\x19" 0x150, x 0x78 "Page \x18" 0x149, x 0xbe "Page \x19" 0x151, x 0x204 "Done" 0x1b.
//      top = 0; redraw = 1; done = 0; was_hidden = [gnw_mouse_hidden](); was_hidden -> [gnw_mouse_show]().
//   D. LOOP { redraw -> DRAW; key = [menu_get_key](); UNSIGNED: 0x0d / 0x1b -> done; 0x149 / 0x14b -> top -=
//      visible - 1, < 0 -> 0, ++redraw; 0x151 / 0x14d -> top += visible - 1, CLAMP, ++redraw; 0x148 -> top != 0 ->
//      --top, ++redraw; 0x150 -> ++top, CLAMP, ++redraw } while !done.  CLAMP: top > count - visible -> count -
//      visible; then < 0 -> 0. No click sound, no net, no timeout.
//      DRAW: graf_window_fill_frame(win); rows = min(count - top, visible); for r = -16; r < rows + 16: idx = top + r
//      outside [0, count) -> skip; [strcpy](line, lines[idx]); tag = strstr(line, "<IMG");
//        no tag: 0 <= r < rows -> text_to_buf(fb + 0x22 + (r * h + 0x22) * ww, lines[idx], 0x214, ww; white) (ww =
//          [gnw_window_get_width] (ECX first), h = text_height() with EDX/EBX/ECX already loaded, get_width again).
//        tag: x = 0x22; w = 0x214; do { tag -> { *tag = 0; tag += 4; p = strchr(tag, '>') -> *p++ = 0 } else p = 0;
//          y = text_height() * r + 0x22; 0 <= r < rows -> text_to_buf(fb + x + y * ww, line, w, ww; white);
//          x += text_width(line); w -= text_width(line); tag -> first i < img_count with [strcmp](imgs[i].name, tag)
//          == 0 -> IMAGE; p -> { strcpy(line, p); tag = strstr(line, "<IMG") } else tag = 0 } while p.
//        IMAGE: src = pic; dy = y - (img.h - text_height()) / 2 (EDX = &img held across); cw = img.w; ch = img.h;
//          dy + ch < 0x22 or [gnw_window_get_height](win) - 0x3e < dy -> skip (no advance); dy < 0x22 -> cut = 0x22 -
//          dy, src += cut * img.w, ch -= cut, dy = 0x22; cw > w -> cw = w; dy + ch > win_h - 0x3e -> ch = win_h -
//          0x3e - dy (2 get_height calls); [gnw_trans_buf_to_buf](src, cw, ch, img.w, fb + x + dy * ww, ww) (cdecl);
//          x += img.w; w -= img.w.
//      [gnw_window_refresh](win); redraw = 0.
//   E. was_hidden -> [gnw_mouse_hide](); for i < count [mem_free](lines[i], .., 0x3bd); mem_free(lines, .., 0x3bf);
//      [gnw_window_destroy](win); imgs -> for i < img_count: pic -> mem_free(pic, .., 0x3c7), pic = 0; mem_free(imgs,
//      .., 0x3cb). EAX = the last mem_free's / destroy's (void leftovers) or -1. ECX into mem_free: passed through.
//   Heap: lines, imgs, pictures, window. rand: 2. Callers: menu_main ("credits.bm"), misc_help_browser,
//   options_first_run (lowmem.bm / highmem.bm), install_main (2.8).
// misc_debug_init() -- menu_debug_armed == 0 -> return (EAX = ENTRY EAX). armed = 0; m = [atoi](menu_debug_setting);
//   UNSIGNED: 1 -> [gnw_debug_register_mono](); 2 -> [gnw_debug_register_func](0x42f7cc gnw_win_debug); 3 ->
//   menu_debug_pending = 1, [gnw_debug_register_log](menu_debug_setting + 1, "wt"); else -> menu_debug_pending = 1,
//   gnw_debug_register_func(0). EAX = the callee's leftover. NO_SHADOW. Callers: game_init_timing, AND
//   misc_register_deinit (first thing, every registration: debug output that Ctrl-D turned off comes back at the
//   next registration).
// misc_debug_reset() -> menu_debug_armed = 1; [gnw_debug_register_func](0). EAX = its. NO_SHADOW. Caller: arena_play
//   (Ctrl-D).
// misc_draw_cursor(x, y) -- the blinking cursor (stack: seq [ebp-8], t [ebp-0x14], n [ebp-0x18])
//   seq = [ani_find_sequence]("cursor1"); [time](&t) (WALL CLOCK); t >= menu_cursor_next (UNSIGNED) ->
//   menu_cursor_frame = 1; n = value_get(0x2b3) > 1 ? value_get(0x2b3) (2nd call) : 1; next = t + [rand]() % n +
//   value_get(0x2b2) (value_get AFTER rand). Else frame != 0 -> ++frame; [ani_sequence_state_count_by_name]("cursor1")
//   <= frame (signed) -> frame = 0. [graf_queue_frame](x, y, [ani_seqno_to_frameno](seq, frame)) (ECX = entry ECX).
//   EAX = graf_queue_frame's. rand: 0 or 1 per call -- every pass of every screen that draws a cursor. Callers:
//   menu_player_setup, options_match_setup, options_menu, menu_net_client.
// misc_delay(ms) -> for (i = 0; ms / 100 > i; ++i) (signed idiv, re-done each pass) { [delay](100) (CRT Sleep, WALL
//   CLOCK); [gnw_run_tickers]() (process_bk: arena_frame if not paused; also reads one key INTO GNW's buffer) }.
//   ms < 100 -> no wait. EAX = ms / 100. NO_SHADOW (tickers).
// misc_show_info() -- x87, NASM PATH. Alt-D window: arena_set_paused(1); win = gnw_window_create(100, 100, 0x1c2,
//   0x12c; 0x100, 4) (2 rands; NOT checked for -1); graf_window_fill_frame; graf_print(win, s, 0x190, 0x14; y, white,
//   black) for y = 0x14 msg 0x190, 0x28 msg 0x191, 0x46 sprintf(msg 0x195, [mem_get_total](), [tunes_cache_bytes]())
//   (call order tunes_cache_bytes, mem_get_total, message), 0x5a sprintf(msg 0x19a, [net1_get_my_node]()), 0x6e
//   sprintf(msg 0x19b, [net1_get_game_id]()), 0x82 sprintf(msg 0x19f, (double)(float)(resends / sent)) (x87; sent ==
//   0 -> 0.0), 0x96 sprintf(msg 0x1a4, [tunes_cache_hits]()); [gnw_window_refresh]; do { [net1_service]; key =
//   menu_get_key() } until 0x0d / 0x1b (no click); [gnw_window_destroy]; arena_set_paused(0) (UNCONDITIONAL, also
//   from the menus). EAX 0. Callers: menu_main, menu_player_setup, options_match_setup, arena_play.
// misc_draw_help_hint() -> [graf_print_centered_v](main_window, msg 0x14a, value 0x316, value 0x317; colour 0x2bff,
//   black) (order: value 0x317, value 0x316, message). EAX = its.
// misc_team_color(team) -> team != 0 ? byte 0x49d0da (rgb 0x7d4a) : white; zero-extended. Pure.
// misc_help_browser(pattern) (stack: count [ebp-8], list [ebp-0xc], sel [ebp-4]) -> value_get(0xf) == 0 ->
//   misc_message_box(msg 0x5f, msg 5, colour 0x7d4a, 0x7fea). Else list = [misc_list_files](pattern, &count);
//   list == 0 -> box(0x5f, msg 4, 0x7d4a, 0x7fea). Else do { sel = misc_list_select(msg 0x258, list, count, 0;
//   0x64, 0x64, white); sel != -1 -> misc_text_viewer(list[sel]) } while sel != -1; [misc_free_list](list, count).
//   EAX = the box's / free_list's. MODAL.
// misc_show_help() -> misc_help_browser(msg 0x262 "*.BM"). EAX = its. Callers: everywhere F1 (the caller pauses).
// misc_message_box(l1, l2, colour, outline) (stack: l1 -0x34, l2 -0x30, colour -0x2c, outline -0x28, w -0x1c, h
//   -0x18, x -0x24, y -0x20, win -0x14, cx -0x10, ty -0xc, key -8, done -4, tmp -0x38) -- the pattern above: w = 0;
//   l1 && l2 -> w = width(l1) > width(l2) (signed) ? width(l1) : width(l2) (3 calls), h = 2 * height(); else l1 ->
//   w = width(l1); l2 -> w = width(l2); h = height(). w < 0x50 -> 0x50; w += 0x40; h += 4 * height() + 0x40.
//   win = gnw_window_create(x, y, w, h; 0x100, 0x14); -1 -> EAX -1. fill_frame; ty = height() + 0x20; cx = w / 2;
//   l1 -> print_centered_v(win, l1, cx, ty; colour, outline); ty += height() + 2; l2 -> the same. Button: s = msg
//   0x1b (" Ok ") fetched first; gnw_button_create_text(win, w / 2 - 0x20, h - 0x20 - height() - 6, -1; -1, -1,
//   RELEASE 0x1b, s, 0); refresh; WAIT: click; 0x1b / 0x0d / 0x20 (unsigned) -> done. destroy. EAX = destroy's.
// misc_yes_no_box(l1, l2, colour, outline) -> 1 / 0 -- as misc_message_box (stack shifted by 8: l1 -0x3c ... tmp
//   -0x40, done -0xc, result -8, key -0x10, ret -4); win -1 -> EAX 0. Buttons msg 0x1a " Yes " at w / 2 - 0x50
//   (RELEASE 0x59 'Y'), msg 0x19 " No " at w / 2 + 0x16 (RELEASE 0x4e 'N') (each: message, then height()). WAIT:
//   click; 'Y' 'y' 0x20 0x0d -> 1; 'N' 'n' 'Q' 'q' 0x1b -> 0; else loop. destroy; EAX = result.
// misc_list_select(title, list, count, cb; x, y, colour) ret 0xc -> [gnw_mouse_show](); r = [gnw_win_list_select](
//   same 7 args); [gnw_mouse_hide](); EAX = r (index, -1 = cancelled). MODAL (GNW's list box). Callers pass cb 0,
//   x = y = 0x64, colour white or white | 0x10000.
// misc_load_glue_background() -> n = value_get(0x10) > 1 ? value_get(0x10) : 1; r = [rand]() % n; [sprintf](name,
//   "glue%u.plt", r); [graf_target_background](); [graf_load_to_target]([misc_data_path](name));
//   [graf_target_window](). EAX = its. rand: 1. A missing glue file is graf_load_to_target's fatal.
// misc_draw_watermark() -- menu_watermark_decoded == 0 -> decoded = 1; atbash IN PLACE over menu_watermark ('a'..'z'
//   -> 'z' - c + 'a', then the NEW byte 'A'..'Z' -> 'Z' - c + 'A'). [strlen](menu_watermark) == 0 -> return (EAX 0:
//   RETAIL, the buffer is empty). !(world_frame_no & 0x40) -> return (EAX = len). [graf_print](main_window,
//   menu_watermark, 0x280, 0; 0x1e0 - height() - 4, white, black). EAX = its. Callers: arena_frame, _now.
// misc_draw_watermark_now() -> world_frame_no = 0x40 (CLOBBERS the arena frame counter); misc_draw_watermark().
//   EAX = its. No args. Caller: menu_show_splash.
// misc_noop() -> nothing (sub esp 0x14). EAX = entry EAX. Callers: you_pickup_powerup, power_reveal.
//
// ---- 2.6b: option screens ----
// options_draw_field_preview() -- (stack: x0 [ebp-0x20] = v(0x2da), y0 [ebp-0x1c] = v(0x2db), cols [ebp-8] =
//   v(0x2dc), rows [ebp-4] = v(0x2dd) (value_get in that order), name [ebp-0x88], w [ebp-0x10], h [ebp-0xc], pic
//   [ebp-0x24], row [ebp-0x14], col [ebp-0x18], tile [ebp-0x98], text [ebp-0x118])
//   [graf_target_background](); F = menu_ms_field >= 0 ? menu_ms_field : rand() % max(value(0x23), 1) (value_get
//   twice when > 1); sprintf(name, "field%u.plt", F); pic = [graf_load_picture](misc_data_path(name), EDX &w, EBX
//   &h); pic -> [graf_fill_rect](x0 - 0x16, y0 - 0x14, cols * cell_w + 0x18, rows * cell_h + 0x16; white);
//   [graf_blit](pic + screen_w * 0x30, x0 - 0x14, y0 - 0x12, cols * cell_w + 0x14; rows * cell_h + 0x12, w) (the
//   picture from row 48, pitch = its width but offset by SCREEN width); [mem_free](pic, "options.c", 0x15d).
//   for row < rows: for col < cols: tile = 0; (col & 1) && (row & 1) -> "solid"; else (col > 1 || row > 1) ->
//   rand() % 5 != 0 -> "brick"; tile -> F2 = menu_ms_field >= 0 ? field : rand() % max(value(0x23), 1) (A NEW
//   random field PER TILE); sprintf(text, "tile %u %s", F2, tile); f = [ani_seqno_to_frameno]([ani_find_sequence](
//   text), 0); bmp = [ani_frame_info](f, &.., &.., &.., &..); [graf_blit_trans](bmp, col * cell_w + x0, row * cell_h
//   + y0, cell_w; cell_h, cell_w). [graf_target_window](). EAX = its. Draws into the BACKGROUND buffer (it stays
//   under later restores). rand: random field: 1 + per tile (brick roll + field); fixed: brick rolls only.
//   Caller: options_match_setup.
// options_match_setup() -- FIELD + POINTS TO WIN (modal; stack: items [ebp-0x10] = 2, t0 [ebp-8], now [ebp-4], done
//   [ebp-0x14], sel [ebp-0x18], redraw [ebp-0xc], key [ebp-0x1c], line [ebp-0x80], num [ebp-0x94]).
//   campaign_active -> return (EAX = entry EAX). [misc_load_glue_background]; [graf_restore_background];
//   [graf_present]; menu_ms_field = opt_levelno; menu_ms_wins = opt_num_to_win; net mode 2 -> [net1_set_win_count](
//   wins); [net1_set_scheme_choice](field); [net1_service]. t0 = [gnw_get_time](); done = 0; sel = 0; redraw = 1;
//   [menu_flush_input] (once).
//   LOOP: graf_restore_background; net1_service; [joy_poll]; num = field >= 0 ? sprintf("%u", field) : "?" (DEAD,
//     keep); sprintf(line, msg 0xd2, msg(0x96 + field)) (field message first; -1 -> msg 0x95); graf_print(main,
//     line, v(0x2e2), v(0x2df); v(0x2e0), white, black) (order: v(0x2e1) DISCARDED, 0x2e0, 0x2df, 0x2e2);
//     sprintf(line, msg 0xd3, wins, msg(0xd0 + win_by_kills)) (that message first); graf_print(main, line, v(0x2e2),
//     v(0x2df); v(0x2e0) + v(0x2e1), white, black) (order 0x2e0, 0x2e1, 0x2df, 0x2e2);
//     net mode != 1 -> misc_draw_cursor(v(0x2df) - 0x14, v(0x2e0) + 0x10 + sel * v(0x2e1)) (order 0x2e1, 0x2e0,
//     0x2df); redraw -> options_draw_field_preview(), redraw = 0; net mode != 1 -> misc_draw_help_hint;
//     graf_present; net1_service; net mode 1 && [net1_get_host_node]() == 0 -> done = 1; [match_server_bailed]();
//     game_state = 2; -> END. Net mode 1: [net1_get_win_count]() != wins -> wins = it (2nd call), t0 = time;
//     [net1_get_scheme_choice]() != field -> field = it (2nd call), ++redraw, t0 = time.
//     key = menu_get_key(); click unless -1 / -2. UNSIGNED (BUZZ = tunes_play(0x28) on a client, net mode 1):
//       0x148 Up: BUZZ | --sel < 0 -> items - 1.   0x150 Down: BUZZ | ++sel >= items -> 0.
//       0x14d Right: BUZZ | sel 0: ++field; value(0x23) <= field -> -1; ++redraw; net1_set_scheme_choice(field);
//         net1_service; t0 = time.  sel 1: ++wins > 100 -> 100; net1_set_win_count(wins); net1_service; t0.
//       0x14b Left: BUZZ | sel 0: --field < -1 -> value(0x23) - 1; ++redraw; set_scheme_choice ...  sel 1: --wins
//         < 1 -> 1; set_win_count ...
//       0x174 Ctrl-Right / 0x173 Ctrl-Left: BUZZ | sel 1 -> wins += 5 (> 100 -> 100) / -= 5 (< 1 -> 1); set ...
//       (the net1_set_* / service calls run in EVERY net mode, offline too.)
//       0x0d / 0x20: BUZZ | now = gnw_get_time(); now < t0 -> t0 = now; [misc_net_start_delay]() * 1000 + t0 >=
//         now (unsigned) -> nothing; else START.   0x386 (the host's start on a client) -> START.
//       START: tunes_play(0xa); opt_levelno = field; opt_num_to_win = wins; done = 1; net mode 2 ->
//         [net1_send_key](0x386); net1_service.
//       0x1b: goldman_winner = -1; game_state = 2; done.   0x13b F1: BUZZ | misc_show_help.   0x120 Alt-D: BUZZ |
//       misc_show_info.
//     game_state != 0 -> done.  END: EAX = the last callee's leftover. rand: glue 1, preview, the cursor blink.
//   MODAL. Caller: menu_player_setup (on a successful start).
// options_edit_node_name() -> [strcpy](name [ebp-0x68], [net1_get_player_name]()); [gnw_mouse_show](); r =
//   [gnw_win_get_str](name, 0x1e, msg 0x122, 0x19; 0xb4); [gnw_mouse_hide](); r == 0 -> [net1_set_player_name](name).
//   EAX = set_player_name's / mouse_hide's. Ignores EAX. MODAL.
// options_show_info() -> misc_message_box(msg 0x5e, msg 0x140, red, 0x7fea). EAX = its. (options_menu's item 18:
//   unreachable, sel < 18.)
// options_choose_scheme() (stack: count [ebp-0xc], list [ebp-0x10], sel [ebp-8], p [ebp-4], text [ebp-0x74]) ->
//   list = [misc_list_files]([misc_data_path]("*.SCH") (EDX = &count through)); 0 -> box(0x5f, msg 0x2d0, red,
//   0x7fea). Else for i < count: t = [scheme_read_title](list[i]); sprintf(text, "%s: %s", list[i], t);
//   [mem_free](list[i], "options.c", 0x2b2); list[i] = [mem_strdup](text, .., 0x2b3). gnw_mouse_show; sel =
//   misc_list_select(msg 0x2d1, list, count, 0; 0x64, 0x64, white | 0x10000); gnw_mouse_hide; 0 <= sel < count ->
//   p = strchr(list[sel], ':') -> *p = 0; strcpy(flow_scheme_filename, list[sel]); [misc_strupr](filename).
//   [misc_free_list](list, count). EAX = its. Sets the NAME only (the scheme loads at the next match). MODAL.
//   Callers: options_menu, editor_edit_scheme.
// options_cycle_playtime(dir) -> the ladder 60, 90, 120, 150, 180, 240, 300, 600, 1001 (= no limit) on
//   world_opt_playtime: dir > 0 (signed) -> next (1001 -> 60), else previous (60 -> 1001); EAX = dir. A value off
//   the ladder -> opt_playtime = value_get(0x64); EAX = it.
// options_playtime_text() -> opt_playtime == 1001 -> EAX = msg 0x118. Else sprintf(menu_playtime_text, msg 0x119,
//   t / 60, t % 60) (signed idiv; quotient pushed after the remainder: args min, sec); EAX = 0x45e0bc.
// options_wait_key(name) -> sprintf(text, msg 0x451, name); misc_progress_title(text); misc_progress(0) (the prompt
//   box); r = 0; done = 0; misc_delay(500); menu_flush_input; do { key = menu_get_key(); key == 0x1b -> done; for i
//   < 256: you_key_state[i] != 0 -> r = i, done (the LAST held scancode) } while !done; misc_progress(100). EAX = r.
// options_keyboard_config() -- (stack: made [ebp-0x10], done [ebp-0x14], btn [ebp-0x50] int[2][6], reset [ebp-0x18],
//   k [ebp-0x20], a [ebp-0x1c], x [ebp-0xc], y [ebp-8], key [ebp-4], text [ebp-0xb4], sc [ebp-0xb8]) made = 0;
//   gnw_mouse_show; done = 0. LOOP: menu_flush_input; graf_restore_background; graf_print(main, msg 0x44c, 0x190,
//   0x14; 0x14, 0x7fea, black); for k < 2: for a < 6: x = k * 0x140 + 0x64; y = a * 0x3c + 0x3c; !made ->
//   sprintf(text, msg 0x456, k, msg(0x460 + a)) (action message first); btn[k][a] = gnw_button_create_text(main,
//   x, y, -1; -1, PRESS 0x3e8 + k * 0x3e8 + a, -1, text, 0); sc = keydefs[k][a] & 0x7f; 0 <= sc < 0x59 ->
//   sprintf(text, msg 0x474, menu_key_names[sc]); graf_print(main, text, 0xc8, x; y + 0x16, white, black).
//   !made -> reset = button(main, 0x28, 0x1ae, -1; -1, PRESS 0x3e7, -1, msg 0x46a, 0). made = 1; graf_present;
//   key = menu_get_key(). 0x3e8 <= key < 0xbb7 (signed): k = (key - 0x3e8) / 1000; a = key - 0x3e8 - k * 1000;
//   [gnw_debug_print]("modifying key%u, offset %u\n", k, a); 0 <= k <= 1 && 0 <= a < 6 -> sprintf(text, msg 0x456,
//   k, msg(0x460 + a)); keydefs[k][a] = options_wait_key(text). UNSIGNED: 0x20 / 0x0d / 0x1b -> done; 0x13b ->
//   misc_show_help; 0x3e7 -> [options_default_keys](); box(msg 0x5f, msg 0x46b, white, black). Until done. made ->
//   [gnw_button_destroy] x 12 + reset. gnw_mouse_hide. EAX = its. No click sound. Ignores EAX.
// options_toggle_memory() -> gnw_mouse_show; a = smallmemory ? misc_yes_no_box(msg 0x528, msg 0x529, red, white) :
//   yes_no(msg 0x52a, msg 0x52b, red, white); gnw_mouse_hide; a == 1 -> gnw_mouse_show; box(msg 0x52d, msg 0x52e,
//   red, white); gnw_mouse_hide; smallmemory = !smallmemory; [misc_fatal_exit](0x14) (EXITS: options.ini is saved by
//   the exit handler). Else EAX = mouse_hide's.
// options_menu() -- THE OPTIONS SCREEN (modal; stack: items [ebp-4] = 0x12, done [ebp-8], sel [ebp-0xc], key
//   [ebp-0x10], text [ebp-0x74], toggles [ebp-0x78..-0xc0]). Ignores EAX.
//   misc_load_glue_background; graf_restore_background; graf_present; done = 0; sel = 0.
//   LOOP: menu_flush_input; graf_restore_background; joy_poll; 18 lines: sprintf(text, msg M, arg) then
//     graf_print(main, text, v(0x2ec), v(0x2e9); v(0x2ea) + i * v(0x2eb), white, black) -- value_get order: line 0
//     v(0x2eb) (DISCARDED), 0x2ea, 0x2e9, 0x2ec; line 1 0x2ea, 0x2eb, 0x2e9, 0x2ec; lines 2.. 0x2eb, 0x2ea, 0x2e9,
//     0x2ec. The arg message is fetched BEFORE M. Lines (i: M, arg):
//       0: 0xfa, msg(0x19 + team_play)      1: 0xfb, msg(0x19 + random_start)    2: 0xfc, [net1_get_player_name]()
//       3: 0xfd, msg(0x127 + conveyor)      4: 0xfe, msg(0x19 + stomped)          5: 0xff, msg(0x19 + win_by_kills)
//       6: 0x100, msg(0x19 + goldman)       7: 0x101, msg(0x13b + enclosement)   8: 0x102, flow_scheme_filename
//       9: 0x103, options_playtime_text()  10: 0x104, msg(0x19 + assign_keys)   11: 0x105, msg(0x19 + diseases_destr.)
//      12: 0x106, msg(0x19 + lost_net_ai)  13: 0x107, msg(0x19 + disable_music) 14: 0x108, modemport, modemirq,
//      modembaud, modemdial (pushed in that reverse order: args port, irq, baud, dial)   15: 0x109   16: 0x10a
//      17: 0x10b, msg(0x19 + !smallmemory)
//     misc_draw_cursor(v(0x2e9) - 0x14, v(0x2ea) + 0x10 + sel * v(0x2eb)) (order 0x2eb, 0x2ea, 0x2e9);
//     misc_draw_help_hint; graf_present; key = menu_get_key(); click unless -1 / -2.
//     UNSIGNED: 0x148 Up --sel < 0 -> 17; 0x150 Down ++sel >= 18 -> 0; 0x1b -> done; 0x13b -> misc_show_help;
//       0x0d / 0x20 / 0x14d Right -> TABLE A (0x408a6b) [sel]; 0x14b Left -> TABLE B (0x408d33) [sel]:
//        0 team_play = !team_play; goldman_winner = -1; team_play -> win_by_kills = 0.   1 random_start = !.
//        2 options_edit_node_name.   3 A: ++conveyor > value(0xbd) - 1 -> 0; B: --conveyor < 0 -> value(0xbd) - 1.
//        4 stomped = !.   5 win_by_kills = !; team_play -> win_by_kills = 0.   6 goldman = !; goldman_winner = -1.
//        7 A: ++enclosement > value(0x1c) - 1 -> 0; B: --enclosement < 0 -> value(0x1c) - 1.
//        8 options_choose_scheme.   9 options_cycle_playtime(A 1 / B -1).   10 assign_keyboards = !.
//        11 diseases_destroyable = !.   12 lost_net_revert_ai = !.   13 disable_game_music = !.
//        14 [options_modem_setup] (2.7).   15 options_keyboard_config.   16 [options_choose_protocol] (2.7).
//        17 options_toggle_memory (yes EXITS).   18 options_show_info (unreachable).
//       ("= !" is `x == 0 ? 1 : 0` through a stack temp.)
//   until done; [clock_set_limit](opt_playtime). EAX = its. rand: glue 1 + cursor blink. NO_SHADOW, MODAL.
//   Caller: menu_main (sel 3 / Alt-O).
// game_settings_save() -> menu_saved_settings[0..7] = win_by_kills, stomped, conveyor, team_play, enclosement,
//   playtime, diseases_destroyable, lost_net_revert_ai. EAX = lost_net_revert_ai. game_settings_restore() -> the
//   reverse; EAX = menu_saved_settings[7]. Flags 0. Callers: menu_net_server / menu_net_client (2.7).
// cfg_get_info(key, out) -> 0 found / 1 not (stack: key [ebp-0x18], out [ebp-0x1c], name [ebp-0xe4], line [ebp-0x80]
//   0x64, f [ebp-8], len [ebp-0xc], i [ebp-0x10], p [ebp-0x14]). Does NOT save EDX (two args; no caller reads EDX
//   after it).
//   menu_cfg_loaded == 0 -> loaded = 1; [strcpy](name, "cfg.ini"); p = [getenv]("MBCFG") -> strcpy(name, p); f =
//   [fopen](name, "rt"); f == 0 -> [printf]("cfg_get_info: no cfg.ini file (CHCFG=='%s')", name); [exit](1) (FATAL).
//   do { line[0] = 0; [fgets](line, 0x63, f); line[0] -> { strchr '\n' -> 0; strcpy(menu_cfg_lines[menu_cfg_count++],
//   line) (UNBOUNDED count) } } while !EOF; [fclose](f); menu_cfg_tilde_char != 0 -> for every line: p = strchr(l,
//   '~') -> *p = tilde_char; p = strchr(l, '|') -> *p = menu_cfg_bar_char (first occurrence each).
//   key == 0 -> EAX 0. len = [strlen](key); for i < count: p = strchr(line, '=') && [strnicmp](line, key, len) == 0
//   (PREFIX match) -> out && strcpy(out, p + 1); EAX 0. None: out -> *out = 0; EAX 1.
//   Callers: game_init_timing ("hdhome", "cdhome", "debug"), net1 0x40c875, install 0x41796f.
//
// ---- 2.6c: the menus ----
// game_main() -> [game_init_timing](); intro_play(); menu_main(); [gnw_win_exit](). EAX = its (dead).
// intro_play() -> [tunes_play_music](0x3e8); ![misc_get_kwd]() -> menu_show_splash("iplogo", 1), ("hslogo", 1);
//   [tunes_play_stream_random](0xaf0); menu_show_splash("title", 1); [graf_clear_target]; [graf_present];
//   [graf_restore_palette]. EAX = its. Saves EDX itself.
// menu_show_splash(name, wait) (stack: name [ebp-0x18], wait [ebp-0xc], buf [ebp-0x7c], t0 [ebp-8], now [ebp-4],
//   done [ebp-0x10], key [ebp-0x14]; does NOT save EDX) -> graf_clear_target; graf_present; sprintf(buf, "%s.plt",
//   name); [graf_show_picture](misc_data_path(buf)); misc_draw_watermark_now(); graf_present; menu_flush_input;
//   menu_get_key() (DISCARDED). wait == 0 -> return (EAX = that key). [time](&t0); do { key = menu_get_key();
//   time(&now); value_get(0xc) + t0 < now (unsigned) -> key = 0x0d; click unless -1 / -2; 0x1b / 0x0d / 0x20 ->
//   tunes_play(0xa), done } while !done. EAX = tunes_play(0xa)'s. Callers: intro_play x3, arena_play ("draw",
//   "team%u", "victory%u", wait 0).
// menu_main() -- NEVER RETURNS (stack: ctrl_e [ebp-4], music [ebp-8], anim [ebp-0xc], y [ebp-0x10], x [ebp-0x14],
//   sel [ebp-0x18], go [ebp-0x1c], key [ebp-0x20], frame [ebp-0x24], seq [ebp-0x28], now [ebp-0x2c])
//   anim = 0; sel = 0 (once).
//   OUTER: menu_idle_time = [gnw_get_time](); you_demo_mode -> [players_restore_controls](); demo = 0; opt_levelno =
//     menu_saved_levelno; team_play = menu_saved_team_play. [gnw_debug_print](fmt, [mem_get_total](),
//     [tunes_cache_bytes]()) (tunes_cache_bytes CALLED FIRST). menu_flush_input; graf_target_background;
//     [graf_load_to_target](misc_data_path("mainmenu.plt")); graf_target_window; [gnw_mouse_hide];
//     menu_flush_input; go = 0; music = 1; ctrl_e = 0.
//   INNER: graf_restore_background; x = v(0x2bc); y = v(0x2bd) + sel * v(0x2be) (order 0x2bc, 0x2be, 0x2bd);
//     [graf_queue_frame](x, y, ani_seqno_to_frameno(ani_find_sequence("bomb trigger green"), anim++));
//     graf_print(main, "V1.0", 0x32, 0; 0, grey, black); graf_present; music -> [tunes_play_music](0x3f2), music = 0.
//     key = menu_get_key(); real key -> tunes_play(0x14), menu_idle_time = gnw_get_time().
//     key -1 / -2: value(0x5c) > 5 && gnw_get_time() - menu_idle_time > value(0x5c) * 1000 (UNSIGNED; order
//       value_get, gnw_get_time, value_get) -> DEMO.
//     SIGNED switch: 0x0d / 0x20 -> tunes_play(0xa), go. 0x05 Ctrl-E -> ++ctrl_e > 5 -> ctrl_e = 0, tunes_play(0xa),
//       [editor_run](), -> OUTER. 0x11 / 0x1b -> tunes_play(0xa), sel = 6, go. 0x118 Alt-O -> tunes_play(0xa), sel =
//       3, go. 0x11e Alt-A -> DEMO. 0x120 -> [misc_show_info]. 0x13b -> tunes_play(0xa), sel = 5, go. 0x148 ->
//       --sel < 0 -> 6. 0x150 -> ++sel > 6 -> 0. -1 / -2 -> nothing. OTHER -> ctrl_e = 0.
//     DEMO: ++flow_stats_session[15]; you_demo_mode = 1; [players_save_controls](); menu_saved_levelno = levelno;
//       menu_saved_team_play = team_play; team_play = 0; sel = 0; key = 0x0d; -> DISPATCH.
//   until go. DISPATCH (table 0x42bd86; EAX = sel << 2 into each callee; sel > 6 unsigned -> OUTER):
//     0 [misc_load_valuelst]; [arena_play].  1 misc_load_valuelst; [menu_net_server] (2.7).  2 misc_load_valuelst;
//     [menu_net_client] (2.7).  3 options_menu; sel = 0.  4 misc_text_viewer("credits.bm").  5 misc_show_help.
//     6 misc_confirm_quit; sel = 0.   -> OUTER.
// menu_player_setup() -- CONTROLS SCREEN BEFORE EVERY MATCH (stack: camp [ebp-4], now [ebp-8], t0 [ebp-0xc], tmax
//   [ebp-0x10] / tnow [ebp-0x14] (time(), DEAD), done [ebp-0x18], i [ebp-0x1c], cursor [ebp-0x20], key [ebp-0x24],
//   line [ebp-0x88], type/idx pairs per path ([ebp-0x90]/-0x8c host, -0x9c/-0x98 client, -0xb8/-0xb4 draw,
//   -0x12c/-0x128 Left, -0x134/-0x130 Right, -0x13c/-0x138 T), team [ebp-0x94] / [ebp-0xb0] / [ebp-0x140], tmp
//   [ebp-0x144], ctl_text [ebp-0x11c], saved_tp [ebp-0x120], joys [ebp-0x124], demo n [ebp-0xa0] / [ebp-0xa4], m
//   [ebp-0xa8]). you_get_control(i, &type, &idx); you_set_control(i, type, idx).
//   A. camp = 0; game_state = 0; [tunes_reload_list_2] (EAX = entry EAX through); [scheme_net_sync] (2.7);
//      [net1_reset_counters]. !demo && opt_goldman && [net1_get_mode]() == 0 -> [roulette_run](); game_state != 0
//      -> RETURN (EAX = roulette_run's; NO campaign_end). ++flow_stats_session[0]; [joy_caps_all]; net mode 0 ->
//      [you_clear_network_controls].
//   B. menu_player_resend -> resend = 0; mode != 0 -> [you_clear_controls]. mode 2: [misc_delay](1000);
//      [you_assign_default_controls]; for i < 10: get_control; type != 0 -> [net1_send_player_intype](i, type,
//      idx), [net1_service]; [net1_send_start_to_clients]; net1_service; for i < 10: [net1_send_player_team](i,
//      [you_get_team](i)); net1_service. mode 1: [net1_clear_start_flag]; menu_flush_input; loop { net1_service;
//      key = menu_get_key(); 0x1b -> goldman_winner = -1, game_state = 2, RETURN (EAX 0x1b; NO campaign_end);
//      [net1_get_start_flag]() -> break }; you_assign_default_controls; for i < 10: get_control; type != 0 && != 4
//      -> send_player_intype, net1_service.
//   C. [you_shuffle_start_positions]; [ai_reset]; misc_load_glue_background; cursor = 0; time(&tmax); t0 =
//      gnw_get_time().
//   D. you_demo_mode: for i < 10 set_control(i, 0, 0); n = rand() % 10 + 1, < 3 -> 3; for i < n set_control(i, 1,
//      0); opt_levelno = rand() % max(value(0x23), 1). RETURN (EAX = the idiv QUOTIENT; NO campaign_end, no
//      options_match_setup). NON-MODAL.
//   E. menu_flush_input; done = 0. LOOP: net1_service; net1_get_mode() (DISCARDED, keep); mode 1 &&
//      [net1_get_host_node]() == 0 -> done, game_state = 2, [match_server_bailed]() -> EXIT.
//      DRAW: graf_restore_background; joy_poll; graf_print(main, msg 0x32, v(0x2c4), v(0x2c1); v(0x2c2), white,
//        black) (order 0x2c2, 0x2c1, 0x2c4, msg). for i < 10: get_control(i); team = get_team(i); switch type - 1
//        (TABLE 0x411341): 1 strcpy(ctl_text, msg 0xdd); 2 sprintf(ctl_text, msg 0xde, idx); 3 sprintf(msg 0xdf,
//        idx); 4 strcpy(msg 0xe0); default (0, > 4) strcpy(msg 0xdc). saved_tp = team_play; team_play = 0;
//        sprintf(line, msg 0x33, i + 1, ctl_text); graf_print(main, line, v(0x2c9), v(0x2c6); v(0x2c7) + i *
//        v(0x2c8), [graf_player_color](i), [graf_player_text_color](i)) (order text_color, player_color, 0x2c8,
//        0x2c7, 0x2c6, 0x2c9); team_play = saved_tp. cursor == i -> misc_draw_cursor(v(0x2c6) - 0xf, v(0x2c7) +
//        0x10 + i * v(0x2c8)) (order 0x2c8, 0x2c7, 0x2c6). team_play -> graf_print(main, msg 0xe6, text_width(msg
//        0xe6), v(0x2c6) + v(0x2c9); v(0x2c7) + i * v(0x2c8), [misc_team_color](team), black) (order team_color,
//        0x2c8, 0x2c7, 0x2c6, 0x2c9, msg, width (INDIRECT 0x41155d), msg again).
//        graf_print(main, msg 0x28, v(0x2ce), v(0x2cb); v(0x2cc), white, black) (order 0x2cc, 0x2cb, 0x2ce, msg).
//        joys = 0; for i < 10: line[0] = 0; [joy_is_connected](i) -> sprintf(line, msg 0x29, i, [joy_get_name](i)),
//        ++joys; graf_print(main, line, v(0x2d3), v(0x2d0); v(0x2d1) + i * v(0x2d2), white, black) (EVERY i).
//        joys == 0 -> graf_print(main, msg 0x2a, v(0x2d3), v(0x2d0); v(0x2d1), white, black).
//        mode != 1 -> misc_draw_help_hint; graf_present. time(&tnow); tnow > tmax -> tmax = tnow (dead).
//      key = menu_get_key(); click unless -1 / -2. UNSIGNED (BUZZ = tunes_play(0x28)):
//        'C' / 'c': mode 0 -> ++camp == 5 (0x41187c) -> [campaign_choose](), camp = 0 (never reset otherwise).
//        0x01 Ctrl-A: mode 0 -> for i < 10 set_control(i, 1, 0) (all AI).
//        0x148: --cursor < 0 -> 9.   0x150: ++cursor >= 10 -> 0.
//        0x14b: get_control(cursor): type 4 -> BUZZ; else set_control(cursor, 0, 0); mode != 0 ->
//          send_player_intype(cursor, 0, 0), net1_service.
//        0x14d: type 4 -> BUZZ; else [you_cycle_control](cursor); get_control again; mode != 0 -> send ..., service.
//        'T' / 't': mode 1 -> BUZZ; get_control: type 0 -> BUZZ; else t = get_team == 0 ? 1 : 0; [you_set_team];
//          mode != 0 -> send_player_team, service.
//        '0' / 'O' / 'o': mode 1 -> BUZZ; else set_control(cursor, 0, 0); mode != 0 -> send intype 0, service.
//        0x1b: goldman_winner = -1; tunes_play(0xa); game_state = 2; done; [net1_send_key](0x1b); net1_service;
//          [net1_send_leave]; net1_service (any mode).
//        0x13b: mode 1 -> BUZZ else misc_show_help.   0x120: mode 1 -> BUZZ else misc_show_info.
//        0x0d / 0x20: mode 1 -> BUZZ; now = gnw_get_time(); now < t0 -> t0 = now; [misc_net_start_delay]() * 1000
//          + t0 >= now (unsigned) -> nothing (offline: Enter in the first second only clicks); else START.
//        0x385 (host start, queued) -> START.
//        START: mode 1 -> [you_resolve_control_conflicts]; else [you_count_control_conflicts]() != 0 -> mouse_show;
//          box(msg 0x60, msg 0x2d, red, 0x7fea); mouse_hide; -> next pass. !campaign_active && [you_count_sides]() <
//          2 -> mouse_show; box(0x60, team_play ? 0x30 : 0x2e, red, 0x7fea); mouse_hide; -> next pass. Else
//          tunes_play(0xa); done; mode 2 -> net1_send_key(0x385), net1_service.
//      game_state != 0 -> done. until done.
//   EXIT: game_state != 0 -> mode 2 [net1_send_game_closed]; mode 1 net1_send_leave; net1_service. Else
//     [net1_send_start_locations]; net1_service; options_match_setup(). Then [campaign_end]() (keeps EAX). EAX =
//     options_match_setup's / net1_service's. Caller: arena_play.
//
// ---- 2.6d: the scheme editor ----
// editor_shutdown() / editor_enter() / editor_leave() -> nothing; EAX = entry EAX.
// editor_init() -> [misc_register_deinit](0x4021a8). EAX = its. NO_SHADOW (registers). Caller: game_init_timing.
// editor_tile_frame(type) -> UNSIGNED: 0 sprintf(name, "tile %d blank", menu_editor_field); 1 "... solid"; 2 "...
//   brick"; other: NO sprintf (name = uninitialised stack; unreachable). EAX = [ani_seqno_to_frameno](
//   [ani_find_sequence](name), 0). menu_editor_field -1 ("tile -1 ...") -> ani_find_sequence NEVER RETURNS (no
//   match ends its search): the editor's '0' key hangs the game. Keep it.
// editor_draw_grid() -> for row < map_arena_h: for col < map_arena_w: px = [map_col_to_px](col); py =
//   [map_row_to_px](row); [graf_queue_frame](px, py, editor_tile_frame(0); ECX = px); t = [scheme_get_cell](col,
//   row); t -> graf_queue_frame(px, py, editor_tile_frame(t); ECX px). EAX = the outer counter (h, or 0).
// editor_draw_title() -> [graf_print_centered_v](main, msg 0x2bc, screen_w / 2 (signed), 10; white, black). EAX = it.
// editor_edit_powerup(i) (stack: i -0x10, x -8 = 0x19, y -4 = 0x190, r -0xc, title -0x74, buf -0xd8); name(i) =
//   msg(0x352 + i), fetched fresh BEFORE each format message:
//   1. sprintf(title, msg 0x2fa, name); sprintf(buf, "%u", bornwith[i]); r = [gnw_win_get_str](buf, 0x14, title,
//      0x19; 0x190); r != -1 -> bornwith[i] = [atoi](buf).
//   2. sprintf(title, msg 0x2fc, name); r = [gnw_win_yes_no](title, 0x19, 0x190, white); r != -1 -> forbidden[i] = r.
//   3. msg 0x2fe; the same -> has_override[i] = r.
//   4. has_override[i] -> sprintf(title, msg 0x300, name); sprintf(buf, "%d", override[i]); get_str; r != -1 ->
//      override[i] = atoi(buf) (EAX = atoi's or -1). Else override[i] = 0 (EAX = i * 4). No range checks.
// editor_powerup_screen() (stack: btn -0x40 int[13], i -0xc, done -8, key -4, x -0x44, y -0x48, text -0xac) ->
//   btn[] = -1; gnw_mouse_show; menu_flush_input; done = 0. LOOP: graf_restore_background; graf_print(main, msg 0x2f2,
//   0x12c, 0x1e; 0x1e, 0x2bff, black); graf_print(main, msg 0x2e1, 0x1f4, 0x14; 0x1dc - text_height() (INDIRECT,
//   called BEFORE the message), white, black); for i < 13: x = 10; y = 0x3c + i * 0x18; btn[i] == -1 -> btn[i] =
//   gnw_button_create_text(main, x, y - 4, -1; -1, PRESS 0x1388 + i, -1, msg 0x2f3, 0); sprintf(text, msg 0x2f4,
//   name(i)); graf_print(main, text, 0x64, x + 0x50; y, 0x7fea, black); sprintf(text, msg 0x2f5, bornwith[i],
//   msg(0x19 + forbidden[i])) (that message first); graf_print(main, text, 0x12c, x + 0xc8; y, white, black);
//   has_override ? sprintf(text, msg 0x2f7, override[i]) : sprintf(text, msg 0x2f6); graf_print(main, text, 0xa0, x
//   + 0x1b8; y, white, black). graf_present; key = menu_get_key(); 0x1388 <= key < 0x1395 (signed) ->
//   editor_edit_powerup(key - 0x1388). UNSIGNED: 0x20 / 0x0d / 0x1b / 'Q' / 'q' -> done; 0x13b -> misc_show_help,
//   gnw_mouse_show. until done; for i < 13 [gnw_button_destroy](btn[i]). EAX 12. No click.
// editor_edit_scheme(is_new) -- THE EDITOR (stack: menu_editor_frame below, 0x118 bytes)
//   A. misc_load_glue_background; strcpy(saved_name, flow_scheme_filename); is_new -> [scheme_set_default]();
//      strcpy(filename, msg 0x2d9) (message first); else options_choose_scheme(); [scheme_load](misc_data_path(
//      filename)). gnw_mouse_show; tile = 0; for i < 10 { menu_get_key(); misc_delay(10) }; menu_flush_input;
//      player = 0; changes = 0; done = 0.
//   B. LOOP: graf_restore_background; editor_draw_grid(); [gnw_mouse_get_position](&mx, &my); mbuttons =
//      [gnw_mouse_get_buttons](); graf_queue_frame(mx, my, editor_tile_frame(tile); ECX mx); [graf_flush_queue]();
//      sprintf(text, msg 0x2e6, filename, menu_scheme_name) (OVERFLOWS text into saved_name and the locals for long
//      names: keep the frame layout); graf_print(main, text, 0x1f4, 0x14; 5, white, black); sprintf(text, msg
//      0x2e7, world_brick_density); graf_print(.., 0x1f4, 0x14; 0x17, ..); sprintf(text, msg 0x2e2, player + 1);
//      graf_print(.., 0xc8, 0x14; 0x29, ..); help line as in editor_powerup_screen; for i < 10 (s = starts[i]):
//      sprintf(text, "%u", i + 1); tc = graf_player_text_color(i); pc = graf_player_color(i); y = map_row_to_px(s.y)
//      - 0x24; x = map_col_to_px(s.x) - 0x14; graf_print(main, text, 0x28, x; y, pc, tc); sprintf(text,
//      "teamring%u", s.team); y = row_to_px - 0x24; x = col_to_px - 0x14 (row first again);
//      [graf_draw_sequence_by_name](x, y, text; ECX = the starts pointer leftover) (team not 0/1 -> hang).
//      graf_present.
//      mbuttons & 1 -> r = [map_px_to_row](my); c = [map_px_to_col](mx) (row FIRST); [scheme_set_cell](c, r, tile);
//        ++changes (every pass while held).
//      mbuttons & 2 -> c = map_px_to_col(mx); r = map_px_to_row(my) (col first); clamp 0..w-1 / 0..h-1 (signed);
//        starts[player].x = c; .y = r; ++changes.
//      key = menu_get_key(); k = key - 2; SCAN TABLE (k > 0x139 unsigned -> nothing):
//        0x13b misc_show_help, gnw_mouse_show.   '=' '+' ++player >= 10 -> 0.   '-' '_' --player < 0 -> 9.
//        '1' '2' '3' tile = 0 / 1 / 2.   0x20 0x0d 0x09 ++tile > 2 -> 0.   '0' ++menu_editor_field > 0 -> -1 (HANG).
//        'p' 'P' editor_powerup_screen(); ++changes.   'n' 'N' strcpy(text, menu_scheme_name) (0xa0 into 0x64);
//          r = gnw_win_get_str(text, 0x1e, msg 0x2d8, 0x19; 0xb4); r != -1 -> strcpy(name, text); ++changes.
//        't' 'T' starts[player].team = team == 0 ? 1 : 0; ++changes.
//        'd' 'D' sprintf(text, "%u", density); r = get_str(text, 0x1e, msg 0x2e3, 0x19; 0xb4); r != -1 -> density =
//          atoi(text) clamped 0..100 (signed); ++changes.
//        0x06 Ctrl-F: r = misc_yes_no_box(msg 0x61, msg 0x2f8, red, 0x7fea); r == 1 -> fill every cell with tile;
//          ++changes.
//        0x02 Ctrl-B: changes ? (yes_no(0x61, 0x2e4, red, 0x7fea) == 1 -> scheme_set_default) : scheme_set_default;
//          ++changes ALWAYS.
//        0x1b 'q' 'Q': changes -> r = yes_no(msg 0x5f, msg 0x2df, white, black); r == 1 -> strcpy(text, filename);
//          r2 = get_str(text, 0x1e, msg 0x2e0, 0x19; 0xb4); r2 != -1 -> strcpy(filename, text),
//          [scheme_fix_filename](); [scheme_save](misc_data_path(filename)) (ALSO when r2 == -1). done = 1 always.
//   C. sprintf(text, msg 0x2d2, filename); r = misc_yes_no_box(text, 0, white, black); r <= 0 -> strcpy(filename,
//      saved_name) (the edited scheme stays in memory). gnw_mouse_hide. EAX = its.
// editor_menu() -> misc_load_glue_background; done = 0; LOOP: menu_flush_input; graf_restore_background;
//   editor_draw_title(); graf_print(main, msg 0x2da, v(0x32d), v(0x32a); v(0x32b), 0x7fea, black) (order 0x32b,
//   0x32a, 0x32d, msg); for i < 3: graf_print(main, msg(0x2db + i), v(0x332), v(0x32f); v(0x330) + i * v(0x331),
//   white, black) (order 0x331, 0x330, 0x32f, 0x332, msg); graf_present; key = menu_get_key(); click unless -1/-2;
//   UNSIGNED: '1' editor_edit_scheme(0); '2' editor_edit_scheme(1); 0x1b / 'Q' / 'q' done; 0x13b misc_show_help,
//   gnw_mouse_show. EAX = the last click's. Ignores EAX.
// editor_run() -> saved = team_play; team_play = 0; editor_enter(); editor_menu(); editor_leave(); team_play = saved.
//   EAX = saved. Caller: menu_main (Ctrl-E x6).
//
// RANDOMNESS (rand 0x45190a): gnw_window_create 2 per window (every box, viewer, progress, info). misc_draw_cursor 0/1
//   per call (each pass of the cursor screens). misc_load_glue_background 1. options_draw_field_preview 1 + 1-2 per
//   tile. menu_player_setup: callees (roulette 5, shuffle, ai_reset, glue, cursor, boxes) + demo 2.
// WALL CLOCK: misc_draw_cursor time(); misc_delay / misc_confirm_quit Sleep; menu_show_splash time() (7 s);
//   menu_main gnw_get_time (attract after value 0x5c s); menu_player_setup / options_match_setup gnw_get_time (the
//   start delay); menu_player_setup time() (dead but called).
// SOUND (all NO_SHADOW): click 0x14 per key (boxes, splash, menu_main, player setup, match setup, options_menu,
//   editor_menu), select 0xa, buzz 0x28, music 0x3e8 / 0x3f2, streams 0xaf0 / 0xa28.
// NETWORK (2.7, call through): menu_player_setup, options_match_setup, misc_show_info, menu_main (server / client).
//
// QUIRKS TO KEEP
//  - misc_data_path: slot ++ before use; unknown extensions dropped; the backslash kept; unchecked sprintf.
//  - Every dialog / window: 2 rands (gnw_window_create). misc_show_info unpauses the arena unconditionally.
//  - misc_draw_watermark_now overwrites world_frame_no with 0x40.
//  - misc_text_viewer: tab columns drift; the 100th picture is fatal; images drawn for rows -16..rows+15.
//  - menu_player_setup: three early returns skip campaign_end (roulette ESC, client ESC, demo); time() dead; the
//    discarded net1_get_mode; Enter ignored for the first misc_net_start_delay() s.
//  - menu_main: only "other" keys reset the Ctrl-E counter; sel survives; EAX = sel << 2 into the callees.
//  - options_match_setup: value 0x2e1 read and discarded; num computed and unused; net1_set_* offline too.
//  - options_menu: value 0x2eb discarded on line 0; item 18 unreachable; team play forces win_by_kills 0.
//  - options_draw_field_preview: a random field per TILE; the blit offsets by screen_w rows.
//  - cfg_get_info: unbounded line count; prefix (strnicmp) key match; exit(1) without cfg.ini.
//  - editor: '0' hangs (ani_find_sequence); team rings 2+ hang; quit saves even when the name dialog is cancelled;
//    Ctrl-B / 'p' always count as changes; long names overflow the frame.
//
// FOR THE FUZZ AUTHOR (mid-game snapshot)
//  - Snapshot-fuzzable (non-modal): menu_queue_key (count 0..10, beyond), menu_flush_input, misc_data_path (every
//    extension, no dot, two dots, 9+ char ext, '\\' paths, slot 0..4 / planted 7 or -1, long homes; "snd" needs the
//    file system pinned), misc_progress_title (0 / 99 / 100+ chars), misc_progress (win -1 / live; pct -5 .. 1000),
//    misc_debug_init / _reset (armed 0 / 1; settings "0".."3x.log"; mode 3 opens a file), misc_draw_cursor (plant
//    menu_cursor_next = 0xffffffff to skip time(), frame 0..count+), misc_delay(ms < 100), misc_draw_help_hint,
//    misc_team_color, misc_load_glue_background (value 0x10 1..7), misc_draw_watermark (_now) (plant text +
//    decoded 0 / 1, frame_no bit 6), misc_noop, options_draw_field_preview (menu_ms_field -1 / 0..10; cell sizes),
//    options_cycle_playtime (every ladder value, off-ladder, dir +/-), options_playtime_text, game_settings_save /
//    _restore, cfg_get_info (loaded = 1 with planted lines and count; key null / prefix / missing; out null),
//    editor_shutdown / _init / _enter / _leave / _tile_frame (field 0, types 0..2 only) / _draw_grid / _draw_title,
//    menu_show_splash(name, 0) (draws, eats one key), menu_player_setup's DEMO branch
//    (you_demo_mode 1, opt_goldman 0, menu_player_resend 0, net mode 0: non-modal, returns at once).
//  - Session replay only (modal): misc_confirm_quit (yes exits), misc_text_viewer, misc_show_info (x87), misc_help_
//    browser, misc_show_help, misc_message_box, misc_yes_no_box, misc_list_select, options_match_setup,
//    options_edit_node_name, options_show_info, options_choose_scheme, options_wait_key, options_keyboard_config,
//    options_toggle_memory (yes exits), options_menu, menu_show_splash(.., 1), intro_play, menu_main (never
//    returns), game_main, menu_player_setup (non-demo), editor_edit_powerup / _powerup_screen / _edit_scheme /
//    _menu / _run.
//  - Loops: every modal one ends only on its keys (listed per function); the client start-flag wait needs the host
//    or ESC; misc_text_viewer's fgets loop never ends on a read error without EOF. Hangs: editor field -1, team
//    rings >= 2. Divide faults: misc_text_viewer font height 0. Fatal: misc_text_viewer 100th picture, cfg_get_info
//    without cfg.ini (exit(1)), misc_confirm_quit / options_toggle_memory (deliberate exits), missing pictures /
//    sequences in the callees.
//  - value_get numbers: 0x0c, 0x0f, 0x10, 0x1c, 0x23, 0x5c, 0x64, 0xbd, 0x2b2, 0x2b3, 0x2bc..0x2be, 0x2c1, 0x2c2,
//    0x2c4, 0x2c6..0x2c9, 0x2cb, 0x2cc, 0x2ce, 0x2d0..0x2d3, 0x2da..0x2dd, 0x2df..0x2e2, 0x2e9..0x2ec, 0x316, 0x317,
//    0x32a, 0x32b, 0x32d, 0x32f..0x332.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "flow_lib.h"
#include "graf_lib.h"

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

// ---- key codes (menu_get_key / gnw_get_input) beyond FLOW_KEY_* ----
enum : int32_t {
    MENU_KEY_CTRL_B = 0x02, MENU_KEY_CTRL_E = 0x05, MENU_KEY_CTRL_F = 0x06, MENU_KEY_TAB = 0x09,
    MENU_KEY_ALT_O = 0x118, MENU_KEY_ALT_A = 0x11e,
    MENU_KEY_UP = 0x148, MENU_KEY_PGUP = 0x149, MENU_KEY_LEFT = 0x14b, MENU_KEY_RIGHT = 0x14d, MENU_KEY_DOWN = 0x150,
    MENU_KEY_PGDN = 0x151, MENU_KEY_CTRL_LEFT = 0x173, MENU_KEY_CTRL_RIGHT = 0x174,
    MENU_KEY_NET_START = 0x385,      // host -> clients: player setup START (menu_player_setup)
    MENU_KEY_NET_MATCH_START = 0x386,// host -> clients: options_match_setup START
    MENU_KEY_KEYCFG_RESET = 0x3e7,   // options_keyboard_config "defaults" button
    MENU_KEY_KEYCFG_BASE = 0x3e8,    // + k * 1000 + action: keyboard config buttons (k 0..1, action 0..5)
    MENU_KEY_POWERUP_BASE = 0x1388,  // + i (0..12): editor_powerup_screen "Modify" buttons
};

enum : uint32_t {
    MENU_KEY_QUEUE_LEN = 10,
    MENU_PATH_SLOTS = 5, MENU_PATH_LEN = 0x80,
    MENU_JOY_LOW = 30, MENU_JOY_HIGH = 70,          // menu_get_key's joystick thresholds (0..100 scale)
    MENU_VIEWER_IMGS = 100,                        // misc_text_viewer: the 100th loaded picture is fatal
    MENU_MAIN_ITEMS = 7, MENU_OPTIONS_ITEMS = 18, MENU_OPTIONS_TABLE = 19, MENU_MATCH_ITEMS = 2,
    MENU_CTRL_E_PRESSES = 6, MENU_CAMPAIGN_PRESSES = 5,
    MENU_PLAYTIME_UNLIMITED = 1001,
    MENU_WIN_COUNT_MAX = 100,
    MENU_EDITOR_POWERUPS = 13,
};

// ---- sounds (tunes_play unless noted): FLOW_SND_CLICK 0x14, FLOW_SND_BUZZ 0x28, FLOW_SND_ADVANCE 0x0a ----
enum : uint32_t {
    MENU_MUSIC_INTRO = 0x3e8, MENU_MUSIC_MAIN = 0x3f2,              // tunes_play_music
    MENU_STREAM_TITLE = 0xaf0, MENU_STREAM_QUIT = 0xa28,           // tunes_play_stream_random
};

// ---- value_get numbers ----
enum : uint32_t {
    MENU_VAL_SPLASH_SECONDS = 0x0c, MENU_VAL_HELP_ENABLED = 0x0f, MENU_VAL_GLUE_COUNT = 0x10,
    MENU_VAL_DEPTH_COUNT = 0x1c, MENU_VAL_IDLE_SECONDS = 0x5c, MENU_VAL_CONVEYOR_COUNT = 0xbd,
    MENU_VAL_BLINK_BASE = 0x2b2, MENU_VAL_BLINK_RAND = 0x2b3,
    MENU_VAL_MAIN_X = 0x2bc, MENU_VAL_MAIN_Y = 0x2bd, MENU_VAL_MAIN_DY = 0x2be,
    MENU_VAL_PS_TITLE_X = 0x2c1, MENU_VAL_PS_TITLE_Y = 0x2c2, MENU_VAL_PS_TITLE_W = 0x2c4,
    MENU_VAL_PS_X = 0x2c6, MENU_VAL_PS_Y = 0x2c7, MENU_VAL_PS_DY = 0x2c8, MENU_VAL_PS_W = 0x2c9,
    MENU_VAL_JOY_TITLE_X = 0x2cb, MENU_VAL_JOY_TITLE_Y = 0x2cc, MENU_VAL_JOY_TITLE_W = 0x2ce,
    MENU_VAL_JOY_X = 0x2d0, MENU_VAL_JOY_Y = 0x2d1, MENU_VAL_JOY_DY = 0x2d2, MENU_VAL_JOY_W = 0x2d3,
    MENU_VAL_PREVIEW_X = 0x2da, MENU_VAL_PREVIEW_Y = 0x2db, MENU_VAL_PREVIEW_COLS = 0x2dc, MENU_VAL_PREVIEW_ROWS = 0x2dd,
    MENU_VAL_MS_X = 0x2df, MENU_VAL_MS_Y = 0x2e0, MENU_VAL_MS_DY = 0x2e1, MENU_VAL_MS_W = 0x2e2,
    MENU_VAL_OPT_X = 0x2e9, MENU_VAL_OPT_Y = 0x2ea, MENU_VAL_OPT_DY = 0x2eb, MENU_VAL_OPT_W = 0x2ec,
    MENU_VAL_HINT_X = 0x316, MENU_VAL_HINT_Y = 0x317,
    MENU_VAL_ED_HEAD_X = 0x32a, MENU_VAL_ED_HEAD_Y = 0x32b, MENU_VAL_ED_HEAD_W = 0x32d,
    MENU_VAL_ED_ITEM_X = 0x32f, MENU_VAL_ED_ITEM_Y = 0x330, MENU_VAL_ED_ITEM_DY = 0x331, MENU_VAL_ED_ITEM_W = 0x332,
};

// ---- misc_get_message numbers (beyond FLOW_MSG_*) ----
enum : uint32_t {
    MENU_MSG_NO_HELP_FILES = 4, MENU_MSG_NO_HELP = 5, MENU_MSG_QUIT = 10, MENU_MSG_NO = 0x19, MENU_MSG_YES = 0x1a,
    MENU_MSG_OK = 0x1b, MENU_MSG_JOY_TITLE = 0x28, MENU_MSG_JOY_LINE = 0x29, MENU_MSG_JOY_NONE = 0x2a,
    MENU_MSG_CONFLICT = 0x2d, MENU_MSG_NEED_TWO = 0x2e, MENU_MSG_NEED_TEAMS = 0x30, MENU_MSG_PLAYERS = 0x32,
    MENU_MSG_PLAYER_LINE = 0x33, MENU_MSG_INFO_TITLE = 0x5e, MENU_MSG_PROBLEM = 0x60, MENU_MSG_WARNING = 0x61,
    MENU_MSG_FIELD_NAMES = 0x96,     // + field (-1 -> 0x95)
    MENU_MSG_WINS_UNIT = 0xd0,       // + win_by_kills
    MENU_MSG_FIELD_LINE = 0xd2, MENU_MSG_WINS_LINE = 0xd3,
    MENU_MSG_CTL_OFF = 0xdc, MENU_MSG_CTL_AI = 0xdd, MENU_MSG_CTL_KEY = 0xde, MENU_MSG_CTL_JOY = 0xdf,
    MENU_MSG_CTL_NET = 0xe0, MENU_MSG_TEAM = 0xe6,
    MENU_MSG_OPT_FIRST = 0xfa,       // options_menu lines 0xfa..0x10b
    MENU_MSG_PLAYTIME_NONE = 0x118, MENU_MSG_PLAYTIME = 0x119, MENU_MSG_NODE_NAME = 0x122,
    MENU_MSG_CONVEYOR = 0x127,       // + conveyor speed
    MENU_MSG_DEPTH = 0x13b,          // + enclosement depth
    MENU_MSG_OPT_INFO = 0x140, MENU_MSG_HELP_HINT = 0x14a,
    MENU_MSG_SHOW_INFO = 0x190,      // 0x190, 0x191, 0x195, 0x19a, 0x19b, 0x19f, 0x1a4
    MENU_MSG_HELP_FILES = 0x258, MENU_MSG_HELP_PATTERN = 0x262,
    MENU_MSG_ED_TITLE = 0x2bc, MENU_MSG_NO_SCHEMES = 0x2d0, MENU_MSG_CHOOSE_SCHEME = 0x2d1,
    MENU_MSG_ED_MAKE_CURRENT = 0x2d2, MENU_MSG_ED_NAME = 0x2d8, MENU_MSG_ED_NEWFILE = 0x2d9, MENU_MSG_ED_MENU = 0x2da,
    MENU_MSG_ED_ITEMS = 0x2db, MENU_MSG_ED_SAVE = 0x2df, MENU_MSG_ED_FILENAME = 0x2e0, MENU_MSG_ED_HELP = 0x2e1,
    MENU_MSG_ED_PLAYER = 0x2e2, MENU_MSG_ED_DENSITY_Q = 0x2e3, MENU_MSG_ED_OVERWRITE = 0x2e4, MENU_MSG_ED_FILE = 0x2e6,
    MENU_MSG_ED_DENSITY = 0x2e7, MENU_MSG_PU_TITLE = 0x2f2, MENU_MSG_PU_MODIFY = 0x2f3, MENU_MSG_PU_NAME = 0x2f4,
    MENU_MSG_PU_LINE = 0x2f5, MENU_MSG_PU_NO_OVERRIDE = 0x2f6, MENU_MSG_PU_OVERRIDE = 0x2f7, MENU_MSG_ED_FILL = 0x2f8,
    MENU_MSG_PU_BORNWITH_Q = 0x2fa, MENU_MSG_PU_FORBID_Q = 0x2fc, MENU_MSG_PU_HAS_OVERRIDE_Q = 0x2fe,
    MENU_MSG_PU_OVERRIDE_Q = 0x300, MENU_MSG_POWERUP_NAMES = 0x352,  // + i (0..12)
    MENU_MSG_KEYCFG_TITLE = 0x44c, MENU_MSG_PRESS_KEY = 0x451, MENU_MSG_KEYCFG_BUTTON = 0x456,
    MENU_MSG_KEYCFG_ACTIONS = 0x460, MENU_MSG_KEYCFG_DEFAULTS = 0x46a, MENU_MSG_KEYCFG_RESET_DONE = 0x46b,
    MENU_MSG_KEYCFG_KEY = 0x474, MENU_MSG_MEMORY = 0x528,              // 0x528..0x52b questions, 0x52d / 0x52e restart
};

// String literals (addresses only): misc_data_path 0x458ebe "NM: '%s' --> ", 0x458f7c "'%s'\n", extensions 0x458ecc
// "plt" / 0x458ee6 "but" / 0x458eea "ani" / 0x458f04 "ali" / 0x458f15 "snd" / 0x458f34 "hds" / 0x458f38 "cds" /
// 0x458f3c "res" / 0x458f4d "cam" / 0x458f5e "sch", dirs 0x458ed0 "data/res" / 0x458eee "data/ani" / 0x458f19
// "data/sound" / 0x458f62 "data/schemes", formats 0x458ed9 "%s/%s/%s.pcx" / 0x458ef7 .ani / 0x458f08 .ali / 0x458f24
// .rss / 0x458f40 .res / 0x458f51 .cam / 0x458f6f .sch, 0x458f31 "rb". misc.c: 0x458fad "rt", 0x458fb0 "misc.c",
// 0x45910d "%d%%", 0x459112 " ", 0x459114 "<IMG", 0x459119 "%s.plt", 0x459120 "numimgs >= maximgs", 0x459133 "unable
// to open file:", 0x459148 "\x18", 0x45914a "\x19", 0x45914c "Page \x18", 0x459153 "Page \x19", 0x45915a "Done",
// 0x45915f "wt", 0x459162 "cursor1", 0x45916a "glue%u.plt". options.c: 0x458ad9 "field%u.plt", 0x458ae5 "options.c",
// 0x458aef "solid", 0x458af5 "brick", 0x458afb "tile %u %s", 0x458b06 "%u", 0x458b09 "?", 0x458b0b "*.SCH", 0x458b11
// "%s: %s", 0x458b18 "modifying key%u, offset %u\n". cfg: 0x4592be "cfg.ini", 0x4592c6 "MBCFG", 0x4592cc "rt",
// 0x4592cf "cfg_get_info: no cfg.ini file (CHCFG=='%s')". editor: 0x4580c0 "tile %d blank", 0x4580ce "tile %d solid",
// 0x4580dc "tile %d brick", 0x4580ea "%u", 0x4580ed "%d", 0x4580f0 "teamring%u". menus: 0x45a8cc "%s.plt", 0x45a915
// "iplogo", 0x45a91c "hslogo", 0x45a923 "title", 0x45a929 "Mainmenu:  Current memory usage:  %u (audio is %u)\n",
// 0x45a95d "mainmenu.plt", 0x45a96a "bomb trigger green", 0x45a97d "V1.0", 0x45a982 "credits.bm".

#pragma pack(push, 1)

// misc_text_viewer's picture record (0x20 bytes; 100 mem_calloc'd per call, a local pointer only).
struct menu_viewer_img {
    char name[0x14];         // +0x00 strncpy 0x13 (byte 0x13 stays 0): names >= 19 chars are loaded, never matched
    uint8_t* pic;            // +0x14 graf_load_picture's (mem_free'd at the end); 0 -> the record is reused
    int32_t w;               // +0x18 graf_load_picture out
    int32_t h;               // +0x1c
};
static_assert(sizeof(menu_viewer_img) == 0x20, "viewer img");
static_assert(offsetof(menu_viewer_img, pic) == 0x14, "viewer img pic");

// A scheme start (12 bytes; menu_scheme_starts[10], heap) -- the layout of hook/rw_scheme.cpp's SchemeStart.
struct menu_scheme_start {
    int32_t x;               // +0 column
    int32_t y;               // +4 row
    int32_t team;            // +8 0 / 1 (the editor's 't'); "teamring%u" -- 2+ hangs ani_find_sequence
};
static_assert(sizeof(menu_scheme_start) == 0xc, "scheme start");

// editor_edit_scheme's frame (0x118 bytes from ebp-0x118): text overflows UPWARD into saved_name and the locals --
// a transcription that wants the overflow bit-for-bit keeps this layout (as rw_scheme.cpp's LoadFrame / SaveFrame).
struct menu_editor_frame {
    int32_t save_name_r;     // -0x118 gnw_win_get_str (quit: file name)
    int32_t save_yn;         // -0x114 misc_yes_no_box (save?)
    int32_t fill_col;        // -0x110
    int32_t fill_row;        // -0x10c
    int32_t density_r;       // -0x108 gnw_win_get_str ('D')
    int32_t team_new;        // -0x104
    int32_t name_r;          // -0x100 gnw_win_get_str ('N')
    uint32_t k;              // -0xfc  key - 2 (the scan-table index)
    int32_t col;             // -0xf8  right click
    int32_t row;             // -0xf4
    char text[0x64];         // -0xf0
    char saved_name[0x64];   // -0x8c  flow_scheme_filename on entry
    int32_t is_new;          // -0x28
    int32_t changes;         // -0x24
    int32_t done;            // -0x20
    int32_t key;             // -0x1c  (also Ctrl-F / Ctrl-B answers)
    int32_t i;               // -0x18
    int32_t tile;            // -0x14  0 blank, 1 solid, 2 brick
    int32_t player;          // -0x10  0..9
    int32_t mx;              // -0xc
    int32_t my;              // -8
    uint32_t mbuttons;       // -4     bit 0 left (paint), bit 1 right (move the start)
};
static_assert(sizeof(menu_editor_frame) == 0x118, "editor frame");
static_assert(offsetof(menu_editor_frame, text) == 0x118 - 0xf0, "editor text");
static_assert(offsetof(menu_editor_frame, is_new) == 0x118 - 0x28, "editor is_new");

#pragma pack(pop)

// ---- input ----
#define menu_key_queue            ((int32_t*)0x460174)       // [10] keys queued by menu_queue_key (net replay)
#define menu_key_count            G(int32_t, 0x46019c)       // queued; 0 by menu_flush_input

// ---- paths / cfg ----
#define menu_path_buf             ((char*)0x460268)          // [5][0x80] misc_data_path results (valid for 5 calls)
#define menu_path_slot            G(int32_t, 0x4604e8)       // ++ before use (the first result goes to slot 1)
#define menu_hdhome               ((char*)0x4649a0)          // cfg "hdhome" (game_init_timing)
#define menu_cdhome               ((char*)0x464a80)          // cfg "cdhome"
#define menu_debug_setting        ((char*)0x464a04)          // cfg "debug": "<mode>[logfile]"
#define menu_cfg_loaded           G(int32_t, 0x460c04)       // cfg_get_info read cfg.ini
#define menu_cfg_count            G(int32_t, 0x460c08)       // lines read (unbounded)
#define menu_cfg_lines            ((char(*)[0x64])0x460cd4)  // [count][0x64]: room for 25 lines (..0x461698),
                                                             // no bound check
#define menu_cfg_bar_char         G(char, 0x460c0c)          // replaces the first '|' of each line (if tilde_char)
#define menu_cfg_tilde_char       G(char, 0x460c70)          // != 0: replaces the first '~' of each line

// ---- misc.c ----
#define menu_progress_title       ((char*)0x45bc5c)          // [0x64] initially "Completion"
#define menu_progress_win         G(int32_t, 0x45bcc0)       // -1 none (initially -1)
#define menu_debug_armed          G(int32_t, 0x45bcd4)       // 1: misc_debug_init still to run (initially 1)
#define menu_debug_pending        G(int32_t, 0x460264)       // = rw_misc_game.cpp debug_pending
#define menu_cursor_frame         G(int32_t, 0x460559)       // UNALIGNED: cursor1 blink state (0 rest)
#define menu_cursor_next          G(uint32_t, 0x46055d)      // UNALIGNED: time() of the next blink (unsigned compare)
#define menu_net_resends          G(int32_t, 0x464950)       // misc_show_info's ratio numerator (net1_service ++)
#define menu_net_sent             G(int32_t, 0x46495c)       //   denominator (net1_send ++)
#define menu_watermark            ((char*)0x45bf06)          // [0xae] licensee text, EMPTY in retail (atbash)
#define menu_watermark_decoded    G(int32_t, 0x464af8)
#define menu_col_7d4a             G(uint8_t, 0x49d0da)       // rgb555_to_index[0x7d4a]: team 1, help errors

// ---- menus ----
#define menu_idle_time            G(uint32_t, 0x464934)      // gnw_get_time of menu_main's last real key
#define menu_saved_levelno        G(int32_t, 0x4646b8)       // opt_levelno kept across the attract demo
#define menu_saved_team_play      G(int32_t, 0x4646b0)       // opt_team_play kept across the attract demo
#define menu_player_resend        G(int32_t, 0x460244)       // set by menu_request_player_resend (2.7)
#define menu_stats_demos          G(int32_t, 0x4642d8)       // = flow_stats_session[15]: attract demos

// ---- options ----
#define menu_ms_wins              G(int32_t, 0x45e0b4)       // options_match_setup's points to win (1..100)
#define menu_ms_field             G(int32_t, 0x45e0b8)       // its field (-1 random); options_draw_field_preview
#define menu_playtime_text        ((char*)0x45e0bc)          // options_playtime_text's buffer
#define menu_saved_settings       ((int32_t*)0x45ed7c)       // [8] game_settings_save / _restore
#define menu_opt_random_start     G(int32_t, 0x464ae8)       // = flow_opt_random_start
#define menu_opt_modemport        G(int32_t, 0x464970)
#define menu_opt_modembaud        G(int32_t, 0x46482c)
#define menu_opt_modemirq         G(int32_t, 0x4648b8)
#define menu_opt_modemdial        ((char*)0x464830)          // [0x88]
#define menu_opt_netprotocol      G(int32_t, 0x464828)
#define menu_opt_smallmemory      G(int32_t, 0x464824)       // = you_opt_smallmemory
#define menu_keydefs              ((int32_t(*)[10])0x4645bc) // [2][10] scancodes (6 used per set) = you_keydefs
#define menu_key_names            ((const char* const*)0x45b914) // [0x59] scancode names (keyboard config)

// ---- scheme (rw_scheme.cpp) ----
#define menu_editor_field         G(int32_t, 0x45b7b8)       // "tile %d ..." field: 0, or -1 after '0' (HANG)
#define menu_scheme_name          ((char*)0x464700)          // [0xa0]
#define menu_scheme_override      ((int32_t*)0x4646c4)       // [15] (13 used)
#define menu_scheme_has_override  ((int32_t*)0x464764)       // [15]
#define menu_scheme_bornwith      ((int32_t*)0x4647a4)       // [15]
#define menu_scheme_forbidden     ((int32_t*)0x4647e0)       // [15] writable alias of you_powerup_forbidden
#define menu_scheme_starts        G(menu_scheme_start*, 0x46481c) // [10] heap

// Reused from the other headers: flow_scheme_filename, flow_opt_levelno, flow_opt_num_to_win, flow_game_state,
// flow_goldman_winner, flow_campaign_active, flow_stats_session, flow_main_window, flow_col_*; you_demo_mode,
// you_opt_team_play, you_opt_win_by_kills, you_opt_goldman, you_opt_assign_keyboards, you_opt_lost_net_revert_ai,
// you_key_state; bomb_opt_conveyor_speed, bomb_opt_diseases_destroyable; flow_opt_stomped_detonate,
// flow_opt_enclosement_depth, flow_opt_disable_music; world_opt_playtime, world_frame_no, world_brick_density,
// map_arena_w / _h, map_cell_w / _h; graf_screen_w / _h, graf_main_window, graf_text_*_proc.
//
// Function signatures (watcall; results in eax; [s] = stack args, callee pops):
//   menu_get_key() (input.cpp)  menu_queue_key(k) -> k  menu_flush_input()  misc_data_path(name) -> path
//   misc_confirm_quit()  misc_progress_title(s)  misc_progress(pct)  misc_text_viewer(fname)  misc_debug_init()
//   misc_debug_reset()  misc_draw_cursor(x, y)  misc_delay(ms) -> ms / 100  misc_show_info() (x87)
//   misc_draw_help_hint()  misc_team_color(team) -> colour  misc_help_browser(pattern)  misc_show_help()
//   misc_message_box(l1, l2, colour, outline)  misc_yes_no_box(l1, l2, colour, outline) -> 1 / 0
//   misc_list_select(title, list, count, cb; [x, y, colour]) -> index / -1  misc_load_glue_background()
//   misc_draw_watermark()  misc_draw_watermark_now()  misc_noop()
//   options_draw_field_preview()  options_match_setup()  options_edit_node_name()  options_show_info()
//   options_choose_scheme()  options_cycle_playtime(dir)  options_playtime_text() -> text  options_wait_key(name) ->
//   scancode  options_keyboard_config()  options_toggle_memory()  options_menu()  game_settings_save()
//   game_settings_restore()  cfg_get_info(key, out) -> 0 / 1
//   menu_player_setup()  menu_show_splash(name, wait)  intro_play()  menu_main() (never returns)  game_main()
//   editor_shutdown()  editor_init()  editor_enter()  editor_leave()  editor_tile_frame(type) -> frameno
//   editor_draw_grid()  editor_draw_title()  editor_edit_powerup(i)  editor_powerup_screen()
//   editor_edit_scheme(is_new)  editor_menu()  editor_run()
