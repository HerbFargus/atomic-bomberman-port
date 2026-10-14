// bmport -- stage 2.2a: GNW's colour module: the palette (6-bit, 0x45c000) and which entries are real,
// the 15-bit inverse table (0x495390: RGB555 -> nearest palette index), the intensity tables (0x475390:
// colour x level), the mix tables (0x465390 add, 0x485390 multiply), the blend tables (0x464e90, one
// 0x1000-byte table per colour, made on demand, reference counted), the palette load (through I/O
// callbacks) and the system palette (0x464b50, through the brightness map 0x464e50).
//
// The inverse table comes from Heckbert-style incremental search over the 32x32x32 cube (the red, green and
// blue loops), all of whose working state lives in globals (0x49d394..0x49d724) -- kept there, read and
// written in the original's order. set_mix_table_color and color_set_brightness are x87 (gnw_asm.asm).
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
#define CG(a) G(uint32_t, a)                         // the colour module's globals

uint32_t rgb(uint32_t c) { return watcall(game::gnw_color_to_rgb_addr, c); }

// calculate_color: the intensity table at (colour, level >> 9); the level's other bits ride along in EAX
uint32_t calculate_color_(uint32_t level, uint32_t color) {
    const int32_t i = (int32_t)level >> 9;
    return ((uint32_t)i & ~0xffu) | G(uint8_t, 0x475390 + (color & 0xff) * 0x100 + i);
}
// a palette entry as RGB555 (each 6-bit channel halved)
uint32_t color_to_rgb_(uint32_t c) {
    const uint8_t* p = (const uint8_t*)0x45c000 + (c & 0xff) * 3;
    return (((uint32_t)(p[0] >> 1) << 5 | (uint32_t)(p[1] >> 1)) << 5) | (uint32_t)(p[2] >> 1);
}
// The palette as the system's: kept as given, sent through the brightness map
void set_system_palette_(const uint8_t* pal) {
    uint8_t out[0x300];
    for (int i = 0; i < 0x300; i++) {
        out[i] = G(uint8_t, 0x464e50 + pal[i]);
        G(uint8_t, 0x464b50 + i) = pal[i];
    }
    watcall(game::gnw_dd_set_palette_addr, u(out));
}

// One colour's 128 intensity levels: 0..0x7f fade to black, 0x80..0xff to white (16.16 steps of 0x200)
void set_intensity_table_color_(uint32_t color) {
    const uint8_t c = (uint8_t)color;
    uint32_t step = 0;
    for (int i = 0; i < 0x80; i++, step += 0x200) {
        const int32_t r = (int32_t)(rgb(c) & 0x7c00) >> 10;
        const int32_t g = (int32_t)(rgb(c) & 0x3e0) >> 5;
        const int32_t b = (int32_t)(rgb(c) & 0x1f);
        const int32_t s = (int32_t)step;
        uint32_t k = (uint32_t)((r * s) >> 16) << 10 | (uint32_t)((g * s) >> 16) << 5 | (uint32_t)((b * s) >> 16);
        G(uint8_t, 0x475390 + c * 0x100 + i) = G(uint8_t, 0x495390 + k);
        k = (uint32_t)(r + ((0x1f - r) * s >> 16)) << 10 | (uint32_t)(g + ((0x1f - g) * s >> 16)) << 5 |
            (uint32_t)(b + ((0x1f - b) * s >> 16));
        G(uint8_t, 0x475410 + c * 0x100 + i) = G(uint8_t, 0x495390 + k);
    }
}
void set_intensity_tables_() {
    for (uint32_t c = 0; c < 0x100; c++)
        if (G(uint8_t, 0x465290 + c)) watcall(game::gnw_set_intensity_table_color_addr, c);
        else watcall(game::memset_addr, 0x475390 + c * 0x100, 0, 0x100);
}

// The palette from a file, through the I/O callbacks (open, read, close at 0x49d3f0/e8/ec): 256 RGB
// triples (an entry over 63 is no colour), the inverse table, then either "NEWC" and the intensity and
// mix tables, or those tables made here
uint32_t color_palette_load_(uint32_t name, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (CG(0x45bffc)) watcall(CG(0x45bffc), name, edx, ebx, ecx);
    const uint32_t fd = CG(0x49d3f0) ? watcall(CG(0x49d3f0), name, 0x200, ebx, ecx) : 0xffffffff;
    if (fd == 0xffffffff) {
        CG(0x45bfe0) = 0x45aa28;                    // "color.c: color table not found"
        return 0;
    }
    auto rd = [&](void* to, uint32_t n) { if (CG(0x49d3e8)) watcall(CG(0x49d3e8), fd, u(to), n, fd); };
    for (int i = 0; i < 0x100; i++) {
        uint8_t r, g, b;
        rd(&r, 1);
        rd(&g, 1);
        rd(&b, 1);
        if (r > 0x3f || g > 0x3f || b > 0x3f) {
            r = g = b = 0;
            G(uint8_t, 0x465290 + i) = 0;
        } else G(uint8_t, 0x465290 + i) = 1;
        G(uint8_t, 0x45c000 + i * 3) = r;
        G(uint8_t, 0x45c001 + i * 3) = g;
        G(uint8_t, 0x45c002 + i * 3) = b;
    }
    rd((void*)0x495390, 0x8000);
    uint32_t tag = 0;
    rd(&tag, 4);
    if (tag == 0x4e455743) {                        // "NEWC"
        rd((void*)0x475390, 0x10000);
        rd((void*)0x465390, 0x10000);
        rd((void*)0x485390, 0x10000);
    } else {
        watcall(game::gnw_set_intensity_tables_addr);
        for (uint32_t c = 0; c < 0x100; c++) watcall(game::gnw_set_mix_table_color_addr, c);
    }
    watcall(game::gnw_rebuild_color_blend_tables_addr);
    if (CG(0x49d3ec)) watcall(CG(0x49d3ec), fd);
    return 1;
}

// A colour's blend table: row 0 the identity, rows 1-7 each colour moved 1/7..7/7 towards this one, rows
// 8-15 this colour at rising intensity
void build_blend_table_(uint8_t* t, uint32_t color) {
    const uint8_t c = (uint8_t)color;
    const int32_t r = (int32_t)(rgb(c) & 0x7c00) >> 10;
    const int32_t g = (int32_t)(rgb(c) & 0x3e0) >> 5;
    const int32_t b = (int32_t)(rgb(c) & 0x1f);
    for (int i = 0; i < 0x100; i++) t[i] = (uint8_t)i;
    int32_t ar = r, ag = g, ab = b, w = 6;
    for (uint8_t* row = t + 0x100; row != t + 0x800; row += 0x100) {
        for (uint32_t j = 0; j < 0x100; j++) {
            const int32_t R = (w * ((int32_t)(rgb(j) & 0x7c00) >> 10) + ar) / 7;
            const int32_t Gr = (w * ((int32_t)(rgb(j) & 0x3e0) >> 5) + ag) / 7;
            const int32_t B = (w * (int32_t)(rgb(j) & 0x1f) + ab) / 7;
            row[j] = G(uint8_t, 0x495390 + ((uint32_t)R << 10 | (uint32_t)Gr << 5 | (uint32_t)B));
        }
        w--;
        ab += b;
        ag += g;
        ar += r;
    }
    int32_t level = 0;
    for (uint8_t* row = t + 0x800; row != t + 0x1000; row += 0x100, level += 0x10000)
        for (int j = 0; j < 0x100; j++)
            row[j] = (uint8_t)watcall(game::gnw_calculate_color_addr, (uint32_t)(level / 7 + 0xffff), c);
}
void rebuild_color_blend_tables_() {
    for (uint32_t c = 0; c < 0x100; c++)
        if (CG(0x464e90 + c * 4)) watcall(game::gnw_build_blend_table_addr, CG(0x464e90 + c * 4), c);
}
void free_color_blend_table_(uint32_t color) {
    const uint32_t at = 0x464e90 + (color & 0xff) * 4;
    uint32_t t = CG(at);
    if (!t) return;
    uint32_t refs = G(uint32_t, t - 4) - 1;
    G(uint32_t, t - 4) = refs;
    if (refs) return;
    watcall(CG(0x45bff8), CG(at) - 4);
    CG(at) = refs;
}

// ---- the inverse table ------------------------------------------------------------------------------
uint32_t inv_blue_loop_(uint32_t first) {
    const uint8_t index = (uint8_t)CG(0x49d394);
    const uint32_t step2 = CG(0x49d3a0) * 2;
    if (first) {
        CG(0x49d724) = CG(0x49d3c0);
        CG(0x49d71c) = CG(0x49d39c) - 1;
        CG(0x49d720) = 0;
        CG(0x49d718) = CG(0x49d3a8);
    }
    int32_t b = (int32_t)CG(0x49d724);
    uint32_t dist = CG(0x49d3dc), inc = CG(0x49d718);
    uint32_t found = 0;
    uint32_t* d = (uint32_t*)CG(0x49d3c4);
    const int32_t hi = (int32_t)CG(0x49d71c);
    uint8_t* out = (uint8_t*)CG(0x49d3d8);
    for (; b <= hi; b++, d++, out++, dist += inc, inc += step2)
        if (dist < *d) {                            // the first cell this colour is nearer for
            if (b > (int32_t)CG(0x49d724)) {
                CG(0x49d724) = (uint32_t)b;
                CG(0x49d3c4) = u(d);
                CG(0x49d3d8) = u(out);
                CG(0x49d3dc) = dist;
                CG(0x49d718) = inc;
            }
            found = 1;
            break;
        }
    while (b <= hi && dist < *d) {
        b++;
        out++;
        *d++ = dist;
        dist += inc;
        out[-1] = index;
        inc += step2;
    }
    const int32_t lo = (int32_t)CG(0x49d720);
    int32_t bb = (int32_t)CG(0x49d724) - 1;
    uint32_t binc = CG(0x49d718) - step2;
    uint32_t bdist = CG(0x49d3dc) - binc;
    uint8_t* bout = (uint8_t*)CG(0x49d3d8) - 1;
    uint32_t* bd = (uint32_t*)CG(0x49d3c4) - 1;
    if (!found)
        for (; bb >= lo; bb--, bd--, bout--) {
            if (bdist < *bd) {
                found = 1;
                CG(0x49d724) = (uint32_t)bb;
                CG(0x49d3c4) = u(bd);
                CG(0x49d3d8) = u(bout);
                CG(0x49d3dc) = bdist;
                CG(0x49d718) = binc;
                break;
            }
            binc -= step2;
            bdist -= binc;
        }
    while (bb >= lo && bdist < *bd) {
        bb--;
        bout--;
        binc -= step2;
        *bd-- = bdist;
        bdist -= binc;
        bout[1] = index;
    }
    return found;
}

uint32_t inv_green_loop_(uint32_t first) {
    const uint32_t step2 = CG(0x49d3a0) * 2;
    if (first) {
        CG(0x49d714) = CG(0x49d3bc);
        CG(0x49d70c) = CG(0x49d39c) - 1;
        CG(0x49d710) = 0;
        CG(0x49d708) = CG(0x49d3ac);
    }
    int32_t g = (int32_t)CG(0x49d714);
    CG(0x49d3dc) = CG(0x49d700) = CG(0x49d3d0);
    uint32_t inc = CG(0x49d708);
    CG(0x49d3c4) = CG(0x49d6fc) = CG(0x49d3b0);
    const int32_t hi = (int32_t)CG(0x49d70c);
    CG(0x49d3d8) = CG(0x49d6f8) = CG(0x49d3d4);
    uint32_t found = 0, arg = 1;
    if (g <= hi) {
        CG(0x49d704) = inc;
        do {
            if (watcall(game::gnw_color_inv_blue_loop_addr, arg)) {
                inc = CG(0x49d704);
                if (!found) {
                    if (g > (int32_t)CG(0x49d714)) {
                        CG(0x49d3b0) = CG(0x49d6fc);
                        CG(0x49d714) = (uint32_t)g;
                        CG(0x49d3d4) = CG(0x49d6f8);
                        CG(0x49d708) = inc;
                        CG(0x49d3d0) = CG(0x49d700);
                    }
                    found = 1;
                }
            } else {
                inc = CG(0x49d704);
                if (found) break;
            }
            const uint32_t row = CG(0x49d3e0);
            g++;
            CG(0x49d3c4) += row * 4;
            CG(0x49d6fc) += row * 4;
            CG(0x49d3d8) += row;
            CG(0x49d6f8) += row;
            arg = 0;
            CG(0x49d3dc) += inc;
            CG(0x49d700) += inc;
            inc += step2;
            CG(0x49d704) = inc;
        } while (g <= (int32_t)CG(0x49d70c));
    }
    g = (int32_t)CG(0x49d714);
    inc = CG(0x49d708) - step2;
    CG(0x49d3dc) = CG(0x49d700) = CG(0x49d3d0) - inc;
    CG(0x49d3c4) = CG(0x49d6fc) = CG(0x49d3b0) - CG(0x49d3e0) * 4;
    const int32_t lo = (int32_t)CG(0x49d710);
    g--;
    CG(0x49d704) = inc;
    CG(0x49d3d8) = CG(0x49d6f8) = CG(0x49d3d4) - CG(0x49d3e0);
    arg = 1;
    if (g >= lo) {
        do {
            if (watcall(game::gnw_color_inv_blue_loop_addr, arg)) {
                if (!found) {
                    found = 1;
                    CG(0x49d3b0) = CG(0x49d6fc);
                    CG(0x49d714) = (uint32_t)g;
                    CG(0x49d3d4) = CG(0x49d6f8);
                    CG(0x49d708) = CG(0x49d704);
                    CG(0x49d3d0) = CG(0x49d700);
                }
            } else if (found) break;
            const uint32_t row = CG(0x49d3e0);
            g--;
            CG(0x49d3c4) -= row * 4;
            CG(0x49d6fc) -= row * 4;
            CG(0x49d6f8) -= row;
            CG(0x49d3d8) -= row;
            inc = CG(0x49d704) - step2;
            CG(0x49d704) = inc;
            CG(0x49d3dc) -= inc;
            CG(0x49d700) -= inc;
            arg = 0;
        } while (g >= (int32_t)CG(0x49d710));
    }
    return found;
}

uint32_t inv_red_loop_() {
    const uint32_t step2 = CG(0x49d3a0) * 2;
    int32_t r = (int32_t)CG(0x49d3cc);
    CG(0x49d3d0) = CG(0x49d3c8);
    uint32_t inc = CG(0x49d3a4);
    CG(0x49d3b0) = CG(0x49d3b4);
    CG(0x49d3d4) = CG(0x49d3b8);
    uint32_t found = 0, arg = 1;
    if (r < (int32_t)CG(0x49d39c)) {
        CG(0x49d6f4) = inc;
        do {
            if (watcall(game::gnw_color_inv_green_loop_addr, arg)) {
                found = 1;
                inc = CG(0x49d6f4);
            } else {
                inc = CG(0x49d6f4);
                if (found) break;
            }
            r++;
            CG(0x49d3b0) += CG(0x49d3e4) * 4;
            CG(0x49d3d4) += CG(0x49d3e4);
            CG(0x49d3d0) += inc;
            arg = 0;
            inc += step2;
            CG(0x49d6f4) = inc;
        } while (r < (int32_t)CG(0x49d39c));
    }
    inc = CG(0x49d3a4) - step2;
    CG(0x49d3d0) = CG(0x49d3c8) - inc;
    r = (int32_t)CG(0x49d3cc) - 1;
    CG(0x49d3b0) = CG(0x49d3b4) - CG(0x49d3e4) * 4;
    CG(0x49d6f4) = inc;
    CG(0x49d3d4) = CG(0x49d3b8) - CG(0x49d3e4);
    arg = 1;
    while (r >= 0) {
        if (watcall(game::gnw_color_inv_green_loop_addr, arg)) found = 1;
        else if (found) break;
        const uint32_t row = CG(0x49d3e4);
        r--;
        CG(0x49d3b0) -= row * 4;
        CG(0x49d3d4) -= row;
        inc = CG(0x49d6f4) - step2;
        CG(0x49d6f4) = inc;
        CG(0x49d3d0) -= inc;
        arg = 0;
    }
    return found;
}

// The inverse table from a palette of 8-bit RGB (entries flagged in `skip` are no colour), and every table
// that follows from it; 1 if there was no memory for the search
uint32_t color_build_inverse_table_(const uint8_t* pal, const uint8_t* skip) {
    CG(0x49d39c) = 0x20;
    CG(0x49d3a0) = 0x40;
    CG(0x49d3e0) = 0x20;
    CG(0x49d3e4) = 0x400;
    CG(0x49d398) = 8;
    uint32_t* dist = (uint32_t*)watcall(game::malloc_addr, 0x20000);
    if (!dist) return 1;
    const int32_t side = (int32_t)CG(0x49d39c);
    uint32_t* d = dist;
    for (int32_t n = side * side * side; n > 0; n--) *d++ = 0xffffffff;
    watcall(game::memset_addr, 0x495390, 0, 0x8000);
    for (CG(0x49d394) = 0; CG(0x49d394) < 0x100; CG(0x49d394)++) {
        const uint32_t i = CG(0x49d394);
        if (skip && skip[i]) {
            G(uint8_t, 0x465290 + i) = 0;
            continue;
        }
        const int32_t cell = (int32_t)CG(0x49d398);
        const int32_t r = pal[i * 3], g = pal[i * 3 + 1], b = pal[i * 3 + 2];
        CG(0x49d3cc) = (uint32_t)(r >> 3);
        CG(0x49d3c0) = (uint32_t)(b >> 3);
        CG(0x49d3bc) = (uint32_t)(g >> 3);
        const int32_t half = cell / 2;
        const int32_t dr = r - ((int32_t)CG(0x49d3cc) * cell + half);
        CG(0x49d3d0) = (uint32_t)dr;
        const int32_t dg = g - ((int32_t)CG(0x49d3bc) * cell + half);
        CG(0x49d3dc) = (uint32_t)dg;
        const int32_t db = b - (half + (int32_t)CG(0x49d3c0) * cell);
        CG(0x49d3c8) = (uint32_t)(dr * dr) / 9 + (uint32_t)(dg * dg) / 0x24 + (uint32_t)(db * db);
        CG(0x49d3a4) = (CG(0x49d3a0) * (CG(0x49d3cc) + 1) - (uint32_t)(r * cell)) * 2;
        CG(0x49d3ac) = (CG(0x49d3a0) * (CG(0x49d3bc) + 1) - (uint32_t)(g * cell)) * 2;
        CG(0x49d3a8) = (CG(0x49d3a0) * (CG(0x49d3c0) + 1) - (uint32_t)(b * cell)) * 2;
        const uint32_t at = CG(0x49d3cc) * CG(0x49d3e4) + CG(0x49d3bc) * CG(0x49d3e0) + CG(0x49d3c0);
        CG(0x49d3b4) = u(dist) + at * 4;
        CG(0x49d3b8) = 0x495390 + at;
        CG(0x49d398) = (uint32_t)cell;
        watcall(game::gnw_color_inv_red_loop_addr);
        G(uint8_t, 0x45c001 + i * 3) = (uint8_t)(g >> 2);
        G(uint8_t, 0x45c002 + i * 3) = (uint8_t)(b >> 2);
        G(uint8_t, 0x45c000 + i * 3) = (uint8_t)(r >> 2);
        G(uint8_t, 0x465290 + i) = 1;
    }
    watcall(game::free_addr, u(dist));
    watcall(game::gnw_set_intensity_tables_addr);
    for (uint32_t c = 0; c < 0x100; c++) watcall(game::gnw_set_mix_table_color_addr, c);
    watcall(game::gnw_rebuild_color_blend_tables_addr);
    return 0;
}

// Once: brightness 1.0, the palette from color.pal, and it as the system's
uint32_t init_colors_() {
    if (CG(0x45bfe4)) return 1;
    CG(0x45bfe4) = 1;
    const uint32_t one[2] = {0, 0x3ff00000};
    watcall_stack(game::gnw_color_set_brightness_addr, 2, one, 0, 0, 1, 0);
    if (watcall(game::gnw_color_palette_load_addr, 0x45aaa0) != 1) return 0;   // "color.pal"
    watcall(game::gnw_set_system_palette_addr, 0x45c000);
    return 1;
}
void colors_close_() {
    for (uint32_t c = 0; c < 0x100; c++) watcall(game::gnw_free_color_blend_table_addr, c);
    for (int32_t i = 0; i < (int32_t)CG(0x49d390); i++) watcall(game::free_addr, CG(0x464b10 + i * 4));
    CG(0x49d390) = 0;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(color_init_io) { CG(0x49d3f0) = a.eax; CG(0x49d3e8) = a.edx; CG(0x49d3ec) = a.ebx; return a.eax; }
ADAPTER(color_free_default) { return watcall(game::free_addr, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(color_malloc_default) { return watcall(game::malloc_addr, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(color_realloc_default) { return watcall(game::realloc_addr, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(calculate_color) { return calculate_color_(a.eax, a.edx); }
ADAPTER(color_to_rgb) { return color_to_rgb_(a.eax); }
ADAPTER(set_system_palette) { set_system_palette_((const uint8_t*)a.eax); return 0; }
ADAPTER(get_system_palette) { (void)a; return 0x464b50; }
ADAPTER(set_intensity_table_color) { set_intensity_table_color_(a.eax); return 0; }
ADAPTER(set_intensity_tables) { (void)a; set_intensity_tables_(); return 0; }
ADAPTER(color_palette_load) { return color_palette_load_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(build_blend_table) { build_blend_table_((uint8_t*)a.eax, a.edx); return 0; }
ADAPTER(rebuild_color_blend_tables) { (void)a; rebuild_color_blend_tables_(); return 0; }
ADAPTER(free_color_blend_table) { free_color_blend_table_(a.eax); return 0; }
ADAPTER(color_set_memory_procs) { CG(0x45bff0) = a.eax; CG(0x45bff4) = a.edx; CG(0x45bff8) = a.ebx; return a.eax; }
ADAPTER(color_build_inverse_table) { return color_build_inverse_table_((const uint8_t*)a.eax, (const uint8_t*)a.edx); }
ADAPTER(inv_red_loop) { (void)a; return inv_red_loop_(); }
ADAPTER(inv_green_loop) { return inv_green_loop_(a.eax); }
ADAPTER(inv_blue_loop) { return inv_blue_loop_(a.eax); }
ADAPTER(init_colors) { (void)a; return init_colors_(); }
ADAPTER(colors_close) { (void)a; colors_close_(); return 0; }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_blend(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, 0x1000}; return 1; }

PORT_FN(gnw_color_init_io, color_init_io_in, 0, 0, 0, 0xa3, 0xf0, 0xd3, 0x49, 0x00)
PORT_FN(gnw_color_free_default, color_free_default_in, 0, fp_heap, 0, 0xe9, 0x44, 0x67, 0x02, 0x00)
PORT_FN(gnw_color_malloc_default, color_malloc_default_in, 0, fp_heap, 0, 0xe9, 0xeb, 0x65, 0x02, 0x00)
PORT_FN(gnw_color_realloc_default, color_realloc_default_in, 0, fp_heap, 0, 0xe9, 0xd2, 0x66, 0x02, 0x00)
PORT_FN(gnw_calculate_color, calculate_color_in, 0, 0, 0, 0x81, 0xe2, 0xff, 0x00, 0x00)
PORT_FN(gnw_color_to_rgb, color_to_rgb_in, 0, 0, 0, 0x53, 0x52, 0x31, 0xd2, 0x88)
PORT_FN(gnw_set_system_palette, set_system_palette_in, 0, 0, PORT_VOID, 0x53, 0x52, 0x81, 0xec, 0x00)
PORT_FN(gnw_get_system_palette, get_system_palette_in, 0, 0, 0, 0xb8, 0x50, 0x4b, 0x46, 0x00)
PORT_FN(gnw_set_intensity_table_color, set_intensity_table_color_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_set_intensity_tables, set_intensity_tables_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_color_palette_load, color_palette_load_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_build_blend_table, build_blend_table_in, 0, fp_blend, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(gnw_rebuild_color_blend_tables, rebuild_color_blend_tables_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x31, 0xc9)
PORT_FN(gnw_free_color_blend_table, free_color_blend_table_in, 0, fp_heap, PORT_VOID, 0x53, 0x52, 0x31, 0xd2, 0x88)
PORT_FN(gnw_color_set_memory_procs, color_set_memory_procs_in, 0, 0, 0, 0xa3, 0xf0, 0xbf, 0x45, 0x00)
PORT_FN(gnw_color_build_inverse_table, color_build_inverse_table_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(gnw_color_inv_red_loop, inv_red_loop_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_color_inv_green_loop, inv_green_loop_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_color_inv_blue_loop, inv_blue_loop_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_init_colors, init_colors_in, 0, fp_heap, 0, 0x53, 0x52, 0x8b, 0x15, 0xe4)
PORT_FN(gnw_colors_close, colors_close_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x31)
