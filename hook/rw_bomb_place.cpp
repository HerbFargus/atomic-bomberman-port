// bmport -- rewrites from bombs.c (see bomb_lib.h), batch A: the pending net-explode table, allocation / reset /
// free of the module's arrays, the dud schedule, the bomb lookups (bomb_at, bomb_can_enter_cell, bomb_cell_free),
// placing a bomb, the explode queue and a received net explode.
//
// Every call to another game function goes through its original address (bombs_* among themselves too). rand()
// and time() are the game's, in the original's order and number. EAX at each return is what the original leaves
// there (worked out per path below; a loop over the 100 records that runs off the end leaves bomb_list + 99*0x98,
// one over the 10 pending records bombs_pending + 9*0x18).
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "bomb_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }

// The last record pointer a 100-record loop leaves in EAX when it falls off the end.
inline uint32_t list_last_() { return u(bomb_list) + 99u * BOMB_REC_SIZE; }

// ---- bombs_pending_alloc 0x422991 ----------------------------------------------------------------------------------
// Table null -> 0. Else the first record with active == 0: memset(rec, 0, 0x18) (active stays 0: the caller sets
// it), return it; none -> 0.
uint32_t bombs_pending_alloc_(uint32_t ecx) {
    if (u(bombs_pending) == 0) return 0;
    bomb_pending* p = bombs_pending;
    for (int i = 0; i < (int)BOMB_PENDING_COUNT; i++, p++) {
        if (p->active == 0) {
            watcall(game::memset_addr, u(p), 0, BOMB_PENDING_SIZE, ecx);
            return u(p);
        }
    }
    return 0;
}

// ---- bombs_pending_free 0x422a02 -----------------------------------------------------------------------------------
// rec->active = 0. EAX = rec.
uint32_t bombs_pending_free_(bomb_pending* p) {
    p->active = 0;
    return u(p);
}

// ---- bombs_pending_age 0x422a25 ------------------------------------------------------------------------------------
// Table null -> nothing, EAX untouched. Else per active record: age += frame_ms; 2*mspf < age (UNSIGNED) ->
// ++bomb_stat_pending_expired, bombs_pending_free(rec). EAX: bombs_pending + 9*0x18 (the loop's leftover).
uint32_t bombs_pending_age_(uint32_t eax, uint32_t ebx, uint32_t ecx) {
    if (u(bombs_pending) == 0) return eax;
    bomb_pending* p = bombs_pending;
    for (int i = 0; i < (int)BOMB_PENDING_COUNT; i++, p++) {
        if (p->active == 0) continue;
        p->age_ms += (uint32_t)world_frame_ms;
        const uint32_t lim = (uint32_t)world_ms_per_frame + (uint32_t)world_ms_per_frame;
        if (lim < p->age_ms) {
            ++bomb_stat_pending_expired;
            watcall(game::bombs_pending_free_addr, u(p), lim, ebx, ecx);
        }
    }
    return u(bombs_pending) + 9u * BOMB_PENDING_SIZE;
}

// ---- bombs_pending_find 0x422a9f -----------------------------------------------------------------------------------
// The first record with active != 0 && id == id, or 0 (also when the table is null).
uint32_t bombs_pending_find_(int32_t id) {
    if (u(bombs_pending) == 0) return 0;
    bomb_pending* p = bombs_pending;
    for (int i = 0; i < (int)BOMB_PENDING_COUNT; i++, p++)
        if (p->active != 0 && p->id == id) return u(p);
    return 0;
}

// ---- bomb_type_name 0x422b0f ---------------------------------------------------------------------------------------
// bomb_type_names[type], unchecked: the dword at (type << 2) + 0x45be44.
uint32_t bomb_type_name_(uint32_t type) {
    return *(const uint32_t*)((type << 2) + 0x45be44u);
}

// ---- bombs_free 0x422b3b -------------------------------------------------------------------------------------------
// mem_free each non-null array (list 0x81, queue 0x85, queue_dir 0x89, influence 0x8d, pending 0x91), pointer
// zeroed after. EAX: the last mem_free's, or untouched when all were null. ECX passes through to mem_free.
uint32_t bombs_free_(uint32_t eax, uint32_t ecx) {
    if (u(bomb_list) != 0) {
        eax = watcall(game::mem_free_addr, u(bomb_list), BOMB_FILE_TAG, BOMB_LINE_FREE_LIST, ecx);
        bomb_list = nullptr;
    }
    if (u(bombs_queue) != 0) {
        eax = watcall(game::mem_free_addr, u(bombs_queue), BOMB_FILE_TAG, BOMB_LINE_FREE_QUEUE, ecx);
        bombs_queue = nullptr;
    }
    if (u(bombs_queue_dir) != 0) {
        eax = watcall(game::mem_free_addr, u(bombs_queue_dir), BOMB_FILE_TAG, BOMB_LINE_FREE_QUEUE_DIR, ecx);
        bombs_queue_dir = nullptr;
    }
    if (u(bombs_influence) != 0) {
        eax = watcall(game::mem_free_addr, u(bombs_influence), BOMB_FILE_TAG, BOMB_LINE_FREE_INFLUENCE, ecx);
        bombs_influence = nullptr;
    }
    if (u(bombs_pending) != 0) {
        eax = watcall(game::mem_free_addr, u(bombs_pending), BOMB_FILE_TAG, BOMB_LINE_FREE_PENDING, ecx);
        bombs_pending = nullptr;
    }
    return eax;
}

// ---- bombs_schedule_next_dud 0x422c13 ------------------------------------------------------------------------------
// time(&bombs_next_dud_time); n = value 0x141 > 1 ? value 0x141 (read a SECOND time) : 1; r = rand() % n (idiv);
// bombs_next_dud_time += value 0x140 + r. EAX = value 0x140 + r. One rand; reads the wall clock.
uint32_t bombs_schedule_next_dud_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    watcall(game::time_addr, 0x464af4, edx, ebx, ecx);
    int32_t n;
    if ((int32_t)watcall(game::value_get_addr, BOMB_VAL_DUD_RAND_S, edx, ebx, ecx) > 1)
        n = (int32_t)watcall(game::value_get_addr, BOMB_VAL_DUD_RAND_S, edx, ebx, ecx);
    else
        n = 1;
    const int32_t rnd = (int32_t)watcall(game::rand_addr, BOMB_VAL_DUD_RAND_S, edx, ebx, ecx);
    const int32_t r = rnd % n;
    const uint32_t v = watcall(game::value_get_addr, BOMB_VAL_DUD_BASE_S, (uint32_t)r, ebx, ecx) + (uint32_t)r;
    bombs_next_dud_time += v;
    return v;
}

// ---- bombs_init 0x422c7a -------------------------------------------------------------------------------------------
// list = mem_malloc(0x3b60, 0xa3); queue = mem_malloc(0x190, 0xa4); queue_dir = mem_malloc(0x190, 0xa5);
// influence_bytes = w*4*h; influence = mem_malloc(that, 0xa8); pending = mem_calloc(0x18, 10, tag, 0xaa);
// bombs_reset; bombs_schedule_next_dud; misc_register_deinit(bombs_free). No checks. EAX: misc_register_deinit's.
uint32_t bombs_init_(uint32_t ecx) {
    bomb_list = (bomb_rec*)watcall(game::mem_malloc_addr, BOMB_LIST_BYTES, BOMB_FILE_TAG, BOMB_LINE_MALLOC_LIST, ecx);
    bombs_queue = (bomb_rec**)watcall(game::mem_malloc_addr, BOMB_QUEUE_BYTES, BOMB_FILE_TAG,
                                      BOMB_LINE_MALLOC_QUEUE, ecx);
    bombs_queue_dir = (int32_t*)watcall(game::mem_malloc_addr, BOMB_QUEUE_BYTES, BOMB_FILE_TAG,
                                        BOMB_LINE_MALLOC_QUEUE_DIR, ecx);
    bombs_influence_bytes = (int32_t)(((uint32_t)map_arena_w << 2) * (uint32_t)map_arena_h);
    bombs_influence = (int32_t*)watcall(game::mem_malloc_addr, (uint32_t)bombs_influence_bytes, BOMB_FILE_TAG,
                                        BOMB_LINE_MALLOC_INFLUENCE, ecx);
    bombs_pending = (bomb_pending*)watcall(game::mem_calloc_addr, BOMB_PENDING_SIZE, BOMB_PENDING_COUNT,
                                           BOMB_FILE_TAG, BOMB_LINE_CALLOC_PENDING);
    watcall(game::bombs_reset_addr, u(bombs_pending), BOMB_PENDING_COUNT, BOMB_FILE_TAG, BOMB_LINE_CALLOC_PENDING);
    watcall(game::bombs_schedule_next_dud_addr, 9, BOMB_PENDING_COUNT, BOMB_FILE_TAG, BOMB_LINE_CALLOC_PENDING);
    return watcall(game::misc_register_deinit_addr, game::bombs_free_addr, BOMB_PENDING_COUNT, BOMB_FILE_TAG,
                   BOMB_LINE_CALLOC_PENDING);
}

// ---- bombs_reset 0x422d3b ------------------------------------------------------------------------------------------
// For i < 100: queue[i] = 0; memset(&list[i], 0, 0x98); list[i].state = 0. For i < 10: pending[i].active = 0
// (no null check). queue_len = 0. queue_dir / influence untouched. EAX = 9 (the second loop's leftover index).
uint32_t bombs_reset_(uint32_t ecx) {
    bomb_rec* b = bomb_list;
    for (int i = 0; i < (int)BOMB_COUNT; i++, b++) {
        *(uint32_t*)(u(bombs_queue) + ((uint32_t)i << 2)) = 0;
        watcall(game::memset_addr, u(b), 0, BOMB_REC_SIZE, ecx);
        b->state = 0;
    }
    for (int i = 0; i < (int)BOMB_PENDING_COUNT; i++)
        *(int32_t*)((uint32_t)i * BOMB_PENDING_SIZE + u(bombs_pending)) = 0;
    bombs_queue_len = 0;
    return 9;
}

// ---- bombs_alloc 0x422ddd ------------------------------------------------------------------------------------------
// The first record with state == 0: memset(rec, 0, 0x98) (state stays 0: the caller sets it), return it; none -> 0.
uint32_t bombs_alloc_(uint32_t ecx) {
    bomb_rec* b = bomb_list;
    for (int i = 0; i < (int)BOMB_COUNT; i++, b++) {
        if (b->state == 0) {
            watcall(game::memset_addr, u(b), 0, BOMB_REC_SIZE, ecx);
            return u(b);
        }
    }
    return 0;
}

// ---- bomb_at 0x422e48 ----------------------------------------------------------------------------------------------
// The first live record with map_px_to_col(x) == col, then (only when the column matched) map_px_to_row(y) == row,
// and motion not 2 / 3 (flying / carried bombs are skipped); or 0.
uint32_t bomb_at_(int32_t col, int32_t row, uint32_t ebx, uint32_t ecx) {
    bomb_rec* b = bomb_list;
    for (int i = 0; i < (int)BOMB_COUNT; i++, b++) {
        if (b->state == 0) continue;
        if ((int32_t)watcall(game::map_px_to_col_addr, (uint32_t)b->x, (uint32_t)row, ebx, ecx) != col) continue;
        if ((int32_t)watcall(game::map_px_to_row_addr, (uint32_t)b->y, (uint32_t)row, ebx, ecx) != row) continue;
        if (b->motion == BOMB_FLYING || b->motion == BOMB_CARRIED) continue;
        return u(b);
    }
    return 0;
}

// ---- bomb_place 0x422ede -------------------------------------------------------------------------------------------
// (col, row, type, colour; stack: owner, range, fuse_frames, delay_frames, id, net), ret 0x18.
// net != 0 and a live record has this id -> return (EAX = id). ++bomb_stat_placed; bombs_alloc (0 -> EAX 0);
// state = 1; net1_get_mode() == 0 && type == 0: time(&t); t >= bombs_next_dud_time (UNSIGNED) -> odds = value
// 0x142; bombs_schedule_next_dud(); odds 0 -> 1; rand() % odds == 0 -> state = 2 (dud). Fill: type, owner (word),
// x = map_col_to_px(col), y = map_row_to_px(row), colour, range (byte), fuse = fuse_frames * mspf (low word),
// age = -delay_frames * mspf (low word), placed_frame = frame_no, id, sim = net ? 4 : 9. net != 0: p =
// bombs_pending_find(id); p && p->active == 1 -> bomb_net_explode(p->id, p->x, p->y, p->dir), ++pending_used (p NOT
// freed). EAX: net 0 -> the record; net: 0 (no pending) / p->active (!= 1) / bomb_net_explode's.
uint32_t bomb_place_(int32_t col, int32_t row, int32_t type, uint32_t colour, const uint32_t* s) {
    const uint32_t owner = s[0], range = s[1], fuse_frames = s[2], delay_frames = s[3];
    const int32_t id = (int32_t)s[4];
    const uint32_t net = s[5];
    if (net != 0) {
        bomb_rec* d = bomb_list;
        for (int i = 0; i < (int)BOMB_COUNT; i++, d++)
            if (d->state != 0 && d->id == id) return (uint32_t)id;
    }
    ++bomb_stat_placed;
    bomb_rec* b = (bomb_rec*)watcall(game::bombs_alloc_addr, (uint32_t)col, (uint32_t)row, (uint32_t)type, colour);
    if (u(b) == 0) return 0;
    b->state = BOMB_STATE_LIVE;
    if (watcall(game::net1_get_mode_addr, u(b), (uint32_t)row, (uint32_t)type, colour) == 0 && type == 0) {
        uint32_t t = 0;
        watcall(game::time_addr, u(&t), (uint32_t)row, (uint32_t)type, colour);
        if (t >= bombs_next_dud_time) {
            int32_t odds = (int32_t)watcall(game::value_get_addr, BOMB_VAL_DUD_ODDS, (uint32_t)row, (uint32_t)type,
                                            colour);
            watcall(game::bombs_schedule_next_dud_addr, (uint32_t)odds, (uint32_t)row, (uint32_t)type, colour);
            if (odds == 0) odds = 1;
            const int32_t rnd = (int32_t)watcall(game::rand_addr, 0, (uint32_t)row, (uint32_t)type, colour);
            if (rnd % odds == 0) b->state = BOMB_STATE_DUD;
        }
    }
    b->type = type;
    b->owner = (int16_t)owner;
    b->x = (int32_t)watcall(game::map_col_to_px_addr, (uint32_t)col, u(b), (uint32_t)type, colour);
    const uint32_t px = (uint32_t)b->x;
    b->y = (int32_t)watcall(game::map_row_to_px_addr, (uint32_t)row, px, (uint32_t)type, colour);
    b->color = (uint8_t)colour;
    b->range = (uint8_t)range;
    // 16-bit products: only the low words of the imuls are stored (the stale high half of EDX can't reach them).
    const uint16_t mspf = (uint16_t)world_ms_per_frame;
    b->fuse = (int16_t)(uint16_t)(fuse_frames * (uint32_t)mspf);
    b->age = (int16_t)(uint16_t)((0u - delay_frames) * (uint32_t)mspf);
    b->placed_frame = world_frame_no;
    b->id = id;
    b->sim = net != 0 ? BOMB_SIM_REMOTE : BOMB_SIM_LOCAL;
    if (net == 0) return u(b);
    const uint32_t ebx_now = (0u - delay_frames) * (((u(b) & 0xffff0000u)) | mspf);  // the age imul's full EBX
    bomb_pending* p = (bomb_pending*)watcall(game::bombs_pending_find_addr, (uint32_t)id, u(b), ebx_now, colour);
    if (u(p) == 0) return 0;
    const int32_t active = p->active;
    if (active != 1) return (uint32_t)active;
    const uint32_t r = watcall(game::bomb_net_explode_addr, (uint32_t)p->id, (uint32_t)p->x, (uint32_t)p->y,
                               (uint32_t)p->dir);
    ++bomb_stat_pending_used;
    return r;
}

// ---- bomb_can_enter_cell 0x4230a5 ----------------------------------------------------------------------------------
// bomb_at -> 0; you_player_at_cell -> 0; power_at VISIBLE -> power_remove, and a disease (type read before the
// remove) with opt_diseases_destroyable == 0 -> power_spawn_random(2); extra_at_cell of type 1 (warp) -> 0;
// return map_cell == BLANK.
uint32_t bomb_can_enter_cell_(int32_t col, int32_t row, uint32_t ebx, uint32_t ecx) {
    const uint32_t c = (uint32_t)col, r = (uint32_t)row;
    if (watcall(game::bomb_at_addr, c, r, ebx, ecx) != 0) return 0;
    if (watcall(game::you_player_at_cell_addr, c, r, ebx, ecx) != 0) return 0;
    power_rec* p = (power_rec*)watcall(game::power_at_addr, c, r, ebx, ecx);
    if (u(p) != 0 && p->state == POWER_STATE_VISIBLE) {
        const int32_t t = p->type;
        watcall(game::power_remove_addr, u(p), r, ebx, ecx);
        if (t == POWER_DISEASE && bomb_opt_diseases_destroyable == 0)
            watcall(game::power_spawn_random_addr, (uint32_t)t, r, ebx, ecx);
    }
    world_extra* e = (world_extra*)watcall(game::extra_at_cell_addr, c, r, ebx, ecx);
    if (u(e) != 0 && e->type == EXTRA_WARP) return 0;
    return watcall(game::map_cell_addr, c, r, ebx, ecx) == 0 ? 1 : 0;
}

// ---- bomb_cell_free 0x423188 ---------------------------------------------------------------------------------------
// bomb_at -> 0; extra_at_cell of type 1 (warp) -> 0; return map_cell == BLANK. No writes.
uint32_t bomb_cell_free_(int32_t col, int32_t row, uint32_t ebx, uint32_t ecx) {
    const uint32_t c = (uint32_t)col, r = (uint32_t)row;
    if (watcall(game::bomb_at_addr, c, r, ebx, ecx) != 0) return 0;
    world_extra* e = (world_extra*)watcall(game::extra_at_cell_addr, c, r, ebx, ecx);
    if (u(e) != 0 && e->type == EXTRA_WARP) return 0;
    return watcall(game::map_cell_addr, c, r, ebx, ecx) == 0 ? 1 : 0;
}

// ---- bombs_queue_explode 0x423209 ----------------------------------------------------------------------------------
// queue_len < 100 (signed): queue[len] = bomb, queue_dir[len] = skip_dir (dword), ++len, EAX = skip_dir. Full:
// nothing, EAX = bomb. No dedup.
uint32_t bombs_queue_explode_(uint32_t bomb, uint32_t skip) {
    if (bombs_queue_len >= (int32_t)BOMB_QUEUE_LEN) return bomb;
    *(uint32_t*)(((uint32_t)bombs_queue_len << 2) + u(bombs_queue)) = bomb;
    *(uint32_t*)(((uint32_t)bombs_queue_len << 2) + u(bombs_queue_dir)) = skip;
    ++bombs_queue_len;
    return skip;
}

// ---- bomb_net_explode 0x42325d -------------------------------------------------------------------------------------
// The first live record with that id: x/y = the args (pixels), bombs_queue_explode(rec, dir) (EAX = its). None:
// p = bombs_pending_alloc(); p -> active = 1, id, x, y, dir, age = 0 (EAX = p); else EAX 0.
uint32_t bomb_net_explode_(int32_t id, uint32_t x, uint32_t y, uint32_t dir) {
    bomb_rec* b = bomb_list;
    for (int i = 0; i < (int)BOMB_COUNT; i++, b++) {
        if (b->state != 0 && b->id == id) {
            b->x = (int32_t)x;
            b->y = (int32_t)y;
            return watcall(game::bombs_queue_explode_addr, u(b), dir, y, dir);
        }
    }
    bomb_pending* p = (bomb_pending*)watcall(game::bombs_pending_alloc_addr, list_last_(), x, y, dir);
    if (u(p) == 0) return 0;
    p->active = 1;
    p->id = id;
    p->x = (int32_t)x;
    p->y = (int32_t)y;
    p->dir = (int32_t)dir;
    p->age_ms = 0;
    return u(p);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(pending_alloc) { return bombs_pending_alloc_(a.ecx); }
ADAPTER(pending_free) { return bombs_pending_free_((bomb_pending*)a.eax); }
ADAPTER(pending_age) { return bombs_pending_age_(a.eax, a.ebx, a.ecx); }
ADAPTER(pending_find) { return bombs_pending_find_((int32_t)a.eax); }
ADAPTER(type_name) { return bomb_type_name_(a.eax); }
ADAPTER(free) { return bombs_free_(a.eax, a.ecx); }
ADAPTER(schedule_next_dud) { return bombs_schedule_next_dud_(a.edx, a.ebx, a.ecx); }
ADAPTER(init) { return bombs_init_(a.ecx); }
ADAPTER(reset) { return bombs_reset_(a.ecx); }
ADAPTER(alloc) { return bombs_alloc_(a.ecx); }
ADAPTER(at) { return bomb_at_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(place) { return bomb_place_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx, a.stack); }
ADAPTER(can_enter_cell) { return bomb_can_enter_cell_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(cell_free) { return bomb_cell_free_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(queue_explode) { return bombs_queue_explode_(a.eax, a.edx); }
ADAPTER(net_explode) { return bomb_net_explode_((int32_t)a.eax, a.edx, a.ebx, a.ecx); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

PORT_FN(bombs_pending_alloc, pending_alloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bombs_pending_free, pending_free_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bombs_pending_age, pending_age_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bombs_pending_find, pending_find_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bomb_type_name, type_name_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bombs_free, free_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bombs_schedule_next_dud, schedule_next_dud_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bombs_init, init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bombs_reset, reset_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bombs_alloc, alloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(bomb_at, at_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(bomb_place, place_in, 0x18, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(bomb_can_enter_cell, can_enter_cell_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(bomb_cell_free, cell_free_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(bombs_queue_explode, queue_explode_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(bomb_net_explode, net_explode_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
