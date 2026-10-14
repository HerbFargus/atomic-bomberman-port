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
