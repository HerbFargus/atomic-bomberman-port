// ai_lib.h -- shared description of BM95's computer players and campaign aliens: ai.c (the per-AI-player state,
// ai_think and its behaviours), search.c (a breadth-first "walker" search over a 20 x 20 obstacle grid) and
// aliens.c (the campaign's rovers and ghosts), so every transcription of these 43 functions uses the same names.
// Builds on you_lib.h (players), bomb_lib.h (bombs, the influence grid) and world_lib.h (map, flames, power-ups).
//   aliens  0x4017be-0x40200c  aliens_shutdown 0x4017be, aliens_cell_passable 0x4017fa, aliens_init 0x401886,
//           aliens_clear_all 0x4018c3, aliens_alloc 0x401914, aliens_stop 0x40197f, aliens_reset 0x401994,
//           aliens_spawn_random 0x4019c2, aliens_spawn_rovers 0x401aae, aliens_spawn_ghosts 0x401b05,
//           aliens_update_one 0x401b5c-0x401f76 (1 KB), aliens_update_all 0x401f76-0x40200c
//   search  0x40902a-0x40a0c2  search_set_cell 0x40902a, search_get_cell 0x409083, ai_danger_map 0x4090e7,
//           search_reset_grid 0x4091a0, search_alloc_walker 0x4091c9, search_shutdown 0x409231, search_init
//           0x409264, search_path_to 0x4092a1, search_find_safe_cell 0x40970b, search_find_powerup 0x409c1f
//   ai      0x40a0c2-0x40bee7  ai_shutdown 0x40a0c2, ai_init 0x40a0fe, ai_reset 0x40a140, ai_think 0x40a1c6,
//           ai_shuffle_dir_offset 0x40a4f7, ai_cell_open 0x40a542, ai_cell_safe 0x40a59d, ai_behave_random_step
//           0x40a628, ai_avoid_flame 0x40a76e, ai_behave_wander 0x40a81f, ai_behave_patrol 0x40a994,
//           ai_behave_bomb_player 0x40abed, ai_behave_bomb_bricks 0x40ad8d, ai_find_bomb_in_line 0x40af20,
//           ai_most_open_dir 0x40b046, ai_behave_escape_danger 0x40b20f, ai_behave_dodge_bombs 0x40b594,
//           ai_behave_chase_player 0x40b8c2, ai_behave_seek_powerup 0x40baf5, ai_behave_trigger 0x40bd44,
//           ai_behave_punch_bomb 0x40be02 (ends 0x40bee7)
// Each function ends where the next "=== " header starts in `python tools/disrange.py 4017be 40200c` /
// `python tools/disrange.py 40902a 40bee7`. No x87 anywhere in either range (checked: no f* mnemonic). No jump
// tables (no `jmp dword ptr [...]`): every switch is a compare chain. ONE indirect call: ai_think's `call dword ptr
// [edx]` at 0x40a404 through the behaviour table ai_behaviours (0x45ba78, 8 entries + a 0 terminator; see below).
//
// WHAT IT IS
//  - AI players are ordinary players (you_lib.h, control == YOU_CTRL_AI). player_update (J) calls
//    campaign_reset_clear_timer() and then ai_think(index, p) instead of you_getinput; ai_think only WRITES INPUT:
//    p->godir (+0x2e word, -1 = stand), p->btn1 / p->btn2 and their _prev bytes (an AI forces a button EDGE by
//    writing btn_prev = 0, btn = 1). It never moves the player itself. An AI's godir skips the REVERSE disease and
//    the input-lag tables (both are "control != 1" in player_update).
//  - Per-AI state: ai_records = 10 heap records of 0x44 bytes (mem_calloc'd once by ai_init), indexed by PLAYER
//    INDEX (ai_records[i] belongs to players[i]); ai_current points at the one ai_think is running for (the
//    behaviours read ONLY ai_current, never ai_records[]). Nothing ties a record to a round: ai_reset (once per
//    match, menu_player_setup) zeroes all 10 and rolls each personality; a round change keeps tasks / targets.
//  - Behaviours: ai_think runs ai_behaviours[0..] in order until one returns non-zero:
//      grab/throw (ai_behave_trigger -- MISNAMED, it is the GRAB power), ai_behave_punch_bomb,
//      ai_behave_escape_danger, ai_behave_bomb_bricks, ai_behave_bomb_player, ai_behave_seek_powerup,
//      ai_behave_chase_player, ai_behave_wander.
//    NOT in the table and with NO caller anywhere in the EXE (dead code, still transcribed): ai_cell_open,
//    ai_behave_random_step, ai_behave_patrol, ai_behave_dodge_bombs (and so ai_find_bomb_in_line /
//    ai_most_open_dir, whose only caller is dodge_bombs).
//  - The two grids the AI reads:
//    * search_base_grid / search_grid ("ai_danger_map" is MISNAMED: it is an OBSTACLE map): 20 x 20 int32,
//      COLUMN-MAJOR (grid[x * 20 + y]), static. ai_danger_map rebuilds the base once per frame_no: 1 where
//      map_cell != BLANK (solid, brick, pending -1) or bomb_at, else 0, for x < arena_w, y < arena_h (cells past
//      that keep stale values; arena_w or arena_h > 20 would write past the grid). Each search starts with
//      search_reset_grid (search_grid = copy of the base) and marks visited cells with (first_dir + 1) + 10 =
//      11..14. search_get_cell off the arena (arena_w / arena_h, not 20) reads 1 (blocked).
//    * bombs_influence (bomb_lib.h): the DANGER grid, 0 = safe, bomb age + 100 / 1000 under flames, rebuilt by
//      bomb_update. ai_cell_safe, ai_behave_escape_danger and search_find_safe_cell read it through
//      bombs_influence_get. Note it is built by bomb_update / flames, which run BEFORE you_update_all in the
//      frame, so the AI sees this frame's danger.
//  - Search (search.c): up to 100 "walkers" (heap, 0x18 bytes each, mem_calloc'd by search_init). Every search
//    (search_path_to, search_find_safe_cell, search_find_powerup -- three near-copies of one loop) is:
//      turn = rand() % 2 * 2 - 1 (+1 or -1: which side is "left"); search_reset_grid();
//      [path_to only: start == target -> straight to OUT, walkers untouched]
//      every walker: active = 0, memset 0x18 (the active store comes first, then the memset);
//      SEED: for d = 0..3: (nx, ny) = start + (dx[d], dy[d]); search_get_cell(nx, ny) == 0 -> w =
//        search_alloc_walker() (0 -> clue "can't make initial 4 walks!", misc_fatal_exit(0x69)); w = {active 1,
//        x nx, y ny, first d + 1, dir d, fresh 1}. The START cell is never marked; seeds are not marked either.
//      ROUND (repeat): live = 0; for each of the 100 walkers in array order, active ones only:
//        ++live; blocked = 0;
//        fresh == 2 -> fresh = 1, NEXT WALKER (born this round in a later slot: waits one round);
//        fresh == 0 && search_get_cell(x, y) != 0 -> blocked = 1 (another walker marked my cell);
//        fresh = 0;
//        HERE test: search_get_cell(x, y) == 0 && <goal at (x, y)> -> result = first; OUT.
//        !blocked -> search_set_cell(x, y, first + 10);
//        for s = -1, +1: d = (s * turn + dir) & 3; (nx, ny) = (x, y) + (dx[d], dy[d]);
//          SIDE test: search_get_cell(nx, ny) == 0 && <goal at (nx, ny)> -> result = first; OUT.
//          search_get_cell(nx, ny) == 0 (called AGAIN) -> n = search_alloc_walker(); n == 0 -> clue("can't clone
//          to the side"), misc_fatal_exit(0xa) (REACHABLE: more than 100 live walkers); ++live; n = {active 1,
//          nx, ny, first = w->first, dir d, fresh = (n > w, unsigned pointer compare) ? 2 : 1};
//          search_set_cell(nx, ny, n->first + 10).
//        d = dir & 3; (nx, ny) = (x, y) + (dx[d], dy[d]);
//          AHEAD test: search_get_cell(nx, ny) == 0 && <goal at (nx, ny)> -> result = first; OUT.
//          blocked || search_get_cell(nx, ny) != 0 -> active = 0 (the get_cell is skipped when blocked);
//          x = nx; y = ny (also when it just died).
//      after the 100: live > peak -> peak = live; ++rounds; rounds > max_rounds -> live = 0, result = 0;
//      live != 0 -> next ROUND.
//      OUT: write the out pointers (each only when non-null; the order matters for EAX, see each function).
//    "first" (+0x0c) = the seed direction + 1, inherited by every clone: the answer is the first step to take.
//    live counts a newborn twice in its birth round (at birth and when its own slot is visited, if later).
//    The goal tests differ per search: path_to = (x, y) == target; find_safe = influence (see there);
//    find_powerup = power_at -- of the WALKER'S OWN cell in all three tests (see QUIRKS).
//  - Aliens (aliens.c, campaign only): 100 heap records of 0x98 bytes (mem_calloc'd once by aliens_init), the
//    player record's layout (spawn_x/_y +0x14/+0x18, x/y +0x1c/+0x20 in PIXELS, dir +0x2c, anim +0x30, speed
//    +0x70, travel +0x74, spawned +0x92). Type 1 rover ("rover %s": walks BLANK cells), type 2 ghost ("ghost %s":
//    walks anything but SOLID, i.e. through bricks); bombs block both. They walk straight, at each cell centre
//    turn left/right with 1 in value 0x4b0 odds (always when blocked). A flame on its cell marks it dying (the
//    flame's owner scores value 0x51e for a rover, 0x528 for a ghost) and the next update frees it; a non-AI
//    player on its cell is you_kill'ed (killer -1). campaign_start_stage: aliens_reset, aliens_spawn_ghosts(stage
//    ghosts, ghost speed), aliens_spawn_rovers(stage rovers, rover speed) (CampaignStage +0x60/+0x64 then
//    +0x58/+0x5c, hook/rw_campaign_data.cpp). campaign_check_stage_end (per frame, campaign only) calls
//    aliens_update_all first and ends the stage once aliens_alive == 0 and campaign_clear_timer (+= frame_ms
//    while no aliens; zeroed by campaign_reset_clear_timer, i.e. by every AI player's update) reaches
//    2 * value 0x19 * mspf.
//
// PER-FRAME CYCLE (arena_frame; see world_lib.h for the whole frame)
//   ... bombs_update_early (influence rebuilt), ..., flame_update_draw, arena_enclose,
//   you_update_all -> player_update(p) per player: AI players -> campaign_reset_clear_timer(); ai_think(index, p)
//     (only when the player can move and you_freeze_ms == 0: see you_lib.h J),
//   campaign_check_stage_end (campaign only) -> aliens_update_all -> aliens_update_one per live alien (draws them),
//   bombs_update_late ...
//   ai_think(index, p):
//     1. heap churn: q = mem_malloc(rand() % 1000 + 100, "ai.c", 0xca); mem_free(q, "ai.c", 0xca)  (1 rand)
//     2. ai_danger_map()  (once per frame_no; the base grid)
//     3. index < 0 || index >= 10 -> return (EAX = ai_danger_map's)
//     4. ai_current = &ai_records[index]; col (+0x30) = (int16)map_px_to_col(p->x); row (+0x32) =
//        (int16)map_px_to_row(p->y); offx (+0x28) = (int16)map_px_offset_x(p->x); offy (+0x2a) =
//        (int16)map_px_offset_y(p->y); d = p->dir & 3 (word & 3, sign-extended); along (+0x2c) = 16-bit
//        offx*dx[d] + offy*dy[d]; perp (+0x2e) = 16-bit offy*dx[d] - offx*dy[d] (16-bit imuls; never read).
//     5. p->x < 0 || p->y < 0 || col < 0 || row < 0 (int16) -> FATAL sprintf(buf [ebp-0x78], "player %u offscreen
//        at %d, %d!\n" 0x458b76, index, p->x, p->y), clue(buf), misc_fatal_exit(0x69).
//     6. personality (+0x00 word) != 0 -> FATAL sprintf(buf [ebp-0xe0], "unknown AI personality type: %u"
//        0x458b96, (int16)personality), clue, misc_fatal_exit(0x69). (ai_reset rolls it as rand() % max(value
//        0x384, 1): any value 0x384 > 1 makes this reachable.)
//     7. for (i = 0; ai_behaviours[i] != 0; ++i) if (call ai_behaviours[i] with EAX = p, EDX = &ai_behaviours[i]
//        (the slot address), EBX/ECX leftovers (ECX = 0x458b71) -- every behaviour pushes and ignores them) != 0)
//        break;
//     8. col / row recomputed (px_to_col then px_to_row) and the same offscreen test -> FATAL with buf
//        [ebp-0x144], format 0x458bb6 (same text).
//     9. heap churn again: mem_malloc(rand() % 1000 + 100, "ai.c", 0x108); mem_free(q, "ai.c", 0x108). EAX =
//        mem_free's.
//   The mem_malloc arguments are EAX = size, EDX = ECX = 0x458b71, EBX = line (EBX/ECX are set before the rand).
//
// WHO CALLS WHOM (args: watcall EAX, EDX, EBX, ECX, then stack, callee pops; EAX at every return; [] = outside the
// module). "col/row" = ai_current->col/row (int16, read as dword +0x2e >> 16 / dword +0x30 >> 16). dx/dy =
// world_dir_dx/_dy (N E S W). "safe(c, r)" = ai_cell_safe. "AVOID" = ai_avoid_flame(p), then return p->godir
// (read as dword +0x2c >> 16) == -1 ? 0 : 1. Behaviours take EAX = p and return 0/1 (EAX = their [ebp-4]).
//  ---- aliens ----
//   aliens_shutdown() -> aliens_list != 0 -> [mem_free](list, "aliens.c" 0x458068, 0x2a), list = 0. EAX:
//     mem_free's, or the entry EAX when null. Registered by aliens_init (misc_register_deinit).
//   aliens_cell_passable(col, row) -> [bomb_at] -> 0; aliens_cur_type == 2 (ghost) -> map_cell != SOLID; else
//     map_cell == BLANK. EAX 0/1. Reads the GLOBAL aliens_cur_type, not the alien. Caller: aliens_update_one.
//   aliens_init() -> aliens_list = [mem_calloc](eax 0x64, edx 0x98, ebx "aliens.c", ecx 0x41);
//     [misc_register_deinit](aliens_shutdown). EAX = its. Unchecked. Caller: game_init_timing (last of the inits).
//   aliens_clear_all() -> for i < 100: [memset](&list[i], 0, 0x98). EAX = list + 99*0x98 (loop leftover). A null
//     list faults. Caller: aliens_reset.
//   aliens_alloc() -> first record with state == 0: memset 0x98, EAX = it (state stays 0: the caller sets it);
//     none: EAX 0. Caller: aliens_spawn_random.
//   aliens_stop() -> nothing (EAX = entry EAX). Caller: campaign_end.
//   aliens_reset() -> aliens_clear_all(); aliens_alive = 1; campaign_clear_timer = 0. EAX = clear_all's
//     (list + 99*0x98). Caller: campaign_start_stage.
//   aliens_spawn_random() (EAX ignored) -> a = aliens_alloc(); 0 -> EAX 0. Up to 200 tries: c = rand() %
//     arena_w; r = rand() % arena_h; map_cell(c, r) == SOLID -> next try; [you_cell_clear_of_players](c, r, 3) == 0
//     -> next try; a->state = 1; a->x = a->spawn_x = map_col_to_px(c); a->y = a->spawn_y = map_row_to_px(r);
//     EAX = a. 200 failures: EAX 0 (the memset record stays free). BRICK cells are allowed (a rover's first update
//     clears its cross). rand: 2 per try. Heap: the record.
//   aliens_spawn_rovers(count, speed) / aliens_spawn_ghosts(count, speed) -> for i < count: a =
//     aliens_spawn_random(); a -> a->speed = speed, a->type = 1 (rovers) / 2 (ghosts). EAX = the final i (count,
//     or 0 when count <= 0). EDX is NOT preserved (an argument): it ends as the last spawned alien, or speed
//     when none spawned. Caller: campaign_start_stage (ghosts first).
//   aliens_update_one(a) (EAX = a; aliens_cur_type must already be a's type -- aliens_update_all sets it):
//     1. type == 1 && spawned (+0x92 byte) == 0 -> spawned = 1; [power_scatter_cross](map_px_to_col(spawn_x),
//        map_px_to_row(spawn_y), 0) -- px_to_ROW(spawn_y) is called first, then px_to_col. (Ghosts never scatter.)
//     2. dying (+0x08) != 0 -> state = 0; return (EAX = a). No draw.
//     3. travel += (uint32)(frame_ms * speed) / (uint32)mspf + 100 (imul low 32 bits, UNSIGNED div: a negative
//        speed is huge); x -= dx[dir]; y -= dy[dir] (one pixel back; dir = dword +0x2a >> 16, unmasked index).
//     4. while travel > 0 (signed): nx = x + dx[dir]; ny = y + dy[dir]; ++anim (word); travel -= 100;
//          ox = map_px_offset_x(nx); oy = map_px_offset_y(ny); along = ox*dx[dir] + oy*dy[dir] (a perp is
//          computed into a dead local);
//          along == 0 (cell centre): c = map_px_to_col(nx) + dx[dir]; r = map_px_to_row(ny) + dy[dir] (col
//            first); aliens_cell_passable(c, r) == 0 -> travel = 0, TURN; else n = value_get(0x4b0) >= 1 ?
//            value_get(0x4b0) (2nd call) : 1 (NOTE >= 1 here, not > 1); rand() % n == 0 -> TURN.
//            TURN: rand() % 2 != 0 ? ++dir : --dir (words); dir &= 3; c/r of the new dir (col first);
//            !aliens_cell_passable(c, r) -> travel = 0 (no second turn).
//          col = map_px_to_col(nx); row = map_px_to_row(ny); f = [flame_at](col, row): f -> dying = 1; type 1 ->
//            [you_add_points](f->owner (dword +0x3c >> 16), value_get(0x51e)) (value_get FIRST); type 2 -> the same
//            with value_get(0x528). (Every step on a flame scores again: several times in one frame.)
//          k = 10; do { q = [you_player_at_cell](col, row); q == 0 -> break; q->control != 1 -> [you_kill](q, -1);
//            } while (k-- > 0)  -- up to 11 lookups (see QUIRKS).
//          x = nx; y = ny.
//        The walk continues after dying is set (the alien keeps moving and drawing this frame).
//     5. [sprintf](buf [ebp-0xa8], type == 2 ? "ghost %s" 0x458071 : "rover %s" 0x45807a, [misc_dir_name](dir));
//        seq = [ani_find_sequence](buf); frame = ani_seqno_to_frameno(seq, anim (zero-extended));
//        [graf_queue_frame](x, y, frame). EAX = graf_queue_frame's.
//     rand: per centre step 1 (odds roll, when passable) + 1 (TURN); you_kill's 1 per call. NO_SHADOW (you_kill ->
//     you_die -> tunes_play). Net: you_kill / you_die sends. Heap: the alien, power records (scatter), bombs
//     (you_die frees a held bomb). Static: players, map cells (scatter via map_set_cell_redraw -> background).
//   aliens_update_all() -> n = 0; for i < 100: state != 0 -> aliens_cur_type = type; ++n; type 1 or 2 (unsigned
//     range test) -> aliens_update_one(&list[i]); else state = 0. aliens_alive = n; EAX = n. (n counts a record
//     whose update frees it this frame, and junk types.) NO_SHADOW. Caller: campaign_check_stage_end.
//  ---- search ----
//   search_set_cell(x, y, v) -> on the arena (0 <= x < arena_w, 0 <= y < arena_h): search_grid[x*20 + y] = v,
//     EAX = v. Off: nothing; EAX as world_lib's bounds tests (x < 0: x; x >= w: x; y < 0: x; y >= h: y). Saves only
//     ecx/esi/edi: EDX/EBX are clobbered (EDX = the byte offset on the write path).
//   search_get_cell(x, y) -> on the arena: search_grid[x*20 + y]; off: 1.
//   ai_danger_map() -> frame_no == ai_danger_last_frame -> nothing, EAX = frame_no. Else ai_danger_last_frame =
//     frame_no; for y < arena_h: for x < arena_w: v = 0; map_cell(x, y) != 0 -> v = 1; [bomb_at](x, y) -> v = 1
//     (both called for every cell); search_base_grid[x*20 + y] = v. EAX = the final y (arena_h, or 0 when
//     arena_h <= 0). Static writes only. Caller: ai_think.
//   search_reset_grid() -> [memcpy](search_grid, search_base_grid, 0x640). EAX = memcpy's.
//   search_alloc_walker() -> first walker with active == 0: memset 0x18 (active stays 0), EAX = it; none: 0.
//   search_shutdown() -> [mem_free](walkers, "search.c" 0x458b34, 0x2e) WITHOUT a null test; walkers = 0. EAX =
//     mem_free's. Registered by search_init.
//   search_init() -> walkers = [mem_calloc](eax 0x18, edx 0x64, ebx "search.c", ecx 0x33);
//     [misc_register_deinit](search_shutdown). EAX = its. Caller: ai_init.
//   search_path_to(sx, sy, tx, ty; max_rounds, int* out_dir, int* out_rounds, int* out_peak) ret 0x10 -> the
//     search above with goal (x, y) == (tx, ty). OUT: out_rounds -> *= rounds; out_dir -> *= result (first dir + 1,
//     0 = none); out_peak -> *= peak. EAX = the last value stored (peak, else result, else rounds); none stored:
//     ty (start == target), result (found), rounds (exhausted or over the round limit: the incremented count). rand: 1. Heap: walkers. Static: search_grid. Out
//     pointers (footprint). Callers: ai_behave_escape_danger (20 rounds), ai_behave_chase_player (20),
//     ai_behave_seek_powerup (value 0x398 + 1) -- all pass out_peak = 0.
//   search_find_safe_cell(sx, sy, max_rounds, int* out_dir; int* out_rounds, int* out_peak, int* out_x,
//     int* out_y) ret 0x10 -> best = (sx, sy), best_val = 10000, best_dir = 0. Goal test at a free cell (x, y)
//     (HERE: the walker's cell; SIDE / AHEAD: the neighbour): v = [bombs_influence_get](x, y); v < best_val
//     (signed) -> best = (x, y), best_val = v, best_dir = first; and then v == 0 -> result = first, OUT. (The
//     second get_cell before cloning / dying is a separate call, as above.) End of rounds (or exhausted):
//     best_dir != 0 -> result = best_dir (so the round-limit "result = 0" is overridden). OUT order: out_x =
//     best_x; out_y = best_y; out_rounds = rounds; out_dir = result; out_peak = peak. EAX = the last stored
//     (peak, else result, else rounds, else best_y, else best_x; none: result when found / best_dir != 0, else
//     rounds). rand: 1. Caller: ai_behave_escape_danger
//     (max 20, out_peak 0).
//   search_find_powerup(sx, sy, max_rounds, int* out_dir; int* out_rounds, int* out_peak, power_rec** out_power)
//     ret 0xc -> pw = 0. HERE test: search_get_cell(x, y) == 0 -> pw = [power_at](x, y); pw -> result = first,
//     OUT. SIDE and AHEAD tests: search_get_cell(nx, ny) == 0 -> pw = power_at(w->x, w->y) -- THE WALKER'S OWN
//     CELL, not the neighbour (quirk) -- pw -> result = first, OUT. power_at returns ANY state != 0 (hidden,
//     visible, -1). Exhausted / rounds: result 0 (a dead "best" local is always 0). OUT order: out_rounds =
//     rounds; out_dir = result; out_peak = peak; out_power = pw (the LAST power_at result, 0 when not found).
//     EAX = the last stored. rand: 1. Caller: ai_behave_seek_powerup (max value 0x398, out_peak 0).
//  ---- ai ----
//   ai_shutdown() -> ai_records != 0 -> [mem_free](ai_records, "ai.c" 0x458b71, 0xa6), = 0. EAX: mem_free's or the
//     entry EAX. Registered by ai_init.
//   ai_init() -> ai_records = [mem_calloc](eax 0x44, edx 10, ebx "ai.c", ecx 0xaf); search_init();
//     [misc_register_deinit](ai_shutdown). EAX = its. Caller: game_init_timing (right after you_init).
//   ai_reset() -> [memset](ai_records, 0, 0x2a8); for i < 10: n = value_get(0x384) > 1 ? value_get(0x384) (2nd
//     call) : 1; ai_records[i].personality = (int16)(rand() % n). EAX = 9. rand: 10. Heap: ai records. Caller:
//     menu_player_setup (after you_shuffle_start_positions; once per match, not per round).
//   ai_think(index, p) -> see PER-FRAME CYCLE. rand: 2 + the behaviours'. Heap: malloc/free churn, ai records,
//     walkers. Static: ai_current, search grids, the player record (godir / buttons). Fatal: offscreen (x2),
//     personality. No sound, no net. Caller: player_update (EAX = index, EDX = p, EBX = p, ECX = 0x98).
//   ai_shuffle_dir_offset() -> [time](&t) (WALL CLOCK); t >= ai_shuffle_time (unsigned) -> ai_shuffle_time = t;
//     ai_dir_offset = rand() % 4. EAX: rand() / 4 (the idiv quotient), or t when the clock went backwards.
//     NOTE: >= means it rolls on EVERY call (game_api.h's "once per second" is wrong). Callers:
//     ai_find_bomb_in_line, ai_most_open_dir.
//   ai_cell_open(c, r) -> [bomb_at] -> 0; return map_cell == BLANK. No caller.
//   ai_cell_safe(c, r) -> bomb_at -> 0; map_cell != 0 -> 0; [flame_at] -> 0; return bombs_influence_get == 0.
//     (Calls stop at the first failing test.)
//   ai_behave_random_step(p) [no caller] -> res = 0. task == 0: rand() % 10 == 0 -> d = rand() % 4; c = col +
//     dx[d & 3], r = row + dy[d & 3]; safe(c, r) -> tcol = c, trow = r, step_dir = d, task = 1 (RANDOM_STEP).
//     task == 1: (col != tcol || row != trow) (words) -> p->godir = step_dir, res = 1; else task = 0. EAX res.
//   ai_avoid_flame(p) -> godir (word) < 0 or > 3 -> nothing (EAX p). c = col + dx[godir & 3], r = row +
//     dy[godir & 3]; [flame_at](c, r) -> task = 0, step_dir = -1, p->godir = -1 (EAX p); else EAX 0.
//   ai_behave_wander(p) [table, last] -> rand() % 25 == 0 -> nd = (rand() % 2 * 2 + wander_dir - 1) & 3; safe(col +
//     dx[wander_dir & 3], row + dy[wander_dir & 3]) -- the CURRENT heading's cell, not nd's -> wander_dir = nd.
//     Then safe(cell of wander_dir) -> p->godir = wander_dir, return 1; else wander_dir = rand() % 4, return 0.
//     rand: 1, 2 or 3.
//   ai_behave_patrol(p) [no caller] -> res = 0. task == 0: rand() % 10 == 0 -> step_dir = rand() % 4, task = 2.
//     task != 2 -> return res (0). res = 1; ox = map_px_offset_x(p->x), oy = map_px_offset_y(p->y); along = ox *
//     dx[sd] + oy * dy[sd] (sd = dword +0x38 >> 16 = step_dir, UNMASKED index); [abs](along) < 8 -> rand() % 6 ==
//     0 -> step_dir = (rand() % 2 * 2 + step_dir - 1) & 3. safe(col + dx[step_dir & 3], row + dy[..]) ->
//     p->godir = step_dir; AVOID-like: ai_avoid_flame(p); godir == -1 -> 0 else res. Not safe -> p->godir =
//     (rand() % 2 * 2 + step_dir - 1) & 3; step_dir = p->godir; rand() % 10 == 0 -> res = 0, task = 0;
//     ai_avoid_flame(p); godir == -1 -> 0 else res.
//   ai_behave_bomb_player(p) [table 5th] -> [bombs_count_owned](p->index) >= powers[0] (byte, signed compare) ->
//     0. dist = [abs](col - map_px_to_col(p->spawn_x)) + abs(row - map_px_to_row(p->spawn_y)) (call order:
//     px_to_col, abs, px_to_row, abs); dist < 3 -> 0 (no bombing near the start cell). For i < 5 (ai_near_dx/_dy:
//     W, N, own cell, S, E): c = col + ai_near_dx[i], r = row + ai_near_dy[i]; saved = p->state; p->state = 0;
//     q = [you_player_at_cell](c, r); p->state = saved (hides itself for the lookup). q == 0 -> next i. q found:
//     opt_team_play && p->team == q->team -> 0; [bomb_cell_free](col, row) (own cell) == 0 -> 0; rand() % 5 == 0
//     -> btn1_prev = 0, btn1 = 1, return 1; else 0. (Only the FIRST player found counts.) No one: 0. rand: 0/1.
//   ai_behave_bomb_bricks(p) [table 4th] -> bombs_count_owned(index) >= powers[0] -> (task == 9 -> task = 0);
//     0. diseases[NO_BOMBS] (+0x86) -> 0. bricks = number of d with map_cell(col + dx[d], row + dy[d]) == BRICK
//     (4 calls). bricks == 0 -> (task == 9 -> task = 0); 0. [bomb_cell_free](col, row) == 0 -> 0. n =
//     value_get(0x393) > 1 ? 2nd call : 1; rand() % n == 0 -> btn1_prev = 0, btn1 = 1, task = 9, return 1;
//     else 0. rand: 0/1.
//   ai_find_bomb_in_line(col, row) [dodge only] -> ai_shuffle_dir_offset(); blocked[4] = 0; for dist = 1..9: for
//     k < 4: d = (k + ai_dir_offset) & 3; blocked[d] -> next; c = col + dx[d]*dist, r = row + dy[d]*dist;
//     map_cell(c, r) != 0 -> blocked; [power_at](c, r) != 0 -> blocked; [bomb_at](c, r) -> return d. -1.
//   ai_most_open_dir(col, row) [dodge only] -> ai_shuffle_dir_offset(); score[4] = blocked[4] = 0; for dist =
//     1..9: for k < 4: d = (k + offset) & 3; blocked[d] -> next; (c, r) = (col, row) + (dx[d], dy[d]) * dist;
//     map_cell != 0 -> blocked[d] = 1; else ++score[d], and for s = -1, +1: e = (d + s) & 3; map_cell(c + dx[e],
//     r + dy[e]) == 0 -> score[d] += 2. Return the first d (0..3 order) with the highest score. (The offset only
//     changes the call order of map_cell, never the result -- but the rand counts.)
//   ai_behave_escape_danger(p) [table 3rd] -> v = [bombs_influence_get](col, row); v == 0 -> SAFE below.
//     esc_active != 0 && esc_danger == 0 && influence(esc_col, esc_row) != 0 -> esc_active = 0 (the safe target
//     got dangerous).
//     esc_active: search_path_to(col, row, esc_col, esc_row; 20, &dir, &rounds, 0). dir == 0 -> esc_active = 0,
//       return 0. p->godir = dir - 1; outside 0..3 (impossible) -> FATAL sprintf(buf [ebp-0x88], "flavor was
//       %d\n" 0x458bd6, dir), clue(buf), clue(0x458be5 "FOUND IT ... (1)!"), misc_fatal_exit(0x69). AVOID.
//     else: search_find_safe_cell(col, row, 20, &dir; &rounds, 0, &tx, &ty). dir == 0 -> esc_active = 0, return 0.
//       esc_active = 1; a = influence(col, row); b = influence(tx, ty); a <= b (signed) -> esc_col = col, esc_row =
//       row, p->godir = -1, return 1 (here is as good: stand). Else esc_col = tx, esc_row = ty, esc_danger =
//       (int16)influence(tx, ty) (a THIRD call); p->godir = dir - 1 (outside 0..3 -> clue(0x458c00 "FOUND IT ...
//       (2)!"), fatal 0x69); AVOID.
//     SAFE: powers[TRIGGER] (+0x5f) && !powers[PUNCH] (+0x5b) -> rand() % 10 == 0 -> btn2 = 1 (detonate; btn2_prev
//       not touched). For d < 4: safe(col + dx[d], row + dy[d]) -> esc_active = 0, return 0. None safe ->
//       esc_active = 0, return 1 (stand still: godir stays -1).
//     rand: the search's 1, or 0/1 in SAFE.
//   ai_behave_dodge_bombs(p) [no caller] -> b = bomb_at(map_px_to_col(p->x), map_px_to_row(p->y)) (row FIRST):
//     b -> task != 10 -> task = 10, step_dir = ai_most_open_dir(col(x), row(y)) (recomputed, row first);
//       p->godir = step_dir; AVOID.
//     else d = ai_find_bomb_in_line(px_to_col(x), px_to_row(y)) (row first); d >= 0 -> task != 11 -> task = 11,
//       step_dir = (d + 2) & 3. p->godir = step_dir; c/r = px_to_col(x) + dx[godir & 3], px_to_row(y) +
//       dy[godir & 3] (col FIRST); for s = -1, +1: e = (godir (dword +0x2c >> 16) + s) & 3; c = px_to_col(x) +
//       dx[e]; r = px_to_row(y) + dy[e]; safe(c, r) -> step_dir = (step_dir + s) & 3; p->godir = step_dir; AVOID.
//       else task = 0 (and loop on). After both: safe(c, r) of the s = +1 side cell (an extra call whose result
//       only picks between two identical AVOID tails).
//     d < 0: task == 10 -> 0; task == 11 -> 0; trigger && !punch -> rand() % 10 == 0 -> btn2 = 1. return 0.
//   ai_behave_chase_player(p) [table 7th] -> chase_active == 0: rand() % 50 == 0 -> t =
//     [player_pick_random_target](p); t -> chase_active = 1, chase_ms = 0, chase_target = t.
//     chase_active == 0 -> 0. chase_ms += frame_ms; 10 * mspf <= chase_ms (UNSIGNED) -> rand() % 50 == 0 ->
//     chase_active = 0, return 0 (a roll every frame once past the time). t == 0 -> chase_active = 0, 0.
//     t->dying != 0 || t->state != 1 -> chase_active = 0, 0. tc = map_px_to_col(t->x), tr = map_px_to_row(t->y);
//     search_path_to(col, row, tc, tr; 20, &dir, &rounds, 0). rounds == 0 -> rand() % 2 != 0 -> chase_active = 0
//     (but carry on). dir == 0 -> chase_active = 0, return 0. chase_dir = dir - 1; safe(col + dx[chase_dir & 3],
//     row + dy[..]) -> p->godir = chase_dir (word); else p->godir = -1; return 1.
//   ai_behave_seek_powerup(p) [table 6th] -> seek_active == 0: rand() % 50 == 0 -> search_find_powerup(col, row,
//     value_get(0x398), &dir; &rounds, 0, &pw) (value_get first); pw != 0 && rounds <= value_get(0x398) + 1 (a
//     2nd call) -> seek_active = 1, seek_ms = 0, seek_power = pw. (dir is not used here.)
//     seek_active == 0 -> 0. seek_ms += frame_ms; 10 * mspf <= seek_ms (unsigned) -> seek_active = 0, return 0 (no
//     roll, unlike chase). pw = seek_power; pw == 0 -> 0 (inactive); pw->state != VISIBLE -> 0 (inactive).
//     search_path_to(col, row, pw->x, pw->y; value_get(0x398) + 1, &dir, &rounds, 0) (the record's +0x1c/+0x20
//     cells, stamped by power_update_draw). rounds == 0 -> rand() % 2 != 0 -> seek_active = 0. dir == 0 -> 0
//     (inactive). seek_dir = dir - 1; safe(cell of seek_dir & 3) -> p->godir = seek_dir; else -1; return 1.
//   ai_behave_trigger(p) [table 1st; really GRAB/THROW] -> powers[GRAB] (+0x5c) == 0 -> 0. held_bomb (+0x94) ->
//     btn1 = 0, btn1_prev = 0, return 1 (lets go: player_update Q throws it). b = [bomb_at](col, row); b &&
//     b->owner == p->index (words) -> rand() % 2 != 0 -> btn1 = 1, btn1_prev = 0, return 1. Else 0. rand: 0/1.
//   ai_behave_punch_bomb(p) [table 2nd] -> powers[PUNCH] (+0x5b) == 0 -> 0. rand() % 4 != 0 -> 0. For d < 4:
//     [bomb_at](col + dx[d], row + dy[d]) -> p->godir = d, btn2 = 1, btn2_prev = 0, return 1. None: 0.
//
// RANDOMNESS (rand 0x45190a; order and count matter -- the AI is rand-driven every frame)
//   ai_think: 1 (malloc size) + behaviours in table order until one returns 1 + 1 (second malloc size); an
//   out-of-range index rolls only the first. Behaviours: grab 0/1; punch 0/1 (1 whenever it has punch); escape:
//   1 per search (+0/1 SAFE); bricks 0/1; bomb_player 0/1; seek 1 (+1 search, + 0/1 rounds roll); chase 1 when
//   idle (+ player_pick_random_target's 1-2), active: 0/1 timeout roll + 1 search + 0/1; wander 1-3.
//   Dead code: random_step 0-2; patrol 0-4; dodge 1 (+0/1); find_bomb / most_open 1 (via ai_shuffle_dir_offset).
//   search_*: 1. ai_reset: 10. aliens_spawn_random: 2 per try (<= 400). aliens_update_one: per cell centre 1 or 2
//   (passable: odds roll, + TURN) or 1 (blocked: TURN), plus you_kill's 1 per kill call.
//   Wall clock: ai_shuffle_dir_offset (time(), stored in ai_shuffle_time).
//
// NETWORK: nothing here sends directly. aliens_update_one -> you_kill (net1_send_player_killed) -> you_die
//   (net1_send_player_score, net1_send_bomb_release). The AI only sets input; player_update sends the result.
//
// QUIRKS TO KEEP (bit-for-bit)
//  - Words read as dword >> 16 (sign-extended): ai_current col = dword +0x2e >> 16, row = +0x30 >> 16, patrol's
//    step_dir = +0x38 >> 16, random_step / wander keys likewise; the player's godir = dword +0x2c >> 16, owner /
//    index = +0x3c >> 16, alien dir = +0x2a >> 16. Direction words index dx/dy UNMASKED where the code does not &3
//    (alien dir, patrol's along).
//  - search grid: column-major with a fixed stride of 20, bounds from arena_w / arena_h; get_cell off-arena = 1.
//  - search: the start cell is never marked; walkers born in a later slot skip one visit (fresh 2); live double
//    counts; get_cell is called twice at each side / ahead cell; dead walkers still move; the clone fatal is code
//    0xa (the seed fatal 0x69); path_to with start == target skips clearing the walkers.
//  - search_find_powerup's side / ahead goal tests call power_at on the walker's OWN cell; any power state != 0
//    counts (hidden ones too, if a walker can stand there).
//  - search_find_safe_cell's best_dir overrides the round-limit 0.
//  - ai_think's two mem_malloc / mem_free pairs (heap churn with rand sizes: they change the heap layout and the
//    allocator's running total, and roll rand).
//  - ai_reset's personality roll: rand() % max(value 0x384, 1); anything but 0 is fatal in ai_think.
//  - ai_behave_bomb_player hides the AI (state = 0) around you_player_at_cell and only looks at the first player
//    it finds; it refuses within Manhattan distance 3 of its own spawn_x/_y cell.
//  - ai_behave_wander tests the OLD heading's cell before turning.
//  - ai_shuffle_dir_offset rolls on every call (>=, unsigned).
//  - chase: rand % 50 stop roll every frame once 10 * mspf ms have passed (unsigned compare); seek stops outright.
//  - aliens: value 0x4b0 uses >= 1 (not > 1) before its second read; travel uses an unsigned divide; one pixel
//    back before the steps; turns at a passable centre roll first; kill points per STEP on a flame (also after
//    dying is set); the kill loop calls you_player_at_cell up to 11 times: an AI player (control 1) or an
//    invulnerable human on the cell is returned again each time (the human is you_kill'ed up to 11 times: 11 rands
//    and 11 net sends), and a player listed after an AI on the same cell is never reached.
//  - aliens_update_all counts junk types before freeing them; aliens_cell_passable reads the global type.
//  - aliens_spawn_random allows BRICK cells; a failed spawn leaves the (memset, state 0) record free.
//
// FOR THE FUZZ AUTHOR (mid-game snapshot)
//  - Always valid: ai_records (10 x 0x44, heap), search_walkers (100 x 0x18, heap), aliens_list (100 x 0x98,
//    heap) -- null lists fault (search_alloc_walker, aliens_*). players[10] (you_lib.h), map / flame / power grids,
//    bomb_list, bombs_influence (bomb_lib.h); arena_w, arena_h <= 20 (the search grids); mspf > 0 (map_px_offset_*
//    loops, the alien divide); ani sequences "rover %s" / "ghost %s" for misc_dir_name's 4 names (aliens draw).
//  - ai_think: index -1 / 0..9 / 10; p->x, p->y >= 0 and on the grid (else the offscreen FATAL); personality 0
//    (others FATAL); ai_danger_last_frame == / != frame_no. The behaviour order means each later behaviour needs
//    the earlier ones to return 0: no grab power or no held bomb / own bomb, no punch power (or the 3-in-4 roll),
//    influence 0 on the AI's cell, no adjacent bricks or bombs maxed out, nobody within reach ...
//  - Per behaviour, plant: powers[0] (bomb count) vs bombs_count_owned, powers[5] punch / [6] grab / [9] trigger,
//    diseases[2], held_bomb (0 or a carried bomb), spawn_x/_y near / far (bomb_player), opt_team_play with
//    same / other team players around the AI, BRICK neighbours, bombs next to / under the AI (own owner or not),
//    flames ahead (ai_avoid_flame), bombs_influence values 0 / > 0 on the AI's cell, neighbours, a far safe pocket
//    (escape -> find_safe_cell), esc_active 0/1 with esc_danger 0 / > 0 and its cell dangerous or not, chase_active
//    0/1 with chase_ms around 10*mspf, chase_target 0 / a live / dying / state-0 player (and >= 0x80000000 ms for
//    the unsigned compare), seek_active 0/1 with seek_power 0 / a VISIBLE / dead power record, seek_ms around
//    10*mspf, task 0 / 1 / 2 / 9 / 10 / 11, step_dir / wander_dir 0..3, tcol / trow == / != col / row.
//  - Search: open arenas big enough to need > 100 walkers trip the clone FATAL (code 0xa) -- keep arenas walled;
//    start == target (path_to's early exit); targets off the grid / walled in (exhaust); max_rounds 0 / small.
//    Out pointers: the transcription's footprint must cover them (they point into the caller's frame).
//  - Aliens: state 0 / 1 / junk, type 0 / 1 / 2 / junk, dying 0/1, spawned 0/1, dir 0..3, x/y on and off cell
//    centres, speed 0 / normal / negative (unsigned divide), travel around 0, value 0x4b0 0 / 1 / larger,
//    neighbours BLANK / BRICK / SOLID / bombs, flames with owners -1 / 0..9 on the alien's path, players on the
//    alien's cell: human (control 2), AI (control 1), invulnerable (invuln_ms != 0), dying, several stacked.
//    Set aliens_cur_type = the alien's type when calling aliens_update_one alone.
//  - NO_SHADOW (sound through you_kill -> you_die): aliens_update_one, aliens_update_all. Net sends via you_kill /
//    you_die: keep net mode 0 or stub them. ai_shuffle_dir_offset (and so ai_find_bomb_in_line, ai_most_open_dir,
//    ai_behave_dodge_bombs) stores the WALL CLOCK into ai_shuffle_time: a pair straddling a second differs --
//    preset ai_shuffle_time = 0 and compare it loosely. ai_think's mem_malloc / mem_free (heap churn) need a
//    heap with room; their failure is fatal (mem error + exit(1)).
//  - Loops: the searches end (finite grid, rounds cap); aliens_update_one's step loop ends (travel -= 100) unless
//    the travel add overflows; you_kill's loop <= 11. map_px_offset_* never end with a 0 cell size.
//  - FATAL: ai_think offscreen / personality; search clone (0xa) and seed (0x69, unreachable); escape's two
//    "FOUND IT" checks (unreachable: dir is 1..4); missing ani sequences (aliens draw).
//  - value_get numbers: 0x384 (ai_reset personalities), 0x393 (brick bomb odds), 0x398 (power-up search depth),
//    0x4b0 (alien turn odds), 0x51e (rover points), 0x528 (ghost points); campaign_check_stage_end: 0x19.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "you_lib.h"

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

// ---- alien type (+0x04) ----
enum : int32_t { ALIEN_NONE = 0, ALIEN_ROVER = 1, ALIEN_GHOST = 2 };

// ---- ai_rec.task (+0x34 word): what the multi-frame behaviours are doing ----
enum : int16_t {
    AI_TASK_NONE = 0,
    AI_TASK_RANDOM_STEP = 1,     // ai_behave_random_step: walking to tcol / trow
    AI_TASK_PATROL = 2,          // ai_behave_patrol
    AI_TASK_BRICK_BOMB = 9,      // ai_behave_bomb_bricks dropped a bomb (cleared when out of bombs / no bricks)
    AI_TASK_DODGE_ON_BOMB = 10,  // ai_behave_dodge_bombs: standing on a bomb (step_dir = ai_most_open_dir)
    AI_TASK_DODGE_LINE = 11,     // ai_behave_dodge_bombs: a bomb in line (step_dir = away from it)
};

enum : uint32_t {
    AI_COUNT = 10,                   // ai_records (one per player index)
    AI_REC_SIZE = 0x44,
    AI_RECS_BYTES = 0x2a8,           // ai_reset's memset
    AI_FILE_TAG = 0x458b71,          // "ai.c"
    AI_LINE_CALLOC = 0xaf, AI_LINE_FREE = 0xa6,
    AI_LINE_CHURN1 = 0xca, AI_LINE_CHURN2 = 0x108,   // ai_think's mem_malloc / mem_free pairs
    AI_CHURN_MOD = 1000, AI_CHURN_MIN = 100,         // size = rand() % 1000 + 100
    AI_BEHAVIOUR_SLOTS = 9,          // 8 behaviours + 0
    AI_NEAR_CELLS = 5,               // ai_near_dx / _dy entries (bomb_player)
    AI_SCAN_DIST = 10,               // find_bomb_in_line / most_open_dir: dist 1..9
    AI_SEARCH_ROUNDS = 0x14,         // escape / chase: max_rounds of the searches
    AI_BOMB_PLAYER_MIN_DIST = 3,     // bomb_player: |col - spawn col| + |row - spawn row| >= 3
    AI_TIMEOUT_FRAMES = 10,          // chase / seek: 10 * mspf ms
    AI_FATAL_CODE = 0x69,

    SEARCH_FILE_TAG = 0x458b34,      // "search.c"
    SEARCH_LINE_CALLOC = 0x33, SEARCH_LINE_FREE = 0x2e,
    SEARCH_WALKERS = 100,
    SEARCH_WALKER_SIZE = 0x18,
    SEARCH_STRIDE = 20,              // grid[x * 20 + y]
    SEARCH_GRID_BYTES = 0x640,       // 20 * 20 * 4
    SEARCH_MARK = 10,                // visited cell = first + 10 (11..14)
    SEARCH_BEST_START = 10000,       // find_safe_cell's initial best influence
    SEARCH_FATAL_SEED = 0x69,        // "can't make initial 4 walks!"
    SEARCH_FATAL_CLONE = 0xa,        // "can't clone to the side"

    ALIEN_FILE_TAG = 0x458068,       // "aliens.c"
    ALIEN_LINE_CALLOC = 0x41, ALIEN_LINE_FREE = 0x2a,
    ALIEN_COUNT = 100,
    ALIEN_REC_SIZE = 0x98,
    ALIEN_SPAWN_TRIES = 200,
    ALIEN_SPAWN_CLEAR = 3,           // you_cell_clear_of_players distance
    ALIEN_STEP = 100,                // travel per pixel step (+100 added per update)
    ALIEN_KILL_LOOKUPS = 11,         // you_player_at_cell calls per step at most (k = 10 .. 0)
};

// ---- value_get numbers ----
enum : uint32_t {
    AI_VAL_PERSONALITIES = 0x384,    // ai_reset: personality = rand() % max(this, 1) -- must leave 0
    AI_VAL_BRICK_BOMB_ODDS = 0x393,  // bomb_bricks: 1 in this
    AI_VAL_SEEK_DEPTH = 0x398,       // seek_powerup: find_powerup rounds; path rounds = this + 1
    ALIEN_VAL_TURN_ODDS = 0x4b0,     // aliens turn at a passable centre: 1 in this (>= 1 test)
    ALIEN_VAL_ROVER_POINTS = 0x51e,  // points to the flame's owner for a rover
    ALIEN_VAL_GHOST_POINTS = 0x528,  // ... for a ghost
    AI_VAL_CLEAR_FRAMES = 0x19,      // campaign_check_stage_end: stage over after 2 * this * mspf ms without aliens
};

// String literals (addresses only): 0x458068 "aliens.c", 0x458071 "ghost %s", 0x45807a "rover %s", 0x458b34
// "search.c", 0x458b3d "can't make initial 4 walks!", 0x458b59 "can't clone to the side", 0x458b71 "ai.c",
// 0x458b76 / 0x458bb6 "player %u offscreen at %d, %d!\n", 0x458b96 "unknown AI personality type: %u", 0x458bd6
// "flavor was %d\n", 0x458be5 / 0x458c00 "FOUND IT ... (1)!" / "(2)!" (clue texts). Local buffers: ai_think
// [ebp-0x78], [ebp-0xe0], [ebp-0x144] (fatal texts); escape [ebp-0x88]; aliens_update_one name [ebp-0xa8].

#pragma pack(push, 1)

// The per-AI-player state (0x44 bytes, ai_records[10], heap; ai_records[i] belongs to players[i]).
struct ai_rec {
    int16_t personality;     // +0x00 must be 0 (ai_think FATAL otherwise); ai_reset: rand() % max(value 0x384, 1)
    int16_t esc_active;      // +0x02 escape_danger: heading for esc_col / esc_row
    int16_t esc_col;         // +0x04 escape target cell (or the AI's own cell when staying is as good)
    int16_t esc_row;         // +0x06
    int16_t esc_danger;      // +0x08 influence of the target when chosen (0 = safe: re-checked each frame)
    int16_t chase_active;    // +0x0a chase_player
    uint32_t chase_ms;       // +0x0c += frame_ms; >= 10 * mspf (unsigned) -> 1-in-50 stop roll per frame
    you_player* chase_target;// +0x10 player_pick_random_target's pick
    int32_t chase_dir;       // +0x14 path direction (dir - 1)
    int16_t seek_active;     // +0x18 seek_powerup
    uint8_t unk_1a[0x02];    // +0x1a
    uint32_t seek_ms;        // +0x1c += frame_ms; >= 10 * mspf (unsigned) -> stop
    power_rec* seek_power;   // +0x20 the power-up record found by search_find_powerup
    int32_t seek_dir;        // +0x24 path direction (dir - 1)
    int16_t offx;            // +0x28 map_px_offset_x(p->x) (ai_think; not read)
    int16_t offy;            // +0x2a map_px_offset_y(p->y) (not read)
    int16_t along;           // +0x2c offx*dx + offy*dy of p->dir (not read)
    int16_t perp;            // +0x2e offy*dx - offx*dy (not read)
    int16_t col;             // +0x30 the player's cell (ai_think, before and after the behaviours)
    int16_t row;             // +0x32
    int16_t task;            // +0x34 AI_TASK_*
    uint8_t unk_36[0x04];    // +0x36
    int16_t step_dir;        // +0x3a random_step / patrol / dodge direction; ai_avoid_flame sets -1
    int16_t tcol;            // +0x3c random_step target cell
    int16_t trow;            // +0x3e
    int16_t wander_dir;      // +0x40 ai_behave_wander's heading
    uint8_t unk_42[0x02];    // +0x42
};
static_assert(sizeof(ai_rec) == 0x44, "ai record");
static_assert(offsetof(ai_rec, esc_danger) == 0x08, "ai esc danger");
static_assert(offsetof(ai_rec, chase_ms) == 0x0c, "ai chase ms");
static_assert(offsetof(ai_rec, chase_target) == 0x10, "ai chase target");
static_assert(offsetof(ai_rec, chase_dir) == 0x14, "ai chase dir");
static_assert(offsetof(ai_rec, seek_active) == 0x18, "ai seek active");
static_assert(offsetof(ai_rec, seek_ms) == 0x1c, "ai seek ms");
static_assert(offsetof(ai_rec, seek_power) == 0x20, "ai seek power");
static_assert(offsetof(ai_rec, seek_dir) == 0x24, "ai seek dir");
static_assert(offsetof(ai_rec, offx) == 0x28, "ai offx");
static_assert(offsetof(ai_rec, perp) == 0x2e, "ai perp");
static_assert(offsetof(ai_rec, col) == 0x30, "ai col");
static_assert(offsetof(ai_rec, row) == 0x32, "ai row");
static_assert(offsetof(ai_rec, task) == 0x34, "ai task");
static_assert(offsetof(ai_rec, step_dir) == 0x3a, "ai step dir");
static_assert(offsetof(ai_rec, tcol) == 0x3c, "ai tcol");
static_assert(offsetof(ai_rec, trow) == 0x3e, "ai trow");
static_assert(offsetof(ai_rec, wander_dir) == 0x40, "ai wander dir");

// A search walker (0x18 bytes, search_walkers[100], heap).
struct search_walker {
    int32_t active;          // +0x00 1 alive (set by the caller of search_alloc_walker, which only memsets)
    int32_t x;               // +0x04 cell column
    int32_t y;               // +0x08 cell row
    int32_t first;           // +0x0c the seed direction + 1 (1..4), inherited by clones: the search's answer
    int32_t dir;             // +0x10 heading 0..3
    int32_t fresh;           // +0x14 1 newborn, 2 newborn in a later slot this round (skips one visit), 0 moving
};
static_assert(sizeof(search_walker) == 0x18, "search walker");
static_assert(offsetof(search_walker, first) == 0x0c, "walker first");
static_assert(offsetof(search_walker, fresh) == 0x14, "walker fresh");

// An alien (0x98 bytes, aliens_list[100], heap) -- the player record's layout for the fields it uses.
struct ai_alien {
    int32_t state;           // +0x00 1 live (aliens_spawn_random), 0 free
    int32_t type;            // +0x04 ALIEN_ROVER / ALIEN_GHOST (set after the spawn); others are freed
    int32_t dying;           // +0x08 1 = stood on a flame: the next update frees it (state 0, no draw)
    uint8_t unk_0c[0x08];    // +0x0c
    int32_t spawn_x;         // +0x14 px (rover's first-update power_scatter_cross centre)
    int32_t spawn_y;         // +0x18 px
    int32_t x;               // +0x1c px: cell centre x when centred
    int32_t y;               // +0x20 px: the cell's bottom row when centred
    uint8_t unk_24[0x08];    // +0x24
    int16_t dir;             // +0x2c 0..3 (0 = N from the memset), read as dword +0x2a >> 16
    uint8_t unk_2e[0x02];    // +0x2e
    uint16_t anim;           // +0x30 ++ per pixel step; the ANI state of "rover %s" / "ghost %s"
    uint8_t unk_32[0x3e];    // +0x32
    int32_t speed;           // +0x70 campaign stage rover / ghost speed
    int32_t travel;          // +0x74 += speed * frame_ms / mspf (unsigned) + 100; -= 100 per pixel
    uint8_t unk_78[0x1a];    // +0x78
    uint8_t spawned;         // +0x92 rover: 0 -> scatter the cross on the first update
    uint8_t unk_93[0x05];    // +0x93
};
static_assert(sizeof(ai_alien) == 0x98, "alien record");
static_assert(offsetof(ai_alien, spawn_x) == 0x14, "alien spawn x");
static_assert(offsetof(ai_alien, x) == 0x1c, "alien x");
static_assert(offsetof(ai_alien, dir) == 0x2c, "alien dir");
static_assert(offsetof(ai_alien, anim) == 0x30, "alien anim");
static_assert(offsetof(ai_alien, speed) == 0x70, "alien speed");
static_assert(offsetof(ai_alien, travel) == 0x74, "alien travel");
static_assert(offsetof(ai_alien, spawned) == 0x92, "alien spawned");
static_assert(offsetof(ai_alien, x) == offsetof(you_player, x), "alien / player x");
static_assert(offsetof(ai_alien, spawn_x) == offsetof(you_player, spawn_x), "alien / player spawn");
static_assert(offsetof(ai_alien, spawned) == offsetof(you_player, spawned), "alien / player spawned");

#pragma pack(pop)

// ---- aliens.c's globals ----
#define aliens_list            G(ai_alien*, 0x45e020)      // [100] (aliens_init, line 0x41); "aliens"
#define aliens_cur_type        G(int32_t, 0x45e01c)        // type of the alien being updated (aliens_cell_passable)
#define aliens_alive           G(int32_t, 0x464820)        // aliens_update_all's count (aliens_reset: 1)
#define campaign_clear_timer   G(int32_t, 0x4646c0)        // ms without aliens (campaign_check_stage_end);
                                                           // aliens_reset / campaign_reset_clear_timer zero it
#define campaign_stage_result  G(int32_t, 0x464894)        // campaign_check_stage_end: 1 cleared, 2 failed / time
                                                           // up (context only: not written by these 43)

// ---- search.c's globals ----
#define search_grid            ((int32_t*)0x45e0e4)        // [20 * 20] work grid, [x * 20 + y]
#define search_base_grid       ((int32_t*)0x45e724)        // [20 * 20] obstacles (ai_danger_map); ends at 0x45ed64
#define search_walkers         G(search_walker*, 0x45ed68) // [100] (search_init, line 0x33)

// ---- ai.c's globals ----
#define ai_dir_offset          G(int32_t, 0x45ed64)        // rand() % 4 (ai_shuffle_dir_offset): scan start direction
#define ai_records             G(ai_rec*, 0x45ed6c)        // [10] (ai_init, line 0xaf)
#define ai_current             G(ai_rec*, 0x45ed70)        // &ai_records[index] (ai_think)
#define ai_danger_last_frame   G(int32_t, 0x45ed74)        // frame_no of the last ai_danger_map rebuild
#define ai_shuffle_time        G(uint32_t, 0x45ed78)       // time() at the last ai_shuffle_dir_offset (wall clock)
#define ai_behaviours          ((const uint32_t*)0x45ba78) // [9] 0x40bd44 grab ("trigger"), 0x40be02 punch_bomb,
                                                           // 0x40b20f escape_danger, 0x40ad8d bomb_bricks, 0x40abed
                                                           // bomb_player, 0x40baf5 seek_powerup, 0x40b8c2
                                                           // chase_player, 0x40a81f wander, 0
#define ai_near_dx             ((const int32_t*)0x45bab0)  // [5] -1, 0, 0, 0, 1   (bomb_player: W, N, here, S, E)
#define ai_near_dy             ((const int32_t*)0x45ba9c)  // [5]  0,-1, 0, 1, 0
#define ai_opt_team_play       G(int32_t, 0x464964)        // = you_opt_team_play

// Reused from you_lib.h / bomb_lib.h / world_lib.h: you_players / you_player (godir, btn*, powers, diseases,
// held_bomb, spawn_x/_y, team, index), you_opt_team_play, bomb_rec / bomb_list, bombs_influence, power_rec /
// POWER_*, flame_rec, MAP_CELL_*, map_arena_w / _h, world_dir_dx / _dy, world_frame_no, world_frame_ms,
// world_ms_per_frame.
//
// Function signatures (watcall; results in eax):
//   aliens_shutdown()  aliens_cell_passable(col, row) -> 0/1  aliens_init()  aliens_clear_all()
//   aliens_alloc() -> ai_alien* / 0  aliens_stop()  aliens_reset()  aliens_spawn_random() -> ai_alien* / 0
//   aliens_spawn_rovers(count, speed)  aliens_spawn_ghosts(count, speed)  aliens_update_one(ai_alien*)
//   aliens_update_all() -> live count
//   search_set_cell(x, y, v)  search_get_cell(x, y) -> v / 1  ai_danger_map()  search_reset_grid()
//   search_alloc_walker() -> search_walker* / 0  search_shutdown()  search_init()
//   search_path_to(sx, sy, tx, ty; max_rounds, int* dir, int* rounds, int* peak) ret 0x10
//   search_find_safe_cell(sx, sy, max_rounds, int* dir; int* rounds, int* peak, int* x, int* y) ret 0x10
//   search_find_powerup(sx, sy, max_rounds, int* dir; int* rounds, int* peak, power_rec** power) ret 0xc
//   ai_shutdown()  ai_init()  ai_reset()  ai_think(index, you_player*)  ai_shuffle_dir_offset()
//   ai_cell_open(c, r) -> 0/1  ai_cell_safe(c, r) -> 0/1  ai_avoid_flame(p)  ai_find_bomb_in_line(col, row) -> d/-1
//   ai_most_open_dir(col, row) -> d  ai_behave_*(you_player*) -> 0/1
// Outside callees (addresses in game_api.h): bomb_at, bomb_cell_free, bombs_count_owned, bombs_influence_get,
// map_cell, map_px_to_col / _row, map_px_offset_x / _y, map_col_to_px / _row_to_px, flame_at, power_at,
// power_scatter_cross, you_player_at_cell, you_cell_clear_of_players, you_kill, you_add_points,
// player_pick_random_target, misc_dir_name, sprintf (cdecl), ani_find_sequence, ani_seqno_to_frameno,
// graf_queue_frame, value_get, rand, time, abs, memset, memcpy, mem_malloc, mem_calloc, mem_free,
// misc_register_deinit, clue, misc_fatal_exit.
