// bmport -- rewrite from you.c (see you_lib.h): player_update, the per-frame update of one player record
// (spawn, the dying animation, flames / power-ups / disease spread on the player's cell, input or AI, the
// input-lag table, walking through player_step, the animation switch, the draw, the buttons -- kick, punch,
// detonate, grab, spooge, drop -- and the network state send). The state map A..R in you_lib.h is followed
// section by section; the labels below are the same letters.
//
// Every call to another game function goes through its original address (rand, value_get, sprintf, the ANI
// and graf queue helpers, the bomb / power / flame / extra lookups, you_kill, player_step, ...), in the
// original's order. The player index is (p - players) / 0x98 computed with a signed divide, as the original
// does each time; owner arguments read the +0x3e word (dword +0x3c >> 16). 16-bit fields are updated with
// 16-bit wrapping arithmetic, 32-bit ones with 32-bit wrapping arithmetic.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "you_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
inline int32_t sub_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
inline int16_t addw_(int16_t a, int32_t b) { return (int16_t)(uint16_t)((uint32_t)(uint16_t)a + (uint32_t)b); }
inline int16_t subw_(int16_t a, int32_t b) { return (int16_t)(uint16_t)((uint32_t)(uint16_t)a - (uint32_t)b); }

const uint32_t k_fmt_die = 0x45a19f;        // "die green %d"
const uint32_t k_fmt_godir = 0x45a1ac;      // "player %u, godir is invalid (%d)!"
const uint32_t k_fmt_walkbomb = 0x45a1ce;   // "walkbomb %s"
const uint32_t k_fmt_walk = 0x45a1da;       // "walk %s"
const uint32_t k_fmt_standbomb = 0x45a1e2;  // "standbomb %s"
const uint32_t k_fmt_stand = 0x45a1ef;      // "stand %s"
const uint32_t k_fmt_kick = 0x45a1f8;       // "kick %s"
const uint32_t k_fmt_punch = 0x45a200;      // "punch %s"
const uint32_t k_fmt_pickup = 0x45a209;     // "pickup %s"
const uint32_t k_str_spin = 0x45a213;       // "spin"
const uint32_t k_fmt_cornerhead = 0x45a218; // "cornerhead %u"
const uint32_t k_fmt_special = 0x45a226;    // "invalid special_animno: %u\n"
const uint32_t k_str_shadow = 0x45a242;     // "shadow"
const uint32_t k_fmt_kface = 0x45a249;      // "kface %s"

inline int32_t vg_(uint32_t n, uint32_t edx = 0) { return (int32_t)watcall(game::value_get_addr, n, edx); }
inline int32_t rand_() { return (int32_t)watcall(game::rand_addr); }
inline int32_t col_(int32_t x) { return (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)x); }
inline int32_t row_(int32_t y) { return (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)y); }
// the player's index as the original computes it: (p - players) / 0x98, signed divide
inline int32_t idx_(const you_player* p) { return (int32_t)(u(p) - u(you_players)) / (int32_t)YOU_REC_SIZE; }
// the +0x3e index word as an owner argument (dword +0x3c >> 16)
inline int32_t owner_(const you_player* p) { return (int32_t)p->index; }
inline int32_t& team_in_play_(const you_player* p) { return G(int32_t, 0x4621b4u + (uint32_t)p->team * 4); }
inline int32_t& team_alive_(const you_player* p) { return G(int32_t, 0x4621bcu + (uint32_t)p->team * 4); }

uint32_t sprintf1_(void* buf, uint32_t fmt, uint32_t a1) {
    const uint32_t args[3] = {u(buf), fmt, a1};
    return cdecl_call(game::sprintf_addr, 3, args);
}
uint32_t sprintf2_(void* buf, uint32_t fmt, uint32_t a1, uint32_t a2) {
    const uint32_t args[4] = {u(buf), fmt, a1, a2};
    return cdecl_call(game::sprintf_addr, 4, args);
}
inline int32_t find_(uint32_t name) { return (int32_t)watcall(game::ani_find_sequence_addr, name); }
inline int32_t frameno_(int32_t seq, int32_t state) {
    return (int32_t)watcall(game::ani_seqno_to_frameno_addr, (uint32_t)seq, (uint32_t)state);
}
inline int32_t count_(int32_t seq, int32_t edx) {
    return (int32_t)watcall(game::ani_sequence_state_count_addr, (uint32_t)seq, (uint32_t)edx);
}
inline uint32_t dir_name_(int32_t d) { return watcall(game::misc_dir_name_addr, (uint32_t)d); }
inline void queue_player_(int32_t x, int32_t y, int32_t frame, uint32_t colour) {
    watcall(game::graf_queue_frame_player_addr, (uint32_t)x, (uint32_t)y, (uint32_t)frame, colour);
}
inline void tunes_(uint32_t id) { watcall(game::tunes_play_addr, id); }
// n = value_get(v) > 1 ? value_get(v) (a second call) : 1
inline int32_t odds_(uint32_t v) {
    if (vg_(v) > 1) return vg_(v);
    return 1;
}
// conveyor push: value_get(0xbe + opt_conveyor_speed) * frame_ms / mspf (unsigned divide)
inline int32_t conveyor_() {
    const int32_t v = vg_((uint32_t)bomb_opt_conveyor_speed + 0xbe);
    return (int32_t)((uint32_t)mul_(v, world_frame_ms) / (uint32_t)world_ms_per_frame);
}

// ACTION_TICK: action_timer (word) += frame_ms; while > 0 (signed word) { ++action_frame; -= mspf }.
void action_tick_(you_player* p) {
    p->action_timer = addw_(p->action_timer, world_frame_ms);
    while (p->action_timer > 0) {
        p->action_frame = addw_(p->action_frame, 1);
        p->action_timer = subw_(p->action_timer, world_ms_per_frame);
    }
}

// E. DYING (entered from D with dying != 0, and from F / M when you_kill / player_step return 1).
void dying_(you_player* p) {
    char name[100];
    sprintf1_(name, k_fmt_die, (uint32_t)p->death_type);
    const int32_t seq = find_(u(name));
    const int32_t frame = frameno_(seq, (int32_t)p->anim);
    queue_player_(p->x, p->y, frame, p->color);
    bool finish_first = false;
    if (p->death_type == (int32_t)YOU_FLY_OFF_TYPE) {
        p->travel = add_(p->travel, world_frame_ms);
        while (p->travel > 0) {
            p->y = sub_(p->y, vg_(YOU_VAL_FLY_SPEED));
            p->travel = sub_(p->travel, world_ms_per_frame);
        }
        // off the top: straight into FINISH inside the timer loop, without adding frame_ms to the timer
        if (p->y < YOU_FLY_OFF_Y) finish_first = true;
    }
    if (!finish_first) p->anim_timer = addw_(p->anim_timer, world_frame_ms);
    for (;;) {
        if (!finish_first) {
            if (p->anim_timer <= 0) break;
            p->anim = (uint16_t)(p->anim + 1);
        }
        // QUIRK: FINISH runs on every pass once anim is past the count (several times on a long frame)
        if (finish_first || (int32_t)p->anim >= count_(seq, (int32_t)p->anim)) {
            watcall(game::you_enforce_powerup_limits_addr, u(p));
            p->state = 0;
            p->dying = 0;
            watcall(game::player_untrigger_bombs_addr, (uint32_t)owner_(p));
        }
        finish_first = false;
        p->anim_timer = subw_(p->anim_timer, world_ms_per_frame);
    }
    if ((int32_t)p->anim == (int32_t)YOU_DIE_ALIVE_FRAMES) {
        const int32_t n = odds_(YOU_VAL_TAUNT_ODDS);
        if (rand_() % n == 0) tunes_(YOU_SND_DIE_TAUNT);
    }
    if ((int32_t)p->anim < vg_(YOU_VAL_DIE_ALIVE, p->anim)) {
        ++you_alive_count_now;
        if (you_opt_team_play) ++team_alive_(p);
    }
}

// P. DRAW: shadow, the player (blink colour / index colour / own colour), the kface head.
void draw_(you_player* p, int32_t frame) {
    const int32_t sseq = find_(k_str_shadow);
    const int32_t sframe = frameno_(sseq, 0);
    watcall(game::graf_queue_frame_addr, (uint32_t)p->x, (uint32_t)p->y, (uint32_t)sframe);
    if (p->disease_ms & 8) {
        const int32_t c = rand_() % 10;
        queue_player_(p->x, p->y, frame, (uint32_t)c);
    } else if (you_show_index_ms != 0) {
        queue_player_(p->x, p->y, frame, (uint32_t)idx_(p));
    } else {
        queue_player_(p->x, p->y, frame, p->color);
    }
    if (idx_(p) == you_kface_player) {
        char kname[100];
        sprintf1_(kname, k_fmt_kface, dir_name_((int32_t)p->dir));
        const int32_t kseq = find_(u(kname));
        const int32_t kframe = frameno_(kseq, 0);
        queue_player_(sub_(p->x, YOU_KFACE_DX), sub_(p->y, YOU_KFACE_DY), kframe, 0);
    }
}

// Q. BUTTONS: autodrop, throw, the btn2 edge (stop rolling / punch / detonate), the btn1 edge (grab / spooge
// / drop).
void buttons_(you_player* p) {
    int32_t autodrop = 0;
    if (p->diseases[YOU_DIS_AUTODROP] != 0 || p->diseases[YOU_DIS_FAST_AUTODROP] != 0) {
        p->btn1 = 1;
        p->btn1_prev = 0;
        autodrop = 1;
    }
    if (p->held_bomb != 0) {
        bomb_rec* b = p->held_bomb;   // may be a record you_die already freed (state 0): thrown anyway
        if (autodrop != 0 || p->btn1 == 0) {
            b->x = p->x;
            b->y = p->y;
            b->age = 0;
            watcall(game::bomb_punch_addr, u(b), (uint32_t)(int32_t)p->dir);
            p->held_bomb = 0;
            b->holder = 0;
        }
    }
    if (p->btn2 != 0 && p->btn2_prev == 0) {
        if (p->powers[POWER_KICKER] != 0) watcall(game::bombs_stop_rolling_owned_addr, (uint32_t)owner_(p));
        if (p->powers[POWER_PUNCH] != 0 && p->btn1 == 0) {
            if (watcall(game::player_punch_bomb_addr, u(p)) != 0) {
                p->action = YOU_ACT_PUNCH;
                p->action_frame = 0;
            }
        }
        if (p->powers[POWER_TRIGGER] != 0) watcall(game::player_detonate_trigger_bomb_addr, (uint32_t)owner_(p));
    }
    if (p->btn1 == 0 || p->btn1_prev != 0) return;
    if (p->diseases[YOU_DIS_NO_BOMBS] != 0) return;
    if (p->powers[POWER_GRAB] != 0) {
        const int32_t r = row_(p->y);
        const int32_t c = col_(p->x);
        bomb_rec* b = (bomb_rec*)watcall(game::bomb_at_addr, (uint32_t)c, (uint32_t)r);
        if (b != 0 && b->owner == p->index) {
            watcall(game::player_grab_bomb_addr, u(b), u(p));
            p->action = YOU_ACT_LIFT;
            p->action_frame = 0;
            return;
        }
    }
    int32_t cnt;
    if (p->powers[POWER_SPOOGE] != 0 && autodrop == 0) {
        int32_t c = col_(p->x);
        int32_t r = row_(p->y);
        bomb_rec* b = (bomb_rec*)watcall(game::bomb_at_addr, (uint32_t)c, (uint32_t)r);
        if (b != 0 && b->owner == p->index) {
            int32_t n = 0;
            for (;;) {
                c = add_(c, world_dir_dx[(int32_t)p->dir]);
                r = add_(r, world_dir_dy[(int32_t)p->dir]);
                if (watcall(game::you_player_at_cell_addr, (uint32_t)c, (uint32_t)r) != 0) return;
                if (watcall(game::power_at_addr, (uint32_t)c, (uint32_t)r) != 0) return;
                if (watcall(game::map_walkable_addr, (uint32_t)c, (uint32_t)r) == 0) return;
                cnt = (int32_t)watcall(game::bombs_count_owned_addr, (uint32_t)owner_(p));
                if ((int32_t)p->powers[POWER_BOMB] <= cnt) return;
                ++n;
                watcall(game::you_drop_bomb_addr, u(p), (uint32_t)c, (uint32_t)r, (uint32_t)n);
            }
        }
    }
    // the normal drop
    cnt = (int32_t)watcall(game::bombs_count_owned_addr, (uint32_t)owner_(p));
    if ((int32_t)p->powers[POWER_BOMB] <= cnt) return;
    {
        const int32_t r = row_(p->y);
        const int32_t c = col_(p->x);
        if (watcall(game::map_walkable_addr, (uint32_t)c, (uint32_t)r) == 0) return;
    }
    {
        const int32_t r = row_(p->y);
        const int32_t c = col_(p->x);
        const world_extra* e = (const world_extra*)watcall(game::extra_at_cell_addr, (uint32_t)c, (uint32_t)r);
        if (e != 0 && e->type == EXTRA_WARP) {
            if (p->diseases[YOU_DIS_AUTODROP] == 0 && p->diseases[YOU_DIS_FAST_AUTODROP] == 0)
                tunes_(YOU_SND_NO_DROP);
            return;
        }
    }
    const int32_t pb = (int32_t)p->powers[POWER_BOMB];
    if (pb >= vg_(YOU_VAL_LAST_BOMB_MIN, (uint32_t)pb) && pb - 1 == cnt) {
        const int32_t n = odds_(YOU_VAL_LAST_BOMB_ODDS);
        if (rand_() % n == 0) tunes_(YOU_SND_LAST_BOMB);
    }
    tunes_(autodrop != 0 ? YOU_SND_DROP_AUTO : YOU_SND_DROP);
    const int32_t r = row_(p->y);
    const int32_t c = col_(p->x);
    watcall(game::you_drop_bomb_addr, u(p), (uint32_t)c, (uint32_t)r, 0);
}

// player_update 0x41f29b (p): the state map A..R of you_lib.h. NO_SHADOW (tunes_play here and in the callees:
// you_kill, pickups, player_step, punch / grab, ai_think ...). EAX is a leftover (PORT_VOID).
void player_update_(you_player* p) {
    // A.
    if (p->control == YOU_CTRL_OFF) return;
    // B. first frame after a (re)spawn: clear the cross of cells around the spawn point
    if (p->spawned == 0) {
        p->spawned = 1;
        const int32_t r = row_(p->spawn_y);
        const int32_t c = col_(p->spawn_x);
        watcall(game::power_scatter_cross_addr, (uint32_t)c, (uint32_t)r, 0);
    }
    // C. respawn
    if (p->state == 0) {
        if (p->lives == 0) return;
        --p->lives;
        p->death_type = 0;
        p->state = 1;
        p->dying = 0;
        p->x = p->spawn_x;
        p->y = p->spawn_y;
        if (you_campaign_active != 0 && p->control != YOU_CTRL_AI) {
            const int32_t rem = (int32_t)watcall(game::clock_get_remaining_addr);
            if (rem >= vg_(YOU_VAL_HURRY_SECONDS, (uint32_t)rem)) {
                p->lives = 1;
                p->invuln_ms = (int16_t)(uint16_t)((uint32_t)(uint16_t)world_ms_per_frame * YOU_INVULN_FRAMES);
                p->spawned = 0;
            }
        }
    }
    // D. in play (team index unchecked)
    if (you_opt_team_play != 0) {
        if (team_in_play_(p) == 0) {
            team_in_play_(p) = 1;
            ++you_in_play_count;
        }
    } else {
        ++you_in_play_count;
    }
    // E.
    if (p->dying != 0) {
        dying_(p);
        return;
    }
    // F. ALIVE
    ++you_alive_count_now;
    if (you_opt_team_play != 0) ++team_alive_(p);
    if (p->invuln_ms > 0) {
        p->invuln_ms = subw_(p->invuln_ms, world_frame_ms);
        if (p->invuln_ms < 0) p->invuln_ms = 0;
    }
    if (p->dying == 0) {
        const int32_t r = row_(p->y);
        const int32_t c = col_(p->x);
        const flame_rec* f = (const flame_rec*)watcall(game::flame_at_addr, (uint32_t)c, (uint32_t)r);
        if (f != 0 && watcall(game::you_kill_addr, u(p), (uint32_t)(int32_t)f->owner) != 0) {
            dying_(p);   // QUIRK: dying may still be 0 here (invulnerable: you_die returned early)
            return;
        }
    }
    {
        const int32_t r = row_(p->y);
        const int32_t c = col_(p->x);
        power_rec* pw = (power_rec*)watcall(game::power_at_addr, (uint32_t)c, (uint32_t)r);
        if (pw != 0 && pw->state == POWER_STATE_VISIBLE) {
            watcall(game::you_pickup_powerup_addr, u(p), u(pw));
            watcall(game::power_remove_addr, u(pw));
        }
    }
    if (p->spread_wait != 0) p->spread_wait = sub_(p->spread_wait, 1);
    if (p->disease_ms != 0) {
        p->disease_ms = add_(p->disease_ms, world_frame_ms);
        if (p->disease_ms > p->disease_len_ms) {
            watcall(game::you_cure_diseases_addr, u(p));
            if (watcall(game::net1_get_mode_addr) != 0)
                watcall(game::net1_send_player_disease_addr, (uint32_t)idx_(p), (uint32_t)p->disease_ms,
                        (uint32_t)p->disease_len_ms, u(p->diseases));
        }
    }
    // spread to a healthy neighbour
    if (p->disease_ms != 0 && p->spread_wait == 0) {
        you_player* q = you_players;
        for (int32_t i = 0; i < (int32_t)YOU_COUNT; ++i, ++q) {
            if (q == p || q->state == 0 || q->dying != 0 || q->disease_ms != 0) continue;
            if ((int32_t)watcall(game::abs_addr, (uint32_t)sub_(q->x, p->x), u(p)) > sub_(map_cell_w, YOU_SPREAD_MARGIN))
                continue;
            if ((int32_t)watcall(game::abs_addr, (uint32_t)sub_(q->y, p->y), u(p)) > sub_(map_cell_h, YOU_SPREAD_MARGIN))
                continue;
            q->spread_wait = vg_(YOU_VAL_SPREAD_WAIT);
            q->disease_ms = p->disease_ms;
            q->disease_len_ms = p->disease_len_ms;
            for (int32_t k = 0; k < (int32_t)YOU_DIS_SLOTS; ++k) {
                q->diseases[k] = p->diseases[k];
                if (you_disease_copy == 0) p->diseases[k] = 0;
            }
            if (you_disease_copy == 0) {
                p->disease_ms = 0;
                p->disease_len_ms = 0;
                break;
            }
        }
    }
    // G. buttons history, stun
    p->btn1_prev = p->btn1;
    p->btn2_prev = p->btn2;
    p->btn1 = 0;
    p->btn2 = 0;
    p->godir = -1;
    int32_t can_move = 1;
    if (p->stun > 0) {
        can_move = 0;
        p->stun = subw_(p->stun, 1);
        if (p->stun == 0 && p->action == YOU_ACT_STUNNED) {
            p->action = 0;
            p->action_frame = 0;
        }
    }
    const int32_t col0 = col_(p->x);
    const int32_t row0 = row_(p->y);
    // H. walled in on all 4 sides -> cornerhead
    int32_t blocked = 0;
    for (int32_t d = 0; d < 4; ++d) {
        const int32_t c = add_(col0, world_dir_dx[d]);
        const int32_t r = add_(row0, world_dir_dy[d]);
        if (watcall(game::map_walkable_addr, (uint32_t)c, (uint32_t)r) == 0) ++blocked;
    }
    if (blocked >= 4) {
        if (p->action == 0) {
            const int32_t n = odds_(YOU_VAL_CORNERHEADS);
            p->action = (int16_t)(rand_() % n + YOU_ACT_CORNERHEAD);
            p->action_frame = 0;
        }
    } else if (p->action >= YOU_ACT_CORNERHEAD && p->action < YOU_ACT_CORNERHEAD_END) {
        p->action = 0;   // action_frame NOT reset
    }
    // I. actions that hold the player still
    if (p->action == YOU_ACT_WARP_IN || p->action == YOU_ACT_WARP_OUT || p->action == YOU_ACT_TRAMPOLINE)
        can_move = 0;
    if (p->action == YOU_ACT_LIFT) {
        const int32_t af = (int32_t)p->action_frame;
        if (af <= vg_(YOU_VAL_LIFT_FRAMES, (uint32_t)af)) {
            can_move = 0;
            p->btn1 = 1;
        }
    }
    if (p->action == YOU_ACT_TRAMPOLINE) can_move = 0;
    // J. input
    if (can_move != 0 && you_freeze_ms == 0) {
        if (p->control == YOU_CTRL_AI) {
            watcall(game::campaign_reset_clear_timer_addr);
            watcall(game::ai_think_addr, (uint32_t)idx_(p), u(p), u(p), YOU_REC_SIZE);
        } else {
            watcall(game::you_getinput_addr, u(p));
        }
    }
    // K. validate / reverse godir
    if ((int32_t)p->godir != -1) {
        if (p->godir < 0 || p->godir > 3) {
            char fbuf[160];
            sprintf2_(fbuf, k_fmt_godir, (uint32_t)idx_(p), (uint32_t)(int32_t)p->godir);
            watcall(game::clue_addr, u(fbuf));
            watcall(game::misc_fatal_exit_addr, YOU_FATAL_CODE);
        }
        p->godir = (int16_t)(p->godir & 3);
        if (p->diseases[YOU_DIS_REVERSE] != 0 && p->control != YOU_CTRL_AI)
            p->godir = (int16_t)((p->godir + 2) & 3);
        if (p->dir != p->godir && (p->action == YOU_ACT_KICK || p->action == YOU_ACT_PUNCH)) {
            p->action = 0;
            p->action_frame = 0;
        }
        p->dir = p->godir;
    }
    // L. input lag (humans and network players)
    if (p->control != YOU_CTRL_AI) {
        you_lag_entry* t = you_player_tables[idx_(p)];
        for (int32_t i = 0; i < (int32_t)YOU_TABLE_LEN; ++i) t[i].age_ms = add_(t[i].age_ms, world_frame_ms);
        for (int32_t i = YOU_TABLE_LEN - 1; i > 0; --i) t[i] = t[i - 1];
        t[0].age_ms = 0;
        t[0].dir = (int32_t)p->godir;
        for (int32_t i = 0; i < (int32_t)YOU_TABLE_LEN; ++i) {
            p->godir = (int16_t)t[i].dir;
            if (!(vg_((uint32_t)world_current_field + YOU_VAL_INPUT_LAG, u(&t[i])) > t[i].age_ms)) break;
        }
    }
    // M. move (not network players)
    if (p->control != YOU_CTRL_NET) {
        if ((int32_t)p->godir != -1) {
            int32_t s = add_(p->speed, mul_((int32_t)p->powers[POWER_SKATE], vg_(YOU_VAL_SKATE_SPEED, p->powers[POWER_SKATE])));
            s = sub_(s, mul_(vg_(YOU_VAL_CLOG_SPEED, p->powers[POWER_CLOG]), (int32_t)p->powers[POWER_CLOG]));
            if (p->diseases[YOU_DIS_SLOW] != 0) s = s / 3;
            if (p->diseases[YOU_DIS_FAST] != 0 || p->diseases[YOU_DIS_FAST_AUTODROP] != 0) s = mul_(s, 3) / 2;
            // QUIRK: unsigned divide (a negative speed becomes huge)
            s = (int32_t)((uint32_t)mul_(s, world_frame_ms) / (uint32_t)world_ms_per_frame);
            const int32_t r = row_(p->y);
            const int32_t c = col_(p->x);
            const world_extra* e = (const world_extra*)watcall(game::extra_at_cell_addr, (uint32_t)c, (uint32_t)r);
            if (e != 0 && e->type == EXTRA_CONVEYOR) {
                if (e->dir == p->godir) s = add_(s, conveyor_());
                if ((int32_t)e->dir == ((add_((int32_t)p->dir, 2)) & 3)) s = sub_(s, conveyor_());
            }
            p->travel = add_(p->travel, s);
            if (watcall(game::player_step_addr, u(p)) != 0) {
                dying_(p);
                return;
            }
        } else {
            const int32_t r = row_(p->y);
            const int32_t c = col_(p->x);
            const world_extra* e = (const world_extra*)watcall(game::extra_at_cell_addr, (uint32_t)c, (uint32_t)r);
            if (e != 0 && e->type == EXTRA_CONVEYOR) {
                p->godir = e->dir;
                const int32_t saved = (int32_t)p->dir;
                p->travel = add_(p->travel, conveyor_());
                if (watcall(game::player_step_addr, u(p)) != 0) {
                    dying_(p);
                    return;
                }
                p->godir = -1;
                p->dir = (int16_t)saved;
            }
        }
    }
    // N. walk / stand name
    char name[100];
    if ((int32_t)p->godir != -1) {
        const uint32_t dn = dir_name_((int32_t)p->dir);
        sprintf1_(name, p->held_bomb != 0 ? k_fmt_walkbomb : k_fmt_walk, dn);
    } else {
        p->anim = (uint16_t)(p->anim + 1);
        int32_t sd = (int32_t)p->dir;
        if (p->stun != 0) sd = (int32_t)(int16_t)(p->action_frame & 3);   // the stunned player spins
        const uint32_t dn = dir_name_(sd);
        sprintf1_(name, p->held_bomb != 0 ? k_fmt_standbomb : k_fmt_stand, dn);
    }
    // O. the animation switch (unsigned word)
    int32_t seq = 0;
    int32_t frame = 0;   // NOTE: only unset when the "invalid special_animno" fatal returns (uninitialised there)
    bool to_default = false;
    switch ((uint16_t)p->action) {
    case 0:
        to_default = true;
        break;
    case 1:   // kick
        sprintf1_(name, k_fmt_kick, dir_name_((int32_t)p->dir));
        seq = find_(u(name));
        frame = frameno_(seq, (int32_t)p->action_frame);
        action_tick_(p);
        if ((int32_t)p->action_frame >= count_(seq, (int32_t)p->action_frame)) {
            p->action = 0;
            p->action_frame = 0;
        }
        break;
    case 2:   // punch: ends one frame later than kick
        sprintf1_(name, k_fmt_punch, dir_name_((int32_t)p->dir));
        seq = find_(u(name));
        frame = frameno_(seq, (int32_t)p->action_frame);
        action_tick_(p);
        if ((int32_t)p->action_frame > count_(seq, (int32_t)p->action_frame)) {
            p->action = 0;
            p->action_frame = 0;
        }
        break;
    case 3:   // stunned
        action_tick_(p);
        to_default = true;
        break;
    case 4:   // lift: the pickup frame is computed and thrown away (QUIRK)
        sprintf1_(name, k_fmt_pickup, dir_name_((int32_t)p->dir));
        seq = find_(u(name));
        frame = frameno_(seq, (int32_t)p->action_frame);
        action_tick_(p);
        if ((int32_t)p->action_frame > count_(seq, (int32_t)p->action_frame)) {
            p->action = 0;
            p->action_frame = 0;
        }
        to_default = true;
        break;
    case 5: {   // trampoline: no shadow / blink / kface (straight to Q)
        action_tick_(p);
        {
            const int32_t af = (int32_t)p->action_frame;
            if (af >= vg_(YOU_VAL_JUMP_FRAMES, (uint32_t)af)) {
                p->action = 0;
                p->action_frame = 0;
            }
        }
        seq = find_(u(name));
        frame = frameno_(seq, (int32_t)((uint32_t)p->anim / 3));
        {
            const int32_t af = (int32_t)p->action_frame;
            if (af == vg_(YOU_VAL_JUMP_FRAMES) / 2) {
                // LANDING: a random BLANK cell within 2, not in the same row or column, without a bomb
                const int32_t c0 = col_(p->x);
                const int32_t r0 = row_(p->y);
                for (int32_t i = 0; i < 100; ++i) {
                    const int32_t c = add_(add_(rand_() % 5, c0), -2);
                    const int32_t r = add_(add_(rand_() % 5, r0), -2);
                    if (c == c0 || r == r0) continue;
                    if (watcall(game::map_cell_addr, (uint32_t)c, (uint32_t)r) != 0) continue;
                    if (watcall(game::bomb_at_addr, (uint32_t)c, (uint32_t)r) != 0) continue;
                    p->x = (int32_t)watcall(game::map_col_to_px_addr, (uint32_t)c, (uint32_t)r);
                    p->y = (int32_t)watcall(game::map_row_to_px_addr, (uint32_t)r, (uint32_t)p->x);
                    break;
                }
                p->action_frame = addw_(p->action_frame, 1);
            }
        }
        int32_t h;
        {
            const int32_t af = (int32_t)p->action_frame;
            if (af < vg_(YOU_VAL_JUMP_FRAMES) / 2) {
                h = mul_(af, vg_(YOU_VAL_JUMP_HEIGHT, (uint32_t)af));
            } else {
                const int32_t d = sub_(vg_(YOU_VAL_JUMP_FRAMES, (uint32_t)af), af);
                h = mul_(d, vg_(YOU_VAL_JUMP_HEIGHT, (uint32_t)d));
            }
        }
        queue_player_(p->x, sub_(p->y, h), frame, p->color);
        buttons_(p);
        goto send;
    }
    case 6:   // warp-in: spin, then teleport to spawn_x/_y (the warp target) and spin out
        watcall(game::strcpy_addr, u(name), k_str_spin);
        seq = find_(u(name));
        frame = frameno_(seq, (int32_t)p->action_frame);
        action_tick_(p);
        if ((int32_t)p->action_frame > (int32_t)YOU_WARP_SPIN_FRAMES) {
            p->action = YOU_ACT_WARP_OUT;
            p->action_frame = 0;
            p->x = p->spawn_x;
            p->y = p->spawn_y;
        }
        break;
    case 7:   // warp-out
        watcall(game::strcpy_addr, u(name), k_str_spin);
        seq = find_(u(name));
        frame = frameno_(seq, (int32_t)p->action_frame);
        action_tick_(p);
        if ((int32_t)p->action_frame > (int32_t)YOU_WARP_SPIN_FRAMES) {
            p->action = 0;
            p->action_frame = 0;
        }
        break;
    default:
        if ((uint16_t)p->action >= 0x14 && (uint16_t)p->action <= 0x27) {   // cornerhead
            sprintf1_(name, k_fmt_cornerhead, (uint32_t)sub_((int32_t)p->action, YOU_ACT_CORNERHEAD));
            seq = find_(u(name));
            frame = frameno_(seq, (int32_t)p->action_frame);
            action_tick_(p);
            if ((int32_t)p->action_frame >= count_(seq, (int32_t)p->action_frame)) {
                p->action = 0;
                p->action_frame = 0;
            }
        } else {
            char fbuf[160];
            sprintf1_(fbuf, k_fmt_special, (uint32_t)(int32_t)p->action);
            watcall(game::clue_addr, u(fbuf));
            watcall(game::misc_fatal_exit_addr, YOU_FATAL_CODE);
        }
        break;
    }
    if (to_default) {
        seq = find_(u(name));
        frame = frameno_(seq, (int32_t)((uint32_t)p->anim / 3));
    }
    // P.
    draw_(p, frame);
    // Q.
    buttons_(p);
send:
    // R. network state
    if (watcall(game::net1_get_mode_addr) != 0 && p->control != YOU_CTRL_NET) {
        const uint32_t args[2] = {(uint32_t)(int32_t)p->dir, (uint32_t)p->anim};
        watcall_stack(game::net1_send_player_state_addr, 2, args, (uint32_t)idx_(p), (uint32_t)p->state,
                      (uint32_t)p->x, (uint32_t)p->y);
    }
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(player_update) {
    player_update_((you_player*)a.eax);
    return a.eax;
}

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// Heap: the input-lag table, bomb records (drop / throw / grab / untrigger), power records (pickups, FINISH's
// spawns), flame / extra records through the callees. Players and the team arrays are static.
PORT_FN(player_update, player_update_in, 0, fp_heap, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
