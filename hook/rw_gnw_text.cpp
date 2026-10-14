// bmport -- stage 2.2c: GNW's text: font managers (each a range of font numbers and the functions that draw
// and measure in them), GNW's own bitmap fonts (font0.fon..font9.fon through the db layer), and drawing a
// string into a buffer -- shadowed, underlined or monospaced as the colour's high bits ask.
//
//   0x49d810 ten fonts {glyph count, height, spacing, glyphs {width, offset}, 1-bit rows}: 0x14 bytes each;
//   0x49da90 the current one. 0x49d8d8 ten managers (0x2c bytes: first, last, then 9 functions); 0x45c374
//   how many; 0x45c370 the current font number; 0x45c378.. the current manager's functions (to_buf first).
//   Colour: low byte the colour; 0x10000 shadow, 0x20000 underline, 0x40000 monospaced.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
struct Glyph { int32_t width, offset; };
struct Font { int32_t count, height, spacing; Glyph* glyphs; uint8_t* bits; };
struct Manager { int32_t first, last; uint32_t fn[9]; };
Font* fonts() { return (Font*)0x49d810; }
Font*& cur_font() { return *(Font**)0x49da90; }
Manager* managers() { return (Manager*)0x49d8d8; }
int32_t& manager_count() { return G(int32_t, 0x45c374); }

int32_t text_find_manager_(int32_t font, Manager** out) {
    for (int32_t i = 0; i < manager_count(); i++)
        if (font >= managers()[i].first && font <= managers()[i].last) { *out = &managers()[i]; return 1; }
    return 0;
}
int32_t text_add_manager_(const Manager* m) {
    if (!m || manager_count() >= 10 || m->first >= m->last) return -1;
    for (int32_t f = m->first; f <= m->last; f++) {
        Manager* have;
        if (watcall(game::gnw_text_find_manager_addr, (uint32_t)f, u(&have))) return -1;
    }
    memcpy(&managers()[manager_count()++], m, 0x2c);
    return 0;
}

// font<n>.fon: the 0x14-byte header, the glyphs, the bits (the last glyph's offset and rows end them)
int32_t text_load_font_(int32_t n) {
    char name[16];
    const uint32_t st[3] = {u(name), 0x45ab14, (uint32_t)n};      // "font%d.fon"
    cdecl_call(game::sprintf_addr, 3, st);
    const uint32_t s = watcall(game::gnw_db_fopen_addr, u(name), 0x45ab20);
    if (!s) return -1;
    Font& f = fonts()[n];
    if (watcall(game::gnw_db_fread_addr, u(&f), 0x14, 1, s) != 1) {
        watcall(game::gnw_db_fclose_addr, s);
        return -1;
    }
    f.glyphs = (Glyph*)watcall(game::gnw_mem_malloc_addr, (uint32_t)f.count << 3);
    if (!f.glyphs) {
        watcall(game::gnw_db_fclose_addr, s);
        return -1;
    }
    if ((int32_t)watcall(game::gnw_db_fread_addr, u(f.glyphs), 8, (uint32_t)f.count, s) != f.count) {
        watcall(game::gnw_internal_free_addr, u(f.glyphs));       // (the stream left open)
        return -1;
    }
    const Glyph& last = f.glyphs[f.count - 1];
    const uint32_t size = (uint32_t)(((last.width + 7) >> 3) * f.height + last.offset);
    f.bits = (uint8_t*)watcall(game::gnw_mem_malloc_addr, size);
    if (!f.bits) {
        watcall(game::gnw_db_fclose_addr, s);
        watcall(game::gnw_internal_free_addr, u(f.glyphs));
        return -1;
    }
    if (watcall(game::gnw_db_fread_addr, u(f.bits), 1, size, s) != size) {
        watcall(game::gnw_db_fclose_addr, s);
        watcall(game::gnw_internal_free_addr, u(f.glyphs));
        watcall(game::gnw_internal_free_addr, u(f.bits));
        return -1;
    }
    watcall(game::gnw_db_fclose_addr, s);
    return 0;
}
// The fonts that load (the others marked empty), GNW's manager for 0-9, the first font that loaded current
int32_t text_init_() {
    Manager m;
    memcpy(&m, (void*)0x431af0, 0x2c);               // GNW's own manager, as the code holds it
    int32_t first = -1;
    for (int32_t n = 0; n < 10; n++)
        if (watcall(game::gnw_text_load_font_addr, (uint32_t)n) == 0xffffffff) fonts()[n].count = 0;
        else if (first == -1) first = n;
    if (first == -1) return first;
    if (watcall(game::gnw_text_add_manager_addr, u(&m)) == 0xffffffff) return -1;
    watcall(game::gnw_text_font_addr, (uint32_t)first);
    return 0;
}
void text_exit_() {
    for (int n = 0; n < 10; n++)
        if (fonts()[n].count) {
            watcall(game::gnw_internal_free_addr, u(fonts()[n].glyphs));
            watcall(game::gnw_internal_free_addr, u(fonts()[n].bits));
        }
}
// GNW's fonts' "select": font n current if it loaded; EAX comes back as n * 20 (n under 10)
uint32_t text_font_set_builtin_(int32_t n) {
    if (n >= 10) return (uint32_t)n;
    if (fonts()[n].count) cur_font() = &fonts()[n];
    return (uint32_t)n * 0x14;
}
// Font n current: its manager's functions copied in, and its select function called
uint32_t text_font_(int32_t n) {
    Manager* m;
    const uint32_t found = watcall(game::gnw_text_find_manager_addr, (uint32_t)n, u(&m));
    if (!found) return found;
    for (int k = 0; k < 8; k++) G(uint32_t, 0x45c378 + k * 4) = m->fn[1 + k];
    G(int32_t, 0x45c370) = n;
    return watcall(m->fn[0], (uint32_t)n, u(m));
}

// A string into buf (`width` bytes wide at most, rows `pitch` apart) in the current font
void text_to_buf_(uint8_t* buf, const uint8_t* s, int32_t width, int32_t pitch, uint32_t color) {
    uint8_t flags = (uint8_t)(color >> 16);
    if (flags & 1) {                                  // the shadow first: down and right, in colour 0's nearest
        flags &= 0xfe;
        const uint32_t shadow = (color & 0xfffeff00) | G(uint8_t, 0x495390);
        const uint32_t st[1] = {shadow};
        watcall_stack(G(uint32_t, 0x45c378), 1, st, u(buf + pitch + 1), u(s), (uint32_t)width, (uint32_t)pitch);
    }
    const uint8_t ink = (uint8_t)color;
    int32_t mono = 0;
    if (flags & 4) mono = (int32_t)watcall(G(uint32_t, 0x45c394));
    uint8_t* at = buf;
    for (; *s; s++) {
        const Font* f = cur_font();
        if ((int32_t)*s >= f->count) continue;
        const int32_t w = f->glyphs[*s].width;
        uint8_t* next;
        if (flags & 4) {
            next = at + mono;
            at += (mono - f->spacing - w) / 2;
        } else next = at + w + f->spacing;
        if (next - buf > width) break;
        const uint8_t* bits = cur_font()->bits + cur_font()->glyphs[*s].offset;
        for (int32_t row = 0; row < cur_font()->height; row++) {
            uint8_t mask = 0x80;
            for (int32_t x = 0; x < w; x++, at++) {
                if (!mask) { mask = 0x80; bits++; }
                if (*bits & mask) *at = ink;
                mask >>= 1;
            }
            bits++;
            at += pitch - w;
        }
        at = next;
    }
    if (flags & 2) {                                  // underlined: the last row, as far as the text went
        const int32_t len = (int32_t)(at - buf);
        uint8_t* row = buf + (cur_font()->height - 1) * pitch;
        for (int32_t k = 0; k < len; k++) row[k] = ink;
    }
}

// widths: the string's (each glyph and the spacing), one glyph's, the monospaced string's, the widest glyph's
int32_t text_width_(const uint8_t* s) {
    Font* f = cur_font();
    int32_t w = 0;
    for (; *s; s++)
        if ((int32_t)*s < f->count) w += f->glyphs[*s].width + f->spacing;
    cur_font() = f;
    return w;
}
int32_t text_char_width_(uint32_t c) { return cur_font()->glyphs[c & 0xff].width; }
// the line height, the spacing, and a string's buffer size (width x height, through the current manager)
int32_t text_height_() { return cur_font()->height; }
int32_t text_spacing_() { return cur_font()->spacing; }
int32_t text_size_(uint32_t s) {
    const uint32_t w = watcall(G(uint32_t, 0x45c380), s);
    return (int32_t)(watcall(G(uint32_t, 0x45c37c), w) * w);   // (the height called with the width in EAX)
}
int32_t text_mono_width_(const char* s) {
    const int32_t m = (int32_t)watcall(G(uint32_t, 0x45c394), u(s));
    return m * (int32_t)strlen(s);
}
int32_t text_max_() {
    Font* f = cur_font();
    int32_t widest = 0;
    for (int32_t k = 0; k < f->count; k++)
        if (widest < f->glyphs[k].width) widest = f->glyphs[k].width;
    cur_font() = f;
    return f->spacing + widest;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(init) { (void)a; return (uint32_t)text_init_(); }
ADAPTER(exit) { (void)a; text_exit_(); return 0; }
ADAPTER(load_font) { return (uint32_t)text_load_font_((int32_t)a.eax); }
ADAPTER(add_manager) { return (uint32_t)text_add_manager_((const Manager*)a.eax); }
ADAPTER(set_builtin) { return text_font_set_builtin_((int32_t)a.eax); }
ADAPTER(font) { return text_font_((int32_t)a.eax); }
ADAPTER(find_manager) { return (uint32_t)text_find_manager_((int32_t)a.eax, (Manager**)a.edx); }
ADAPTER(to_buf) {
    text_to_buf_((uint8_t*)a.eax, (const uint8_t*)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, a.stack[0]);
    return 0;
}
ADAPTER(width) { return (uint32_t)text_width_((const uint8_t*)a.eax); }
ADAPTER(char_width) { return (uint32_t)text_char_width_(a.eax); }
ADAPTER(mono_width) { return (uint32_t)text_mono_width_((const char*)a.eax); }
ADAPTER(max) { (void)a; return (uint32_t)text_max_(); }
ADAPTER(height) { (void)a; return (uint32_t)text_height_(); }
ADAPTER(spacing) { (void)a; return (uint32_t)text_spacing_(); }
ADAPTER(size) { return (uint32_t)text_size_(a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_out(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, 4}; return 1; }
static int fp_to_buf(const WatcomArgs& a, PortRegion* r, int) {
    // the rows the font covers (and the shadow's, one more), from the buffer's start
    const int32_t h = cur_font() ? cur_font()->height + 1 : 1;
    r[0] = {(void*)a.eax, (uint32_t)(h * (int32_t)a.ecx + (int32_t)a.ebx + 1)};
    return 1;
}

PORT_FN(gnw_text_init, init_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_text_exit, exit_in, 0, fp_heap, PORT_VOID, 0x52, 0x31, 0xd2, 0x83, 0xba)
PORT_FN(gnw_text_load_font, load_font_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_text_add_manager, add_manager_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_text_font_set_builtin, set_builtin_in, 0, 0, 0, 0x52, 0x83, 0xf8, 0x0a, 0x7d)
PORT_FN(gnw_text_font, font_in, 0, 0, 0, 0x53, 0x52, 0x83, 0xec, 0x04)
PORT_FN(gnw_text_find_manager, find_manager_in, 0, fp_out, 0, 0x53, 0x51, 0x56, 0x89, 0xc3)
PORT_FN(gnw_text_to_buf, to_buf_in, 4, fp_to_buf, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_text_width, width_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_text_char_width, char_width_in, 0, 0, 0, 0x52, 0x8b, 0x15, 0x90, 0xda)
PORT_FN(gnw_text_mono_width, mono_width_in, 0, 0, 0, 0x51, 0x52, 0x57, 0x89, 0xc7)
PORT_FN(gnw_text_max, max_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x55)
PORT_FN(gnw_text_height, height_in, 0, 0, 0, 0xa1, 0x90, 0xda, 0x49, 0x00)
PORT_FN(gnw_text_spacing, spacing_in, 0, 0, 0, 0xa1, 0x90, 0xda, 0x49, 0x00)
PORT_FN(gnw_text_size, size_in, 0, 0, 0, 0x52, 0xff, 0x15, 0x80, 0xc3)
