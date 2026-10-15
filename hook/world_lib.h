// world_lib.h -- shared description of BM95's arena "world": map.c (the cell grid), flame.c, power.c, the round
// clock, the gold-man sparkle effect, the level extras' per-frame update and two ANI sequence helpers, so every
// transcription of these functions uses the same names:
//   map_*   0x425d22-0x426704 (map_walkable 0x41e5c3 sits in player code; map_cell 0x425fb9 is already
//           rewritten in rw_map.cpp)       flame_* 0x426c4c-0x427138       power_* 0x424ecf-0x425d22
//   clock_* 0x410465-0x4108e1              effect_anim_update 0x420e39     extra_update_draw 0x4056ca
//   ani_seqno_to_frameno 0x41daa7, ani_seqno_stateno_get_offsets 0x41db41
//
// WHAT IT IS
//  - The grid (map.c): arena_w x arena_h int32 cells, row-major (cell[y * arena_w + x]), mem_malloc'd by
//    map_init. MAP_CELL_BLANK / _SOLID / _BRICK, and MAP_CELL_PENDING (-1) while a network client waits for the
//    host's rows. Every reader goes through map_cell (off the grid = SOLID). The tiles are drawn into the
//    BACKGROUND (graf_target_background ... graf_target_window around map_draw_tile), so a cell change costs one
//    tile repaint and the per-frame graf_restore_background carries it to the screen.
//    Geometry (map_init): 15 x 11 cells of 40 x 36 px; origin_x centres the grid horizontally on the screen,
//    origin_y = screen_h - rows*cell_h - 16. Pixel <-> cell: map_col_to_px = cell centre x, map_row_to_px =
//    the cell's BOTTOM row of pixels; map_px_to_col/_row and map_px_offset_x/_y invert them (see QUIRKS).
//  - Flames (flame.c): one 0x98-byte record per cell (flame_grid, arena_w*arena_h of them), added by bomb_update
//    (flame_add), aged and drawn by flame_update_draw, looked up by flame_at (players, AI, bombs, aliens,
//    arena_enclose). Types 0-8 are the blast pieces (tip/mid per direction, centre), drawn from the "green"
//    sequence in the owner's colour; type 9 is a burning brick, which clears the brick when it burns out.
//  - Power-ups (power.c): one 0x98-byte record per cell (power_grid). power_distribute hides them under bricks
//    at round start (state HIDDEN); bomb_update calls power_reveal when it blasts the brick (state VISIBLE);
//    a player / bomb / flame takes them (power_remove, or power_mark_taken + the next power_update_draw);
//    power_spawn_random / power_drop put taken-away powers back on free cells; power_scatter_cross moves hidden
//    powers out of the way when a player/alien spawn clears a cross of cells.
//  - The clock: limit / remaining / elapsed seconds; CLOCK_NO_LIMIT (1001) = no limit (drawn as "infinity").
//    The host sends the remaining seconds to clients, a client shows what it was sent.
//  - Sparkles (effect_anim_update, part of you.c): 100 x 0x10 records (you_sparkles, mem_calloc'd by you_init,
//    spawned by you_spawn_sparkle for the gold man), each plays the "goldman" sequence once.
//  - Extras (extra_update_draw, extra.c): the level's arrows / warps / conveyors / trampolines (records loaded by
//    extra_load_res, hook/rw_extra.cpp) -- per frame: animate and queue a frame; a warp's first update knocks
//    out its own cell and one random neighbour.
//  - ANI helpers: sequence number + state number -> the state's first frame number / its x,y offsets
//    (the state number wraps modulo the sequence's state count).
//
// PER-FRAME CYCLE (arena_frame 0x42a191; nothing when arena_paused)
//   frame_ms = now - frame_last_time, capped at value 0x1f; net1_receive; ++frame_no
//   clock_update_draw          -> queues the clock digits (first in the draw queue: under everything)
//   graf_restore_background    -> background (with the tiles) to the window buffer
//   map_blit_dirty             -> graf_set_clip(&map_dirty_rect) (the whole screen after map_draw_all)
//   extra_update_draw          -> queues arrows / warps / conveyors / trampolines
//   bombs_update_early
//   power_update_draw          -> drops taken records, queues the visible power-ups
//   sound_update
//   flame_update_draw          -> ages flames, burns bricks out, queues flame frames (player colours)
//   arena_enclose
//   you_update_all             -> players ... and LAST effect_anim_update (sparkles, player-colour requests)
//   campaign_check_stage_end (campaign only); bombs_update_late
//   "hurry" (value 0x65 = hurry seconds: tunes_play(0xa8c) once via 0x464984, blinking frame for 5 s)
//   misc_draw_watermark, graf_remap_debug_draw, net1_receive, sound_update, graf_present (flushes the queue;
//   PLAYER requests land on top), net1_service
// Per-frame functions here: clock_update_draw, map_blit_dirty, extra_update_draw, power_update_draw,
// flame_update_draw, effect_anim_update; called from per-frame code: map_cell, map_walkable, the px/col
// helpers, flame_at, power_at, power_remove, flame_add, power_reveal, map_draw_tile_as, map_set_cell*,
// clock_get_remaining/_elapsed, ani_seqno_*.
// One-off: map_init/_free, flame_init/_free, power_init/_free, clock_init (game_init_timing, in that order:
// map_init, bombs_init, power_init, extra_init, flame_init, ..., clock_init); per round (match_start):
// graf_target_background, map_generate, graf_load_field_bitmap, map_draw_all, graf_target_window, ...,
// bombs_reset, flame_clear, power_clear, you_reset_round, power_distribute, extra_setup_level, ...,
// clock_set_limit(opt_playtime), clock_reset, clock_start.
//
// WHO CALLS WHOM (inside this set; external callees in brackets)
//   map_set_cell -> map_cell, map_set_cell_redraw -> map_set_cell_raw, [graf_target_background], map_draw_tile,
//     [graf_target_window];  map_draw_tile_as -> map_cell, map_set_cell_raw, [targets], map_draw_tile,
//     map_set_cell_raw (restores the old value);  map_set_cross -> 5 x map_set_cell_raw;
//     map_set_cross_redraw -> 5 x map_set_cell_redraw (neither has a caller in the EXE);
//   map_draw_tile -> map_cell, [graf_restore_background_rect, sprintf, ani_find_sequence], ani_seqno_to_frameno,
//     [ani_frame_info, graf_blit_trans];  map_draw_all -> [graf_restore_background_rect], map_draw_tile;
//   map_generate -> [net1_get_mode, misc_delay, misc_get_message, misc_progress_title, menu_get_key,
//     net1_service, net1_send_map_request, misc_progress, scheme_get_cell, rand], map_cell, map_set_cell_raw;
//   map_walkable -> [bomb_at], map_cell;  map_init -> [mem_malloc, misc_register_deinit(map_free)];
//   flame_update_draw -> map_cell, map_set_cell_redraw, [bombs_influence_set, value_get, sprintf,
//     ani_find_sequence, ani_sequence_state_count], ani_seqno_to_frameno, ani_seqno_stateno_get_offsets,
//     map_row_to_px, map_col_to_px, [graf_queue_frame_player];  flame_add -> [bombs_influence_set, memset];
//   power_update_draw -> map_cell, [sprintf, ani_find_sequence], ani_seqno_to_frameno, [you_player_at_cell,
//     net1_send_power_place], map_row_to_px, map_col_to_px, [graf_queue_frame];
//   power_reveal -> [rand, misc_noop, net1_get_mode], clock_get_elapsed, [value_get], map_cell, power_at;
//   power_place -> [net1_get_mode, net1_send_power_place];  power_mark_taken / power_remove ->
//     [net1_send_power_remove];  power_net_take -> power_mark_taken;  power_spawn_random -> [rand], map_cell,
//     [bomb_at], power_at, [you_player_at_cell], power_place;  power_drop -> power_spawn_random;
//   power_move_hidden -> [rand], map_cell, power_at, [memset], map_set_cell_redraw;
//   power_scatter_cross -> power_move_hidden, map_cell;  power_distribute -> power_clear, [net1_get_mode,
//     misc_get_message, misc_progress_title, menu_get_key, net1_service, misc_delay, rand,
//     net1_send_power_request, misc_progress, value_get, abs], map_cell, power_at, [memset];
//   power_draw_icon -> [sprintf, ani_find_sequence], ani_seqno_to_frameno, [graf_queue_frame] (roulette);
//   clock_init -> [value_get], clock_set_limit;  clock_reset -> clock_stop;  clock_start -> [gnw_get_time];
//   clock_update_draw -> [net1_get_mode, gnw_get_time, net1_send_clock, value_get, ani_find_sequence],
//     ani_seqno_to_frameno, [graf_queue_frame, misc_get_message, sprintf, ani_frame_info];
//   effect_anim_update -> [ani_find_sequence, ani_sequence_state_count], ani_seqno_to_frameno,
//     [graf_queue_frame_player];
//   extra_update_draw -> map_cell, [misc_dir_name, sprintf, ani_find_sequence], ani_seqno_to_frameno,
//     map_row_to_px, map_col_to_px, [graf_queue_frame, net1_get_mode], map_set_cell_redraw, [net1_send_map_set,
//     rand, gnw_debug_print, ani_sequence_state_count];
//   ani_seqno_to_frameno / ani_seqno_stateno_get_offsets -> [clue, misc_fatal_exit] on a bad sequence.
//   Callers outside: bomb_update (flame_add, flame_at, power_reveal, map_draw_tile_as(x, y, 0), power_remove,
//   power_spawn_random), player_step/player_update (map_walkable, flame_at, power_at + power_remove,
//   power_scatter_cross(col, row, 0) on a player's first frame), you_enforce_powerup_limit(s)/you_bomb_on_head
//   (power_drop / power_spawn_random, power_is_exclusive), arena_enclose (map_set_cell_redraw(.., 1), flame_at
//   + flame_remove, power_at + power_remove), arena_regrow_bricks (map_set_cell(.., 2)), the net1_on_* handlers
//   (map_set_cell_raw, map_set_cell, power_net_set, power_net_take, clock_set_remaining), the AI (flame_at,
//   power_at, map_cell, px helpers), roulette (power_draw_icon), arena_play / you_find_winner (clock_expired).
//
// ALLOCATE / FREE (mem_malloc / mem_free with file tag + line; not zeroed by the allocator, not checked)
//   map_init:   arena_cells = mem_malloc(arena_w * 4 * arena_h, "map.c" 0x45a3c0, 0x13d), NOT cleared;
//               registers map_free (mem_free line 0x12b, pointer zeroed).
//   flame_init: flame_grid_cells = arena_w * arena_h; flame_grid = mem_malloc(cells * 0x98, "flame.c"
//               0x45a419, 0x2d); registers flame_free (line 0x23); then flame_clear (memset 0).
//   power_init: power_grid_cells = arena_w * arena_h; power_grid = mem_malloc(cells * 0x98, "power.c"
//               0x45a387, 0x32); registers power_free (line 0x28); then power_clear.
//   The grids are sized ONCE from map_init's 15 x 11; nothing reallocates them. you_sparkles is you.c's,
//   extras is extra.c's (extra_init).
//
// RANDOMNESS (the C library rand 0x45190a; Watcom's LCG, seeded by srand(time) in game_init_timing)
//   map_generate      local/host: one rand() % 100 per BRICK cell of the scheme (kept if < scheme_brick_density);
//                     client: rand() % 2 per pass (only for the first still-pending cell of the pass).
//   power_reveal      ALWAYS one rand() % 30 first (0 -> misc_noop); then, for a delayed type (see below), up to
//                     200 x (rand() % arena_w, rand() % arena_h) twice over.
//   power_distribute  per type: a negative count rolls rand() % 10 per placement; each placement up to 200 x
//                     (rand % w, rand % h); client: rand() % 2 per pass.
//   power_spawn_random  (rand % w, rand % h) pairs until a free cell (see QUIRKS for the try counting).
//   power_move_hidden up to 200 pairs, only when the cell holds a power (state != 0).
//   extra_update_draw a warp's first update (not on a client): rand() % 4 until the neighbour is on the grid.
//   flame / clock / sparkle / ani / px helpers: none. Time: clock_start and clock_update_draw call gnw_get_time.
//
// NETWORK (net1_get_mode: 0 local, 1 client, 2 host)
//   map_generate / power_distribute on a client: fill the grid with -1 and run a modal "waiting" loop
//   (menu_get_key: ESC sets game_state = 2) requesting cells until the host's rows arrive (net1_on_map_row,
//   net1_on_powerup_row). power_place sends when mode != 0; power_update_draw sends a visible power once
//   (4th drawn frame, nobody on the cell) whatever the mode (net1_send_* check the mode themselves);
//   power_mark_taken / power_remove send unless power_net_notify == 0 (power_net_take clears it around its
//   own call so a received take is not echoed). clock: the host sends the remaining seconds when they change;
//   a client takes clock_net_remaining as the truth. A warp on a client does not knock cells out.
//
// QUIRKS TO KEEP (bit-for-bit)
//  - map_px_to_col: x < origin_x subtracts origin_x ONCE more before the divide (x - 2*origin_x) / cell_w.
//    map_px_to_row: t = y - origin_y - (cell_h/2 - 1); if t < 0, y -= origin_y - 1 first; then
//    (y - origin_y - (cell_h/2 - 1)) / cell_h. Halves are arithmetic shifts (>> 1), divides truncate (idiv).
//  - map_px_offset_x: while x < origin_x: x += cell_w; return (x - origin_x) % cell_w - (cell_w >> 1).
//    map_px_offset_y: while y - origin_y - ((cell_h >> 1) - 1) < 0: y += cell_h; r = that % cell_h;
//    return r - (cell_h - 1) + ((cell_h >> 1) - 1).  Both loop forever / fault when the cell size is 0.
//  - map_draw_tile: cell 0 -> just the background rect; 1 -> "tile %u solid"; ANY other value (2, -1, junk) ->
//    "tile %u brick" (%u = current_field). No bounds check (off the grid map_cell says SOLID).
//  - map_draw_all: writes map_dirty_rect = {origin_x, 8, grid right, grid bottom} and then overwrites it with
//    {0, 0, screen_w, screen_h}.
//  - map_set_cell: compares with map_cell first, so off the grid (reads SOLID) it calls the redraw for any
//    value != 1, which then bounds-checks and does nothing.
//  - flame_update_draw: stamps x/y (+0x1c/+0x20) into EVERY record, live or not. The age (+0x44, word) is
//    read sign-extended and compared UNSIGNED against value * ms_per_nominal_frame. A brick flame burns out
//    after value 0x14 frames: if the cell is still BRICK it becomes BLANK (with redraw); state = -1, which
//    still draws this frame and is zeroed after the draw. Other flames call bombs_influence_set(x, y, 1000)
//    every frame and die (state 0, no draw) after value 0x0a frames. A brick flame's state is clamped to
//    count - 1; others wrap (ani modulo). The anim timer (+0x32, signed word) += frame_ms, then
//    while > 0: ++anim, -= ms_per_nominal_frame (word) -- also on the frame a flame dies; loops forever if
//    ms_per_nominal_frame is 0. The [ebp-8] "half cell" local is dead (always 0 on the offset path).
//  - flame_add: off the grid -> nothing; else bombs_influence_set(x, y, 1000), memset the record, state 1,
//    type, colour byte, owner word (its one stack argument; ret 4).
//  - power_update_draw: state != 0 && taken -> state = taken = 0 (that frame then skips). HIDDEN on a cell
//    that is no longer BRICK -> state 0 (lost). VISIBLE is drawn only on a BLANK cell; ++shown (+0x44) per
//    drawn frame and exactly at 4 the net send (if you_player_at_cell is 0). ++anim after each draw.
//  - power_reveal: the delayed types (5 punch, 6 grab, 11 disease3 -- by index) are not allowed in the first
//    value 0x66 seconds of a LOCAL game: the record is swapped (all 0x98 bytes) with a random brick cell's
//    live, non-delayed power, or else moved to a random empty brick cell (this cell's state = 0, and NO reveal).
//    The type test reads +4 WITHOUT checking the state: a dead record (state 0, stale type 5/6/11) still swaps,
//    pulling a hidden power onto this cell. Only a HIDDEN (1) record is revealed: state 2, +0x40 = frame_no.
//  - power_place: does not clear the taken flag (+8): a stale 1 kills the new power on the next update.
//  - power_spawn_random: type 13 (clog) -> nothing. Outer loop i < 100; each outer pass resets tries = 100;
//    inner: roll x, y; --tries; tries <= 0 -> give up (return); cell not BLANK -> roll again (same pass);
//    bomb / power / player on it -> next outer pass; else power_place(x, y, type).
//  - power_move_hidden(x, y, value): off the grid -> nothing. A live record (state != 0) is moved (copied whole,
//    source memset) to a random brick cell without a power (200 tries; on failure it stays). Then ALWAYS
//    map_set_cell_redraw(x, y, value). power_scatter_cross does (x,y), then (x,y-1), (x+1,y), (x,y+1), (x-1,y),
//    each only if map_cell there != SOLID.
//  - power_mark_taken / power_remove use the record's +0x1c/+0x20, which only power_update_draw keeps right
//    (records written by power_distribute/power_net_set have 0,0 until the next update).
//  - power_distribute: types 0..12 (not 13), count = value 0x190 + type; in a network game type 12 (random)
//    gets 0; negative = |count| rolls at 1 in 10. A placement memsets the record: state HIDDEN, type.
//  - power_type_name: index 0..14 -> table, else "unknown?" (0x45a398).  power_is_exclusive: 5, 6, 7, 9, 10.
//  - clock: the eax arguments of clock_reset / clock_start / clock_update_draw / clock_expired are ignored.
//    clock_init sets the limit to value 0x64 + 1. clock_update_draw computes a colour from graf_rgb555_to_index
//    (0x7fff, or 0x5000 when <= 30 s) and never uses it. Digits: each char of sprintf(message 0x119,
//    minutes, seconds) minus '0', drawn when 0..10 (':' = 10) from "numeric font", x advances by
//    the frame width + value 0x70; other chars are skipped without advancing.
//  - effect_anim_update: looks the sequence up only while the cached state count is 0; the state advances once
//    per new frame_no (not per call); a sparkle dies when state > count (so it shows state == count, i.e.
//    frame 0 again, once).
//  - extra_update_draw: walks all 100 records (not extras_count); any non-zero 'active' (including -1) is
//    processed. Arrow: on a BLANK cell ++anim and draw. Conveyor: ++anim always, draw state anim/3 on a BLANK
//    cell. Trampoline: on a BLANK cell, if anim != 0 ++anim and wrap to 0 past the state count; draw. Warp:
//    first update (warp_state 0 -> 1) knocks out cells (not a client); warp_type != 0 -> ++anim and draw
//    "extra warp %u" (whatever the cell). Type > 3: gnw_debug_print. The warp's neighbour loop never ends on a
//    1 x 1 grid.
//
// FUZZ AUTHOR (mid-game snapshot)
//  - Always valid: arena_cells (>= arena_w*arena_h int32), flame_grid / power_grid (>= arena_w*arena_h records;
//    keep arena_w*arena_h <= flame_grid_cells), map_cell_w/_h > 0, ms_per_nominal_frame > 0, frame_ms small
//    (<= value 0x1f), ani loaded (ani_seq_count/ani_seqs) with the sequences named below, current_field a level
//    whose "tile %u solid/brick" and "flame brick %u" exist, graf queue room (400 requests per flush).
//    Sequences missing -> fatal 0x69 inside ani_seqno_to_frameno.
//  - Grid paths: plant BLANK / SOLID / BRICK / -1 / junk cells; coordinates in and out of the grid (negative,
//    = w, = h). px helpers: pure functions of the six geometry globals and the argument (bound |arg| so the
//    offset loops end).
//  - Flames: plant records with state 0 / 1 / -1, type 0..9 (others index past the name table -> fatal),
//    age (+0x44) around value 0x0a / 0x14 * ms_per_nominal_frame (and >= 0x8000), anim timer (+0x32) negative
//    / positive, anim (+0x30) beyond the state count, brick flames on BRICK and on BLANK cells.
//  - Power-ups: state 0 / 1 / 2 / -1 with taken 0/1, types 0..13, on BRICK / BLANK / SOLID cells, shown
//    (+0x44) = 3 (the send on 4), players on / off the cell (you_player_at_cell), bombs (bomb_at).
//    power_reveal: net mode 0, clock_elapsed_s below / above value 0x66, delayed types and stale dead records,
//    a grid with / without other brick cells (both loops' fall-through). power_spawn_random: grids that are
//    full (gives up) or nearly full.
//  - Clock: clock_limit_s 1001 vs normal, clock_running 0/1, clock_last_time vs gnw_get_time, elapsed_ms past
//    the limit (negative remaining clamps to 0), net mode 1 (net_remaining <= 0) / 2 (changed -> send).
//  - Sparkles: you_sparkles records active / not, state around the count; effect_last_frame == / != frame_no;
//    effect_goldman_states 0 (forces the lookup) or cached.
//  - Extras: types 0..3 (and > 3), active 1 / -1, dir 0..3 (misc_dir_name), cells BLANK / not, warp_state 0
//    in net modes 0 and 1, warp_type 0 / with a sequence, trampoline anim 0 / at the count.
//  - Net-side functions (net1_send_*) must be stubbed or in mode 0; the client loops of map_generate and
//    power_distribute are modal UI (menu_get_key, misc_delay) -- not fuzzable as is.
//  - The world code reads these value_get numbers: 0x0a, 0x14 (flame_update_draw), 0x64 (clock_init), 0x66
//    (power_reveal), 0x6e, 0x6f, 0x70 (clock_update_draw), 0x190..0x19c (power_distribute); arena_frame
//    itself reads 0x1f and 0x65.
#pragma once
#include <stdint.h>
#include <stddef.h>

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

// ---- cell values (arena_cells) ----
enum : int32_t {
    MAP_CELL_PENDING = -1,   // a network client's cell not yet received (map_generate's client branch)
    MAP_CELL_BLANK = 0,      // floor: walkable, flames pass, power-ups visible
    MAP_CELL_SOLID = 1,      // indestructible (also what map_cell returns off the grid)
    MAP_CELL_BRICK = 2,      // destructible; hides power-ups
};

// ---- flame types (+0x04), index into flame_type_names (0x45bea0) ----
enum : int32_t {
    FLAME_TIP_N = 0, FLAME_TIP_E = 1, FLAME_TIP_S = 2, FLAME_TIP_W = 3,
    FLAME_MID_N = 4, FLAME_MID_E = 5, FLAME_MID_S = 6, FLAME_MID_W = 7,
    FLAME_CENTER = 8,
    FLAME_BRICK = 9,         // a burning brick: "flame brick %u" (current_field), drawn without offsets
};
enum : int32_t { FLAME_STATE_FREE = 0, FLAME_STATE_LIVE = 1, FLAME_STATE_LAST = -1 /* draw once more, then 0 */ };

// ---- power-up types (+0x04), index into power_type_names (0x45be50) ----
enum : int32_t {
    POWER_BOMB = 0, POWER_FLAME = 1, POWER_DISEASE = 2, POWER_KICKER = 3, POWER_SKATE = 4, POWER_PUNCH = 5,
    POWER_GRAB = 6, POWER_SPOOGE = 7, POWER_GOLDFLAME = 8, POWER_TRIGGER = 9, POWER_JELLY = 10,
    POWER_DISEASE3 = 11, POWER_RANDOM = 12, POWER_CLOG = 13,
    POWER_TYPES_DISTRIBUTED = 13,  // power_distribute walks 0..12
};
enum : int32_t {
    POWER_STATE_FREE = 0,
    POWER_STATE_HIDDEN = 1,  // under a brick (power_distribute)
    POWER_STATE_VISIBLE = 2, // revealed / placed: drawn on a BLANK cell, can be picked up
    POWER_STATE_PENDING = -1,// a network client's record not yet received
};

// ---- extra types (+0x04) -- hook/rw_extra.cpp ----
enum : int32_t { EXTRA_ARROW = 0, EXTRA_WARP = 1, EXTRA_CONVEYOR = 2, EXTRA_TRAMPOLINE = 3 };

enum : int32_t { WORLD_NET_LOCAL = 0, WORLD_NET_CLIENT = 1, WORLD_NET_HOST = 2 };   // net1_get_mode

enum : uint32_t {
    MAP_FILE_TAG = 0x45a3c0,         // "map.c"
    FLAME_FILE_TAG = 0x45a419,       // "flame.c"
    POWER_FILE_TAG = 0x45a387,       // "power.c"
    WORLD_REC_SIZE = 0x98,           // flame / power / extra (and player, bomb) record size
    MAP_INIT_W = 15, MAP_INIT_H = 11, MAP_INIT_CELL_W = 40, MAP_INIT_CELL_H = 36,   // map_init's constants
    MAP_INIT_BOTTOM_GAP = 0x10,      // origin_y = screen_h - h*cell_h - 0x10
    FLAME_INFLUENCE = 1000,          // bombs_influence_set value for a live flame / flame_add
    CLOCK_NO_LIMIT = 1001,           // clock_limit_s meaning "no time limit"
    SPARKLE_COUNT = 100,
    EXTRA_COUNT = 100,
    POWER_PLACE_TRIES = 200,         // power_reveal / power_move_hidden / power_distribute
    POWER_SPAWN_PASSES = 100,        // power_spawn_random outer passes (tries reset to 100 per pass)
    POWER_SHOWN_SEND = 4,            // power_update_draw sends a visible power on its 4th drawn frame
    MAP_PROGRESS_MSG = 0x12c,        // misc_get_message: map_generate's client wait title
    POWER_PROGRESS_MSG = 0x131,      // power_distribute's client wait title
    CLOCK_TEXT_MSG = 0x119,          // misc_get_message: the clock's sprintf format (minutes, seconds)
    WORLD_HURRY_SOUND = 0xa8c,       // arena_frame's tunes_play when the hurry starts
};

// ---- value_get numbers ----
enum : uint32_t {
    WORLD_VAL_FLAME_FRAMES = 0x0a,   // a blast flame's life in nominal frames (flame_update_draw)
    WORLD_VAL_BRICK_FRAMES = 0x14,   // a burning brick's life in nominal frames (flame_update_draw)
    WORLD_VAL_MAX_FRAME_MS = 0x1f,   // arena_frame's frame_ms cap
    WORLD_VAL_ROUND_SECONDS = 0x64,  // clock_init: limit = this + 1
    WORLD_VAL_HURRY_SECONDS = 0x65,  // arena_frame: hurry when remaining < this (for 5 s)
    WORLD_VAL_DELAY_SECONDS = 0x66,  // power_reveal: delayed types held back before this many elapsed seconds
    WORLD_VAL_CLOCK_X = 0x6e,        // clock_update_draw: screen x of the first glyph
    WORLD_VAL_CLOCK_Y = 0x6f,        // screen y
    WORLD_VAL_CLOCK_GAP = 0x70,      // pixels added after each glyph's width
    WORLD_VAL_POWER_COUNT = 0x190,   // + type: power-ups of that type per round (negative = 1-in-10 rolls)
};

#pragma pack(push, 1)

// A rectangle (left/top inclusive, right/bottom exclusive) -- the same layout as graf_rect in graf_lib.h.
struct world_rect {
    int32_t x0;              // +0x00
    int32_t y0;              // +0x04
    int32_t x1;              // +0x08
    int32_t y1;              // +0x0c
};
static_assert(sizeof(world_rect) == 0x10, "world rect");

// A flame record (0x98 bytes, flame_grid[y * arena_w + x]). The game's common 0x98-byte object layout (players,
// bombs, extras use the same offsets for active/type/x/y/anim/colour/owner). flame_add memsets it.
struct flame_rec {
    int32_t state;           // +0x00 FLAME_STATE_*; flame_at returns the record when != 0, flame_remove sets 0
    int32_t type;            // +0x04 FLAME_* (0..9)
    uint8_t unk_08[0x14];    // +0x08 not touched by the world code
    int32_t x;               // +0x1c grid column -- stamped every frame by flame_update_draw (all records)
    int32_t y;               // +0x20 grid row    -- stamped likewise
    uint8_t unk_24[0x0c];    // +0x24
    uint16_t anim;           // +0x30 ANI state number (++ per elapsed nominal frame)
    int16_t anim_timer;      // +0x32 ms accumulator: += frame_ms, while > 0 { ++anim; -= ms_per_nominal_frame }
    uint8_t unk_34[0x08];    // +0x34
    uint8_t color;           // +0x3c remap colour (player number / team) for graf_queue_frame_player; the bomb's +0x3c
    uint8_t unk_3d;          // +0x3d zeroed by flame_add (players' you_kill reads +0x3c as a dword)
    int16_t owner;           // +0x3e owner (player index), flame_add's stack argument (the bomb's +0x3e)
    uint8_t unk_40[0x04];    // +0x40
    int16_t age;             // +0x44 ms alive: += frame_ms per update (read sign-extended, compared unsigned)
    uint8_t unk_46[0x52];    // +0x46
};
static_assert(sizeof(flame_rec) == 0x98, "flame record");
static_assert(offsetof(flame_rec, x) == 0x1c, "flame x");
static_assert(offsetof(flame_rec, y) == 0x20, "flame y");
static_assert(offsetof(flame_rec, anim) == 0x30, "flame anim");
static_assert(offsetof(flame_rec, anim_timer) == 0x32, "flame anim timer");
static_assert(offsetof(flame_rec, color) == 0x3c, "flame colour");
static_assert(offsetof(flame_rec, owner) == 0x3e, "flame owner");
static_assert(offsetof(flame_rec, age) == 0x44, "flame age");

// A power-up record (0x98 bytes, power_grid[y * arena_w + x]). Records are copied whole (rep movsd 0x26 dwords)
// by power_reveal / power_move_hidden, so every byte travels with the power-up.
struct power_rec {
    int32_t state;           // +0x00 POWER_STATE_*; power_at returns the record when != 0
    int32_t type;            // +0x04 POWER_* (power_reveal tests it even when state == 0)
    int32_t taken;           // +0x08 1 = power_mark_taken: power_update_draw clears state and taken next frame
    uint8_t unk_0c[0x10];    // +0x0c
    int32_t x;               // +0x1c grid column -- stamped every frame by power_update_draw (all records);
                             //       read by power_mark_taken / power_remove for the net message
    int32_t y;               // +0x20 grid row    -- likewise
    uint8_t unk_24[0x0c];    // +0x24
    uint16_t anim;           // +0x30 ANI state number: ++ after every draw; 0 from power_place / distribute
    uint8_t unk_32[0x0e];    // +0x32
    int32_t reveal_frame;    // +0x40 frame_no when power_reveal turned it VISIBLE (not read by the world code)
    int16_t shown;           // +0x44 drawn frames (++ per draw; == 4 -> net1_send_power_place); 0 from place/distribute
    uint8_t unk_46[0x52];    // +0x46
};
static_assert(sizeof(power_rec) == 0x98, "power record");
static_assert(offsetof(power_rec, taken) == 0x08, "power taken");
static_assert(offsetof(power_rec, x) == 0x1c, "power x");
static_assert(offsetof(power_rec, y) == 0x20, "power y");
static_assert(offsetof(power_rec, anim) == 0x30, "power anim");
static_assert(offsetof(power_rec, reveal_frame) == 0x40, "power reveal frame");
static_assert(offsetof(power_rec, shown) == 0x44, "power shown");

// An extra (0x98 bytes, extras[100]) -- the record of hook/rw_extra.cpp ("Extra") with the fields
// extra_update_draw touches. NOTE: rw_extra.cpp calls +0x2a "anim"; extra_update_draw only reads the dword at
// +0x2a and shifts it right 16, i.e. the sign-extended dir word at +0x2c. The animation counter is +0x30.
struct world_extra {
    int32_t active;          // +0x00 0 free (skipped), 1 live, -1 awaited from the host (still processed)
    int32_t type;            // +0x04 EXTRA_*
    uint8_t unk_08[0x14];    // +0x08
    int32_t x;               // +0x1c grid cell
    int32_t y;               // +0x20
    uint8_t unk_24[0x08];    // +0x24
    int16_t dir;             // +0x2c arrow/conveyor: direction 0-3 (misc_dir_name); warp: its idno
    int16_t link;            // +0x2e warp: the idno it sends to
    uint16_t anim;           // +0x30 ANI state number (extra_update_draw; trampolines: 0 = idle, set by players)
    uint8_t unk_32[0x02];    // +0x32
    uint16_t warp_type;      // +0x34 warp: the file's type field; 0 = not drawn, else "extra warp %u"
    uint8_t unk_36[0x5c];    // +0x36
    uint8_t warp_state;      // +0x92 warp: 0 until the first update (which knocks out cells), then 1
    uint8_t unk_93[0x05];    // +0x93
};
static_assert(sizeof(world_extra) == 0x98, "extra record");
static_assert(offsetof(world_extra, dir) == 0x2c, "extra dir");
static_assert(offsetof(world_extra, anim) == 0x30, "extra anim");
static_assert(offsetof(world_extra, warp_type) == 0x34, "extra warp type");
static_assert(offsetof(world_extra, warp_state) == 0x92, "extra warp state");

// A sparkle (0x10 bytes, you_sparkles[100]; mem_calloc'd by you_init, freed by its deinit 0x421319).
struct world_sparkle {
    int32_t active;          // +0x00 1 = playing (you_spawn_sparkle), 0 = free
    int32_t x;               // +0x04 screen x (player x + rand % 40 - 20)
    int32_t y;               // +0x08 screen y (player y + rand % 50 - 48)
    int32_t state;           // +0x0c ANI state of "goldman": ++ once per frame_no; > count -> active = 0
};
static_assert(sizeof(world_sparkle) == 0x10, "sparkle");
static_assert(offsetof(world_sparkle, state) == 0x0c, "sparkle state");

// The clock (0x4601a0..0x4601bf, 8 dwords).
struct clock_state {
    uint32_t last_time;      // +0x00 gnw_get_time at clock_start / the previous running update
    int32_t remaining_s;     // +0x04 seconds left (clock_get_remaining unless no limit); >= 0
    int32_t limit_s;         // +0x08 the round's length in seconds, CLOCK_NO_LIMIT = none
    int32_t limit_ms;        // +0x0c limit_s * 1000
    int32_t net_remaining_s; // +0x10 client: the host's value (clock_set_remaining); host: the last value sent;
                             //       clock_reset sets it to limit_s
    int32_t running;         // +0x14 1 between clock_start and clock_stop
    int32_t elapsed_ms;      // +0x18 ms run since clock_reset (only while running, only off a client)
    int32_t elapsed_s;       // +0x1c max(limit_s - remaining_s, 0) (clock_get_elapsed)
};
static_assert(sizeof(clock_state) == 0x20, "clock state");
static_assert(offsetof(clock_state, net_remaining_s) == 0x10, "clock net remaining");
static_assert(offsetof(clock_state, elapsed_s) == 0x1c, "clock elapsed");

// ANI records the two helpers walk (hook/rw_ani.cpp: AniSeq / AniState / AniStateFrame).
struct ani_state_frame {
    int32_t frame;           // +0x00 global frame number (ani_seqno_to_frameno returns frames[0].frame)
    int32_t x;               // +0x04 x offset (ani_seqno_stateno_get_offsets *ebx)
    int32_t y;               // +0x08 y offset (*ecx)
};
static_assert(sizeof(ani_state_frame) == 0x0c, "ani state frame");

struct ani_state {
    int32_t v0, v1, v2;      // +0x00..+0x0b not read here
    int32_t nframes;         // +0x0c not read here (frames[0] is used unchecked)
    ani_state_frame* frames; // +0x10
};
static_assert(sizeof(ani_state) == 0x14, "ani state");
static_assert(offsetof(ani_state, frames) == 0x10, "ani state frames");

struct ani_seq {
    char name[0x2a];         // +0x00
    uint16_t pad;            // +0x2a
    int32_t info0;           // +0x2c
    int32_t info1;           // +0x30
    uint32_t nstates;        // +0x34 0 -> fatal; the state number is taken modulo this (unsigned div)
    ani_state* states;       // +0x38
};
static_assert(sizeof(ani_seq) == 0x3c, "ani sequence");
static_assert(offsetof(ani_seq, nstates) == 0x34, "ani nstates");
static_assert(offsetof(ani_seq, states) == 0x38, "ani states");

#pragma pack(pop)

// ---- map.c's globals ----
#define map_cells              G(int32_t*, 0x46222c)    // arena_cells: arena_w * arena_h cells, row-major (map_init)
#define map_dirty_rect         G(world_rect, 0x46221c)  // the clip map_blit_dirty sets (0x46221c..0x46222b);
                                                        // map_draw_all leaves it = whole screen
#define map_arena_w            G(int32_t, 0x4648ac)     // arena_w: columns (also the row stride); 15 from map_init
#define map_arena_h            G(int32_t, 0x4648b4)     // arena_h: rows; 11
#define map_cell_w             G(int32_t, 0x4648a4)     // cell width in px; 40
#define map_cell_h             G(int32_t, 0x4648a0)     // cell height in px; 36
#define map_origin_x           G(int32_t, 0x464898)     // screen x of column 0's left edge
#define map_origin_y           G(int32_t, 0x4648a8)     // screen y of row 0's top edge

// ---- flame.c's globals ----
#define flame_grid             G(flame_rec*, 0x46224c)  // [flame_grid_cells] one record per cell
#define flame_grid_cells       G(int32_t, 0x462248)     // arena_w * arena_h at flame_init (memset size / 0x98)
#define flame_type_names       ((const char**)0x45bea0) // [10] "tipnorth" .. "center", "brick"

// ---- power.c's globals ----
#define power_grid             G(power_rec*, 0x462214)  // [power_grid_cells] one record per cell
#define power_grid_cells       G(int32_t, 0x462218)     // arena_w * arena_h at power_init
#define power_net_notify       G(int32_t, 0x45be98)     // initial 1; power_net_take clears it around power_mark_taken
                                                        // so mark_taken / remove don't send net1_send_power_remove
#define power_type_names       ((const char**)0x45be50) // [15] the names (power_type_name, "power %s" sequences)

// ---- clock globals ----
#define clock_vars             G(clock_state, 0x4601a0)
#define clock_last_time        G(uint32_t, 0x4601a0)    // see clock_state
#define clock_remaining_s      G(int32_t, 0x4601a4)
#define clock_limit_s          G(int32_t, 0x4601a8)
#define clock_limit_ms         G(int32_t, 0x4601ac)
#define clock_net_remaining_s  G(int32_t, 0x4601b0)
#define clock_running          G(int32_t, 0x4601b4)
#define clock_elapsed_ms       G(int32_t, 0x4601b8)
#define clock_elapsed_s        G(int32_t, 0x4601bc)

// ---- effect (sparkle) globals ----
#define effect_sparkles        G(world_sparkle*, 0x4621cc) // you_sparkles [100]
#define effect_goldman_seq     G(int32_t, 0x45be40)     // the "goldman" sequence number (looked up lazily)
#define effect_goldman_states  G(int32_t, 0x4621ec)     // its state count; 0 = look it up again this call
#define effect_last_frame      G(int32_t, 0x4621f0)     // frame_no at the end of the last effect_anim_update

// ---- ANI globals the helpers read ----
#define world_ani_seq_count    G(int32_t, 0x461b58)     // ani_sequence_count: sequence numbers 0..count-1
#define world_ani_seqs         G(ani_seq*, 0x461b5c)    // ani_sequences

// ---- other modules' globals the world code reads / writes ----
#define world_extras           G(world_extra*, 0x45e0a8) // extras [100] (extra_init)
#define world_frame_ms         G(int32_t, 0x464958)     // frame_ms: ms since the previous arena frame (capped)
#define world_ms_per_frame     G(int32_t, 0x46494c)     // ms_per_nominal_frame (1000 / nominal fps)
#define world_frame_no         G(int32_t, 0x464994)     // frame_no: ++ per arena frame (power_reveal, sparkles)
#define world_frame_last_time  G(uint32_t, 0x46496c)    // frame_last_time (arena_frame)
#define world_current_field    G(uint32_t, 0x46499c)    // current_field: the level number in "tile %u ..." and
                                                        // "flame brick %u"
#define world_brick_density    G(int32_t, 0x4647a0)     // scheme_brick_density: % of the scheme's bricks kept
#define world_game_state       G(int32_t, 0x464a68)     // game_state: set to 2 by an ESC in the client waits
#define world_screen_w         G(int32_t, 0x464a70)     // graf_screen_w (map_init, map_draw_all, hurry)
#define world_screen_h         G(int32_t, 0x464a6c)     // graf_screen_h
#define world_arena_paused     G(int32_t, 0x4646ac)     // arena_paused: arena_frame does nothing
#define world_campaign_active  G(int32_t, 0x46489c)     // campaign_active (arena_frame)
#define world_hurry_played     G(int32_t, 0x464984)     // arena_frame: the hurry sound has been started
#define world_opt_playtime     G(int32_t, 0x464948)     // opt_playtime: match_start's clock_set_limit argument
#define world_net_mode         G(int32_t, 0x460058)     // net_mode (read through net1_get_mode)
#define world_dir_dx           ((const int32_t*)0x45becc) // dir_dx[4] (N, E, S, W column deltas; the warp neighbour)
#define world_dir_dy           ((const int32_t*)0x45bedc) // dir_dy[4] (row deltas)
#define world_rgb555_to_index  ((const uint8_t*)0x495390) // clock_update_draw's dead colour lookup (0x7fff / 0x5000)

// String literals (addresses only): 0x45a3a4 "tile %u solid", 0x45a3b2 "tile %u brick", 0x45a421 "flame %s %u",
// 0x45a42d "flame %s green", 0x45a38f "power %s", 0x45a398 "unknown?", 0x458e1c "infinity", 0x458e25 "numeric
// font", 0x45a252 "goldman", 0x45a8d3 "hurry", 0x4585e6 "extra arrow %s", 0x4585f5 "knocking out %u,%u\n",
// 0x458609 "extra warp %u", 0x458617 "extra conveyor %s", 0x458629 "extra trampoline", 0x45863a "Unhandled extra
// type: %u\n", 0x45a0e5 / 0x45a10e the ani helpers' fatal clues (then misc_fatal_exit(0x69)).
//
// Function signatures (watcall; results in eax):
//   map_walkable(x, y) -> 1 if no bomb_at and cell BLANK        map_cell(x, y) -> cell, SOLID off the grid
//   map_draw_tile(x, y)  map_set_cell_raw(x, y, v)  map_set_cell_redraw(x, y, v)  map_draw_tile_as(x, y, v)
//   map_set_cell(x, y, v)  map_set_cross(x, y, v)  map_set_cross_redraw(x, y, v)  map_generate()  map_draw_all()
//   map_blit_dirty()  map_free()  map_init() -> misc_register_deinit's result
//   map_col_to_px(col) / map_row_to_px(row) -> px;  map_px_offset_x(px) / _y(px) -> offset from the cell's anchor;
//   map_px_to_col(px) / map_px_to_row(px) -> cell
//   flame_free() flame_init() flame_clear() flame_update_draw()
//   flame_add(x, y, type, colour (cl), owner (one stack dword, callee pops 4))  flame_at(x, y) -> flame_rec* or 0
//   flame_remove(rec)
//   power_free() power_init() power_clear() power_update_draw() power_reveal(x, y) power_place(x, y, type)
//   power_at(x, y) -> power_rec* or 0   power_mark_taken(rec)  power_remove(rec)  power_net_take(x, y)
//   power_spawn_random(type)  power_net_set(x, y, state, type)  power_move_hidden(x, y, cell value)
//   power_scatter_cross(x, y, cell value)  power_distribute()  power_drop(unused, type)  power_is_exclusive(type)
//   power_draw_icon(px x, px y, type)  power_type_name(type) -> char*
//   clock_init() clock_set_limit(s) clock_reset() clock_start() clock_stop() clock_set_remaining(s)
//   clock_get_remaining() -> s (1001 = no limit)  clock_get_elapsed() -> s  clock_update_draw()  clock_expired() -> 0/1
//   effect_anim_update()  extra_update_draw()
//   ani_seqno_to_frameno(seq, state) -> frame;  ani_seqno_stateno_get_offsets(seq, state, int* x or 0, int* y or 0)
