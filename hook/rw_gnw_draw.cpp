// bmport -- stage 2.2a: GNW's drawing into 8-bit buffers: lines, boxes, fills, tiling a texture,
// lightening and swapping colours; the rectangle lists the window manager redraws through; MMX on/off. Every one takes (buffer, pitch or width/height, ...) and touches only
// the pixels it draws. The rectangle copies (buf_to_buf, trans_buf_to_buf) hand straight to the MMX blits,
// which are assembly (hook/gnw_asm.asm).
//
//   rect {x0, y0, x1, y1 (inclusive), next}: 0x14 bytes; 0x45c560 the free list (filled 10 at a time)
//   0x475390 the intensity tables: 256 colours x 256 levels (lighten_buf reads level 0x93)
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }

// The dword a fill writes: the colour's low byte twice in each half, the high half also keeping the
// argument's own top 16 bits (`mov dl,al / xchg ah,al / mov al,dl` then `shl 16 / or`)
uint32_t fill_pattern(uint32_t color) {
    uint32_t c = color & 0xff;
    uint32_t low = (color & 0xffff0000) | c << 8 | c;
    return low << 16 | low;
}
// `rep stosd` then `rep stosb` over n bytes
void fill_run(uint8_t* p, uint32_t n, uint32_t color) {
    const uint32_t pat = fill_pattern(color);
    uint32_t* d = (uint32_t*)p;
    for (uint32_t k = n >> 2; k; k--) *d++ = pat;
    uint8_t* b = (uint8_t*)d;
    for (uint32_t k = n & 3; k; k--) *b++ = (uint8_t)pat;
}

// A line from (x0, y0) to (x1, y1). Vertical lines are drawn from both ends; horizontal ones stop a pixel
// short of the far end; the rest step from both ends and from the middle out, four pixels a step.
void draw_line_(uint8_t* buf, int32_t pitch, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color) {
    const uint8_t c = (uint8_t)color;
    if (x0 == x1) {
        if (y0 > y1) { int32_t t = y0; y0 = y1; y1 = t; }
        uint8_t* top = buf + x0 + y0 * pitch;
        uint8_t* bottom = buf + y1 * pitch + x1;
        if (top > bottom) return;
        do {
            *bottom = c;
            bottom -= pitch;
            *top = c;
            top += pitch;
        } while (top <= bottom);
        return;
    }
    if (x0 > x1) {
        int32_t t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
    }
    uint8_t* a = buf + y0 * pitch + x0;            // from the start
    uint8_t* b = buf + y1 * pitch + x1;            // from the end
    if (y0 == y1) {
        fill_run(a, (uint32_t)(b - a), color);
        return;
    }
    const int32_t dx = x1 - x0;
    const int32_t mid_x = x0 + (dx >> 1);
    int32_t dy, mid_y, step;
    if (y0 > y1) {
        dy = y0 - y1;
        mid_y = y0 - (dy >> 1);
        step = -pitch;
    } else {
        dy = y1 - y0;
        mid_y = y0 + (dy >> 1);
        step = pitch;
    }
    uint8_t* m1 = buf + pitch * mid_y + mid_x;     // from the middle, forwards
    uint8_t* m2 = m1;                              // and backwards
    if (dx > dy) {
        int32_t err = dy - (dx >> 1);
        int32_t n = dx >> 2;
        for (;;) {
            *a = c; *b = c; *m1 = c; *m2 = c;
            if (n == 0) return;
            if (err >= 0) { a += step; m1 += step; b -= step; m2 -= step; err -= dx; }
            a++; m1++;
            err += dy;
            b--; n--; m2--;
        }
    } else {
        int32_t err = dx - (dy >> 1);
        int32_t n = dy >> 2;
        for (;;) {
            *a = c; *b = c; *m1 = c; *m2 = c;
            if (n == 0) return;
            if (err >= 0) { a++; m1++; b--; m2--; err -= dy; }
            a += step; m1 += step;
            err += dx;
            b -= step; n--; m2 -= step;
        }
    }
}

void line(uint32_t buf, uint32_t pitch, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint32_t color) {
    const uint32_t st[3] = {x1, y1, color};
    watcall_stack(game::gnw_draw_line_addr, 3, st, buf, pitch, x0, y0);
}
// The outline: top, bottom, left, right; a shaded box draws its bottom and right in the second colour
void draw_box_(uint32_t buf, uint32_t pitch, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1,
               uint32_t c1, uint32_t c2) {
    line(buf, pitch, x0, y0, x1, y0, c1);
    line(buf, pitch, x0, y1, x1, y1, c2);
    line(buf, pitch, x0, y0, x0, y1, c1);
    line(buf, pitch, x1, y0, x1, y1, c2);
}

// w x h pixels of one colour, `pitch` apart
void buf_fill_(uint8_t* buf, uint32_t w, uint32_t h, uint32_t pitch, uint32_t color) {
    for (uint32_t y = 0; y < h; y++, buf += pitch) fill_run(buf, w, color);
}

// Tile a texture ({int16 width, int16 height, pixels}) over w x h, starting from (x, y) in it
void buf_texture_(uint8_t* dst, int32_t w, int32_t h, int32_t pitch, const int16_t* tex, int32_t x, int32_t y) {
    const int32_t tw = tex[0], th = tex[1];
    const uint8_t* pixels = (const uint8_t*)(tex + 2);
    const int32_t x0 = x % tw;
    y %= th;
    const uint8_t* row = pixels + tw * y;
    for (int32_t r = 0; r < h; r++) {
        int32_t at = 0, from = x0;
        while (at < w) {
            int32_t n = tw - from;
            if (w - at < n) n = w - at;
            memcpy(dst + at, row + from, (uint32_t)n);  // (rep movsd, rep movsb: the same bytes)
            from += n;
            if (from == tw) from = 0;
            at += n;
        }
        y++;
        dst += pitch;
        if (th == y) { y = 0; row = pixels; }
        else row += tw;
    }
}

// Each pixel through the intensity table's level 0x93
void lighten_buf_(uint8_t* p, uint32_t w, uint32_t h, uint32_t pitch) {
    for (uint32_t y = 0; y < h; y++, p += pitch - w)
        for (uint32_t x = 0; x < w; x++, p++) *p = G(uint8_t, 0x475423 + ((uint32_t)*p << 8));
}

// Colours a and b trade places (a is checked first; each is compared as the whole argument)
void swap_color_buf_(uint8_t* p, uint32_t w, uint32_t h, uint32_t pitch, uint32_t a, uint32_t b) {
    for (uint32_t y = 0; y < h; y++, p += pitch - w)
        for (uint32_t x = 0; x < w; x++, p++) {
            if (*p == a) *p = (uint8_t)b;
            else if (*p == b) *p = (uint8_t)a;
        }
}

// ---- rectangles ---------------------------------------------------------------------------------------
struct Rect { int32_t x0, y0, x1, y1; Rect* next; };
Rect*& free_rects() { return *(Rect**)0x45c560; }

Rect* rect_malloc_() {
    if (!free_rects())
        for (int n = 0; n < 10; n++) {
            Rect* r = (Rect*)watcall(game::gnw_mem_malloc_addr, 0x14);
            if (!r) break;
            r->next = free_rects();
            free_rects() = r;
        }
    Rect* r = free_rects();
    if (!r) return 0;
    free_rects() = r->next;
    return r;
}
void rect_free_(Rect* r) { r->next = free_rects(); free_rects() = r; }
void rect_exit_() {
    while (Rect* r = free_rects()) {
        Rect* next = r->next;
        watcall(game::gnw_internal_free_addr, (uint32_t)r);
        free_rects() = next;
    }
}
// a and b overlapping: their overlap into *out, 0; else -1 (out holds a)
int32_t rect_intersection_(const Rect* a, const Rect* b, Rect* out) {
    memcpy(out, a, 16);
    if (a->x0 > b->x1 || a->x1 < b->x0 || a->y0 > b->y1 || a->y1 < b->y0) return -1;
    if (b->x0 > a->x0) out->x0 = b->x0;
    if (a->x1 > b->x1) out->x1 = b->x1;
    if (a->y0 < b->y0) out->y0 = b->y0;
    if (a->y1 > b->y1) out->y1 = b->y1;
    return 0;
}
Rect* new_rect() { return (Rect*)watcall(game::gnw_rect_malloc_addr); }
// What's left of a once b is cut out of it: up to four rectangles (above, left, right, below), as a list
Rect* rect_clip_(const Rect* a, const Rect* b) {
    Rect* head = 0;
    Rect in;
    if (watcall(game::gnw_rect_intersection_addr, (uint32_t)b, (uint32_t)a, (uint32_t)&in) != 0) {
        head = new_rect();
        if (head) { memcpy(head, a, 16); head->next = 0; }
        return head;
    }
    const int32_t part[4][4] = {
        {a->x0, a->y0, a->x1, in.y0 - 1},
        {a->x0, in.y0, in.x0 - 1, in.y1},
        {in.x1 + 1, in.y0, a->x1, in.y1},
        {a->x0, in.y1 + 1, a->x1, a->y1},
    };
    Rect** link = &head;
    for (int k = 0; k < 4; k++) {
        if (part[k][0] > part[k][2] || part[k][1] > part[k][3]) continue;
        Rect* r = new_rect();
        *link = r;
        if (!r) return 0;
        memcpy(r, part[k], 16);
        r->next = 0;
        link = &r->next;
    }
    return head;
}
// Cut `cut` out of every rectangle in the list: an overlapping one goes back to the free list, the pieces
// of it outside `cut` (above, below, left, right) take its place
void rect_clip_list_(Rect** link, const Rect* cut) {
    const Rect c = *cut;
    for (;;) {
        Rect* r = *link;
        if (!r) return;
        if (c.x1 < r->x0 || c.y1 < r->y0 || c.x0 > r->x1 || c.y0 > r->y1) { link = &r->next; continue; }
        Rect k = *r;
        *link = r->next;
        r->next = free_rects();
        free_rects() = r;
        auto add = [&](const Rect& piece) {
            Rect* n = new_rect();
            if (!n) return false;
            memcpy(n, &piece, 16);
            n->next = *link;
            *link = n;
            link = &n->next;
            return true;
        };
        if (k.y0 < c.y0) {
            Rect t = k;
            t.y1 = c.y0 - 1;
            if (!add(t)) return;
            k.y0 = c.y0;
        }
        if (k.y1 > c.y1) {
            Rect t = k;
            t.y0 = c.y1 + 1;
            if (!add(t)) return;
            k.y1 = c.y1;
        }
        if (k.x0 < c.x0) {
            Rect t = k;
            t.x1 = c.x0 - 1;
            if (!add(t)) return;
        }
        if (k.x1 > c.x1) {
            Rect t = k;
            t.x0 = c.x1 + 1;
            if (!add(t)) return;
        }
    }
}

// MMX for the blits, if the CPU has it (asked once); EAX comes back as the probe's answer when it asked.
// The probe's CPUID leaves EBX changed and the argument was kept in EBX: the first call stores CPUID's EBX
// (brand, CLFLUSH size, APIC ID -- never 0) as the flag, whatever was asked for. Kept.
uint32_t mmx_set_enabled_(uint32_t on) {
    uint32_t eax = on;
    if (!G(uint32_t, 0x45c4cc)) {
        uint32_t fn = game::gnw_mmx_is_supported_addr, probed, ebx_after;
#if defined(_MSC_VER)
        __asm {
            push ebx
            mov ebx, on
            call fn
            mov probed, eax
            mov ebx_after, ebx
            pop ebx
        }
#else
        // (the same: EBX = on going in, EAX and EBX coming out; ECX and EDX may change, as MSVC assumes of a block)
        ebx_after = on;
        __asm__ volatile("call *%2" : "=a"(probed), "+b"(ebx_after) : "r"(fn) : "ecx", "edx", "memory", "cc");
#endif
        on = ebx_after;
        eax = G(uint32_t, 0x4a3c0c) = probed;
        G(uint32_t, 0x45c4cc) = 1;
    }
    if (G(uint32_t, 0x4a3c0c)) G(uint32_t, 0x45c4c8) = on;
    return eax;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(draw_line) {
    draw_line_((uint8_t*)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0], (int32_t)a.stack[1], a.stack[2]);
    return 0;
}
ADAPTER(draw_box) { draw_box_(a.eax, a.edx, a.ebx, a.ecx, a.stack[0], a.stack[1], a.stack[2], a.stack[2]); return 0; }
ADAPTER(draw_shaded_box) { draw_box_(a.eax, a.edx, a.ebx, a.ecx, a.stack[0], a.stack[1], a.stack[2], a.stack[3]); return 0; }
// (src, w, h, src pitch, dst, dst pitch), cdecl; the blits take (dst, dst pitch, src, src pitch, w, h)
uint32_t blit(uint32_t fn, const uint32_t* s) {
    const uint32_t st[6] = {s[4], s[5], s[0], s[3], s[1], s[2]};
    cdecl_call(fn, 6, st);
    return 0;
}
ADAPTER(buf_to_buf) { return blit(game::gnw_mmx_blit_addr, a.stack); }
ADAPTER(trans_buf_to_buf) { return blit(game::gnw_mmx_blit_trans_addr, a.stack); }
ADAPTER(buf_fill) { buf_fill_((uint8_t*)a.eax, a.edx, a.ebx, a.ecx, a.stack[0]); return 0; }
ADAPTER(buf_texture) {
    buf_texture_((uint8_t*)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (const int16_t*)a.stack[0],
                 (int32_t)a.stack[1], (int32_t)a.stack[2]);
    return 0;
}
ADAPTER(lighten_buf) { lighten_buf_((uint8_t*)a.eax, a.edx, a.ebx, a.ecx); return 0; }
ADAPTER(rect_malloc) { (void)a; return (uint32_t)rect_malloc_(); }
ADAPTER(rect_free) { rect_free_((Rect*)a.eax); return a.eax; }
ADAPTER(rect_exit) { (void)a; rect_exit_(); return 0; }
ADAPTER(rect_intersection) { return (uint32_t)rect_intersection_((const Rect*)a.eax, (const Rect*)a.edx, (Rect*)a.ebx); }
ADAPTER(rect_clip) { return (uint32_t)rect_clip_((const Rect*)a.eax, (const Rect*)a.edx); }
ADAPTER(rect_clip_list) { rect_clip_list_((Rect**)a.eax, (const Rect*)a.edx); return 0; }
ADAPTER(mmx_set_enabled) { return mmx_set_enabled_(a.eax); }
ADAPTER(swap_color_buf) { swap_color_buf_((uint8_t*)a.eax, a.edx, a.ebx, a.ecx, a.stack[0], a.stack[1]); return 0; }

}  // namespace

// footprints: the rectangle drawn, from the arguments
static int fp_line(const WatcomArgs& a, PortRegion* r, int) {
    int32_t pitch = (int32_t)a.edx;
    int32_t y0 = (int32_t)a.ecx, y1 = (int32_t)a.stack[1];
    int32_t lo = y0 < y1 ? y0 : y1, hi = y0 < y1 ? y1 : y0;
    r[0] = {(void*)(a.eax + lo * pitch), (uint32_t)((hi - lo + 1) * pitch)};
    return 1;
}
static int fp_rows(const WatcomArgs& a, PortRegion* r, int) {     // (buf, w, h, pitch)
    r[0] = {(void*)a.eax, a.ebx ? (a.ebx - 1) * a.ecx + a.edx : 0};
    return 1;
}
static int fp_texture(const WatcomArgs& a, PortRegion* r, int) {
    int32_t h = (int32_t)a.ebx;
    r[0] = {(void*)a.eax, h > 0 ? (uint32_t)((h - 1) * (int32_t)a.ecx + (int32_t)a.edx) : 0};
    return 1;
}
static int fp_blit(const WatcomArgs& a, PortRegion* r, int) {     // (src, w, h, src pitch, dst, dst pitch)
    uint32_t h = a.stack[2];
    r[0] = {(void*)a.stack[4], h ? (h - 1) * a.stack[5] + a.stack[1] : 0};
    return 1;
}

PORT_FN(gnw_draw_line, draw_line_in, 12, fp_line, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_draw_box, draw_box_in, 12, fp_line, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_draw_shaded_box, draw_shaded_box_in, 16, fp_line, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_buf_to_buf, buf_to_buf_in, 0, fp_blit, PORT_CDECL | PORT_VOID, 0x53, 0x56, 0x57, 0x55, 0x8b)
PORT_FN(gnw_trans_buf_to_buf, trans_buf_to_buf_in, 0, fp_blit, PORT_CDECL | PORT_VOID, 0x53, 0x56, 0x57, 0x55, 0x8b)
PORT_FN(gnw_buf_fill, buf_fill_in, 4, fp_rows, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_buf_texture, buf_texture_in, 12, fp_texture, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_lighten_buf, lighten_buf_in, 0, fp_rows, PORT_VOID, 0x56, 0x57, 0x83, 0xec, 0x04)
PORT_FN(gnw_swap_color_buf, swap_color_buf_in, 8, fp_rows, PORT_VOID, 0x56, 0x57, 0x55, 0x83, 0xec)
int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_rect_out(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.ebx, 16}; return 1; }
static int fp_rect_free(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)(a.eax + 0x10), 4}; return 1; }
// the list's head (often in the caller's frame) and the heap the pieces come from
static int fp_clip_list(const WatcomArgs& a, PortRegion* r, int max) {
    r[0] = {(void*)a.eax, 4};
    return 1 + heap_footprint(a, r + 1, max - 1);
}

PORT_FN(gnw_rect_malloc, rect_malloc_in, 0, fp_heap, 0, 0x53, 0x52, 0x8b, 0x15, 0x60)
PORT_FN(gnw_rect_free, rect_free_in, 0, fp_rect_free, 0, 0x52, 0x8b, 0x15, 0x60, 0xc5)
PORT_FN(gnw_rect_exit, rect_exit_in, 0, fp_heap, PORT_VOID, 0x52, 0x83, 0x3d, 0x60, 0xc5)
PORT_FN(gnw_rect_intersection, rect_intersection_in, 0, fp_rect_out, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(gnw_rect_clip, rect_clip_in, 0, fp_heap, 0, 0x53, 0x56, 0x57, 0x83, 0xec)
PORT_FN(gnw_rect_clip_list, rect_clip_list_in, 0, fp_clip_list, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(gnw_mmx_set_enabled, mmx_set_enabled_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x89, 0xc3)
