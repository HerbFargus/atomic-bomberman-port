// bmport -- rewrites from power.c (see world_lib.h): the per-cell power-up grid -- allocation, the per-frame
// update/draw, reveal under a blasted brick, placing / taking / removing, the random respawns, hiding the
// round's power-ups under bricks (power_distribute, with a network client's modal wait), and the small
// lookups (power_is_exclusive, power_draw_icon, power_type_name).
//
// Every call to another game function goes through its original address (power_* calls among themselves too).
// rand() calls are the game's, in the original's order and number. EAX at each return is what the original
// leaves there (worked out per path below; off-grid early-outs leave the last coordinate the bounds test loaded).
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "world_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t rand_() { return (int32_t)watcall(game::rand_addr); }

// The record at column x, row y: grid + x*0x98 + y*w*0x98 (32-bit wrapping, as the original's imuls).
inline power_rec* rec_at_(int32_t x, int32_t y) {
    const uint32_t p = u(power_grid) + (uint32_t)x * WORLD_REC_SIZE + (uint32_t)y * (uint32_t)map_arena_w * WORLD_REC_SIZE;
    return (power_rec*)p;
}

// The original's bounds test: x < 0 | x >= w | y < 0 | y >= h. Off the grid: *eax = the last value the test
// loaded into EAX (x for the first three, y for the last; x < 0 leaves EAX as it came in, `eax_in`).
inline bool off_grid_(int32_t x, int32_t y, uint32_t eax_in, uint32_t* eax) {
    if (x < 0) { *eax = eax_in; return true; }
    if (x >= map_arena_w) { *eax = (uint32_t)x; return true; }
    if (y < 0) { *eax = (uint32_t)x; return true; }
    if (y >= map_arena_h) { *eax = (uint32_t)y; return true; }
    return false;
}

// rep movsd 0x26 dwords, forward
inline void copy_rec_(void* dst, const void* src) {
    uint32_t* d = (uint32_t*)dst;
    const uint32_t* s = (const uint32_t*)src;
    for (int i = 0; i < (int)(WORLD_REC_SIZE / 4); i++) d[i] = s[i];
}

// power_type_names[type] read unchecked: (type << 2) + 0x45be50
inline uint32_t name_ptr_(int32_t type) { return *(const uint32_t*)((uint32_t)type * 4u + 0x45be50u); }

// sprintf(buf, "power %s", name) ; ani_find_sequence(buf) -> sequence number
inline uint32_t power_seq_(int32_t type) {
    char buf[0x64];
    const uint32_t args[3] = {u(buf), 0x45a38f, name_ptr_(type)};
    cdecl_call(game::sprintf_addr, 3, args);
    return watcall(game::ani_find_sequence_addr, u(buf));
}

// ---- power_free 0x424ecf -------------------------------------------------------------------------------------------
// The grid freed (mem_free, line 0x28) and zeroed when allocated. EAX: mem_free's, or untouched (no grid).
uint32_t power_free_(uint32_t eax, uint32_t ecx) {
    if (u(power_grid) == 0) return eax;
    const uint32_t r = watcall(game::mem_free_addr, u(power_grid), POWER_FILE_TAG, 0x28, ecx);
    power_grid = nullptr;
    return r;
}

// ---- power_init 0x424f0b -------------------------------------------------------------------------------------------
// cells = w * h; grid = mem_malloc(cells * 0x98, line 0x32) (not checked); misc_register_deinit(power_free);
// power_clear. EAX: power_clear's.
uint32_t power_init_(uint32_t ecx) {
    power_grid_cells = (int32_t)((uint32_t)map_arena_w * (uint32_t)map_arena_h);
    power_grid = (power_rec*)watcall(game::mem_malloc_addr, (uint32_t)power_grid_cells * WORLD_REC_SIZE,
                                     POWER_FILE_TAG, 0x32, ecx);
    watcall(game::misc_register_deinit_addr, game::power_free_addr, POWER_FILE_TAG, 0x32, ecx);
    return watcall(game::power_clear_addr, 0, POWER_FILE_TAG, 0x32, ecx);
}

// ---- power_clear 0x424f5e ------------------------------------------------------------------------------------------
// memset(grid, 0, cells * 0x98). EAX: memset's.
uint32_t power_clear_(uint32_t ecx) {
    return watcall(game::memset_addr, u(power_grid), 0, (uint32_t)power_grid_cells * WORLD_REC_SIZE, ecx);
}

// ---- power_update_draw 0x424f89 ------------------------------------------------------------------------------------
// Every record, rows outer, columns inner (the pointer walks linearly from the grid): x/y stamped; live && taken
// -> state = taken = 0; HIDDEN on a cell no longer BRICK -> state 0; VISIBLE on a BLANK cell: "power %s" frame
// anim, ++shown (word), shown == 4 && nobody on the cell -> net1_send_power_place(x, y, state, type); queued at
// (col px, row px) (row converted first); ++anim. Type indexes the name table unchecked.
// EAX: the row counter at the exit (h, or 0 when h <= 0).
uint32_t power_update_draw_() {
    power_rec* r = power_grid;
    int32_t y = 0;
    for (; y < map_arena_h; y++) {
        for (int32_t x = 0; x < map_arena_w; x++, r++) {
            r->x = x;
            r->y = y;
            if (r->state != 0 && r->taken != 0) {
                r->state = 0;
                r->taken = 0;
            }
            if (r->state == POWER_STATE_HIDDEN && (int32_t)watcall(game::map_cell_addr, (uint32_t)x, (uint32_t)y) != MAP_CELL_BRICK)
                r->state = 0;
            if (r->state != POWER_STATE_VISIBLE) continue;
            if (watcall(game::map_cell_addr, (uint32_t)x, (uint32_t)y) != 0) continue;
            const uint32_t seq = power_seq_(r->type);
            const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, seq, (uint32_t)r->anim);
            r->shown = (int16_t)(r->shown + 1);
            if (r->shown == (int16_t)POWER_SHOWN_SEND &&
                watcall(game::you_player_at_cell_addr, (uint32_t)x, (uint32_t)y) == 0)
                watcall(game::net1_send_power_place_addr, (uint32_t)x, (uint32_t)y, (uint32_t)r->state, (uint32_t)r->type);
            const uint32_t py = watcall(game::map_row_to_px_addr, (uint32_t)y, 0, frame);
            const uint32_t px = watcall(game::map_col_to_px_addr, (uint32_t)x, py, frame);
            watcall(game::graf_queue_frame_addr, px, py, frame);
            r->anim = (uint16_t)(r->anim + 1);
        }
    }
    return (uint32_t)y;
}

// ---- power_reveal 0x425107 -----------------------------------------------------------------------------------------
// Always rand() % 30 first (0 -> misc_noop). Off the grid: nothing. In a LOCAL game before value 0x66 elapsed
// seconds, a record whose type (+4, read whatever the state) is 5, 6 or 11 is swapped whole with a random
// BRICK cell's live record of another type (200 tries), else moved whole to a random BRICK cell with no live
// record (200 tries; this cell's state = 0, return -- no reveal). Then a HIDDEN record becomes VISIBLE with
// reveal_frame = frame_no. EAX: off the grid, the bounds leftover (x < 0: rand() / 30, or misc_noop's EAX
// when rand() % 30 == 0); else the record.
uint32_t power_reveal_(int32_t x, int32_t y) {
    const int32_t rv = rand_();
    uint32_t eax = (uint32_t)(rv / 30);
    if (rv % 30 == 0) eax = watcall(game::misc_noop_addr, eax, (uint32_t)(rv % 30), 30);
    if (off_grid_(x, y, eax, &eax)) return eax;
    power_rec* const rec = rec_at_(x, y);
    if (watcall(game::net1_get_mode_addr) == WORLD_NET_LOCAL) {
        const int32_t el = (int32_t)watcall(game::clock_get_elapsed_addr);
        if (el < (int32_t)watcall(game::value_get_addr, WORLD_VAL_DELAY_SECONDS)) {
            const uint32_t t = (uint32_t)rec->type;
            if (t == POWER_PUNCH || t == POWER_GRAB || t == POWER_DISEASE3) {
                bool swapped = false;
                for (int32_t i = 0; i < (int32_t)POWER_PLACE_TRIES; i++) {
                    const int32_t nx = rand_() % map_arena_w;
                    const int32_t ny = rand_() % map_arena_h;
                    if ((int32_t)watcall(game::map_cell_addr, (uint32_t)nx, (uint32_t)ny) != MAP_CELL_BRICK) continue;
                    if (watcall(game::power_at_addr, (uint32_t)nx, (uint32_t)ny) == 0) continue;
                    power_rec* const o = rec_at_(nx, ny);
                    if (o->type == POWER_PUNCH || o->type == POWER_GRAB || o->type == POWER_DISEASE3) continue;
                    power_rec tmp;
                    copy_rec_(&tmp, rec);
                    copy_rec_(rec, o);
                    copy_rec_(o, &tmp);
                    swapped = true;
                    break;
                }
                if (!swapped) {
                    for (int32_t i = 0; i < (int32_t)POWER_PLACE_TRIES; i++) {
                        const int32_t nx = rand_() % map_arena_w;
                        const int32_t ny = rand_() % map_arena_h;
                        if ((int32_t)watcall(game::map_cell_addr, (uint32_t)nx, (uint32_t)ny) != MAP_CELL_BRICK) continue;
                        if (watcall(game::power_at_addr, (uint32_t)nx, (uint32_t)ny) != 0) continue;
                        copy_rec_(rec_at_(nx, ny), rec);
                        rec->state = 0;
                        return u(rec);
                    }
                }
            }
        }
    }
    if (rec->state == POWER_STATE_HIDDEN) {
        rec->reveal_frame = world_frame_no;
        rec->state = POWER_STATE_VISIBLE;
    }
    return u(rec);
}

// ---- power_place 0x425383 ------------------------------------------------------------------------------------------
// Off the grid: nothing. Else state VISIBLE, anim = shown = 0, type; the taken flag (+8) is NOT cleared. Then
// net1_send_power_place(x, y, state, type) when net1_get_mode != 0. EAX: the bounds leftover; 0 (local); the
// send's.
uint32_t power_place_(int32_t x, int32_t y, int32_t type) {
    uint32_t eax;
    if (off_grid_(x, y, (uint32_t)x, &eax)) return eax;
    power_rec* const r = rec_at_(x, y);
    r->state = POWER_STATE_VISIBLE;
    r->anim = 0;
    r->shown = 0;
    r->type = type;
    const uint32_t m = watcall(game::net1_get_mode_addr);
    if (m == 0) return m;
    return watcall(game::net1_send_power_place_addr, (uint32_t)x, (uint32_t)y, (uint32_t)r->state, (uint32_t)r->type);
}

// ---- power_at 0x42542d ---------------------------------------------------------------------------------------------
// The record at x, y when its state != 0, else 0 (also off the grid).
uint32_t power_at_(int32_t x, int32_t y) {
    if (x < 0 || x >= map_arena_w || y < 0 || y >= map_arena_h) return 0;
    power_rec* const r = rec_at_(x, y);
    return r->state != 0 ? u(r) : 0;
}

// ---- power_mark_taken 0x4254b5 -------------------------------------------------------------------------------------
// power_net_notify != 0 -> net1_send_power_remove(rec x, rec y) (+0x1c/+0x20); taken = 1. EAX: the record.
uint32_t power_mark_taken_(power_rec* r, uint32_t ebx, uint32_t ecx) {
    if (power_net_notify != 0) watcall(game::net1_send_power_remove_addr, (uint32_t)r->x, (uint32_t)r->y, ebx, ecx);
    r->taken = 1;
    return u(r);
}

// ---- power_remove 0x4254f3 -----------------------------------------------------------------------------------------
// power_net_notify != 0 -> net1_send_power_remove(rec x, rec y); state = 0. EAX: the record.
uint32_t power_remove_(power_rec* r, uint32_t ebx, uint32_t ecx) {
    if (power_net_notify != 0) watcall(game::net1_send_power_remove_addr, (uint32_t)r->x, (uint32_t)r->y, ebx, ecx);
    r->state = 0;
    return u(r);
}

// ---- power_net_take 0x425530 ---------------------------------------------------------------------------------------
// Off the grid: nothing. Else notify = 0; power_mark_taken(record at x, y) (whatever its state); notify = 1.
// EAX: the bounds leftover, or power_mark_taken's (the record).
uint32_t power_net_take_(int32_t x, int32_t y, uint32_t ebx, uint32_t ecx) {
    uint32_t eax;
    if (off_grid_(x, y, (uint32_t)x, &eax)) return eax;
    power_rec* const r = rec_at_(x, y);
    power_net_notify = 0;
    eax = watcall(game::power_mark_taken_addr, u(r), u(r), ebx, ecx);
    power_net_notify = 1;
    return eax;
}

// ---- power_spawn_random 0x4255b2 -----------------------------------------------------------------------------------
// Type 13 (clog): nothing. Up to 100 outer passes, each with tries = 100: roll x = rand() % w, y = rand() % h;
// --tries <= 0 -> give up; cell not BLANK -> roll again (same pass); a bomb, a live power or a player on it ->
// next pass; else power_place(x, y, type). EAX: 13; rand() / h of the last roll (gave up); 99 (passes
// exhausted); power_place's.
uint32_t power_spawn_random_(int32_t type) {
    if (type == POWER_CLOG) return (uint32_t)type;
    for (int32_t i = 0; i < (int32_t)POWER_SPAWN_PASSES; i++) {
        int32_t tries = 100;
        for (;;) {
            const int32_t x = rand_() % map_arena_w;
            const int32_t r2 = rand_();
            const int32_t y = r2 % map_arena_h;
            if (--tries <= 0) return (uint32_t)(r2 / map_arena_h);
            if (watcall(game::map_cell_addr, (uint32_t)x, (uint32_t)y) != 0) continue;
            if (watcall(game::bomb_at_addr, (uint32_t)x, (uint32_t)y) != 0) break;
            if (watcall(game::power_at_addr, (uint32_t)x, (uint32_t)y) != 0) break;
            if (watcall(game::you_player_at_cell_addr, (uint32_t)x, (uint32_t)y) != 0) break;
            return watcall(game::power_place_addr, (uint32_t)x, (uint32_t)y, (uint32_t)type);
        }
    }
    return (uint32_t)(POWER_SPAWN_PASSES - 1);
}

// ---- power_net_set 0x42568a ----------------------------------------------------------------------------------------
// Off the grid: nothing. Else state, type written (nothing else). EAX: the bounds leftover, or the type.
uint32_t power_net_set_(int32_t x, int32_t y, int32_t state, int32_t type) {
    uint32_t eax;
    if (off_grid_(x, y, (uint32_t)x, &eax)) return eax;
    power_rec* const r = rec_at_(x, y);
    r->state = state;
    r->type = type;
    return (uint32_t)type;
}

// ---- power_move_hidden 0x425704 ------------------------------------------------------------------------------------
// Off the grid: nothing (no redraw either). A live record (state != 0) is copied whole to a random BRICK cell
// with no live record (200 tries) and memset 0; on failure it stays. Then map_set_cell_redraw(x, y, value).
// EAX: the bounds leftover, or map_set_cell_redraw's.
uint32_t power_move_hidden_(int32_t x, int32_t y, uint32_t value, uint32_t ecx) {
    uint32_t eax;
    if (off_grid_(x, y, (uint32_t)x, &eax)) return eax;
    power_rec* const src = rec_at_(x, y);
    if (src->state != 0) {
        for (int32_t i = 0; i < (int32_t)POWER_PLACE_TRIES; i++) {
            const int32_t nx = rand_() % map_arena_w;
            const int32_t ny = rand_() % map_arena_h;
            if ((int32_t)watcall(game::map_cell_addr, (uint32_t)nx, (uint32_t)ny) != MAP_CELL_BRICK) continue;
            if (watcall(game::power_at_addr, (uint32_t)nx, (uint32_t)ny) != 0) continue;
            copy_rec_(rec_at_(nx, ny), src);
            ecx = 0;   // rep movsd leaves ECX 0 (memset and map_set_cell_redraw save it; not read)
            watcall(game::memset_addr, u(src), 0, WORLD_REC_SIZE, ecx);
            break;
        }
    }
    return watcall(game::map_set_cell_redraw_addr, (uint32_t)x, (uint32_t)y, value, ecx);
}

// ---- power_scatter_cross 0x42583b ----------------------------------------------------------------------------------
// power_move_hidden(x, y, v), then (x, y-1), (x+1, y), (x, y+1), (x-1, y) each only when map_cell there != SOLID.
// EAX: 1 when the last cell is SOLID, else the last power_move_hidden's.
uint32_t power_scatter_cross_(int32_t x, int32_t y, uint32_t v, uint32_t ecx) {
    watcall(game::power_move_hidden_addr, (uint32_t)x, (uint32_t)y, v, ecx);
    static const int32_t dx[4] = {0, 1, 0, -1}, dy[4] = {-1, 0, 1, 0};
    uint32_t eax = 0;
    for (int k = 0; k < 4; k++) {
        const uint32_t cx = (uint32_t)(x + dx[k]), cy = (uint32_t)(y + dy[k]);
        eax = watcall(game::map_cell_addr, cx, cy, v, ecx);
        if (eax == MAP_CELL_SOLID) continue;
        eax = watcall(game::power_move_hidden_addr, cx, cy, v, ecx);
    }
    return eax;
}

// ---- power_distribute 0x4258e5 -------------------------------------------------------------------------------------
// power_clear. A network client (mode 1): every record's state = -1 (linear, w*h), progress bar titled with
// message 0x131; each round: a key (ESC: game_state = 2, stop), net1_service, misc_delay(100), count the -1
// records -- for the first one, rand() % 2 != 0 -> net1_send_power_request(x, y) + net1_service --, bar at
// 100 - count * 100 / (w*h); until none. Then the bar to 100 (EAX: misc_progress's).
// Otherwise, types 0..12: count = value_get(0x190 + type) (type 12 in a network game: 0); negative -> |count|
// (abs) rolls, each placed only when rand() % 10 == 0; each placement up to 200 x (rand % w, rand % h) for a
// BRICK cell with no live record: memset, state HIDDEN, shown = anim = 0, type. EAX: 12 (the type counter's
// last value).
uint32_t power_distribute_() {
    watcall(game::power_clear_addr);
    if (watcall(game::net1_get_mode_addr) == WORLD_NET_CLIENT) {
        int32_t idx = 0;
        for (int32_t y = 0; y < map_arena_h; y++)
            for (int32_t x = 0; x < map_arena_w; x++) power_grid[idx++].state = POWER_STATE_PENDING;
        watcall(game::misc_progress_title_addr, watcall(game::misc_get_message_addr, POWER_PROGRESS_MSG));
        for (;;) {
            if ((int32_t)watcall(game::menu_get_key_addr) == 0x1b) {
                world_game_state = 2;
                break;
            }
            watcall(game::net1_service_addr);
            watcall(game::misc_delay_addr, 100);
            int32_t count = 0;
            idx = 0;
            for (int32_t y = 0; y < map_arena_h; y++) {
                for (int32_t x = 0; x < map_arena_w; x++) {
                    if (power_grid[idx++].state != POWER_STATE_PENDING) continue;
                    if (count == 0 && rand_() % 2 != 0) {
                        watcall(game::net1_send_power_request_addr, (uint32_t)x, (uint32_t)y);
                        watcall(game::net1_service_addr);
                    }
                    count++;
                }
            }
            const int32_t cells = (int32_t)((uint32_t)map_arena_w * (uint32_t)map_arena_h);
            const int32_t pct = (int32_t)((uint32_t)count * 100u) / cells;
            watcall(game::misc_progress_addr, (uint32_t)(100 - pct));
            if (count == 0) break;
        }
        return watcall(game::misc_progress_addr, 100);
    }
    int32_t type = 0;
    for (; type < (int32_t)POWER_TYPES_DISTRIBUTED; type++) {
        int32_t count = (int32_t)watcall(game::value_get_addr, WORLD_VAL_POWER_COUNT + (uint32_t)type);
        if (watcall(game::net1_get_mode_addr) != 0 && type == POWER_RANDOM) count = 0;
        int32_t sure = 1;
        if (count < 0) {
            sure = 0;
            count = (int32_t)watcall(game::abs_addr, (uint32_t)count);
        }
        for (int32_t i = 0; i < count; i++) {
            if (sure == 0 && rand_() % 10 != 0) continue;
            for (int32_t t = 0; t < (int32_t)POWER_PLACE_TRIES; t++) {
                const int32_t x = rand_() % map_arena_w;
                const int32_t y = rand_() % map_arena_h;
                if ((int32_t)watcall(game::map_cell_addr, (uint32_t)x, (uint32_t)y) != MAP_CELL_BRICK) continue;
                if (watcall(game::power_at_addr, (uint32_t)x, (uint32_t)y) != 0) continue;
                power_rec* const r = rec_at_(x, y);
                watcall(game::memset_addr, u(r), 0, WORLD_REC_SIZE);
                r->state = POWER_STATE_HIDDEN;
                r->shown = 0;
                r->anim = 0;
                r->type = type;
                break;
            }
        }
    }
    return (uint32_t)(type - 1);
}

// ---- power_drop 0x425bed -------------------------------------------------------------------------------------------
// power_spawn_random(type) (the first argument is unused). EAX: its.
uint32_t power_drop_(uint32_t type, uint32_t ebx, uint32_t ecx) {
    return watcall(game::power_spawn_random_addr, type, type, ebx, ecx);
}

// ---- power_is_exclusive 0x425c10 -----------------------------------------------------------------------------------
// 1 for punch, grab, spooge, trigger, jelly (5, 6, 7, 9, 10); else 0.
uint32_t power_is_exclusive_(int32_t t) {
    return (t == 5 || t == 6 || t == 7 || t == 9 || t == 10) ? 1 : 0;
}

// ---- power_draw_icon 0x425c7f --------------------------------------------------------------------------------------
// "power %s" (name table indexed unchecked) state 0 queued at x, y. EAX: graf_queue_frame's.
uint32_t power_draw_icon_(int32_t x, int32_t y, int32_t type, uint32_t ecx) {
    const uint32_t seq = power_seq_(type);
    const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, seq, 0);
    return watcall(game::graf_queue_frame_addr, (uint32_t)x, (uint32_t)y, frame, ecx);
}

// ---- power_type_name 0x425cdf --------------------------------------------------------------------------------------
// 0..14 -> power_type_names[type], else "unknown?" (0x45a398).
uint32_t power_type_name_(int32_t t) {
    if (t < 0 || t >= 15) return 0x45a398;
    return u(power_type_names[t]);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(free) { return power_free_(a.eax, a.ecx); }
ADAPTER(init) { return power_init_(a.ecx); }
ADAPTER(clear) { return power_clear_(a.ecx); }
ADAPTER(update_draw) { (void)a; return power_update_draw_(); }
ADAPTER(reveal) { return power_reveal_((int32_t)a.eax, (int32_t)a.edx); }
ADAPTER(place) { return power_place_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx); }
ADAPTER(at) { return power_at_((int32_t)a.eax, (int32_t)a.edx); }
ADAPTER(mark_taken) { return power_mark_taken_((power_rec*)a.eax, a.ebx, a.ecx); }
ADAPTER(remove) { return power_remove_((power_rec*)a.eax, a.ebx, a.ecx); }
ADAPTER(net_take) { return power_net_take_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(spawn_random) { return power_spawn_random_((int32_t)a.eax); }
ADAPTER(net_set) { return power_net_set_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx); }
ADAPTER(move_hidden) { return power_move_hidden_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(scatter_cross) { return power_scatter_cross_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(distribute) { (void)a; return power_distribute_(); }
ADAPTER(drop) { return power_drop_(a.edx, a.ebx, a.ecx); }
ADAPTER(is_exclusive) { return power_is_exclusive_((int32_t)a.eax); }
ADAPTER(draw_icon) { return power_draw_icon_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx); }
ADAPTER(type_name) { return power_type_name_((int32_t)a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

PORT_FN(power_free, free_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(power_init, init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(power_clear, clear_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(power_update_draw, update_draw_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(power_reveal, reveal_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(power_place, place_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(power_at, at_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(power_mark_taken, mark_taken_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(power_remove, remove_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(power_net_take, net_take_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(power_spawn_random, spawn_random_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(power_net_set, net_set_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(power_move_hidden, move_hidden_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(power_scatter_cross, scatter_cross_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(power_distribute, distribute_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(power_drop, drop_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(power_is_exclusive, is_exclusive_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(power_draw_icon, draw_icon_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(power_type_name, type_name_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
