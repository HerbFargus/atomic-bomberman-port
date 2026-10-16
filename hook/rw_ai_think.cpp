// bmport -- rewrites from aliens.c and ai.c (see ai_lib.h): the campaign aliens (rovers and ghosts: the
// record list, spawning, the per-frame walk / flame / kill / draw), and the AI driver ai_think with its small
// helpers (cell tests, ai_avoid_flame, the wall-clock direction shuffle) and the simple behaviours (wander,
// and the uncalled random_step / patrol).
//
// Every call to another game function goes through its original address, in the original's order (rand,
// value_get, the map / bomb / flame / power lookups, you_kill, sprintf, the ANI and graf queue helpers, the
// heap). ai_think calls the behaviours through the stored table at 0x45ba78 with the original's registers.
// Direction words are read as the original does (dword >> 16, sign-extended); where the original indexes
// dir_dx / dir_dy with an unmasked word (alien dir, patrol's along), the index is used raw. Registers the
// original passes on untouched (ECX mostly) are passed through.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "ai_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
inline int32_t sub_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
// dir_dx[i] / dir_dy[i] with the original's raw index (i << 2 added to the table address, no mask)
inline int32_t ddx(int32_t i) { return *(const int32_t*)(0x45beccu + ((uint32_t)i << 2)); }
inline int32_t ddy(int32_t i) { return *(const int32_t*)(0x45bedcu + ((uint32_t)i << 2)); }

uint32_t rnd(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    return watcall(game::rand_addr, eax, edx, ebx, ecx);
}

const uint32_t k_fmt_ghost = 0x458071;      // "ghost %s"
const uint32_t k_fmt_rover = 0x45807a;      // "rover %s"
const uint32_t k_fmt_offscreen1 = 0x458b76; // "player %u offscreen at %d, %d!\n"
const uint32_t k_fmt_personality = 0x458b96;// "unknown AI personality type: %u"
const uint32_t k_fmt_offscreen2 = 0x458bb6; // "player %u offscreen at %d, %d!\n"

// ======================================== aliens.c ========================================

// aliens_shutdown 0x4017be: list != 0 -> mem_free(list, "aliens.c", 0x2a) (ECX passed through), list = 0.
// EAX: mem_free's (a PORT_VOID leftover), or the entry EAX when null.
uint32_t aliens_shutdown_(uint32_t eax, uint32_t ecx) {
    if (!aliens_list) return eax;
    const uint32_t r = watcall(game::mem_free_addr, u(aliens_list), ALIEN_FILE_TAG, ALIEN_LINE_FREE, ecx);
    aliens_list = 0;
    return r;
}

// aliens_cell_passable 0x4017fa (col, row): bomb_at -> 0; the GLOBAL aliens_cur_type == 2 (ghost) ->
// map_cell != SOLID; else map_cell == BLANK. EBX / ECX passed through.
uint32_t aliens_cell_passable_(uint32_t c, uint32_t r, uint32_t ebx, uint32_t ecx) {
    if (watcall(game::bomb_at_addr, c, r, ebx, ecx)) return 0;
    if (aliens_cur_type == ALIEN_GHOST) return (int32_t)watcall(game::map_cell_addr, c, r, ebx, ecx) != MAP_CELL_SOLID ? 1 : 0;
    return (int32_t)watcall(game::map_cell_addr, c, r, ebx, ecx) == MAP_CELL_BLANK ? 1 : 0;
}

// aliens_init 0x401886: list = mem_calloc(100, 0x98, "aliens.c", 0x41) (unchecked);
// misc_register_deinit(aliens_shutdown). EAX = its.
uint32_t aliens_init_() {
    aliens_list = (ai_alien*)watcall(game::mem_calloc_addr, ALIEN_COUNT, ALIEN_REC_SIZE, ALIEN_FILE_TAG, ALIEN_LINE_CALLOC);
    return watcall(game::misc_register_deinit_addr, game::aliens_shutdown_addr, ALIEN_REC_SIZE, ALIEN_FILE_TAG,
                   ALIEN_LINE_CALLOC);
}

// aliens_clear_all 0x4018c3: memset every record (the list read once; a null list faults). EAX = list +
// 99 * 0x98 (the loop's leftover).
uint32_t aliens_clear_all_(uint32_t ecx) {
    uint32_t p = u(aliens_list);
    uint32_t last = p;
    for (int32_t i = 0; i < (int32_t)ALIEN_COUNT; ++i) {
        watcall(game::memset_addr, p, 0, ALIEN_REC_SIZE, ecx);
        last = p;
        p += ALIEN_REC_SIZE;
    }
    return last;
}

// aliens_alloc 0x401914: the first record with state == 0, memset (state stays 0); none: 0.
uint32_t aliens_alloc_(uint32_t ecx) {
    uint32_t p = u(aliens_list);
    for (int32_t i = 0; i < (int32_t)ALIEN_COUNT; ++i, p += ALIEN_REC_SIZE) {
        if (((ai_alien*)p)->state == 0) {
            watcall(game::memset_addr, p, 0, ALIEN_REC_SIZE, ecx);
            return p;
        }
    }
    return 0;
}

// aliens_stop 0x40197f: nothing; EAX untouched.
uint32_t aliens_stop_(uint32_t eax) { return eax; }

// aliens_reset 0x401994: aliens_clear_all(); aliens_alive = 1; campaign_clear_timer = 0. EAX = clear_all's.
uint32_t aliens_reset_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    const uint32_t r = watcall(game::aliens_clear_all_addr, eax, edx, ebx, ecx);
    aliens_alive = 1;
    campaign_clear_timer = 0;
    return r;
}

// aliens_spawn_random 0x4019c2: a = aliens_alloc(); 0 -> 0. Up to 200 tries: c = rand() % arena_w, r = rand() %
// arena_h (signed); SOLID -> next; you_cell_clear_of_players(c, r, 3) == 0 -> next; state = 1, x = spawn_x =
// map_col_to_px(c), y = spawn_y = map_row_to_px(r); EAX = a. 200 failures: 0 (the record stays free).
uint32_t aliens_spawn_random_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    ai_alien* const a = (ai_alien*)watcall(game::aliens_alloc_addr, eax, edx, ebx, ecx);
    if (!a) return 0;
    for (int32_t i = 0; i < (int32_t)ALIEN_SPAWN_TRIES; ++i) {
        const int32_t c = (int32_t)rnd(u(a), edx, ebx, ecx) % map_arena_w;
        const int32_t r = (int32_t)rnd((uint32_t)c, (uint32_t)c, ebx, ecx) % map_arena_h;
        if ((int32_t)watcall(game::map_cell_addr, (uint32_t)c, (uint32_t)r, ebx, ecx) == MAP_CELL_SOLID) continue;
        ebx = ALIEN_SPAWN_CLEAR;
        if (watcall(game::you_cell_clear_of_players_addr, (uint32_t)c, (uint32_t)r, ALIEN_SPAWN_CLEAR, ecx) == 0)
            continue;
        a->state = 1;
        a->x = (int32_t)watcall(game::map_col_to_px_addr, (uint32_t)c, (uint32_t)r, ebx, ecx);
        a->spawn_x = a->x;
        a->y = (int32_t)watcall(game::map_row_to_px_addr, (uint32_t)r, (uint32_t)a->x, ebx, ecx);
        a->spawn_y = a->y;
        return u(a);
    }
    return 0;
}

// aliens_spawn_rovers 0x401aae / aliens_spawn_ghosts 0x401b05 (count, speed): for i < count: a =
// aliens_spawn_random(); a -> speed, type. EAX = the final i (count, or 0 when count <= 0). (The original
// leaves EDX = the last spawned alien / speed; the thunk restores EDX, see the report.)
uint32_t aliens_spawn_typed_(int32_t count, int32_t speed, int32_t type, uint32_t ebx, uint32_t ecx) {
    uint32_t edx = (uint32_t)speed;
    int32_t i = 0;
    for (; i < count; ++i) {
        ai_alien* const a = (ai_alien*)watcall(game::aliens_spawn_random_addr, (uint32_t)i, edx, ebx, ecx);
        if (a) {
            a->speed = speed;
            edx = u(a);
            a->type = type;
        }
    }
    return (uint32_t)i;
}

// aliens_update_one 0x401b5c (a; aliens_cur_type = a's type): see ai_lib.h. A new rover scatters its spawn
// cross (px_to_row first); dying -> state 0, EAX = a. travel += (u32)(frame_ms * speed) / (u32)mspf + 100; one
// pixel back; then per step while travel > 0: move, ++anim, travel -= 100; at a cell centre the next cell is
// tested (blocked: travel = 0 and TURN; passable: 1 in value 0x4b0 (>= 1 test) TURN); TURN: rand % 2 ++ / --
// dir, & 3, blocked again -> travel = 0. A flame on the cell: dying = 1 and points to its owner (per step);
// up to 11 you_player_at_cell lookups, non-AI players you_kill'ed (killer -1). Then sprintf the name,
// ani_find_sequence, ani_seqno_to_frameno(anim), graf_queue_frame(x, y, frame): EAX = its.
uint32_t aliens_update_one_(ai_alien* a, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (a->type == ALIEN_ROVER && a->spawned == 0) {
        a->spawned = 1;
        ebx = 0;
        const uint32_t r = watcall(game::map_px_to_row_addr, (uint32_t)a->spawn_y, edx, 0, ecx);
        const uint32_t c = watcall(game::map_px_to_col_addr, (uint32_t)a->spawn_x, r, 0, ecx);
        watcall(game::power_scatter_cross_addr, c, r, 0, ecx);
    }
    if (a->dying != 0) {
        a->state = 0;
        return u(a);
    }
    {
        const uint32_t prod = (uint32_t)world_frame_ms * (uint32_t)a->speed;
        const uint32_t q = prod / (uint32_t)world_ms_per_frame;
        a->travel = add_(a->travel, (int32_t)(q + ALIEN_STEP));
    }
    a->x = sub_(a->x, ddx(a->dir));
    a->y = sub_(a->y, ddy(a->dir));
    while (a->travel > 0) {
        const int32_t nx = add_(a->x, ddx(a->dir));
        const int32_t ny = add_(a->y, ddy(a->dir));
        a->anim = (uint16_t)(a->anim + 1);
        a->travel = sub_(a->travel, (int32_t)ALIEN_STEP);
        edx = (uint32_t)(int32_t)a->dir << 2;
        const int32_t ox = (int32_t)watcall(game::map_px_offset_x_addr, (uint32_t)nx, edx, ebx, ecx);
        const int32_t oy = (int32_t)watcall(game::map_px_offset_y_addr, (uint32_t)ny, edx, ebx, ecx);
        const int32_t along = add_(mul_(ox, ddx(a->dir)), mul_(oy, ddy(a->dir)));
        ebx = (uint32_t)mul_(ox, ddy(a->dir));   // the dead perp's last imul (leftover EBX)
        if (along == 0) {
            bool turn = false;
            {
                edx = (uint32_t)(int32_t)a->dir << 2;
                const int32_t c = add_(ddx(a->dir), (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)nx, edx, ebx, ecx));
                edx = (uint32_t)(int32_t)a->dir << 2;
                const int32_t r = add_(ddy(a->dir), (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)ny, edx, ebx, ecx));
                if (watcall(game::aliens_cell_passable_addr, (uint32_t)c, (uint32_t)r, ebx, ecx) == 0) {
                    a->travel = 0;
                    turn = true;
                } else {
                    int32_t n = (int32_t)watcall(game::value_get_addr, ALIEN_VAL_TURN_ODDS, (uint32_t)r, ebx, ecx);
                    if (n >= 1) n = (int32_t)watcall(game::value_get_addr, ALIEN_VAL_TURN_ODDS, (uint32_t)r, ebx, ecx);
                    else n = 1;
                    const int32_t rr = (int32_t)rnd((uint32_t)n, (uint32_t)r, ebx, ecx);
                    if (rr % n == 0) turn = true;
                }
            }
            if (turn) {
                const int32_t rr = (int32_t)rnd(u(a), edx, ebx, ecx);
                ebx = 2;
                if (rr % 2 != 0) a->dir = (int16_t)(a->dir + 1);
                else a->dir = (int16_t)(a->dir - 1);
                a->dir = (int16_t)(a->dir & 3);
                edx = (uint32_t)(int32_t)a->dir << 2;
                const int32_t c = add_(ddx(a->dir), (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)nx, edx, ebx, ecx));
                edx = (uint32_t)(int32_t)a->dir << 2;
                const int32_t r = add_(ddy(a->dir), (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)ny, edx, ebx, ecx));
                if (watcall(game::aliens_cell_passable_addr, (uint32_t)c, (uint32_t)r, ebx, ecx) == 0) a->travel = 0;
            }
        }
        const uint32_t col = watcall(game::map_px_to_col_addr, (uint32_t)nx, edx, ebx, ecx);
        const uint32_t row = watcall(game::map_px_to_row_addr, (uint32_t)ny, edx, ebx, ecx);
        const flame_rec* const f = (const flame_rec*)watcall(game::flame_at_addr, col, row, ebx, ecx);
        if (f) {
            a->dying = 1;
            if (a->type == ALIEN_ROVER) {
                const uint32_t pts = watcall(game::value_get_addr, ALIEN_VAL_ROVER_POINTS, row, ebx, ecx);
                watcall(game::you_add_points_addr, (uint32_t)(int32_t)f->owner, pts, ebx, ecx);
            }
            if (a->type == ALIEN_GHOST) {
                const uint32_t pts = watcall(game::value_get_addr, ALIEN_VAL_GHOST_POINTS, row, ebx, ecx);
                watcall(game::you_add_points_addr, (uint32_t)(int32_t)f->owner, pts, ebx, ecx);
            }
        }
        int32_t k = 10;
        for (;;) {
            you_player* const q = (you_player*)watcall(game::you_player_at_cell_addr, col, row, ebx, ecx);
            if (!q) break;
            if (q->control != YOU_CTRL_AI) watcall(game::you_kill_addr, u(q), 0xffffffffu, ebx, ecx);
            const int32_t old = k--;
            if (old <= 0) break;
        }
        a->x = nx;
        a->y = ny;
    }
    char name[0x64];
    const uint32_t dn = watcall(game::misc_dir_name_addr, (uint32_t)(int32_t)a->dir, edx, ebx, ecx);
    {
        const uint32_t args[3] = {u(name), a->type == ALIEN_GHOST ? k_fmt_ghost : k_fmt_rover, dn};
        cdecl_call(game::sprintf_addr, 3, args);
    }
    const uint32_t seq = watcall(game::ani_find_sequence_addr, u(name), edx, ebx, ecx);
    const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, seq, (uint32_t)a->anim, ebx, ecx);
    return watcall(game::graf_queue_frame_addr, (uint32_t)a->x, (uint32_t)a->y, frame, ecx);
}

// aliens_update_all 0x401f76: n = 0; per record with state != 0: aliens_cur_type = type; ++n; type 1 or 2
// (unsigned range) -> aliens_update_one; else state = 0. aliens_alive = n; EAX = n.
uint32_t aliens_update_all_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    int32_t n = 0;
    ai_alien* a = aliens_list;
    for (int32_t i = 0; i < (int32_t)ALIEN_COUNT; ++i, ++a) {
        if (a->state == 0) continue;
        aliens_cur_type = a->type;
        ++n;
        const uint32_t t = (uint32_t)a->type;
        if (t >= 1 && t <= 2) watcall(game::aliens_update_one_addr, u(a), edx, ebx, ecx);
        else a->state = 0;
    }
    aliens_alive = n;
    return (uint32_t)n;
}

// ======================================== ai.c ========================================

void fatal_offscreen(char* buf, uint32_t fmt, int32_t index, const you_player* p) {
    const uint32_t args[5] = {u(buf), fmt, (uint32_t)index, (uint32_t)p->x, (uint32_t)p->y};
    cdecl_call(game::sprintf_addr, 5, args);
    watcall(game::clue_addr, u(buf));
    watcall(game::misc_fatal_exit_addr, AI_FATAL_CODE);
}

// The heap churn: q = mem_malloc(rand() % 1000 + 100, "ai.c", line); mem_free(q, "ai.c", line); its EAX.
uint32_t churn(uint32_t eax, uint32_t edx, uint32_t line) {
    const int32_t r = (int32_t)rnd(eax, edx, line, AI_FILE_TAG);
    const uint32_t size = (uint32_t)(r % (int32_t)AI_CHURN_MOD + (int32_t)AI_CHURN_MIN);
    const uint32_t q = watcall(game::mem_malloc_addr, size, AI_FILE_TAG, line, AI_FILE_TAG);
    return watcall(game::mem_free_addr, q, AI_FILE_TAG, line, AI_FILE_TAG);
}

// ai_think 0x40a1c6 (index, p): see ai_lib.h PER-FRAME CYCLE. Churn; ai_danger_map; index out of 0..9 ->
// EAX = ai_danger_map's. ai_current = &ai_records[index]; col / row / offx / offy and the 16-bit along /
// perp; offscreen -> FATAL; personality != 0 -> FATAL; the behaviour table until one returns non-zero (EAX =
// p, EDX = the slot's address); col / row again, offscreen -> FATAL; churn. EAX = mem_free's (PORT_VOID).
// Fatal paths carry on as written if misc_fatal_exit returns.
uint32_t ai_think_(int32_t index, you_player* p) {
    uint32_t eax = churn((uint32_t)index, u(p), AI_LINE_CHURN1);
    eax = watcall(game::ai_danger_map_addr, eax, AI_FILE_TAG, AI_LINE_CHURN1, AI_FILE_TAG);
    if (index < 0 || index >= (int32_t)AI_COUNT) return eax;
    ai_current = (ai_rec*)(u(ai_records) + (uint32_t)mul_(index, (int32_t)AI_REC_SIZE));
    ai_current->col = (int16_t)watcall(game::map_px_to_col_addr, (uint32_t)p->x, u(ai_current), AI_LINE_CHURN1, AI_FILE_TAG);
    ai_current->row = (int16_t)watcall(game::map_px_to_row_addr, (uint32_t)p->y, u(ai_current), AI_LINE_CHURN1, AI_FILE_TAG);
    ai_current->offx = (int16_t)watcall(game::map_px_offset_x_addr, (uint32_t)p->x, u(ai_current), AI_LINE_CHURN1, AI_FILE_TAG);
    ai_current->offy = (int16_t)watcall(game::map_px_offset_y_addr, (uint32_t)p->y, (uint32_t)(int32_t)ai_current->offx,
                                        AI_LINE_CHURN1, AI_FILE_TAG);
    {
        // 16-bit imuls with the low words of dir_dx / dir_dy; d = p->dir & 3
        const int32_t d = (int16_t)(p->dir & 3);
        const uint16_t dxw = (uint16_t)world_dir_dx[d], dyw = (uint16_t)world_dir_dy[d];
        const uint16_t offx = (uint16_t)ai_current->offx, offy = (uint16_t)ai_current->offy;
        ai_current->along = (int16_t)(uint16_t)((uint32_t)offx * dxw + (uint32_t)offy * dyw);
        ai_current->perp = (int16_t)(uint16_t)((uint32_t)offy * dxw - (uint32_t)offx * dyw);
    }
    const uint32_t ebx = (uint16_t)ai_current->perp;   // the perp's 16-bit leftover (upper half not modelled;
                                                       // every behaviour pushes and ignores EBX)
    if (p->x < 0 || p->y < 0 || ai_current->col < 0 || ai_current->row < 0) {
        char buf[0x64];
        fatal_offscreen(buf, k_fmt_offscreen1, index, p);
    }
    const uint32_t* table = 0;   // uninitialised in the original when the personality fatal returns
    if (ai_current->personality == 0) {
        table = ai_behaviours;
    } else {
        char buf[0x64];
        const uint32_t args[3] = {u(buf), k_fmt_personality, (uint32_t)(int32_t)ai_current->personality};
        cdecl_call(game::sprintf_addr, 3, args);
        watcall(game::clue_addr, u(buf));
        watcall(game::misc_fatal_exit_addr, AI_FATAL_CODE);
    }
    for (int32_t i = 0; table[i] != 0; ++i) {
        if (watcall(table[i], u(p), u(&table[i]), ebx, AI_FILE_TAG) != 0) break;
    }
    ai_current->col = (int16_t)watcall(game::map_px_to_col_addr, (uint32_t)p->x, u(ai_current), ebx, AI_FILE_TAG);
    ai_current->row = (int16_t)watcall(game::map_px_to_row_addr, (uint32_t)p->y, u(ai_current), ebx, AI_FILE_TAG);
    if (p->x < 0 || p->y < 0 || ai_current->col < 0 || ai_current->row < 0) {
        char buf[0x64];
        fatal_offscreen(buf, k_fmt_offscreen2, index, p);
    }
    return churn(u(ai_current), u(ai_current), AI_LINE_CHURN2);
}

// ai_shuffle_dir_offset 0x40a4f7: time(&t) (wall clock); t >= ai_shuffle_time (unsigned: every call) ->
// ai_shuffle_time = t, ai_dir_offset = rand() % 4, EAX = rand() / 4; else EAX = t.
uint32_t ai_shuffle_dir_offset_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    uint32_t t = 0;   // written by time()
    watcall(game::time_addr, u(&t), edx, ebx, ecx);
    if (t < ai_shuffle_time) return t;
    ai_shuffle_time = t;
    const int32_t r = (int32_t)rnd(t, edx, ebx, ecx);
    ai_dir_offset = r % 4;
    return (uint32_t)(r / 4);
}

// ai_cell_open 0x40a542 (c, r): bomb_at -> 0; map_cell == BLANK. (No caller.)
uint32_t ai_cell_open_(uint32_t c, uint32_t r, uint32_t ebx, uint32_t ecx) {
    if (watcall(game::bomb_at_addr, c, r, ebx, ecx)) return 0;
    return (int32_t)watcall(game::map_cell_addr, c, r, ebx, ecx) == MAP_CELL_BLANK ? 1 : 0;
}

// ai_cell_safe 0x40a59d (c, r): bomb_at -> 0; map_cell != 0 -> 0; flame_at -> 0; bombs_influence_get == 0.
uint32_t ai_cell_safe_(uint32_t c, uint32_t r, uint32_t ebx, uint32_t ecx) {
    if (watcall(game::bomb_at_addr, c, r, ebx, ecx)) return 0;
    if (watcall(game::map_cell_addr, c, r, ebx, ecx)) return 0;
    if (watcall(game::flame_at_addr, c, r, ebx, ecx)) return 0;
    return watcall(game::bombs_influence_get_addr, c, r, ebx, ecx) == 0 ? 1 : 0;
}

uint32_t safe(int32_t c, int32_t r, uint32_t ebx, uint32_t ecx) {
    return watcall(game::ai_cell_safe_addr, (uint32_t)c, (uint32_t)r, ebx, ecx);
}

// ai_behave_random_step 0x40a628 (p) [no caller]: task == 0: rand % 10 == 0 -> d = rand % 4; the cell
// (col + dx[d & 3], row + dy[d & 3]) safe -> tcol / trow / step_dir = d, task = 1. task == 1: off the target
// cell -> godir = step_dir, 1; on it -> task = 0. EAX = the result (0/1).
uint32_t ai_behave_random_step_(you_player* p, uint32_t ebx, uint32_t ecx) {
    uint32_t res = 0;
    if (ai_current->task == 0) {
        const int32_t r1 = (int32_t)rnd(u(ai_current), 0, ebx, ecx);
        ebx = 10;
        if (r1 % 10 == 0) {
            const int32_t d = (int32_t)rnd((uint32_t)(r1 / 10), (uint32_t)(r1 % 10), ebx, ecx) % 4;
            ebx = 4;
            const int32_t c = add_(world_dir_dx[d & 3], ai_current->col);
            const int32_t r = add_(world_dir_dy[d & 3], ai_current->row);
            if (safe(c, r, ebx, ecx)) {
                ai_current->tcol = (int16_t)c;
                ai_current->trow = (int16_t)r;
                ai_current->step_dir = (int16_t)d;
                ai_current->task = AI_TASK_RANDOM_STEP;
            }
        }
    }
    if (ai_current->task == AI_TASK_RANDOM_STEP) {
        if (ai_current->col != ai_current->tcol || ai_current->row != ai_current->trow) {
            p->godir = ai_current->step_dir;
            res = 1;
        } else {
            ai_current->task = 0;
        }
    }
    return res;
}

// ai_avoid_flame 0x40a76e (p): godir (word) outside 0..3 -> EAX = p. flame_at(col + dx[godir & 3], row +
// dy[godir & 3]) -> task = 0, step_dir = -1, godir = -1, EAX = p; else EAX 0.
uint32_t ai_avoid_flame_(you_player* p, uint32_t ebx, uint32_t ecx) {
    if (p->godir < 0 || p->godir > 3) return u(p);
    const int32_t d = (int16_t)(p->godir & 3);
    const int32_t c = add_(world_dir_dx[d], ai_current->col);
    const int32_t r = add_(world_dir_dy[d], ai_current->row);
    if (!watcall(game::flame_at_addr, (uint32_t)c, (uint32_t)r, ebx, ecx)) return 0;
    ai_current->task = 0;
    ai_current->step_dir = -1;
    p->godir = -1;
    return u(p);
}

// ai_behave_wander 0x40a81f (p) [table, last]: rand % 25 == 0 -> nd = (rand % 2 * 2 + wander_dir - 1) & 3;
// the CURRENT heading's cell safe -> wander_dir = nd. Then the heading's cell safe -> godir = wander_dir, 1;
// else wander_dir = rand % 4, 0.
uint32_t ai_behave_wander_(you_player* p, uint32_t ecx) {
    const int32_t r1 = (int32_t)rnd(u(p), 0, 0, ecx);
    uint32_t ebx = 0x19;
    if (r1 % 25 == 0) {
        const int32_t r2 = (int32_t)rnd((uint32_t)(r1 / 25), 0, ebx, ecx);
        ebx = 2;
        const int32_t nd = sub_(add_(r2 % 2 * 2, ai_current->wander_dir), 1) & 3;
        const int32_t w = (int16_t)(ai_current->wander_dir & 3);
        const int32_t c = add_(world_dir_dx[w], ai_current->col);
        const int32_t r = add_(world_dir_dy[w], ai_current->row);
        if (safe(c, r, ebx, ecx)) ai_current->wander_dir = (int16_t)nd;
    }
    const int32_t w = (int16_t)(ai_current->wander_dir & 3);
    const int32_t c = add_(world_dir_dx[w], ai_current->col);
    const int32_t r = add_(world_dir_dy[w], ai_current->row);
    if (safe(c, r, ebx, ecx)) {
        p->godir = ai_current->wander_dir;
        return 1;
    }
    const int32_t r3 = (int32_t)rnd((uint32_t)c, (uint32_t)r, ebx, ecx);
    ai_current->wander_dir = (int16_t)(r3 % 4);
    return 0;
}

// ai_behave_patrol 0x40a994 (p) [no caller]: task == 0: rand % 10 == 0 -> step_dir = rand % 4, task = 2. task
// != 2 -> 0. res = 1; along = offset_x(p->x) * dx[sd] + offset_y(p->y) * dy[sd] (sd = step_dir UNMASKED);
// abs(along) < 8 -> rand % 6 == 0 -> step_dir = (rand % 2 * 2 + step_dir - 1) & 3. The step_dir cell safe ->
// godir = step_dir; avoid_flame; godir == -1 -> 0 else res. Not safe -> godir = (rand % 2 * 2 + step_dir - 1)
// & 3, step_dir = godir; rand % 10 == 0 -> res = 0, task = 0; avoid_flame; godir == -1 -> 0 else res.
uint32_t ai_behave_patrol_(you_player* p, uint32_t ecx) {
    uint32_t ebx = 0;
    int32_t res = 0;
    if (ai_current->task == 0) {
        const int32_t r1 = (int32_t)rnd(u(ai_current), 0, ebx, ecx);
        ebx = 10;
        if (r1 % 10 == 0) {
            const int32_t r2 = (int32_t)rnd((uint32_t)(r1 / 10), 0, ebx, ecx);
            ai_current->step_dir = (int16_t)(r2 % 4);
            ebx = (uint32_t)(r2 % 4);
            ai_current->task = AI_TASK_PATROL;
        }
    }
    if (ai_current->task != AI_TASK_PATROL) return (uint32_t)res;
    res = 1;
    const int32_t ox = (int32_t)watcall(game::map_px_offset_x_addr, (uint32_t)p->x, 0, ebx, ecx);
    const int32_t oy = (int32_t)watcall(game::map_px_offset_y_addr, (uint32_t)p->y, 0, ebx, ecx);
    const int32_t along = add_(mul_(ox, ddx(ai_current->step_dir)), mul_(oy, ddy(ai_current->step_dir)));
    ebx = (uint32_t)mul_(oy, ddy(ai_current->step_dir));
    if ((int32_t)watcall(game::abs_addr, (uint32_t)along, (uint32_t)along, ebx, ecx) < 8) {
        const int32_t r1 = (int32_t)rnd(0, 0, ebx, ecx);
        ebx = 6;
        if (r1 % 6 == 0) {
            const int32_t r2 = (int32_t)rnd((uint32_t)(r1 / 6), 0, ebx, ecx);
            ebx = 2;
            ai_current->step_dir = (int16_t)(sub_(add_(r2 % 2 * 2, ai_current->step_dir), 1) & 3);
        }
    }
    const int32_t sd = (int16_t)(ai_current->step_dir & 3);
    const int32_t c = add_(world_dir_dx[sd], ai_current->col);
    const int32_t r = add_(world_dir_dy[sd], ai_current->row);
    if (safe(c, r, ebx, ecx)) {
        p->godir = ai_current->step_dir;
        watcall(game::ai_avoid_flame_addr, u(p), 0, ebx, ecx);
        if (p->godir == -1) return 0;
        return (uint32_t)res;
    }
    const int32_t r2 = (int32_t)rnd((uint32_t)c, (uint32_t)r, ebx, ecx);
    ebx = 2;
    p->godir = (int16_t)(sub_(add_(ai_current->step_dir, r2 % 2 * 2), 1) & 3);
    ai_current->step_dir = p->godir;
    const int32_t r3 = (int32_t)rnd(0, 0, ebx, ecx);
    ebx = 10;
    if (r3 % 10 == 0) {
        res = 0;
        ai_current->task = 0;
    }
    watcall(game::ai_avoid_flame_addr, u(p), 0, ebx, ecx);
    if (p->godir == -1) return 0;
    return (uint32_t)res;
}

}  // namespace

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(aliens_shutdown) { return aliens_shutdown_(a.eax, a.ecx); }
ADAPTER(aliens_cell_passable) { return aliens_cell_passable_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(aliens_init) { (void)a; return aliens_init_(); }
ADAPTER(aliens_clear_all) { return aliens_clear_all_(a.ecx); }
ADAPTER(aliens_alloc) { return aliens_alloc_(a.ecx); }
ADAPTER(aliens_stop) { return aliens_stop_(a.eax); }
ADAPTER(aliens_reset) { return aliens_reset_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(aliens_spawn_random) { return aliens_spawn_random_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(aliens_spawn_rovers) {
    return aliens_spawn_typed_((int32_t)a.eax, (int32_t)a.edx, ALIEN_ROVER, a.ebx, a.ecx);
}
ADAPTER(aliens_spawn_ghosts) {
    return aliens_spawn_typed_((int32_t)a.eax, (int32_t)a.edx, ALIEN_GHOST, a.ebx, a.ecx);
}
ADAPTER(aliens_update_one) { return aliens_update_one_((ai_alien*)a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(aliens_update_all) { return aliens_update_all_(a.edx, a.ebx, a.ecx); }
ADAPTER(ai_think) { return ai_think_((int32_t)a.eax, (you_player*)a.edx); }
ADAPTER(ai_shuffle_dir_offset) { return ai_shuffle_dir_offset_(a.edx, a.ebx, a.ecx); }
ADAPTER(ai_cell_open) { return ai_cell_open_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(ai_cell_safe) { return ai_cell_safe_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(ai_behave_random_step) { return ai_behave_random_step_((you_player*)a.eax, a.ebx, a.ecx); }
ADAPTER(ai_avoid_flame) { return ai_avoid_flame_((you_player*)a.eax, a.ebx, a.ecx); }
ADAPTER(ai_behave_wander) { return ai_behave_wander_((you_player*)a.eax, a.ecx); }
ADAPTER(ai_behave_patrol) { return ai_behave_patrol_((you_player*)a.eax, a.ecx); }

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

PORT_FN(aliens_shutdown, aliens_shutdown_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(aliens_cell_passable, aliens_cell_passable_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(aliens_init, aliens_init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(aliens_clear_all, aliens_clear_all_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(aliens_alloc, aliens_alloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(aliens_stop, aliens_stop_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(aliens_reset, aliens_reset_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(aliens_spawn_random, aliens_spawn_random_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(aliens_spawn_rovers, aliens_spawn_rovers_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(aliens_spawn_ghosts, aliens_spawn_ghosts_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(aliens_update_one, aliens_update_one_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(aliens_update_all, aliens_update_all_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_think, ai_think_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(ai_shuffle_dir_offset, ai_shuffle_dir_offset_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_cell_open, ai_cell_open_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(ai_cell_safe, ai_cell_safe_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(ai_behave_random_step, ai_behave_random_step_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_avoid_flame, ai_avoid_flame_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_behave_wander, ai_behave_wander_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_behave_patrol, ai_behave_patrol_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
