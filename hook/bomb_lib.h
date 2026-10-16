// bomb_lib.h -- shared description of BM95's bombs.c (0x422991-0x424ecf, 36 functions): the 100 bomb records,
// the explode queue, the pending net-explode table, the AI's "influence" (danger) grid, placing / kicking /
// punching / carrying / detonating bombs and the per-frame bomb update, so every transcription of these functions
// uses the same names. Builds on world_lib.h (map, flames, power-ups, extras, net modes, frame globals).
//   lifecycle   bombs_init 0x422c7a, bombs_reset 0x422d3b, bombs_free 0x422b3b, bombs_alloc 0x422ddd,
//               bomb_free 0x424841, bombs_schedule_next_dud 0x422c13
//   pending     bombs_pending_alloc 0x422991, _free 0x422a02, _age 0x422a25, _find 0x422a9f
//   lookups     bomb_type_name 0x422b0f, bomb_at 0x422e48, bomb_can_enter_cell 0x4230a5, bomb_cell_free 0x423188,
//               bombs_count_owned 0x4245da, bombs_influence_get 0x424d37 / _set 0x424dfe
//   placing     bomb_place 0x422ede
//   exploding   bombs_queue_explode 0x423209, bomb_net_explode 0x42325d, player_detonate_trigger_bomb 0x424b41,
//               player_untrigger_bombs 0x424c47
//   motion      bomb_start_kick 0x42464b, bomb_kick 0x424708, bomb_net_kick 0x42475f, bombs_stop_rolling_owned
//               0x4247c5, bomb_start_punch 0x4248c6, bomb_punch 0x424987, bomb_net_punch 0x4249ea,
//               player_punch_bomb 0x424a50, player_grab_bomb 0x424af4, bomb_net_set_pos 0x424cbe,
//               bomb_net_remove 0x424864
//   per frame   bomb_update 0x42331c-0x42459a (x87: goes to NASM WHOLE, not transcribed; out/functions.csv says
//               it is shorter), bombs_update_early 0x4245b9, bombs_update_late 0x42459a
//
// WHAT IT IS
//  - bomb_list: 100 records of 0x98 bytes (mem_malloc'd once by bombs_init, NOT zeroed there; bombs_reset zeroes
//    them). A record is live while state != 0 (1 = live, 2 = dud). Position is in PIXELS (+0x1c/+0x20: the cell
//    centre x / the cell's bottom row, as map_col_to_px / map_row_to_px give it), unlike flames / power-ups /
//    extras whose +0x1c/+0x20 are cells. Every cell lookup goes through map_px_to_col / map_px_to_row.
//  - Types: 0 regular, 1 trigger (no fuse: only player_detonate_trigger_bomb, a chain or a net explode set it
//    off), 2 jelly (a rolling jelly bounces back off obstacles, a punched jelly may turn on landing).
//  - Motion (+0x2e): 0 still, 1 rolling (kicked), 2 flying (punched / thrown), 3 carried (grabbed; +0x94 = the
//    holder's player record, and the player's +0x94 = the bomb). bomb_at ignores flying and carried bombs.
//  - Local vs remote (+0x10 byte): 9 = simulated here (placed locally), 4 = a network bomb (bomb_place's net
//    flag): no fuse ticking, no motion, drawn where the net puts it; kick/punch of a remote bomb sends a message
//    to its owner instead of moving it.
//  - Fuse: +0x44 age (ms, word) starts at -(delay frames * ms_per_nominal_frame) and climbs by frame_ms; the bomb
//    explodes when age >= +0x4a (fuse frames * ms_per_nominal_frame, word). bombs_queue_explode makes a bomb
//    explode at the next frame start by setting age = fuse there.
//  - Explode queue: two parallel 100-entry heap arrays (bomb pointer, "skip direction") + a length. Filled by
//    chain reactions, net explodes, trigger detonation, arena_enclose and a rolling / landing bomb meeting a flame;
//    drained ONCE per frame_no at the top of bomb_update (whichever pass runs first: bombs_update_early).
//    skip direction = 0 none, d+1 = do not send flames in direction d (the way the chain came from).
//  - Pending table: 10 records of 0x18 (mem_calloc'd): a net "bomb id explodes" message that arrived before the
//    bomb's own create message. bomb_place (net flag) applies a matching one; bombs_pending_age drops them after
//    2 nominal frames' worth of ms.
//  - Influence grid: arena_w * arena_h int32 (mem_malloc'd with arena_w*4*arena_h BYTES; bombs_influence_bytes
//    holds that byte count). Zeroed once per frame_no by bomb_update; every live bomb raises its cell and the
//    cells its blast would reach to (age + 100); live flames raise theirs to 1000 (flame_add, flame_update_draw,
//    arena_enclose). Only the AI reads it (ai_cell_safe, ai_behave_escape_danger, search_find_safe_cell).
//  - Duds: in a LOCAL game a regular bomb placed when time() >= bombs_next_dud_time has a 1 in value 0x142
//    chance to be a dud (state 2): drawn "bomb regular green dud", no fuse, and it turns live (state 1, anim 0)
//    once its anim passes value 0x143 nominal frames. bombs_schedule_next_dud: next = time() + value 0x140 +
//    rand() % max(value 0x141, 1) (seconds).
//
// PER-FRAME CYCLE (arena_frame; see world_lib.h for the whole frame)
//   ... extra_update_draw, bombs_update_early = bomb_update(0) + bombs_pending_age, power_update_draw,
//   sound_update, flame_update_draw, arena_enclose, you_update_all (players kick / punch / grab / detonate /
//   drop here), campaign_check_stage_end, bombs_update_late = bomb_update(1), ...
//   bomb_update(pass): pass 0 updates the bombs with NO holder (+0x94 == 0), pass 1 the bombs WITH a holder
//   (after the players moved, so a carried bomb follows its holder). The test is on +0x94, not on the motion.
//
// bomb_update(pass) -- x87, NASM whole; mapped here because everything else feeds its state:
//   0. if bombs_last_frame != frame_no: bombs_last_frame = frame_no; memset(influence, 0, bombs_influence_bytes);
//      for i < queue_len: b = queue[i]; if b && b->state: b->age = b->fuse (word), b->skip_dir = (uint8)queue_dir[i];
//      queue[i] = 0. queue_len = 0.
//   1. for each of the 100 records, live (state != 0) and (holder == 0) != pass:
//      start_x/start_y = x/y (locals, for the net move test at the end);
//      anim_timer (+0x32, word) += frame_ms; while anim_timer > 0 (signed word) { ++anim; anim_timer -= mspf }.
//   2. MOVE (only when sim == 9), switch on motion (unsigned word; > 3 = none; jump table 0x423491, its data sits
//      in the code at 0x42348f-0x4234a0):
//      0 still: extra_at_cell(cell); a conveyor (type 2) -> dir = its dir; travel += value(0xbe +
//        opt_conveyor_speed) * frame_ms / mspf (unsigned div); 2 x one pixel toward the lane centre on the
//        perpendicular axis (map_px_offset_y when dir is odd, else map_px_offset_x); then the ROLLING loop below
//        from its "+100" step (so a bomb rides a conveyor without being motion 1).
//      1 rolling: travel (+0x74) += speed (+0x70) * frame_ms / mspf (unsigned); travel += 100; x -= dx[dir],
//        y -= dy[dir]; while travel > 0: nx = x + dx[dir], ny = y + dy[dir]; ox/oy = map_px_offset_x/_y(nx/ny);
//        along = ox*dx + oy*dy; at the cell centre (ox == 0 && oy == 0): an arrow extra (type 0) on the cell ->
//        dir = arrow dir, stop = 0. Then EVERY step: next cell = (col(nx) + dx[dir], row(ny) + dy[dir]);
//        flame_at(col(nx), row(ny)): a brick flame (type 9) -> STOP; any other flame -> bombs_queue_explode(b, 0),
//        net1_send_bomb_update(id, x, y, 0), STOP. else bomb_can_enter_cell(next) == 0 -> stop = 1 (NOTE: this
//        removes a visible power-up in the next cell every step); stop && along >= 0 -> STOP.
//        STOP: stop = 0; nx/ny snapped to the cell centre (px_to_col -> col_to_px, px_to_row -> row_to_px);
//        travel = 0; jelly: dir = (dir + 2) & 3 and, if motion != 0, tunes_play_throttled(0x87) (motion stays);
//        else: if motion != 0 tunes_play(0x82); motion = 0.
//        Each step ends x = nx, y = ny, travel -= 100.
//      2 flying: travel += speed * frame_ms / mspf (unsigned); while travel > 0: nx/ny = one pixel on; ox/oy;
//        col/row of nx/ny; at a cell centre: wrap around the arena (col >= w+2 -> nx -= (w+3)*cell_w;
//        col <= -2 -> nx += (w+3)*cell_w; rows likewise with h / cell_h); bounces (+0x48) += 1 when
//        px_to_col(x) != punch_x0 && px_to_row(y) != punch_y0 (QUIRK: punch_x0/_y0 are pixels compared with
//        cells, so this is nearly always true); bounces >= 3 -> land attempt: jelly on the grid: rand() %
//        max(value 0x29b, 1) == 0 -> dir = (dir + (rand() % 2) * 2 - 1) & 3 (2 rands); tunes_play(0xa0);
//        flight (+0x46) = 0; lands when map_cell == BLANK, no bomb_at, no power_at, no player (a player there ->
//        you_bomb_on_head(player), keep flying) and no warp extra (extra type 1 -> keep flying): travel = 0,
//        motion = 0, x/y = nx/ny, then flame_at(cell) -> bombs_queue_explode(b, 0) + net1_send_bomb_update(id,
//        x, y, 0). Otherwise (not a centre, < 3 bounces, blocked): x/y = nx/ny, travel -= 100, ++flight.
//      3 carried: holder = +0x94; holder->anim (+0x30, word) = 0 (a write into the PLAYER record);
//        holder->action (+0x4e) == 4 (lifting): k = clamp(holder->action_frame (+0x50) - 1, 0, 3);
//        x = hx + dx[hdir]*10 + dx[hdir]*value(0x1f4 + 2k); y = hy + dy[hdir]*10 - value(0x1f5 + 2k);
//        else x = hx + dx[hdir]*10, y = hy + dy[hdir]*10 - 0x28.  No holder (+0x94 == 0): travel = 0,
//        motion = 0 (it also snaps two STALE locals to a cell centre and discards them -- x/y untouched).
//   3. DRAW + FUSE: sprintf(buf, "bomb %s green", bomb_type_name(type)); type 0 && state 2: anim > value 0x143 ->
//      state = 1, anim = 0; else strcat(buf, " dud"). seq = ani_find_sequence(buf); frame =
//      ani_seqno_to_frameno(seq, anim). If you_get_alive_count() > 1: age += frame_ms unless (state 2 | motion
//      2/3 | type 1 | sim != 9); age >= fuse (signed words) -> EXPLODE (below). Then state == 0 -> next record.
//      Influence: v = age + 100; bombs_influence_set(cell, v); per direction 0..3, i = 1..range: stop at a
//      non-BLANK cell or a bomb_at; influence_set(cell, v); stop after a cell with any power_at.
//      Draw position: motion 2 -> the arc (x87, 0x424400-0x42450a): c = cell_w, or cell_h when dir is 0/2;
//      bounces < 3: y = round(y - sin(flight * pi / (c * 3.0)) * value 0x294); else y = round(y - sin(flight *
//      pi / c) * value 0x295) (doubles at 0x45a2c9/0x45a2d1/0x45a2d9; x87_sin 0x433b0b, x87_round 0x433b38).
//      sim != 9 -> the record's own x/y. graf_queue_frame_player(x, y, frame, colour). Net mode != 0 and the drawn
//      x/y differ from start_x/start_y -> net1_send_bomb_move(id, x, y, motion).
//   EXPLODE: state = 0; sim == 9 -> net1_send_bomb_update(id, x, y, 0); tunes_play(0xc8); for d = 0..3 (N E S W),
//      skipping d + 1 == skip_dir: flame_add(col, row, FLAME_CENTER, colour, owner) (so the centre is added up to
//      4 times); power_at(centre) VISIBLE -> power_remove, and a disease (type 2) with opt_diseases_destroyable
//      == 0 -> power_spawn_random(2); for i < range (unsigned byte): step d; bomb_at -> that bomb's owner = this
//      owner, bombs_queue_explode(it, ((d+2)&3)+1), net1_send_bomb_update(its id, its x, its y, same), stop;
//      power_at VISIBLE -> power_remove (+ the disease respawn), stop (no flame on that cell); map_cell SOLID ->
//      stop; BRICK -> flame_add(col, row, FLAME_BRICK, colour, owner -1), ++bomb_stat_bricks,
//      map_draw_tile_as(col, row, 0), power_reveal(col, row), stop; else flame_add(col, row, i == range-1 ? d
//      (tip) : d + 4 (mid), colour, owner).
//   bomb_update's EAX: bomb_list + 99*0x98 (the loop's last pointer). rand: power_spawn_random /
//   power_reveal / the jelly turn (2) / bomb_can_enter_cell's disease respawn, in record order. Sounds:
//   tunes_play 0x82 / 0xa0 / 0xc8, tunes_play_throttled 0x87.
//
// WHO CALLS WHOM (args: watcall EAX, EDX, EBX, ECX, then stack; EAX at every return; [] = outside the module)
//   bombs_pending_alloc() -> first record with active == 0, memset 0 (active NOT set: the caller does), or 0
//     (also 0 when bombs_pending is null). [memset].
//   bombs_pending_free(rec) -> rec->active = 0. EAX = rec.
//   bombs_pending_age() -> list null: nothing, EAX untouched. Else per ACTIVE record: age += frame_ms;
//     age > 2 * mspf (unsigned) -> ++bomb_stat_pending_expired, bombs_pending_free(rec). EAX = bombs_pending
//     + 9*0x18 (loop leftover).
//   bombs_pending_find(id) -> first active record with rec->id == id, or 0 (also when the list is null).
//   bomb_type_name(type) -> bomb_type_names[type], unchecked.
//   bombs_free() -> mem_free(bomb_list, tag, 0x81), (queue, 0x85), (queue_dir, 0x89), (influence, 0x8d),
//     (pending, 0x91), each only when non-null, pointer zeroed after. EAX = the last mem_free's result, or
//     untouched when all were null. (Registered by bombs_init via misc_register_deinit.)
//   bombs_schedule_next_dud() -> time(&bombs_next_dud_time); n = value_get(0x141) > 1 ? value_get(0x141) (a
//     SECOND call) : 1; r = rand() % n (idiv); bombs_next_dud_time += r + value_get(0x140). EAX = r + value 0x140.
//     ONE rand. Reads the wall clock.
//   bombs_init() -> mem_malloc(0x3b60, tag, 0xa3) -> bomb_list; mem_malloc(0x190, 0xa4) -> queue;
//     mem_malloc(0x190, 0xa5) -> queue_dir; bombs_influence_bytes = arena_w * 4 * arena_h; mem_malloc(that,
//     0xa8) -> influence (not zeroed); mem_calloc(eax 0x18, edx 10, ebx tag, ecx 0xaa) -> pending; bombs_reset;
//     bombs_schedule_next_dud; misc_register_deinit(0x422b3b bombs_free). EAX = misc_register_deinit's.
//     Called once by game_init_timing (after map_init). No checks on the allocations.
//   bombs_reset() -> for i < 100: queue[i] = 0; memset(&bomb_list[i], 0, 0x98); bomb_list[i].state = 0.
//     for i < 10: pending[i].active = 0. queue_len = 0. (queue_dir and influence untouched.) EAX = 9 (the
//     second loop's leftover index). Callers: bombs_init, match_start.
//   bombs_alloc() -> first record with state == 0, memset 0 (state stays 0: the caller sets it), or 0.
//   bomb_at(col, row) -> first live record with map_px_to_col(x) == col && map_px_to_row(y) == row && motion
//     not 2/3, or 0. px_to_col is called for every live record, px_to_row only when the column matched.
//     Callers: everyone (players, AI, aliens, map_walkable, power_spawn_random, arena_enclose, this module).
//   bomb_place(col, row, type, colour (ecx, byte); stack: owner, range, fuse_frames, delay_frames, id, net)
//     ret 0x18 -> net != 0 and a live record already has this id -> return (EAX = that id). ++bomb_stat_placed;
//     bombs_alloc (0 -> return, EAX 0); state = 1; net1_get_mode() == 0 && type == 0: time(&local);
//     local >= bombs_next_dud_time (unsigned) -> odds = value_get(0x142); bombs_schedule_next_dud(); odds == 0
//     -> 1; rand() % odds == 0 -> state = 2 (dud). Then: type, owner (word), x = map_col_to_px(col),
//     y = map_row_to_px(row), colour, range (byte), fuse = fuse_frames * mspf (word), age = -(delay_frames *
//     mspf) (word), placed_frame = frame_no, id, sim = net ? 4 : 9. net != 0: p = bombs_pending_find(id);
//     p && p->active == 1 -> bomb_net_explode(p->id, p->x, p->y, p->dir), ++bomb_stat_pending_used (the pending
//     record is NOT freed: it can hit a second bomb with the same id until it ages out).
//     EAX: net == 0 -> the record; net: 0 (no pending) / p->active (!= 1) / bomb_net_explode's EAX.
//     rand: 0, or 2 (schedule's + the roll) when the dud roll happens. Callers: you_drop_bomb (net 0; id =
//     owner*25 + a 0..24 counter in a network game, 0 locally -- local bombs all share id 0), net1_on_bomb_create
//     (net 1). Neither uses EAX.
//   bomb_can_enter_cell(col, row) -> bomb_at -> 0; you_player_at_cell -> 0; power_at VISIBLE -> power_remove,
//     a disease (2) with opt_diseases_destroyable == 0 -> power_spawn_random(2) (rand pairs); extra_at_cell
//     with type 1 (warp) -> 0; return map_cell == BLANK. Only bomb_update calls it (rolling, every pixel step).
//   bomb_cell_free(col, row) -> bomb_at -> 0; warp extra -> 0; return map_cell == BLANK. No writes.
//     Callers: ai_behave_bomb_bricks, ai_behave_bomb_player.
//   bombs_queue_explode(bomb, skip_dir) -> queue_len < 100: queue[len] = bomb, queue_dir[len] = skip_dir,
//     ++len, EAX = skip_dir; full: nothing, EAX = bomb. No dedup (the same bomb can be queued twice).
//   bomb_net_explode(id, x, y, dir) -> first live record with that id: x/y = x/y (pixels),
//     bombs_queue_explode(rec, dir) (EAX = its EAX). None: p = bombs_pending_alloc(); p: active = 1, id, x, y,
//     dir, age = 0 (EAX = p); else EAX 0. Callers: net1_on_bomb_update, bomb_place.
//   bomb_update(pass)            see above (NASM).
//   bombs_update_late() -> bomb_update(1). EAX = bomb_update's.          [arena_frame]
//   bombs_update_early() -> bomb_update(0), bombs_pending_age(). EAX = bombs_pending_age's.  [arena_frame]
//   bombs_count_owned(owner) -> number of live records whose owner (+0x3e, sign-extended) == owner. EAX = count.
//     Callers: player_update (x2), ai_behave_bomb_bricks, ai_behave_bomb_player.
//   bomb_start_kick(bomb, dir) -> (dir != bomb->dir || motion == 0) -> tunes_play(0x78);
//     motion != 0 && dir != bomb->dir -> snap x/y to the cell centre (px_to_col, col_to_px, px_to_row,
//     row_to_px), motion = 0, travel = 0; dir = dir; motion = 1; speed = value_get(0x12c). The stop flag is
//     NOT cleared. EAX = bomb. Sound -> NO_SHADOW.
//   bomb_kick(bomb, dir) -> motion 0 or 1: sim == 9 -> bomb_start_kick(bomb, dir) (EAX bomb); else
//     net1_send_bomb_push(id, dir) (EAX = its). Motion 2/3/other: nothing, EAX = bomb. NO_SHADOW (via
//     start_kick). Caller: player_step.
//   bomb_net_kick(id, dir) -> first live record with that id: bomb_start_kick (EAX = bomb); none: EAX =
//     bomb_list + 99*0x98. NO_SHADOW. Caller: net1_on_bomb_kick.
//   bombs_stop_rolling_owned(owner) -> live records of that owner, type != 2 (not jelly), motion == 1:
//     stop (+0x39) = 1. EAX = bomb_list + 99*0x98. Caller: player_update.
//   bomb_free(bomb) -> state = 0 (nothing else). EAX = bomb. Callers: bomb_net_remove, arena_enclose.
//   bomb_net_remove(id) -> first live record with that id: bomb_free (EAX = bomb); none: EAX = bomb_list +
//     99*0x98. Caller: net1_on_bomb_remove.
//   bomb_start_punch(bomb, dir) -> snap x/y to the cell centre (px_to_col, col_to_px, px_to_row, row_to_px);
//     motion = 0; travel = 0; dir = dir; motion = 2; speed = value_get(0x12d); stop = 0; bounces = 0;
//     flight = 0; punch_x0/_y0 = x/y (pixels); holder (+0x94) = 0 (the PLAYER's +0x94 back-link is NOT
//     cleared here). No sound. EAX = bomb.
//   bomb_punch(bomb, dir) -> motion 0, 1 or 3: sim == 9 -> bomb_start_punch (EAX bomb); else
//     net1_send_bomb_kick(id, dir) (EAX = its). Motion 2/other: EAX = bomb. Callers: player_update,
//     player_punch_bomb. (Names: bomb_kick sends net1_send_bomb_push 0x37, bomb_punch sends net1_send_bomb_kick
//     0x36 -- the net names are crossed, keep the addresses.)
//   bomb_net_punch(id, dir) -> like bomb_net_kick with bomb_start_punch. Caller: net1_on_bomb_punch.
//   player_punch_bomb(player) -> col = map_px_to_col(p->x) + dx[p->dir]; row = map_px_to_row(p->y) +
//     dy[p->dir]; b = bomb_at(col, row); b -> bomb_punch(b, p->dir), tunes_play(0x96) (the sound plays for a
//     remote bomb too). EAX = 1 ALWAYS. NO_SHADOW. Caller: player_update.
//   player_grab_bomb(bomb, player) -> bomb->holder = player; player->held_bomb (+0x94) = bomb; motion = 3;
//     stop = 0; tunes_play(0xaa). EAX = tunes_play's. NO_SHADOW. Caller: player_update (which then sets the
//     player's action 4 / action_frame 0).
//   player_detonate_trigger_bomb(owner) -> best = frame_no; among live records of that owner with type 1 and
//     motion not 2/3, the FIRST with the smallest placed_frame < best (strict: a bomb placed this frame never
//     qualifies); found -> bombs_queue_explode(b, 0), net1_send_bomb_update(id, x, y, 0) (EAX = its, sent even
//     in a local game -- the send checks the mode). None: EAX = bomb_list + 99*0x98. Caller: player_update.
//   player_untrigger_bombs(owner) -> live records of that owner with type 1: type = 0, age = 0 (word; the
//     original delay is lost: the full fuse starts now). EAX = bomb_list + 99*0x98. Callers: player_update,
//     you_enforce_powerup_limit.
//   bomb_net_set_pos(id, x, y, motion) -> first live record with that id: x, y, motion (word) = the args (no sim
//     test; EAX = the ecx argument); none: EAX = bomb_list + 99*0x98. Caller: net1_on_bomb_position.
//   bombs_influence_get(col, row) -> off the grid: 0; idx = row * arena_w + col; idx < 0 || idx >=
//     bombs_influence_bytes -> FATAL; else influence[idx]. Callers: the AI.
//   bombs_influence_set(col, row, value) -> off the grid: nothing; idx check -> FATAL; influence[idx] = max
//     (signed) of it and value. EAX: off the grid as world_lib's bounds tests (x < 0: x as it came in; x >= w:
//     x; y < 0: x; y >= h: y); on the grid: value. Callers: bomb_update, flame_add, flame_update_draw,
//     arena_enclose.
//   FATAL (both): gnw_debug_print("GET|SET (%u,%u) - ", col, row), gnw_debug_print("(%u vs %u) - ", idx,
//     bombs_influence_bytes), clue("Influence size"), misc_fatal_exit(0x69). The bound is in BYTES (4x the cell
//     count), so it fires only if arena_w*arena_h grew past 4x the size at bombs_init (or overflows); smaller
//     growth silently runs past the allocation.
//
// RANDOMNESS (rand 0x45190a)
//   bombs_schedule_next_dud: 1.  bomb_place: 0 or 2 (local game, regular bomb, wall clock past the dud time).
//   bomb_can_enter_cell: power_spawn_random's pairs (visible disease in the cell, opt_diseases_destroyable 0).
//   bomb_update: see above. All other functions: none. time(): bombs_schedule_next_dud, bomb_place (wall clock!).
//
// NETWORK (net1_get_mode: 0 local, 1 client, 2 host; the net1_send_* check the mode themselves)
//   Sends: bomb_kick (remote bomb) net1_send_bomb_push(id, dir); bomb_punch (remote) net1_send_bomb_kick(id,
//   dir); player_detonate_trigger_bomb and bomb_update net1_send_bomb_update(id, x, y, skip_dir); bomb_update
//   net1_send_bomb_move(id, x, y, motion) when net mode != 0. Receives (net1_on_*): bomb_place(net 1),
//   bomb_net_explode, bomb_net_kick, bomb_net_punch, bomb_net_remove, bomb_net_set_pos.
//
// QUIRKS TO KEEP (bit-for-bit)
//  - Every loop over the 100 records walks a pointer and an index together; a function that falls off the end
//    leaves EAX = bomb_list + 99*0x98 (the last pointer before the final increment). See each function above.
//  - Owner comparisons read the dword at +0x3c and shift right 16 (= the owner word at +0x3e, sign-extended);
//    likewise dir = dword +0x2a >> 16, motion (net move) = dword +0x2c >> 16, age (influence) = dword +0x42 >> 16.
//  - bomb_place: the duplicate-id test only for net bombs; ++bomb_stat_placed even when bombs_alloc fails; the
//    dud roll only in a local game, only for type 0; `local >= next` is UNSIGNED; value 0x141 is read twice when
//    > 1; fuse / age are 16-bit products (the high half of EDX is stale in the original's imul but only the low
//    16 bits are stored).
//  - bomb_at skips motion 2/3 bombs: flames and chains pass through flying / carried bombs.
//  - bombs_queue_explode silently drops when 100 are queued; queue_dir is stored as a dword, applied as a byte.
//  - bomb_start_kick: same direction while rolling -> no sound, no snap; it never clears the stop flag.
//  - bomb_start_punch zeroes the bomb's holder but not the player's back-link.
//  - bombs_pending_age compares 2*mspf < age UNSIGNED; ++ the expired stat before the free.
//  - bomb_place does not free the pending record it applies.
//  - The influence bound check uses the byte count (game_globals.inc's name "bombs_influence_cells" is wrong).
//
// FOR THE FUZZ AUTHOR (mid-game snapshot)
//  - Always valid: bomb_list (100 records), bombs_queue / _queue_dir (100 dwords each), bombs_influence
//    (>= arena_w*arena_h dwords, bombs_influence_bytes = arena_w*4*arena_h), bombs_pending (10 x 0x18) -- or null
//    for the pending functions' null paths; map geometry and ms_per_nominal_frame > 0 (world_lib.h); world grids
//    (power_grid, flame_grid, extras) for bomb_can_enter_cell / bomb_cell_free; player records for holders.
//  - Records: state 0 / 1 / 2 / junk (any non-zero is live), type 0 / 1 / 2, motion 0..3 (and > 3), sim 9 / 4,
//    owners -1..7 with several bombs per owner, ids duplicated and unique, x/y on and off cell centres and off
//    the grid (bomb_at's px helpers), placed_frame below / equal / above frame_no (detonate), stop 0/1, holder 0
//    or a player record (grab / start_punch).
//  - Queue: queue_len 0 / 99 / 100 (full drop). Pending: active 0 / 1 / 2, ids matching a placed net bomb, ages
//    around 2*mspf (and >= 0x80000000 for the unsigned compare).
//  - bomb_place: net 0 and 1, net mode 0 vs != 0, type 0 vs others, bombs_next_dud_time 0 (roll happens) vs
//    0xffffffff (never), value 0x142 = 0 / 1 / larger, a full bomb_list (alloc fails), a pending record waiting
//    for the id. CAUTION: time() is the wall clock -- the dud path writes it into bombs_next_dud_time, so an
//    original/rewrite pair straddling a second boundary differ; prefer next = 0xffffffff unless testing it.
//  - bomb_can_enter_cell: bombs / players / visible and hidden power-ups (disease with opt_diseases_destroyable
//    0 and 1) / warp and other extras / BLANK, BRICK, SOLID cells.
//  - Influence: col/row in and off the grid (fatal path needs arena_w*arena_h > 4x the allocation: skip).
//  - Sounds (tunes_play / tunes_play_throttled): bomb_start_kick, bomb_kick, bomb_net_kick, player_punch_bomb,
//    player_grab_bomb, bomb_update (and early/late) -> NO_SHADOW. Net sends: stub them or keep net mode 0.
//  - No unbounded loops outside bomb_update (whose anim-timer loop never ends if ms_per_nominal_frame <= 0 and
//    whose unsigned divides fault on 0). The fuzz must not run bomb_update / bombs_update_* without ani loaded
//    ("bomb regular green" ... sequences; a junk type indexes past bomb_type_names).
//  - value_get numbers: 0x140, 0x141, 0x142 (dud), 0x143 (dud frames), 0x12c (kick speed), 0x12d (punch speed),
//    0xbe + opt_conveyor_speed (conveyor), 0x1f4..0x1fb (carry offsets), 0x294 / 0x295 (arc heights), 0x29b
//    (jelly turn odds).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "world_lib.h"

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

// ---- bomb state (+0x00) ----
enum : int32_t { BOMB_STATE_FREE = 0, BOMB_STATE_LIVE = 1, BOMB_STATE_DUD = 2 };

// ---- bomb types (+0x04), index into bomb_type_names (0x45be44: "regular", "trigger", "jelly") ----
enum : int32_t { BOMB_REGULAR = 0, BOMB_TRIGGER = 1, BOMB_JELLY = 2 };

// ---- motion (+0x2e, word) ----
enum : int16_t { BOMB_STILL = 0, BOMB_ROLLING = 1, BOMB_FLYING = 2, BOMB_CARRIED = 3 };

// ---- sim (+0x10, byte) ----
enum : uint8_t { BOMB_SIM_REMOTE = 4, BOMB_SIM_LOCAL = 9 };

// ---- directions (dir_dx / dir_dy, world_dir_dx/_dy: N E S W = (0,-1) (1,0) (0,1) (-1,0)) ----
enum : int32_t { BOMB_DIR_N = 0, BOMB_DIR_E = 1, BOMB_DIR_S = 2, BOMB_DIR_W = 3 };

enum : uint32_t {
    BOMB_COUNT = 100,                // bomb_list records
    BOMB_REC_SIZE = 0x98,
    BOMB_QUEUE_LEN = 100,            // explode queue capacity
    BOMB_PENDING_COUNT = 10,
    BOMB_PENDING_SIZE = 0x18,
    BOMB_FILE_TAG = 0x45a2ae,        // "bombs.c"
    BOMB_LINE_MALLOC_LIST = 0xa3, BOMB_LINE_MALLOC_QUEUE = 0xa4, BOMB_LINE_MALLOC_QUEUE_DIR = 0xa5,
    BOMB_LINE_MALLOC_INFLUENCE = 0xa8, BOMB_LINE_CALLOC_PENDING = 0xaa,
    BOMB_LINE_FREE_LIST = 0x81, BOMB_LINE_FREE_QUEUE = 0x85, BOMB_LINE_FREE_QUEUE_DIR = 0x89,
    BOMB_LINE_FREE_INFLUENCE = 0x8d, BOMB_LINE_FREE_PENDING = 0x91,
    BOMB_LIST_BYTES = 0x3b60,        // 100 * 0x98
    BOMB_QUEUE_BYTES = 0x190,        // 100 * 4
    BOMB_INFLUENCE_BASE = 100,       // a bomb's influence = age + 100
    BOMB_STEP = 100,                 // travel units per pixel step
    BOMB_CARRY_AHEAD = 10,           // carried: px ahead of the holder (* dir)
    BOMB_CARRY_LIFT = 0x28,          // carried, holder not lifting: px above the holder
    BOMB_WRAP_MARGIN = 3,            // flying: wraps by (w + 3) cells past col >= w+2 / <= -2
    BOMB_LAND_BOUNCES = 3,           // flying: landing attempts from the 3rd cell centre on
    BOMB_FATAL_CODE = 0x69,          // misc_fatal_exit code of the influence bound check
    BOMB_X87_START = 0x424400,       // bomb_update's x87 range (the punched arc)
    BOMB_X87_END = 0x42450a,
    BOMB_UPDATE_END = 0x42459a,      // bomb_update's real end (out/functions.csv is short)
};

// ---- sounds (tunes ids) ----
enum : uint32_t {
    BOMB_SND_KICK = 0x78,            // bomb_start_kick (tunes_play)
    BOMB_SND_ROLL_STOP = 0x82,       // bomb_update: a rolling bomb stops (tunes_play)
    BOMB_SND_JELLY_BOUNCE = 0x87,    // bomb_update: a rolling jelly bounces (tunes_play_throttled)
    BOMB_SND_PUNCH = 0x96,           // player_punch_bomb
    BOMB_SND_LAND = 0xa0,            // bomb_update: a flying bomb's landing attempt
    BOMB_SND_GRAB = 0xaa,            // player_grab_bomb
    BOMB_SND_EXPLODE = 0xc8,         // bomb_update: explosion
};

// ---- value_get numbers ----
enum : uint32_t {
    BOMB_VAL_DUD_BASE_S = 0x140,     // seconds added to the next dud time
    BOMB_VAL_DUD_RAND_S = 0x141,     // + rand() % this (when > 1)
    BOMB_VAL_DUD_ODDS = 0x142,       // 1 in this (0 -> 1) for a dud once the time has come
    BOMB_VAL_DUD_FRAMES = 0x143,     // a dud turns live when anim > this
    BOMB_VAL_KICK_SPEED = 0x12c,     // bomb_start_kick: speed (+0x70)
    BOMB_VAL_PUNCH_SPEED = 0x12d,    // bomb_start_punch: speed
    BOMB_VAL_CONVEYOR = 0xbe,        // + opt_conveyor_speed: a conveyor's push speed
    BOMB_VAL_CARRY_X = 0x1f4,        // + 2k (k = clamp(action_frame - 1, 0, 3)): carried x offset (* dx)
    BOMB_VAL_CARRY_Y = 0x1f5,        // + 2k: carried y lift
    BOMB_VAL_ARC_FIRST = 0x294,      // flying arc height before the 3rd bounce
    BOMB_VAL_ARC_BOUNCE = 0x295,     // flying arc height after
    BOMB_VAL_JELLY_TURN = 0x29b,     // 1 in this: a landing jelly turns left/right
};

// String literals (addresses only): 0x45a2b6 "bomb %s green", 0x45a2c4 " dud", 0x45a2e1 "GET (%u,%u) - ",
// 0x45a30d "SET (%u,%u) - ", 0x45a2f0 "(%u vs %u) - ", 0x45a2fe "Influence size" (clue). Doubles: 0x45a2c9 pi,
// 0x45a2d1 3.0, 0x45a2d9 pi.

#pragma pack(push, 1)

// A player record as far as THIS module touches it (you.c owns the record; the players stage will map it in
// full -- do not extend this view here). Only offsets < 0x98 are known to be shared with the common layout.
struct bomb_player_view {
    uint8_t unk_00[0x1c];    // +0x00
    int32_t x;               // +0x1c px (player_punch_bomb, carried bomb position)
    int32_t y;               // +0x20 px
    uint8_t unk_24[0x08];    // +0x24
    int16_t dir;             // +0x2c facing 0..3 (read as dword +0x2a >> 16)
    uint8_t unk_2e[0x02];    // +0x2e
    uint16_t anim;           // +0x30 bomb_update (carried) writes 0 every frame
    uint8_t unk_32[0x0a];    // +0x32
    uint8_t color;           // +0x3c (you_drop_bomb passes it as bomb_place's ecx)
    uint8_t unk_3d;          // +0x3d
    int16_t index;           // +0x3e player index = the bombs' owner (you_drop_bomb's owner argument)
    uint8_t unk_40[0x0e];    // +0x40
    int16_t action;          // +0x4e 4 = lifting a bomb (player_update sets it after player_grab_bomb)
    int16_t action_frame;    // +0x50 0 at the grab; bomb_update uses clamp(it - 1, 0, 3) for the carry offsets
    uint8_t unk_52[0x42];    // +0x52
    struct bomb_rec* held_bomb; // +0x94 player_grab_bomb sets it (start_punch does NOT clear it)
};
static_assert(sizeof(bomb_player_view) == 0x98, "player view");
static_assert(offsetof(bomb_player_view, dir) == 0x2c, "player dir");
static_assert(offsetof(bomb_player_view, anim) == 0x30, "player anim");
static_assert(offsetof(bomb_player_view, index) == 0x3e, "player index");
static_assert(offsetof(bomb_player_view, action) == 0x4e, "player action");
static_assert(offsetof(bomb_player_view, action_frame) == 0x50, "player action frame");
static_assert(offsetof(bomb_player_view, held_bomb) == 0x94, "player held bomb");

// A bomb (0x98 bytes, bomb_list[100]). bombs_alloc memsets it; bomb_place fills it.
struct bomb_rec {
    int32_t state;           // +0x00 BOMB_STATE_*: != 0 = live for every test here (bomb_free / explode -> 0)
    int32_t type;            // +0x04 BOMB_* (bomb_type_name unchecked); untrigger turns 1 into 0
    uint8_t unk_08[0x04];    // +0x08
    int32_t id;              // +0x0c net id (bomb_place's 5th stack arg); all the bomb_net_* look it up
    uint8_t sim;             // +0x10 BOMB_SIM_LOCAL 9 / BOMB_SIM_REMOTE 4 (net-created)
    uint8_t unk_11[0x03];    // +0x11
    int32_t punch_x0;        // +0x14 px at bomb_start_punch (compared with a COLUMN by bomb_update)
    int32_t punch_y0;        // +0x18 px (compared with a ROW)
    int32_t x;               // +0x1c px: cell centre x (map_col_to_px) while still
    int32_t y;               // +0x20 px: the cell's bottom row (map_row_to_px) while still
    uint8_t unk_24[0x08];    // +0x24
    int16_t dir;             // +0x2c BOMB_DIR_* (read as dword +0x2a >> 16)
    int16_t motion;          // +0x2e BOMB_STILL / _ROLLING / _FLYING / _CARRIED (dword +0x2c >> 16 in net move)
    uint16_t anim;           // +0x30 ANI state of "bomb %s green"; also the dud's clock
    int16_t anim_timer;      // +0x32 ms accumulator (+= frame_ms; while > 0: ++anim, -= mspf)
    uint8_t unk_34[0x04];    // +0x34
    uint8_t skip_dir;        // +0x38 0 or d+1: no flames in direction d (set from the explode queue)
    uint8_t stop;            // +0x39 rolling: stop at the next cell centre (blocked / bombs_stop_rolling_owned)
    uint8_t unk_3a[0x02];    // +0x3a
    uint8_t color;           // +0x3c remap colour (graf_queue_frame_player, flame_add's cl)
    uint8_t unk_3d;          // +0x3d
    int16_t owner;           // +0x3e player index (read as dword +0x3c >> 16); a chain hands it on
    int32_t placed_frame;    // +0x40 frame_no at bomb_place (player_detonate_trigger_bomb: oldest first)
    int16_t age;             // +0x44 fuse ms: -(delay*mspf) at placing, += frame_ms; >= fuse -> explode
    int16_t flight;          // +0x46 flying: pixels since the last landing attempt (the arc's phase)
    int16_t bounces;         // +0x48 flying: cell centres passed (>= 3 -> landing attempts)
    int16_t fuse;            // +0x4a fuse_frames * mspf
    uint8_t range;           // +0x4c flame length in cells
    uint8_t unk_4d[0x23];    // +0x4d
    int32_t speed;           // +0x70 rolling / flying speed (value 0x12c / 0x12d)
    int32_t travel;          // +0x74 movement accumulator: += speed*frame_ms/mspf, -= 100 per pixel step
    uint8_t unk_78[0x1c];    // +0x78
    bomb_player_view* holder; // +0x94 carried: the holder's player record (selects bomb_update's pass)
};
static_assert(sizeof(bomb_rec) == 0x98, "bomb record");
static_assert(offsetof(bomb_rec, id) == 0x0c, "bomb id");
static_assert(offsetof(bomb_rec, sim) == 0x10, "bomb sim");
static_assert(offsetof(bomb_rec, punch_x0) == 0x14, "bomb punch x0");
static_assert(offsetof(bomb_rec, x) == 0x1c, "bomb x");
static_assert(offsetof(bomb_rec, y) == 0x20, "bomb y");
static_assert(offsetof(bomb_rec, dir) == 0x2c, "bomb dir");
static_assert(offsetof(bomb_rec, motion) == 0x2e, "bomb motion");
static_assert(offsetof(bomb_rec, anim) == 0x30, "bomb anim");
static_assert(offsetof(bomb_rec, anim_timer) == 0x32, "bomb anim timer");
static_assert(offsetof(bomb_rec, skip_dir) == 0x38, "bomb skip dir");
static_assert(offsetof(bomb_rec, stop) == 0x39, "bomb stop");
static_assert(offsetof(bomb_rec, color) == 0x3c, "bomb colour");
static_assert(offsetof(bomb_rec, owner) == 0x3e, "bomb owner");
static_assert(offsetof(bomb_rec, placed_frame) == 0x40, "bomb placed frame");
static_assert(offsetof(bomb_rec, age) == 0x44, "bomb age");
static_assert(offsetof(bomb_rec, flight) == 0x46, "bomb flight");
static_assert(offsetof(bomb_rec, bounces) == 0x48, "bomb bounces");
static_assert(offsetof(bomb_rec, fuse) == 0x4a, "bomb fuse");
static_assert(offsetof(bomb_rec, range) == 0x4c, "bomb range");
static_assert(offsetof(bomb_rec, speed) == 0x70, "bomb speed");
static_assert(offsetof(bomb_rec, travel) == 0x74, "bomb travel");
static_assert(offsetof(bomb_rec, holder) == 0x94, "bomb holder");

// A pending net explode (0x18 bytes, bombs_pending[10], mem_calloc'd).
struct bomb_pending {
    int32_t active;          // +0x00 0 free; bomb_net_explode sets 1; bomb_place applies it only when == 1
    int32_t id;              // +0x04 the bomb id it waits for
    int32_t x;               // +0x08 px
    int32_t y;               // +0x0c px
    int32_t dir;             // +0x10 skip_dir for bombs_queue_explode
    uint32_t age_ms;         // +0x14 += frame_ms; > 2*mspf (unsigned) -> dropped
};
static_assert(sizeof(bomb_pending) == 0x18, "pending record");
static_assert(offsetof(bomb_pending, age_ms) == 0x14, "pending age");

#pragma pack(pop)

// ---- bombs.c's globals ----
#define bomb_list              G(bomb_rec*, 0x46220c)      // [100] (bombs_init, line 0xa3)
#define bombs_queue            G(bomb_rec**, 0x4621f8)     // [100] explode queue: bomb pointers
#define bombs_queue_dir        G(int32_t*, 0x4621fc)       // [100] explode queue: skip_dir (stored as a byte)
#define bombs_queue_len        G(int32_t, 0x462200)        // entries in the queue (0..100)
#define bombs_influence        G(int32_t*, 0x4621f4)       // [arena_w * arena_h] danger values (not zeroed at init)
#define bombs_influence_bytes  G(int32_t, 0x462204)        // arena_w*4*arena_h at bombs_init: BYTES (memset size,
                                                           // and -- wrongly -- the index bound)
#define bombs_pending          G(bomb_pending*, 0x462208)  // [10] (mem_calloc, line 0xaa)
#define bombs_last_frame       G(int32_t, 0x462210)        // frame_no of bomb_update's last once-per-frame part
#define bombs_next_dud_time    G(uint32_t, 0x464af4)       // time_t: a dud may be rolled from then on
#define bomb_type_names        ((const char* const*)0x45be44) // [3] "regular", "trigger", "jelly"

// ---- stats_session (0x46429c) counters this module bumps (written only, as far as this module goes) ----
#define bomb_stat_placed       G(int32_t, 0x4642ac)        // stats +0x10: bomb_place calls past the dup check
#define bomb_stat_bricks       G(int32_t, 0x4642b8)        // stats +0x1c: bricks blasted (bomb_update)
#define bomb_stat_pending_used G(int32_t, 0x4642e0)        // stats +0x44: pending explodes applied (bomb_place)
#define bomb_stat_pending_expired G(int32_t, 0x4642e4)     // stats +0x48: pending explodes aged out

// ---- options read ----
#define bomb_opt_conveyor_speed G(int32_t, 0x464930)       // opt_conveyor_speed: value_get(0xbe + it)
#define bomb_opt_diseases_destroyable G(int32_t, 0x464990) // 0 -> a destroyed disease power-up respawns elsewhere

// Reused from world_lib.h: world_frame_ms (0x464958), world_ms_per_frame (0x46494c), world_frame_no (0x464994),
// map_arena_w / _h, map_cell_w / _h, world_dir_dx / _dy, flame_rec / FLAME_*, power_rec / POWER_*, world_extra /
// EXTRA_*, MAP_CELL_*, WORLD_NET_*.
//
// Function signatures (watcall; results in eax):
//   bombs_pending_alloc() -> bomb_pending* or 0   bombs_pending_free(p)   bombs_pending_age()
//   bombs_pending_find(id) -> bomb_pending* or 0   bomb_type_name(type) -> char*   bombs_free()   bombs_init()
//   bombs_schedule_next_dud()   bombs_reset()   bombs_alloc() -> bomb_rec* or 0   bomb_at(col, row) -> bomb_rec*/0
//   bomb_place(col, row, type, colour; owner, range, fuse_frames, delay_frames, id, net) -- 6 stack dwords, ret 0x18
//   bomb_can_enter_cell(col, row) -> 0/1   bomb_cell_free(col, row) -> 0/1   bombs_queue_explode(bomb, skip_dir)
//   bomb_net_explode(id, x, y, skip_dir)   bomb_update(pass 0/1)   bombs_update_late()   bombs_update_early()
//   bombs_count_owned(owner) -> n   bomb_start_kick(bomb, dir)   bomb_kick(bomb, dir)   bomb_net_kick(id, dir)
//   bombs_stop_rolling_owned(owner)   bomb_free(bomb)   bomb_net_remove(id)   bomb_start_punch(bomb, dir)
//   bomb_punch(bomb, dir)   bomb_net_punch(id, dir)   player_punch_bomb(player) -> 1
//   player_grab_bomb(bomb, player)   player_detonate_trigger_bomb(owner)   player_untrigger_bombs(owner)
//   bomb_net_set_pos(id, x, y, motion)   bombs_influence_get(col, row) -> value
//   bombs_influence_set(col, row, value)
// Outside callees: net1_send_bomb_update(id, x, y, skip_dir) 0x40f10f, net1_send_bomb_move(id, x, y, motion)
// 0x40f974, net1_send_bomb_kick(id, dir) 0x41013f, net1_send_bomb_push(id, dir) 0x41017a, you_player_at_cell
// (col, row) -> player* 0x421cb5, you_bomb_on_head(player) 0x421f7e, you_get_alive_count() 0x421969,
// extra_at_cell(col, row) -> world_extra* 0x405654, tunes_play 0x427961, tunes_play_throttled 0x427abb,
// time(time_t*) 0x451e3e, mem_malloc(size, file, line) 0x4184d0, mem_calloc 0x418511, mem_free(p, file, line)
// 0x41863d, misc_register_deinit 0x410ebf, gnw_debug_print (cdecl) 0x42c0c8, clue 0x41284a, misc_fatal_exit
// 0x4128c9.
