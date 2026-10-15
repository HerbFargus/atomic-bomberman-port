// bmport -- rewrites from map.c (the arena grid).
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"

#define arena_w     G(int, 0x4648ac)                       // grid columns (also the row stride)
#define arena_h     G(int, 0x4648b4)                       // grid rows
#define arena_cells G(int*, 0x46222c)                      // arena_w * arena_h cells, row-major

static volatile LONG g_calls, g_off_grid;
long rw_map_cell_calls() { return g_calls; }
long rw_map_cell_off_grid() { return g_off_grid; }

// map_cell (0x425fb9): the cell value at column x, row y of the arena grid, or 1 (solid) off the grid.
// Players, bombs, flames and the AI all ask it. M0's proof of concept; counted for the exit log.
static int map_cell_new(int x, int y) {
    LONG n = InterlockedIncrement(&g_calls);
    if (n == 1) logf("first call to the new cell lookup: (%d,%d) on a %dx%d grid", x, y, arena_w, arena_h);
    if (x < 0 || x >= arena_w || y < 0 || y >= arena_h) {
        InterlockedIncrement(&g_off_grid);
        return 1;
    }
    return arena_cells[y * arena_w + x];
}
static uint32_t __cdecl map_cell_in(const WatcomArgs& a) { return (uint32_t)map_cell_new((int)a.eax, (int)a.edx); }
PORT_FN(map_cell, map_cell_in, 0, 0, 0,
        0x53, 0x51, 0x56, 0x57, 0x55, 0x89, 0xe5, 0x81, 0xec, 0x0c, 0, 0, 0)   // push ebx..ebp; mov ebp,esp; sub esp,0xc

// ======================================================================================================================
// The rest of map.c (see world_lib.h): the tile draws, the cell setters, map_generate / map_draw_all /
// map_blit_dirty, map_init / map_free, the pixel <-> cell helpers; plus map_walkable (player code) and the two
// ANI sequence helpers. Every call (map_cell and this file's own functions included) goes through the
// original address. Registers the original leaves untouched on the way into a callee are passed through.
#include "graf_lib.h"
#include "world_lib.h"

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
// 32-bit wrapping arithmetic, as the original's add / sub / imul
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
inline int32_t sub_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }

// a cell's top-left pixel (x * cell_w + origin_x, y * cell_h + origin_y)
inline int32_t tile_px_(int32_t x) { return add_(mul_(x, map_cell_w), map_origin_x); }
inline int32_t tile_py_(int32_t y) { return add_(mul_(y, map_cell_h), map_origin_y); }

// ---- ani_seqno_to_frameno 0x41daa7 ----------------------------------------------------------------------------
// The first frame number of state (state mod nstates, unsigned) of sequence seq. seq < 0, seq >= count (signed)
// or nstates == 0: clue(0x45a0e5), misc_fatal_exit(0x69), result 0 should it return. frames[0] unchecked.
uint32_t ani_seqno_to_frameno_(int32_t seq, uint32_t state) {
    if (seq < 0 || seq >= world_ani_seq_count || world_ani_seqs[seq].nstates == 0) {
        watcall(game::clue_addr, 0x45a0e5);
        watcall(game::misc_fatal_exit_addr, 0x69);
        return 0;
    }
    const ani_seq* s = &world_ani_seqs[seq];
    state = state % s->nstates;
    return (uint32_t)s->states[state].frames[0].frame;
}

// ---- ani_seqno_stateno_get_offsets 0x41db41 ---------------------------------------------------------------------
// The x / y offsets of frames[0] of state (mod nstates) into *px / *py, each only when its pointer is non-null.
// Bad seq as above: clue(0x45a10e), misc_fatal_exit(0x69); EAX = its result. Else EAX = py if set, else px if
// set, else the quotient state / nstates.
uint32_t ani_seqno_stateno_get_offsets_(int32_t seq, uint32_t state, int32_t* px, int32_t* py) {
    if (seq < 0 || seq >= world_ani_seq_count || world_ani_seqs[seq].nstates == 0) {
        watcall(game::clue_addr, 0x45a10e);
        return watcall(game::misc_fatal_exit_addr, 0x69);
    }
    const ani_seq* s = &world_ani_seqs[seq];
    uint32_t eax = state / s->nstates;
    state = state % s->nstates;
    if (px) {
        *px = s->states[state].frames[0].x;
        eax = u(px);
    }
    if (py) {
        *py = s->states[state].frames[0].y;
        eax = u(py);
    }
    return eax;
}

// ---- map_walkable 0x41e5c3 --------------------------------------------------------------------------------------
// 0 when bomb_at(x, y); else 1 when map_cell(x, y) == BLANK, 0 otherwise (off the grid: SOLID -> 0).
uint32_t map_walkable_(uint32_t x, uint32_t y, uint32_t ebx, uint32_t ecx) {
    if (watcall(game::bomb_at_addr, x, y, ebx, ecx) != 0) return 0;
    return watcall(game::map_cell_addr, x, y, ebx, ecx) == 0 ? 1 : 0;
}

// ---- map_draw_tile 0x425d22 -------------------------------------------------------------------------------------
// Repaints cell x,y into the current target: the field's background rect (cell_w x cell_h), then for a non-zero
// cell the tile: 1 -> "tile %u solid", any other value -> "tile %u brick" (current_field), state 0's frame,
// graf_blit_trans (source pitch cell_w). No bounds check. EAX: the void callees' leftover (PORT_VOID).
uint32_t map_draw_tile_(int32_t x, int32_t y, uint32_t ebx, uint32_t ecx) {
    const int32_t cell = (int32_t)watcall(game::map_cell_addr, (uint32_t)x, (uint32_t)y, ebx, ecx);
    const uint32_t r = watcall(game::graf_restore_background_rect_addr, (uint32_t)tile_px_(x),
                               (uint32_t)tile_py_(y), (uint32_t)map_cell_w, (uint32_t)map_cell_h);
    if (cell == MAP_CELL_BLANK) return r;
    char buf[100];
    const uint32_t sargs[3] = {u(buf), cell == MAP_CELL_SOLID ? 0x45a3a4u : 0x45a3b2u, world_current_field};
    cdecl_call(game::sprintf_addr, 3, sargs);
    const uint32_t seq = watcall(game::ani_find_sequence_addr, u(buf));
    const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, seq, 0);
    const int32_t cw = map_cell_w;
    const int32_t py = tile_py_(y);
    const int32_t px = tile_px_(x);
    const uint32_t fargs[1] = {0};
    const uint32_t bmp = watcall_stack(game::ani_frame_info_addr, 1, fargs, frame, 0, 0, 0);
    const uint32_t bargs[2] = {(uint32_t)map_cell_h, (uint32_t)map_cell_w};   // h, source pitch
    return watcall_stack(game::graf_blit_trans_addr, 2, bargs, bmp, (uint32_t)px, (uint32_t)py, (uint32_t)cw);
}

// ---- map_set_cell_raw 0x425e36 ----------------------------------------------------------------------------------
// cell[y * w + x] = v when on the grid. EAX: v; off the grid x (x < 0, x >= w or y < 0) or y (y >= h).
uint32_t map_set_cell_raw_(int32_t x, int32_t y, int32_t v) {
    if (x < 0 || x >= map_arena_w || y < 0) return (uint32_t)x;
    if (y >= map_arena_h) return (uint32_t)y;
    map_cells[add_(mul_(y, map_arena_w), x)] = v;
    return (uint32_t)v;
}

// ---- map_set_cell_redraw 0x425e9b -------------------------------------------------------------------------------
// On the grid: map_set_cell_raw, then the tile repainted into the background (target background ... window).
// EAX: graf_target_window's; off the grid x (x < 0, y < 0, x >= w) or y (y >= h).
uint32_t map_set_cell_redraw_(int32_t x, int32_t y, int32_t v, uint32_t ecx) {
    if (x < 0 || y < 0 || x >= map_arena_w) return (uint32_t)x;
    if (y >= map_arena_h) return (uint32_t)y;
    watcall(game::map_set_cell_raw_addr, (uint32_t)x, (uint32_t)y, (uint32_t)v, ecx);
    watcall(game::graf_target_background_addr, (uint32_t)x, (uint32_t)y, (uint32_t)v, ecx);
    watcall(game::map_draw_tile_addr, (uint32_t)x, (uint32_t)y, (uint32_t)v, ecx);
    return watcall(game::graf_target_window_addr, (uint32_t)x, (uint32_t)y, (uint32_t)v, ecx);
}

// ---- map_draw_tile_as 0x425efc ----------------------------------------------------------------------------------
// On the grid: repaints the background tile as if the cell were v, then puts the old value back (no redraw).
// EAX: the old value (the last map_set_cell_raw's); off the grid x (x < 0, y < 0, x >= w) or y (y >= h).
uint32_t map_draw_tile_as_(int32_t x, int32_t y, int32_t v, uint32_t ecx) {
    if (x < 0 || y < 0 || x >= map_arena_w) return (uint32_t)x;
    if (y >= map_arena_h) return (uint32_t)y;
    const uint32_t old = watcall(game::map_cell_addr, (uint32_t)x, (uint32_t)y, (uint32_t)v, ecx);
    watcall(game::map_set_cell_raw_addr, (uint32_t)x, (uint32_t)y, (uint32_t)v, ecx);
    watcall(game::graf_target_background_addr, (uint32_t)x, (uint32_t)y, (uint32_t)v, ecx);
    watcall(game::map_draw_tile_addr, (uint32_t)x, (uint32_t)y, (uint32_t)v, ecx);
    watcall(game::graf_target_window_addr, (uint32_t)x, (uint32_t)y, (uint32_t)v, ecx);
    return watcall(game::map_set_cell_raw_addr, (uint32_t)x, (uint32_t)y, old, ecx);
}

// ---- map_set_cell 0x425f79 --------------------------------------------------------------------------------------
// map_set_cell_redraw(x, y, v) unless map_cell(x, y) == v already (off the grid map_cell reads SOLID, so any
// v != 1 calls the redraw, which does nothing there). EAX: the old value, or the redraw's.
uint32_t map_set_cell_(uint32_t x, uint32_t y, uint32_t v, uint32_t ecx) {
    const uint32_t old = watcall(game::map_cell_addr, x, y, v, ecx);
    if (old == v) return old;
    return watcall(game::map_set_cell_redraw_addr, x, y, v, ecx);
}

// ---- map_set_cross 0x426029 / map_set_cross_redraw 0x42608f -------------------------------------------------------
// (x,y), (x+1,y), (x,y+1), (x-1,y), (x,y-1) through map_set_cell_raw / map_set_cell_redraw; EAX: the last call's.
uint32_t map_set_cross_(uint32_t fn, int32_t x, int32_t y, uint32_t v, uint32_t ecx) {
    watcall(fn, (uint32_t)x, (uint32_t)y, v, ecx);
    watcall(fn, (uint32_t)add_(x, 1), (uint32_t)y, v, ecx);
    watcall(fn, (uint32_t)x, (uint32_t)add_(y, 1), v, ecx);
    watcall(fn, (uint32_t)sub_(x, 1), (uint32_t)y, v, ecx);
    return watcall(fn, (uint32_t)x, (uint32_t)sub_(y, 1), v, ecx);
}

// ---- map_generate 0x4260f5 --------------------------------------------------------------------------------------
// A network client (mode 1): misc_delay(2000); every cell -1; a progress bar titled with message 0x12c; each
// round reads a key (Esc: game_state 2, give up), services the network, waits 100 ms and counts the still-
// pending (-1) cells -- for the first one of the round a coin flip (rand() % 2 != 0) asks the host for it --
// the bar at 100 - count * 100 / (w * h); until none is pending. Then the bar to 100 (EAX: misc_progress's).
// Otherwise: every cell BLANK, then each cell = scheme_get_cell(x, y), a BRICK kept only when rand() % 100 <
// scheme_brick_density (one rand per brick). EAX: the row counter at the end (h, or 0 when h <= 0).
uint32_t map_generate_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if ((int32_t)watcall(game::net1_get_mode_addr, 0, edx, ebx, ecx) == WORLD_NET_CLIENT) {
        watcall(game::misc_delay_addr, 0x7d0, edx, ebx, ecx);
        for (int32_t y = 0; y < map_arena_h; y++)
            for (int32_t x = 0; x < map_arena_w; x++)
                watcall(game::map_set_cell_raw_addr, (uint32_t)x, (uint32_t)y, (uint32_t)MAP_CELL_PENDING, ecx);
        watcall(game::misc_progress_title_addr, watcall(game::misc_get_message_addr, MAP_PROGRESS_MSG));
        int32_t pending = 0;
        do {
            if ((int32_t)watcall(game::menu_get_key_addr) == 0x1b) {
                world_game_state = 2;
                break;
            }
            watcall(game::net1_service_addr);
            watcall(game::misc_delay_addr, 100);
            pending = 0;
            for (int32_t y = 0; y < map_arena_h; y++)
                for (int32_t x = 0; x < map_arena_w; x++) {
                    if ((int32_t)watcall(game::map_cell_addr, (uint32_t)x, (uint32_t)y) != MAP_CELL_PENDING)
                        continue;
                    if (pending == 0 && (int32_t)watcall(game::rand_addr) % 2 != 0)
                        watcall(game::net1_send_map_request_addr, (uint32_t)x, (uint32_t)y);
                    pending++;
                }
            const int32_t cells = mul_(map_arena_w, map_arena_h);
            watcall(game::misc_progress_addr, (uint32_t)sub_(100, mul_(pending, 100) / cells));
        } while (pending != 0);
        return watcall(game::misc_progress_addr, 100);
    }
    for (int32_t y = 0; y < map_arena_h; y++)
        for (int32_t x = 0; x < map_arena_w; x++)
            watcall(game::map_set_cell_raw_addr, (uint32_t)x, (uint32_t)y, MAP_CELL_BLANK, ecx);
    int32_t y = 0;
    for (; y < map_arena_h; y++)
        for (int32_t x = 0; x < map_arena_w; x++) {
            int32_t cell = (int32_t)watcall(game::scheme_get_cell_addr, (uint32_t)x, (uint32_t)y, 0, ecx);
            if (cell == MAP_CELL_BRICK && (int32_t)watcall(game::rand_addr) % 100 >= world_brick_density)
                cell = MAP_CELL_BLANK;
            watcall(game::map_set_cell_raw_addr, (uint32_t)x, (uint32_t)y, (uint32_t)cell, ecx);
        }
    return (uint32_t)y;
}

// ---- map_draw_all 0x42633c ----------------------------------------------------------------------------------------
// The whole background rect (0, 0, W, H) restored, every tile drawn (row by row); map_dirty_rect = {origin_x,
// 8, origin_x + cell_w * w, origin_y + cell_h * h}, then overwritten with {0, 0, W, H}. EAX = H.
uint32_t map_draw_all_() {
    watcall(game::graf_restore_background_rect_addr, 0, 0, (uint32_t)world_screen_w, (uint32_t)world_screen_h);
    for (int32_t y = 0; y < map_arena_h; y++)
        for (int32_t x = 0; x < map_arena_w; x++)
            watcall(game::map_draw_tile_addr, (uint32_t)x, (uint32_t)y);
    map_dirty_rect.x0 = map_origin_x;
    map_dirty_rect.y0 = 8;
    map_dirty_rect.x1 = add_(map_dirty_rect.x0, mul_(map_cell_w, map_arena_w));
    map_dirty_rect.y1 = add_(map_origin_y, mul_(map_cell_h, map_arena_h));
    map_dirty_rect.x0 = 0;
    map_dirty_rect.y0 = 0;
    map_dirty_rect.x1 = world_screen_w;
    map_dirty_rect.y1 = world_screen_h;
    return (uint32_t)map_dirty_rect.y1;
}

// ---- map_blit_dirty 0x42641f --------------------------------------------------------------------------------------
// graf_set_clip(&map_dirty_rect); its EAX.
uint32_t map_blit_dirty_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    return watcall(game::graf_set_clip_addr, u(&map_dirty_rect), edx, ebx, ecx);
}

// ---- map_free 0x42643e --------------------------------------------------------------------------------------------
// The grid freed (map.c line 0x12b) and zeroed when set: EAX mem_free's; else EAX untouched.
uint32_t map_free_(uint32_t eax, uint32_t ecx) {
    if (!map_cells) return eax;
    const uint32_t r = watcall(game::mem_free_addr, u(map_cells), MAP_FILE_TAG, 0x12b, ecx);
    map_cells = 0;
    return r;
}

// ---- map_init 0x42647a --------------------------------------------------------------------------------------------
// 15 x 11 cells of 40 x 36; origin_x = (W - w * cell_w) / 2 (truncated), origin_y = H - h * cell_h - 16; the
// grid mem_malloc'd ((w << 2) * h, map.c line 0x13d, not cleared); map_free registered. EAX: misc_register_deinit's.
uint32_t map_init_(uint32_t ecx) {
    map_arena_w = MAP_INIT_W;
    map_arena_h = MAP_INIT_H;
    map_cell_w = MAP_INIT_CELL_W;
    map_cell_h = MAP_INIT_CELL_H;
    map_origin_x = sub_(world_screen_w, mul_(map_arena_w, map_cell_w)) / 2;
    map_origin_y = sub_(sub_(world_screen_h, mul_(map_arena_h, map_cell_h)), MAP_INIT_BOTTOM_GAP);
    map_cells = (int32_t*)watcall(game::mem_malloc_addr, (uint32_t)mul_(map_arena_w << 2, map_arena_h),
                                  MAP_FILE_TAG, 0x13d, ecx);
    return watcall(game::misc_register_deinit_addr, game::map_free_addr, MAP_FILE_TAG, 0x13d, ecx);
}

// ---- pixel <-> cell -----------------------------------------------------------------------------------------------
// map_col_to_px 0x426524: origin_x + (cell_w >> 1) + col * cell_w (the cell's centre x).
uint32_t map_col_to_px_(int32_t col) {
    return (uint32_t)add_(add_(map_origin_x, map_cell_w >> 1), mul_(col, map_cell_w));
}
// map_row_to_px 0x42655f: origin_y + cell_h - 1 + row * cell_h (the cell's bottom pixel row).
uint32_t map_row_to_px_(int32_t row) {
    return (uint32_t)add_(add_(map_origin_y, sub_(map_cell_h, 1)), mul_(row, map_cell_h));
}
// map_px_offset_x 0x426599: while x < origin_x: x += cell_w; then (x - origin_x) % cell_w - (cell_w >> 1).
// Loops forever when cell_w == 0 (and x < origin_x); faults on the zero divide otherwise.
uint32_t map_px_offset_x_(int32_t x) {
    while (x < map_origin_x) x = add_(x, map_cell_w);
    return (uint32_t)sub_(sub_(x, map_origin_x) % map_cell_w, map_cell_w >> 1);
}
// map_px_offset_y 0x4265eb: while y - origin_y - ((cell_h >> 1) - 1) < 0: y += cell_h; then that % cell_h
// - (cell_h - 1) + ((cell_h >> 1) - 1).
uint32_t map_px_offset_y_(int32_t y) {
    while (sub_(sub_(y, map_origin_y), sub_(map_cell_h >> 1, 1)) < 0) y = add_(y, map_cell_h);
    const int32_t r = sub_(sub_(y, map_origin_y), sub_(map_cell_h >> 1, 1)) % map_cell_h;
    return (uint32_t)add_(sub_(r, sub_(map_cell_h, 1)), sub_(map_cell_h >> 1, 1));
}
// map_px_to_col 0x42665c: x < origin_x subtracts origin_x once more; then (x - origin_x) / cell_w (truncated).
uint32_t map_px_to_col_(int32_t x) {
    if (x < map_origin_x) x = sub_(x, map_origin_x);
    return (uint32_t)(sub_(x, map_origin_x) / map_cell_w);
}
// map_px_to_row 0x4266a3: t = y - origin_y - ((cell_h >> 1) - 1); t < 0: y -= origin_y - 1; then
// (y - origin_y - ((cell_h >> 1) - 1)) / cell_h (truncated).
uint32_t map_px_to_row_(int32_t y) {
    if (sub_(sub_(y, map_origin_y), sub_(map_cell_h >> 1, 1)) < 0) y = sub_(y, sub_(map_origin_y, 1));
    return (uint32_t)(sub_(sub_(y, map_origin_y), sub_(map_cell_h >> 1, 1)) / map_cell_h);
}

// ---- footprints ----------------------------------------------------------------------------------------------------
PortRegion map_span_(uint32_t p, int32_t w, int32_t h, int32_t pitch) {
    if (w <= 0 || h <= 0 || pitch < 0) return {(void*)p, 0};
    return {(void*)p, (uint32_t)((h - 1) * pitch + w)};
}
// cell x,y's tile in `base`: the background-rect restore (pitch W) and the blit (pitch graf_pitch)
int fp_tile_in_(uint32_t base, int32_t x, int32_t y, PortRegion* r, int max) {
    if (max < 2) return 0;
    const int32_t px = tile_px_(x), py = tile_py_(y);
    r[0] = map_span_(base + (uint32_t)px + (uint32_t)mul_(py, graf_screen_w), map_cell_w, map_cell_h,
                     graf_screen_w);
    r[1] = map_span_(base + (uint32_t)px + (uint32_t)mul_(py, graf_pitch), map_cell_w, map_cell_h, graf_pitch);
    return 2;
}
PortRegion map_whole_(uint32_t base) {    // max(W, pitch) * H
    const int32_t pitch = graf_pitch > graf_screen_w ? graf_pitch : graf_screen_w;
    const int32_t n = pitch * graf_screen_h;
    return {(void*)base, n > 0 ? (uint32_t)n : 0};
}

} // namespace

static int fp_offsets(const WatcomArgs& a, PortRegion* r, int max) {      // *ebx, *ecx
    int n = 0;
    if (a.ebx && n < max) r[n++] = {(void*)a.ebx, 4};
    if (a.ecx && n < max) r[n++] = {(void*)a.ecx, 4};
    return n;
}
static int fp_draw_tile(const WatcomArgs& a, PortRegion* r, int max) {    // the tile in the target
    return fp_tile_in_(u(graf_target), (int32_t)a.eax, (int32_t)a.edx, r, max);
}
static int fp_heap_tile(const WatcomArgs& a, PortRegion* r, int max) {    // the grid (heap), the background tile
    const int n = fp_tile_in_(u(graf_background), (int32_t)a.eax, (int32_t)a.edx, r, max);
    return n + heap_footprint(a, r + n, max - n);
}
static int fp_heap_bg(const WatcomArgs& a, PortRegion* r, int max) {      // the grid (heap), the whole background
    if (max < 1) return 0;
    r[0] = map_whole_(u(graf_background));
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_target_all(const WatcomArgs&, PortRegion* r, int max) {     // the whole target
    if (max < 1) return 0;
    r[0] = map_whole_(u(graf_target));
    return 1;
}
static int fp_map_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// ---- adapters ------------------------------------------------------------------------------------------------------
#define ADAPTER(f) static uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(ani_seqno_to_frameno) { return ani_seqno_to_frameno_((int32_t)a.eax, a.edx); }
ADAPTER(ani_seqno_stateno_get_offsets) {
    return ani_seqno_stateno_get_offsets_((int32_t)a.eax, a.edx, (int32_t*)a.ebx, (int32_t*)a.ecx);
}
ADAPTER(map_walkable) { return map_walkable_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(map_draw_tile) { return map_draw_tile_((int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx); }
ADAPTER(map_set_cell_raw) { return map_set_cell_raw_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx); }
ADAPTER(map_set_cell_redraw) { return map_set_cell_redraw_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx); }
ADAPTER(map_draw_tile_as) { return map_draw_tile_as_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx); }
ADAPTER(map_set_cell) { return map_set_cell_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(map_set_cross) {
    return map_set_cross_(game::map_set_cell_raw_addr, (int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx);
}
ADAPTER(map_set_cross_redraw) {
    return map_set_cross_(game::map_set_cell_redraw_addr, (int32_t)a.eax, (int32_t)a.edx, a.ebx, a.ecx);
}
ADAPTER(map_generate) { return map_generate_(a.edx, a.ebx, a.ecx); }
ADAPTER(map_draw_all) { (void)a; return map_draw_all_(); }
ADAPTER(map_blit_dirty) { return map_blit_dirty_(a.edx, a.ebx, a.ecx); }
ADAPTER(map_free) { return map_free_(a.eax, a.ecx); }
ADAPTER(map_init) { return map_init_(a.ecx); }
ADAPTER(map_col_to_px) { return map_col_to_px_((int32_t)a.eax); }
ADAPTER(map_row_to_px) { return map_row_to_px_((int32_t)a.eax); }
ADAPTER(map_px_offset_x) { return map_px_offset_x_((int32_t)a.eax); }
ADAPTER(map_px_offset_y) { return map_px_offset_y_((int32_t)a.eax); }
ADAPTER(map_px_to_col) { return map_px_to_col_((int32_t)a.eax); }
ADAPTER(map_px_to_row) { return map_px_to_row_((int32_t)a.eax); }

PORT_FN(ani_seqno_to_frameno, ani_seqno_to_frameno_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(ani_seqno_stateno_get_offsets, ani_seqno_stateno_get_offsets_in, 0, fp_offsets, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(map_walkable, map_walkable_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(map_draw_tile, map_draw_tile_in, 0, fp_draw_tile, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(map_set_cell_raw, map_set_cell_raw_in, 0, fp_map_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(map_set_cell_redraw, map_set_cell_redraw_in, 0, fp_heap_tile, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(map_draw_tile_as, map_draw_tile_as_in, 0, fp_heap_tile, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(map_set_cell, map_set_cell_in, 0, fp_heap_tile, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(map_set_cross, map_set_cross_in, 0, fp_map_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(map_set_cross_redraw, map_set_cross_redraw_in, 0, fp_heap_bg, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(map_generate, map_generate_in, 0, fp_map_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(map_draw_all, map_draw_all_in, 0, fp_target_all, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(map_blit_dirty, map_blit_dirty_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(map_free, map_free_in, 0, fp_map_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(map_init, map_init_in, 0, fp_map_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(map_col_to_px, map_col_to_px_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(map_row_to_px, map_row_to_px_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(map_px_offset_x, map_px_offset_x_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(map_px_offset_y, map_px_offset_y_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(map_px_to_col, map_px_to_col_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(map_px_to_row, map_px_to_row_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
