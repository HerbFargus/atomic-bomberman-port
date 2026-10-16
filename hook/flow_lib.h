// flow_lib.h -- shared description of BM95's match frame and flow: the arena loop (arena_play) and its per-frame
// ticker (arena_frame), the round setup (match_start), the closing-in walls and brick regrowth, the campaign stage
// flow (campaign.c's second half), the session stats file, the gold-man roulette wheel, the one-off game init and
// two debug helpers, so every transcription of these 25 functions (23 transcribed + 2 x87 helpers) uses the same
// names. Builds on ai_lib.h (which brings you_lib.h, bomb_lib.h, world_lib.h).
//   campaign  campaign_end 0x401312, campaign_next_stage 0x40133f, campaign_start_stage 0x40151b, campaign_choose
//             0x4015c6, campaign_check_stage_end 0x4016da, campaign_reset_clear_timer 0x40179f (ends 0x4017be)
//   stats     stats_save 0x40200c, stats_init 0x402150 (ends 0x4021a8)
//   roulette  roulette_shutdown 0x40334e, roulette_init 0x403363, roulette_slot_x 0x403382 (x87), roulette_slot_y
//             0x40341f (x87), roulette_run 0x4034bc (1.5 KB), roulette_get_result 0x403a9c (ends 0x403abe)
//   match     match_net_abort 0x4108e1, game_init_timing 0x41095a (MISNAMED: the game's one-off init), match_start
//             0x410b6e (ends 0x410ebf), match_server_bailed 0x42a015 (ends 0x42a088)
//   arena     arena_regrow_bricks 0x426704, arena_enclose 0x426818 (1 KB, ends 0x426c4c), arena_set_paused 0x42a16f,
//             arena_frame 0x42a191, arena_play 0x42a3f6 (3.2 KB, ends 0x42b060)
//   debug     debug_list_anims 0x42a325, debug_hex_dump 0x446710 (netdrv library code, ends 0x4467da)
//   NOT HERE  menu_show_splash 0x42a088 sits between match_server_bailed and arena_set_paused (menu code).
// Each function ends where the next "=== " header starts (`python tools/disrange.py <start> <end>` over the ranges
// above). x87: ONLY roulette_slot_x (fild/fmul/fdivr/fstp 0x4033a6-0x403413, calls x87_cos, x87_round) and
// roulette_slot_y (0x403443-0x4034b0, x87_sin, x87_round) -- checked: no other f* mnemonic in any range. No jump
// tables (no `jmp dword ptr [...]`): every switch is a compare chain. No `call reg` / `call [mem]` in the code.
// INDIRECT CALLERS (function pointers handed to GNW / the exit list):
//   arena_frame is a GNW TICKER: arena_play gnw_add_ticker(0x42a191) after the first match_start and
//     gnw_remove_ticker(0x42a191) on the way out. It has NO direct caller: GNW's process_bk (run by every
//     gnw_get_input pass, and by misc_delay, menu_get_key, the modal boxes ...) calls it, unless GNW is paused /
//     tickers are off (0x4a37ac / 0x4a37c4). So ONE ARENA FRAME = ONE gnw_get_input PASS, wherever that pass is.
//   match_net_abort is the GNW focus callback: game_init_timing gnw_set_focus_func(0x4108e1); GNW calls it with
//     EAX = 0 when the game loses focus (no direct caller).
//   stats_save (stats_init), roulette_shutdown (roulette_init): misc_register_deinit exit handlers.
//   debug_hex_dump: no caller and no pointer anywhere in the EXE (dead code).
//
// WHAT IT IS
//  - game_state (world_game_state 0x464a68) drives the flow: 0 playing, 1 match won (back to the menus), 2 quit /
//    abort (ESC, Ctrl-Q, lost host, ...), 10 campaign complete. arena_play loops while it is 0.
//  - A MATCH = arena_play: menu_player_setup (controls, the secret campaign picker, the roulette, start shuffle,
//    ai_reset, ... and campaign_end at its end, which puts campaign_stage_index back to -1), then ROUNDS until
//    game_state != 0. A ROUND = match_start (field, map, power-ups, players, clock) + arena frames until the round
//    ends + a results screen (which may call match_start again for the next round).
//  - arena_paused (world_arena_paused 0x4646ac) makes arena_frame return at once; everything modal pauses it first
//    (match_start, the round end, F1 help, message boxes elsewhere: 0x412932, 0x413d66, 0x413fab, ...).
//  - Campaign (campaign_active = world_campaign_active 0x46489c, set by campaign_choose, cleared at arena_play's
//    entry): stages from the .CAM table (flow_campaign_stage, hook/rw_campaign_data.cpp). Each round is a stage:
//    match_start -> campaign_next_stage (++index, load its scheme / level, show its name) and campaign_start_stage
//    (stage AIs, aliens). Per frame campaign_check_stage_end sets campaign_stage_result: 1 cleared (no aliens for
//    > 2 * value 0x19 * mspf ms), 2 failed: no human alive -> the index is DECREMENTED so the next match_start
//    replays the stage; but clock <= 1 s left sets 2 WITHOUT the decrement (a time-out moves on to the next stage). arena_play sees the result and calls match_start; past the last stage
//    campaign_next_stage sets game_state = 10.
//  - The enclosure (arena_enclose): when the clock gets within (value 0x65 - 5) s of the end, a SOLID wall walks
//    the arena's border in a clockwise spiral, one cell per 250 ms of WALL time (gnw_get_time), killing / removing
//    what is on the cell; rings go inward until 2 * opt_enclosement_depth rings are done.
//  - Regrowth (arena_regrow_bricks, when value 0x154 + field != 0): every that-many seconds of wall time, one
//    random free BLANK cell becomes BRICK.
//  - The roulette (roulette_run, menu_player_setup, local games only): the previous match's winner spins a wheel
//    of 6 power-ups; the pick (roulette_result) is given to the gold man (you_goldman_winner) at every round start
//    of the next match by you_reset_round (via roulette_get_result).
//  - Stats: 100 dword counters for this session (flow_stats_session 0x46429c) and lifetime totals
//    (flow_stats_totals 0x46442c, loaded from bmstats.dat at startup); at exit stats_save adds the session into
//    the totals and writes bmstats.dat (binary) and bmstats.txt (text, the first 19 counters).
//
// PER-FRAME CYCLE -- arena_frame() (ticker; EAX ignored; paused -> return, EAX = the entry EAX)
//   now = [gnw_get_time](); frame_ms = now - frame_last_time; frame_last_time = now;
//   value_get(0x1f) < frame_ms (UNSIGNED: a clock going backwards also caps) -> frame_ms = value_get(0x1f) (2nd call)
//   [net1_get_mode]() == 1 && [net1_get_host_node]() == 0 -> game_state = 2; match_server_bailed()  (the host is
//     gone: a modal box INSIDE the ticker; the frame then carries on)
//   [net1_receive]; ++frame_no
//   [clock_update_draw]; [graf_restore_background]; [map_blit_dirty]; [extra_update_draw]; [bombs_update_early];
//   [power_update_draw]; [sound_update]; [flame_update_draw]; arena_enclose(); [you_update_all];
//   campaign_active -> campaign_check_stage_end(); [bombs_update_late];
//   HURRY: r = [clock_get_remaining](); r < value_get(0x65) && (value_get(0x65) - 5 < clock_get_remaining() (2nd
//     call)) -> hurry_played == 0 -> hurry_played = 1, [tunes_play](0xa8c); seq = [ani_find_sequence]("hurry");
//     frame = [ani_seqno_to_frameno](seq, 0); frame_no & 4 -> [graf_queue_frame](screen_w / 2, screen_h / 2,
//     frame) (signed halves: (v - (v >> 31)) >> 1). Call order: remaining, value_get, value_get, remaining.
//   [misc_draw_watermark]; [graf_remap_debug_draw]; [net1_receive]; [sound_update]; [graf_present];
//   [net1_service]. EAX = net1_service's.
//   NO rand here directly (the callees roll). Sound: hurry, and everything the callees play -> NO_SHADOW.
//   frame_last_time is set by arena_play only once per match (after the first match_start): the first frame of
//   every later round sees the whole results-screen gap, capped to value 0x1f.
//
// arena_play() -- THE MATCH LOOP (modal; stack: name [ebp-0x88] 0x6c bytes, text [ebp-0xf4] 0x64 bytes)
//   A. campaign_active = 0; arena_set_paused(1); 100 x [net1_service]; [tunes_play_music](0x3fc);
//      [menu_player_setup](); game_state != 0 -> RETURN (EAX = menu_player_setup's; still paused, no ticker).
//   B. match_start(); [gnw_add_ticker](0x42a191 arena_frame); arena_set_paused(0); frame_last_time =
//      [gnw_get_time](); flow_auto_continue = 0.
//   C. LOOP (C..K while game_state == 0): flow_round_aborted = 0; key = [gnw_get_input]() (runs ONE arena_frame).
//      Keys (UNSIGNED compares; -1 / -2 are no key):
//        0x1b ESC / 0x0d Enter: you_demo_mode -> goldman_winner = -1, game_state = 2 (else nothing: ESC does NOT
//                 quit a match).
//        0x11 Ctrl-Q: goldman_winner = -1, game_state = 2.
//        0x13b F1: net mode 0 -> arena_set_paused(1); [misc_show_help](); arena_set_paused(0).
//        0x144 F10: [misc_get_kwd]() && campaign_active -> campaign_stage_result = 1 (skip the stage). Then net mode
//                 != 1 -> flow_round_aborted = 1; [net1_send_round_abort](1); [net1_service].
//        0x111 Alt-W: flow_auto_continue = 1 (results screens continue by themselves after 6 s; kept for the match).
//        0x04 Ctrl-D: [misc_debug_reset]().   0x01 Ctrl-A: misc_get_kwd() -> debug_list_anims().
//        0x12 Ctrl-R: misc_get_kwd() -> [graf_remap_window_toggle]().   0x131 Alt-N: [net1_write_netstats]().
//        0x120 Alt-D: [misc_show_info]().
//   D. [you_get_alive_count]() <= 1 -> [clock_stop]() (every pass; in a campaign it returns 2: never).
//   E. campaign_active: campaign_stage_result != 0 -> arena_set_paused(1); result == 2 ->
//      [misc_message_box](msg 0x4d8, msg 0x4dd, red, white) (messages fetched 0x4dd first); match_start();
//      arena_set_paused(0). -> K (whatever game_state is). (A campaign never reaches F..J.)
//   F. Round over? flow_round_aborted || [you_get_alive_humans]() <= 1 || [clock_expired]() (the last only when the
//      first two fail) -- else -> K. you_demo_mode -> EXIT2 (attract mode: no results, no match-state send).
//   G. [tunes_play_music](0x46a); arena_set_paused(1); [strcpy](name, "Error..."); w = [you_find_winner](name).
//      w == -1 (draw): [menu_show_splash]("draw", 0); [tunes_play_stream_random](0x6a4); WAIT(0x388, no bail call);
//        [graf_clear_target]; [graf_present]; [graf_restore_palette]. game_state != 0 -> K.
//   H. RESULTS: [graf_load_to_target]([misc_data_path]("results.plt")); win = -1.
//      !flow_round_aborted: [sprintf](text, msg 0x1e, name); [graf_print](main_window, text, value 0x30f, value 0x30c;
//        value 0x30d, white, black) (value_get order 0x30d, 0x30c, 0x30f); [you_award_winner](1).
//      count = 0; maxk = [you_get_kills](0); for i < 10: get_kills(i) > maxk -> maxk = get_kills(i) (called again);
//      ties = number of i < 10 with get_kills(i) == maxk.
//      team play: for t < 2: for i < 10: [you_get_control](i, &ctl, 0); ctl != 0 && [you_get_team](i) == t ->
//        ++count; sprintf(text, msg 0x26, t + 1, [you_get_points](i)) (points first, then the message);
//        graf_print(main_window, text, value 0x314, value 0x311; value 0x312 + t * value 0x313, [misc_team_color](t),
//        black) (order: team_color, 0x313, 0x312, 0x311, 0x314); you_get_points(i) >= opt_num_to_win -> win = t;
//        NEXT TEAM (only the team's FIRST player is listed and tested; count counts teams).
//      else: for i < 10: you_get_control(i, &ctl, 0); ctl != 0 -> ++count; sprintf(text, msg 0x1f, i + 1, points,
//        kills) (call order kills, points, message); graf_print(main_window, text, value 0x314, value 0x311; value
//        0x312 + i * value 0x313, [graf_player_color](i), [graf_player_text_color](i)) (order: text_color,
//        player_color, 0x313, 0x312, 0x311, 0x314); opt_win_by_kills ? (maxk >= opt_num_to_win && ties == 1 &&
//        get_kills(i) == maxk -> win = i) : (get_points(i) >= opt_num_to_win -> win = i) (the LAST such i).
//      [graf_present]().
//   I. win != -1: net mode 0 -> opt_goldman ? (team play ? goldman_winner = (you_get_team(win) != 0 ? 2 : 0) :
//        goldman_winner = win) : goldman_winner = -1; net mode != 0 -> goldman_winner = -1.
//        [tunes_play_stream_random](0x7d0); [misc_delay](1500) (runs tickers: arena paused); text = opt_win_by_kills ?
//        sprintf(msg 0x24, win + 1) : sprintf(msg 0x23, name); graf_print(main_window, text, value 0x323, value
//        0x320; value 0x321, colour 0x2bff, black) (order 0x321, 0x320, 0x323); graf_present.
//      win == -1: sprintf(text, msg (0x78 + opt_win_by_kills), opt_num_to_win); graf_print(..., value 0x323, value
//        0x320; value 0x321, grey 0x5294, black); graf_present.
//      WAIT(0x387, with match_server_bailed). game_state != 0 -> K.
//   J. win != -1: sprintf(text, team play ? "team%u" : "victory%u", win); menu_show_splash(text, 0); misc_delay(3000);
//        game_state = 1; [menu_flush_input]; graf_clear_target; graf_present; graf_restore_palette.
//      win == -1: count < 2 -> misc_message_box(msg 0x5f, msg 0x2f, red, colour 0x7fea) (0x2f fetched first),
//        game_state = 2; else match_start(); arena_set_paused(0) (NEXT ROUND).
//   K. game_state == 0 -> C. Else [net1_send_match_state](game_state); 10 x { net1_service; misc_delay(100) }.
//   EXIT2: [graf_remap_window_close]; [clock_stop]; [gnw_remove_ticker](0x42a191). EAX = gnw_remove_ticker's.
//   WAIT(advance_key, bail): t0 = gnw_get_time(); done = 0; menu_flush_input; loop { net1_service; key =
//     [menu_get_key](); key != -1 && != -2 -> [tunes_play](0x14) (click); net mode 1 && net1_get_host_node() == 0 ->
//     (bail: match_server_bailed()); key = 0x1b. ([you_no_humans]() || flow_auto_continue) && gnw_get_time() > t0 +
//     6000 (unsigned) -> key = 0x0d. SIGNED switch: 0x1b -> game_state = 2, done. -2 / 0x0d / 0x20 -> net mode 1 ->
//     tunes_play(0x28) (a client can't advance); else now = gnw_get_time(); now < t0 -> t0 = now;
//     [misc_net_start_delay]() * 1000 + t0 < now -> ADVANCE. advance_key (0x388 / 0x387: the host's "advance" sent
//     through menu_get_key's replay queue) -> ADVANCE. ADVANCE: tunes_play(0xa); done; net mode 2 ->
//     [net1_send_key](advance_key); net1_service. } until done.  (The draw wait does NOT call match_server_bailed.)
//   rand: none directly (match_start / menu_player_setup / the frames roll). Wall clock: gnw_get_time in both waits
//   (6 s auto-continue, the start delay) and every frame. Sounds -> NO_SHADOW. Net: sends above. Modal -> only
//   checkable by SESSION REPLAY.
//
// match_start() -- ROUND SETUP (stack: text [ebp-0x74])
//   1. arena_set_paused(1); campaign_next_stage(); game_state == 10 -> return (EAX = campaign_next_stage's).
//   2. Net mode 1 (client): current_field = -1; menu_flush_input; while current_field == -1 (set by the host's level
//      message): net1_service; key = menu_get_key(); key == 0x1b -> goldman_winner = -1, game_state = 2, RETURN
//      (EAX 0x1b, still paused, mouse not hidden). MODAL.
//      Else: opt_levelno >= 0 -> current_field = opt_levelno; else up to 200 x { n = value_get(0x23) > 1 ?
//      value_get(0x23) (2nd call) : 1; current_field = rand() % n; value_get(0x47e + current_field) != 0 -> stop }
//      (all 200 fail -> the last roll stays). Net mode 2: 10 x { misc_delay(100); net1_service }; [net1_send_level].
//   3. net mode 0 -> [tunes_reload_list_3]. ++flow_stats_session[1] (rounds); [net1_clear_ready];
//      [graf_target_background]; [map_generate]; sprintf(text, "field%u.plt", current_field);
//      [graf_load_field_bitmap](misc_data_path(text)); [map_draw_all]; [graf_target_window];
//      [graf_restore_background]; graf_present; [bombs_reset]; [flame_clear]; [power_clear]; [you_reset_round];
//      [power_distribute]; [extra_setup_level]; campaign_start_stage(); hurry_played = 0.
//   4. game_state != 0 (a client's ESC in map_generate / power_distribute) -> [gnw_mouse_hide]; return.
//   5. Net mode 2 (host): [misc_progress_title](msg 0x136); [time](&t0); loop { time(&t); pct = (t - t0) * 8,
//      > 99 -> 99; [misc_progress](pct); net1_service; misc_delay(100); key = gnw_get_input(); click unless -1/-2;
//      key == 0x1b -> goldman_winner = -1, game_state = 2, break; [net1_all_clients_ready]() -> break }.
//      misc_progress(100); [net1_send_go]; net1_service; [extra_clear_loaded].  (WALL CLOCK: time().)
//   6. Net mode 1: [net1_clear_go]; misc_delay(1000); loop { net1_service; [net1_send_ready]; net1_service;
//      misc_delay(100); key = gnw_get_input(); click unless -1/-2; 0x1b -> goldman_winner = -1, game_state = 2,
//      break; [net1_get_go]() -> break }.
//   7. (also after an ESC in 5 / 6) opt_disable_game_music -> [tunes_stop_music] else [tunes_play_wave_tune];
//      [clock_set_limit](opt_playtime); [clock_reset]; [clock_start]; gnw_mouse_hide. EAX = gnw_mouse_hide's.
//   Leaves the arena PAUSED: the caller (arena_play) unpauses. rand: field roll 1..200 (only opt_levelno < 0, not on
//   a client) + map_generate / power_distribute / you_reset_round / campaign_start_stage. NO_SHADOW.
//
// arena_enclose() -- THE CLOSING WALLS (state: flow_enclose 0x462230.., flow_enclose_active 0x45be9c, initially 1)
//   interval = 250.
//   1. [you_get_alive_count]() <= 1 -> return (EAX = its).
//   2. net mode != 1 && value_get(0x154 + current_field) != 0 -> arena_regrow_bricks().
//   3. value_get(0x65) - 5 < [clock_get_remaining]() (value_get first) -> (not closing time) active != 0 -> active = 0,
//      x = 0, y = 0, ring = 0, dir = 1 (E). (active starts 1, so the first early frame of the first round resets.)
//      Else (closing time) active == 0 -> sound = rand() % 3; active = 1; next_time = gnw_get_time();
//      [extra_remove_warps_trampolines]().  (A round that starts inside the window keeps the stale x/y/dir/ring.)
//   4. active == 0 -> return. 2 * opt_enclosement_depth <= ring -> return (EAX = 2 * depth).
//   5. PREVIEW (AI danger): (px, py, pd, pr) = (x, y, dir, ring); v = value_get(0x38e) * 10 + 100; for i = 0;
//      value_get(0x38e) > i (re-read each pass); ++i: STEP(px, py, pd, pr) (lap end with 2 * depth <= pr -> break);
//      [bombs_influence_set](nx, ny, v); v -= 10; (px, py) = (nx, ny).
//   6. REAL: steps = 5; loop { now = gnw_get_time(); next_time + 250 >= now (SIGNED) -> return (EAX = next_time +
//      250); --steps <= 0 -> return (EAX 1: at most 4 cells per frame); next_time += 250;
//      [tunes_play_exact](0x8c + sound); [map_set_cell_redraw](x, y, SOLID);
//      PLAYERS: k = 100; do { p = [you_local_player_at_cell](x, y); p && p->control != 4 -> [you_kill](p, -1); }
//        while (p && --k > 0)  (an invulnerable or airborne player is found again: up to 100 you_kill calls, each
//        with its rand and net send; a control-4 player can't be returned by the local lookup).
//      POWERS: k = 100; do { pw = [power_at](x, y); pw -> [power_remove](pw) } while (pw && --k > 0).
//      BOMBS: k = 100; do { b = [bomb_at](x, y); b -> opt_stomped_bombs_detonate ? ([bombs_queue_explode](b, -1),
//        BREAK: one bomb queued, it stays on the cell) : [bomb_free](b) } while (b && --k > 0).
//      FLAMES: k = 100; do { f = [flame_at](x, y); f -> [flame_remove](f) } while (f && --k > 0).
//      STEP on the globals (lap end with 2 * depth <= ring -> return, EAX 2 * depth, with dir ALREADY advanced and
//      x/y not); (x, y) = (nx, ny). }
//   STEP(x, y, dir, ring): (nx, ny) = (x + dx[dir], y + dy[dir]) (world_dir_dx/_dy, N E S W); inside = nx < arena_w -
//     ring && ny < arena_h - ring && nx >= ring && ny >= ring (signed; tested in that order); !inside -> dir =
//     (dir + 1) & 3; dir == 1 -> (2 * depth <= ring -> LAP END) ; ++ring, ++x, ++y; (nx, ny) = (x, y) (THE CURRENT
//     cell, or the diagonal one after a lap: a turn does not move).
//   THE SPIRAL: ring 0 starts at (0, 0) heading E: (0,0) .. (w-1,0), (w-1,0) AGAIN (the turn), (w-1,1) .. (w-1,h-1),
//     again, (w-2,h-1) .. (0,h-1), again, (0,h-2) .. (0,0) (re-closed), then the lap turn moves to (1,1) heading E
//     for ring 1 -- every corner is closed twice (a wasted 250 ms tick that kills again). The influence preview
//     walks the same path from the current cell (its first cell is the NEXT one after the current).
//   rand: 1 (sound, at the start) + you_kill's per call + arena_regrow_bricks'. Wall clock: next_time / now
//   (gnw_get_time): the pace is real time, catch-up up to 4 cells a frame. NO_SHADOW (tunes_play_exact, you_kill).
//   Net: you_kill / power_remove sends.
//
// arena_regrow_bricks() -- net mode 1 -> return (EAX 1). secs = value_get(0x154 + current_field); now =
//   gnw_get_time(); now - flow_regrow_last_time <= secs * 1000 (UNSIGNED) -> return (EAX = secs * 1000). Else
//   flow_regrow_last_time = now (never reset: 0 at load, so the first call regrows at once); up to 100 tries: c =
//   rand() % arena_w; r = rand() % arena_h; [map_cell](c, r) == BLANK && ![power_at](c, r) && ![bomb_at](c, r) &&
//   [you_cell_clear_of_players](c, r, value_get(0x2b7)) (value_get only when the earlier tests pass) ->
//   [map_set_cell](c, r, BRICK); [net1_send_map_set](c, r, 2); return (EAX = its). 100 failures: EAX 99.
//   rand: 2 per try. Static/heap: map cells (background redraw). Net: map_set. No sound.
//
// WHO CALLS WHOM (args: watcall EAX, EDX, EBX, ECX, then stack, callee pops; EAX at every return; [] = outside).
// Colours are bytes of rgb555_to_index (0x495390 + rgb): white 0x7fff (0x49d38f), black 0 (0x495390), red 0x5000
// (0x49a390), 0x7fea (0x49d37a), 0x2bff (0x497f8f), grey 0x5294 (0x49a624). misc_message_box(line1, line2, ebx
// colour, ecx colour): modal, both strings from misc_get_message unless noted -- the edx message is fetched FIRST.
//  ---- campaign ----
//   campaign_end() -> campaign_active -> [aliens_stop](); campaign_stage_index = -1. EAX = the entry EAX either way
//     (aliens_stop leaves it). Caller: the end of menu_player_setup (0x411cea) -- so every campaign starts at -1.
//   campaign_next_stage() (stack: text [ebp-0x74]) -> !campaign_active -> return (entry EAX).
//     [misc_load_valuelst](); ++campaign_stage_index; index >= campaign_stage_count (signed) -> misc_message_box(msg
//     0x4c4, msg 0x4c9, red, white); game_state = 10; return (EAX = message box's).
//     s = &campaign_stages[index]; [strcpy](flow_scheme_filename, s->scheme); opt_levelno = s->levelno;
//     [scheme_load_current](); sprintf(text, msg 0x4d3, s) (the record pointer = its name, for %s);
//     misc_message_box(msg 0x4ce, text, white, black). opt_random_start == 0 -> return (EAX = message box's).
//     Else 200 x { a = rand() % 10; b = rand() % 10; a != b -> xor-swap you_start_x[a]/[b] (three xors), then
//     you_start_y[a]/[b] } (EAX 199) -- the same shuffle as you_shuffle_start_positions. rand: 400 or 0.
//     MODAL (message boxes) -> NO_SHADOW. Caller: match_start.
//   campaign_start_stage() -> !campaign_active -> return (entry EAX). s = &campaign_stages[index] (unchecked: index
//     -1 or >= count reads outside the table); campaign_stage_result = 0; for i < 10: [player_release_ai_slot](i);
//     for i < s->ais (+0x68, signed): [player_reserve_ai_slot]() (rand: 1..100 each); [aliens_reset]();
//     [aliens_spawn_ghosts](s->ghosts, s->ghost_speed); [aliens_spawn_rovers](s->rovers, s->rover_speed). EAX =
//     aliens_spawn_rovers'. rand: reserve + spawns (2 per try). Heap: aliens. Static: players, aliens globals.
//     Caller: match_start (after extra_setup_level).
//   campaign_choose() (stack: count [ebp-4], list [ebp-8], pick [ebp-0xc]) -> path = [misc_data_path]("*.cam")
//     with EDX = &count passed THROUGH (misc_data_path keeps EDX) into list = [misc_list_files](path, &count).
//     list == 0 -> misc_message_box(msg 0x61, msg 0x4bf, red, white); return (EAX = its). Else pick =
//     [misc_list_select](msg 0x4e2, list, count, 0; 0x64, 0x64, white | 0x10000) (modal). 0 <= pick < count ->
//     [campaign_load](misc_data_path(list[pick])) (result ignored: a file that doesn't open still sets
//     campaign_active with the OLD stage count); misc_message_box(msg 0x5f, msg 0x4ba, white, black);
//     campaign_active = 1; for i < 10: player_release_ai_slot(i). Then [misc_free_list](list, count). EAX =
//     misc_free_list's. MODAL -> NO_SHADOW. Caller: menu_player_setup, local games only, after a key is pressed 5
//     times on the player setup screen (0x41187c).
//   campaign_check_stage_end() (per frame, campaign only) -> [aliens_update_all](); [clock_get_remaining]() <= 1 ->
//     result = 2. aliens_alive == 0 -> clear_timer += frame_ms; 2 * value_get(0x19) * mspf < clear_timer
//     (UNSIGNED; imul low 32 bits) -> result = 1. aliens_alive != 0 -> clear_timer = 0. Then for i < 10:
//     [you_get_control](i, &ctl [ebp-4], 0); ctl == 0 or 1 -> next; [player_is_active_alive](i) != 0 -> return (EAX
//     = 1). No live human: --campaign_stage_index; result = 2 (EAX 9, the loop counter). NOTE: runs every frame, so
//     a stage both cleared and humanless ends as 2; the decrement repeats on every frame that runs before arena_play
//     reacts (normally one). NO_SHADOW (aliens_update_all). Caller: arena_frame.
//   campaign_reset_clear_timer() -> clear_timer = 0. EAX = the entry EAX. Caller: player_update (every AI player,
//     every frame it thinks, BEFORE campaign_check_stage_end in the same frame) -- so while an AI player can think,
//     the timer never holds more than one frame_ms and the stage can't be cleared (only lost).
//  ---- stats ----
//   stats_save() (registered exit handler; stack: label [ebp-0x6c]) -> for i < 100: totals[i] += session[i];
//     f = [fopen](*(char**)0x45b7b0 "bmstats.dat", "wb"); f -> [fwrite](totals, 0x190, 1, f), [fclose](f).
//     f = fopen(*(char**)0x45b7b4 "bmstats.txt", "wt"); f == 0 -> return (EAX 0). [fprintf](f, "%s\n\n", msg
//     0x384); fprintf(f, "%s\n\n", msg 0x389); for i < 19: sprintf(label, "%s:", msg 0x38e + i); fprintf(f,
//     "%-30s %13u %13u\n", label, totals[i], session[i]); fclose(f). EAX = fclose's. NOT idempotent (adds the
//     session every call). File I/O through the game's C library (replayed in shadow checks like
//     options_save_ini): flags 0.
//   stats_init() -> f = fopen("bmstats.dat", "rb"); f -> [fread](totals, 0x190, 1, f), fclose(f) (a short file
//     leaves the rest as it was); [misc_register_deinit](stats_save). EAX = its. NO_SHADOW (registers). Caller:
//     game_init_timing (last).
//  ---- roulette ----
//   roulette_shutdown() -> nothing (EAX = entry EAX). Registered by roulette_init.
//   roulette_init() -> [misc_register_deinit](roulette_shutdown). EAX = its. NO_SHADOW. Caller: game_init_timing.
//   roulette_slot_x(pos) [x87, NASM path] -> round(value(0x3e8) + value(0x3ea) * cos(pos * value(0x3ee) * 3.1415926 *
//     2.0 / (value(0x3ec) * 6))) as int32 (x87_round, then fistp). value_get order: 0x3ee, 0x3ec, 0x3ea, 0x3e8.
//     pos * value(0x3ee) and value(0x3ec) * 6 are 32-bit integer products (fild'ed). EAX = the result; the other
//     registers saved. Pure (no writes beyond its frame).
//   roulette_slot_y(pos) [x87] -> round(value(0x3e9) - value(0x3eb) * sin(pos * value(0x3ef) * 3.1415926 * 2.0 /
//     (value(0x3ec) * 6))). value_get order: 0x3ef, 0x3ec, 0x3eb, 0x3e9. (Constants: doubles at 0x4580fc/0x458104
//     (x), 0x45810c/0x458114 (y).) So the wheel is an ellipse centred (value 0x3e8, 0x3e9), radii 0x3ea / 0x3eb,
//     N = value(0x3ec) * 6 positions per turn (value 0x3ee / 0x3ef are normally 1). Callers: roulette_run only --
//     always slot_y FIRST (edx), then slot_x (eax).
//   roulette_run() -> !opt_goldman || goldman_winner == -1 -> return (entry EAX).
//     SETUP: result = -1; dir = rand() % 2 * 2 - 1; state = 0; icons_pos = rand() % (value(0x3ec) * 6); ptr_pos =
//     rand() % (value(0x3ec) * 6) (value_get before each of these two rands); icons_spin = rand() % 20 + 20;
//     ptr_spin = rand() % 20 + icons_spin. rand: 5. [graf_target_background]; [graf_load_to_target]
//     ([misc_data_path]("roulette.plt")); [graf_target_window]; [graf_restore_background]; [graf_present];
//     [menu_flush_input]; done = 0.
//     LOOP (N = value(0x3ec) * 6 and v = N / 6 re-read at every use): graf_restore_background; [joy_poll];
//       ptr_spin > 0: for k < max(ptr_spin, 6): ptr_pos += dir; < 0 -> += N; N <= ptr_pos -> -= N; ptr_pos % v ==
//         0 -> [tunes_play](0x514) (tick, ANY state) and state == 1 -> --ptr_spin == 0 -> break.
//       icons_spin > 0: for k < max(icons_spin, 6): icons_pos -= dir; same wraps; icons_pos % v == 0 && state == 1
//         -> --icons_spin == 0 -> break. (No sound.)
//       p = icons_pos; for i < 6: [power_draw_icon](slot_x(p), slot_y(p), flow_roulette_wheel[i]); p += v; N <= p ->
//         p -= N.  seq = [ani_find_sequence]("ring"); [graf_queue_frame](slot_x(ptr_pos), slot_y(ptr_pos),
//         [ani_seqno_to_frameno](seq, 0)).
//       state == 2: [graf_print_centered_v](main_window, msg 0x316, value 0x3e8, value 0x3e9 - 0x14; white, black);
//         the same with msg (0x320 + result) at value 0x3e9, and msg 0x317 at value 0x3e9 + 0x14 (value_get 0x3e9
//         then 0x3e8, then the message, each line).
//       [misc_draw_help_hint]; graf_present.
//       icons_spin == 0 && ptr_spin == 0: result == -1 -> d = ptr_pos; d < icons_pos -> d += N; result =
//         flow_roulette_wheel[(d - icons_pos) / v]; tunes_play(result == 13 ? 0x528 : 0x51e). state = 2 (every pass).
//       key = [menu_get_key](); key != -1 && != -2 -> tunes_play(0x14). UNSIGNED switch: 0x1b -> goldman_winner =
//         -1, game_state = 2, done. 0x0d / 0x20 -> state 0 -> 1; then state == 2 -> done. 0x13b F1 -> net mode 1 ?
//         tunes_play(0x28) : [misc_show_help](). } while !done.
//     EAX = the last tunes_play(0x14)'s (every exit key clicks). Before Enter the wheel spins forever (no count
//     down in state 0); after it, the pointer and icons slow down (steps per pass = their remaining boundary
//     count, at least 6) and stop on slot boundaries. Steps are PER PASS (no frame timing): the spin speed is the
//     machine's loop speed (the port's frame pacing). Heap: graf buffers; static: roulette globals. NO_SHADOW
//     (sounds, modal). Caller: menu_player_setup (only !demo && opt_goldman && net mode 0); ESC there aborts the
//     match (game_state 2).
//   roulette_get_result() -> EAX = roulette_result (via a local). Caller: you_reset_round (0 <= r < 15 -> ++powers[r]
//     of the gold man). The result survives into later matches when the roulette doesn't run (0 at load).
//  ---- match ----
//   match_net_abort(focused) -> focused != 0 -> return (EAX = focused). net mode 0 -> return (EAX 0). game_state =
//     2; net mode 2 -> [net1_send_key](0x1b); [net1_send_match_state](game_state); 10 x { [net1_service];
//     [misc_delay](100) } (misc_delay runs the tickers: arena_frame plays on if not paused). EAX 9. NO_SHADOW.
//     GNW focus callback.
//   game_init_timing() -> MISNAMED (no timing is measured: no rdtsc, no calibration loop): [time](&t) ->
//     [srand](t) (WALL CLOCK seed); [gnw_win_set_minimized_title]("Atomic Bomberman"); [gnw_set_focus_func]
//     (match_net_abort); [gnw_db_init](0, 0, "", 0); [cfg_get_info]("hdhome", 0x4649a0), ("cdhome", 0x464a80),
//     ("debug", 0x464a04); [misc_debug_init]; [misc_init]; [graf_init]; [options_first_run]; [joy_initonce];
//     [ani_load_all]; [tunes_init]; [you_init]; [ai_init]; [map_init]; [bombs_init]; [power_init]; [extra_init];
//     [flame_init]; [scheme_init]; roulette_init; [clock_init]; [net1_init]; [editor_init]; [aliens_init];
//     [campaign_init]; time(&t2) -> srand(t2) AGAIN (the seed is the second time()); opts from value_get:
//     0x464990 = v(0x78) (diseases destroyable), 0x464988 = v(0x79) (never read), you_cure_flag = v(0x7a),
//     you_disease_copy = v(0x7b), you_cure_chance = v(0x7c), you_cure_odds = v(0x7d) > 1 ? v(0x7d) (2nd call) : 1,
//     opt_enclosement_depth = v(0x1b), opt_conveyor_speed = 1, opt_stomped_bombs_detonate = v(0x2e),
//     opt_random_start = v(0x28), opt_num_to_win = v(0x136), opt_assign_keyboards = v(0x0e), opt_playtime = v(0x64);
//     [options_init] (options.ini overrides those); [gnw_debug_print]("sizeof(OBJ) = %u\n", 0x98) (cdecl);
//     ms_per_frame = 1000 / value_get(0x1e) (idiv; 0 faults); goldman_winner = -1; stats_init(). EAX = its.
//     Machine/time dependence: ONLY the two time() seeds. Once at startup (session replay). NO_SHADOW.
//   match_server_bailed() -> flow_match_bailed_shown != 0 -> return (entry EAX). shown = 1; arena_set_paused(1);
//     [gnw_mouse_show]; [clock_stop]; misc_message_box(msg 0x5f, msg 0x6f, red, colour 0x7fea); [gnw_mouse_hide];
//     arena_set_paused(0). EAX 0. QUIRK: it UNPAUSES unconditionally -- called from arena_play's results wait it
//     lets arena_frame run (and draw) behind the results screen. shown is cleared by other code (0x42b0f3,
//     0x42b4a2). MODAL -> NO_SHADOW. Callers: arena_frame, arena_play's results wait, options_match_setup, 0x4112c9.
//  ---- arena ----
//   arena_set_paused(v) -> arena_paused = v; EAX = v. Flags 0.
//   arena_frame, arena_play, arena_enclose, arena_regrow_bricks, match_start: see above.
//  ---- debug ----
//   debug_list_anims() (stack: list {count [ebp-0x14], names [ebp-0x10]}, text [ebp-0x78]) -> arena_set_paused(1);
//     [ani_list_sequences](&list, 0); sprintf(text, msg 0x14, count); [misc_list_select](text, names, count, 0;
//     0x64, 0x64, white | 0x10000) (modal; the pick is stored and unused); f = fopen("anims.lst", "wt"); f -> for
//     i < count: fprintf(f, "%s\n", names[i]); fclose(f). [misc_strlist_free](&list); arena_set_paused(0). EAX 0.
//     NO_SHADOW (modal). Caller: arena_play (Ctrl-A with KWD).
//   debug_hex_dump(data, len) [netdrv library; dead code] -> prologue `push 0x20; call __CHK` (Watcom stack probe,
//     callee pops 4) and saves ebx, ecx, esi, edi, ebp -- NOT EDX (clobbered: its low byte is the last data byte
//     read, and netdrv_printf is cdecl -- EDX is whatever the last call left). off = 0; while len != 0:
//     [netdrv_printf]("%04X: ", off) (cdecl, caller pops); for n = 0; n != len && n != 16: printf("%02X ",
//     data[n]); printf("-- "); for n = 0; n != len && n != 16: c = data[n]; c == '\n' || c == '\r' ? printf("*")
//     : printf("%c", c); printf("\n"); data += n; len -= n; off += n. Then printf("\n"). EAX = the last printf's.
//     (len is unsigned in effect: a negative len prints until it reaches 0 -- 4 G bytes.)
//
// RANDOMNESS (rand 0x45190a)
//   campaign_next_stage: 400 (random start) or 0. campaign_start_stage: player_reserve_ai_slot 1..100 per AI +
//   aliens_spawn_* (2 per try). campaign_check_stage_end: aliens_update_all's. roulette_run: 5 at setup, none in
//   the loop. match_start: field 1..200 (local / host, opt_levelno < 0) + map_generate, power_distribute,
//   you_reset_round(none), campaign_start_stage. arena_enclose: 1 when closing starts + you_kill (1 per call).
//   arena_regrow_bricks: 2 per try (<= 200). arena_frame: none directly. game_init_timing: srand(time()) twice.
// WALL CLOCK / MACHINE DEPENDENCE (all must be replayed or pinned): game_init_timing's time() seeds; match_start's
//   host progress (time()); arena_frame's frame_ms (gnw_get_time, capped at value 0x1f) -- every per-frame
//   distance / timer in the game scales with it; arena_enclose's 250 ms cell pace and arena_regrow_bricks'
//   interval (gnw_get_time, NOT frame time: they depend on real time even at a fixed frame count); arena_play's
//   6 s auto-continue and start delay; roulette_run's spin (per loop pass); misc_delay everywhere.
// NETWORK: arena_frame (receive / service, the lost-host check), arena_play (round abort, match state, advance
//   keys 0x387 / 0x388), match_start (level, ready / go handshakes -- modal waits), match_net_abort, arena_regrow
//   (map_set), arena_enclose via you_kill / power_remove.
//
// QUIRKS TO KEEP (bit-for-bit)
//  - Unsigned compares: frame_ms cap, the clear timer, the regrow interval, the 6 s auto-continue (gnw_get_time() >
//    t0 + 6000); signed: the enclose pace (next_time + 250 >= now), the WAIT key switch, the stage index test.
//  - arena_play's main key switch is unsigned (no-key -1 / -2 fall through), the waits' switch is signed (-2, a
//    click, advances like Enter but without the click sound).
//  - arena_enclose: corners and the lap's last cell are closed twice; a lap end returns with dir advanced; the bomb
//    loop stops after queueing ONE bomb (detonate mode) but frees up to 100 (free mode); the player loop can call
//    you_kill 100 times on an invulnerable / airborne player; the enclose state is reset only by an early frame
//    (remaining > value 0x65 - 5) while active.
//  - campaign_check_stage_end decrements the stage index on EVERY frame without a live human, and not at all on a
//    time-out (result 2 from the clock: the campaign advances anyway).
//  - campaign_choose sets campaign_active even when campaign_load fails.
//  - arena_play lists only the first player of each team, takes the LAST qualifying player as the winner, maps a
//    team winner to goldman 0 / 2, and resets flow_round_aborted at the top of every pass.
//  - match_start continues to the music / clock after a host or client ESC (no game_state re-test there).
//  - roulette: the pointer ticks (sound 0x514) on every slot boundary in every state; the result is computed once
//    (result == -1) but state = 2 is stored every pass once both stopped.
//  - match_server_bailed unpauses unconditionally.
//
// FOR THE FUZZ AUTHOR (mid-game snapshot)
//  - Fuzzable without UI: campaign_end, campaign_start_stage (campaign_active 1, a stage table with index in range,
//    ais / rovers / ghosts small), campaign_check_stage_end (aliens list valid; aliens_alive 0 / > 0; clear_timer
//    around 2 * value 0x19 * mspf and >= 0x80000000; clock remaining 0 / 1 / 2 / no limit; humans (control 2/3/4)
//    alive / dead / none; AI-only), campaign_reset_clear_timer, roulette_shutdown, roulette_get_result,
//    arena_set_paused, arena_regrow_bricks (net mode 0 / 1, value 0x154 + field, regrow_last_time vs now, grids
//    full / empty, players near), arena_enclose (alive count <= 1 / > 1 / campaign; remaining above / inside the
//    window; active 0 / 1; ring vs 2 * depth; x / y / dir at corners and lap ends; next_time far behind (4 cells) /
//    ahead; players on the cell: alive, invulnerable (invuln_ms), airborne (action 5..7), dying, control 4, several;
//    power-ups, several bombs (opt_stomped_bombs_detonate 0 / 1), flames on the cell), stats_save (file I/O),
//    debug_hex_dump (lengths 0, 1, 15, 16, 17, 33; bytes '\n' / '\r'; the print hook null).
//  - gnw_get_time: arena_enclose / arena_regrow_bricks read it -- a shadow pair straddling a 250 ms boundary (or the
//    regrow interval) differs: plant next_time / regrow_last_time far from now, or pin the clock.
//  - Session replay only (modal loops / one-off): arena_play (ends: game_state != 0 -- Ctrl-Q, the results waits,
//    lost host, campaign done; or a demo round's end), arena_frame (ticker; per-frame, NO_SHADOW, best checked in
//    replays), match_start (net waits end on ESC or the host's level / go / all-ready), roulette_run (ends on ESC,
//    or Enter / Space once stopped), campaign_next_stage / campaign_choose / match_server_bailed (message boxes:
//    Enter / ESC / Space), debug_list_anims (list box), match_net_abort (net only), game_init_timing / stats_init /
//    roulette_init (startup).
//  - Divide faults: value 0x3ec == 0 (roulette: % N, / v), value 0x1e == 0 (game_init_timing), arena_w / arena_h 0
//    (regrow). Loops that never end: none here beyond the modal ones (the enclose loops are bounded).
//  - FATAL paths: none directly (the callees' missing-sequence fatals: "hurry", "ring", power icons).
//  - value_get numbers: 0x0e, 0x19, 0x1b, 0x1e, 0x1f, 0x23, 0x28, 0x2e, 0x64, 0x65, 0x78..0x7d, 0x136,
//    0x154 + field, 0x2b7, 0x30c..0x30f, 0x311..0x314, 0x320, 0x321, 0x323, 0x38e, 0x3e8..0x3ef, 0x47e + field.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "ai_lib.h"

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

// ---- game_state (world_game_state) ----
enum : int32_t {
    FLOW_STATE_PLAYING = 0,
    FLOW_STATE_MATCH_WON = 1,        // arena_play after the victory splash: back to the menus
    FLOW_STATE_QUIT = 2,             // ESC / Ctrl-Q / lost host / not enough players / client waits' ESC
    FLOW_STATE_CAMPAIGN_DONE = 10,   // campaign_next_stage past the last stage
};

// ---- campaign_stage_result (ai_lib.h campaign_stage_result) ----
enum : int32_t { FLOW_STAGE_RUNNING = 0, FLOW_STAGE_CLEARED = 1, FLOW_STAGE_FAILED = 2 };

// ---- roulette state (flow_roulette.state) ----
enum : int32_t { FLOW_ROULETTE_SPINNING = 0, FLOW_ROULETTE_STOPPING = 1, FLOW_ROULETTE_STOPPED = 2 };

// ---- key codes (gnw / menu_get_key) ----
enum : int32_t {
    FLOW_KEY_NONE = -1, FLOW_KEY_CLICK = -2,
    FLOW_KEY_CTRL_A = 0x01, FLOW_KEY_CTRL_D = 0x04, FLOW_KEY_ENTER = 0x0d, FLOW_KEY_CTRL_Q = 0x11,
    FLOW_KEY_CTRL_R = 0x12, FLOW_KEY_ESC = 0x1b, FLOW_KEY_SPACE = 0x20,
    FLOW_KEY_ALT_W = 0x111, FLOW_KEY_ALT_D = 0x120, FLOW_KEY_ALT_N = 0x131, FLOW_KEY_F1 = 0x13b, FLOW_KEY_F10 = 0x144,
    FLOW_KEY_NET_ADVANCE_RESULTS = 0x387,   // host -> clients: leave the results screen
    FLOW_KEY_NET_ADVANCE_DRAW = 0x388,      // host -> clients: leave the draw screen
};

enum : uint32_t {
    FLOW_NET_SERVICE_START = 100,    // arena_play's net1_service calls before the music
    FLOW_END_SERVICE_PASSES = 10,    // { net1_service; misc_delay(100) } at the end (arena_play, match_net_abort)
    FLOW_AUTO_CONTINUE_MS = 6000,    // 0x1770: results / draw waits continue alone (no humans / Alt-W)
    FLOW_WIN_DELAY_MS = 1500,        // 0x5dc before the winner text
    FLOW_SPLASH_DELAY_MS = 3000,     // 0xbb8 after the victory splash
    FLOW_FIELD_TRIES = 200,          // match_start's random field rolls
    FLOW_HOST_WAIT_DELAY = 100,      // misc_delay per pass in the net waits
    FLOW_CLIENT_GO_DELAY = 1000,     // the client's misc_delay before its ready loop
    FLOW_PROGRESS_SCALE = 8,         // host wait: percent = elapsed seconds * 8, capped 99
    FLOW_ENCLOSE_STEP_MS = 250,      // 0xfa: one closed cell per 250 ms of gnw_get_time
    FLOW_ENCLOSE_STEPS = 5,          // the step counter: at most 4 cells per frame
    FLOW_ENCLOSE_SOUNDS = 3,         // rand() % 3 picks the closing sound
    FLOW_ENCLOSE_SOUND_BASE = 0x8c,  // tunes_play_exact(0x8c + sound)
    FLOW_ENCLOSE_WINDOW = 5,         // closing starts when remaining <= value 0x65 - 5
    FLOW_ENCLOSE_LOOKUPS = 100,      // per cell: players / powers / bombs / flames lookups at most
    FLOW_ENCLOSE_PREVIEW_BASE = 100, // influence = value 0x38e * 10 + 100, -10 per previewed cell
    FLOW_REGROW_TRIES = 100,
    FLOW_ROULETTE_SLOTS = 6,
    FLOW_ROULETTE_SPIN_MIN = 20,     // icons_spin = rand % 20 + 20; ptr_spin = rand % 20 + icons_spin
    FLOW_ROULETTE_MIN_STEPS = 6,     // steps per pass = max(spin, 6)
    FLOW_STATS_COUNT = 100,          // dwords per stats array (0x190 bytes)
    FLOW_STATS_PRINTED = 19,         // bmstats.txt lines (messages 0x38e + i)
    FLOW_CAMPAIGN_STAGE_SIZE = 0x70,
    FLOW_START_SHUFFLES = 200,       // campaign_next_stage's random-start swaps
};

// ---- sounds (tunes_play unless noted) ----
enum : uint32_t {
    FLOW_SND_CLICK = 0x14,           // any key in the waits / roulette / net waits
    FLOW_SND_BUZZ = 0x28,            // refused (client can't advance, F1 on a client in the roulette)
    FLOW_SND_ADVANCE = 0x0a,         // leaving a results / draw screen
    FLOW_SND_HURRY = 0xa8c,          // arena_frame, once per round
    FLOW_SND_ROULETTE_TICK = 0x514,
    FLOW_SND_ROULETTE_WIN = 0x51e, FLOW_SND_ROULETTE_CLOG = 0x528,
    FLOW_MUSIC_SETUP = 0x3fc,        // tunes_play_music at arena_play's start
    FLOW_MUSIC_ROUND_END = 0x46a,    // tunes_play_music when a round ends
    FLOW_STREAM_DRAW = 0x6a4, FLOW_STREAM_WIN = 0x7d0,   // tunes_play_stream_random
};

// ---- value_get numbers ----
enum : uint32_t {
    FLOW_VAL_ASSIGN_KEYBOARDS = 0x0e,
    FLOW_VAL_ENCLOSE_DEPTH = 0x1b,   // opt_enclosement_depth default (2 * this rings)
    FLOW_VAL_NOMINAL_FPS = 0x1e,     // ms_per_frame = 1000 / this
    FLOW_VAL_MAX_FRAME_MS = 0x1f,
    FLOW_VAL_FIELD_COUNT = 0x23,     // random field = rand() % max(this, 1)
    FLOW_VAL_RANDOM_START = 0x28,
    FLOW_VAL_STOMPED_DETONATE = 0x2e,
    FLOW_VAL_PLAYTIME = 0x64,
    FLOW_VAL_HURRY_SECONDS = 0x65,   // hurry window (value - 5, value); enclosure from value - 5 down
    FLOW_VAL_DISEASES_DESTROYABLE = 0x78, FLOW_VAL_UNUSED_79 = 0x79, FLOW_VAL_CURE_FLAG = 0x7a,
    FLOW_VAL_DISEASE_COPY = 0x7b, FLOW_VAL_CURE_CHANCE = 0x7c, FLOW_VAL_CURE_ODDS = 0x7d,
    FLOW_VAL_NUM_TO_WIN = 0x136,
    FLOW_VAL_REGROW_SECONDS = 0x154, // + current_field: 0 = no regrowth
    FLOW_VAL_REGROW_CLEAR = 0x2b7,   // you_cell_clear_of_players distance for a regrown brick
    FLOW_VAL_RESULTS_TITLE_X = 0x30c, FLOW_VAL_RESULTS_TITLE_Y = 0x30d, FLOW_VAL_RESULTS_TITLE_W = 0x30f,
    FLOW_VAL_RESULTS_X = 0x311, FLOW_VAL_RESULTS_Y = 0x312, FLOW_VAL_RESULTS_DY = 0x313, FLOW_VAL_RESULTS_W = 0x314,
    FLOW_VAL_WINNER_X = 0x320, FLOW_VAL_WINNER_Y = 0x321, FLOW_VAL_WINNER_W = 0x323,
    FLOW_VAL_ENCLOSE_PREVIEW = 0x38e,// cells of AI danger marked ahead of the wall
    FLOW_VAL_WHEEL_CX = 0x3e8, FLOW_VAL_WHEEL_CY = 0x3e9, FLOW_VAL_WHEEL_RX = 0x3ea, FLOW_VAL_WHEEL_RY = 0x3eb,
    FLOW_VAL_WHEEL_SLOT = 0x3ec,     // positions per slot (N = 6 * this per turn)
    FLOW_VAL_WHEEL_FX = 0x3ee, FLOW_VAL_WHEEL_FY = 0x3ef,
    FLOW_VAL_FIELD_ALLOWED = 0x47e,  // + field: != 0 -> the random roll may pick it
};

// ---- misc_get_message numbers ----
enum : uint32_t {
    FLOW_MSG_ANIM_LIST = 0x14, FLOW_MSG_RESULTS_TITLE = 0x1e, FLOW_MSG_PLAYER_LINE = 0x1f,
    FLOW_MSG_WINNER_NAME = 0x23, FLOW_MSG_WINNER_KILLS = 0x24, FLOW_MSG_TEAM_LINE = 0x26, FLOW_MSG_NEED_PLAYERS = 0x2f,
    FLOW_MSG_BOX_TITLE = 0x5f, FLOW_MSG_NO_CAMPAIGNS_TITLE = 0x61, FLOW_MSG_SERVER_BAILED = 0x6f,
    FLOW_MSG_NEED_TO_WIN = 0x78,     // + opt_win_by_kills
    FLOW_MSG_WAITING_CLIENTS = 0x136,
    FLOW_MSG_ROULETTE_1 = 0x316, FLOW_MSG_ROULETTE_2 = 0x317, FLOW_MSG_POWER_NAMES = 0x320,   // + result
    FLOW_MSG_STATS_1 = 0x384, FLOW_MSG_STATS_2 = 0x389, FLOW_MSG_STATS_LABELS = 0x38e,         // + i (19)
    FLOW_MSG_CAMPAIGN_LOADED = 0x4ba, FLOW_MSG_NO_CAMPAIGNS = 0x4bf, FLOW_MSG_CAMPAIGN_DONE_1 = 0x4c4,
    FLOW_MSG_CAMPAIGN_DONE_2 = 0x4c9, FLOW_MSG_STAGE_1 = 0x4ce, FLOW_MSG_STAGE_FMT = 0x4d3,
    FLOW_MSG_STAGE_FAILED_1 = 0x4d8, FLOW_MSG_STAGE_FAILED_2 = 0x4dd, FLOW_MSG_CHOOSE_CAMPAIGN = 0x4e2,
};

// String literals (addresses only): 0x45805f "*.cam", 0x45809c "wb", 0x45809f "wt", 0x4580a2 "%s\n\n", 0x4580a7
// "%s:", 0x4580ab "%-30s %13u %13u\n", 0x4580bc "rb", 0x458084 "bmstats.dat" / 0x458090 "bmstats.txt" (through the
// pointers at 0x45b7b0 / 0x45b7b4), 0x45811c "roulette.plt", 0x458129 "ring", 0x458e34 "Atomic Bomberman",
// 0x458e45 "", 0x458e46 "hdhome", 0x458e4d "cdhome", 0x458e54 "debug", 0x458e5a "sizeof(OBJ) = %u\n", 0x458e6c
// "field%u.plt", 0x45a8cc "%s.plt" (menu_show_splash), 0x45a8d3 "hurry", 0x45a8d9 "wt", 0x45a8dc "anims.lst",
// 0x45a8e6 "%s\n", 0x45a8ea "Error...", 0x45a8f3 "draw", 0x45a8f8 "results.plt", 0x45a904 "team%u", 0x45a90b
// "victory%u", 0x45af0c "%04X: ", 0x45af13 "%02X ", 0x45af19 "-- ", 0x45af1d "*", 0x45af1f "%c", 0x45af22 "\n".

#pragma pack(push, 1)

// A campaign stage (0x70 bytes, mem_calloc'd table) -- the layout of hook/rw_campaign_data.cpp's CampaignStage.
// A .CAM line: -C,name,levelno,scheme,rovers,rover speed,ghosts,ghost speed,AIs,AI difficulty
struct flow_campaign_stage {
    char name[0x32];         // +0x00 strncpy 0x32 (may be unterminated); campaign_next_stage's "%s"
    uint8_t pad0[2];         // +0x32
    int32_t levelno;         // +0x34 -> opt_levelno (match_start: >= 0 picks that field)
    char scheme[0x1e];       // +0x38 -> flow_scheme_filename (strcpy: unterminated runs on)
    uint8_t pad1[2];         // +0x56
    int32_t rovers;          // +0x58 aliens_spawn_rovers count
    int32_t rover_speed;     // +0x5c
    int32_t ghosts;          // +0x60 aliens_spawn_ghosts count (spawned FIRST)
    int32_t ghost_speed;     // +0x64
    int32_t ais;             // +0x68 player_reserve_ai_slot calls
    int32_t ai_difficulty;   // +0x6c not read by the flow
};
static_assert(sizeof(flow_campaign_stage) == 0x70, "campaign stage");
static_assert(offsetof(flow_campaign_stage, levelno) == 0x34, "stage levelno");
static_assert(offsetof(flow_campaign_stage, scheme) == 0x38, "stage scheme");
static_assert(offsetof(flow_campaign_stage, rovers) == 0x58, "stage rovers");
static_assert(offsetof(flow_campaign_stage, ghosts) == 0x60, "stage ghosts");
static_assert(offsetof(flow_campaign_stage, ais) == 0x68, "stage ais");

// The roulette's state (0x45e024..0x45e03f, static).
struct flow_roulette_state {
    int32_t icons_pos;       // +0x00 0x45e024 the icon ring's position (0..N-1), moves -dir per step
    int32_t dir;             // +0x04 0x45e028 +1 / -1 (rand % 2 * 2 - 1)
    int32_t result;          // +0x08 0x45e02c the power type won, -1 while spinning (roulette_get_result)
    int32_t icons_spin;      // +0x0c 0x45e030 slot boundaries left for the icons once stopping (rand % 20 + 20)
    int32_t state;           // +0x10 0x45e034 FLOW_ROULETTE_*
    int32_t ptr_pos;         // +0x14 0x45e038 the pointer ("ring") position, moves +dir per step
    int32_t ptr_spin;        // +0x18 0x45e03c boundaries left for the pointer (rand % 20 + icons_spin)
};
static_assert(sizeof(flow_roulette_state) == 0x1c, "roulette state");

// The enclosure's state (0x462230..0x462247, static; plus flow_enclose_active 0x45be9c).
struct flow_enclose_state {
    int32_t x;               // +0x00 0x462230 the next cell to close (column)
    int32_t y;               // +0x04 0x462234 (row)
    int32_t dir;             // +0x08 0x462238 0..3 (N E S W), 1 after a reset; a lap ends on the turn to 1
    uint32_t next_time;      // +0x0c 0x46223c gnw_get_time of the last close (+= 250 per close); compared SIGNED
    int32_t ring;            // +0x10 0x462240 rings done (the spiral's inset)
    int32_t sound;           // +0x14 0x462244 rand() % 3 at the start: tunes_play_exact(0x8c + this)
};
static_assert(sizeof(flow_enclose_state) == 0x18, "enclose state");
static_assert(offsetof(flow_enclose_state, ring) == 0x10, "enclose ring");

#pragma pack(pop)

// ---- campaign.c's globals ----
#define flow_campaign_stages      G(flow_campaign_stage*, 0x45e010) // [count] (campaign_load)
#define flow_campaign_stage_count G(int32_t, 0x45e014)
#define flow_campaign_loaded      G(int32_t, 0x45e018)       // 1 after a load, 0 when the file didn't open
#define flow_campaign_stage_index G(int32_t, 0x4648b0)       // -1 none (campaign_end); ++ per stage; -- on failure
#define flow_campaign_active      G(int32_t, 0x46489c)       // = world_campaign_active
// campaign_stage_result (0x464894) and campaign_clear_timer (0x4646c0): ai_lib.h.
#define flow_scheme_filename      ((char*)0x4648c4)          // scheme file name (strcpy'd from the stage)
#define flow_opt_levelno          G(int32_t, 0x464998)       // options levelno: >= 0 fixed field, < 0 random
                                                             // (= tunes_lib.h tunes_levelno)

// ---- stats ----
#define flow_stats_session        ((int32_t*)0x46429c)       // [100] this session: [0] matches (menu_player_setup),
                                                             // [1] rounds (match_start), [4] bombs placed, [5]
                                                             // deaths, [6] AI deaths, [7] bricks, [8] steps, [0x11] /
                                                             // [0x12] pending explodes (bomb_lib.h / you_lib.h)
#define flow_stats_totals         ((int32_t*)0x46442c)       // [100] lifetime (bmstats.dat), += session at exit
#define flow_stats_dat_name       G(const char*, 0x45b7b0)   // -> "bmstats.dat"
#define flow_stats_txt_name       G(const char*, 0x45b7b4)   // -> "bmstats.txt"

// ---- roulette ----
#define flow_roulette             G(flow_roulette_state, 0x45e024)
#define flow_roulette_result      G(int32_t, 0x45e02c)       // roulette_result
#define flow_roulette_wheel       ((const int32_t*)0x45b7bc) // [6] 0 bomb, 1 flame, 3 kicker, 8 goldflame, 4 skate,
                                                             // 13 clog
#define flow_goldman_winner       G(int32_t, 0x46492c)       // = you_goldman_winner: -1 none (roulette_run skips)

// ---- match / arena ----
#define flow_game_state           G(int32_t, 0x464a68)       // = world_game_state (FLOW_STATE_*)
#define flow_arena_paused         G(int32_t, 0x4646ac)       // = world_arena_paused
#define flow_match_bailed_shown   G(int32_t, 0x4646bc)       // match_server_bailed's box shown once
#define flow_auto_continue        G(int32_t, 0x4646b4)       // Alt-W: results waits continue alone (arena_play: 0
                                                             // per match)
#define flow_round_aborted        G(int32_t, 0x464aec)       // F10 (and net msg 0x26): round over, no title / award;
                                                             // 0 at every arena_play pass
#define flow_hurry_played         G(int32_t, 0x464984)       // = world_hurry_played (match_start: 0)
#define flow_opt_num_to_win       G(int32_t, 0x464a7c)       // opt_num_to_win (points or kills)
#define flow_opt_enclosement_depth G(int32_t, 0x464974)      // rings = 2 * this
#define flow_opt_stomped_detonate G(int32_t, 0x464940)       // enclosure: 1 queue the bomb, 0 free it
#define flow_opt_disable_music    G(int32_t, 0x4648c0)       // match_start: tunes_stop_music instead of the tune
#define flow_opt_random_start     G(int32_t, 0x464ae8)       // = you_opt_random_start
#define flow_unused_v79           G(int32_t, 0x464988)       // game_init_timing: value 0x79, never read
#define flow_regrow_last_time     G(uint32_t, 0x464978)      // gnw_get_time of the last regrowth (never reset)
#define flow_enclose              G(flow_enclose_state, 0x462230)
#define flow_enclose_active       G(int32_t, 0x45be9c)       // 1 closing (DATA: initially 1 -> the first early frame
                                                             // resets the state)
#define flow_stats_rounds         G(int32_t, 0x4642a0)       // = flow_stats_session[1]
#define flow_main_window          G(int32_t, 0x464ae4)       // = you_main_window (graf_print's window)
#define flow_net_mode             G(int32_t, 0x460058)       // = world_net_mode (read via net1_get_mode)

// ---- colours: rgb555_to_index (world_rgb555_to_index) bytes, read zero-extended ----
#define flow_col_black            G(uint8_t, 0x495390)       // [0]
#define flow_col_white            G(uint8_t, 0x49d38f)       // [0x7fff]
#define flow_col_red              G(uint8_t, 0x49a390)       // [0x5000]
#define flow_col_7fea             G(uint8_t, 0x49d37a)       // [0x7fea] message box colour (bailed / need players)
#define flow_col_winner           G(uint8_t, 0x497f8f)       // [0x2bff] winner text
#define flow_col_grey             G(uint8_t, 0x49a624)       // [0x5294] "need N to win" text

// Reused from the other headers: world_frame_ms / _no / _last_time, world_ms_per_frame, world_current_field,
// world_screen_w / _h, world_dir_dx / _dy, map_arena_w / _h, MAP_CELL_*, you_players, you_start_x / _y,
// you_opt_team_play, you_opt_win_by_kills, you_opt_goldman, you_demo_mode, you_cure_* / you_disease_copy,
// bomb_opt_conveyor_speed, bomb_opt_diseases_destroyable, aliens_alive, campaign_clear_timer, campaign_stage_result.
//
// Function signatures (watcall; results in eax):
//   campaign_end()  campaign_next_stage()  campaign_start_stage()  campaign_choose()  campaign_check_stage_end()
//   campaign_reset_clear_timer()  stats_save()  stats_init()  roulette_shutdown()  roulette_init()
//   roulette_slot_x(pos) -> px (x87)  roulette_slot_y(pos) -> py (x87)  roulette_run()  roulette_get_result() -> type
//   match_net_abort(focused)  game_init_timing()  match_start()  match_server_bailed()  arena_regrow_bricks()
//   arena_enclose()  arena_set_paused(v) -> v  arena_frame()  arena_play()  debug_list_anims()
//   debug_hex_dump(const uint8_t* data, uint32_t len) (EDX not preserved)
// Outside callees (addresses in game_api.h): aliens_stop, aliens_reset, aliens_spawn_ghosts / _rovers,
// aliens_update_all, misc_load_valuelst, strcpy, scheme_load_current, sprintf / fprintf / gnw_debug_print /
// netdrv_printf (cdecl), misc_get_message, misc_message_box, misc_data_path, misc_list_files, misc_list_select,
// misc_free_list, campaign_load, player_release_ai_slot, player_reserve_ai_slot, player_is_active_alive,
// you_get_control, you_get_team, you_get_points, you_get_kills, you_find_winner, you_award_winner,
// you_get_alive_count, you_get_alive_humans, you_no_humans, you_local_player_at_cell, you_kill,
// you_cell_clear_of_players, you_update_all, you_reset_round, clock_* , value_get, rand, srand, time, fopen, fread,
// fwrite, fclose, misc_register_deinit, graf_* (target_background / _window, load_to_target, restore_background,
// present, queue_frame, print, print_centered_v, clear_target, restore_palette, load_field_bitmap,
// remap_debug_draw, remap_window_toggle / _close, player_color, player_text_color), power_draw_icon, power_at,
// power_remove, bomb_at, bomb_free, bombs_queue_explode, bombs_influence_set, bombs_reset, bombs_update_early /
// _late, flame_at, flame_remove, flame_clear, flame_update_draw, power_clear, power_distribute, power_update_draw,
// map_cell, map_set_cell, map_set_cell_redraw, map_generate, map_draw_all, map_blit_dirty, extra_update_draw,
// extra_setup_level, extra_clear_loaded, extra_remove_warps_trampolines, ani_find_sequence, ani_seqno_to_frameno,
// ani_list_sequences, misc_strlist_free, tunes_play, tunes_play_exact, tunes_play_music, tunes_play_stream_random,
// tunes_stop_music, tunes_play_wave_tune, tunes_reload_list_3, sound_update, joy_poll, menu_get_key,
// menu_flush_input, menu_player_setup, menu_show_splash, misc_show_help, misc_show_info, misc_draw_help_hint,
// misc_draw_watermark, misc_debug_reset, misc_get_kwd, misc_team_color, misc_delay, misc_net_start_delay,
// misc_progress, misc_progress_title, gnw_get_time, gnw_get_input, gnw_add_ticker, gnw_remove_ticker,
// gnw_mouse_show / _hide, net1_get_mode, net1_get_host_node, net1_receive, net1_service, net1_send_key,
// net1_send_match_state, net1_send_round_abort, net1_send_map_set, net1_send_level, net1_write_netstats,
// net1_clear_ready, net1_all_clients_ready, net1_send_go, net1_clear_go, net1_send_ready, net1_get_go,
// and game_init_timing's init list.
