// you_lib.h -- shared description of BM95's you.c (0x41dbfe-0x422991, 54 functions to transcribe): the 10 player
// records, input (keyboard / joystick / AI / network), walking, dying, power-ups and diseases, dropping / kicking /
// punching / grabbing bombs, the per-frame player update, scores / winners, control setup, so every transcription
// of these functions uses the same names. Builds on bomb_lib.h (which includes world_lib.h).
//   damage      you_enforce_powerup_limits 0x41dbfe, you_die 0x41dcb2, you_die_remote 0x41de04, you_kill 0x41de63
//   powers      you_cure_diseases 0x41df4c, you_catch_disease 0x41dfb6, you_enforce_powerup_limit 0x41e16a,
//               you_pickup_powerup 0x41e21e, you_bomb_on_head 0x421f7e
//   moving      you_getinput 0x41e61e, you_drop_bomb 0x41eb13, player_step 0x41ec84
//   per frame   player_update 0x41f29b-0x420d4e (6.8 KB), you_spawn_sparkle 0x420d4e, you_update_all 0x420f07
//   lifecycle   you_clear_controls 0x421198, you_clear_network_controls 0x4211e7, you_assign_default_controls
//               0x42123f, you_free 0x421319, you_init 0x4213e0, you_reset_round 0x4214bc,
//               you_shuffle_start_positions 0x421793
//   queries     you_count_active 0x4218e7, you_get_alive_humans 0x421947, you_get_alive_count 0x421969,
//               you_find_winner 0x4219b0, you_get_points 0x421ac8, you_get_kills 0x421b0f, you_award_winner 0x421b56,
//               you_add_points 0x421c71, you_player_at_cell 0x421cb5, you_local_player_at_cell 0x421d3f,
//               you_cell_clear_of_players 0x422351, you_no_humans 0x42247a, you_count_sides 0x42223e
//   controls    you_get_control 0x421dd2, you_set_control 0x421e33, you_cycle_control 0x421e80,
//               you_count_control_conflicts 0x422085, you_resolve_control_conflicts 0x422154,
//               you_drop_network_player 0x4222e8, players_save_controls 0x4224e2, players_restore_controls 0x422552
//   teams       you_get_team 0x4223e7, you_set_team 0x422437
//   net setters player_set_field_6a 0x4225be (points), player_set_field_6c 0x422602 (kills), player_set_name
//               0x422646 (really: SET POWERS, memcpy 15 bytes to +0x56), player_set_net_info 0x422693 (really: set
//               the disease state), player_set_watched 0x4226f6 (kface player)
//   campaign/AI player_pick_random_target 0x422718, player_release_ai_slot 0x42288c, player_is_active_alive 0x4228c4,
//               player_reserve_ai_slot 0x422928
//   NOT HERE    map_walkable 0x41e5c3 and effect_anim_update 0x420e39 sit in the range, already rewritten.
// No x87 anywhere in the range (checked: no f* instructions). Two jump tables live inside the code (data, not
// instructions -- the disassembly shows junk there): you_pickup_powerup's 13-entry table at 0x41e2b2-0x41e2e5
// (switch on the power type, `ja` = unsigned) and you_getinput's 5-entry table at 0x41e65e-0x41e671 (switch on the
// control byte). The "call 0x45cce6b5" at 0x41e66f is part of that table. Ends: each function ends where the next
// "=== " header starts in `python tools/disrange.py 41dbfe 422991`; player_reserve_ai_slot ends at 0x422991.
//
// WHAT IT IS
//  - players: a STATIC array of 10 records of 0x98 bytes at 0x461bc4 (..0x4621b3; every loop runs i < 10, and the
//    team arrays start right after at 0x4621b4). A player's index = (p - players) / 0x98 (the code recomputes it with
//    a signed idiv every time) and is also stored as the +0x3e word.
//  - control (+0x10 byte): 0 off, 1 AI (ai_think), 2 keyboard (+0x11 = key set 0/1), 3 joystick (+0x11 = joystick
//    number), 4 network (positions come from net_get_player_state). In play = state (+0x00) != 0; dying = +0x08 != 0
//    (until the "die green %d" animation ends); lives (+0x68 byte) = respawns left (you_reset_round gives 1, and the
//    first player_update spends it to spawn the player; in a campaign a human gets 1 back while the clock still has
//    more than value 0x65 seconds).
//  - Position in PIXELS (+0x1c/+0x20, the same anchor as bombs: cell centre x / the cell's bottom row);
//    +0x14/+0x18 = the spawn position (also the warp destination). Movement: speed (+0x70 base + skates - clogs, with
//    disease factors) * frame_ms / mspf is added to travel (+0x74); player_step moves one pixel per 100 travel.
//  - powers[15] (+0x56 + POWER_* type, bytes): [0] bombs, [1] flame range, [3] kick, [4] skates, [5] punch,
//    [6] grab, [7] spooge, [8] goldflame, [9] trigger, [10] jelly, [13] clog (slows); [2]/[11]/[12] are counted by
//    nothing (disease / disease3 / random are resolved at pickup). Start values = value_get(0x32 + t); caps =
//    value_get(0x226 + t) (0 = no cap).
//  - diseases[14] (+0x84, bytes, 1 = active) + disease_ms (+0x78, 0 = healthy, else ms since caught, from 1) +
//    disease_len_ms (+0x7c). Only 0..8 can be caught (rand % 9); 7 (swap) is applied at once and never stored.
//  - Input-lag history: you_player_tables -> 10 heap tables of 30 {age_ms, dir} entries (8 bytes); for humans (not
//    AI) godir is replaced by the newest entry at least value_get(0x1c2 + current_field) ms old.
//  - Sparkles (world_lib.h effect_sparkles, mem_calloc'd here): the gold man's sparkles (you_spawn_sparkle).
//
// PER-FRAME CYCLE (arena_frame; see world_lib.h for the whole frame)
//   ... flame_update_draw, arena_enclose, you_update_all, campaign_check_stage_end, bombs_update_late ...
//   you_update_all: tick you_freeze_ms / you_show_index_ms down; zero the per-frame counters (you_in_play_count,
//   you_alive_count_now, you_team_in_play[2], you_team_alive[2]); joy_poll; for i < 10: player_update(&players[i]);
//   gold-man sparkle; score text; then copy the counters to the "last frame" globals that you_get_alive_count /
//   you_get_alive_humans return (so bomb_update -- after the players -- sees THIS frame's count), and
//   effect_anim_update. Per-frame functions: you_update_all, player_update, player_step, you_getinput,
//   you_spawn_sparkle; called from per-frame code: you_die / you_kill, you_pickup_powerup, you_catch_disease,
//   you_cure_diseases, you_enforce_powerup_limit(s), you_drop_bomb, you_player_at_cell, you_bomb_on_head
//   (bomb_update), you_get_alive_count (bomb_update, arena_enclose, arena_play), you_local_player_at_cell
//   (arena_enclose), player_pick_random_target (AI).
//   Per round (match_start): ..., you_reset_round, power_distribute, ...; per match (menu_player_setup):
//   you_shuffle_start_positions (also zeroes the scores). Once: you_init (game_init_timing).
//
// player_update(p) -- THE STATE MAP (labels = what a transcriber can name its blocks; [] = outside calls)
//   A. control == 0 -> return (EAX = p).
//   B. spawned (+0x92) == 0 -> spawned = 1; power_scatter_cross(map_px_to_col(spawn_x), map_px_to_row(spawn_y), 0)
//      (px_to_ROW is called first, then px_to_col -- the watcall evaluates edx first).
//   C. state == 0: lives (+0x68) == 0 -> return. Else --lives; death_type = 0; state = 1; dying = 0; x/y = spawn;
//      campaign_active && control != 1 && clock_get_remaining() >= value_get(0x65) (clock first) -> lives = 1,
//      invuln_ms (word) = (word)mspf * 0x14, spawned = 0 (so B scatters again next frame). Fall into D.
//   D. opt_team_play ? (you_team_in_play[team] == 0 -> = 1, ++you_in_play_count) : ++you_in_play_count.
//      (team = +0x54 byte, unchecked: a team >= 2 writes past the 2-dword array into you_team_alive / ...)
//   E. DYING (dying != 0; also entered from F / M when you_kill / player_step return 1):
//      sprintf(name, "die green %d", death_type); seq = ani_find_sequence(name); frame = ani_seqno_to_frameno(seq,
//      anim); graf_queue_frame_player(x, y, frame, colour).
//      death_type == 9 (blown off the top): travel += frame_ms; while travel > 0 { y -= value_get(0x6a); travel -=
//      mspf }; y < -0x14 -> jump into the loop below at FINISH WITHOUT adding frame_ms to the anim timer.
//      anim_timer (+0x32 word) += (word)frame_ms; while anim_timer > 0 (signed word) { ++anim; if anim >=
//      ani_sequence_state_count(seq) -> FINISH: you_enforce_powerup_limits(p), state = 0, dying = 0,
//      player_untrigger_bombs(index); anim_timer -= (word)mspf }   QUIRK: FINISH runs on EVERY loop pass once anim
//      is past the count (several times per frame on a long frame) -- each run can spawn power-ups (rand).
//      Then anim == 0x19 -> n = value_get(0x5f) > 1 ? value_get(0x5f) (2nd call) : 1; rand() % n == 0 ->
//      tunes_play(0x2bc) (one rand per frame while anim stays 25). anim (unsigned word) < value_get(0x19) ->
//      ++you_alive_count_now and (team play) ++you_team_alive[team] (a dying player counts as alive until anim 25).
//      return.
//   F. ALIVE: ++you_alive_count_now; team play -> ++you_team_alive[team]. invuln_ms > 0 -> -= (word)frame_ms,
//      clamp at 0. (dying re-tested, always 0 here) f = flame_at(col(x), row(y)) (row first); f && you_kill(p,
//      f->owner) -> E (this same frame; F's counter was already bumped and E may bump it again).
//      pw = power_at(col, row) (row first); pw && pw->state == VISIBLE -> you_pickup_powerup(p, pw), power_remove(pw).
//      spread_wait (+0x80) != 0 -> --spread_wait. disease_ms != 0 -> disease_ms += frame_ms; disease_ms >
//      disease_len_ms -> you_cure_diseases(p); net1_get_mode() -> net1_send_player_disease(index, disease_ms,
//      disease_len_ms, p->diseases).
//      Spread: disease_ms != 0 && spread_wait == 0 -> for each other q (i < 10, q != p) with q->state, !q->dying,
//      q->disease_ms == 0, abs(q->x - p->x) <= map_cell_w - 10 (abs called) and then abs(q->y - p->y) <= map_cell_h
//      - 10: q->spread_wait = value_get(0x81); q->disease_ms = p's; q->disease_len_ms = p's; for k < 14:
//      q->diseases[k] = p's, and you_disease_copy (value 0x7b) == 0 -> p->diseases[k] = 0; then copy == 0 ->
//      p->disease_ms = p->disease_len_ms = 0 and STOP (passed on); copy != 0 -> next player (shared). No net send.
//   G. btn1_prev (+0x36) = btn1 (+0x38); btn2_prev (+0x37) = btn2 (+0x39); btn1 = btn2 = 0; godir (+0x2e) = -1;
//      can_move = 1. stun (+0x3a word) > 0 -> can_move = 0, --stun; reaches 0 with action == 3 -> action = 0,
//      action_frame = 0. col0 = map_px_to_col(x), row0 = map_px_to_row(y) (col FIRST here).
//   H. blocked = number of d in 0..3 with !map_walkable(col0 + dx[d], row0 + dy[d]) (4 calls). blocked >= 4 ->
//      action == 0 -> n = value_get(0x14a) > 1 ? 2nd call : 1; action = rand() % n + 0x14; action_frame = 0
//      ("cornerhead"). blocked < 4 -> 0x14 <= action < 0x28 -> action = 0 (frame NOT reset).
//   I. action 6 / 7 / 5 -> can_move = 0. action == 4 && action_frame (dword +0x4e >> 16) <= value_get(0x299) ->
//      can_move = 0, btn1 = 1 (keeps the lift from throwing at once). action == 5 -> can_move = 0 (again).
//   J. can_move && you_freeze_ms == 0: control == 1 -> campaign_reset_clear_timer(); ai_think(index, p);
//      else you_getinput(p).
//   K. godir != -1: godir < 0 || godir > 3 -> FATAL sprintf("player %u, godir is invalid (%d)!", index, godir),
//      clue, misc_fatal_exit(0x69). godir &= 3. disease REVERSE (+0x8c) && control != 1 -> godir = (godir+2) & 3.
//      dir != godir && action is 1 or 2 -> action = 0, action_frame = 0. dir = godir.
//   L. control != 1 (humans AND network players): t = you_player_tables[index]; for i < 30: t[i].age += frame_ms;
//      for i = 29..1: t[i] = t[i-1]; t[0] = {0, godir}; for i < 30: godir = (word)t[i].dir; if
//      value_get(0x1c2 + current_field) > t[i].age (signed) -> continue, else break (falls out with t[29]).
//      value_get is called once per entry examined. Junk in t[] goes straight into godir (unchecked from here on).
//   M. control != 4 (network players don't move themselves):
//      godir != -1: speed = +0x70 + powers[4] * value_get(0x5a) - powers[13] * value_get(0x5b) (0x5a called
//        first); disease SLOW (+0x84) -> speed /= 3 (idiv); disease FAST (+0x85) or FAST_AUTODROP (+0x89) -> speed
//        = speed * 3 / 2 (signed, toward 0); speed = (uint32)(speed * frame_ms) / (uint32)mspf (UNSIGNED: a
//        negative speed -- many clogs -- becomes huge). e = extra_at_cell(col(x), row(y)) (row first); e && type 2
//        (conveyor): e->dir == godir -> speed += value_get(0xbe + opt_conveyor_speed) * frame_ms / mspf (unsigned);
//        e->dir == (dir + 2) & 3 (dir, not godir) -> speed -= the same (value_get called again). travel += speed;
//        player_step(p) != 0 -> E.
//      godir == -1: e = extra_at_cell(col, row) (row first); e && type 2: godir = e->dir; saved = dir; travel +=
//        value_get(0xbe + opt) * frame_ms / mspf; player_step(p) != 0 -> E; godir = -1; dir = saved.
//   N. name: godir != -1 -> held_bomb ? "walkbomb %s" : "walk %s" with misc_dir_name(dir); else ++anim, sd = dir
//      (stun != 0 -> sd = action_frame & 3: the stunned player spins), held_bomb ? "standbomb %s" : "stand %s"
//      with misc_dir_name(sd).
//   O. switch action (unsigned word compares):
//      0      DEFAULT: seq = ani_find_sequence(name); frame = ani_seqno_to_frameno(seq, anim / 3) -> P.
//      1 kick sprintf(name, "kick %s", dir); seq; frame = to_frameno(seq, action_frame); ACTION_TICK; action_frame
//             >= state_count(seq) -> action = action_frame = 0 -> P.
//      2 punch same with "punch %s" but ends when action_frame > state_count (one frame later) -> P.
//      3 stunned  ACTION_TICK, then DEFAULT (the walk/stand name built in N).
//      4 lift "pickup %s": seq, frame computed, ACTION_TICK, action_frame > count -> 0; then DEFAULT ANYWAY (the
//             pickup frame is thrown away: two find/to_frameno pairs and a state_count are called).
//      5 trampoline  ACTION_TICK; action_frame >= value_get(0x2a8) -> action = action_frame = 0; seq =
//             find(name); frame = to_frameno(seq, anim / 3); action_frame == value_get(0x2a8) / 2 (toward 0) ->
//             LANDING: c0 = col(x), r0 = row(y) (col first); up to 100 tries: c = rand() % 5 + c0 - 2, r = rand() %
//             5 + r0 - 2 (2 rands per try); c == c0 || r == r0 -> retry; map_cell(c, r) != BLANK -> retry; bomb_at
//             -> retry; else x = map_col_to_px(c), y = map_row_to_px(r), stop. Then ++action_frame (inside the ==
//             half branch, found or not). Height h = action_frame < half ? action_frame * value_get(0x2a9) :
//             (value_get(0x2a8) - action_frame) * value_get(0x2a9) (half re-read each time: value_get(0x2a8) once
//             for half, again in the else branch, then 0x2a9). graf_queue_frame_player(x, y - h, frame, colour) and
//             skip P entirely (no shadow, no disease blink, no kface) -> Q.
//      6 warp-in  strcpy(name, "spin"); seq; frame = to_frameno(seq, action_frame); ACTION_TICK; action_frame > 8 ->
//             action = 7, action_frame = 0, x/y = spawn x/y (+0x14/+0x18 = the warp target set by player_step) -> P.
//      7 warp-out same "spin"; action_frame > 8 -> action = action_frame = 0 -> P.
//      0x14..0x27 sprintf(name, "cornerhead %u", action - 0x14); seq; frame = to_frameno(seq, action_frame);
//             ACTION_TICK; action_frame >= count -> 0 -> P.
//      other  FATAL sprintf("invalid special_animno: %u\n", action), clue, misc_fatal_exit(0x69).
//      ACTION_TICK = action_timer (+0x52 word) += (word)frame_ms; while > 0 (signed) { ++action_frame; -= mspf }.
//   P. DRAW: graf_queue_frame(x, y, ani_seqno_to_frameno(ani_find_sequence("shadow"), 0)); disease_ms & 8 ->
//      graf_queue_frame_player(x, y, frame, rand() % 10) (blink in a random colour: one rand per frame);
//      else you_show_index_ms != 0 -> colour = index; else colour = +0x3c. index == kface_player ->
//      sprintf("kface %s", misc_dir_name(dir)); graf_queue_frame_player(x - 4, y - 0x22, to_frameno(seq, 0), 0).
//   Q. BUTTONS: autodrop = disease AUTODROP (+0x87) || FAST_AUTODROP (+0x89) -> btn1 = 1, btn1_prev = 0.
//      held_bomb && (autodrop || !btn1) -> THROW: b->x/y = p->x/y; b->age = 0; bomb_punch(b, dir); p->held_bomb = 0;
//        b->holder = 0.
//      btn2 && !btn2_prev (edge): powers[3] kick -> bombs_stop_rolling_owned(index); powers[5] punch && !btn1 ->
//        player_punch_bomb(p) (always 1) -> action = 2, action_frame = 0; powers[9] trigger ->
//        player_detonate_trigger_bomb(index).
//      btn1 && !btn1_prev && !diseases[2] (NO_BOMBS):
//        powers[6] grab: b = bomb_at(col, row) (row first); b && b->owner == index (words) -> player_grab_bomb(b,
//          p); action = 4; action_frame = 0 -> R.
//        powers[7] spooge && !autodrop: c = col(x), r = row(y) (col first); b = bomb_at(c, r); b && own -> n = 0;
//          loop { c += dx[dir]; r += dy[dir]; you_player_at_cell(c, r) || power_at(c, r) || !map_walkable(c, r) ||
//          powers[0] <= bombs_count_owned(index) -> stop; you_drop_bomb(p, c, r, ++n) (n = delay frames) } -> R.
//          (no sound for spooge drops; no own bomb under the player -> the normal drop below)
//        normal drop: cnt = bombs_count_owned(index); powers[0] <= cnt -> R; !map_walkable(col, row) -> R;
//          e = extra_at_cell(col, row): warp (type 1) -> !autodrop -> tunes_play(0x28); R. powers[0] >=
//          value_get(0x28b) && powers[0] - 1 == cnt -> n = value_get(0x28a) > 1 ? 2nd call : 1; rand() % n == 0 ->
//          tunes_play(0x4b0). tunes_play(autodrop ? 0x226 : 0x64). you_drop_bomb(p, col(x), row(y), 0) (row first).
//      (col/row in Q are recomputed from x/y at each use: row first except where noted.)
//   R. net1_get_mode() != 0 && control != 4 -> net1_send_player_state(index, state, x, y; dir, anim (zero-ext)).
//   player_update's EAX is a leftover; its only caller (you_update_all) ignores it: PORT_VOID.
//
// WHO CALLS WHOM (args: watcall EAX, EDX, EBX, ECX, then stack; EAX at every return; [] = outside the module).
// "index" below = (p - players) / 0x98 computed with idiv (or the +0x3e word where the code reads that: owner
// arguments are dword +0x3c >> 16). NS = NO_SHADOW (plays a sound directly or through callees).
//   you_enforce_powerup_limits(p)  -> control == 4 -> return (EAX p). For t < 15: [power_is_exclusive](t) ?
//     (powers[t] > value_get(0x32+t) -> [power_spawn_random](t) ONCE, powers[t] = value_get(0x32+t) (2nd call)) :
//     (while powers[t] > value_get(0x32+t) { [power_spawn_random](t); --powers[t] }). Compares: byte zero-extended vs
//     signed value. EAX = 14. rand: power_spawn_random's pairs. Heap: power records. Caller: player_update (FINISH).
//   you_die(p, killer)  -> invuln_ms (word) != 0 or dying != 0 -> return. ++you_stat_deaths; control == 1 ->
//     ++you_stat_ai_deaths. 0 <= killer < 10: killer == index -> !opt_win_by_kills -> --players[killer].kills;
//     else ++players[killer].kills and campaign_active && p->control == 1 -> [you_add_points](killer,
//     value_get(0x514)) (value_get first). Then [net1_send_player_score](index, p->points, p->kills) -- the VICTIM's
//     score (the killer's change is not sent). Killer out of range: no score, no send. held_bomb -> held->state =
//     0, [net1_send_bomb_release](held->id) (p->held_bomb is NOT cleared). [tunes_play](0x12c);
//     [tunes_play_exact](death_type + 0x154); dying = 1; anim = 0. EAX = p on every path. NS. Heap: the held bomb.
//     Callers: you_kill, you_die_remote.
//   you_die_remote(i, death_type, killer)  -> i out of 0..9 -> return (EAX i). opt_smallmemory -> death_type = 1;
//     p->death_type = it; you_die(p, killer) (EAX p). NS. Caller: net1_on_player_setup.
//   you_kill(p, killer)  -> control == 4 -> [gnw_debug_print]("Ignoring a network player's supposed death.\n"),
//     EAX 0. action 5, 6 or 7 (in the air / warping) -> EAX 0. n = value_get(0x69) > 1 ? 2nd call : 1;
//     death_type = rand() % n + 1; you_die(p, killer); [net1_send_player_killed](index, death_type, killer);
//     EAX 1. QUIRK: an invulnerable player still gets death_type rewritten, the kill sent and EAX 1 (you_die
//     returns early) -- and the callers then run the DYING branch E on a player whose dying flag is 0. NS. One
//     rand. Callers: player_step, player_update, arena_enclose, aliens_update_one.
//   you_cure_diseases(p)  -> disease_ms = disease_len_ms = 0; for i < 14: diseases[i] != 0 -> (a dead compare of
//     you_cure_flag 0x464a74) diseases[i] = 0. EAX = 13. Callers: player_update, you_pickup_powerup, you_reset_round.
//   you_catch_disease(p, with_sound)  -> control == 4 -> return (EAX p). up to 200 x { d = rand() % 9;
//     [net1_get_mode]() == 0 -> stop; d != 7 -> stop } (a network game rerolls SWAP; 200 sevens leave d = 7).
//     with_sound -> rand() % 3 == 0 ? [tunes_play](0xbb8 + d * 50) : [tunes_play](0x8fc).
//     d == 7 (SWAP): up to 200 x { q = &players[rand() % 10]; q == p or q->control == 0 -> next; (q->lives > 0 ||
//     q->state != 0) && !q->dying -> xor-swap p/q x, then y; stop }. EAX p, or 199 when no partner.
//     else diseases[d] = 1; disease_ms = 1; disease_len_ms = value_get(0x82 + d) * mspf; spread_wait =
//     value_get(0x81). EAX p. NS when with_sound. Static writes only. Caller: you_pickup_powerup (4 calls).
//   you_enforce_powerup_limit(p, t)  -> exclusive(t) ? (powers[t] > value_get(0x32+t) -> [power_drop](p, t) ONCE,
//     powers[t] = value_get(0x32+t) (2nd call)) : (while powers[t] > value_get(0x32+t) { power_drop(p, t);
//     --powers[t] }). Then t == 9 && powers[9] == 0 -> [player_untrigger_bombs](index from +0x3e).
//     EAX: untrigger's / p + 9 (t == 9, count left) / p + t (exclusive drop) / the last value_get (otherwise);
//     the caller ignores it. rand: power_spawn_random's pairs. Heap: power records, bombs. Caller: you_pickup_powerup.
//   you_pickup_powerup(p, pw)  -> [misc_noop](); sound = -1. you_cure_chance (value 0x7c) != 0 -> rand() %
//     you_cure_odds (max(value 0x7d, 1); idiv) == 0 -> you_cure_diseases(p); net1_get_mode() -> net1_send_player_
//     disease(index, disease_ms, disease_len_ms, diseases). (This roll happens BEFORE the network test.)
//     control == 4 -> return. switch pw->type (unsigned, > 12 -> skip): 0 bombs ++powers[0], 1 flame ++[1],
//     3 kick ++[3], 4 skates ++[4], 8 goldflame ++[8] (sound 0x190 each); 2 disease -> you_catch_disease(p, 1);
//     5 punch ++[5], limit(9); 6 grab ++[6], limit(7); 7 spooge ++[7], limit(6); 9 trigger triggers_used = 0,
//     ++[9], limit(5), limit(10) (sound 0x190); 10 jelly ++[10], limit(9) (sound 0x87); 11 disease3 ->
//     catch(p, 1), catch(p, 0), catch(p, 0); 12 random -> up to 200 x { pw->type = rand() % 12 (WRITTEN INTO THE
//     POWER RECORD); !scheme_powerup_forbidden[type] -> re-dispatch the switch }. (limit(t) = you_enforce_powerup_
//     limit(p, t).) Then cap = value_get(0x226 + pw->type): cap != 0 && powers[type] > cap (2nd call) ->
//     powers[type] = cap (3rd call). type != 2 && != 11 -> ++pickups (+0x65); pickups >= 7 && (pickups - 7) % 5 ==
//     0 -> sound = 0x578; pickups > 0x32 -> pickups = 7. sound != -1 -> [tunes_play](sound). net1_get_mode() ->
//     type == 2 ? net1_send_player_disease(...) : [net1_send_player_powers](index, p->powers) (disease3 sends
//     POWERS). EAX: p (network player), net1_get_mode's 0, or the send's. NS. Heap: pw->type, power records
//     (limits), bombs (untrigger). rand: cure roll (if enabled), catch_disease's, the random rolls, limits' pairs.
//     Callers: player_step, player_update (each followed by power_remove(pw)).
//   you_getinput(p)  -> switch control (unsigned byte; > 4 -> FATAL sprintf("you_getinput(): unknown input type
//     (.intype): %u\n", control), clue, misc_fatal_exit(0x69)):
//     0 -> EAX 0, nothing else. 1 (AI) -> nothing read. 2 keyboard: keys = opt_keydefs + (num != 0 ? 10 : 0) dwords;
//     gnw_key_state[keys[0]] -> want N; [2] -> S; [3] -> W; [1] -> E; [4] -> btn1 = 1; [5] -> btn2 = 1 (checked in
//     that order; keydef values index key_state unchecked). 3 joystick: [joy_get](num, &jx, &jy, &jbtn) (always
//     writes all three); jy < 0x1e: jbtn == 0x4a -> kface_player = index, [net1_send_selected_player](index); jbtn
//     == 0x8a -> kface_player = -1, send(-1). jy < 0x1e -> N; jx < 0x1e -> W; jy > 0x46 -> S; jx > 0x46 -> E;
//     jbtn & 1 -> btn1 = 1; jbtn & 2 -> btn2 = 1. 4 network: [net_get_player_state](index, &unused, &nx, &ny; &ndir,
//     &nanim) (ret 8); (x != nx || y != ny) -> godir = (word)ndir; x = nx; y = ny; dir = (word)ndir; anim =
//     (word)nanim; map_cell(col(x), row(y)) (row first) == BRICK -> map_set_cell(col, row, 0) (row first again).
//     Then (cases 1-4): wants > 1 -> open = count of wanted d with map_walkable(col(x) + dx[d], row(y) + dy[d]) (col
//     then row then walkable); open != 0 -> for ALL d 0..3: !map_walkable(...) -> want[d] = 0. godir = the LAST d
//     still wanted (only written if there is one: G already set -1). EAX 1. btn1/btn2 are only ever SET here.
//     Reads: keyboard state (gnw_key_state), joystick table (joy_get), net state. Caller: player_update.
//   you_drop_bomb(p, col, row, delay_frames)  -> type = powers[10] jelly ? 2 : 0; powers[9] trigger &&
//     triggers_used < powers[0] (bytes) -> type = 1, ++triggers_used. range = powers[1]; fuse = fuse_frames (word
//     +0x4a, sign-extended); diseases[4] SHORT_FLAME -> range = 1; powers[8] goldflame -> range = max(arena_w,
//     arena_h) (w if w > h, else h); diseases[6] SHORT_FUSE -> fuse /= 3 (idiv). id = 0; net1_get_mode() -> id =
//     index(+0x3e) * 25 + bomb_serial; ++bomb_serial; >= 25 -> 0. [bomb_place](col, row, type, colour; owner
//     (+0x3e), range, fuse, delay_frames, id, 0) then [net1_send_bomb_drop](col, row, type, colour; owner, range,
//     fuse, delay_frames, id) (ret 0x14). EAX = the send's. EDX/EBX/ECX are not preserved (args). Heap: bomb_list.
//     rand: bomb_place's dud roll (local game, regular bomb). Callers: player_update (normal drop, spooge).
//   player_step(p)  -> while travel > 0 { step_dx = step_dy = 0; godir == -1 -> TAIL; dir = godir;
//     ox = map_px_offset_x(x); oy = map_px_offset_y(y); along = ox*dx[godir] + oy*dy[godir]; perp = oy*dx[godir] -
//     ox*dy[godir]; nc = map_px_to_col(x) + dx[godir]; nr = map_px_to_row(y) + dy[godir];
//     along == -1 (one pixel before the cell centre): e = extra_at_cell(col(x), row(y)) (row first); e && type 1
//       (warp): action = 6, action_frame = 0, [extra_warp_target](e, &c, &r); spawn_x = map_col_to_px(c); spawn_y =
//       map_row_to_px(r); [tunes_play](0x532). e && type 3 (trampoline): e->anim = 1; action = 5; action_frame =
//       0; tunes_play(0x15e).
//     along == 0 && powers[3] kick: b = bomb_at(nc, nr); b && map_walkable(nc + dx[godir], nr + dy[godir]) ->
//       [bomb_kick](b, godir); action != 1 -> action = 1, action_frame = 0.
//     along < 0 || map_walkable(nc, nr): step = (dx[dir], dy[dir]); perp != 0 -> t = perp < 0 ? (godir + 1) & 3 :
//       (godir - 1) & 3; step += (dx[t], dy[t]); dir = t (diagonal slide back onto the lane).
//     else (blocked ahead): perp < 0 -> t = (godir - 1) & 3; nc = col(x) + dx[t], nr = row(y) + dy[t];
//       map_walkable(nc, nr) && map_walkable(nc + dx[godir], nr + dy[godir]) -> step = (dx[t], dy[t]) (dir kept);
//       perp > 0 -> the same with t = (godir + 1) & 3; perp == 0 && along > 0 -> step = (dx[(godir+2)&3] * along,
//       dy[(godir+2)&3] * along) (snap back to the centre).
//     x += step_dx; y += step_dy. !dying: f = flame_at(col, row) (row first); f && you_kill(p, f->owner) -> return
//     1. pw = power_at(col, row) (row first); VISIBLE -> you_pickup_powerup(p, pw), power_remove(pw). ++anim.
//     TAIL: ++you_stat_steps; travel -= 100 } return 0. (the per-step direction is re-read from the +0x2e/+0x2c
//     words each time exactly as above; dx/dy are indexed unchecked.) NS. Heap: bombs, power records, extras.
//     rand: you_kill's, pickup's. Caller: player_update (twice).
//   you_spawn_sparkle(p)  -> the FIRST free sparkle s (active == 0) only: value_get(0x3f2) != 0 &&
//     clock_get_elapsed() >= value_get(0x3f2) (value, clock, value) -> return; rand() % 6 == 0 -> return; else
//     s->active = 1, s->state = 0, s->x = p->x + rand() % 40 - 20, s->y = p->y + rand() % 50 - 0x30. All 100 busy
//     -> nothing. EAX leftover (caller ignores: PORT_VOID). Heap: sparkles. rand: 1 or 3.
//   you_update_all()  -> you_freeze_ms > 0 -> -= frame_ms; < 0 -> 0. Same for you_show_index_ms. Zero
//     you_in_play_count, you_alive_count_now, you_team_in_play[0..1], you_team_alive[0..1]. [joy_poll]().
//     for i < 10: player_update(&players[i]); !you_demo_mode && opt_goldman: team play -> ((p->team ? 2 : 0) ==
//     goldman_winner && p->state) -> you_spawn_sparkle(p); else (goldman_winner == i && p->state) -> sparkle.
//     control != 0 -> sx = value_get(0x73 + i / 2), sy = value_get(0x71 + (i & 1)); [sprintf](buf,
//     [misc_get_message](0x25), points, kills); [graf_print](main_window, buf, 0x5a, sx; sy, [graf_player_color](i),
//     [graf_player_text_color](i)) (text_color is CALLED first; ret 0xc); state == 0 -> graf_queue_frame(sx, sy,
//     ani_seqno_to_frameno(ani_find_sequence("xxx"), 0)).
//     After: you_in_play_last = you_in_play_count; you_alive_count_last = you_alive_count_now; you_teams_alive =
//     (you_team_alive[0] != 0) + (you_team_alive[1] != 0). [effect_anim_update]() (EAX = its). NS. Reads joysticks.
//     Caller: arena_frame.
//   you_clear_controls()  -> every player: control = num = 0. EAX = players + 9 * 0x98 (0x46211c).
//     Callers: you_init, menu_player_setup.
//   you_clear_network_controls()  -> control == 4 -> control = num = 0. EAX 0x46211c. Caller: menu_player_setup.
//   you_assign_default_controls()  -> n = 0; kb_taken = opt_assign_keyboards ? 0 : 1; joy = 0; for each player with
//     control == 0: [joy_is_connected](joy) -> control = 3, num = joy, ++n; else kb_taken == 0 -> kb_taken = 1,
//     control = 2, num = 0, ++n; else (i == 1 -> control = 1); ++n (counted whatever). ++joy (only for players that
//     were off). EAX = n. Callers: you_init, menu_player_setup.
//   you_free()  -> sparkles -> [mem_free](it, "you.c", 0x725), = 0. you_player_tables -> each non-null table
//     mem_free(t, "you.c", 0x72c), = 0; mem_free(tables, "you.c", 0x730); = 0. EAX: the last mem_free's (or the
//     entry EAX when both were null). Registered by you_init.
//   you_init()  -> [joy_poll](); you_clear_controls(); you_assign_default_controls(); you_player_tables =
//     [mem_calloc](4, 10, "you.c", 0x73d); for i < 10: tables[i] = mem_calloc(8, 0x1e, "you.c", 0x73f); for i <
//     10: players[i].team = i & 1; sparkles = mem_calloc(0x64, 0x10, "you.c", 0x749);
//     [misc_register_deinit](you_free). EAX = misc_register_deinit's. (mem_calloc's eax/edx exactly as written;
//     results unchecked.) Caller: game_init_timing (once).
//   you_reset_round()  -> every table entry = {0, -1}. For each player i: state = 0; c = player_start_x[i], r =
//     player_start_y[i]; while c < 0: c += arena_w; while r < 0: r += arena_h; c >= w -> w - 1; r >= h -> h - 1;
//     spawn_x = map_col_to_px(c); spawn_y = map_row_to_px(r); spawned = 0; triggers_used = 0; action =
//     action_frame = 0; dir = 2 (S); invuln_ms = 0; lives = 1; colour = team play ? (team ? 2 : 0) : i; index = i;
//     [net1_set_player_state](i, 1, spawn_x, spawn_y - 1; dir, 0) (ret 8); fuse_frames = value_get(0x29); speed =
//     value_get(0x2a); powers[k] = value_get(0x32 + k) for k < 15; pickups = 0; opt_goldman -> r =
//     [roulette_get_result](); 0 <= r < 15 -> (team play ? (team ? 2 : 0) : i) == goldman_winner -> ++powers[r];
//     you_cure_diseases(p). Then you_freeze_ms = value_get(0x1e) * mspf; you_show_index_ms = value_get(0x20) * mspf
//     (EAX = that). NOT reset: x/y, dying, death_type, anim, held_bomb, travel, stun, points/kills. Heap: tables.
//     Caller: match_start.
//   you_shuffle_start_positions()  -> kface_player = -1; every player points = kills = 0; opt_random_start ->
//     200 x { a = rand() % 10; b = rand() % 10; a != b -> xor-swap player_start_x[a]/[b], then _y }. EAX 199 (random)
//     or 0x46211c. 400 rands or 0. Caller: menu_player_setup.
//   you_count_active() -> players with control != 0. you_get_alive_humans() -> you_in_play_last (MISNAMED: players
//     -- or teams -- still in play last frame, humans and AI alike). you_get_alive_count() -> campaign_active ? 2 :
//     team play ? you_teams_alive : you_alive_count_last.
//   you_find_winner(buf)  -> [clock_expired]() -> (buf -> [strcpy](buf, misc_get_message(0x20))), EAX -1. Else the
//     FIRST player with control != 0, (lives > 0 || state != 0) and !dying: buf -> team play ? sprintf(buf,
//     misc_get_message(0x22), team + 1) : sprintf(buf, misc_get_message(0x21), i + 1); EAX = team play ? team : i.
//     None -> as for clock_expired (draw text, -1). Writes the caller's buf (footprint). Caller: arena_play.
//   you_get_points(i) / you_get_kills(i) -> 0..9 ? the word (sign-extended) : -1. Caller: arena_play.
//   you_award_winner(points)  -> clock_expired() -> return (EAX its). First player with control != 0, (lives > 0 ||
//     state != 0), !dying: [gnw_debug_print]("*** player %u gets %u points\n", i, points); points (word) += points;
//     team play -> every other q with control != 0 and the same team byte: gnw_debug_print("copied to player
//     %u\n", j), q->points = p->points (EAX 0x46211c); else EAX = points. No winner: EAX 0x46211c. Caller: arena_play.
//   you_add_points(i, n) -> 0..9: players[i].points += n (word), EAX n; else EAX i. Callers: you_die, aliens.
//   you_player_at_cell(col, row) -> first player with state != 0, !dying, map_px_to_col(x) == col and (only then)
//     map_px_to_row(y) == row; else 0. you_local_player_at_cell: the same skipping control 4.
//   you_get_control(i, int* type, int* num) -> 0..9: type -> *type = control; num -> *num = num (out pointers:
//     footprint). EAX: num ptr if num, else type ptr if type, else i * 0x98; out of range EAX = i.
//   you_set_control(i, type, num) -> 0..9: control = (byte)type, num = (byte)num; EAX = (p & ~0xff) | (uint8)num;
//     out of range EAX = i.
//   you_cycle_control(i) -> out of range: EAX i. AGAIN: control 1 -> 2, num = 0 (EAX p). control 2 -> ++num; num <
//     2 (unsigned) -> EAX p; else num = 0xff, control = 3 and fall into: control 3 -> ++num (0xff -> 0);
//     [joy_is_connected](num) -> EAX = its (non-zero); else num = control = 0 (EAX p). Other (0, 4, junk) ->
//     ++control; control == 1 && ([net1_get_mode]() == 1 || campaign_active) -> AGAIN (so 1 becomes 2); control > 3
//     -> 0; control == 3 -> num = 0; EAX p. Reads joysticks. Caller: menu_player_setup.
//   you_bomb_on_head(p)  -> net1_get_mode() != 0 -> return (EAX = mode). stun = 0x10; action = 3; action_frame = 0;
//     net1_get_mode() again (same test). n = value_get(0x29f) > 1 ? 2nd call : 1; k = rand() % n + value_get(0x29e)
//     (value_get AFTER the rand). k times: up to 200 x { t = rand() % 15; powers[t] > value_get(0x32 + t) ->
//     [power_drop](p, t), --powers[t], stop }. EAX: value_get(0x29e) (k == 0), p + t (last drop) or 199 (last
//     search failed). Heap: power records. rand: 1 + 1..200 per item + power_spawn_random's. Caller: bomb_update.
//   you_count_control_conflicts() -> n = pairs (i, j), i != j, p_i->control not 0/1/4, same control and num (each
//     pair counted twice). EAX n. Caller: menu_player_setup.
//   you_resolve_control_conflicts() -> do { n = 0; for i, for j: p_i->control not 0/1/4, i != j, same control and
//     num -> [net1_send_player_intype](j, 0, 0); p_j->control = p_j->num = 0; ++n } while (n != 0). EAX 0x46211c.
//   you_count_sides() -> players with control != 0 (team play: distinct team bytes among them, using a local int
//     seen[2] at [ebp-0x18] indexed by the UNCHECKED team: team 2 hits the loop index [ebp-0x10], team 3 the count).
//   you_drop_network_player(i)  (NO range check) -> opt_lost_net_revert_ai && control == 4 -> net1_get_mode() == 2
//     -> control = 1, num = 0 (EAX p); mode != 2 -> nothing (EAX mode). Else state = 0, control = 0 (EAX p).
//     Caller: net1_on_node_quit.
//   you_cell_clear_of_players(col, row, dist) -> for ALL 10 records (no state / control test): abs(col -
//     map_px_to_col(x)) + abs(row - map_px_to_row(y)) <= dist -> EAX 0 (call order: px_to_col, abs, px_to_row,
//     abs). None -> 1. Callers: aliens_spawn_random, arena_regrow_bricks.
//   you_get_team(i) -> 0..9 ? team byte : 0.  you_set_team(i, t) -> 0..9: team = (byte)t, EAX (p & ~0xff) |
//     (uint8)t; else EAX i.  you_no_humans() -> 0 if any control is not 0/1, else 1.
//   players_save_controls() -> you_saved_control[i] = control, you_saved_num[i] = num (dwords); you_saved_team_play
//     = opt_team_play (EAX it). players_restore_controls() -> the reverse (bytes back), opt_team_play = saved (EAX).
//   player_set_field_6a(i, v) / player_set_field_6c(i, v) -> 0..9: points / kills = (word)v, EAX v; else EAX i.
//   player_set_name(i, src) -> 0..9: [memcpy](p->powers, src, 15) (EAX dest); else EAX i. (net1_on_player_powers)
//   player_set_net_info(i, ms, len, src) -> 0..9: disease_ms = ms; disease_len_ms = len; memcpy(p->diseases, src,
//     14) (EAX dest); else EAX i. (net1_on_player_disease)
//   player_set_watched(i) -> kface_player = i; EAX i.
//   player_pick_random_target(self) -> k = rand() % 10; 10 x (k wraps 10 -> 0): q = &players[k]; q != self,
//     control not 0 or 1 (humans only), state != 0, !dying: team play ? (other team -> EAX q) : EAX q. Then a second
//     pass from a new rand() % 10 allowing AI (control != 0). None: EAX 0. rand: 1 or 2. Caller:
//     ai_behave_chase_player.
//   player_release_ai_slot(i) (NO range check) -> control == 1 -> 0. EAX i * 0x98.
//   player_is_active_alive(i) -> 0..9 && control != 0 && state != 0 -> 1, else 0.
//   player_reserve_ai_slot() -> up to 100 x { k = rand() % 10; players[k].control == 0 -> = 1 (AI); stop }.
//     EAX p, or 99 (all tries failed). Caller: campaign_start_stage.
//
// RANDOMNESS (rand 0x45190a; order and count matter)
//   you_kill 1; you_catch_disease 1 per roll (1..200) + 1 (with_sound) + swap 1..200; you_pickup_powerup: cure
//   roll (when value 0x7c != 0) first, then the type's (catch / random rerolls / power_drop pairs);
//   you_enforce_powerup_limit(s) / you_bomb_on_head: power_spawn_random's (rand % w, rand % h) pairs;
//   you_bomb_on_head 1 + per item 1..200; you_spawn_sparkle 1 or 3; you_shuffle_start_positions 0 or 400;
//   player_pick_random_target 1 or 2; player_reserve_ai_slot 1..100; player_update: H cornerhead pick (1), E die
//   sound roll at anim 25 (1 per frame), O trampoline landing (2 per try, up to 200), P disease blink colour (1 per
//   frame while disease_ms & 8), Q last-bomb sound roll (1), plus everything its callees roll (ai_think, bomb_place
//   dud rolls, you_kill, pickups, FINISH's power spawns), in the order of the state map.
//   Wall clock: none directly (bomb_place's dud test reads time()).
//
// NETWORK (net1_get_mode: 0 local, 1 client, 2 host; the net1_send_* check the mode themselves)
//   Sends: you_die net1_send_player_score(victim index, points, kills) + net1_send_bomb_release(id); you_kill
//   net1_send_player_killed(index, death_type, killer); pickup / cure net1_send_player_disease(index, ms, len,
//   diseases) / net1_send_player_powers(index, powers); you_drop_bomb net1_send_bomb_drop; you_getinput
//   net1_send_selected_player(kface); you_reset_round net1_set_player_state; player_update net1_send_player_state;
//   you_resolve_control_conflicts net1_send_player_intype. Network players (control 4) are moved by you_getinput
//   from net_get_player_state and never run player_step; you_kill ignores them; you_catch_disease and
//   you_pickup_powerup do nothing for them (after the cure roll); you_enforce_powerup_limits skips them.
//
// QUIRKS TO KEEP (bit-for-bit)
//  - Many tests read a word as dword >> 16 (sign-extended): godir = dword +0x2c >> 16, dir = dword +0x2a >> 16,
//    action = dword +0x4c >> 16, action_frame = dword +0x4e >> 16, fuse = dword +0x48 >> 16, owner/index =
//    dword +0x3c >> 16, points = dword +0x68 >> 16, kills = dword +0x6a >> 16. Byte compares on powers/lives are
//    unsigned (ja/jbe), value_get compares signed.
//  - Loops over the 10 players walk an index and a pointer together; falling off the end leaves EAX = 0x46211c
//    (players + 9*0x98). Index-only loops leave the last index (13 / 14 / 99 / 199) -- see each function.
//  - you_die sends the victim's score; suicide (killer == own index) decrements kills unless opt_win_by_kills;
//    it frees the held bomb but leaves p->held_bomb pointing at it (cleared later by the THROW in Q, which then
//    bomb_punch'es a dead record).
//  - you_kill ignores invulnerability (see above); player_update F/M jump into E without dying being set.
//  - FINISH can run several times in one frame (E).
//  - you_pickup_powerup's random type is written into the power record; disease3 sends powers, not the disease.
//  - you_catch_disease never stores 7; in a network game it rerolls 7 up to 200 times.
//  - you_getinput only ever SETS btn1/btn2 (G clears them) and only writes godir when a direction remains.
//  - Unsigned speed divide (M); conveyor tests compare godir first, then (dir + 2) & 3.
//  - The pickup ("lift") animation frame is computed and discarded (O 4).
//  - you_count_sides / player_update index small team arrays with the unchecked team byte.
//
// FOR THE FUZZ AUTHOR (mid-game snapshot)
//  - Always valid: players[10] (static), you_player_tables (10 heap pointers to 30 x 8 bytes) for player_update /
//    you_reset_round, effect_sparkles (100 x 0x10) for you_spawn_sparkle, bomb_list etc. (bomb_lib.h), the world
//    grids (world_lib.h), map geometry, mspf > 0, frame_ms small, ani loaded with: "die green %d" for 1..value
//    0x69 and 9, "walk %s", "walkbomb %s", "stand %s", "standbomb %s", "kick %s", "punch %s", "pickup %s" (N E S W
//    names from misc_dir_name, table 0x45bcc4), "spin", "cornerhead %u" for 0..value 0x14a - 1, "shadow",
//    "kface %s", "xxx", "goldman"; a missing one -> fatal 0x69 in ani_seqno_to_frameno. Graf queue room.
//  - Records: control 0..4 (5+ -> you_getinput fatal), num 0/1/0xff, state 0/1, dying 0/1 with death_type 1..n and
//    9, lives 0/1/2, invuln_ms 0/positive, x/y on and off cell centres (and near the grid edge), godir/dir 0..3,
//    travel around 0 / many steps, action 0..7 and 0x14..0x27 (others -> fatal) with action_frame / action_timer
//    near the ends, stun 0/1/0x10, btn1/btn2 and the _prev bytes in all 4 combinations, powers[] 0..cap and above
//    the start values (limits / bomb_on_head / FINISH), diseases[0..8] set with disease_ms 0 / 8 (blink bit) /
//    past disease_len_ms, spread_wait 0/1, held_bomb 0 or a live carried bomb (motion 3, holder = p), team 0/1
//    (2+ corrupts neighbouring globals), spawned 0/1, anim around value 0x19 (dying) / the state count.
//  - Neighbours: other players overlapping (spread, swap, you_player_at_cell), flames / visible power-ups /
//    bombs / warps / trampolines / conveyors on and next to the player's cell, walls on all 4 sides (cornerhead).
//  - Globals: you_freeze_ms 0 / > 0 (skips input), you_show_index_ms, kface_player = index, opt_team_play,
//    campaign_active, opt_goldman + goldman_winner, you_demo_mode, opt_win_by_kills, you_disease_copy 0/1,
//    you_cure_chance 0/1 with you_cure_odds >= 1 (0 -> divide fault), current_field (input-lag value 0x1c2 +
//    field), opt_random_start, opt_assign_keyboards, opt_lost_net_revert_ai, opt_smallmemory.
//  - Input: gnw_key_state bytes for the keydefs; joysticks come through joy_get's table (0x46309c, 0x38 per
//    joystick, unchecked number) -- joy_poll / joy_is_connected read hardware state: fake or stub them.
//    Control 4 reads net_get_player_state's tables (0x45ff2c.. per index).
//  - Sounds (NO_SHADOW): you_die, you_die_remote, you_kill, you_catch_disease, you_pickup_powerup, player_step,
//    player_update, you_update_all. Net sends: keep net mode 0 or stub them (you_drop_bomb, you_reset_round,
//    you_resolve_control_conflicts, the pickups and player_update send).
//  - Loops that never end: you_reset_round with arena_w / arena_h <= 0 and a negative start; player_update E/O
//    timers with mspf <= 0 (word); you_bomb_on_head with value 0x29e < 0 (k runs to -1 through 2^32);
//    map_px_offset_* inside player_step with a 0 cell size. Divide faults: you_cure_odds == 0 (pickup),
//    mspf == 0 (M).
//  - Fatal: you_getinput control > 4; player_update godir outside 0..3 after input (K) and unknown action (O);
//    missing ani sequences.
//  - value_get numbers: 0x19, 0x1e, 0x20, 0x29, 0x2a, 0x32..0x40 (start powers), 0x5a, 0x5b, 0x5f, 0x65, 0x69,
//    0x6a, 0x71..0x72, 0x73..0x77, 0x81, 0x82..0x8a (disease lengths), 0xbe + opt_conveyor_speed, 0x14a,
//    0x1c2 + current_field, 0x226..0x234 (caps), 0x28a, 0x28b, 0x299, 0x29e, 0x29f, 0x2a8, 0x2a9, 0x3f2, 0x514.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "bomb_lib.h"

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

// ---- control (+0x10 byte) ----
enum : uint8_t { YOU_CTRL_OFF = 0, YOU_CTRL_AI = 1, YOU_CTRL_KEYBOARD = 2, YOU_CTRL_JOYSTICK = 3, YOU_CTRL_NET = 4 };

// ---- action (+0x4e word): the special animation in progress ----
enum : int16_t {
    YOU_ACT_NONE = 0,
    YOU_ACT_KICK = 1,        // "kick %s" (player_step after bomb_kick)
    YOU_ACT_PUNCH = 2,       // "punch %s" (Q after player_punch_bomb)
    YOU_ACT_STUNNED = 3,     // you_bomb_on_head: stun 0x10 frames, standing name spins with action_frame & 3
    YOU_ACT_LIFT = 4,        // player_grab_bomb: "pickup %s" (frame discarded), carries while btn1 is held
    YOU_ACT_TRAMPOLINE = 5,  // player_step on a trampoline: the jump, random landing at mid-air
    YOU_ACT_WARP_IN = 6,     // player_step on a warp: "spin" > 8 frames, then teleport to spawn_x/_y
    YOU_ACT_WARP_OUT = 7,    // "spin" > 8 frames
    YOU_ACT_CORNERHEAD = 0x14, // 0x14..0x27: walled in on 4 sides, "cornerhead %u" (action - 0x14)
    YOU_ACT_CORNERHEAD_END = 0x28,
};

enum : int32_t { YOU_FLY_OFF_Y = -0x14 };  // death_type 9 ends (FINISH) once y < this

// ---- diseases (+0x84 + index, bytes) ----
enum : int32_t {
    YOU_DIS_SLOW = 0,        // speed / 3
    YOU_DIS_FAST = 1,        // speed * 3 / 2
    YOU_DIS_NO_BOMBS = 2,    // btn1 drops / grabs nothing
    YOU_DIS_AUTODROP = 3,    // drops bombs on its own (btn1 forced every frame), throws carried bombs
    YOU_DIS_SHORT_FLAME = 4, // you_drop_bomb: range 1
    YOU_DIS_FAST_AUTODROP = 5, // both FAST and AUTODROP
    YOU_DIS_SHORT_FUSE = 6,  // you_drop_bomb: fuse / 3
    YOU_DIS_SWAP = 7,        // applied at once (swap places), never stored
    YOU_DIS_REVERSE = 8,     // godir + 2 (humans only)
    YOU_DIS_CATCHABLE = 9,   // rand() % 9
    YOU_DIS_SLOTS = 14,      // bytes cleared / copied / sent
};

enum : uint32_t {
    YOU_COUNT = 10,                  // players
    YOU_REC_SIZE = 0x98,
    YOU_POWER_SLOTS = 15,            // powers[] bytes (value_get 0x32 + k), memcpy'd by player_set_name
    YOU_TABLE_LEN = 30,              // input-lag entries per player
    YOU_TABLE_ENTRY = 8,
    YOU_FILE_TAG = 0x45a25e,         // "you.c"
    YOU_LINE_CALLOC_TABLES = 0x73d, YOU_LINE_CALLOC_TABLE = 0x73f, YOU_LINE_CALLOC_SPARKLES = 0x749,
    YOU_LINE_FREE_SPARKLES = 0x725, YOU_LINE_FREE_TABLE = 0x72c, YOU_LINE_FREE_TABLES = 0x730,
    YOU_STEP = 100,                  // travel units per pixel step (player_step)
    YOU_BOMB_ID_STRIDE = 25,         // network bomb id = index * 25 + bomb_serial (0..24)
    YOU_STUN_FRAMES = 0x10,          // you_bomb_on_head
    YOU_INVULN_FRAMES = 0x14,        // campaign respawn: invuln_ms = mspf * 0x14
    YOU_FLY_OFF_TYPE = 9,            // death_type that flies up (y -= value 0x6a per mspf)
    YOU_DIE_ALIVE_FRAMES = 0x19,     // a dying player counts alive while anim < value 0x19 (also the taunt frame)
    YOU_SPREAD_MARGIN = 10,          // disease spread: |dx| <= cell_w - 10 && |dy| <= cell_h - 10
    YOU_WARP_SPIN_FRAMES = 8,        // action 6/7 end when action_frame > 8
    YOU_JOY_LOW = 0x1e, YOU_JOY_HIGH = 0x46, // joystick axis thresholds (< low / > high)
    YOU_JOY_KFACE_ON = 0x4a, YOU_JOY_KFACE_OFF = 0x8a, // joystick button combos (with the stick up)
    YOU_KFACE_DX = 4, YOU_KFACE_DY = 0x22,           // kface head drawn at (x - 4, y - 0x22), colour 0
    YOU_PICKUP_STREAK_FIRST = 7, YOU_PICKUP_STREAK_EVERY = 5, YOU_PICKUP_STREAK_MAX = 0x32,
    YOU_FATAL_CODE = 0x69,
    YOU_MSG_DRAW = 0x20, YOU_MSG_PLAYER_WINS = 0x21, YOU_MSG_TEAM_WINS = 0x22, YOU_MSG_SCORE = 0x25,
    YOU_SCORE_TEXT_FLAGS = 0x5a,     // graf_print's ebx in you_update_all
};

// ---- sounds (tunes ids) ----
enum : uint32_t {
    YOU_SND_DIE = 0x12c,             // you_die tunes_play
    YOU_SND_DIE_TYPE = 0x154,        // + death_type: you_die tunes_play_exact
    YOU_SND_DISEASE_TYPE = 0xbb8,    // + 50 * d: you_catch_disease (1 in 3)
    YOU_SND_DISEASE = 0x8fc,         // ... otherwise
    YOU_SND_POWERUP = 0x190,         // you_pickup_powerup (most types)
    YOU_SND_JELLY = 0x87,            // jelly pickup
    YOU_SND_STREAK = 0x578,          // pickups 7, 12, 17, ...
    YOU_SND_WARP = 0x532,            // player_step
    YOU_SND_TRAMPOLINE = 0x15e,      // player_step
    YOU_SND_DIE_TAUNT = 0x2bc,       // player_update E at anim 25 (1 in value 0x5f)
    YOU_SND_NO_DROP = 0x28,          // drop refused on a warp
    YOU_SND_LAST_BOMB = 0x4b0,       // dropping the last bomb (1 in value 0x28a)
    YOU_SND_DROP = 0x64,
    YOU_SND_DROP_AUTO = 0x226,       // autodrop disease
};

// ---- value_get numbers ----
enum : uint32_t {
    YOU_VAL_DIE_ALIVE = 0x19,        // dying player counted alive while anim < this
    YOU_VAL_FREEZE_FRAMES = 0x1e,    // you_reset_round: you_freeze_ms = this * mspf
    YOU_VAL_SHOW_INDEX_FRAMES = 0x20,// you_reset_round: you_show_index_ms = this * mspf
    YOU_VAL_FUSE_FRAMES = 0x29,      // fuse_frames
    YOU_VAL_SPEED = 0x2a,            // base speed
    YOU_VAL_START_POWER = 0x32,      // + type: start count (also the limit for exclusives / drops)
    YOU_VAL_SKATE_SPEED = 0x5a,      // per skate
    YOU_VAL_CLOG_SPEED = 0x5b,       // per clog
    YOU_VAL_TAUNT_ODDS = 0x5f,
    YOU_VAL_HURRY_SECONDS = 0x65,    // campaign respawn: only while remaining >= this (world_lib.h: the hurry)
    YOU_VAL_DEATH_TYPES = 0x69,      // death_type = rand() % this + 1
    YOU_VAL_FLY_SPEED = 0x6a,        // death 9: px up per mspf
    YOU_VAL_SCORE_Y = 0x71,          // + (i & 1)
    YOU_VAL_SCORE_X = 0x73,          // + i / 2
    YOU_VAL_SPREAD_WAIT = 0x81,      // frames before a fresh carrier can pass a disease on
    YOU_VAL_DISEASE_LEN = 0x82,      // + d: disease length in nominal frames
    YOU_VAL_CORNERHEADS = 0x14a,     // number of cornerhead animations
    YOU_VAL_INPUT_LAG = 0x1c2,       // + current_field: input delay ms (humans)
    YOU_VAL_POWER_CAP = 0x226,       // + type: cap (0 = none)
    YOU_VAL_LAST_BOMB_ODDS = 0x28a,
    YOU_VAL_LAST_BOMB_MIN = 0x28b,   // powers[0] >= this for the last-bomb sound
    YOU_VAL_LIFT_FRAMES = 0x299,     // lifting: no moving / no throwing while action_frame <= this
    YOU_VAL_HEAD_DROPS = 0x29e,      // you_bomb_on_head: drops = rand() % value 0x29f + this
    YOU_VAL_HEAD_DROPS_RAND = 0x29f,
    YOU_VAL_JUMP_FRAMES = 0x2a8,     // trampoline jump length (landing at half)
    YOU_VAL_JUMP_HEIGHT = 0x2a9,     // px per frame of the arc
    YOU_VAL_SPARKLE_SECONDS = 0x3f2, // sparkles stop after this many elapsed seconds (0 = never)
    YOU_VAL_CAMPAIGN_KILL = 0x514,   // points for killing an AI in a campaign
    YOU_VAL_DISEASE_COPY = 0x7b,     // -> you_disease_copy (game_init_timing)
    YOU_VAL_CURE_FLAG = 0x7a,        // -> you_cure_flag
    YOU_VAL_CURE_CHANCE = 0x7c,      // -> you_cure_chance
    YOU_VAL_CURE_ODDS = 0x7d,        // -> you_cure_odds (max(it, 1))
};

// String literals (addresses only): 0x45a140 "Ignoring a network player's supposed death.\n", 0x45a16d
// "you_getinput(): unknown input type (.intype): %u\n", 0x45a19f "die green %d", 0x45a1ac "player %u, godir is
// invalid (%d)!", 0x45a1ce "walkbomb %s", 0x45a1da "walk %s", 0x45a1e2 "standbomb %s", 0x45a1ef "stand %s",
// 0x45a1f8 "kick %s", 0x45a200 "punch %s", 0x45a209 "pickup %s", 0x45a213 "spin", 0x45a218 "cornerhead %u",
// 0x45a226 "invalid special_animno: %u\n", 0x45a242 "shadow", 0x45a249 "kface %s", 0x45a252 "goldman", 0x45a25a
// "xxx", 0x45a25e "you.c", 0x45a264 "*** player %u gets %u points\n", 0x45a282 "copied to player %u\n".
// Local buffers: player_update name [ebp-0x78] (100 bytes), fatal [ebp-0x110] / [ebp-0x1ac], kface [ebp-0x218];
// you_getinput fatal [ebp-0xac]; you_update_all score [ebp-0x74].

#pragma pack(push, 1)

// One input-lag entry (you_player_tables[i][30], heap).
struct you_lag_entry {
    int32_t age_ms;          // +0x00 += frame_ms per frame; 0 for the newest
    int32_t dir;             // +0x04 godir at that frame (-1 none); you_reset_round fills {0, -1}
};
static_assert(sizeof(you_lag_entry) == 8, "lag entry");

// A player (0x98 bytes, players[10] at 0x461bc4). Every field the 54 functions touch; unk_* are untouched here.
// bomb_lib.h's bomb_player_view is a subset with the same offsets (x, y, dir, anim, color, index, action,
// action_frame, held_bomb) -- all agree with this record.
struct you_player {
    int32_t state;           // +0x00 0 = not in play (respawn while lives > 0), 1 = in play
    int32_t death_type;      // +0x04 "die green %d" number (you_kill: rand % value 0x69 + 1; 9 = flies off; die
                             //       sound 0x154 + it); 0 at respawn
    int32_t dying;           // +0x08 1 from you_die until the die animation ends (FINISH)
    int32_t bomb_serial;     // +0x0c network bomb id counter 0..24 (you_drop_bomb)
    uint8_t control;         // +0x10 YOU_CTRL_*
    uint8_t control_num;     // +0x11 keyboard set (0 / non-zero = set 1) or joystick number
    uint8_t unk_12[0x02];    // +0x12
    int32_t spawn_x;         // +0x14 px: respawn position (you_reset_round), also the warp destination
    int32_t spawn_y;         // +0x18 px
    int32_t x;               // +0x1c px: cell centre x when centred
    int32_t y;               // +0x20 px: the cell's bottom row when centred
    int32_t step_dx;         // +0x24 player_step: this pixel step (0 / +-1, or +-along when snapping back)
    int32_t step_dy;         // +0x28
    int16_t dir;             // +0x2c facing 0..3 (dword +0x2a >> 16); you_reset_round: 2 (S)
    int16_t godir;           // +0x2e wanted direction this frame, -1 none (dword +0x2c >> 16); G resets it
    uint16_t anim;           // +0x30 walk: ++ per pixel step; stand: ++ per frame (drawn as anim / 3); dying: the
                             //       die ANI state (0 from you_die); bomb_update writes 0 while carrying
    int16_t anim_timer;      // +0x32 dying: ms accumulator (+= frame_ms; while > 0 ++anim, -= mspf)
    uint8_t unk_34[0x02];    // +0x34
    uint8_t btn1_prev;       // +0x36 btn1 of the previous frame (G); AUTODROP forces 0
    uint8_t btn2_prev;       // +0x37
    uint8_t btn1;            // +0x38 drop / grab / hold (set by you_getinput, by I while lifting, by AUTODROP)
    uint8_t btn2;            // +0x39 special: stop kicked bombs / punch / detonate triggers (edge)
    int16_t stun;            // +0x3a frames left (you_bomb_on_head 0x10): no input; action 3 ends at 0
    uint8_t color;           // +0x3c remap colour (index, or 0/2 by team); bomb_place's colour
    uint8_t unk_3d;          // +0x3d
    int16_t index;           // +0x3e player index (= the bombs' owner), set by you_reset_round
    uint8_t unk_40[0x0a];    // +0x40
    int16_t fuse_frames;     // +0x4a value 0x29 (you_reset_round); you_drop_bomb's fuse (dword +0x48 >> 16)
    uint8_t unk_4c[0x02];    // +0x4c
    int16_t action;          // +0x4e YOU_ACT_*
    int16_t action_frame;    // +0x50 frame of the action (ACTION_TICK)
    int16_t action_timer;    // +0x52 ms accumulator of the action
    uint8_t team;            // +0x54 0/1 (you_init: i & 1); indexes 2-entry arrays unchecked
    uint8_t triggers_used;   // +0x55 trigger bombs handed out this round (< powers[0] for another; reset by a
                             //       trigger pickup and you_reset_round)
    uint8_t powers[15];      // +0x56 count per POWER_* type (see WHAT IT IS)
    uint8_t pickups;         // +0x65 power-ups picked (not diseases): streak sound, wraps 0x32 -> 7
    int16_t invuln_ms;       // +0x66 you_die does nothing while != 0 (campaign respawn), -= frame_ms
    uint8_t lives;           // +0x68 respawns left (1 at round start, spent by the first update)
    uint8_t unk_69;          // +0x69
    int16_t points;          // +0x6a wins / score (you_award_winner, you_add_points, the score text)
    int16_t kills;           // +0x6c
    uint8_t unk_6e[0x02];    // +0x6e
    int32_t speed;           // +0x70 base speed (value 0x2a)
    int32_t travel;          // +0x74 movement accumulator: += speed, -= 100 per pixel (player_step); death 9
                             //       reuses it as a ms accumulator
    int32_t disease_ms;      // +0x78 0 healthy, else ms since caught (from 1); bit 3 -> blink colour
    int32_t disease_len_ms;  // +0x7c cured when disease_ms > this
    int32_t spread_wait;     // +0x80 frames before this carrier passes it on (value 0x81), -- per frame
    uint8_t diseases[14];    // +0x84 YOU_DIS_* flags
    uint8_t spawned;         // +0x92 0 -> the next update scatters hidden power-ups around spawn_x/_y
    uint8_t unk_93;          // +0x93
    bomb_rec* held_bomb;     // +0x94 carried bomb (player_grab_bomb); cleared by the THROW in Q, NOT by you_die
};
static_assert(sizeof(you_player) == 0x98, "player record");
static_assert(offsetof(you_player, death_type) == 0x04, "player death type");
static_assert(offsetof(you_player, dying) == 0x08, "player dying");
static_assert(offsetof(you_player, bomb_serial) == 0x0c, "player bomb serial");
static_assert(offsetof(you_player, control) == 0x10, "player control");
static_assert(offsetof(you_player, control_num) == 0x11, "player control num");
static_assert(offsetof(you_player, spawn_x) == 0x14, "player spawn x");
static_assert(offsetof(you_player, x) == 0x1c, "player x");
static_assert(offsetof(you_player, step_dx) == 0x24, "player step dx");
static_assert(offsetof(you_player, dir) == 0x2c, "player dir");
static_assert(offsetof(you_player, godir) == 0x2e, "player godir");
static_assert(offsetof(you_player, anim) == 0x30, "player anim");
static_assert(offsetof(you_player, anim_timer) == 0x32, "player anim timer");
static_assert(offsetof(you_player, btn1_prev) == 0x36, "player btn1 prev");
static_assert(offsetof(you_player, btn1) == 0x38, "player btn1");
static_assert(offsetof(you_player, btn2) == 0x39, "player btn2");
static_assert(offsetof(you_player, stun) == 0x3a, "player stun");
static_assert(offsetof(you_player, color) == 0x3c, "player colour");
static_assert(offsetof(you_player, index) == 0x3e, "player index");
static_assert(offsetof(you_player, fuse_frames) == 0x4a, "player fuse");
static_assert(offsetof(you_player, action) == 0x4e, "player action");
static_assert(offsetof(you_player, action_frame) == 0x50, "player action frame");
static_assert(offsetof(you_player, action_timer) == 0x52, "player action timer");
static_assert(offsetof(you_player, team) == 0x54, "player team");
static_assert(offsetof(you_player, triggers_used) == 0x55, "player triggers used");
static_assert(offsetof(you_player, powers) == 0x56, "player powers");
static_assert(offsetof(you_player, pickups) == 0x65, "player pickups");
static_assert(offsetof(you_player, invuln_ms) == 0x66, "player invuln");
static_assert(offsetof(you_player, lives) == 0x68, "player lives");
static_assert(offsetof(you_player, points) == 0x6a, "player points");
static_assert(offsetof(you_player, kills) == 0x6c, "player kills");
static_assert(offsetof(you_player, speed) == 0x70, "player speed");
static_assert(offsetof(you_player, travel) == 0x74, "player travel");
static_assert(offsetof(you_player, disease_ms) == 0x78, "player disease ms");
static_assert(offsetof(you_player, disease_len_ms) == 0x7c, "player disease len");
static_assert(offsetof(you_player, spread_wait) == 0x80, "player spread wait");
static_assert(offsetof(you_player, diseases) == 0x84, "player diseases");
static_assert(offsetof(you_player, spawned) == 0x92, "player spawned");
static_assert(offsetof(you_player, held_bomb) == 0x94, "player held bomb");
static_assert(offsetof(you_player, x) == offsetof(bomb_player_view, x), "view x");
static_assert(offsetof(you_player, color) == offsetof(bomb_player_view, color), "view colour");
static_assert(offsetof(you_player, held_bomb) == offsetof(bomb_player_view, held_bomb), "view held");

#pragma pack(pop)

// ---- you.c's globals ----
#define you_players            ((you_player*)0x461bc4)     // players[10] (static)
#define you_players_end        0x4621b4u                   // one past players[9]
#define you_loop_last_player   0x46211cu                   // players + 9*0x98: EAX after the paired loops
#define you_player_tables      G(you_lag_entry**, 0x4621c8) // [10] heap tables of 30 entries (you_init)
// sparkles: effect_sparkles (world_lib.h, 0x4621cc), mem_calloc'd / freed here
#define you_team_in_play       ((int32_t*)0x4621b4)        // [2] team seen in play this frame (player_update D)
#define you_team_alive         ((int32_t*)0x4621bc)        // [2] alive players per team this frame (E / F)
#define you_saved_team_play    G(int32_t, 0x4621c4)        // players_save_controls' copy of opt_team_play
#define you_alive_count_now    G(int32_t, 0x4621d0)        // alive (and dying with anim < value 0x19) this frame
#define you_alive_count_last   G(int32_t, 0x4621d4)        // = now, at the end of you_update_all (you_get_alive_count)
#define you_in_play_last       G(int32_t, 0x4621d8)        // = you_in_play_count at the end (you_get_alive_humans)
#define you_teams_alive        G(int32_t, 0x4621dc)        // teams with alive players (you_get_alive_count, team play)
#define you_freeze_ms          G(int32_t, 0x4621e0)        // > 0: nobody reads input (round start), -= frame_ms
#define you_in_play_count      G(int32_t, 0x4621e4)        // players (team play: teams) in play this frame (D)
#define you_show_index_ms      G(int32_t, 0x4621e8)        // > 0: players drawn in their index colour, -= frame_ms
#define you_saved_num          ((int32_t*)0x461b74)        // [10] players_save_controls: num
#define you_saved_control      ((int32_t*)0x461b9c)        // [10] players_save_controls: control
#define you_kface_player       G(int32_t, 0x45be3c)        // kface_player: drawn with the kface head, -1 none
#define you_stat_deaths        G(int32_t, 0x4642b0)        // stats +0x14: you_die calls past the guards
#define you_stat_ai_deaths     G(int32_t, 0x4642b4)        // stats +0x18: ... of AI players
#define you_stat_steps         G(int32_t, 0x4642bc)        // stats +0x20: player_step iterations

// ---- other modules' globals read / written here ----
#define you_start_x            ((int32_t*)0x46460c)        // player_start_x[10] (columns; negative = from the right)
#define you_start_y            ((int32_t*)0x46465c)        // player_start_y[10]
#define you_keydefs            ((const int32_t*)0x4645bc)  // opt_keydefs: 2 sets x 10 scancodes (up, right, down,
                                                           // left, btn1, btn2, ...); set 1 at +10 dwords
#define you_key_state          ((const uint8_t*)0x4a2ba0)  // gnw key_state[256]
#define you_powerup_forbidden  ((const int32_t*)0x4647e0)  // scheme_powerup_forbidden[13]
#define you_goldman_winner     G(int32_t, 0x46492c)        // roulette's winner: player index, or 0/2 by team; -1 none
#define you_demo_mode          G(int32_t, 0x464938)        // attract mode (menu_main): no sparkles
#define you_disease_copy       G(int32_t, 0x464a78)        // value 0x7b: a spread disease stays with the giver too
#define you_cure_flag          G(int32_t, 0x464a74)        // value 0x7a: read by you_cure_diseases, result unused
#define you_cure_chance        G(int32_t, 0x464980)        // value 0x7c: pickups may cure (rand % you_cure_odds == 0)
#define you_cure_odds          G(int32_t, 0x46498c)        // max(value 0x7d, 1) (idiv: 0 faults)
#define you_opt_team_play      G(int32_t, 0x464964)        // opt_team_play
#define you_opt_win_by_kills   G(int32_t, 0x46497c)
#define you_opt_goldman        G(int32_t, 0x4648bc)
#define you_opt_assign_keyboards G(int32_t, 0x464968)
#define you_opt_random_start   G(int32_t, 0x464ae8)
#define you_opt_lost_net_revert_ai G(int32_t, 0x464928)
#define you_opt_smallmemory    G(int32_t, 0x464824)
#define you_campaign_active    G(int32_t, 0x46489c)        // = world_campaign_active
#define you_main_window        G(int32_t, 0x464ae4)        // graf_print's window (score text)

// Reused from world_lib.h / bomb_lib.h: world_frame_ms, world_ms_per_frame (mspf), world_current_field,
// world_dir_dx / _dy, map_arena_w / _h, map_cell_w / _h, effect_sparkles / world_sparkle, flame_rec, power_rec /
// POWER_*, world_extra / EXTRA_*, MAP_CELL_*, WORLD_NET_*, bomb_rec, bomb_opt_conveyor_speed.
//
// Function signatures (watcall; results in eax):
//   you_enforce_powerup_limits(p)  you_die(p, killer)  you_die_remote(i, death_type, killer)  you_kill(p, killer)
//   -> 0/1  you_cure_diseases(p)  you_catch_disease(p, with_sound)  you_enforce_powerup_limit(p, type)
//   you_pickup_powerup(p, power_rec*)  you_getinput(p) -> 0/1  you_drop_bomb(p, col, row, delay_frames)
//   player_step(p) -> 1 killed / 0  player_update(p)  you_spawn_sparkle(p)  you_update_all()  you_clear_controls()
//   you_clear_network_controls()  you_assign_default_controls() -> n  you_free()  you_init()  you_reset_round()
//   you_shuffle_start_positions()  you_count_active() -> n  you_get_alive_humans() -> n  you_get_alive_count() -> n
//   you_find_winner(char* buf or 0) -> index / team / -1  you_get_points(i)  you_get_kills(i)
//   you_award_winner(points)  you_add_points(i, n)  you_player_at_cell(col, row) -> you_player* / 0
//   you_local_player_at_cell(col, row)  you_get_control(i, int* type, int* num)  you_set_control(i, type, num)
//   you_cycle_control(i)  you_bomb_on_head(p)  you_count_control_conflicts() -> n  you_resolve_control_conflicts()
//   you_count_sides() -> n  you_drop_network_player(i)  you_cell_clear_of_players(col, row, dist) -> 0/1
//   you_get_team(i)  you_set_team(i, t)  you_no_humans() -> 0/1  players_save_controls()  players_restore_controls()
//   player_set_field_6a(i, points)  player_set_field_6c(i, kills)  player_set_name(i, const uint8_t powers[15])
//   player_set_net_info(i, ms, len, const uint8_t diseases[14])  player_set_watched(i)
//   player_pick_random_target(p) -> you_player* / 0  player_release_ai_slot(i)  player_is_active_alive(i) -> 0/1
//   player_reserve_ai_slot()
// Outside callees (addresses in game_api.h): ai_think(index, p), campaign_reset_clear_timer, net_get_player_state
// (i, &a, &x, &y; &dir, &anim) ret 8, net1_set_player_state(i, 1, x, y; dir, 0) ret 8, net1_send_player_state(i,
// state, x, y; dir, anim) ret 8, net1_send_bomb_drop(col, row, type, colour; owner, range, fuse, delay, id) ret
// 0x14, bomb_place (bomb_lib.h) ret 0x18, net1_send_player_score / _killed / _disease / _powers / _intype,
// net1_send_bomb_release(id), net1_send_selected_player(i), joy_get(n, &x, &y, &buttons), joy_poll,
// joy_is_connected(n), extra_at_cell, extra_warp_target(e, &col, &row), roulette_get_result, misc_dir_name(dir & 3),
// misc_get_message(n), misc_noop, graf_print(win, text, flags, x; y, colour, text_colour) ret 0xc,
// graf_player_color(i), graf_player_text_color(i), graf_queue_frame(x, y, frame), graf_queue_frame_player(x, y,
// frame, colour), tunes_play, tunes_play_exact, clock_get_remaining / _elapsed, clock_expired, value_get, rand,
// sprintf / gnw_debug_print (cdecl), strcpy, memcpy(dst, src, n), abs, mem_calloc, mem_free, misc_register_deinit,
// clue, misc_fatal_exit.
