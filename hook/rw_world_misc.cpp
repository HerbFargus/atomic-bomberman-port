// bmport -- rewrites from flame.c (the per-cell flame records), the round clock, the gold-man sparkles
// (effect_anim_update, you.c) and the level extras' per-frame update (extra_update_draw, extra.c). See
// world_lib.h for the records, the globals and the per-frame order.
//
// Every call to another game function goes through its original address; registers the original leaves
// untouched on the way into a callee are passed through where the callee could read them, and EAX at each
// return is what the original leaves there.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "world_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t sub_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }

uint32_t sprintf_(int n, const uint32_t* args) { return cdecl_call(game::sprintf_addr, n, args); }
uint32_t debug_print_(int n, const uint32_t* args) { return cdecl_call(game::gnw_debug_print_addr, n, args); }
uint32_t value_get_(uint32_t n) { return watcall(game::value_get_addr, n); }
uint32_t find_seq_(uint32_t name) { return watcall(game::ani_find_sequence_addr, name); }
// a table entry (dword) of the static data: base + index * 4, index unchecked
uint32_t table_(uint32_t base, int32_t i) { return G(uint32_t, base + ((uint32_t)i << 2)); }

// the record at column x, row y: grid + x * 0x98 + (y * arena_w) * 0x98 (32-bit wrapping, as the original)
flame_rec* flame_rec_at_(int32_t x, int32_t y) {
    return (flame_rec*)(u(flame_grid) + (uint32_t)mul_(x, 0x98) + (uint32_t)mul_(mul_(y, map_arena_w), 0x98));
}
bool on_grid_(int32_t x, int32_t y) { return x >= 0 && x < map_arena_w && y >= 0 && y < map_arena_h; }

const uint32_t k_fmt_flame_brick = 0x45a421;   // "flame %s %u"
const uint32_t k_fmt_flame_green = 0x45a42d;   // "flame %s green"
const uint32_t k_flame_names = 0x45bea0;
const uint32_t k_str_infinity = 0x458e1c;      // "infinity"
const uint32_t k_str_numeric = 0x458e25;       // "numeric font"
const uint32_t k_str_goldman = 0x45a252;       // "goldman"
const uint32_t k_fmt_arrow = 0x4585e6;         // "extra arrow %s"
const uint32_t k_fmt_knock = 0x4585f5;         // "knocking out %u,%u\n"
const uint32_t k_fmt_warp = 0x458609;          // "extra warp %u"
const uint32_t k_fmt_conveyor = 0x458617;      // "extra conveyor %s"
const uint32_t k_str_trampoline = 0x458629;    // "extra trampoline"
const uint32_t k_fmt_unhandled = 0x45863a;     // "Unhandled extra type: %u\n"
const uint32_t k_dir_dx = 0x45becc;
const uint32_t k_dir_dy = 0x45bedc;

// ---- flame.c ----------------------------------------------------------------------------------------------------

// flame_free 0x426c4c (the exit handler): mem_free(flame_grid, "flame.c", 0x23), pointer zeroed. No grid: nothing,
// EAX the caller's; else mem_free's EAX.
uint32_t flame_free_(uint32_t eax_in, uint32_t ecx) {
    if (!flame_grid) return eax_in;
    const uint32_t r = watcall(game::mem_free_addr, u(flame_grid), FLAME_FILE_TAG, 0x23, ecx);
    flame_grid = 0;
    return r;
}

// flame_clear 0x426cdb: memset(flame_grid, 0, flame_grid_cells * 0x98); memset's EAX.
uint32_t flame_clear_(uint32_t ecx) {
    return watcall(game::memset_addr, u(flame_grid), 0, (uint32_t)mul_(flame_grid_cells, 0x98), ecx);
}

// flame_init 0x426c88: flame_grid_cells = arena_w * arena_h; flame_grid = mem_malloc(cells * 0x98, "flame.c",
// 0x2d) (not checked); misc_register_deinit(flame_free); flame_clear. EAX: flame_clear's.
uint32_t flame_init_(uint32_t ecx) {
    flame_grid_cells = mul_(map_arena_w, map_arena_h);
    flame_grid = (flame_rec*)watcall(game::mem_malloc_addr, (uint32_t)mul_(flame_grid_cells, 0x98), FLAME_FILE_TAG,
                                     0x2d, ecx);
    const uint32_t r = watcall(game::misc_register_deinit_addr, game::flame_free_addr, FLAME_FILE_TAG, 0x2d, ecx);
    return watcall(game::flame_clear_addr, r, FLAME_FILE_TAG, 0x2d, ecx);
}

// flame_update_draw 0x426d06 (per frame): every record (row by row) gets x/y stamped; a live one ages by frame_ms.
//  brick (type 9): "flame %s %u" (name, current_field); past value 0x14 nominal frames: cell still BRICK -> BLANK
//    (redraw), state -1 (drawn once more, then 0). Drawn at the cell anchor, anim clamped to count - 1.
//  others: bombs_influence_set(x, y, 1000) every frame; "flame %s green"; past value 0x0a frames: state 0 (not
//    drawn). Drawn at anchor + the state's offsets - cell_h / 2.
//  The anim timer then runs for every record that was live at the start (also the one that just died).
// Age read sign-extended, compared unsigned. EAX: the final row counter (max(arena_h, 0)).
uint32_t flame_update_draw_() {
    flame_rec* f = flame_grid;
    int32_t y = 0;
    for (; y < map_arena_h; y++) {
        for (int32_t x = 0; x < map_arena_w; x++, f++) {
            f->x = x;
            f->y = y;
            if (f->state == 0) continue;
            f->age = (int16_t)(f->age + (int16_t)world_frame_ms);
            char buf[0x68];
            int32_t with_offsets, half;
            if (f->type == FLAME_BRICK) {
                with_offsets = 0;
                half = map_cell_h / 2;   // dead: only the offset path reads it
                const uint32_t args[4] = {u(buf), k_fmt_flame_brick, table_(k_flame_names, f->type), world_current_field};
                sprintf_(4, args);
                const int32_t lim = mul_(world_ms_per_frame, (int32_t)value_get_(WORLD_VAL_BRICK_FRAMES));
                if ((uint32_t)(int32_t)f->age > (uint32_t)lim) {
                    if ((int32_t)watcall(game::map_cell_addr, (uint32_t)x, (uint32_t)y) == MAP_CELL_BRICK)
                        watcall(game::map_set_cell_redraw_addr, (uint32_t)x, (uint32_t)y, 0);
                    f->state = FLAME_STATE_LAST;
                }
            } else {
                watcall(game::bombs_influence_set_addr, (uint32_t)x, (uint32_t)y, FLAME_INFLUENCE);
                with_offsets = 1;
                half = 0;
                const uint32_t args[3] = {u(buf), k_fmt_flame_green, table_(k_flame_names, f->type)};
                sprintf_(3, args);
                const int32_t lim = mul_(world_ms_per_frame, (int32_t)value_get_(WORLD_VAL_FLAME_FRAMES));
                if ((uint32_t)(int32_t)f->age > (uint32_t)lim) f->state = FLAME_STATE_FREE;
            }
            if (f->state != 0) {
                const uint32_t seq = find_seq_(u(buf));
                if (f->type == FLAME_BRICK) {
                    if ((int32_t)f->anim >= (int32_t)watcall(game::ani_sequence_state_count_addr, seq, f->anim))
                        f->anim = (uint16_t)(watcall(game::ani_sequence_state_count_addr, seq, f->anim) - 1);
                }
                const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, seq, f->anim);
                if (with_offsets) {
                    int32_t ox = 0, oy = 0;   // written by ani_seqno_stateno_get_offsets
                    watcall(game::ani_seqno_stateno_get_offsets_addr, seq, f->anim, u(&ox), u(&oy));
                    const int32_t row = (int32_t)watcall(game::map_row_to_px_addr, (uint32_t)y, f->anim, frame, f->color);
                    const int32_t py = (int32_t)((uint32_t)oy + (uint32_t)row - (uint32_t)(map_cell_h / 2) + (uint32_t)half);
                    const int32_t px = (int32_t)(watcall(game::map_col_to_px_addr, (uint32_t)x, (uint32_t)py, frame,
                                                         f->color) + (uint32_t)ox);
                    watcall(game::graf_queue_frame_player_addr, (uint32_t)px, (uint32_t)py, frame, f->color);
                } else {
                    const uint32_t row = watcall(game::map_row_to_px_addr, (uint32_t)y, f->anim, frame, f->color);
                    const uint32_t col = watcall(game::map_col_to_px_addr, (uint32_t)x, row, frame, f->color);
                    watcall(game::graf_queue_frame_player_addr, col, row, frame, f->color);
                }
                if (f->state == FLAME_STATE_LAST) f->state = FLAME_STATE_FREE;
            }
            f->anim_timer = (int16_t)(f->anim_timer + (int16_t)world_frame_ms);
            while (f->anim_timer > 0) {   // forever when ms_per_nominal_frame is 0
                f->anim++;
                f->anim_timer = (int16_t)(f->anim_timer - (int16_t)world_ms_per_frame);
            }
        }
    }
    return (uint32_t)y;
}

// flame_add 0x426fcc (x, y, type, colour, owner on the stack; ret 4): off the grid nothing; else
// bombs_influence_set(x, y, 1000), memset the record, state 1, age/anim 0, type, colour byte, owner word.
// EAX: off the grid x (x < 0, x >= w, y < 0) or y (y >= h); else the owner dword.
uint32_t flame_add_(int32_t x, int32_t y, int32_t type, uint32_t color, uint32_t owner) {
    if (x < 0 || x >= map_arena_w || y < 0) return (uint32_t)x;
    if (y >= map_arena_h) return (uint32_t)y;
    flame_rec* const f = flame_rec_at_(x, y);
    watcall(game::bombs_influence_set_addr, (uint32_t)x, (uint32_t)y, FLAME_INFLUENCE, color);
    watcall(game::memset_addr, u(f), 0, WORLD_REC_SIZE, color);
    f->state = FLAME_STATE_LIVE;
    f->age = 0;
    f->anim = 0;
    f->type = type;
    f->color = (uint8_t)color;
    f->owner = (int16_t)owner;
    return owner;
}

// flame_at 0x42708d: the record at (x, y) when its state != 0, else 0 (also off the grid)
uint32_t flame_at_(int32_t x, int32_t y) {
    if (!on_grid_(x, y)) return 0;
    flame_rec* const f = flame_rec_at_(x, y);
    return f->state != 0 ? u(f) : 0;
}

// flame_remove 0x427115: rec->state = 0; EAX: rec
uint32_t flame_remove_(uint32_t rec) {
    *(int32_t*)rec = 0;
    return rec;
}

// ---- the clock ----------------------------------------------------------------------------------------------------

// clock_set_limit 0x410494: limit_s = s, limit_ms = s * 1000; EAX: limit_ms
uint32_t clock_set_limit_(int32_t s) {
    clock_limit_s = s;
    clock_limit_ms = mul_(s, 1000);
    return (uint32_t)clock_limit_ms;
}

// clock_init 0x410465: running = 0; clock_set_limit(value 0x64 + 1); its EAX
uint32_t clock_init_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    clock_running = 0;
    const uint32_t v = watcall(game::value_get_addr, WORLD_VAL_ROUND_SECONDS, edx, ebx, ecx);
    return watcall(game::clock_set_limit_addr, v + 1, edx, ebx, ecx);
}

// clock_stop 0x410522: running = 0; EAX the caller's
uint32_t clock_stop_(uint32_t eax_in) {
    if (clock_running != 0) clock_running = 0;
    return eax_in;
}

// clock_reset 0x4104c2 (EAX ignored): clock_stop; elapsed_ms = 0; net_remaining = limit_s; EAX: limit_s
uint32_t clock_reset_(uint32_t eax_in, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    watcall(game::clock_stop_addr, eax_in, edx, ebx, ecx);
    clock_elapsed_ms = 0;
    clock_net_remaining_s = clock_limit_s;
    return (uint32_t)clock_limit_s;
}

// clock_start 0x4104f0 (EAX ignored): not running -> running = 1, last_time = gnw_get_time (its EAX); else EAX the
// caller's
uint32_t clock_start_(uint32_t eax_in, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (clock_running != 0) return eax_in;
    clock_running = 1;
    clock_last_time = watcall(game::gnw_get_time_addr, eax_in, edx, ebx, ecx);
    return clock_last_time;
}

// clock_set_remaining 0x41054a: net_remaining = s unless no limit; EAX: s
uint32_t clock_set_remaining_(int32_t s) {
    if (clock_limit_s != CLOCK_NO_LIMIT) clock_net_remaining_s = s;
    return (uint32_t)s;
}

// clock_get_remaining 0x410578: 1001 when no limit, else remaining_s
uint32_t clock_get_remaining_() {
    return (uint32_t)(clock_limit_s == CLOCK_NO_LIMIT ? clock_limit_s : clock_remaining_s);
}

// clock_get_elapsed 0x4105b0: elapsed_s
uint32_t clock_get_elapsed_() { return (uint32_t)clock_elapsed_s; }

// clock_update_draw 0x4105d2 (per frame; EAX ignored).
//  client: remaining = net_remaining (unclamped: it is also what is drawn); elapsed_s = max(limit - it, 0).
//  else: running -> elapsed_ms += now - last_time, last_time = now; remaining = max((limit_ms - elapsed_ms) / 1000,
//    0); elapsed_s = max(limit - remaining, 0); host: remaining != net_remaining -> net_remaining = it,
//    net1_send_clock(it).
//  no limit: "infinity" state 0 at (value 0x6e, 0x6f); remaining_s = limit_s (EAX: limit_s).
//  else (a dead colour read of graf_rgb555_to_index[0x7fff / 0x5000] skipped -- no effect): sprintf(message 0x119,
//    minutes, seconds); each char - '0' in 0..10 drawn from "numeric font", x += frame width + value 0x70; other
//    chars skipped. EAX then a stack address: PORT_VOID.
uint32_t clock_update_draw_() {
    int32_t rem;
    if ((int32_t)watcall(game::net1_get_mode_addr) == WORLD_NET_CLIENT) {
        clock_remaining_s = clock_net_remaining_s;
        rem = clock_remaining_s;
        const int32_t d = sub_(clock_limit_s, clock_net_remaining_s);
        clock_elapsed_s = d < 0 ? 0 : d;
    } else {
        if (clock_running != 0) {
            const uint32_t now = watcall(game::gnw_get_time_addr);
            const uint32_t delta = now - clock_last_time;
            clock_last_time = now;
            clock_elapsed_ms = (int32_t)((uint32_t)clock_elapsed_ms + delta);
        }
        const int32_t num = sub_(clock_limit_ms, clock_elapsed_ms);
        rem = num / 1000;
        const int32_t num_rem = num % 1000;   // EDX after the idiv
        if (rem < 0) rem = 0;
        clock_remaining_s = rem;
        const int32_t d = sub_(clock_limit_s, rem);
        clock_elapsed_s = d < 0 ? 0 : d;
        if ((int32_t)watcall(game::net1_get_mode_addr) == WORLD_NET_HOST && clock_remaining_s != clock_net_remaining_s) {
            clock_net_remaining_s = clock_remaining_s;
            watcall(game::net1_send_clock_addr, (uint32_t)clock_net_remaining_s, (uint32_t)num_rem, 1000);
        }
    }
    if (clock_limit_s == CLOCK_NO_LIMIT) {
        const uint32_t x = value_get_(WORLD_VAL_CLOCK_X);
        const uint32_t y = value_get_(WORLD_VAL_CLOCK_Y);
        const uint32_t seq = find_seq_(k_str_infinity);
        const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, seq, 0);
        watcall(game::graf_queue_frame_addr, x, y, frame);
        clock_remaining_s = clock_limit_s;
        return (uint32_t)clock_limit_s;
    }
    const int32_t minutes = rem / 60;
    const int32_t seconds = sub_(rem, mul_(minutes, 60));
    char buf[0x64];
    const uint32_t fmt = watcall(game::misc_get_message_addr, CLOCK_TEXT_MSG);
    const uint32_t args[4] = {u(buf), fmt, (uint32_t)minutes, (uint32_t)seconds};
    sprintf_(4, args);
    const uint8_t* p = (const uint8_t*)buf;
    int32_t x = (int32_t)value_get_(WORLD_VAL_CLOCK_X);
    const uint32_t y = value_get_(WORLD_VAL_CLOCK_Y);
    const uint32_t seq = find_seq_(k_str_numeric);
    for (; *p; p++) {
        const int32_t digit = (int32_t)*p - '0';
        if (digit < 0 || digit > 10) continue;
        const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, seq, (uint32_t)digit);
        watcall(game::graf_queue_frame_addr, (uint32_t)x, y, frame);
        int32_t w = 0;   // uninitialised in the original if ani_frame_info does not write it
        const uint32_t sargs[1] = {0};
        watcall_stack(game::ani_frame_info_addr, 1, sargs, frame, u(&w), 0, 0);
        x = (int32_t)((uint32_t)x + value_get_(WORLD_VAL_CLOCK_GAP) + (uint32_t)w);
    }
    return u(p);
}

// clock_expired 0x41087d (EAX ignored): no limit -> 0; client with net_remaining <= 0 -> 1; remaining <= 0 -> 1;
// else 0
uint32_t clock_expired_() {
    if (clock_limit_s == CLOCK_NO_LIMIT) return 0;
    if ((int32_t)watcall(game::net1_get_mode_addr) == WORLD_NET_CLIENT && clock_net_remaining_s <= 0) return 1;
    return clock_remaining_s <= 0 ? 1 : 0;
}

// ---- effect_anim_update 0x420e39 (you.c) ------------------------------------------------------------------------
// The "goldman" sequence looked up while the cached state count is 0. Each active sparkle queues its frame (PLAYER
// request, player 0); when frame_no moved on since the last call its state advances, and past the count the
// sparkle dies (after showing state == count). effect_last_frame = frame_no; EAX: frame_no.
uint32_t effect_anim_update_() {
    if (effect_goldman_states == 0) {
        effect_goldman_seq = (int32_t)find_seq_(k_str_goldman);
        effect_goldman_states = (int32_t)watcall(game::ani_sequence_state_count_addr, (uint32_t)effect_goldman_seq);
    }
    world_sparkle* s = effect_sparkles;
    for (int32_t i = 0; i < (int32_t)SPARKLE_COUNT; i++, s++) {
        if (s->active == 0) continue;
        const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, (uint32_t)effect_goldman_seq, (uint32_t)s->state);
        watcall(game::graf_queue_frame_player_addr, (uint32_t)s->x, (uint32_t)s->y, frame, 0);
        if (effect_last_frame != world_frame_no) {
            s->state++;
            if (s->state > effect_goldman_states) s->active = 0;
        }
    }
    effect_last_frame = world_frame_no;
    return (uint32_t)world_frame_no;
}

// ---- extra_update_draw 0x4056ca (extra.c) -----------------------------------------------------------------------
// queue frame of `seq` state `state` at cell (x, y): row px first, then col px (ECX: the row px when given)
void extra_draw_(uint32_t seq, uint32_t state, const world_extra* e, bool ecx_row) {
    const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, seq, state);
    const uint32_t row = watcall(game::map_row_to_px_addr, (uint32_t)e->y, state, frame);
    const uint32_t col = watcall(game::map_col_to_px_addr, (uint32_t)e->x, row, frame, ecx_row ? row : 0);
    watcall(game::graf_queue_frame_addr, col, row, frame, ecx_row ? row : 0);
}

// All 100 records; any non-zero `active` is processed, by type (unsigned > 3: "Unhandled extra type").
//  arrow: on a BLANK cell ++anim, "extra arrow %s" (misc_dir_name(dir)), drawn at anim.
//  warp: warp_state 0 -> 1, and (not a client) its own cell -> BLANK (redraw + net1_send_map_set), then rand() % 4
//    until the neighbour is on the grid (forever on a 1 x 1 grid): debug print, BLANK + send. warp_type != 0:
//    ++anim, "extra warp %u" drawn whatever the cell.
//  conveyor: ++anim always; on a BLANK cell "extra conveyor %s" drawn at anim / 3.
//  trampoline: on a BLANK cell "extra trampoline"; anim != 0 -> ++anim, > state count -> 0; drawn at anim.
// EAX: the last record (extras + 99): the loop step loads the pointer before advancing it.
uint32_t extra_update_draw_() {
    world_extra* e = world_extras;
    int32_t i = 0;
    for (; i < (int32_t)EXTRA_COUNT; i++, e++) {
        if (e->active == 0) continue;
        char buf[0x64];
        switch ((uint32_t)e->type) {
        case EXTRA_ARROW:
            if (watcall(game::map_cell_addr, (uint32_t)e->x, (uint32_t)e->y) == 0) {
                e->anim++;
                const uint32_t name = watcall(game::misc_dir_name_addr, (uint32_t)(int32_t)e->dir);
                const uint32_t args[3] = {u(buf), k_fmt_arrow, name};
                sprintf_(3, args);
                extra_draw_(find_seq_(u(buf)), e->anim, e, false);
            }
            break;
        case EXTRA_WARP:
            if (e->warp_state == 0) {
                e->warp_state = 1;
                if ((int32_t)watcall(game::net1_get_mode_addr) != WORLD_NET_CLIENT) {
                    watcall(game::map_set_cell_redraw_addr, (uint32_t)e->x, (uint32_t)e->y, 0);
                    watcall(game::net1_send_map_set_addr, (uint32_t)e->x, (uint32_t)e->y, 0);
                    int32_t nx, ny;
                    for (;;) {
                        const int32_t k = (int32_t)watcall(game::rand_addr) % 4;
                        nx = (int32_t)((uint32_t)e->x + table_(k_dir_dx, k));
                        ny = (int32_t)((uint32_t)e->y + table_(k_dir_dy, k));
                        if (nx >= 0 && nx < map_arena_w && ny >= 0 && ny < map_arena_h) break;
                    }
                    const uint32_t args[3] = {k_fmt_knock, (uint32_t)nx, (uint32_t)ny};
                    debug_print_(3, args);
                    watcall(game::map_set_cell_redraw_addr, (uint32_t)nx, (uint32_t)ny, 0);
                    watcall(game::net1_send_map_set_addr, (uint32_t)nx, (uint32_t)ny, 0);
                }
            }
            if (e->warp_type != 0) {
                e->anim++;
                const uint32_t args[3] = {u(buf), k_fmt_warp, (uint32_t)e->warp_type};
                sprintf_(3, args);
                extra_draw_(find_seq_(u(buf)), e->anim, e, false);
            }
            break;
        case EXTRA_CONVEYOR:
            e->anim++;
            if (watcall(game::map_cell_addr, (uint32_t)e->x, (uint32_t)e->y) == 0) {
                const uint32_t name = watcall(game::misc_dir_name_addr, (uint32_t)(int32_t)e->dir);
                const uint32_t args[3] = {u(buf), k_fmt_conveyor, name};
                sprintf_(3, args);
                extra_draw_(find_seq_(u(buf)), (uint32_t)e->anim / 3, e, true);
            }
            break;
        case EXTRA_TRAMPOLINE:
            if (watcall(game::map_cell_addr, (uint32_t)e->x, (uint32_t)e->y) == 0) {
                const uint32_t args[2] = {u(buf), k_str_trampoline};
                sprintf_(2, args);
                const uint32_t seq = find_seq_(u(buf));
                if (e->anim != 0) {
                    e->anim++;
                    if ((int32_t)e->anim > (int32_t)watcall(game::ani_sequence_state_count_addr, seq, e->anim))
                        e->anim = 0;
                }
                extra_draw_(seq, e->anim, e, false);
            }
            break;
        default: {
            const uint32_t args[2] = {k_fmt_unhandled, (uint32_t)e->type};
            debug_print_(2, args);
            break;
        }
        }
    }
    (void)i;
    return u(world_extras + (EXTRA_COUNT - 1));    // (the loop step loads the record before advancing past it)
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(flame_free) { return flame_free_(a.eax, a.ecx); }
ADAPTER(flame_init) { return flame_init_(a.ecx); }
ADAPTER(flame_clear) { return flame_clear_(a.ecx); }
ADAPTER(flame_update_draw) { (void)a; return flame_update_draw_(); }
ADAPTER(flame_add) { return flame_add_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx, a.stack[0]); }
ADAPTER(flame_at) { return flame_at_((int32_t)a.eax, (int32_t)a.edx); }
ADAPTER(flame_remove) { return flame_remove_(a.eax); }
ADAPTER(clock_init) { return clock_init_(a.edx, a.ebx, a.ecx); }
ADAPTER(clock_set_limit) { return clock_set_limit_((int32_t)a.eax); }
ADAPTER(clock_reset) { return clock_reset_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(clock_start) { return clock_start_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(clock_stop) { return clock_stop_(a.eax); }
ADAPTER(clock_set_remaining) { return clock_set_remaining_((int32_t)a.eax); }
ADAPTER(clock_get_remaining) { (void)a; return clock_get_remaining_(); }
ADAPTER(clock_get_elapsed) { (void)a; return clock_get_elapsed_(); }
ADAPTER(clock_update_draw) { (void)a; return clock_update_draw_(); }
ADAPTER(clock_expired) { (void)a; return clock_expired_(); }
ADAPTER(effect_anim_update) { (void)a; return effect_anim_update_(); }
ADAPTER(extra_update_draw) { (void)a; return extra_update_draw_(); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_rec(const WatcomArgs& a, PortRegion* r, int max) {   // flame_remove's record (its state dword)
    if (max < 1) return 0;
    r[0] = {(void*)a.eax, 4};
    return 1;
}

// flame_init registers an exit handler; clock_update_draw sends the clock on a host (net1_send_clock);
// extra_update_draw sends map cells (net1_send_map_set) and prints to the debug log (gnw_debug_print): not shadowed.
PORT_FN(flame_free, flame_free_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(flame_init, flame_init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(flame_clear, flame_clear_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(flame_update_draw, flame_update_draw_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(flame_add, flame_add_in, 4, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(flame_at, flame_at_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(flame_remove, flame_remove_in, 0, fp_rec, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(clock_init, clock_init_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(clock_set_limit, clock_set_limit_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(clock_reset, clock_reset_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(clock_start, clock_start_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(clock_stop, clock_stop_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(clock_set_remaining, clock_set_remaining_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(clock_get_remaining, clock_get_remaining_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(clock_get_elapsed, clock_get_elapsed_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(clock_update_draw, clock_update_draw_in, 0, fp_heap, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(clock_expired, clock_expired_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(effect_anim_update, effect_anim_update_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(extra_update_draw, extra_update_draw_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
