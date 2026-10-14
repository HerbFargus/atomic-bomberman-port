// fuzz -- the input generators, one per rewrite. Each fills in arguments and the game state the
// function reads, from the random source, within what the game can produce.
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include "fuzz.h"

// map_cell (rw_map.cpp): any grid up to 20 x 20, any cell values, x/y on and off the grid
static void make_map_cell(Rng& r, FuzzCase& c) {
    int w = r.range(1, 20), h = r.range(1, 20);
    int* cells = (int*)c.buffer(w * h * 4, "the grid", false);
    for (int i = 0; i < w * h; i++) cells[i] = (int)r.next();
    G(int, 0x4648ac) = w;
    G(int, 0x4648b4) = h;
    G(int*, 0x46222c) = cells;
    c.args.eax = (uint32_t)r.range(-3, w + 3);
    c.args.edx = (uint32_t)r.range(-3, h + 3);
    char d[64]; sprintf(d, "(%d,%d) on %dx%d", (int)c.args.eax, (int)c.args.edx, w, h);
    c.describe = d;
}

// ani_frame_info (rw_ani.cpp): a frame table of up to 64 frames, a valid frame number (the error path
// exits the game), each out-pointer null or not; every frame has a bitmap
static void make_ani_frame_info(Rng& r, FuzzCase& c) {
    int n = r.range(1, 64);
    uint8_t* frames = c.buffer(n * 12, "the frames", false);
    for (int i = 0; i < n * 12; i++) frames[i] = (uint8_t)r.next();
    for (int i = 0; i < n; i++) if (!*(uint32_t*)(frames + i * 12 + 8)) *(uint32_t*)(frames + i * 12 + 8) = 1;
    G(int, 0x461b68) = n;
    G(uint8_t*, 0x461b6c) = frames;
    c.args.eax = (uint32_t)r.range(0, n - 1);
    const char* outs[4] = {"*edx", "*ebx", "*ecx", "*stack[0]"};
    uint32_t ptrs[4];
    for (int k = 0; k < 4; k++) {
        if (r.chance(80)) {
            uint8_t* p = c.buffer(4, outs[k]);
            *(uint32_t*)p = r.next();
            ptrs[k] = (uint32_t)p;
        } else {
            ptrs[k] = 0;
        }
    }
    c.args.edx = ptrs[0]; c.args.ebx = ptrs[1]; c.args.ecx = ptrs[2];
    c.stack[0] = ptrs[3];
    c.args.stack = c.stack;
    char d[64]; sprintf(d, "frame %d of %d", (int)c.args.eax, n);
    c.describe = d;
}

static const FuzzTarget k_targets[] = {
    {"map_cell", 0, make_map_cell},
    {"ani_frame_info", 0, make_ani_frame_info},
    {0},
};
const FuzzTarget* fuzz_targets() { return k_targets; }
