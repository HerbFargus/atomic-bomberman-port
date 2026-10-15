// bmport -- stage 2.3a: datafile.c and pcx.c, the image loading under the game's graphics: a file name through
// the name mangler, .pcx files through the PCX reader and anything else through the loader the caller set,
// the 8-bit picture remapped from its own palette to the game's (through the RGB555 inverse table), and
// whole files read into memory.
//
//   0x45be38 the name mangler, 0x45be34 the loader for other files (name, palette, &w, &h); 0x4617c4 the last
//   palette loaded (768 bytes). PCX: 0x45bec8/0x45bec9 the decoder's run (count, value), kept between lines.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
const uint32_t k_palette = 0x4617c4;
const uint32_t k_datafile_c = 0x459e14;    // "datafile.c" (the allocator's file tag)
uint32_t mangle(uint32_t name, uint32_t edx = 0) { return watcall(G(uint32_t, 0x45be38), name, edx); }
uint8_t& run_count() { return G(uint8_t, 0x45bec8); }
uint8_t& run_value() { return G(uint8_t, 0x45bec9); }
uint32_t fgetc_(uint32_t s) { return watcall(game::gnw_db_fgetc_addr, s); }

// ---- pcx.c -------------------------------------------------------------------------------------------------
// A 16-bit word (the high half of the result is whatever the stack held: callers keep the low half)
uint32_t pcx_read_word_(uint32_t s) {
    uint32_t w = 0;
    watcall(game::gnw_db_fread_addr, u(&w), 2, 1, s);
    return w;
}
// The 128-byte header, field by field: maker, version, encoding, bits per pixel, the window (4 words), the
// resolutions, the 16-colour palette, reserved, planes, bytes per line, palette info, screen size, filler
void pcx_read_header_(uint8_t* h, uint32_t s) {
    for (int k = 0; k < 4; k++) h[k] = (uint8_t)fgetc_(s);
    for (int k = 0; k < 6; k++) *(uint16_t*)(h + 4 + k * 2) = (uint16_t)watcall(game::pcx_read_word_addr, s);
    for (uint32_t k = 0; k < 0x30; k++) h[0x10 + k] = (uint8_t)fgetc_(s);
    h[0x40] = (uint8_t)fgetc_(s);
    h[0x41] = (uint8_t)fgetc_(s);
    for (int k = 0; k < 4; k++) *(uint16_t*)(h + 0x42 + k * 2) = (uint16_t)watcall(game::pcx_read_word_addr, s);
    for (uint32_t k = 0; k < 0x36; k++) h[0x4a + k] = (uint8_t)fgetc_(s);
}
// One line of `width` bytes: the run left from the last line first, then runs (0xc0|n, value) or literals.
// The result: the bytes the runs covered, as a 16-bit signed number (what's left of a run stays for the next)
int32_t pcx_decode_line_(uint8_t* buf, int32_t width, uint32_t s) {
    int32_t i = 0, n = 0;
    for (;;) {
        n += run_count();
        while (run_count() != 0 && i < width) {
            buf[i] = run_value();
            run_count()--;
            i++;
        }
        if (run_count() != 0) {
            n -= run_count();
            return (int16_t)n;
        }
        const uint8_t b = (uint8_t)fgetc_(s);
        if ((b & 0xc0) == 0xc0) {
            run_count() = b & 0x3f;
            run_value() = (uint8_t)fgetc_(s);
        } else {
            run_count() = 1;
            run_value() = b;
        }
        if (i >= width) return (int16_t)n;
    }
}
// The 256-colour palette at the file's end (a version 5 file, 0x0c then 768 bytes); the position put back
int32_t pcx_read_palette_(const uint8_t* h, uint8_t* pal, uint32_t s) {
    if (h[1] != 5) return 0;
    const uint32_t at = watcall(game::gnw_db_ftell_addr, s);
    watcall(game::gnw_db_fseek_addr, s, watcall(game::gnw_db_filelength_addr, s) - 0x301, 0);
    if ((uint8_t)fgetc_(s) == 0xc) {
        for (int32_t k = 0; k < 0x300; k++) pal[k] = (uint8_t)fgetc_(s);
        watcall(game::gnw_db_fseek_addr, s, at, 0);
        return 1;
    }
    watcall(game::gnw_db_fseek_addr, s, at, 0);
    return 0;
}
// A PCX file: its pixels (planes x bytes-per-line per row, but rows stored `w` apart), size and palette
uint32_t pcx_load_(uint32_t name, int32_t* pw, int32_t* ph, uint8_t* pal) {
    const uint32_t s = watcall(game::gnw_db_fopen_addr, name, 0x45a8c0);     // "rb"
    if (!s) return 0;
    uint8_t h[0x80];
    watcall(game::pcx_read_header_addr, u(h), s);
    const int32_t w = (int32_t)*(uint16_t*)(h + 8) - (int32_t)*(uint16_t*)(h + 4) + 1;
    const int32_t ht = (int32_t)*(uint16_t*)(h + 0xa) - (int32_t)*(uint16_t*)(h + 6) + 1;
    *pw = w;
    *ph = ht;
    const int32_t line = (int32_t)h[0x41] * (int32_t)*(uint16_t*)(h + 0x42);
    uint8_t* p = (uint8_t*)watcall(game::mem_malloc_addr, (uint32_t)(line * ht), 0x45a8c3, 0xc3);   // "pcx.c"
    uint8_t* const pixels = p;
    if (!p) {
        watcall(game::gnw_db_fclose_addr, s);
        return 0;
    }
    run_value() = 0;
    run_count() = run_value();
    for (int32_t y = 0; y < ht; y++) {
        watcall(game::pcx_decode_line_addr, u(p), (uint32_t)line, s);
        p += w;
    }
    watcall(game::pcx_read_palette_addr, u(h), u(pal), s);
    watcall(game::gnw_db_fclose_addr, s);
    return u(pixels);
}

// ---- datafile.c --------------------------------------------------------------------------------------------
uint32_t datafile_default_name_mangler_(uint32_t name) { return name; }
// Pixels remapped from their palette (8-bit or VGA's 6-bit RGB) to the game's; colour 0 stays 0
void convert(uint8_t* p, const uint8_t* pal, int32_t w, int32_t h, int shift) {
    uint8_t* const end = p + w * h;
    uint8_t map[256];
    map[0] = 0;
    for (int32_t i = 1, j = 3; j < 0x300; j += 3, i++) {
        const uint32_t c = (uint32_t)(pal[j] >> shift) << 10 | (uint32_t)(pal[j + 1] >> shift) << 5 | (uint32_t)(pal[j + 2] >> shift);
        map[i] = G(uint8_t, 0x495390 + c);
    }
    for (; p < end; p++) *p = map[*p];
}
// An image's pixels, size and palette (to 0x4617c4): .pcx (by the extension after the last dot) through the PCX
// reader, other files through the loader set (none set: 0)
uint32_t datafile_read_raw_(uint32_t name, int32_t* pw, int32_t* ph) {
    uint32_t r = 0;
    name = mangle(name);
    const uint32_t dot = watcall(game::strrchr_addr, name, '.');
    if (dot) {
        if (watcall(game::strcmp_addr, dot + 1, 0x459e10) == 0)                          // "pcx"
            r = watcall(game::pcx_load_addr, name, u(pw), u(ph), k_palette);
        else if (G(uint32_t, 0x45be34))
            r = watcall(G(uint32_t, 0x45be34), name, k_palette, u(pw), u(ph));
    } else if (G(uint32_t, 0x45be34))
        r = watcall(G(uint32_t, 0x45be34), name, k_palette, u(pw), u(ph));
    return r;
}
uint32_t datafile_read_(uint32_t name, int32_t* pw, int32_t* ph) {
    const uint32_t r = watcall(game::datafile_read_raw_addr, name, u(pw), u(ph));
    if (r) watcall(game::datafile_convert_palette_addr, r, k_palette, (uint32_t)*pw, (uint32_t)*ph);
    return r;
}
// Only the palette: the pixels freed
uint32_t datafile_load_palette_(uint32_t name) {
    int32_t w, h;
    const uint32_t r = watcall(game::datafile_read_raw_addr, name, u(&w), u(&h));
    if (!r) return 0;
    watcall(game::mem_free_addr, r, k_datafile_c, 0x92);
    return k_palette;
}
// Packed to the rows before the first row starting with 0, each to its first 0: the rows' bytes copied end to
// end, the width the last row's, the height the rows kept. (No row kept: the width is left unset -- the
// original's is whatever its stack held.)
void datafile_trim_(uint8_t* buf, int32_t* pw, int32_t* ph) {
    const int32_t w = *pw, h = *ph;
    uint8_t* const tmp = (uint8_t*)watcall(game::mem_malloc_addr, (uint32_t)(w * h), k_datafile_c, 0x9b);
    uint8_t* out = tmp;
    int32_t x = 0, y = 0;
    for (; y < h; y++) {
        if (buf[y * w] == 0) break;
        for (x = 0; x < w; x++) {
            if (buf[y * w + x] == 0) break;
            *out++ = buf[y * w + x];
        }
    }
    *pw = x;
    *ph = y;
    watcall(game::memcpy_addr, u(buf), u(tmp), (uint32_t)(x * y));
    watcall(game::mem_free_addr, u(tmp), k_datafile_c, 0xa9);
}
// A whole file in a new block, its size through `size` (out of memory: 0, and the file left open)
uint32_t datafile_load_block_(uint32_t name, uint32_t* size) {
    const uint32_t s = watcall(game::gnw_db_fopen_addr, mangle(name, 0x459e1f), 0x459e1f);   // "rb"
    if (!s) return 0;
    const uint32_t n = watcall(game::gnw_db_filelength_addr, s);
    const uint32_t p = watcall(game::mem_malloc_addr, n, k_datafile_c, 0xb7);
    if (!p) {
        *size = 0;
        return 0;
    }
    watcall(game::gnw_db_fread_addr, p, 1, n, s);
    watcall(game::gnw_db_fclose_addr, s);
    *size = n;
    return p;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(read_word) { return pcx_read_word_(a.eax); }
ADAPTER(read_header) { pcx_read_header_((uint8_t*)a.eax, a.edx); return 0; }
ADAPTER(decode_line) { return (uint32_t)pcx_decode_line_((uint8_t*)a.eax, (int32_t)a.edx, a.ebx); }
ADAPTER(read_palette) { return (uint32_t)pcx_read_palette_((const uint8_t*)a.eax, (uint8_t*)a.edx, a.ebx); }
ADAPTER(load) { return pcx_load_(a.eax, (int32_t*)a.edx, (int32_t*)a.ebx, (uint8_t*)a.ecx); }
ADAPTER(mangler) { return datafile_default_name_mangler_(a.eax); }
ADAPTER(set_mangler) { G(uint32_t, 0x45be38) = a.eax; return a.eax; }
ADAPTER(set_loader) { G(uint32_t, 0x45be34) = a.eax; return a.eax; }
ADAPTER(convert) { convert((uint8_t*)a.eax, (const uint8_t*)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, 3); return 0; }
ADAPTER(convert_vga) { convert((uint8_t*)a.eax, (const uint8_t*)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, 1); return 0; }
ADAPTER(read_raw) { return datafile_read_raw_(a.eax, (int32_t*)a.edx, (int32_t*)a.ebx); }
ADAPTER(read) { return datafile_read_(a.eax, (int32_t*)a.edx, (int32_t*)a.ebx); }
ADAPTER(load_palette) { return datafile_load_palette_(a.eax); }
ADAPTER(trim) { datafile_trim_((uint8_t*)a.eax, (int32_t*)a.edx, (int32_t*)a.ebx); return 0; }
ADAPTER(get_palette) { (void)a; return k_palette; }
ADAPTER(load_block) { return datafile_load_block_(a.eax, (uint32_t*)a.edx); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_two_out(const WatcomArgs& a, PortRegion* r, int max) {      // &w, &h (and the heap)
    r[0] = {(void*)a.edx, 4};
    r[1] = {(void*)a.ebx, 4};
    return 2 + heap_footprint(a, r + 2, max - 2);
}
static int fp_size(const WatcomArgs& a, PortRegion* r, int max) {
    r[0] = {(void*)a.edx, 4};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
// (the stream readers take the heap too: a read can refill the stream's buffer, which lives there)
static int fp_header(const WatcomArgs& a, PortRegion* r, int max) {
    r[0] = {(void*)a.eax, 0x80};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_line(const WatcomArgs& a, PortRegion* r, int max) {
    if ((int32_t)a.edx <= 0) return heap_footprint(a, r, max);
    r[0] = {(void*)a.eax, a.edx};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_palette(const WatcomArgs& a, PortRegion* r, int max) {
    r[0] = {(void*)a.edx, 0x300};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_convert(const WatcomArgs& a, PortRegion* r, int) {
    const int32_t n = (int32_t)a.ebx * (int32_t)a.ecx;
    if (n <= 0) return 0;
    r[0] = {(void*)a.eax, (uint32_t)n};
    return 1;
}
static int fp_trim(const WatcomArgs& a, PortRegion* r, int max) {
    const int32_t n = *(int32_t*)a.edx * *(int32_t*)a.ebx;
    int k = 0;
    if (n > 0) r[k++] = {(void*)a.eax, (uint32_t)n};
    r[k++] = {(void*)a.edx, 4};
    r[k++] = {(void*)a.ebx, 4};
    return k + heap_footprint(a, r + k, max - k);
}

// (the readers go through the db layer's files: shadowed with the OS replayed, as the db layer is)
PORT_FN(pcx_read_word, read_word_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(pcx_read_header, read_header_in, 0, fp_header, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(pcx_decode_line, decode_line_in, 0, fp_line, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(pcx_read_palette, read_palette_in, 0, fp_palette, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(pcx_load, load_in, 0, fp_two_out, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(datafile_default_name_mangler, mangler_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(datafile_set_name_mangler, set_mangler_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(datafile_set_loader, set_loader_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(datafile_convert_palette, convert_in, 0, fp_convert, PORT_VOID, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(datafile_convert_palette_vga, convert_vga_in, 0, fp_convert, PORT_VOID, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(datafile_read_raw, read_raw_in, 0, fp_two_out, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(datafile_read, read_in, 0, fp_two_out, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(datafile_load_palette, load_palette_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(datafile_trim, trim_in, 0, fp_trim, PORT_VOID, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(datafile_get_palette, get_palette_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(datafile_load_block, load_block_in, 0, fp_size, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
