// bmport -- rewrites from bombs.c (see bomb_lib.h): the two per-frame entry points around bomb_update (which
// itself stays in NASM), counting / stopping / freeing a player's bombs, kicking and punching (local start,
// the player-side test, the net-received variants), grabbing, the trigger detonation / untrigger, the net
// position update and the AI's influence grid accessors.
//
// Every call to another game function goes through its original address; registers the original leaves
// untouched on the way into a callee are passed through, and EAX at each return is what the original leaves
// there. The searches over the 100 records walk a pointer and an index together: one that runs off the end
// leaves EAX = bomb_list + 99 * 0x98 (the loop step loads the pointer before advancing it).
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "bomb_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }

const uint32_t k_fmt_get = 0x45a2e1;       // "GET (%u,%u) - "
const uint32_t k_fmt_set = 0x45a30d;       // "SET (%u,%u) - "
const uint32_t k_fmt_size = 0x45a2f0;      // "(%u vs %u) - "
const uint32_t k_str_size = 0x45a2fe;      // "Influence size"
const uint32_t k_dir_dx = 0x45becc;
const uint32_t k_dir_dy = 0x45bedc;

// the record at index i (bomb_list read again, as the original does)
inline bomb_rec* rec_(int32_t i) { return (bomb_rec*)(u(bomb_list) + (uint32_t)mul_(i, BOMB_REC_SIZE)); }
// a search's fall-off EAX: the last record's pointer (bomb_list as read at the loop start)
inline uint32_t last_(uint32_t base) { return base + (BOMB_COUNT - 1) * BOMB_REC_SIZE; }
// owner / dir as the original reads them: dword +0x3c / +0x2a, sar 16 (= the word, sign-extended)
inline int32_t owner_(const bomb_rec* b) { return (int32_t)G(uint32_t, u(b) + 0x3c) >> 16; }
inline int32_t dir_(uint32_t rec) { return (int32_t)G(uint32_t, rec + 0x2a) >> 16; }

// bombs_update_late 0x42459a: bomb_update(1) (EDX/EBX/ECX the caller's); its EAX.
uint32_t bombs_update_late_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    return watcall(game::bomb_update_addr, 1, edx, ebx, ecx);
}

// bombs_update_early 0x4245b9: bomb_update(0), then bombs_pending_age (EAX = bomb_update's, which pending_age
// leaves untouched when the table is null); pending_age's EAX.
uint32_t bombs_update_early_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    const uint32_t r = watcall(game::bomb_update_addr, 0, edx, ebx, ecx);
    return watcall(game::bombs_pending_age_addr, r, edx, ebx, ecx);
}

// bombs_count_owned 0x4245da: live records (state != 0) whose owner word (sign-extended) == owner. EAX = count.
uint32_t bombs_count_owned_(int32_t owner) {
    int32_t n = 0;
    bomb_rec* b = bomb_list;
    for (int32_t i = 0; i < (int32_t)BOMB_COUNT; ++i, ++b)
        if (b->state != 0 && owner_(b) == owner) ++n;
    return (uint32_t)n;
}

// bomb_start_kick 0x42464b (bomb, dir): dir != bomb dir or still -> tunes_play(0x78). Moving and a new dir ->
// snap x/y to the cell (px_to_col -> col_to_px, px_to_row -> row_to_px), motion 0, travel 0. Then dir (word)
// = dir, motion 1, speed = value_get(0x12c). The stop flag is left alone. EAX = bomb.
uint32_t bomb_start_kick_(bomb_rec* b, int32_t dir, uint32_t ebx, uint32_t ecx) {
    if (dir_(u(b)) != dir || b->motion == 0)
        watcall(game::tunes_play_addr, BOMB_SND_KICK, (uint32_t)dir, ebx, ecx);
    if (b->motion != 0 && dir_(u(b)) != dir) {
        uint32_t c = watcall(game::map_px_to_col_addr, (uint32_t)b->x, (uint32_t)dir, ebx, ecx);
        b->x = (int32_t)watcall(game::map_col_to_px_addr, c, (uint32_t)dir, ebx, ecx);
        c = watcall(game::map_px_to_row_addr, (uint32_t)b->y, (uint32_t)b->x, ebx, ecx);
        b->y = (int32_t)watcall(game::map_row_to_px_addr, c, (uint32_t)b->x, ebx, ecx);
        b->motion = 0;
        b->travel = 0;
    }
    b->dir = (int16_t)dir;
    b->motion = BOMB_ROLLING;
    b->speed = (int32_t)watcall(game::value_get_addr, BOMB_VAL_KICK_SPEED, u(b), ebx, ecx);
    return u(b);
}

// bomb_kick 0x424708 (bomb, dir): motion 0 or 1 -> local (sim 9): bomb_start_kick (EAX bomb); else
// net1_send_bomb_push(id, dir) (its EAX). Other motions: nothing, EAX = bomb.
uint32_t bomb_kick_(bomb_rec* b, int32_t dir, uint32_t ebx, uint32_t ecx) {
    if (b->motion != 0 && b->motion != 1) return u(b);
    if (b->sim == BOMB_SIM_LOCAL) return watcall(game::bomb_start_kick_addr, u(b), (uint32_t)dir, ebx, ecx);
    return watcall(game::net1_send_bomb_push_addr, (uint32_t)b->id, (uint32_t)dir, ebx, ecx);
}

// bomb_net_kick 0x42475f (id, dir): the first live record with that id -> bomb_start_kick (EAX bomb); none:
// EAX = bomb_list + 99*0x98.
uint32_t bomb_net_kick_(int32_t id, uint32_t dir, uint32_t ebx, uint32_t ecx) {
    const uint32_t base = u(bomb_list);
    bomb_rec* b = (bomb_rec*)base;
    for (int32_t i = 0; i < (int32_t)BOMB_COUNT; ++i, ++b)
        if (b->state != 0 && b->id == id) return watcall(game::bomb_start_kick_addr, u(b), dir, ebx, ecx);
    return last_(base);
}

// bombs_stop_rolling_owned 0x4247c5 (owner): live records of that owner, not jelly (type != 2), rolling
// (motion == 1): stop = 1. EAX = bomb_list + 99*0x98.
uint32_t bombs_stop_rolling_owned_(int32_t owner) {
    const uint32_t base = u(bomb_list);
    bomb_rec* b = (bomb_rec*)base;
    for (int32_t i = 0; i < (int32_t)BOMB_COUNT; ++i, ++b)
        if (b->state != 0 && owner_(b) == owner && b->type != BOMB_JELLY && b->motion == BOMB_ROLLING) b->stop = 1;
    return last_(base);
}

// bomb_free 0x424841 (bomb): state = 0. EAX = bomb.
uint32_t bomb_free_(bomb_rec* b) {
    b->state = 0;
    return u(b);
}

// bomb_net_remove 0x424864 (id): the first live record with that id -> bomb_free (EAX bomb); none: EAX =
// bomb_list + 99*0x98.
uint32_t bomb_net_remove_(int32_t id, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    const uint32_t base = u(bomb_list);
    bomb_rec* b = (bomb_rec*)base;
    for (int32_t i = 0; i < (int32_t)BOMB_COUNT; ++i, ++b)
        if (b->state != 0 && b->id == id) return watcall(game::bomb_free_addr, u(b), edx, ebx, ecx);
    return last_(base);
}

// bomb_start_punch 0x4248c6 (bomb, dir): snap x/y to the cell; motion 0; travel 0; dir (word) = dir; motion 2;
// speed = value_get(0x12d); stop 0; bounces 0; flight 0; punch_x0/_y0 = x/y; holder = 0 (the player's +0x94
// back-link stays). No sound. EAX = bomb.
uint32_t bomb_start_punch_(bomb_rec* b, int32_t dir, uint32_t ebx, uint32_t ecx) {
    uint32_t c = watcall(game::map_px_to_col_addr, (uint32_t)b->x, (uint32_t)dir, ebx, ecx);
    b->x = (int32_t)watcall(game::map_col_to_px_addr, c, (uint32_t)dir, ebx, ecx);
    c = watcall(game::map_px_to_row_addr, (uint32_t)b->y, (uint32_t)b->x, ebx, ecx);
    b->y = (int32_t)watcall(game::map_row_to_px_addr, c, (uint32_t)b->x, ebx, ecx);
    b->motion = 0;
    b->travel = 0;
    b->dir = (int16_t)dir;
    b->motion = BOMB_FLYING;
    b->speed = (int32_t)watcall(game::value_get_addr, BOMB_VAL_PUNCH_SPEED, u(b), ebx, ecx);
    b->stop = 0;
    b->bounces = 0;
    b->flight = 0;
    b->punch_x0 = b->x;
    b->punch_y0 = b->y;
    b->holder = 0;
    return u(b);
}

// bomb_punch 0x424987 (bomb, dir): motion 0, 1 or 3 -> local (sim 9): bomb_start_punch (EAX bomb); else
// net1_send_bomb_kick(id, dir) (its EAX). Other motions: EAX = bomb.
uint32_t bomb_punch_(bomb_rec* b, int32_t dir, uint32_t ebx, uint32_t ecx) {
    if (b->motion != 0 && b->motion != 1 && b->motion != 3) return u(b);
    if (b->sim == BOMB_SIM_LOCAL) return watcall(game::bomb_start_punch_addr, u(b), (uint32_t)dir, ebx, ecx);
    return watcall(game::net1_send_bomb_kick_addr, (uint32_t)b->id, (uint32_t)dir, ebx, ecx);
}

// bomb_net_punch 0x4249ea (id, dir): the first live record with that id -> bomb_start_punch (EAX bomb); none:
// EAX = bomb_list + 99*0x98.
uint32_t bomb_net_punch_(int32_t id, uint32_t dir, uint32_t ebx, uint32_t ecx) {
    const uint32_t base = u(bomb_list);
    bomb_rec* b = (bomb_rec*)base;
    for (int32_t i = 0; i < (int32_t)BOMB_COUNT; ++i, ++b)
        if (b->state != 0 && b->id == id) return watcall(game::bomb_start_punch_addr, u(b), dir, ebx, ecx);
    return last_(base);
}

// player_punch_bomb 0x424a50 (player): col = px_to_col(p->x) + dir_dx[p->dir], row = px_to_row(p->y) +
// dir_dy[p->dir] (dir unchecked); bomb_at(col, row) -> bomb_punch(b, p->dir), tunes_play(0x96) (also for a
// remote bomb or one bomb_punch ignores). EAX = 1.
uint32_t player_punch_bomb_(uint32_t p, uint32_t ebx, uint32_t ecx) {
    uint32_t off = (uint32_t)dir_(p) << 2;
    const int32_t col = add_(G(int32_t, k_dir_dx + off),
                             (int32_t)watcall(game::map_px_to_col_addr, G(uint32_t, p + 0x1c), off, ebx, ecx));
    off = (uint32_t)dir_(p) << 2;
    const int32_t row = add_(G(int32_t, k_dir_dy + off),
                             (int32_t)watcall(game::map_px_to_row_addr, G(uint32_t, p + 0x20), off, ebx, ecx));
    const uint32_t b = watcall(game::bomb_at_addr, (uint32_t)col, (uint32_t)row, ebx, ecx);
    if (b) {
        const int32_t dir = dir_(p);
        watcall(game::bomb_punch_addr, b, (uint32_t)dir, ebx, ecx);
        // (EDX here is whatever bomb_punch left; tunes_play saves it and takes only EAX)
        watcall(game::tunes_play_addr, BOMB_SND_PUNCH, (uint32_t)dir, ebx, ecx);
    }
    return 1;
}

// player_grab_bomb 0x424af4 (bomb, player): bomb->holder = player; player->held_bomb = bomb (in that order);
// motion 3; stop 0; tunes_play(0xaa) (EDX = player). EAX = tunes_play's.
uint32_t player_grab_bomb_(bomb_rec* b, bomb_player_view* p, uint32_t ebx, uint32_t ecx) {
    b->holder = p;
    p->held_bomb = b;
    b->motion = BOMB_CARRIED;
    b->stop = 0;
    return watcall(game::tunes_play_addr, BOMB_SND_GRAB, u(p), ebx, ecx);
}

// player_detonate_trigger_bomb 0x424b41 (owner): best = frame_no; among live records of that owner with
// type 1 and motion not 3/2, the first with placed_frame < best (signed, strict) becomes best. Found ->
// bombs_queue_explode(b, 0) (EBX = bomb_list), net1_send_bomb_update(id, x, y, 0) (its EAX; it checks the net
// mode itself). None: EAX = bomb_list + 99*0x98.
uint32_t player_detonate_trigger_bomb_(int32_t owner, uint32_t ecx) {
    int32_t best = world_frame_no;
    int32_t idx = -1;
    const uint32_t base = u(bomb_list);
    bomb_rec* b = (bomb_rec*)base;
    for (int32_t i = 0; i < (int32_t)BOMB_COUNT; ++i, ++b) {
        if (b->state == 0 || owner_(b) != owner || b->type != BOMB_TRIGGER) continue;
        if (b->motion == BOMB_CARRIED || b->motion == BOMB_FLYING) continue;
        if (b->placed_frame >= best) continue;
        best = b->placed_frame;
        idx = i;
    }
    if (idx == -1) return last_(base);
    watcall(game::bombs_queue_explode_addr, u(rec_(idx)), 0, u(bomb_list), ecx);
    const uint32_t y = (uint32_t)rec_(idx)->y;
    const uint32_t x = (uint32_t)rec_(idx)->x;
    return watcall(game::net1_send_bomb_update_addr, (uint32_t)rec_(idx)->id, x, y, 0);
}

// player_untrigger_bombs 0x424c47 (owner): live records of that owner with type 1: type = 0, age (word) = 0.
// EAX = bomb_list + 99*0x98.
uint32_t player_untrigger_bombs_(int32_t owner) {
    const uint32_t base = u(bomb_list);
    bomb_rec* b = (bomb_rec*)base;
    for (int32_t i = 0; i < (int32_t)BOMB_COUNT; ++i, ++b)
        if (b->state != 0 && owner_(b) == owner && b->type == BOMB_TRIGGER) {
            b->type = BOMB_REGULAR;
            b->age = 0;
        }
    return last_(base);
}

// bomb_net_set_pos 0x424cbe (id, x, y, motion): the first live record with that id: x, y, motion (word) = the
// args (no sim test), EAX = the motion argument (full ECX); none: EAX = bomb_list + 99*0x98.
uint32_t bomb_net_set_pos_(int32_t id, uint32_t x, uint32_t y, uint32_t motion) {
    const uint32_t base = u(bomb_list);
    bomb_rec* b = (bomb_rec*)base;
    for (int32_t i = 0; i < (int32_t)BOMB_COUNT; ++i, ++b)
        if (b->state != 0 && b->id == id) {
            b->x = (int32_t)x;
            b->y = (int32_t)y;
            b->motion = (int16_t)motion;
            return motion;
        }
    return last_(base);
}

// the influence bound check's fatal path (gnw_debug_print x 2, clue, misc_fatal_exit(0x69)); the caller
// carries on should it return
void influence_fatal_(uint32_t fmt, int32_t col, int32_t row, int32_t idx) {
    const uint32_t a1[3] = {fmt, (uint32_t)col, (uint32_t)row};
    cdecl_call(game::gnw_debug_print_addr, 3, a1);
    const uint32_t a2[3] = {k_fmt_size, (uint32_t)idx, (uint32_t)bombs_influence_bytes};
    cdecl_call(game::gnw_debug_print_addr, 3, a2);
    watcall(game::clue_addr, k_str_size);
    watcall(game::misc_fatal_exit_addr, BOMB_FATAL_CODE);
}

// bombs_influence_get 0x424d37 (col, row): off the grid -> 0. idx = row * arena_w + col; idx < 0 or >=
// bombs_influence_bytes (a BYTE count) -> fatal. EAX = influence[idx].
uint32_t bombs_influence_get_(int32_t col, int32_t row) {
    if (col < 0 || col >= map_arena_w || row < 0 || row >= map_arena_h) return 0;
    const int32_t idx = add_(col, mul_(map_arena_w, row));
    if (idx < 0 || idx >= bombs_influence_bytes) influence_fatal_(k_fmt_get, col, row, idx);
    return G(uint32_t, u(bombs_influence) + ((uint32_t)idx << 2));
}

// bombs_influence_set 0x424dfe (col, row, value): off the grid -> nothing (EAX = col, or row when only
// row >= arena_h). The same idx check / fatal. influence[idx] = value when value > it (signed). EAX = value.
uint32_t bombs_influence_set_(int32_t col, int32_t row, int32_t value) {
    if (col < 0 || col >= map_arena_w || row < 0) return (uint32_t)col;
    if (row >= map_arena_h) return (uint32_t)row;
    const int32_t idx = add_(col, mul_(map_arena_w, row));
    if (idx < 0 || idx >= bombs_influence_bytes) influence_fatal_(k_fmt_set, col, row, idx);
    int32_t* cell = (int32_t*)(u(bombs_influence) + ((uint32_t)idx << 2));
    if (value > *cell) {
        cell = (int32_t*)(u(bombs_influence) + ((uint32_t)idx << 2));
        *cell = value;
    }
    return (uint32_t)value;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(bombs_update_late) { return bombs_update_late_(a.edx, a.ebx, a.ecx); }
ADAPTER(bombs_update_early) { return bombs_update_early_(a.edx, a.ebx, a.ecx); }
ADAPTER(bombs_count_owned) { return bombs_count_owned_((int32_t)a.eax); }
ADAPTER(bomb_start_kick) { return bomb_start_kick_((bomb_rec*)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(bomb_kick) { return bomb_kick_((bomb_rec*)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(bomb_net_kick) { return bomb_net_kick_((int32_t)a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(bombs_stop_rolling_owned) { return bombs_stop_rolling_owned_((int32_t)a.eax); }
ADAPTER(bomb_free) { return bomb_free_((bomb_rec*)a.eax); }
ADAPTER(bomb_net_remove) { return bomb_net_remove_((int32_t)a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(bomb_start_punch) { return bomb_start_punch_((bomb_rec*)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(bomb_punch) { return bomb_punch_((bomb_rec*)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(bomb_net_punch) { return bomb_net_punch_((int32_t)a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(player_punch_bomb) { return player_punch_bomb_(a.eax, a.ebx, a.ecx); }
ADAPTER(player_grab_bomb) { return player_grab_bomb_((bomb_rec*)a.eax, (bomb_player_view*)a.edx, a.ebx, a.ecx); }
ADAPTER(player_detonate_trigger_bomb) { return player_detonate_trigger_bomb_((int32_t)a.eax, a.ecx); }
ADAPTER(player_untrigger_bombs) { return player_untrigger_bombs_((int32_t)a.eax); }
ADAPTER(bomb_net_set_pos) { return bomb_net_set_pos_((int32_t)a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(bombs_influence_get) { return bombs_influence_get_((int32_t)a.eax, (int32_t)a.edx); }
ADAPTER(bombs_influence_set) { return bombs_influence_set_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_bomb(const WatcomArgs& a, PortRegion* r, int max) {    // the bomb record (EAX), the heap
    if (max < 1) return 0;
    r[0] = {(void*)a.eax, BOMB_REC_SIZE};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_grab(const WatcomArgs& a, PortRegion* r, int max) {    // the bomb, the player's +0x94, the heap
    if (max < 2) return 0;
    r[0] = {(void*)a.eax, BOMB_REC_SIZE};
    r[1] = {(void*)(a.edx + 0x94), 4};
    return 2 + heap_footprint(a, r + 2, max - 2);
}

// Sounds (tunes_play): bomb_start_kick, bomb_kick and bomb_net_kick (through start_kick), player_punch_bomb,
// player_grab_bomb, and bombs_update_early / _late (through bomb_update) are not shadowed. The net sends of
// bomb_punch (net1_send_bomb_kick) and player_detonate_trigger_bomb (net1_send_bomb_update) do nothing in a
// local game (net1_send / the sender test the mode), so those two stay shadowable.
PORT_FN(bombs_update_late, bombs_update_late_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bombs_update_early, bombs_update_early_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bombs_count_owned, bombs_count_owned_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bomb_start_kick, bomb_start_kick_in, 0, fp_bomb, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(bomb_kick, bomb_kick_in, 0, fp_bomb, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(bomb_net_kick, bomb_net_kick_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(bombs_stop_rolling_owned, bombs_stop_rolling_owned_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bomb_free, bomb_free_in, 0, fp_bomb, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bomb_net_remove, bomb_net_remove_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bomb_start_punch, bomb_start_punch_in, 0, fp_bomb, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(bomb_punch, bomb_punch_in, 0, fp_bomb, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(bomb_net_punch, bomb_net_punch_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(player_punch_bomb, player_punch_bomb_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(player_grab_bomb, player_grab_bomb_in, 0, fp_grab, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(player_detonate_trigger_bomb, player_detonate_trigger_bomb_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(player_untrigger_bombs, player_untrigger_bombs_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bomb_net_set_pos, bomb_net_set_pos_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(bombs_influence_get, bombs_influence_get_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(bombs_influence_set, bombs_influence_set_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
