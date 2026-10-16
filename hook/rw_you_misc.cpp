// bmport -- rewrites from you.c (see you_lib.h), the bookkeeping: the per-frame driver (you_update_all), the
// lifecycle (init / free / round reset / start shuffle / control setup), counts and results, cell queries,
// control get / set / cycle / conflicts, teams, the network setters and the campaign AI-slot helpers.
//
// Every call to another game function goes through its original address (you.c's own ones too). rand() is the
// game's, in the original's order and number. EAX at each return is what the original leaves there (worked out
// per path below; a loop that walks an index and a player pointer together and runs off the end leaves
// players + 9*0x98 = 0x46211c, an index-only loop its last index).
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "you_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline you_player* player_(int32_t i) { return (you_player*)(u(you_players) + (uint32_t)i * YOU_REC_SIZE); }
inline int32_t val_(uint32_t n) { return (int32_t)watcall(game::value_get_addr, n); }
inline int32_t rand_() { return (int32_t)watcall(game::rand_addr); }
// alive for the winner tests: (lives > 0 || state != 0) && !dying
inline bool standing_(const you_player* p) { return (p->lives != 0 || p->state != 0) && p->dying == 0; }

// ---- you_update_all 0x420f07 -------------------------------------------------------------------------------------
// you_freeze_ms / you_show_index_ms: > 0 -> -= frame_ms; < 0 -> 0. Zero the per-frame counters; joy_poll. For
// i < 10: player_update(p); !demo && goldman: team play -> ((team ? 2 : 0) == winner && state) -> sparkle; else
// (winner == i && state) -> sparkle. control != 0 -> score text at (value 0x73 + i/2, value 0x71 + (i & 1)):
// sprintf(buf, msg 0x25, points, kills); graf_print(window, buf, 0x5a, sx; sy, colour(i), text_colour(i)) (text
// colour called first); state == 0 -> the "xxx" frame there. Then the "last frame" copies, you_teams_alive, and
// effect_anim_update (EAX = its). NO_SHADOW: player_update plays sounds; reads the joysticks.
uint32_t you_update_all_() {
    if (you_freeze_ms > 0) you_freeze_ms -= world_frame_ms;
    if (you_freeze_ms < 0) you_freeze_ms = 0;
    if (you_show_index_ms > 0) you_show_index_ms -= world_frame_ms;
    if (you_show_index_ms < 0) you_show_index_ms = 0;
    you_in_play_count = 0;
    you_alive_count_now = 0;
    you_team_in_play[0] = 0;
    you_team_in_play[1] = 0;
    you_team_alive[0] = 0;
    you_team_alive[1] = 0;
    watcall(game::joy_poll_addr);
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        you_player* p = player_(i);
        watcall(game::player_update_addr, u(p), u(you_players));
        if (you_demo_mode == 0 && you_opt_goldman != 0) {
            if (you_opt_team_play != 0) {
                const int32_t side = player_(i)->team ? 2 : 0;
                if (you_goldman_winner == side && player_(i)->state != 0)
                    watcall(game::you_spawn_sparkle_addr, u(player_(i)), u(you_players));
            } else if (you_goldman_winner == i && player_(i)->state != 0) {
                watcall(game::you_spawn_sparkle_addr, u(player_(i)), u(you_players));
            }
        }
        if (player_(i)->control == 0) continue;
        const int32_t sx = val_(YOU_VAL_SCORE_X + (uint32_t)(i / 2));
        const int32_t sy = val_(YOU_VAL_SCORE_Y + (uint32_t)(i & 1));
        char buf[0x64];   // [ebp-0x74]
        {
            const uint32_t msg = watcall(game::misc_get_message_addr, YOU_MSG_SCORE);
            const uint32_t args[4] = {u(buf), msg, (uint32_t)(int32_t)player_(i)->points,
                                      (uint32_t)(int32_t)player_(i)->kills};
            cdecl_call(game::sprintf_addr, 4, args);
        }
        const uint32_t tcol = watcall(game::graf_player_text_color_addr, (uint32_t)i);
        const uint32_t col = watcall(game::graf_player_color_addr, (uint32_t)i);
        {
            const uint32_t args[3] = {(uint32_t)sy, col, tcol};
            watcall_stack(game::graf_print_addr, 3, args, (uint32_t)you_main_window, u(buf), YOU_SCORE_TEXT_FLAGS,
                          (uint32_t)sx);
        }
        if (player_(i)->state == 0) {
            const uint32_t seq = watcall(game::ani_find_sequence_addr, 0x45a25a);   // "xxx"
            const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, seq, 0);
            watcall(game::graf_queue_frame_addr, (uint32_t)sx, (uint32_t)sy, frame, (uint32_t)sx);
        }
    }
    you_in_play_last = you_in_play_count;
    you_alive_count_last = you_alive_count_now;
    you_teams_alive = 0;
    if (you_team_alive[0] != 0) ++you_teams_alive;
    if (you_team_alive[1] != 0) ++you_teams_alive;
    return watcall(game::effect_anim_update_addr, (uint32_t)you_alive_count_now);
}

// ---- you_clear_controls 0x421198 ---------------------------------------------------------------------------------
// Every player: control = num = 0. EAX 0x46211c.
uint32_t you_clear_controls_() {
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        player_(i)->control = 0;
        player_(i)->control_num = 0;
    }
    return you_loop_last_player;
}

// ---- you_clear_network_controls 0x4211e7 -------------------------------------------------------------------------
// control == 4 -> control = num = 0. EAX 0x46211c.
uint32_t you_clear_network_controls_() {
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        you_player* p = player_(i);
        if (p->control == YOU_CTRL_NET) {
            p->control = 0;
            p->control_num = 0;
        }
    }
    return you_loop_last_player;
}

// ---- you_assign_default_controls 0x42123f ------------------------------------------------------------------------
// n = 0; kb_taken = opt_assign_keyboards ? 0 : 1; joy = 0. Each player with control 0: joy_is_connected(joy) ->
// joystick joy, ++n; else kb_taken -> (i == 1 -> AI); ++n; else keyboard set 0, kb_taken = 1, ++n. ++joy (only
// for players that were off). EAX = n.
uint32_t you_assign_default_controls_() {
    int32_t n = 0;
    int32_t kb_taken = you_opt_assign_keyboards != 0 ? 0 : 1;
    int32_t joy = 0;
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        you_player* p = player_(i);
        if (p->control != 0) continue;
        if (watcall(game::joy_is_connected_addr, (uint32_t)joy) != 0) {
            p->control = YOU_CTRL_JOYSTICK;
            p->control_num = (uint8_t)joy;
            ++n;
        } else if (kb_taken != 0) {
            if (i == 1) p->control = YOU_CTRL_AI;
            ++n;
        } else {
            kb_taken = 1;
            p->control = YOU_CTRL_KEYBOARD;
            p->control_num = 0;
            ++n;
        }
        ++joy;
    }
    return (uint32_t)n;
}

// ---- you_free 0x421319 -------------------------------------------------------------------------------------------
// sparkles -> mem_free (line 0x725), = 0. tables -> each non-null table mem_free (0x72c), = 0; the array
// mem_free (0x730), = 0. EAX: the last mem_free's, or the entry EAX when both pointers were null. (ECX into the
// table frees is i * 4 -- mem_free keeps it; passed as the original has it.)
uint32_t you_free_(uint32_t eax, uint32_t ecx) {
    if (u(effect_sparkles) != 0) {
        eax = watcall(game::mem_free_addr, u(effect_sparkles), YOU_FILE_TAG, YOU_LINE_FREE_SPARKLES, ecx);
        effect_sparkles = 0;
    }
    if (u(you_player_tables) != 0) {
        for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
            if (u(you_player_tables[i]) == 0) continue;
            ecx = (uint32_t)i << 2;
            watcall(game::mem_free_addr, u(you_player_tables[i]), YOU_FILE_TAG, YOU_LINE_FREE_TABLE, ecx);
            you_player_tables[i] = 0;
        }
        eax = watcall(game::mem_free_addr, u(you_player_tables), YOU_FILE_TAG, YOU_LINE_FREE_TABLES, ecx);
        you_player_tables = 0;
    }
    return eax;
}

// ---- you_init 0x4213e0 -------------------------------------------------------------------------------------------
// joy_poll; you_clear_controls; you_assign_default_controls; tables = mem_calloc(4, 10) (line 0x73d); each table
// = mem_calloc(8, 0x1e) (0x73f); team = i & 1 for every player; sparkles = mem_calloc(0x64, 0x10) (0x749);
// misc_register_deinit(you_free) (EAX = its). Results unchecked. NO_SHADOW: registers an exit handler.
uint32_t you_init_() {
    watcall(game::joy_poll_addr);
    watcall(game::you_clear_controls_addr);
    watcall(game::you_assign_default_controls_addr);
    you_player_tables = (you_lag_entry**)watcall(game::mem_calloc_addr, 4, YOU_COUNT, YOU_FILE_TAG,
                                                 YOU_LINE_CALLOC_TABLES);
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        const uint32_t t = watcall(game::mem_calloc_addr, YOU_TABLE_ENTRY, YOU_TABLE_LEN, YOU_FILE_TAG,
                                   YOU_LINE_CALLOC_TABLE);
        you_player_tables[i] = (you_lag_entry*)t;
    }
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) player_(i)->team = (uint8_t)(i & 1);
    effect_sparkles = (world_sparkle*)watcall(game::mem_calloc_addr, 0x64, 0x10, YOU_FILE_TAG,
                                              YOU_LINE_CALLOC_SPARKLES);
    return watcall(game::misc_register_deinit_addr, game::you_free_addr);
}

// ---- you_reset_round 0x4214bc ------------------------------------------------------------------------------------
// Every table entry = {0, -1}. Each player: state = 0; c/r = start x/y[i]; while c < 0: c += arena_w; while r <
// 0: r += arena_h (never ends with w / h <= 0 -- kept); c >= w -> w - 1; r >= h -> h - 1; spawn = col/row_to_px;
// spawned = triggers_used = 0; action = action_frame = 0; dir = 2; invuln = 0; lives = 1; colour = team play ?
// (team ? 2 : 0) : i; index = i; net1_set_player_state(i, 1, spawn_x, spawn_y - 1; dir, 0); fuse = value 0x29;
// speed = value 0x2a; powers[k] = value 0x32 + k; pickups = 0; goldman -> r = roulette_get_result() (per player);
// 0 <= r < 15 && ((team play ? (team ? 2 : 0) : i) == goldman_winner) -> ++powers[r]; you_cure_diseases(p).
// Then freeze = value 0x1e * mspf; show_index = value 0x20 * mspf (EAX = that).
uint32_t you_reset_round_() {
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        you_lag_entry* t = you_player_tables[i];
        for (int32_t j = 0; j < (int32_t)YOU_TABLE_LEN; j++, t++) {
            t->age_ms = 0;
            t->dir = -1;
        }
    }
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        you_player* p = player_(i);
        p->state = 0;
        int32_t c = you_start_x[i];
        int32_t r = you_start_y[i];
        while (c < 0) c = (int32_t)((uint32_t)c + (uint32_t)map_arena_w);
        while (r < 0) r = (int32_t)((uint32_t)r + (uint32_t)map_arena_h);
        if (c >= map_arena_w) c = map_arena_w - 1;
        if (r >= map_arena_h) r = map_arena_h - 1;
        p->spawn_x = (int32_t)watcall(game::map_col_to_px_addr, (uint32_t)c);
        p->spawn_y = (int32_t)watcall(game::map_row_to_px_addr, (uint32_t)r);
        p->spawned = 0;
        p->triggers_used = 0;
        p->action = 0;
        p->action_frame = 0;
        p->dir = 2;
        p->invuln_ms = 0;
        p->lives = 1;
        if (you_opt_team_play != 0) p->color = p->team != 0 ? 2 : 0;
        else p->color = (uint8_t)i;
        p->index = (int16_t)i;
        {
            const uint32_t args[2] = {(uint32_t)(int32_t)p->dir, 0};
            watcall_stack(game::net1_set_player_state_addr, 2, args, (uint32_t)i, 1, (uint32_t)p->spawn_x,
                          (uint32_t)(p->spawn_y - 1));
        }
        p->fuse_frames = (int16_t)val_(YOU_VAL_FUSE_FRAMES);
        p->speed = val_(YOU_VAL_SPEED);
        for (int32_t k = 0; k < (int32_t)YOU_POWER_SLOTS; k++) p->powers[k] = (uint8_t)val_(YOU_VAL_START_POWER + k);
        p->pickups = 0;
        if (you_opt_goldman != 0) {
            const int32_t g = (int32_t)watcall(game::roulette_get_result_addr);
            if (g >= 0 && g < 15) {
                if (you_opt_team_play != 0) {
                    const int32_t side = p->team != 0 ? 2 : 0;
                    if (side == you_goldman_winner) ++p->powers[g];
                } else if (i == you_goldman_winner) {
                    ++p->powers[g];
                }
            }
        }
        watcall(game::you_cure_diseases_addr, u(p));
    }
    you_freeze_ms = (int32_t)((uint32_t)val_(YOU_VAL_FREEZE_FRAMES) * (uint32_t)world_ms_per_frame);
    you_show_index_ms = (int32_t)((uint32_t)val_(YOU_VAL_SHOW_INDEX_FRAMES) * (uint32_t)world_ms_per_frame);
    return (uint32_t)you_show_index_ms;
}

// ---- you_shuffle_start_positions 0x421793 ------------------------------------------------------------------------
// kface = -1; every player points = kills = 0; opt_random_start -> 200 x { a = rand() % 10; b = rand() % 10;
// a != b -> xor-swap start_x[a]/[b], then start_y }. EAX 199 (random) or 0x46211c. 400 rands or none.
uint32_t you_shuffle_start_positions_() {
    you_kface_player = -1;
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        player_(i)->points = 0;
        player_(i)->kills = 0;
    }
    if (you_opt_random_start == 0) return you_loop_last_player;
    int32_t* sx = you_start_x;
    int32_t* sy = you_start_y;
    for (int32_t n = 0; n < 200; n++) {
        const int32_t a = rand_() % 10;
        const int32_t b = rand_() % 10;
        if (a == b) continue;
        sx[a] ^= sx[b];
        sx[b] ^= sx[a];
        sx[a] ^= sx[b];
        sy[a] ^= sy[b];
        sy[b] ^= sy[a];
        sy[a] ^= sy[b];
    }
    return 199;
}

// ---- you_count_active 0x4218e7: players with control != 0. -------------------------------------------------------
uint32_t you_count_active_() {
    int32_t n = 0;
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++)
        if (player_(i)->control != 0) ++n;
    return (uint32_t)n;
}

// ---- you_get_alive_humans 0x421947: you_in_play_last (players -- or teams -- in play last frame, AI too). ------
uint32_t you_get_alive_humans_() { return (uint32_t)you_in_play_last; }

// ---- you_get_alive_count 0x421969: campaign ? 2 : team play ? you_teams_alive : you_alive_count_last. ------------
uint32_t you_get_alive_count_() {
    if (you_campaign_active != 0) return 2;
    if (you_opt_team_play != 0) return (uint32_t)you_teams_alive;
    return (uint32_t)you_alive_count_last;
}

// ---- you_find_winner 0x4219b0 ------------------------------------------------------------------------------------
// clock_expired() -> DRAW. Else the first player with control != 0 and standing: buf -> sprintf(buf, team play ?
// msg 0x22 with team + 1 : msg 0x21 with i + 1); EAX = team play ? team : i. None -> DRAW: buf -> strcpy(buf,
// msg 0x20); EAX -1.
uint32_t you_find_winner_(uint32_t buf) {
    if (watcall(game::clock_expired_addr, buf) == 0) {
        for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
            you_player* p = player_(i);
            if (p->control == 0) continue;
            if (!standing_(p)) continue;
            if (buf != 0) {
                uint32_t n, msg;
                if (you_opt_team_play != 0) {
                    n = (uint32_t)p->team + 1;
                    msg = watcall(game::misc_get_message_addr, YOU_MSG_TEAM_WINS);
                } else {
                    n = (uint32_t)i + 1;
                    msg = watcall(game::misc_get_message_addr, YOU_MSG_PLAYER_WINS);
                }
                const uint32_t args[3] = {buf, msg, n};
                cdecl_call(game::sprintf_addr, 3, args);
            }
            if (you_opt_team_play != 0) return (uint32_t)p->team;
            return (uint32_t)i;
        }
    }
    if (buf != 0) {
        const uint32_t msg = watcall(game::misc_get_message_addr, YOU_MSG_DRAW);
        watcall(game::strcpy_addr, buf, msg, buf);
    }
    return 0xffffffffu;
}

// ---- you_get_points 0x421ac8 / you_get_kills 0x421b0f: 0..9 ? the word (sign-extended) : -1. ---------------------
uint32_t you_get_points_(int32_t i) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return 0xffffffffu;
    return (uint32_t)(int32_t)player_(i)->points;
}
uint32_t you_get_kills_(int32_t i) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return 0xffffffffu;
    return (uint32_t)(int32_t)player_(i)->kills;
}

// ---- you_award_winner 0x421b56 -----------------------------------------------------------------------------------
// clock_expired() -> EAX = its. The first player with control != 0 and standing: gnw_debug_print("*** player %u
// gets %u points\n", i, points); points (word) += points; team play -> every other q with control != 0 and the
// same team byte: gnw_debug_print("copied to player %u\n", j); q->points = p->points (EAX 0x46211c); else EAX =
// points. No winner: EAX 0x46211c.
uint32_t you_award_winner_(uint32_t points) {
    const uint32_t ex = watcall(game::clock_expired_addr, points);
    if (ex != 0) return ex;
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        you_player* p = player_(i);
        if (p->control == 0) continue;
        if (!standing_(p)) continue;
        {
            const uint32_t args[3] = {0x45a264, (uint32_t)i, points};
            cdecl_call(game::gnw_debug_print_addr, 3, args);
        }
        p->points = (int16_t)(p->points + (int16_t)points);
        if (you_opt_team_play == 0) return points;
        for (int32_t j = 0; j < (int32_t)YOU_COUNT; j++) {
            you_player* q = player_(j);
            if (q->control == 0) continue;
            if (q == p) continue;
            if (p->team != q->team) continue;
            const uint32_t args[2] = {0x45a282, (uint32_t)j};
            cdecl_call(game::gnw_debug_print_addr, 2, args);
            q->points = p->points;
        }
        return you_loop_last_player;
    }
    return you_loop_last_player;
}

// ---- you_add_points 0x421c71: 0..9 -> points (word) += n, EAX n; else EAX i. -------------------------------------
uint32_t you_add_points_(int32_t i, uint32_t n) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return (uint32_t)i;
    you_player* p = player_(i);
    p->points = (int16_t)(p->points + (int16_t)n);
    return n;
}

// ---- you_player_at_cell 0x421cb5 / you_local_player_at_cell 0x421d3f ---------------------------------------------
// The first player with state != 0, !dying (local: control != 4), px_to_col(x) == col and (only then)
// px_to_row(y) == row; else 0.
uint32_t player_at_cell_(int32_t col, int32_t row, uint32_t ebx, uint32_t ecx, bool local) {
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        you_player* p = player_(i);
        if (p->state == 0 || p->dying != 0) continue;
        if (local && p->control == YOU_CTRL_NET) continue;
        if ((int32_t)watcall(game::map_px_to_col_addr, (uint32_t)p->x, (uint32_t)row, ebx, ecx) != col) continue;
        if ((int32_t)watcall(game::map_px_to_row_addr, (uint32_t)p->y, (uint32_t)row, ebx, ecx) != row) continue;
        return u(p);
    }
    return 0;
}

// ---- you_get_control 0x421dd2 ------------------------------------------------------------------------------------
// 0..9: type -> *type = control; num -> *num = num. EAX: num ptr if num, else type ptr if type, else i * 0x98;
// out of range: EAX = i (nothing written).
uint32_t you_get_control_(int32_t i, uint32_t type, uint32_t num) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return (uint32_t)i;
    you_player* p = player_(i);
    uint32_t eax = (uint32_t)i * YOU_REC_SIZE;
    if (type != 0) {
        *(uint32_t*)type = p->control;
        eax = type;
    }
    if (num != 0) {
        *(uint32_t*)num = p->control_num;
        eax = num;
    }
    return eax;
}

// ---- you_set_control 0x421e33 ------------------------------------------------------------------------------------
// 0..9: control = (byte)type, num = (byte)num; EAX = (p & ~0xff) | (uint8)num. Out of range: EAX = i.
uint32_t you_set_control_(int32_t i, uint32_t type, uint32_t num) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return (uint32_t)i;
    you_player* p = player_(i);
    p->control = (uint8_t)type;
    p->control_num = (uint8_t)num;
    return (u(p) & ~0xffu) | (num & 0xffu);
}

// ---- you_cycle_control 0x421e80 ----------------------------------------------------------------------------------
// Out of range: EAX i. AGAIN: AI -> keyboard 0 (EAX p). Keyboard -> ++num; num < 2 -> EAX p; else num = 0xff,
// joystick, and on into the joystick case: ++num; joy_is_connected(num) -> EAX = its; else off (EAX p). Other ->
// ++control; == 1 && (net1_get_mode() == 1 || campaign) -> AGAIN; > 3 -> 0; == 3 -> num = 0; EAX p.
uint32_t you_cycle_control_(int32_t i) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return (uint32_t)i;
    for (;;) {
        you_player* p = player_(i);
        if (p->control == YOU_CTRL_AI) {
            ++p->control;
            p->control_num = 0;
            return u(p);
        }
        if (p->control == YOU_CTRL_KEYBOARD) {
            ++p->control_num;
            if (p->control_num < 2) return u(p);
            p->control_num = 0xff;
            p->control = YOU_CTRL_JOYSTICK;
        }
        if (p->control == YOU_CTRL_JOYSTICK) {
            ++p->control_num;
            const uint32_t r = watcall(game::joy_is_connected_addr, p->control_num, u(p));
            if (r != 0) return r;
            p->control_num = 0;
            p->control = 0;
            return u(p);
        }
        ++p->control;
        if (p->control == YOU_CTRL_AI) {
            if (watcall(game::net1_get_mode_addr) == WORLD_NET_CLIENT) continue;
            if (you_campaign_active != 0) continue;
        }
        if (p->control > YOU_CTRL_JOYSTICK) p->control = 0;
        if (p->control == YOU_CTRL_JOYSTICK) p->control_num = 0;
        return u(p);
    }
}

// Both conflict functions: p_i takes part when its control is not off / AI / network, j != i, same control and num.
inline bool conflict_(const you_player* p, const you_player* q, int32_t i, int32_t j) {
    if (p->control == 0 || p->control == YOU_CTRL_AI || p->control == YOU_CTRL_NET) return false;
    if (j == i) return false;
    return p->control == q->control && p->control_num == q->control_num;
}

// ---- you_count_control_conflicts 0x422085: pairs (i, j) in conflict (each pair counted twice). EAX n. ------------
uint32_t you_count_control_conflicts_() {
    int32_t n = 0;
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++)
        for (int32_t j = 0; j < (int32_t)YOU_COUNT; j++)
            if (conflict_(player_(i), player_(j), i, j)) ++n;
    return (uint32_t)n;
}

// ---- you_resolve_control_conflicts 0x422154 ----------------------------------------------------------------------
// do { n = 0; for i, for j: conflict -> net1_send_player_intype(j, 0, 0); p_j->control = num = 0; ++n } while n.
// EAX 0x46211c.
uint32_t you_resolve_control_conflicts_(uint32_t ecx) {
    int32_t n;
    do {
        n = 0;
        for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
            for (int32_t j = 0; j < (int32_t)YOU_COUNT; j++) {
                you_player* q = player_(j);
                if (!conflict_(player_(i), q, i, j)) continue;
                watcall(game::net1_send_player_intype_addr, (uint32_t)j, 0, 0, ecx);
                q->control = 0;
                q->control_num = 0;
                ++n;
            }
        }
    } while (n != 0);
    return you_loop_last_player;
}

// ---- you_count_sides 0x42223e ------------------------------------------------------------------------------------
// Players with control != 0; team play: distinct team bytes among them, through a local int seen[2] at [ebp-0x18]
// indexed by the UNCHECKED team (`seen[team] == 0 -> seen[team] = 1, ++count`). The frame is emulated: team 2 is
// the loop index [ebp-0x10] (0 only for player 0: it becomes 1, so the pointer lags one record behind the index
// and players 1..8 are visited), team 3 the count [ebp-0xc] (0 -> 1, then ++ -> 2), team 4 the pointer [ebp-8]
// (never 0), team 5 the result slot [ebp-4] (UNINITIALISED in the original: taken as 0 here), team 6 the saved
// EBP (never 0), 7 / 8 the saved EDI / ESI (unknown here: taken as non-zero), 9 / 10 / 11 the saved EDX / ECX /
// EBX (the entry values: a 0 there counts once, but the original's write of 1 -- restored into the caller's
// register -- is not reproduced), 12 the return address (never 0), 13+ the caller's stack from the first stack
// argument slot on (read and written for real, as the original does).
uint32_t you_count_sides_(const WatcomArgs& a) {
    // [ebp-0x18] seen0, [ebp-0x14] seen1, [ebp-0x10] i, [ebp-0xc] count, [ebp-8] p, [ebp-4] result,
    // [ebp] ebp, [ebp+4] edi, [ebp+8] esi, [ebp+0xc] edx, [ebp+0x10] ecx, [ebp+0x14] ebx, [ebp+0x18] return
    uint32_t fr[13] = {0, 0, 0, 0, 0, 0 /* uninitialised in the original */, 1, 1, 1, a.edx, a.ecx, a.ebx, 1};
    uint32_t* const caller = (uint32_t*)a.stack;
    for (fr[2] = 0, fr[4] = u(you_players); (int32_t)fr[2] < (int32_t)YOU_COUNT; fr[2]++, fr[4] += YOU_REC_SIZE) {
        const you_player* p = (const you_player*)fr[4];
        if (p->control == 0) continue;
        if (you_opt_team_play != 0) {
            const uint32_t t = p->team;
            uint32_t* slot = t < 13 ? &fr[t] : &caller[t - 13];
            if (*slot == 0) {
                *slot = 1;
                ++fr[3];
            }
        } else {
            ++fr[3];
        }
    }
    return fr[3];
}

// ---- you_drop_network_player 0x4222e8 (NO range check) -----------------------------------------------------------
// opt_lost_net_revert_ai && control == 4 -> net1_get_mode() == 2 -> AI, num 0 (EAX p); else nothing (EAX mode).
// Otherwise state = 0, control = 0 (EAX p).
uint32_t you_drop_network_player_(int32_t i) {
    you_player* p = player_(i);
    if (you_opt_lost_net_revert_ai != 0 && p->control == YOU_CTRL_NET) {
        const uint32_t mode = watcall(game::net1_get_mode_addr, (uint32_t)i * YOU_REC_SIZE, u(p));
        if (mode != WORLD_NET_HOST) return mode;
        p->control = YOU_CTRL_AI;
        p->control_num = 0;
        return u(p);
    }
    p->state = 0;
    p->control = 0;
    return u(p);
}

// ---- you_cell_clear_of_players 0x422351 --------------------------------------------------------------------------
// All 10 records (no state / control test): abs(col - px_to_col(x)) + abs(row - px_to_row(y)) <= dist -> EAX 0
// (calls: px_to_col, abs, px_to_row, abs). None -> 1.
uint32_t you_cell_clear_of_players_(int32_t col, int32_t row, int32_t dist, uint32_t ecx) {
    uint32_t edx = (uint32_t)row;
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        you_player* p = player_(i);
        const int32_t c = (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)p->x, edx, (uint32_t)dist, ecx);
        const int32_t dc = (int32_t)watcall(game::abs_addr, (uint32_t)col - (uint32_t)c, (uint32_t)col - (uint32_t)c, (uint32_t)dist,
                                            ecx);
        const int32_t r = (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)p->y, (uint32_t)dc, (uint32_t)dist,
                                           ecx);
        const int32_t dr = (int32_t)watcall(game::abs_addr, (uint32_t)row - (uint32_t)r, (uint32_t)dc, (uint32_t)row - (uint32_t)r,
                                            ecx);
        const int32_t sum = (int32_t)((uint32_t)dc + (uint32_t)dr);
        edx = (uint32_t)sum;
        if (sum <= dist) return 0;
    }
    return 1;
}

// ---- you_get_team 0x4223e7: 0..9 ? team byte : 0. ----------------------------------------------------------------
uint32_t you_get_team_(int32_t i) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return 0;
    return player_(i)->team;
}

// ---- you_set_team 0x422437: 0..9 -> team = (byte)t (unchecked: >= 2 indexes past the 2-entry team arrays
// later), EAX (p & ~0xff) | (uint8)t; else EAX i. ----------------------------------------------------------------
uint32_t you_set_team_(int32_t i, uint32_t t) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return (uint32_t)i;
    you_player* p = player_(i);
    p->team = (uint8_t)t;
    return (u(p) & ~0xffu) | (t & 0xffu);
}

// ---- you_no_humans 0x42247a: 0 if any control is not 0 / 1, else 1. ---------------------------------------------
uint32_t you_no_humans_() {
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        const uint8_t c = player_(i)->control;
        if (c != 0 && c != YOU_CTRL_AI) return 0;
    }
    return 1;
}

// ---- players_save_controls 0x4224e2: saved control / num (dwords) per player; saved team play = opt (EAX it). -----
uint32_t players_save_controls_() {
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        you_saved_control[i] = player_(i)->control;
        you_saved_num[i] = player_(i)->control_num;
    }
    you_saved_team_play = you_opt_team_play;
    return (uint32_t)you_saved_team_play;
}

// ---- players_restore_controls 0x422552: the reverse (low bytes back); opt_team_play = saved (EAX it). ------------
uint32_t players_restore_controls_() {
    for (int32_t i = 0; i < (int32_t)YOU_COUNT; i++) {
        player_(i)->control = (uint8_t)you_saved_control[i];
        player_(i)->control_num = (uint8_t)you_saved_num[i];
    }
    you_opt_team_play = you_saved_team_play;
    return (uint32_t)you_opt_team_play;
}

// ---- player_set_field_6a 0x4225be (points) / player_set_field_6c 0x422602 (kills) --------------------------------
// The network score setters: 0..9 -> points / kills = (word)v, EAX v; else EAX i.
uint32_t player_set_field_6a_(int32_t i, uint32_t v) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return (uint32_t)i;
    player_(i)->points = (int16_t)v;
    return v;
}
uint32_t player_set_field_6c_(int32_t i, uint32_t v) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return (uint32_t)i;
    player_(i)->kills = (int16_t)v;
    return v;
}

// ---- player_set_name 0x422646 (really: SET POWERS, net1_on_player_powers) ----------------------------------------
// 0..9 -> memcpy(p->powers, src, 15) (EAX = memcpy's); else EAX i.
uint32_t player_set_name_(int32_t i, uint32_t src, uint32_t ecx) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return (uint32_t)i;
    return watcall(game::memcpy_addr, u(player_(i)->powers), src, YOU_POWER_SLOTS, ecx);
}

// ---- player_set_net_info 0x422693 (really: SET THE DISEASE STATE, net1_on_player_disease) ------------------------
// 0..9 -> disease_ms = ms; disease_len_ms = len; memcpy(p->diseases, src, 14) (EAX = memcpy's); else EAX i.
uint32_t player_set_net_info_(int32_t i, uint32_t ms, uint32_t len, uint32_t src) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return (uint32_t)i;
    you_player* p = player_(i);
    p->disease_ms = (int32_t)ms;
    p->disease_len_ms = (int32_t)len;
    return watcall(game::memcpy_addr, u(p->diseases), src, YOU_DIS_SLOTS, src);
}

// ---- player_set_watched 0x4226f6 (really: set kface_player, the player drawn with the kface head) --------------
// kface_player = i; EAX i.
uint32_t player_set_watched_(uint32_t i) {
    you_kface_player = (int32_t)i;
    return i;
}

// ---- player_pick_random_target 0x422718 --------------------------------------------------------------------------
// k = rand() % 10; 10 x (k wraps 10 -> 0): q != self, control not 0 / 1 (humans and network), state != 0,
// !dying: team play ? (other team -> EAX q) : EAX q. Then the same from a new rand() % 10 allowing AI
// (control != 0). None: EAX 0. rand: 1 or 2.
uint32_t player_pick_random_target_(const you_player* self) {
    for (int pass = 0; pass < 2; pass++) {
        int32_t k = rand_() % 10;
        for (int32_t n = 0; n < 10; n++, k++) {
            if (k >= 10) k -= 10;
            you_player* q = player_(k);
            if (q == self) continue;
            if (q->control == 0) continue;
            if (pass == 0 && q->control == YOU_CTRL_AI) continue;
            if (q->state == 0) continue;
            if (q->dying != 0) continue;
            if (you_opt_team_play != 0) {
                if (self->team != q->team) return u(q);
                continue;
            }
            return u(q);
        }
    }
    return 0;
}

// ---- player_release_ai_slot 0x42288c (NO range check): control == 1 -> 0. EAX i * 0x98. --------------------------
uint32_t player_release_ai_slot_(int32_t i) {
    you_player* p = player_(i);
    if (p->control == YOU_CTRL_AI) p->control = 0;
    return (uint32_t)i * YOU_REC_SIZE;
}

// ---- player_is_active_alive 0x4228c4: 0..9 && control != 0 && state != 0 -> 1, else 0. --------------------------
uint32_t player_is_active_alive_(int32_t i) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return 0;
    const you_player* p = player_(i);
    if (p->control == 0) return 0;
    return p->state != 0 ? 1 : 0;
}

// ---- player_reserve_ai_slot 0x422928 -----------------------------------------------------------------------------
// up to 100 x { k = rand() % 10; control == 0 -> AI (num untouched), EAX p, stop }. All taken: EAX 99.
uint32_t player_reserve_ai_slot_() {
    for (int32_t n = 0; n < 100; n++) {
        you_player* p = player_(rand_() % 10);
        if (p->control == 0) {
            p->control = YOU_CTRL_AI;
            return u(p);
        }
    }
    return 99;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(update_all) { (void)a; return you_update_all_(); }
ADAPTER(clear_controls) { (void)a; return you_clear_controls_(); }
ADAPTER(clear_network_controls) { (void)a; return you_clear_network_controls_(); }
ADAPTER(assign_default_controls) { (void)a; return you_assign_default_controls_(); }
ADAPTER(free) { return you_free_(a.eax, a.ecx); }
ADAPTER(init) { (void)a; return you_init_(); }
ADAPTER(reset_round) { (void)a; return you_reset_round_(); }
ADAPTER(shuffle_start_positions) { (void)a; return you_shuffle_start_positions_(); }
ADAPTER(count_active) { (void)a; return you_count_active_(); }
ADAPTER(get_alive_humans) { (void)a; return you_get_alive_humans_(); }
ADAPTER(get_alive_count) { (void)a; return you_get_alive_count_(); }
ADAPTER(find_winner) { return you_find_winner_(a.eax); }
ADAPTER(get_points) { return you_get_points_((int32_t)a.eax); }
ADAPTER(get_kills) { return you_get_kills_((int32_t)a.eax); }
ADAPTER(award_winner) { return you_award_winner_(a.eax); }
ADAPTER(add_points) { return you_add_points_((int32_t)a.eax, a.edx); }
ADAPTER(player_at_cell) { return player_at_cell_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx, false); }
ADAPTER(local_player_at_cell) { return player_at_cell_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx, true); }
ADAPTER(get_control) { return you_get_control_((int32_t)a.eax, a.edx, a.ebx); }
ADAPTER(set_control) { return you_set_control_((int32_t)a.eax, a.edx, a.ebx); }
ADAPTER(cycle_control) { return you_cycle_control_((int32_t)a.eax); }
ADAPTER(count_control_conflicts) { (void)a; return you_count_control_conflicts_(); }
ADAPTER(resolve_control_conflicts) { return you_resolve_control_conflicts_(a.ecx); }
ADAPTER(count_sides) { return you_count_sides_(a); }
ADAPTER(drop_network_player) { return you_drop_network_player_((int32_t)a.eax); }
ADAPTER(cell_clear_of_players) { return you_cell_clear_of_players_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx); }
ADAPTER(get_team) { return you_get_team_((int32_t)a.eax); }
ADAPTER(set_team) { return you_set_team_((int32_t)a.eax, a.edx); }
ADAPTER(no_humans) { (void)a; return you_no_humans_(); }
ADAPTER(save_controls) { (void)a; return players_save_controls_(); }
ADAPTER(restore_controls) { (void)a; return players_restore_controls_(); }
ADAPTER(set_field_6a) { return player_set_field_6a_((int32_t)a.eax, a.edx); }
ADAPTER(set_field_6c) { return player_set_field_6c_((int32_t)a.eax, a.edx); }
ADAPTER(set_name) { return player_set_name_((int32_t)a.eax, a.edx, a.ecx); }
ADAPTER(set_net_info) { return player_set_net_info_((int32_t)a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(set_watched) { return player_set_watched_(a.eax); }
ADAPTER(pick_random_target) { return player_pick_random_target_((const you_player*)a.eax); }
ADAPTER(release_ai_slot) { return player_release_ai_slot_((int32_t)a.eax); }
ADAPTER(is_active_alive) { return player_is_active_alive_((int32_t)a.eax); }
ADAPTER(reserve_ai_slot) { (void)a; return player_reserve_ai_slot_(); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_winner_buf(const WatcomArgs& a, PortRegion* r, int max) {   // the caller's text buffer
    if (max < 1 || a.eax == 0) return 0;
    r[0] = {(void*)a.eax, 0x100};
    return 1;
}
static int fp_control_out(const WatcomArgs& a, PortRegion* r, int max) {  // *type, *num (0..9 only)
    if ((int32_t)a.eax < 0 || (int32_t)a.eax >= (int32_t)YOU_COUNT) return 0;
    int n = 0;
    if (a.edx != 0 && n < max) r[n++] = {(void*)a.edx, 4};
    if (a.ebx != 0 && n < max) r[n++] = {(void*)a.ebx, 4};
    return n;
}
static int fp_record(const WatcomArgs& a, PortRegion* r, int max) {       // players[i] for an unchecked i
    if (max < 1) return 0;
    r[0] = {(void*)(u(you_players) + a.eax * YOU_REC_SIZE), 0x14};
    return 1;
}

PORT_FN(you_update_all, update_all_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_clear_controls, clear_controls_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_clear_network_controls, clear_network_controls_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_assign_default_controls, assign_default_controls_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_free, free_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_init, init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_reset_round, reset_round_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_shuffle_start_positions, shuffle_start_positions_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_count_active, count_active_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_get_alive_humans, get_alive_humans_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_get_alive_count, get_alive_count_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_find_winner, find_winner_in, 0, fp_winner_buf, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_get_points, get_points_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_get_kills, get_kills_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_award_winner, award_winner_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_add_points, add_points_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(you_player_at_cell, player_at_cell_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(you_local_player_at_cell, local_player_at_cell_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(you_get_control, get_control_in, 0, fp_control_out, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(you_set_control, set_control_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(you_cycle_control, cycle_control_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_count_control_conflicts, count_control_conflicts_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_resolve_control_conflicts, resolve_control_conflicts_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_count_sides, count_sides_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_drop_network_player, drop_network_player_in, 0, fp_record, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_cell_clear_of_players, cell_clear_of_players_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(you_get_team, get_team_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_set_team, set_team_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(you_no_humans, no_humans_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(players_save_controls, save_controls_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(players_restore_controls, restore_controls_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(player_set_field_6a, set_field_6a_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(player_set_field_6c, set_field_6c_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(player_set_name, set_name_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(player_set_net_info, set_net_info_in, 0, 0, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(player_set_watched, set_watched_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(player_pick_random_target, pick_random_target_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(player_release_ai_slot, release_ai_slot_in, 0, fp_record, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(player_is_active_alive, is_active_alive_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(player_reserve_ai_slot, reserve_ai_slot_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
