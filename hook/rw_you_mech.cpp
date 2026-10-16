// bmport -- rewrites from you.c (see you_lib.h): the player mechanics -- dying (you_die / you_die_remote /
// you_kill), power-ups and diseases (you_pickup_powerup with its 13-way switch, you_catch_disease,
// you_cure_diseases, the limit enforcers, you_bomb_on_head), input (you_getinput with its 5-way switch),
// dropping a bomb, the pixel stepper (player_step) and the gold man's sparkles.
//
// Every call to another game function goes through its original address. The callees here only read the
// registers they take as arguments (their prologues push the rest), so nothing else is passed through. EAX at
// each return is what the original leaves there. A player's index is (p - players) / 0x98 by signed division,
// recomputed at every use as the original does; the word fields read as "dword >> 16" are the sign-extended
// words of you_player.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "you_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
inline int32_t sub_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }

const uint32_t k_players = 0x461bc4;
const uint32_t k_msg_net_death = 0x45a140;   // "Ignoring a network player's supposed death.\n"
const uint32_t k_fmt_intype = 0x45a16d;      // "you_getinput(): unknown input type (.intype): %u\n"

// (p - players) / 0x98, signed (idiv)
inline int32_t index_(const you_player* p) { return (int32_t)(u(p) - k_players) / (int32_t)YOU_REC_SIZE; }
inline you_player* player_(int32_t i) { return (you_player*)(k_players + (uint32_t)mul_(i, YOU_REC_SIZE)); }
// powers[t] / diseases[t] with an unchecked index (byte at p + t + 0x56 / + 0x84)
inline uint8_t& power_(you_player* p, int32_t t) { return *(uint8_t*)(u(p) + (uint32_t)t + 0x56); }
inline uint8_t& disease_(you_player* p, int32_t t) { return *(uint8_t*)(u(p) + (uint32_t)t + 0x84); }
inline int32_t dx_(int32_t d) { return world_dir_dx[d]; }
inline int32_t dy_(int32_t d) { return world_dir_dy[d]; }

inline int32_t vg_(uint32_t n) { return (int32_t)watcall(game::value_get_addr, n); }
inline int32_t rand_() { return (int32_t)watcall(game::rand_addr); }
inline uint32_t mode_() { return watcall(game::net1_get_mode_addr); }
inline void tunes_(uint32_t id) { watcall(game::tunes_play_addr, id); }
inline int32_t col_(int32_t x) { return (int32_t)watcall(game::map_px_to_col_addr, (uint32_t)x); }
inline int32_t row_(int32_t y) { return (int32_t)watcall(game::map_px_to_row_addr, (uint32_t)y); }
inline uint32_t walkable_(int32_t c, int32_t r) { return watcall(game::map_walkable_addr, (uint32_t)c, (uint32_t)r); }
inline uint32_t power_drop_(you_player* p, int32_t t) { return watcall(game::power_drop_addr, u(p), (uint32_t)t); }
// net1_send_player_disease(index, disease_ms, disease_len_ms, diseases)
inline uint32_t send_disease_(you_player* p) {
    return watcall(game::net1_send_player_disease_addr, (uint32_t)index_(p), (uint32_t)p->disease_ms,
                   (uint32_t)p->disease_len_ms, u(p) + 0x84);
}

// you_enforce_powerup_limits 0x41dbfe (p): network player -> EAX p. For t < 15: exclusive -> one
// power_spawn_random(t) when powers[t] > value(0x32+t), then powers[t] = value (2nd call); otherwise one spawn
// and --powers[t] per count above it. Byte zero-extended vs signed value. EAX = 14 (the loop's last index).
uint32_t you_enforce_powerup_limits_(you_player* p) {
    if (p->control == YOU_CTRL_NET) return u(p);
    for (int32_t t = 0; t < (int32_t)YOU_POWER_SLOTS; ++t) {
        if (watcall(game::power_is_exclusive_addr, (uint32_t)t) != 0) {
            if ((int32_t)power_(p, t) > vg_(YOU_VAL_START_POWER + t)) {
                watcall(game::power_spawn_random_addr, (uint32_t)t);
                power_(p, t) = (uint8_t)vg_(YOU_VAL_START_POWER + t);
            }
        } else {
            while ((int32_t)power_(p, t) > vg_(YOU_VAL_START_POWER + t)) {
                watcall(game::power_spawn_random_addr, (uint32_t)t);
                --power_(p, t);
            }
        }
    }
    return YOU_POWER_SLOTS - 1;
}

// you_die 0x41dcb2 (p, killer): invulnerable (word) or already dying -> nothing. ++deaths (++AI deaths for
// control 1). Killer 0..9: own index -> --kills unless opt_win_by_kills; else ++killer's kills and (campaign,
// victim AI) you_add_points(killer, value 0x514); then net1_send_player_score(index, p->points, p->kills) -- the
// VICTIM's. Held bomb: state 0, net1_send_bomb_release(id), p->held_bomb kept. tunes_play(0x12c),
// tunes_play_exact(death_type + 0x154), dying = 1, anim = 0. EAX = p on every path.
uint32_t you_die_(you_player* p, int32_t killer) {
    if (p->invuln_ms != 0 || p->dying != 0) return u(p);
    ++you_stat_deaths;
    if (p->control == YOU_CTRL_AI) ++you_stat_ai_deaths;
    if (killer >= 0 && killer < (int32_t)YOU_COUNT) {
        if (index_(p) == killer) {
            if (you_opt_win_by_kills == 0) --player_(killer)->kills;
        } else {
            ++player_(killer)->kills;
            if (you_campaign_active != 0 && p->control == YOU_CTRL_AI) {
                const int32_t pts = vg_(YOU_VAL_CAMPAIGN_KILL);
                watcall(game::you_add_points_addr, (uint32_t)killer, (uint32_t)pts);
            }
        }
        const int32_t kills = p->kills, points = p->points;
        watcall(game::net1_send_player_score_addr, (uint32_t)index_(p), (uint32_t)points, (uint32_t)kills);
    }
    if (p->held_bomb != 0) {
        bomb_rec* b = p->held_bomb;
        b->state = 0;
        watcall(game::net1_send_bomb_release_addr, (uint32_t)b->id);
    }
    tunes_(YOU_SND_DIE);
    watcall(game::tunes_play_exact_addr, (uint32_t)add_(p->death_type, YOU_SND_DIE_TYPE));
    p->dying = 1;
    p->anim = 0;
    return u(p);
}

// you_die_remote 0x41de04 (i, death_type, killer): i outside 0..9 -> EAX i. opt_smallmemory -> death_type 1;
// p->death_type = it; you_die(p, killer) (EBX still = killer); its EAX.
uint32_t you_die_remote_(int32_t i, int32_t death_type, int32_t killer) {
    if (i < 0 || i >= (int32_t)YOU_COUNT) return (uint32_t)i;
    you_player* p = player_(i);
    if (you_opt_smallmemory != 0) death_type = 1;
    p->death_type = death_type;
    return watcall(game::you_die_addr, u(p), (uint32_t)killer, (uint32_t)killer);
}

// you_kill 0x41de63 (p, killer): network player -> debug print, EAX 0. Action 5 / 6 / 7 -> EAX 0. death_type =
// rand() % max(value 0x69, 1) + 1 (value read twice when > 1); you_die(p, killer) (which returns early for an
// invulnerable or dying player); net1_send_player_killed(index, death_type, killer); EAX 1.
uint32_t you_kill_(you_player* p, int32_t killer) {
    if (p->control == YOU_CTRL_NET) {
        const uint32_t args[1] = {k_msg_net_death};
        cdecl_call(game::gnw_debug_print_addr, 1, args);
        return 0;
    }
    if (p->action == YOU_ACT_TRAMPOLINE) return 0;
    if (p->action == YOU_ACT_WARP_IN || p->action == YOU_ACT_WARP_OUT) return 0;
    const int32_t n = vg_(YOU_VAL_DEATH_TYPES) > 1 ? vg_(YOU_VAL_DEATH_TYPES) : 1;
    p->death_type = rand_() % n + 1;
    watcall(game::you_die_addr, u(p), (uint32_t)killer);
    watcall(game::net1_send_player_killed_addr, (uint32_t)index_(p), (uint32_t)p->death_type, (uint32_t)killer);
    return 1;
}

// you_cure_diseases 0x41df4c (p): disease_ms = disease_len_ms = 0; every set flag of the 14 cleared (the
// original also compares you_cure_flag there and ignores the result). EAX = 13.
uint32_t you_cure_diseases_(you_player* p) {
    p->disease_ms = 0;
    p->disease_len_ms = 0;
    for (int32_t i = 0; i < (int32_t)YOU_DIS_SLOTS; ++i)
        if (p->diseases[i] != 0) p->diseases[i] = 0;
    return YOU_DIS_SLOTS - 1;
}

// you_catch_disease 0x41dfb6 (p, with_sound): network player -> EAX p. Up to 200 x { d = rand() % 9; local game
// or d != 7 -> stop }. with_sound -> rand() % 3 == 0 ? tunes_play(0xbb8 + 50 d) : tunes_play(0x8fc).
// d == 7 (swap): up to 200 x { q = &players[rand() % 10]; skip p and control 0; (lives > 0 || state != 0) &&
// !dying -> xor-swap x, then y; EAX p }; none -> EAX 199. Else diseases[d] = 1, disease_ms = 1,
// disease_len_ms = value(0x82 + d) * mspf, spread_wait = value 0x81; EAX p.
uint32_t you_catch_disease_(you_player* p, int32_t with_sound) {
    if (p->control == YOU_CTRL_NET) return u(p);
    int32_t d = 0;
    for (int32_t i = 0; i < 200; ++i) {
        d = rand_() % YOU_DIS_CATCHABLE;
        if (mode_() == 0) break;
        if (d != YOU_DIS_SWAP) break;
    }
    if (with_sound != 0) {
        if (rand_() % 3 == 0) tunes_((uint32_t)add_(mul_(d, 50), YOU_SND_DISEASE_TYPE));
        else tunes_(YOU_SND_DISEASE);
    }
    if (d == YOU_DIS_SWAP) {
        for (int32_t i = 0; i < 200; ++i) {
            you_player* q = player_(rand_() % (int32_t)YOU_COUNT);
            if (q == p || q->control == YOU_CTRL_OFF) continue;
            if ((q->lives > 0 || q->state != 0) && q->dying == 0) {
                p->x ^= q->x;
                q->x ^= p->x;
                p->x ^= q->x;
                p->y ^= q->y;
                q->y ^= p->y;
                p->y ^= q->y;
                return u(p);
            }
        }
        return 199;
    }
    disease_(p, d) = 1;
    p->disease_ms = 1;
    p->disease_len_ms = mul_(vg_(YOU_VAL_DISEASE_LEN + d), world_ms_per_frame);
    p->spread_wait = vg_(YOU_VAL_SPREAD_WAIT);
    return u(p);
}

// you_enforce_powerup_limit 0x41e16a (p, t): exclusive -> one power_drop(p, t) when powers[t] > value(0x32+t),
// then powers[t] = value (2nd call); otherwise power_drop and --powers[t] per count above it. Then t == 9 with
// no trigger left -> player_untrigger_bombs(index word). EAX: untrigger's / p + 9 / p + t (exclusive drop) /
// the last value_get.
uint32_t you_enforce_powerup_limit_(you_player* p, int32_t t) {
    uint32_t eax;
    if (watcall(game::power_is_exclusive_addr, (uint32_t)t) != 0) {
        const int32_t v = vg_(YOU_VAL_START_POWER + t);
        eax = (uint32_t)v;
        if ((int32_t)power_(p, t) > v) {
            power_drop_(p, t);
            power_(p, t) = (uint8_t)vg_(YOU_VAL_START_POWER + t);
            eax = u(p) + (uint32_t)t;
        }
    } else {
        for (;;) {
            const int32_t v = vg_(YOU_VAL_START_POWER + t);
            eax = (uint32_t)v;
            if (!((int32_t)power_(p, t) > v)) break;
            power_drop_(p, t);
            --power_(p, t);
        }
    }
    if (t == POWER_TRIGGER) {
        eax = u(p) + (uint32_t)t;
        if (power_(p, t) == 0) eax = watcall(game::player_untrigger_bombs_addr, (uint32_t)(int32_t)p->index);
    }
    return eax;
}

// you_pickup_powerup 0x41e21e (p, pw): misc_noop; sound -1. Cure roll first (you_cure_chance: rand() %
// you_cure_odds == 0 -> you_cure_diseases, net game -> send the disease state). Network player -> EAX p.
// The original's jump table (0x41e2b2, 13 entries, `ja` on the type as unsigned): 0 bombs / 1 flame / 3 kick /
// 4 skates / 8 goldflame ++ (sound 0x190); 2 catch(p, 1); 5 punch ++, limit 9; 6 grab ++, limit 7; 7 spooge ++,
// limit 6; 9 trigger: triggers_used 0, ++, limit 5, limit 10; 10 jelly ++, limit 9 (sound 0x87); 11 catch x 3
// (sound only the first); 12 random: up to 200 x { pw->type = rand() % 12; allowed -> dispatch again }.
// Then the cap (value 0x226 + type, 3 calls), the streak count / sound, tunes_play, and a net game's send
// (type 2: the disease state, else the powers). EAX: p (network player), 0 (local game) or the send's.
uint32_t you_pickup_powerup_(you_player* p, power_rec* pw) {
    watcall(game::misc_noop_addr);
    int32_t sound = -1;
    if (you_cure_chance != 0) {
        const int32_t r = rand_();
        if (r % you_cure_odds == 0) {   // you_cure_odds == 0 faults, as the original's idiv
            watcall(game::you_cure_diseases_addr, u(p));
            if (mode_() != 0) send_disease_(p);
        }
    }
    if (p->control == YOU_CTRL_NET) return u(p);
dispatch:
    switch ((uint32_t)pw->type) {
    case POWER_BOMB:
        sound = YOU_SND_POWERUP;
        ++p->powers[POWER_BOMB];
        break;
    case POWER_FLAME:
        sound = YOU_SND_POWERUP;
        ++p->powers[POWER_FLAME];
        break;
    case POWER_DISEASE:
        watcall(game::you_catch_disease_addr, u(p), 1);
        break;
    case POWER_KICKER:
        sound = YOU_SND_POWERUP;
        ++p->powers[POWER_KICKER];
        break;
    case POWER_SKATE:
        sound = YOU_SND_POWERUP;
        ++p->powers[POWER_SKATE];
        break;
    case POWER_PUNCH:
        sound = YOU_SND_POWERUP;
        ++p->powers[POWER_PUNCH];
        watcall(game::you_enforce_powerup_limit_addr, u(p), POWER_TRIGGER);
        break;
    case POWER_GRAB:
        sound = YOU_SND_POWERUP;
        ++p->powers[POWER_GRAB];
        watcall(game::you_enforce_powerup_limit_addr, u(p), POWER_SPOOGE);
        break;
    case POWER_SPOOGE:
        sound = YOU_SND_POWERUP;
        ++p->powers[POWER_SPOOGE];
        watcall(game::you_enforce_powerup_limit_addr, u(p), POWER_GRAB);
        break;
    case POWER_GOLDFLAME:
        sound = YOU_SND_POWERUP;
        ++p->powers[POWER_GOLDFLAME];
        break;
    case POWER_TRIGGER:
        p->triggers_used = 0;
        sound = YOU_SND_POWERUP;
        ++p->powers[POWER_TRIGGER];
        watcall(game::you_enforce_powerup_limit_addr, u(p), POWER_PUNCH);
        watcall(game::you_enforce_powerup_limit_addr, u(p), POWER_JELLY);
        break;
    case POWER_JELLY:
        sound = YOU_SND_JELLY;
        ++p->powers[POWER_JELLY];
        watcall(game::you_enforce_powerup_limit_addr, u(p), POWER_TRIGGER);
        break;
    case POWER_DISEASE3:
        watcall(game::you_catch_disease_addr, u(p), 1);
        watcall(game::you_catch_disease_addr, u(p), 0);
        watcall(game::you_catch_disease_addr, u(p), 0);
        break;
    case POWER_RANDOM:
        for (int32_t i = 0; i < 200; ++i) {
            pw->type = rand_() % 12;   // written into the power record
            if (you_powerup_forbidden[pw->type] == 0) goto dispatch;
        }
        break;
    default:   // > 12 (unsigned): nothing
        break;
    }
    if (vg_(YOU_VAL_POWER_CAP + pw->type) != 0) {
        if ((int32_t)power_(p, pw->type) > vg_(YOU_VAL_POWER_CAP + pw->type))
            power_(p, pw->type) = (uint8_t)vg_(YOU_VAL_POWER_CAP + pw->type);
    }
    if (pw->type != POWER_DISEASE && pw->type != POWER_DISEASE3) {
        ++p->pickups;
        if (p->pickups >= YOU_PICKUP_STREAK_FIRST &&
            ((int32_t)p->pickups - (int32_t)YOU_PICKUP_STREAK_FIRST) % (int32_t)YOU_PICKUP_STREAK_EVERY == 0)
            sound = YOU_SND_STREAK;
        if (p->pickups > YOU_PICKUP_STREAK_MAX) p->pickups = YOU_PICKUP_STREAK_FIRST;
    }
    if (sound != -1) tunes_((uint32_t)sound);
    if (mode_() == 0) return 0;
    if (pw->type == POWER_DISEASE) return send_disease_(p);
    const uint32_t powers = u(p) + 0x56;
    return watcall(game::net1_send_player_powers_addr, (uint32_t)index_(p), powers, powers, YOU_REC_SIZE);
}

// the unknown-control fatal: sprintf("you_getinput(): unknown input type (.intype): %u\n", control), clue,
// misc_fatal_exit(0x69) (the original falls on into the common tail if it ever returned)
void getinput_fatal_(uint32_t control) {
    char buf[0xac] = {0};
    const uint32_t args[3] = {u(buf), k_fmt_intype, control};
    cdecl_call(game::sprintf_addr, 3, args);
    watcall(game::clue_addr, u(buf));
    watcall(game::misc_fatal_exit_addr, YOU_FATAL_CODE);
}

inline bool key_(uint32_t keydef_addr) { return G(uint8_t, 0x4a2ba0 + G(uint32_t, keydef_addr)) != 0; }

// you_getinput 0x41e61e (p): the original's jump table (0x41e65e, 5 entries, `ja` on the control byte):
// 0 -> EAX 0; 1 (AI) -> nothing read; 2 keyboard (set 0 / 1 by num): keys up, down, left, right -> want N, S, W, E,
// then btn1, btn2; 3 joystick: joy_get(num, &x, &y, &buttons), stick up with buttons 0x4a / 0x8a -> kface
// player = index / -1 and net1_send_selected_player; y < 0x1e N, x < 0x1e W, y > 0x46 S, x > 0x46 E, bit 0 btn1,
// bit 1 btn2; 4 network: net_get_player_state; moved -> godir = dir; x, y, dir, anim from it; a BRICK under the
// player -> map_set_cell(col, row, 0); > 4 -> fatal. Then (all but 0): more than one wanted direction with any
// of them open -> every closed direction (all 4 tested) unwanted. godir = the last wanted d, if any. EAX 1.
uint32_t you_getinput_(you_player* p) {
    int32_t godir = -1;
    int32_t want[4];
    for (int32_t d = 0; d < 4; ++d) want[d] = 0;
    const uint8_t control = p->control;
    switch (control) {
    case YOU_CTRL_OFF:
        return 0;
    case YOU_CTRL_AI:
        break;
    case YOU_CTRL_KEYBOARD:
        if (p->control_num != 0) {
            if (key_(0x4645e4)) want[0] = 1;
            if (key_(0x4645ec)) want[2] = 1;
            if (key_(0x4645f0)) want[3] = 1;
            if (key_(0x4645e8)) want[1] = 1;
            if (key_(0x4645f4)) p->btn1 = 1;
            if (key_(0x4645f8)) p->btn2 = 1;
        } else {
            if (key_(0x4645bc)) want[0] = 1;
            if (key_(0x4645c4)) want[2] = 1;
            if (key_(0x4645c8)) want[3] = 1;
            if (key_(0x4645c0)) want[1] = 1;
            if (key_(0x4645cc)) p->btn1 = 1;
            if (key_(0x4645d0)) p->btn2 = 1;
        }
        break;
    case YOU_CTRL_JOYSTICK: {
        int32_t jx = 0, jy = 0, jb = 0;   // uninitialised in the original; joy_get always writes all three
        watcall(game::joy_get_addr, (uint32_t)p->control_num, u(&jx), u(&jy), u(&jb));
        if (jy < (int32_t)YOU_JOY_LOW) {
            if (jb == (int32_t)YOU_JOY_KFACE_ON) {
                you_kface_player = index_(p);
                watcall(game::net1_send_selected_player_addr, (uint32_t)you_kface_player);
            }
            if (jb == (int32_t)YOU_JOY_KFACE_OFF) {
                you_kface_player = -1;
                watcall(game::net1_send_selected_player_addr, (uint32_t)you_kface_player);
            }
        }
        if (jy < (int32_t)YOU_JOY_LOW) want[0] = 1;
        if (jx < (int32_t)YOU_JOY_LOW) want[3] = 1;
        if (jy > (int32_t)YOU_JOY_HIGH) want[2] = 1;
        if (jx > (int32_t)YOU_JOY_HIGH) want[1] = 1;
        if (jb & 1) p->btn1 = 1;
        if (jb & 2) p->btn2 = 1;
        break;
    }
    case YOU_CTRL_NET: {
        // uninitialised in the original; net_get_player_state writes them all for an index 0..9 (always here)
        int32_t na = 0, nx = 0, ny = 0, ndir = 0, nanim = 0;
        const uint32_t args[2] = {u(&ndir), u(&nanim)};
        watcall_stack(game::net_get_player_state_addr, 2, args, (uint32_t)index_(p), u(&na), u(&nx), u(&ny));
        if (p->x != nx || p->y != ny) p->godir = (int16_t)ndir;
        p->x = nx;
        p->y = ny;
        p->dir = (int16_t)ndir;
        p->anim = (uint16_t)nanim;
        int32_t r = row_(p->y);
        int32_t c = col_(p->x);
        if ((int32_t)watcall(game::map_cell_addr, (uint32_t)c, (uint32_t)r) == MAP_CELL_BRICK) {
            r = row_(p->y);
            c = col_(p->x);
            watcall(game::map_set_cell_addr, (uint32_t)c, (uint32_t)r, 0);
        }
        break;
    }
    default:
        getinput_fatal_(control);
        break;
    }
    int32_t wanted = 0;
    for (int32_t d = 0; d < 4; ++d)
        if (want[d] != 0) ++wanted;
    if (wanted > 1) {
        int32_t open = 0;
        for (int32_t d = 0; d < 4; ++d) {
            if (want[d] == 0) continue;
            const int32_t c = add_(dx_(d), col_(p->x));
            const int32_t r = add_(dy_(d), row_(p->y));
            if (walkable_(c, r) != 0) ++open;
        }
        if (open != 0) {
            for (int32_t d = 0; d < 4; ++d) {
                const int32_t c = add_(dx_(d), col_(p->x));
                const int32_t r = add_(dy_(d), row_(p->y));
                if (walkable_(c, r) == 0) want[d] = 0;
            }
        }
    }
    for (int32_t d = 0; d < 4; ++d)
        if (want[d] != 0) godir = d;
    if (godir != -1) p->godir = (int16_t)godir;
    return 1;
}

// you_drop_bomb 0x41eb13 (p, col, row, delay_frames): type jelly 2 / regular 0, or trigger 1 (++triggers_used)
// while triggers_used < powers[0]; range = powers[1] (SHORT_FLAME 1, goldflame max(arena_w, arena_h)); fuse =
// fuse_frames (SHORT_FUSE / 3); net game: id = index * 25 + bomb_serial, bomb_serial wraps at 25.
// bomb_place(col, row, type, colour; owner, range, fuse, delay, id, 0), then net1_send_bomb_drop(col, row, type,
// colour; owner, range, fuse, delay, id). EAX = the send's.
uint32_t you_drop_bomb_(you_player* p, int32_t col, int32_t row, int32_t delay) {
    int32_t type = BOMB_REGULAR;
    if (p->powers[POWER_JELLY] != 0) type = BOMB_JELLY;
    if (p->powers[POWER_TRIGGER] > 0 && p->triggers_used < p->powers[POWER_BOMB]) {
        type = BOMB_TRIGGER;
        ++p->triggers_used;
    }
    int32_t range = p->powers[POWER_FLAME];
    int32_t fuse = p->fuse_frames;
    if (p->diseases[YOU_DIS_SHORT_FLAME] != 0) range = 1;
    if (p->powers[POWER_GOLDFLAME] != 0) range = map_arena_w > map_arena_h ? map_arena_w : map_arena_h;
    if (p->diseases[YOU_DIS_SHORT_FUSE] != 0) fuse /= 3;
    int32_t id = 0;
    if (mode_() != 0) {
        id = add_(p->bomb_serial, mul_(p->index, YOU_BOMB_ID_STRIDE));
        ++p->bomb_serial;
        if (p->bomb_serial >= (int32_t)YOU_BOMB_ID_STRIDE) p->bomb_serial = 0;
    }
    const uint32_t owner = (uint32_t)(int32_t)p->index;
    const uint32_t place_args[6] = {owner, (uint32_t)range, (uint32_t)fuse, (uint32_t)delay, (uint32_t)id, 0};
    watcall_stack(game::bomb_place_addr, 6, place_args, (uint32_t)col, (uint32_t)row, (uint32_t)type, p->color);
    const uint32_t send_args[5] = {(uint32_t)(int32_t)p->index, (uint32_t)range, (uint32_t)fuse, (uint32_t)delay,
                                   (uint32_t)id};
    return watcall_stack(game::net1_send_bomb_drop_addr, 5, send_args, (uint32_t)col, (uint32_t)row,
                         (uint32_t)type, p->color);
}

// player_step 0x41ec84 (p): while travel > 0: step = 0; godir -1 -> only the tail. Else dir = godir; along /
// perp from the pixel offsets; one pixel before the centre -> warp (action 6, target -> spawn_x/_y, sound 0x532)
// / trampoline (anim 1, action 5, sound 0x15e); at the centre with kick -> bomb_kick a bomb ahead whose next cell
// is walkable (action 1); open ahead (or before the centre) -> step dir, plus a diagonal back onto the lane
// (dir = it); blocked -> slide round the corner when both cells are walkable, or snap back to the centre.
// x/y += step; not dying -> a flame here and you_kill -> EAX 1 (no tail). A visible power-up here (dying or not)
// -> pickup + power_remove. ++anim. Tail: ++steps, travel -= 100. EAX 0.
uint32_t player_step_(you_player* p) {
    while (p->travel > 0) {
        p->step_dx = 0;
        p->step_dy = 0;
        if (p->godir != -1) {
            p->dir = p->godir;
            const int32_t ox = (int32_t)watcall(game::map_px_offset_x_addr, (uint32_t)p->x);
            const int32_t oy = (int32_t)watcall(game::map_px_offset_y_addr, (uint32_t)p->y);
            const int32_t along = add_(mul_(ox, dx_(p->godir)), mul_(oy, dy_(p->godir)));
            const int32_t perp = sub_(mul_(oy, dx_(p->godir)), mul_(ox, dy_(p->godir)));
            int32_t nc = add_(dx_(p->godir), col_(p->x));
            int32_t nr = add_(dy_(p->godir), row_(p->y));
            if (along == -1) {
                const int32_t r = row_(p->y);
                const int32_t c = col_(p->x);
                world_extra* e = (world_extra*)watcall(game::extra_at_cell_addr, (uint32_t)c, (uint32_t)r);
                if (e != 0) {
                    if (e->type == EXTRA_WARP) {
                        p->action = YOU_ACT_WARP_IN;
                        p->action_frame = 0;
                        int32_t tc = 0, tr = 0;   // always written by extra_warp_target
                        watcall(game::extra_warp_target_addr, u(e), u(&tc), u(&tr));
                        p->spawn_x = (int32_t)watcall(game::map_col_to_px_addr, (uint32_t)tc);
                        p->spawn_y = (int32_t)watcall(game::map_row_to_px_addr, (uint32_t)tr);
                        tunes_(YOU_SND_WARP);
                    }
                    if (e->type == EXTRA_TRAMPOLINE) {
                        e->anim = 1;
                        p->action = YOU_ACT_TRAMPOLINE;
                        p->action_frame = 0;
                        tunes_(YOU_SND_TRAMPOLINE);
                    }
                }
            }
            if (along == 0 && p->powers[POWER_KICKER] != 0) {
                bomb_rec* b = (bomb_rec*)watcall(game::bomb_at_addr, (uint32_t)nc, (uint32_t)nr);
                if (b != 0) {
                    const int32_t c2 = add_(nc, dx_(p->godir));
                    const int32_t r2 = add_(nr, dy_(p->godir));
                    if (walkable_(c2, r2) != 0) {
                        watcall(game::bomb_kick_addr, u(b), (uint32_t)(int32_t)p->godir);
                        if (p->action != YOU_ACT_KICK) {
                            p->action = YOU_ACT_KICK;
                            p->action_frame = 0;
                        }
                    }
                }
            }
            if (along < 0 || walkable_(nc, nr) != 0) {
                p->step_dx = dx_(p->dir);
                p->step_dy = dy_(p->dir);
                if (perp != 0) {
                    int32_t t = 0;
                    if (perp < 0) t = (p->godir + 1) & 3;
                    if (perp > 0) t = (p->godir - 1) & 3;
                    p->step_dx = add_(p->step_dx, dx_(t));
                    p->step_dy = add_(p->step_dy, dy_(t));
                    p->dir = (int16_t)t;
                }
            } else if (perp < 0) {
                nc = add_(dx_((p->godir - 1) & 3), col_(p->x));
                nr = add_(dy_((p->godir - 1) & 3), row_(p->y));
                if (walkable_(nc, nr) != 0) {
                    nc = add_(nc, dx_(p->godir));
                    nr = add_(nr, dy_(p->godir));
                    if (walkable_(nc, nr) != 0) {
                        const int32_t t = (p->godir - 1) & 3;
                        p->step_dx = dx_(t);
                        p->step_dy = dy_(t);
                    }
                }
            } else if (perp > 0) {
                nc = add_(dx_((p->godir + 1) & 3), col_(p->x));
                nr = add_(dy_((p->godir + 1) & 3), row_(p->y));
                if (walkable_(nc, nr) != 0) {
                    nc = add_(nc, dx_(p->godir));
                    nr = add_(nr, dy_(p->godir));
                    if (walkable_(nc, nr) != 0) {
                        const int32_t t = (p->godir + 1) & 3;
                        p->step_dx = dx_(t);
                        p->step_dy = dy_(t);
                    }
                }
            } else if (along > 0) {
                p->step_dx = mul_(dx_((p->godir + 2) & 3), along);
                p->step_dy = mul_(dy_((p->godir + 2) & 3), along);
            }
            const int32_t nx = add_(p->x, p->step_dx);
            const int32_t ny = add_(p->y, p->step_dy);
            p->x = nx;
            p->y = ny;
            if (p->dying == 0) {
                const int32_t r = row_(p->y);
                const int32_t c = col_(p->x);
                flame_rec* f = (flame_rec*)watcall(game::flame_at_addr, (uint32_t)c, (uint32_t)r);
                if (f != 0 && watcall(game::you_kill_addr, u(p), (uint32_t)(int32_t)f->owner) != 0) return 1;
            }
            const int32_t r = row_(p->y);
            const int32_t c = col_(p->x);
            power_rec* pw = (power_rec*)watcall(game::power_at_addr, (uint32_t)c, (uint32_t)r);
            if (pw != 0 && pw->state == POWER_STATE_VISIBLE) {
                watcall(game::you_pickup_powerup_addr, u(p), u(pw));
                watcall(game::power_remove_addr, u(pw));
            }
            ++p->anim;
        }
        ++you_stat_steps;
        p->travel = sub_(p->travel, YOU_STEP);
    }
    return 0;
}

// you_spawn_sparkle 0x420d4e (p): the first free sparkle only: value 0x3f2 set and clock_get_elapsed() >= it
// (value, clock, value) -> EAX that value; rand() % 6 == 0 -> EAX rand() / 6; else active 1, state 0, x = p->x +
// rand() % 40 - 20, y = p->y + rand() % 50 - 0x30 (EAX = y). All 100 busy -> EAX = &sparkles[99].
uint32_t you_spawn_sparkle_(you_player* p) {
    world_sparkle* const base = effect_sparkles;
    world_sparkle* s = base;
    for (int32_t i = 0; i < (int32_t)SPARKLE_COUNT; ++i, ++s) {
        if (s->active != 0) continue;
        if (vg_(YOU_VAL_SPARKLE_SECONDS) != 0) {
            const int32_t el = (int32_t)watcall(game::clock_get_elapsed_addr);
            const int32_t v = vg_(YOU_VAL_SPARKLE_SECONDS);
            if (el >= v) return (uint32_t)v;
        }
        const int32_t r = rand_();
        if (r % 6 == 0) return (uint32_t)(r / 6);
        s->active = 1;
        s->state = 0;
        s->x = sub_(add_(p->x, rand_() % 40), 0x14);
        s->y = sub_(add_(p->y, rand_() % 50), 0x30);
        return (uint32_t)s->y;
    }
    return u(base) + (SPARKLE_COUNT - 1) * sizeof(world_sparkle);
}

// you_bomb_on_head 0x421f7e (p): net game -> EAX mode. stun 0x10, action 3, action_frame 0; mode again. k =
// rand() % max(value 0x29f, 1) + value 0x29e (read after the rand); k times: up to 200 x { t = rand() % 15;
// powers[t] > value(0x32+t) -> power_drop(p, t), --powers[t], stop }. A negative k runs to -1 through 2^32.
// EAX: value 0x29e (k == 0), p + t (last item dropped) or 199 (last search failed).
uint32_t you_bomb_on_head_(you_player* p) {
    uint32_t m = mode_();
    if (m != 0) return m;
    p->stun = YOU_STUN_FRAMES;
    p->action = YOU_ACT_STUNNED;
    p->action_frame = 0;
    m = mode_();
    if (m != 0) return m;
    const int32_t n = vg_(YOU_VAL_HEAD_DROPS_RAND) > 1 ? vg_(YOU_VAL_HEAD_DROPS_RAND) : 1;
    const int32_t rem = rand_() % n;
    const int32_t base = vg_(YOU_VAL_HEAD_DROPS);
    uint32_t eax = (uint32_t)base;
    uint32_t k = (uint32_t)add_(rem, base);
    while (--k != 0xffffffffu) {
        int32_t i = 0;
        for (;; ++i) {
            if (i >= 200) {
                eax = 199;
                break;
            }
            const int32_t t = rand_() % (int32_t)YOU_POWER_SLOTS;
            if ((int32_t)power_(p, t) > vg_(YOU_VAL_START_POWER + t)) {
                power_drop_(p, t);
                --power_(p, t);
                eax = u(p) + (uint32_t)t;
                break;
            }
        }
    }
    return eax;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(you_enforce_powerup_limits) { return you_enforce_powerup_limits_((you_player*)a.eax); }
ADAPTER(you_die) { return you_die_((you_player*)a.eax, (int32_t)a.edx); }
ADAPTER(you_die_remote) { return you_die_remote_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx); }
ADAPTER(you_kill) { return you_kill_((you_player*)a.eax, (int32_t)a.edx); }
ADAPTER(you_cure_diseases) { return you_cure_diseases_((you_player*)a.eax); }
ADAPTER(you_catch_disease) { return you_catch_disease_((you_player*)a.eax, (int32_t)a.edx); }
ADAPTER(you_enforce_powerup_limit) { return you_enforce_powerup_limit_((you_player*)a.eax, (int32_t)a.edx); }
ADAPTER(you_pickup_powerup) { return you_pickup_powerup_((you_player*)a.eax, (power_rec*)a.edx); }
ADAPTER(you_getinput) { return you_getinput_((you_player*)a.eax); }
ADAPTER(you_drop_bomb) {
    return you_drop_bomb_((you_player*)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx);
}
ADAPTER(player_step) { return player_step_((you_player*)a.eax); }
ADAPTER(you_spawn_sparkle) { return you_spawn_sparkle_((you_player*)a.eax); }
ADAPTER(you_bomb_on_head) { return you_bomb_on_head_((you_player*)a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// Sounds (tunes_play / tunes_play_exact): you_die, you_die_remote and you_kill (through you_die),
// you_catch_disease (with_sound), you_pickup_powerup, player_step (warp / trampoline, bomb_kick, you_kill,
// pickups) are not shadowed. The net sends do nothing in a local game. The player records are static data;
// the heap holds the power-up / bomb / extra records, the map cells and the sparkles.
PORT_FN(you_enforce_powerup_limits, you_enforce_powerup_limits_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_die, you_die_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(you_die_remote, you_die_remote_in, 0, fp_heap, PORT_NO_SHADOW, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(you_kill, you_kill_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(you_cure_diseases, you_cure_diseases_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_catch_disease, you_catch_disease_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(you_enforce_powerup_limit, you_enforce_powerup_limit_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(you_pickup_powerup, you_pickup_powerup_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(you_getinput, you_getinput_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_drop_bomb, you_drop_bomb_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(player_step, player_step_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_spawn_sparkle, you_spawn_sparkle_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(you_bomb_on_head, you_bomb_on_head_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
