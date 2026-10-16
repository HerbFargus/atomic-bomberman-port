// bmport -- rewrites from ai.c (see ai_lib.h): the AI behaviours that look at bombs, bricks, danger, players
// and power-ups -- bomb_player, bomb_bricks, escape_danger, chase_player, seek_powerup, grab/throw ("trigger"),
// punch_bomb -- and the dead-code dodge_bombs with its two scans (find_bomb_in_line, most_open_dir).
//
// The behaviours read the AI's state only through ai_current (re-read from the global at every access, as the
// original does) and drive the player only through godir / btn1 / btn2 and their _prev bytes. Every call to
// another game function (searches, ai_cell_safe, ai_avoid_flame, bomb_*, map_*, value_get, rand) goes through its
// original address; rand() calls are the game's, in the original's order and number. The registers the original
// leaves in EDX / EBX / ECX on the way into a callee are passed along (none of these callees reads them).
// EAX at every return is the behaviour's [ebp-4] (0/1), a direction, or -1.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "ai_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t rand_() { return (int32_t)watcall(game::rand_addr); }
// 32-bit wrapping arithmetic, as the original's add / imul
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
inline int32_t sub_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
// idiv remainder (rand() is never negative, but keep the signed semantics; n is never 0 or -1 here)
inline int32_t mod_(int32_t a, int32_t n) { return a % n; }

// ai_current->col / row: words read as dword +0x2e >> 16 / +0x30 >> 16 (sign-extended)
inline int32_t col_() { return (int32_t)ai_current->col; }
inline int32_t row_() { return (int32_t)ai_current->row; }

inline uint32_t cell_safe_(int32_t c, int32_t r, uint32_t ebx, uint32_t ecx) {
    return watcall(game::ai_cell_safe_addr, (uint32_t)c, (uint32_t)r, ebx, ecx);
}
inline uint32_t influence_(int32_t c, int32_t r, uint32_t ebx, uint32_t ecx) {
    return watcall(game::bombs_influence_get_addr, (uint32_t)c, (uint32_t)r, ebx, ecx);
}
inline uint32_t bomb_at_(int32_t c, int32_t r, uint32_t ebx, uint32_t ecx) {
    return watcall(game::bomb_at_addr, (uint32_t)c, (uint32_t)r, ebx, ecx);
}
inline int32_t map_cell_(int32_t c, int32_t r, uint32_t ebx, uint32_t ecx) {
    return (int32_t)watcall(game::map_cell_addr, (uint32_t)c, (uint32_t)r, ebx, ecx);
}

// AVOID: ai_avoid_flame(p), then godir (dword +0x2c >> 16) == -1 ? 0 : 1.
uint32_t avoid_(you_player* p, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    watcall(game::ai_avoid_flame_addr, u(p), edx, ebx, ecx);
    return p->godir == -1 ? 0u : 1u;
}

// search_path_to(sx, sy, tx, ty; max_rounds, &dir, &rounds, 0) ret 0x10
void path_to_(int32_t sx, int32_t sy, int32_t tx, int32_t ty, int32_t max_rounds, int32_t* dir, int32_t* rounds) {
    const uint32_t args[4] = {(uint32_t)max_rounds, u(dir), u(rounds), 0};
    watcall_stack(game::search_path_to_addr, 4, args, (uint32_t)sx, (uint32_t)sy, (uint32_t)tx, (uint32_t)ty);
}

// ai_behave_bomb_player 0x40abed [table 5th]: out of bombs (bombs_count_owned >= powers[0], zero-extended byte,
// signed compare) -> 0. Within Manhattan distance 3 of its spawn cell -> 0. Else the first player found on the
// 5 near cells (W, N, own, S, E; the AI hides itself with state = 0 around each lookup) decides: same team in
// team play -> 0; own cell not free for a bomb -> 0; rand() % 5 == 0 -> forced btn1 edge, 1; else 0.
uint32_t bomb_player_(you_player* p, uint32_t ebx0, uint32_t ecx0) {
    const int32_t nb = (int32_t)p->powers[POWER_BOMB];
    const int32_t owned = (int32_t)watcall(game::bombs_count_owned_addr, (uint32_t)(int32_t)p->index, (uint32_t)nb,
                                           ebx0, ecx0);
    if (owned >= nb) return 0;
    int32_t c0 = col_();
    const int32_t pc = (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)p->spawn_x, (uint32_t)c0, ebx0, ecx0);
    const int32_t a1 = (int32_t)watcall(game::abs_addr, (uint32_t)sub_(c0, pc), (uint32_t)c0, ebx0, ecx0);
    const int32_t r0 = row_();
    const int32_t pr = (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)p->spawn_y, (uint32_t)a1, (uint32_t)r0, ecx0);
    const uint32_t ebx = (uint32_t)sub_(r0, pr);
    const int32_t a2 = (int32_t)watcall(game::abs_addr, ebx, (uint32_t)a1, ebx, ecx0);
    const int32_t dist = add_(a1, a2);
    if (dist < (int32_t)AI_BOMB_PLAYER_MIN_DIST) return 0;
    for (int32_t i = 0; i < (int32_t)AI_NEAR_CELLS; i++) {
        const int32_t c = add_(ai_near_dx[i], col_());
        const int32_t r = add_(ai_near_dy[i], row_());
        const int32_t saved = p->state;
        p->state = 0;
        const you_player* q = (const you_player*)watcall(game::you_player_at_cell_addr, (uint32_t)c, (uint32_t)r, ebx, ecx0);
        p->state = saved;
        if (!q) continue;
        if (ai_opt_team_play != 0 && p->team == q->team) return 0;
        if (watcall(game::bomb_cell_free_addr, (uint32_t)col_(), (uint32_t)row_(), ebx, ecx0) == 0) return 0;
        if (mod_(rand_(), 5) != 0) return 0;
        p->btn1_prev = 0;
        p->btn1 = 1;
        return 1;
    }
    return 0;
}

// ai_behave_bomb_bricks 0x40ad8d [table 4th]: out of bombs -> (task 9 -> 0), 0. NO_BOMBS disease -> 0. No BRICK
// among the 4 neighbours -> (task 9 -> 0), 0. Own cell not free -> 0. rand() % max(value 0x393, 1) == 0 -> forced
// btn1 edge, task = 9, 1; else 0.
uint32_t bomb_bricks_(you_player* p, uint32_t ebx0, uint32_t ecx0) {
    const int32_t nb = (int32_t)p->powers[POWER_BOMB];
    const int32_t owned = (int32_t)watcall(game::bombs_count_owned_addr, (uint32_t)(int32_t)p->index, (uint32_t)nb,
                                           ebx0, ecx0);
    if (owned >= nb) {
        if (ai_current->task == AI_TASK_BRICK_BOMB) ai_current->task = AI_TASK_NONE;
        return 0;
    }
    if (p->diseases[YOU_DIS_NO_BOMBS] != 0) return 0;
    int32_t bricks = 0;
    for (int32_t d = 0; d < 4; d++) {
        const int32_t c = add_(world_dir_dx[d], col_());
        const int32_t r = add_(world_dir_dy[d], row_());
        if (map_cell_(c, r, ebx0, ecx0) == MAP_CELL_BRICK) bricks++;
    }
    if (bricks == 0) {
        if (ai_current->task == AI_TASK_BRICK_BOMB) ai_current->task = AI_TASK_NONE;
        return 0;
    }
    const int32_t row = row_();
    if (watcall(game::bomb_cell_free_addr, (uint32_t)col_(), (uint32_t)row, ebx0, ecx0) == 0) return 0;
    int32_t n;
    if ((int32_t)watcall(game::value_get_addr, AI_VAL_BRICK_BOMB_ODDS, (uint32_t)row, ebx0, ecx0) > 1)
        n = (int32_t)watcall(game::value_get_addr, AI_VAL_BRICK_BOMB_ODDS, (uint32_t)row, ebx0, ecx0);
    else
        n = 1;
    if (mod_(rand_(), n) != 0) return 0;
    p->btn1_prev = 0;
    p->btn1 = 1;
    ai_current->task = AI_TASK_BRICK_BOMB;
    return 1;
}

// ai_find_bomb_in_line 0x40af20 [dodge only]: ai_shuffle_dir_offset() (1 rand); for dist 1..9, for the 4
// directions starting at ai_dir_offset: skip blocked ones; map_cell != 0 or power_at -> blocked; bomb_at -> that
// direction. None: -1. (The original does not preserve EDX; the thunk does.)
uint32_t find_bomb_in_line_(int32_t col, int32_t row, uint32_t ebx0, uint32_t ecx0) {
    watcall(game::ai_shuffle_dir_offset_addr, (uint32_t)col, (uint32_t)row, ebx0, ecx0);
    int32_t blocked[4];
    for (int32_t k = 0; k < 4; k++) blocked[k] = 0;
    for (int32_t dist = 1; dist < (int32_t)AI_SCAN_DIST; dist++) {
        for (int32_t k = 0; k < 4; k++) {
            const int32_t d = add_(k, ai_dir_offset) & 3;
            if (blocked[d] != 0) continue;
            const int32_t c = add_(col, mul_(world_dir_dx[d], dist));
            const int32_t r = add_(row, mul_(world_dir_dy[d], dist));
            if (map_cell_(c, r, ebx0, ecx0) != 0 ||
                watcall(game::power_at_addr, (uint32_t)c, (uint32_t)r, ebx0, ecx0) != 0) {
                blocked[d] = 1;
                continue;
            }
            if (bomb_at_(c, r, ebx0, ecx0) != 0) return (uint32_t)d;
        }
    }
    return 0xffffffffu;
}

// ai_most_open_dir 0x40b046 [dodge only]: ai_shuffle_dir_offset() (1 rand); for dist 1..9, for the 4 directions
// from ai_dir_offset: skip blocked; map_cell != 0 -> blocked; else ++score and +2 per open side cell. Returns the
// first direction (0..3 order) with the highest score. (EDX not preserved by the original.)
uint32_t most_open_dir_(int32_t col, int32_t row, uint32_t ebx0, uint32_t ecx0) {
    watcall(game::ai_shuffle_dir_offset_addr, (uint32_t)col, (uint32_t)row, ebx0, ecx0);
    int32_t score[4], blocked[4];
    for (int32_t k = 0; k < 4; k++) {
        score[k] = 0;
        blocked[k] = 0;
    }
    for (int32_t dist = 1; dist < (int32_t)AI_SCAN_DIST; dist++) {
        for (int32_t k = 0; k < 4; k++) {
            const int32_t d = add_(k, ai_dir_offset) & 3;
            if (blocked[d] != 0) continue;
            const int32_t c = add_(col, mul_(world_dir_dx[d], dist));
            const int32_t r = add_(row, mul_(world_dir_dy[d], dist));
            if (map_cell_(c, r, ebx0, ecx0) != 0) {
                blocked[d] = 1;
                continue;
            }
            score[d] = add_(score[d], 1);
            for (int32_t s = -1; s <= 1; s += 2) {
                const int32_t e = add_(d, s) & 3;
                if (map_cell_(add_(c, world_dir_dx[e]), add_(r, world_dir_dy[e]), ebx0, ecx0) == 0)
                    score[d] = add_(score[d], 2);
            }
        }
    }
    int32_t best = 0, best_v = score[0];
    for (int32_t i = 0; i < 4; i++) {
        if (score[i] > best_v) {
            best_v = score[i];
            best = i;
        }
    }
    return (uint32_t)best;
}

// ai_behave_escape_danger 0x40b20f [table 3rd]: see ai_lib.h. Danger on the AI's cell: drop a safe target that
// got dangerous; heading for a target -> search_path_to (20 rounds) and step; else search_find_safe_cell (20) and
// either stand (here is as good) or head there. Safe cell: maybe detonate triggers (rand % 10), then 0 when a
// neighbour is safe, else 1 (stand).
uint32_t escape_danger_(you_player* p, uint32_t ebx0, uint32_t ecx0) {
    if (influence_(col_(), row_(), ebx0, ecx0) != 0) {
        if (ai_current->esc_active != 0 && ai_current->esc_danger == 0 &&
            influence_(ai_current->esc_col, ai_current->esc_row, ebx0, ecx0) != 0)
            ai_current->esc_active = 0;
        if (ai_current->esc_active != 0) {
            int32_t dir = 0, rounds = 0;   // both always written by search_path_to
            const int32_t ec = ai_current->esc_col, er = ai_current->esc_row;
            path_to_(col_(), row_(), ec, er, (int32_t)AI_SEARCH_ROUNDS, &dir, &rounds);
            if (dir == 0) {
                ai_current->esc_active = 0;
                return 0;
            }
            p->godir = (int16_t)sub_(dir, 1);
            if (p->godir < 0 || p->godir > 3) {
                char buf[0x64];
                const uint32_t args[3] = {u(buf), 0x458bd6u, (uint32_t)dir};   // "flavor was %d\n"
                cdecl_call(game::sprintf_addr, 3, args);
                watcall(game::clue_addr, u(buf), u(p), (uint32_t)ec, (uint32_t)er);
                watcall(game::clue_addr, 0x458be5u, u(p), (uint32_t)ec, (uint32_t)er);   // "FOUND IT ... (1)!"
                watcall(game::misc_fatal_exit_addr, AI_FATAL_CODE, u(p), (uint32_t)ec, (uint32_t)er);
            }
            return avoid_(p, u(p), (uint32_t)ec, (uint32_t)er);
        }
        int32_t dir = 0, rounds = 0, tx = 0, ty = 0;   // all written by search_find_safe_cell
        {
            const uint32_t args[4] = {u(&rounds), 0, u(&tx), u(&ty)};
            watcall_stack(game::search_find_safe_cell_addr, 4, args, (uint32_t)col_(), (uint32_t)row_(),
                          AI_SEARCH_ROUNDS, u(&dir));
        }
        if (dir == 0) {
            ai_current->esc_active = 0;
            return 0;
        }
        ai_current->esc_active = 1;
        const int32_t a = (int32_t)influence_(col_(), row_(), AI_SEARCH_ROUNDS, u(&dir));
        const int32_t b = (int32_t)influence_(tx, ty, (uint32_t)a, u(&dir));
        if (a <= b) {
            ai_current->esc_col = ai_current->col;
            ai_current->esc_row = ai_current->row;
            p->godir = -1;
            return 1;
        }
        ai_current->esc_col = (int16_t)tx;
        ai_current->esc_row = (int16_t)ty;
        ai_current->esc_danger = (int16_t)influence_(tx, ty, (uint32_t)a, u(&dir));
        p->godir = (int16_t)sub_(dir, 1);
        if (p->godir < 0 || p->godir > 3) {
            watcall(game::clue_addr, 0x458c00u, u(p), (uint32_t)a, u(&dir));   // "FOUND IT ... (2)!"
            watcall(game::misc_fatal_exit_addr, AI_FATAL_CODE, u(p), (uint32_t)a, u(&dir));
        }
        return avoid_(p, u(p), (uint32_t)a, u(&dir));
    }
    // SAFE
    uint32_t ebx = ebx0;
    if (p->powers[POWER_TRIGGER] != 0 && p->powers[POWER_PUNCH] == 0) {
        ebx = 10;
        if (mod_(rand_(), 10) == 0) p->btn2 = 1;
    }
    for (int32_t d = 0; d < 4; d++) {
        const int32_t c = add_(world_dir_dx[d], col_());
        const int32_t r = add_(world_dir_dy[d], row_());
        if (cell_safe_(c, r, ebx, ecx0) != 0) {
            ai_current->esc_active = 0;
            return 0;
        }
    }
    ai_current->esc_active = 0;
    return 1;
}

// ai_behave_dodge_bombs 0x40b594 [no caller]: see ai_lib.h. Standing on a bomb -> step_dir = ai_most_open_dir
// (once per task 10). A bomb in line -> step_dir = away from it (once per task 11), then try the two side turns
// (safe -> turn that way); the side cells are p->x/y's cell (px_to_col / _row), not ai_current's col / row.
uint32_t dodge_bombs_(you_player* p, uint32_t edx0, uint32_t ebx0, uint32_t ecx0) {
    int32_t r = (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)p->y, edx0, ebx0, ecx0);
    int32_t c = (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)p->x, (uint32_t)r, ebx0, ecx0);
    if (bomb_at_(c, r, ebx0, ecx0) != 0) {
        if (ai_current->task != AI_TASK_DODGE_ON_BOMB) {
            ai_current->task = AI_TASK_DODGE_ON_BOMB;
            r = (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)p->y, (uint32_t)r, ebx0, ecx0);
            c = (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)p->x, (uint32_t)r, ebx0, ecx0);
            ai_current->step_dir = (int16_t)watcall(game::ai_most_open_dir_addr, (uint32_t)c, (uint32_t)r, ebx0, ecx0);
        }
        p->godir = ai_current->step_dir;
        return avoid_(p, (uint32_t)(uint16_t)p->godir, ebx0, ecx0);
    }
    r = (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)p->y, (uint32_t)r, ebx0, ecx0);
    c = (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)p->x, (uint32_t)r, ebx0, ecx0);
    const int32_t d = (int32_t)watcall(game::ai_find_bomb_in_line_addr, (uint32_t)c, (uint32_t)r, ebx0, ecx0);
    if (d >= 0) {
        if (ai_current->task != AI_TASK_DODGE_LINE) {
            ai_current->task = AI_TASK_DODGE_LINE;
            ai_current->step_dir = (int16_t)(add_(d, 2) & 3);
        }
        p->godir = ai_current->step_dir;
        // the godir cell (overwritten below, but the calls happen)
        uint32_t idx = (uint32_t)((uint16_t)p->godir & 3);
        c = add_(world_dir_dx[idx], (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)p->x, idx * 4, ebx0, ecx0));
        idx = (uint32_t)((uint16_t)p->godir & 3);
        r = add_(world_dir_dy[idx], (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)p->y, idx * 4, ebx0, ecx0));
        for (int32_t s = -1; s <= 1; s += 2) {
            uint32_t e = (uint32_t)(add_((int32_t)p->godir, s) & 3);
            c = add_(world_dir_dx[e], (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)p->x, e * 4, ebx0, ecx0));
            e = (uint32_t)(add_((int32_t)p->godir, s) & 3);
            r = add_(world_dir_dy[e], (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)p->y, e * 4, ebx0, ecx0));
            if (cell_safe_(c, r, ebx0, ecx0) != 0) {
                ai_current->step_dir = (int16_t)(add_((int32_t)(uint16_t)ai_current->step_dir, s) & 3);
                p->godir = ai_current->step_dir;
                return avoid_(p, (uint32_t)(uint16_t)p->godir, ebx0, ecx0);
            }
            ai_current->task = AI_TASK_NONE;
        }
        // an extra safe test of the s = +1 side cell: both outcomes run the same AVOID tail
        cell_safe_(c, r, ebx0, ecx0);
        return avoid_(p, (uint32_t)r, ebx0, ecx0);
    }
    if (ai_current->task == AI_TASK_DODGE_ON_BOMB) ai_current->task = AI_TASK_NONE;
    if (ai_current->task == AI_TASK_DODGE_LINE) ai_current->task = AI_TASK_NONE;
    if (p->powers[POWER_TRIGGER] != 0 && p->powers[POWER_PUNCH] == 0) {
        if (mod_(rand_(), 10) == 0) p->btn2 = 1;
    }
    return 0;
}

// ai_behave_chase_player 0x40b8c2 [table 7th]: idle -> 1 in 50 picks a target (player_pick_random_target).
// Active: chase_ms += frame_ms; past 10 * mspf (unsigned) a 1-in-50 stop roll every frame. Target gone / dying /
// not in play -> stop, 0. search_path_to (20 rounds); 0 rounds -> 1 in 2 stops (carries on); no path -> stop, 0.
// Step along the path when the cell is safe, else stand; 1.
uint32_t chase_player_(you_player* p, uint32_t ebx0, uint32_t ecx0) {
    if (ai_current->chase_active == 0 && mod_(rand_(), 50) == 0) {
        const uint32_t t = watcall(game::player_pick_random_target_addr, u(p), 0, 0x32, ecx0);
        if (t != 0) {
            ai_current->chase_active = 1;
            ai_current->chase_ms = 0;
            ai_current->chase_target = (you_player*)t;
        }
    }
    if (ai_current->chase_active == 0) return 0;
    ai_current->chase_ms += (uint32_t)world_frame_ms;
    if ((uint32_t)mul_(world_ms_per_frame, (int32_t)AI_TIMEOUT_FRAMES) <= ai_current->chase_ms) {
        if (mod_(rand_(), 50) == 0) {
            ai_current->chase_active = 0;
            return 0;
        }
    }
    const you_player* t = ai_current->chase_target;
    if (t == 0) {
        ai_current->chase_active = 0;
        return 0;
    }
    if (t->dying != 0 || t->state != 1) {
        ai_current->chase_active = 0;
        return 0;
    }
    const uint32_t edx = (uint32_t)mul_(world_ms_per_frame, (int32_t)AI_TIMEOUT_FRAMES);
    const int32_t tc = (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)t->x, edx, ebx0, ecx0);
    const int32_t tr = (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)t->y, edx, ebx0, ecx0);
    int32_t dir = 0, rounds = 0;   // both always written by search_path_to
    path_to_(col_(), row_(), tc, tr, (int32_t)AI_SEARCH_ROUNDS, &dir, &rounds);
    uint32_t ebx = (uint32_t)tc;
    if (rounds == 0) {
        ebx = 2;
        if (mod_(rand_(), 2) != 0) ai_current->chase_active = 0;
    }
    if (dir == 0) {
        ai_current->chase_active = 0;
        return 0;
    }
    ai_current->chase_dir = sub_(dir, 1);
    const int32_t c = add_(world_dir_dx[ai_current->chase_dir & 3], col_());
    const int32_t r = add_(world_dir_dy[ai_current->chase_dir & 3], row_());
    if (cell_safe_(c, r, ebx, (uint32_t)tr) != 0)
        p->godir = (int16_t)ai_current->chase_dir;
    else
        p->godir = -1;
    return 1;
}

// ai_behave_seek_powerup 0x40baf5 [table 6th]: idle -> 1 in 50 runs search_find_powerup (value 0x398 rounds);
// found within value 0x398 + 1 rounds -> active, seek_power = it, and (quirk) CHASE_ms (+0x0c) = 0, not seek_ms.
// Active: seek_ms += frame_ms; past 10 * mspf (unsigned) -> stop, 0. Power gone / not VISIBLE -> stop, 0.
// search_path_to its cell (value 0x398 + 1 rounds); 0 rounds -> 1 in 2 stops; no path -> stop, 0. Step when the
// cell is safe, else stand; 1.
uint32_t seek_powerup_(you_player* p, uint32_t ebx0, uint32_t ecx0) {
    if (ai_current->seek_active == 0 && mod_(rand_(), 50) == 0) {
        int32_t dir = 0, rounds = 0;
        uint32_t pw = 0;   // all written by search_find_powerup
        const uint32_t depth = watcall(game::value_get_addr, AI_VAL_SEEK_DEPTH, 0, 0x32, u(&dir));
        const uint32_t args[3] = {u(&rounds), 0, u(&pw)};
        watcall_stack(game::search_find_powerup_addr, 3, args, (uint32_t)col_(), (uint32_t)row_(), depth, u(&dir));
        if (pw != 0) {
            const int32_t lim = add_((int32_t)watcall(game::value_get_addr, AI_VAL_SEEK_DEPTH, 0, depth, u(&dir)), 1);
            if (lim >= rounds) {
                ai_current->seek_active = 1;
                ai_current->chase_ms = 0;   // sic: +0x0c, the chase timer
                ai_current->seek_power = (power_rec*)pw;
            }
        }
    }
    if (ai_current->seek_active == 0) return 0;
    ai_current->seek_ms += (uint32_t)world_frame_ms;
    const uint32_t edx = (uint32_t)mul_(world_ms_per_frame, (int32_t)AI_TIMEOUT_FRAMES);
    if (edx <= ai_current->seek_ms) {
        ai_current->seek_active = 0;
        return 0;
    }
    const power_rec* pw = ai_current->seek_power;
    if (pw == 0) {
        ai_current->seek_active = 0;
        return 0;
    }
    if (pw->state != POWER_STATE_VISIBLE) {
        ai_current->seek_active = 0;
        return 0;
    }
    const int32_t tx = pw->x, ty = pw->y;
    int32_t dir = 0, rounds = 0;   // both always written by search_path_to
    const int32_t lim = add_((int32_t)watcall(game::value_get_addr, AI_VAL_SEEK_DEPTH, edx, ebx0, ecx0), 1);
    path_to_(col_(), row_(), tx, ty, lim, &dir, &rounds);
    uint32_t ebx = (uint32_t)tx;
    if (rounds == 0) {
        ebx = 2;
        if (mod_(rand_(), 2) != 0) ai_current->seek_active = 0;
    }
    if (dir == 0) {
        ai_current->seek_active = 0;
        return 0;
    }
    ai_current->seek_dir = sub_(dir, 1);
    const int32_t c = add_(world_dir_dx[ai_current->seek_dir & 3], col_());
    const int32_t r = add_(world_dir_dy[ai_current->seek_dir & 3], row_());
    if (cell_safe_(c, r, ebx, (uint32_t)ty) != 0)
        p->godir = (int16_t)ai_current->seek_dir;
    else
        p->godir = -1;
    return 1;
}

// ai_behave_trigger 0x40bd44 [table 1st; really GRAB / THROW]: no grab power -> 0. Carrying a bomb -> btn1 = 0,
// btn1_prev = 0 (let go: player_update throws it), 1. Own bomb under it (owner word == index word) -> rand() % 2
// != 0 -> btn1 = 1, btn1_prev = 0, 1. Else 0.
uint32_t trigger_(you_player* p, uint32_t ebx0, uint32_t ecx0) {
    if (p->powers[POWER_GRAB] == 0) return 0;
    if (p->held_bomb != 0) {
        p->btn1 = 0;
        p->btn1_prev = 0;
        return 1;
    }
    const bomb_rec* b = (const bomb_rec*)bomb_at_(col_(), row_(), ebx0, ecx0);
    if (b == 0) return 0;
    if (b->owner != p->index) return 0;
    if (mod_(rand_(), 2) == 0) return 0;
    p->btn1 = 1;
    p->btn1_prev = 0;
    return 1;
}

// ai_behave_punch_bomb 0x40be02 [table 2nd]: no punch power -> 0. rand() % 4 != 0 -> 0. The first neighbour
// (N E S W) with a bomb -> godir = that direction, btn2 = 1, btn2_prev = 0, 1. None: 0.
uint32_t punch_bomb_(you_player* p, uint32_t ebx0, uint32_t ecx0) {
    if (p->powers[POWER_PUNCH] == 0) return 0;
    if (mod_(rand_(), 4) != 0) return 0;
    for (int32_t d = 0; d < 4; d++) {
        const int32_t c = add_(world_dir_dx[d], col_());
        const int32_t r = add_(world_dir_dy[d], row_());
        if (bomb_at_(c, r, 4, ecx0) != 0) {
            p->godir = (int16_t)d;
            p->btn2 = 1;
            p->btn2_prev = 0;
            return 1;
        }
    }
    (void)ebx0;
    return 0;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(bomb_player) { return bomb_player_((you_player*)a.eax, a.ebx, a.ecx); }
ADAPTER(bomb_bricks) { return bomb_bricks_((you_player*)a.eax, a.ebx, a.ecx); }
ADAPTER(find_bomb_in_line) { return find_bomb_in_line_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(most_open_dir) { return most_open_dir_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(escape_danger) { return escape_danger_((you_player*)a.eax, a.ebx, a.ecx); }
ADAPTER(dodge_bombs) { return dodge_bombs_((you_player*)a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(chase_player) { return chase_player_((you_player*)a.eax, a.ebx, a.ecx); }
ADAPTER(seek_powerup) { return seek_powerup_((you_player*)a.eax, a.ebx, a.ecx); }
ADAPTER(trigger) { return trigger_((you_player*)a.eax, a.ebx, a.ecx); }
ADAPTER(punch_bomb) { return punch_bomb_((you_player*)a.eax, a.ebx, a.ecx); }

}  // namespace

// The ai records (ai_current) and the search walkers live in the game heap.
int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

PORT_FN(ai_behave_bomb_player, bomb_player_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_behave_bomb_bricks, bomb_bricks_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_find_bomb_in_line, find_bomb_in_line_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(ai_most_open_dir, most_open_dir_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(ai_behave_escape_danger, escape_danger_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_behave_dodge_bombs, dodge_bombs_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_behave_chase_player, chase_player_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_behave_seek_powerup, seek_powerup_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_behave_trigger, trigger_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_behave_punch_bomb, punch_bomb_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
