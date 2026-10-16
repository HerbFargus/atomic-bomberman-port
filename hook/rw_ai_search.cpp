// bmport -- rewrites from search.c and ai.c's setup (see ai_lib.h): the 20-stride search grids (set / get, the
// per-frame obstacle base "ai_danger_map", the reset copy), the walker pool (alloc, init, shutdown), the three
// breadth-first walker searches (search_path_to, search_find_safe_cell, search_find_powerup) and ai_init /
// ai_shutdown / ai_reset.
//
// Every call to another game function goes through its original address (search_* calls among themselves too).
// rand() calls are the game's, in the original's order and number (1 per search, 10 in ai_reset). The three
// searches share one transcribed loop (seed + rounds) with their own goal tests and their own OUT order; the
// goal test is always "search_get_cell(c) == 0 && <goal>", with the get_cell made by the loop.
// EAX at each return is what the original leaves there (worked out per path below).
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "ai_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
inline int32_t rand_() { return (int32_t)watcall(game::rand_addr); }
inline int32_t get_(int32_t x, int32_t y) { return (int32_t)watcall(game::search_get_cell_addr, (uint32_t)x, (uint32_t)y); }
inline void set_(int32_t x, int32_t y, int32_t v) {
    watcall(game::search_set_cell_addr, (uint32_t)x, (uint32_t)y, (uint32_t)v);
}
inline search_walker* alloc_() { return (search_walker*)watcall(game::search_alloc_walker_addr); }
// clue(text); misc_fatal_exit(code) -- does not come back (if it did, the original carries on: so do we)
inline void fatal_(uint32_t text, uint32_t code) {
    watcall(game::clue_addr, text);
    watcall(game::misc_fatal_exit_addr, code);
}
// +1 or -1: rand() % 2 * 2 - 1 (signed idiv; rand is never negative)
inline int32_t turn_() { return (rand_() % 2) * 2 - 1; }

// ---- search_set_cell 0x40902a --------------------------------------------------------------------------------------
// On the arena: search_grid[x*20 + y] = v, EAX = v. Off: nothing; EAX = x (x < 0, x >= w, y < 0) or y (y >= h).
// (The original also clobbers EDX with the byte offset on the write path; EAX only here.)
uint32_t search_set_cell_(int32_t x, int32_t y, int32_t v) {
    if (x < 0 || x >= map_arena_w) return (uint32_t)x;
    if (y < 0) return (uint32_t)x;
    if (y >= map_arena_h) return (uint32_t)y;
    *(int32_t*)((uint32_t)search_grid + (uint32_t)(x * 0x50) + (uint32_t)y * 4u) = v;
    return (uint32_t)v;
}

// ---- search_get_cell 0x409083 --------------------------------------------------------------------------------------
// On the arena: search_grid[x*20 + y]; off: 1.
uint32_t search_get_cell_(int32_t x, int32_t y) {
    if (x < 0 || x >= map_arena_w || y < 0 || y >= map_arena_h) return 1;
    return (uint32_t)*(const int32_t*)((uint32_t)search_grid + (uint32_t)(x * 0x50) + (uint32_t)y * 4u);
}

// ---- ai_danger_map 0x4090e7 ----------------------------------------------------------------------------------------
// Once per frame_no: the OBSTACLE base grid, 1 where map_cell != 0 or bomb_at (both called per cell, row-major
// order y outer, x inner), stored column-major. EAX: frame_no (already built), else the final y (arena_h, or 0).
uint32_t ai_danger_map_(uint32_t ebx, uint32_t ecx) {
    if (world_frame_no == ai_danger_last_frame) return (uint32_t)world_frame_no;
    ai_danger_last_frame = world_frame_no;
    int32_t y = 0;
    for (; y < map_arena_h; ++y) {
        for (int32_t x = 0; x < map_arena_w; ++x) {
            int32_t v = 0;
            if (watcall(game::map_cell_addr, (uint32_t)x, (uint32_t)y, ebx, ecx) != 0) v = 1;
            if (watcall(game::bomb_at_addr, (uint32_t)x, (uint32_t)y, ebx, ecx) != 0) v = 1;
            *(int32_t*)((uint32_t)search_base_grid + (uint32_t)(x * 0x50) + (uint32_t)y * 4u) = v;
        }
    }
    return (uint32_t)y;
}

// ---- search_reset_grid 0x4091a0 ------------------------------------------------------------------------------------
// memcpy(search_grid, search_base_grid, 0x640) (ECX passed through). EAX: memcpy's.
uint32_t search_reset_grid_(uint32_t ecx) {
    return watcall(game::memcpy_addr, u(search_grid), u(search_base_grid), SEARCH_GRID_BYTES, ecx);
}

// ---- search_alloc_walker 0x4091c9 ----------------------------------------------------------------------------------
// The first walker with active == 0: memset 0x18 (active stays 0), EAX = it. None: 0.
uint32_t search_alloc_walker_(uint32_t ecx) {
    search_walker* w = search_walkers;
    for (int32_t i = 0; i < (int32_t)SEARCH_WALKERS; ++i, ++w) {
        if (w->active == 0) {
            watcall(game::memset_addr, u(w), 0, SEARCH_WALKER_SIZE, ecx);
            return u(w);
        }
    }
    return 0;
}

// ---- search_shutdown 0x409231 --------------------------------------------------------------------------------------
// mem_free(walkers, "search.c", 0x2e) with NO null test; walkers = 0. EAX: mem_free's.
uint32_t search_shutdown_(uint32_t ecx) {
    const uint32_t r = watcall(game::mem_free_addr, u(search_walkers), SEARCH_FILE_TAG, SEARCH_LINE_FREE, ecx);
    search_walkers = 0;
    return r;
}

// ---- search_init 0x409264 ------------------------------------------------------------------------------------------
// walkers = mem_calloc(0x18, 100, "search.c", 0x33) (unchecked); misc_register_deinit(search_shutdown). EAX: its.
uint32_t search_init_() {
    search_walkers = (search_walker*)watcall(game::mem_calloc_addr, SEARCH_WALKER_SIZE, SEARCH_WALKERS,
                                             SEARCH_FILE_TAG, SEARCH_LINE_CALLOC);
    return watcall(game::misc_register_deinit_addr, game::search_shutdown_addr, SEARCH_WALKERS, SEARCH_FILE_TAG,
                   SEARCH_LINE_CALLOC);
}

// ---- the shared search body ----------------------------------------------------------------------------------------
// Every walker: active = 0, then memset 0x18. Then the 4 seeds around the start (not marked); a failed alloc is
// the "can't make initial 4 walks!" fatal (0x69).
void clear_and_seed_(int32_t sx, int32_t sy, uint32_t ecx) {
    search_walker* w = search_walkers;
    for (int32_t i = 0; i < (int32_t)SEARCH_WALKERS; ++i, ++w) {
        w->active = 0;
        watcall(game::memset_addr, u(w), 0, SEARCH_WALKER_SIZE, ecx);
    }
    for (int32_t d = 0; d < 4; ++d) {
        const int32_t nx = add_(sx, world_dir_dx[d]);
        const int32_t ny = add_(sy, world_dir_dy[d]);
        if (get_(nx, ny) != 0) continue;
        search_walker* n = alloc_();
        if (n) {
            n->active = 1;
            n->x = nx;
            n->y = ny;
            n->first = d + 1;
            n->dir = d;
            n->fresh = 1;
        } else {
            fatal_(0x458b3d, SEARCH_FATAL_SEED);
        }
    }
}

struct SearchRun {
    int32_t result;     // first dir + 1 of the walker that met the goal; 0 none
    int32_t rounds;
    int32_t peak;
    bool found;
};

// The rounds. goal(c, r, w) is called only after search_get_cell(c, r) == 0 (HERE: the walker's cell; SIDE / AHEAD:
// the neighbour). Exhausted / over max_rounds: found = false, rounds = the incremented count.
template <class Goal>
void run_rounds_(int32_t turn, int32_t max_rounds, Goal& goal, SearchRun& o) {
    o.result = 0;
    o.rounds = 0;
    o.peak = 0;
    o.found = false;
    int32_t live;
    do {
        live = 0;
        search_walker* w = search_walkers;
        for (int32_t i = 0; i < (int32_t)SEARCH_WALKERS; ++i, ++w) {
            if (w->active == 0) continue;
            ++live;
            int32_t blocked = 0;
            if (w->fresh == 2) {            // born this round in a later slot: wait one round
                w->fresh = w->fresh - 1;
                continue;
            }
            if (w->fresh == 0 && get_(w->x, w->y) != 0) blocked = 1;
            w->fresh = 0;
            // HERE
            if (get_(w->x, w->y) == 0 && goal(w->x, w->y, w)) {
                o.result = w->first;
                o.found = true;
                return;
            }
            if (!blocked) set_(w->x, w->y, add_(w->first, SEARCH_MARK));
            // SIDES
            for (int32_t s = -1; s <= 1; s += 2) {
                const uint32_t d = ((uint32_t)(s * turn) + (uint32_t)w->dir) & 3u;
                const int32_t nx = add_(w->x, world_dir_dx[d]);
                const int32_t ny = add_(w->y, world_dir_dy[d]);
                if (get_(nx, ny) == 0 && goal(nx, ny, w)) {
                    o.result = w->first;
                    o.found = true;
                    return;
                }
                if (get_(nx, ny) != 0) continue;
                search_walker* n = alloc_();
                if (n) {
                    ++live;
                    n->active = 1;
                    n->x = nx;
                    n->y = ny;
                    n->first = w->first;
                    n->dir = (int32_t)(((uint32_t)(s * turn) + (uint32_t)w->dir) & 3u);
                    n->fresh = 1;
                    if (u(n) > u(w)) n->fresh = 2;
                    set_(nx, ny, add_(n->first, SEARCH_MARK));
                } else {
                    fatal_(0x458b59, SEARCH_FATAL_CLONE);
                }
            }
            // AHEAD
            const uint32_t d = (uint32_t)w->dir & 3u;
            const int32_t nx = add_(w->x, world_dir_dx[d]);
            const int32_t ny = add_(w->y, world_dir_dy[d]);
            if (get_(nx, ny) == 0 && goal(nx, ny, w)) {
                o.result = w->first;
                o.found = true;
                return;
            }
            if (blocked || get_(nx, ny) != 0) w->active = 0;
            w->x = nx;                      // also when it just died
            w->y = ny;
        }
        if (live > o.peak) o.peak = live;
        ++o.rounds;
        if (o.rounds > max_rounds) {
            live = 0;
            o.result = 0;
        }
    } while (live != 0);
}

// ---- search_path_to 0x4092a1 ---------------------------------------------------------------------------------------
// (sx, sy, tx, ty; max_rounds, *out_dir, *out_rounds, *out_peak) ret 0x10. Goal: the cell == (tx, ty).
// start == target -> OUT at once (walkers untouched; rounds = result = peak = 0). OUT: out_rounds, out_dir,
// out_peak (each when non-null). EAX: the last stored, else ty (start == target), result (found), rounds.
uint32_t search_path_to_(int32_t sx, int32_t sy, int32_t tx, int32_t ty, int32_t max_rounds, int32_t* out_dir,
                         int32_t* out_rounds, int32_t* out_peak, uint32_t ecx) {
    const int32_t turn = turn_();
    watcall(game::search_reset_grid_addr, 0, 0, 0, ecx);
    SearchRun o = {0, 0, 0, false};
    uint32_t eax;
    if (sx == tx && sy == ty) {
        eax = (uint32_t)sy;
    } else {
        clear_and_seed_(sx, sy, ecx);
        auto goal = [&](int32_t c, int32_t r, search_walker*) { return c == tx && r == ty; };
        run_rounds_(turn, max_rounds, goal, o);
        eax = o.found ? (uint32_t)o.result : (uint32_t)o.rounds;
    }
    if (out_rounds) { *out_rounds = o.rounds; eax = (uint32_t)o.rounds; }
    if (out_dir) { *out_dir = o.result; eax = (uint32_t)o.result; }
    if (out_peak) { *out_peak = o.peak; eax = (uint32_t)o.peak; }
    return eax;
}

// ---- search_find_safe_cell 0x40970b --------------------------------------------------------------------------------
// (sx, sy, max_rounds, *out_dir; *out_rounds, *out_peak, *out_x, *out_y) ret 0x10. Goal at a free cell:
// v = bombs_influence_get(c, r); v < best_val (signed) -> best = (c, r), best_val = v, best_dir = first, and then
// v == 0 -> found. Not found: best_dir != 0 -> result = best_dir. OUT: out_x = best_x, out_y = best_y,
// out_rounds, out_dir, out_peak. EAX: the last stored, else result (found / best_dir), else rounds.
uint32_t search_find_safe_cell_(int32_t sx, int32_t sy, int32_t max_rounds, int32_t* out_dir, int32_t* out_rounds,
                                int32_t* out_peak, int32_t* out_x, int32_t* out_y, uint32_t ecx) {
    const int32_t turn = turn_();
    watcall(game::search_reset_grid_addr, 0, 0, 0, ecx);
    clear_and_seed_(sx, sy, ecx);
    int32_t best_x = sx, best_y = sy, best_val = (int32_t)SEARCH_BEST_START, best_dir = 0;
    auto goal = [&](int32_t c, int32_t r, search_walker* w) {
        const int32_t v = (int32_t)watcall(game::bombs_influence_get_addr, (uint32_t)c, (uint32_t)r);
        if (v < best_val) {
            best_x = c;
            best_y = r;
            best_val = v;
            best_dir = w->first;
            if (v == 0) return true;
        }
        return false;
    };
    SearchRun o;
    run_rounds_(turn, max_rounds, goal, o);
    uint32_t eax;
    if (o.found) {
        eax = (uint32_t)o.result;
    } else {
        eax = (uint32_t)o.rounds;
        if (best_dir != 0) {
            o.result = best_dir;
            eax = (uint32_t)best_dir;
        }
    }
    if (out_x) { *out_x = best_x; eax = (uint32_t)best_x; }
    if (out_y) { *out_y = best_y; eax = (uint32_t)best_y; }
    if (out_rounds) { *out_rounds = o.rounds; eax = (uint32_t)o.rounds; }
    if (out_dir) { *out_dir = o.result; eax = (uint32_t)o.result; }
    if (out_peak) { *out_peak = o.peak; eax = (uint32_t)o.peak; }
    return eax;
}

// ---- search_find_powerup 0x409c1f ----------------------------------------------------------------------------------
// (sx, sy, max_rounds, *out_dir; *out_rounds, *out_peak, power_rec** out_power) ret 0xc. Goal: pw =
// power_at(w->x, w->y) -- the WALKER'S OWN cell in all three tests (quirk: SIDE / AHEAD test the neighbour's
// get_cell but the walker's power) -- pw != 0. Not found: result 0. OUT: out_rounds, out_dir, out_peak,
// out_power = the last power_at result. EAX: the last stored, else result (found) / rounds.
uint32_t search_find_powerup_(int32_t sx, int32_t sy, int32_t max_rounds, int32_t* out_dir, int32_t* out_rounds,
                              int32_t* out_peak, uint32_t* out_power, uint32_t ecx) {
    const int32_t turn = turn_();
    uint32_t pw = 0;
    watcall(game::search_reset_grid_addr, 0, 0, 0, ecx);
    clear_and_seed_(sx, sy, ecx);
    auto goal = [&](int32_t, int32_t, search_walker* w) {
        pw = watcall(game::power_at_addr, (uint32_t)w->x, (uint32_t)w->y);
        return pw != 0;
    };
    SearchRun o;
    run_rounds_(turn, max_rounds, goal, o);
    uint32_t eax = o.found ? (uint32_t)o.result : (uint32_t)o.rounds;   // (a dead "best" local is always 0)
    if (out_rounds) { *out_rounds = o.rounds; eax = (uint32_t)o.rounds; }
    if (out_dir) { *out_dir = o.result; eax = (uint32_t)o.result; }
    if (out_peak) { *out_peak = o.peak; eax = (uint32_t)o.peak; }
    if (out_power) { *out_power = pw; eax = pw; }
    return eax;
}

// ---- ai_shutdown 0x40a0c2 ------------------------------------------------------------------------------------------
// ai_records != 0 -> mem_free(ai_records, "ai.c", 0xa6), = 0. EAX: mem_free's, or the entry EAX.
uint32_t ai_shutdown_(uint32_t eax, uint32_t ecx) {
    if (ai_records == 0) return eax;
    const uint32_t r = watcall(game::mem_free_addr, u(ai_records), AI_FILE_TAG, AI_LINE_FREE, ecx);
    ai_records = 0;
    return r;
}

// ---- ai_init 0x40a0fe ----------------------------------------------------------------------------------------------
// ai_records = mem_calloc(0x44, 10, "ai.c", 0xaf) (unchecked); search_init(); misc_register_deinit(ai_shutdown).
// EAX: misc_register_deinit's.
uint32_t ai_init_() {
    const uint32_t recs = watcall(game::mem_calloc_addr, AI_REC_SIZE, AI_COUNT, AI_FILE_TAG, AI_LINE_CALLOC);
    ai_records = (ai_rec*)recs;
    watcall(game::search_init_addr, recs, AI_COUNT, AI_FILE_TAG, AI_LINE_CALLOC);
    return watcall(game::misc_register_deinit_addr, game::ai_shutdown_addr, AI_COUNT, AI_FILE_TAG, AI_LINE_CALLOC);
}

// ---- ai_reset 0x40a140 ---------------------------------------------------------------------------------------------
// memset(ai_records, 0, 0x2a8); per record: n = value_get(0x384) > 1 ? value_get(0x384) (2nd call) : 1;
// personality = (int16)(rand() % n). EAX = 9 (the loop's leftover). rand: 10.
uint32_t ai_reset_(uint32_t ecx) {
    watcall(game::memset_addr, u(ai_records), 0, AI_RECS_BYTES, ecx);
    for (int32_t i = 0; i < (int32_t)AI_COUNT; ++i) {
        int32_t n;
        if ((int32_t)watcall(game::value_get_addr, AI_VAL_PERSONALITIES) > 1)
            n = (int32_t)watcall(game::value_get_addr, AI_VAL_PERSONALITIES);
        else
            n = 1;
        const int32_t r = rand_();
        ai_rec* rec = (ai_rec*)((uint32_t)ai_records + (uint32_t)(i * (int32_t)AI_REC_SIZE));
        rec->personality = (int16_t)(r % n);
    }
    return AI_COUNT - 1;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(set_cell) { return search_set_cell_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx); }
ADAPTER(get_cell) { return search_get_cell_((int32_t)a.eax, (int32_t)a.edx); }
ADAPTER(danger_map) { return ai_danger_map_(a.ebx, a.ecx); }
ADAPTER(reset_grid) { return search_reset_grid_(a.ecx); }
ADAPTER(alloc_walker) { return search_alloc_walker_(a.ecx); }
ADAPTER(search_shutdown) { return search_shutdown_(a.ecx); }
ADAPTER(search_init) { (void)a; return search_init_(); }
ADAPTER(path_to) {
    return search_path_to_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0],
                           (int32_t*)a.stack[1], (int32_t*)a.stack[2], (int32_t*)a.stack[3], a.ecx);
}
ADAPTER(find_safe_cell) {
    return search_find_safe_cell_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t*)a.ecx,
                                  (int32_t*)a.stack[0], (int32_t*)a.stack[1], (int32_t*)a.stack[2],
                                  (int32_t*)a.stack[3], a.ecx);
}
ADAPTER(find_powerup) {
    return search_find_powerup_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t*)a.ecx,
                                (int32_t*)a.stack[0], (int32_t*)a.stack[1], (uint32_t*)a.stack[2], a.ecx);
}
ADAPTER(ai_shutdown) { return ai_shutdown_(a.eax, a.ecx); }
ADAPTER(ai_init) { (void)a; return ai_init_(); }
ADAPTER(ai_reset) { return ai_reset_(a.ecx); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
// out pointers (4 bytes each, when non-null), then the heap (the walkers)
static int fp_outs_heap(PortRegion* r, int max, const uint32_t* ptrs, int count, const WatcomArgs& a) {
    int n = 0;
    for (int i = 0; i < count; ++i)
        if (ptrs[i] != 0 && n < max) r[n++] = {(void*)ptrs[i], 4};
    return n + heap_footprint(a, r + n, max - n);
}
static int fp_path_to(const WatcomArgs& a, PortRegion* r, int max) {          // stack[1..3]
    const uint32_t p[3] = {a.stack[1], a.stack[2], a.stack[3]};
    return fp_outs_heap(r, max, p, 3, a);
}
static int fp_find_safe_cell(const WatcomArgs& a, PortRegion* r, int max) {   // ecx, stack[0..3]
    const uint32_t p[5] = {a.ecx, a.stack[0], a.stack[1], a.stack[2], a.stack[3]};
    return fp_outs_heap(r, max, p, 5, a);
}
static int fp_find_powerup(const WatcomArgs& a, PortRegion* r, int max) {     // ecx, stack[0..2]
    const uint32_t p[4] = {a.ecx, a.stack[0], a.stack[1], a.stack[2]};
    return fp_outs_heap(r, max, p, 4, a);
}

PORT_FN(search_set_cell, set_cell_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(search_get_cell, get_cell_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(ai_danger_map, danger_map_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(search_reset_grid, reset_grid_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(search_alloc_walker, alloc_walker_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(search_shutdown, search_shutdown_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(search_init, search_init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(search_path_to, path_to_in, 0x10, fp_path_to, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(search_find_safe_cell, find_safe_cell_in, 0x10, fp_find_safe_cell, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(search_find_powerup, find_powerup_in, 0xc, fp_find_powerup, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(ai_shutdown, ai_shutdown_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_init, ai_init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ai_reset, ai_reset_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
