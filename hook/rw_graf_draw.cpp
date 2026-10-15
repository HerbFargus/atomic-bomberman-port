// bmport -- rewrites from graf.c (see graf_lib.h): the draw target (window buffer or background copy), the
// picture loaders, the background / field-bitmap copies, the unclipped blits and fill, the clipped ANI frame
// draws (plain, solid colour, remapped) and the clip rect.
//
// Every copy goes through the game's memcpy / memset and GNW's buf_to_buf / trans_buf_to_buf / buf_fill;
// only the solid and remap frame draws have their own pixel loops (into a temporary mem_malloc'd buffer).
// Registers the original leaves untouched on the way into a callee are passed through (ECX mostly), and EAX
// at each return is what the original leaves there.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "graf_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
// 32-bit wrapping arithmetic, as the original's add / imul
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
inline int32_t sub_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
// target + y * pitch + x (the original adds x to the base first, then y * pitch)
inline uint32_t at_(uint32_t base, int32_t x, int32_t y, int32_t pitch) {
    return base + (uint32_t)x + (uint32_t)mul_(y, pitch);
}

uint32_t buf_to_buf_(uint32_t src, int32_t w, int32_t h, int32_t sp, uint32_t dst, int32_t dp) {
    const uint32_t args[6] = {src, (uint32_t)w, (uint32_t)h, (uint32_t)sp, dst, (uint32_t)dp};
    return cdecl_call(game::gnw_buf_to_buf_addr, 6, args);
}
uint32_t trans_buf_to_buf_(uint32_t src, int32_t w, int32_t h, int32_t sp, uint32_t dst, int32_t dp) {
    const uint32_t args[6] = {src, (uint32_t)w, (uint32_t)h, (uint32_t)sp, dst, (uint32_t)dp};
    return cdecl_call(game::gnw_trans_buf_to_buf_addr, 6, args);
}
// ani_frame_info(frameno, &w, &h, &hot_x, &hot_y) -> bitmap
uint32_t frame_info_(int32_t frameno, int32_t* w, int32_t* h, int32_t* hx, int32_t* hy) {
    const uint32_t args[1] = {u(hy)};
    return watcall_stack(game::ani_frame_info_addr, 1, args, (uint32_t)frameno, u(w), u(h), u(hx));
}

// graf_load_picture 0x4150f0: datafile_read(name, &w, &h) (ECX passed through); its result.
uint32_t graf_load_picture_(uint32_t name, uint32_t pw, uint32_t ph, uint32_t ecx) {
    return watcall(game::datafile_read_addr, name, pw, ph, ecx);
}

// graf_load_picture_raw 0x415120: datafile_read_raw(name, &w, &h); its result.
uint32_t graf_load_picture_raw_(uint32_t name, uint32_t pw, uint32_t ph, uint32_t ecx) {
    return watcall(game::datafile_read_raw_addr, name, pw, ph, ecx);
}

// graf_get_loaded_palette 0x415150: memcpy(graf_palette, datafile_get_palette(), 0x300) (EAX/EDX/ECX passed
// on untouched, EBX = 0x300); returns graf_palette.
uint32_t graf_get_loaded_palette_(uint32_t eax, uint32_t edx, uint32_t ecx) {
    const uint32_t pal = watcall(game::datafile_get_palette_addr, eax, edx, 0x300, ecx);
    watcall(game::memcpy_addr, u(graf_palette), pal, 0x300, u(graf_palette));
    return u(graf_palette);
}

// graf_target_window 0x415189: target = gnw_window_get_buffer(main window); EAX = that buffer.
uint32_t graf_target_window_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    const uint32_t buf = watcall(game::gnw_window_get_buffer_addr, (uint32_t)graf_main_window, edx, ebx, ecx);
    graf_target = (uint8_t*)buf;
    return buf;
}

// graf_target_background 0x4151ad: target = graf_background; EAX = it.
uint32_t graf_target_background_() {
    graf_target = graf_background;
    return u(graf_background);
}

// graf_load_to_target 0x4151cc: picture -> target, W*H bytes (no size check), then freed (line 0x13d).
// Not loaded: EAX 0. Otherwise mem_free's EAX.
uint32_t graf_load_to_target_(uint32_t name, uint32_t ecx) {
    int32_t w = 0, h = 0;   // written by datafile_read; unused here
    const uint32_t pic = watcall(game::graf_load_picture_addr, name, u(&w), u(&h), ecx);
    if (!pic) return pic;
    const uint32_t tgt = u(graf_target);
    watcall(game::memcpy_addr, tgt, pic, (uint32_t)mul_(graf_screen_w, graf_screen_h), tgt);
    return watcall(game::mem_free_addr, pic, GRAF_FILE_TAG, 0x13d, tgt);
}

// graf_restore_background 0x415ca4: if graf_background: memcpy(target, background, W*H) (EAX = target);
// else EAX untouched.
uint32_t graf_restore_background_(uint32_t eax) {
    if (!graf_background) return eax;
    const uint32_t tgt = u(graf_target);
    return watcall(game::memcpy_addr, tgt, u(graf_background), (uint32_t)mul_(graf_screen_w, graf_screen_h), tgt);
}

// graf_clear_target 0x415ce3: memset(target, 0, W*H); memset's EAX.
uint32_t graf_clear_target_() {
    const uint32_t tgt = u(graf_target);
    return watcall(game::memset_addr, tgt, 0, (uint32_t)mul_(graf_screen_w, graf_screen_h), tgt);
}

// graf_load_background 0x415d15: no graf_background: nothing (EAX untouched). Else zero it (W*H), then the
// picture -> background (W*H) and freed (line 0x2a9). Not loaded: EAX 0; otherwise mem_free's.
uint32_t graf_load_background_(uint32_t name) {
    if (!graf_background) return name;
    const uint32_t n = (uint32_t)mul_(graf_screen_w, graf_screen_h);
    uint32_t bg = u(graf_background);
    watcall(game::memset_addr, bg, 0, n, bg);
    int32_t w = 0, h = 0;   // written by datafile_read; unused here
    bg = u(graf_background);
    const uint32_t pic = watcall(game::graf_load_picture_addr, name, u(&w), u(&h), bg);
    if (!pic) return pic;
    const uint32_t n2 = (uint32_t)mul_(graf_screen_w, graf_screen_h);
    bg = u(graf_background);
    watcall(game::memcpy_addr, bg, pic, n2, bg);
    return watcall(game::mem_free_addr, pic, GRAF_FILE_TAG, 0x2a9, bg);
}

// graf_reset_clip 0x415d9c: clip = {0, 0, W, H}; EAX = H.
uint32_t graf_reset_clip_() {
    graf_clip_x0 = 0;
    graf_clip_y0 = 0;
    graf_clip_x1 = graf_screen_w;
    graf_clip_y1 = graf_screen_h;
    return (uint32_t)graf_clip_y1;
}

// graf_set_clip 0x415dd9: copy the rect (4 dwords), then x1 = max(x1, x0), y1 = max(y1, y0), x0 = max(x0, 0),
// y0 = max(y0, 0), x1 = min(x1, W), y1 = min(y1, H), in that order. EAX = the final y1.
uint32_t graf_set_clip_(const graf_rect* r) {
    const uint32_t* s = (const uint32_t*)r;
    uint32_t* d = (uint32_t*)&graf_clip;
    d[0] = s[0];
    d[1] = s[1];
    d[2] = s[2];
    d[3] = s[3];
    if (graf_clip_x1 < graf_clip_x0) graf_clip_x1 = graf_clip_x0;
    if (graf_clip_y1 < graf_clip_y0) graf_clip_y1 = graf_clip_y0;
    if (graf_clip_x0 < 0) graf_clip_x0 = 0;
    if (graf_clip_y0 < 0) graf_clip_y0 = 0;
    if (graf_clip_x1 > graf_screen_w) graf_clip_x1 = graf_screen_w;
    if (graf_clip_y1 > graf_screen_h) graf_clip_y1 = graf_screen_h;
    return (uint32_t)graf_clip_y1;
}

// graf_load_field_bitmap 0x4165fc: frees the old bitmap (line 0x371, zeroed); field = picture. Null:
// clue(name), fatal 0x69. Then w != W or h != H: clue(0x459229), clue(name), fatal 0x69 (reached after the
// first fatal too, should it return). EAX: h on success, else misc_fatal_exit's.
uint32_t graf_load_field_bitmap_(uint32_t name, uint32_t ecx) {
    if (graf_field_bitmap) {
        watcall(game::mem_free_addr, u(graf_field_bitmap), GRAF_FILE_TAG, 0x371, ecx);
        graf_field_bitmap = 0;
    }
    int32_t w = 0, h = 0;   // (uninitialised in the original: only read unwritten after a fatal that returned)
    graf_field_bitmap = (uint8_t*)watcall(game::graf_load_picture_addr, name, u(&w), u(&h), ecx);
    if (!graf_field_bitmap) {
        watcall(game::clue_addr, name);
        watcall(game::misc_fatal_exit_addr, 0x69);
    }
    if (w == graf_screen_w && h == graf_screen_h) return (uint32_t)h;
    watcall(game::clue_addr, 0x459229);
    watcall(game::clue_addr, name);
    return watcall(game::misc_fatal_exit_addr, 0x69);
}

// graf_get_field_bitmap 0x41669d: graf_field_bitmap.
uint32_t graf_get_field_bitmap_() { return u(graf_field_bitmap); }

// graf_restore_background_rect 0x4166bf: if the field bitmap: gnw_buf_to_buf(field + y*W + x, w, h, W,
// target + y*W + x, W) -- pitch W (graf_screen_w) on both sides, not graf_pitch. Else EAX = x (untouched).
uint32_t graf_restore_background_rect_(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!graf_field_bitmap) return (uint32_t)x;
    const int32_t W = graf_screen_w;
    const uint32_t dst = at_(u(graf_target), x, y, W);
    const uint32_t src = at_(u(graf_field_bitmap), x, y, graf_screen_w);
    return buf_to_buf_(src, w, h, W, dst, graf_screen_w);
}

// graf_save_screen 0x417315: if graf_background: memcpy(background, main window buffer, pitch * target
// height) (EAX = background); else EAX untouched.
uint32_t graf_save_screen_(uint32_t eax, uint32_t edx, uint32_t ecx) {
    if (!graf_background) return eax;
    const uint32_t n = (uint32_t)mul_(graf_pitch, graf_target_height);
    const uint32_t buf = watcall(game::gnw_window_get_buffer_addr, (uint32_t)graf_main_window, edx, n, ecx);
    const uint32_t bg = u(graf_background);
    return watcall(game::memcpy_addr, bg, buf, n, bg);
}

// graf_blit 0x4152d7 (src, x, y, w, h, src_pitch): gnw_buf_to_buf(src, w, h, src_pitch, target + x + y*pitch,
// pitch). No clipping. Its EAX.
uint32_t graf_blit_(uint32_t src, int32_t x, int32_t y, int32_t w, int32_t h, int32_t sp) {
    const int32_t pitch = graf_pitch;
    const uint32_t dst = at_(u(graf_target), x, y, graf_pitch);
    return buf_to_buf_(src, w, h, sp, dst, pitch);
}

// graf_blit_trans 0x41532b: the same through gnw_trans_buf_to_buf (index 0 skipped).
uint32_t graf_blit_trans_(uint32_t src, int32_t x, int32_t y, int32_t w, int32_t h, int32_t sp) {
    const int32_t pitch = graf_pitch;
    const uint32_t dst = at_(u(graf_target), x, y, graf_pitch);
    return trans_buf_to_buf_(src, w, h, sp, dst, pitch);
}

// graf_fill_rect 0x4168b5 (x, y, w, h, colour): gnw_buf_fill(target + x + y*pitch, w, h, pitch, colour).
// No clipping. Its EAX.
uint32_t graf_fill_rect_(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t colour) {
    const uint32_t args[1] = {colour};
    const uint32_t dst = at_(u(graf_target), x, y, graf_pitch);
    return watcall_stack(game::gnw_buf_fill_addr, 1, args, dst, (uint32_t)w, (uint32_t)h, (uint32_t)graf_pitch);
}

// graf_draw_frame 0x41537f (x, y, frameno): the frame at x,y minus its hotspot, clipped to graf_clip, through
// gnw_trans_buf_to_buf straight from the bitmap (source pitch = the frame's full width). No zero-size test
// after the trim. EAX: off the clip, the value last compared (x+w, y+h, x or y); else the blit's.
uint32_t graf_draw_frame_(int32_t x, int32_t y, int32_t frameno) {
    int32_t w = 0, h = 0, hx = 0, hy = 0;   // (uninitialised in the original; ani_frame_info writes them all
                                            // unless the frame number is unknown, which is fatal)
    uint32_t src = frame_info_(frameno, &w, &h, &hx, &hy);
    const int32_t stride = w;
    x = sub_(x, hx);
    y = sub_(y, hy);
    if (add_(x, w) <= graf_clip_x0) return (uint32_t)add_(x, w);
    if (add_(y, h) <= graf_clip_y0) return (uint32_t)add_(y, h);
    if (x >= graf_clip_x1) return (uint32_t)x;
    if (y >= graf_clip_y1) return (uint32_t)y;
    if (x < graf_clip_x0) {
        src += (uint32_t)sub_(graf_clip_x0, x);
        w = sub_(w, sub_(graf_clip_x0, x));
        x = graf_clip_x0;
    }
    if (y < graf_clip_y0) {
        src += (uint32_t)mul_(sub_(graf_clip_y0, y), stride);
        h = sub_(h, sub_(graf_clip_y0, y));
        y = graf_clip_y0;
    }
    if (add_(x, w) > graf_clip_x1) w = sub_(w, sub_(add_(x, w), graf_clip_x1));
    if (add_(y, h) > graf_clip_y1) h = sub_(h, sub_(add_(y, h), graf_clip_y1));
    const int32_t pitch = graf_pitch;
    const uint32_t dst = at_(u(graf_target), x, y, graf_pitch);
    return trans_buf_to_buf_(src, w, h, stride, dst, pitch);
}

// The clip and trim shared by the solid and remap draws. Returns false (with EAX in *eax) when nothing is
// drawn: off the clip, or a trimmed width or height of 0. On true: x, y, w, h trimmed, src at the first
// visible pixel, skip = the bytes to skip at each row's end (left cut + right cut).
bool clip_frame_(int32_t& x, int32_t& y, int32_t& w, int32_t& h, uint32_t& src, int32_t hx, int32_t hy,
                 int32_t& skip, uint32_t* eax) {
    const int32_t stride = w;
    x = sub_(x, hx);
    y = sub_(y, hy);
    if (add_(x, w) <= graf_clip_x0) { *eax = (uint32_t)add_(x, w); return false; }
    if (add_(y, h) <= graf_clip_y0) { *eax = (uint32_t)add_(y, h); return false; }
    if (x >= graf_clip_x1) { *eax = (uint32_t)x; return false; }
    if (y >= graf_clip_y1) { *eax = (uint32_t)y; return false; }
    skip = 0;
    if (x < graf_clip_x0) {
        src += (uint32_t)sub_(graf_clip_x0, x);
        skip = add_(skip, sub_(graf_clip_x0, x));
        w = sub_(w, sub_(graf_clip_x0, x));
        x = graf_clip_x0;
    }
    if (y < graf_clip_y0) {
        src += (uint32_t)mul_(sub_(graf_clip_y0, y), stride);
        h = sub_(h, sub_(graf_clip_y0, y));
        y = graf_clip_y0;
    }
    if (add_(x, w) > graf_clip_x1) {
        skip = add_(skip, sub_(add_(x, w), graf_clip_x1));
        w = sub_(w, sub_(add_(x, w), graf_clip_x1));
    }
    uint32_t e = (uint32_t)add_(y, h);
    if (add_(y, h) > graf_clip_y1) {
        e = (uint32_t)sub_(add_(y, h), graf_clip_y1);
        h = sub_(h, (int32_t)e);
    }
    if (w == 0 || h == 0) { *eax = e; return false; }
    return true;
}

// graf_draw_frame_solid 0x4154cc (x, y, frameno, colour): clipped as graf_draw_frame; then a w*h buffer
// (mem_malloc line 0x1c3) gets colour (low byte) for every non-0 pixel and 0 for the rest, row by row
// (counters run down to -1: a negative w or h would run ~4G times); gnw_trans_buf_to_buf(buf, w, h, w,
// target + x + y*pitch, pitch); mem_free (0x1d0). EAX: clip paths as graf_draw_frame (a zero-size trim:
// y+h-y1 when the bottom was cut, else y+h); else mem_free's.
uint32_t graf_draw_frame_solid_(int32_t x, int32_t y, int32_t frameno, uint32_t colour) {
    int32_t w = 0, h = 0, hx = 0, hy = 0;   // (uninitialised in the original; see graf_draw_frame)
    uint32_t src = frame_info_(frameno, &w, &h, &hx, &hy);
    int32_t skip = 0;
    uint32_t eax = 0;
    if (!clip_frame_(x, y, w, h, src, hx, hy, skip, &eax)) return eax;
    const uint32_t buf = watcall(game::mem_malloc_addr, (uint32_t)mul_(w, h), GRAF_FILE_TAG, 0x1c3, 0);
    uint8_t* d = (uint8_t*)buf;
    const uint8_t* s = (const uint8_t*)src;
    for (int32_t r = h; --r != -1;) {
        for (int32_t c = w; --c != -1;) {
            if (*s != 0) *d = (uint8_t)colour;
            else *d = 0;
            s++;
            d++;
        }
        s += skip;
    }
    const int32_t pitch = graf_pitch;
    const uint32_t dst = at_(u(graf_target), x, y, graf_pitch);
    trans_buf_to_buf_(buf, w, h, w, dst, pitch);
    return watcall(game::mem_free_addr, buf, GRAF_FILE_TAG, 0x1d0, 0);
}

// graf_draw_frame_remap 0x4156c7 (x, y, frameno, table): as _solid, but every non-0 pixel p becomes
// table[p] (so a 0 entry is transparent); lines 0x203 / 0x214.
uint32_t graf_draw_frame_remap_(int32_t x, int32_t y, int32_t frameno, const uint8_t* table) {
    int32_t w = 0, h = 0, hx = 0, hy = 0;   // (uninitialised in the original; see graf_draw_frame)
    uint32_t src = frame_info_(frameno, &w, &h, &hx, &hy);
    int32_t skip = 0;
    uint32_t eax = 0;
    if (!clip_frame_(x, y, w, h, src, hx, hy, skip, &eax)) return eax;
    const uint32_t buf = watcall(game::mem_malloc_addr, (uint32_t)mul_(w, h), GRAF_FILE_TAG, 0x203, 0);
    uint8_t* d = (uint8_t*)buf;
    const uint8_t* s = (const uint8_t*)src;
    for (int32_t r = h; --r != -1;) {
        for (int32_t c = w; --c != -1;) {
            const uint32_t p = *s;
            if (p != 0) *d = table[p];
            else *d = 0;
            s++;
            d++;
        }
        s += skip;
    }
    const int32_t pitch = graf_pitch;
    const uint32_t dst = at_(u(graf_target), x, y, graf_pitch);
    trans_buf_to_buf_(buf, w, h, w, dst, pitch);
    return watcall(game::mem_free_addr, buf, GRAF_FILE_TAG, 0x214, 0);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(target_window) { return graf_target_window_(a.edx, a.ebx, a.ecx); }
ADAPTER(target_background) { (void)a; return graf_target_background_(); }
ADAPTER(load_picture) { return graf_load_picture_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(load_picture_raw) { return graf_load_picture_raw_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(load_to_target) { return graf_load_to_target_(a.eax, a.ecx); }
ADAPTER(load_background) { return graf_load_background_(a.eax); }
ADAPTER(load_field_bitmap) { return graf_load_field_bitmap_(a.eax, a.ecx); }
ADAPTER(get_field_bitmap) { (void)a; return graf_get_field_bitmap_(); }
ADAPTER(clear_target) { (void)a; return graf_clear_target_(); }
ADAPTER(restore_background) { return graf_restore_background_(a.eax); }
ADAPTER(restore_background_rect) {
    return graf_restore_background_rect_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx);
}
ADAPTER(save_screen) { return graf_save_screen_(a.eax, a.edx, a.ecx); }
ADAPTER(blit) {
    return graf_blit_(a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0], (int32_t)a.stack[1]);
}
ADAPTER(blit_trans) {
    return graf_blit_trans_(a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0],
                            (int32_t)a.stack[1]);
}
ADAPTER(fill_rect) {
    return graf_fill_rect_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, a.stack[0]);
}
ADAPTER(draw_frame) { return graf_draw_frame_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx); }
ADAPTER(draw_frame_solid) { return graf_draw_frame_solid_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx); }
ADAPTER(draw_frame_remap) {
    return graf_draw_frame_remap_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (const uint8_t*)a.ecx);
}
ADAPTER(reset_clip) { (void)a; return graf_reset_clip_(); }
ADAPTER(set_clip) { return graf_set_clip_((const graf_rect*)a.eax); }
ADAPTER(get_loaded_palette) { return graf_get_loaded_palette_(a.eax, a.edx, a.ecx); }
ADAPTER(stub_4175c6) { return a.eax; }   // empty: EAX untouched

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
// rows at a pitch: from p, h rows of w bytes
static PortRegion span_(uint32_t p, int32_t w, int32_t h, int32_t pitch) {
    if (w <= 0 || h <= 0) return {(void*)p, 0};
    return {(void*)p, (uint32_t)((h - 1) * pitch + w)};
}
static PortRegion target_wh_() {
    const int32_t n = graf_screen_w * graf_screen_h;
    return {(void*)graf_target, n > 0 ? (uint32_t)n : 0};
}
static int fp_target(const WatcomArgs&, PortRegion* r, int max) {          // the target, W*H
    if (max < 1) return 0;
    r[0] = target_wh_();
    return 1;
}
static int fp_target_heap(const WatcomArgs& a, PortRegion* r, int max) {   // the target, the heap
    const int n = fp_target(a, r, max);
    return n + heap_footprint(a, r + n, max - n);
}
static int fp_background_heap(const WatcomArgs& a, PortRegion* r, int max) {   // the background W*H, the heap
    if (max < 1) return 0;
    const int32_t n = graf_screen_w * graf_screen_h;
    r[0] = {(void*)graf_background, n > 0 ? (uint32_t)n : 0};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_picture(const WatcomArgs& a, PortRegion* r, int max) {     // &w, &h, the heap
    if (max < 2) return 0;
    r[0] = {(void*)a.edx, 4};
    r[1] = {(void*)a.ebx, 4};
    return 2 + heap_footprint(a, r + 2, max - 2);
}
static int fp_restore_rect(const WatcomArgs& a, PortRegion* r, int max) {   // the rect in the target, pitch W
    if (max < 1) return 0;
    const int32_t W = graf_screen_w;
    const uint32_t p = (uint32_t)graf_target + a.eax + a.edx * (uint32_t)W;
    r[0] = span_(p, (int32_t)a.ebx, (int32_t)a.ecx, W);
    return 1;
}
static int fp_save_screen(const WatcomArgs&, PortRegion* r, int max) {     // the background, pitch * rows
    if (max < 1) return 0;
    const int32_t n = graf_pitch * graf_target_height;
    r[0] = {(void*)graf_background, n > 0 ? (uint32_t)n : 0};
    return 1;
}
static int fp_blit(const WatcomArgs& a, PortRegion* r, int max) {          // (src, x, y, w, h, sp)
    if (max < 1) return 0;
    const uint32_t p = (uint32_t)graf_target + a.edx + a.ebx * (uint32_t)graf_pitch;
    r[0] = span_(p, (int32_t)a.ecx, (int32_t)a.stack[0], graf_pitch);
    return 1;
}
static int fp_fill(const WatcomArgs& a, PortRegion* r, int max) {          // (x, y, w, h, colour)
    if (max < 1) return 0;
    const uint32_t p = (uint32_t)graf_target + a.eax + a.edx * (uint32_t)graf_pitch;
    r[0] = span_(p, (int32_t)a.ebx, (int32_t)a.ecx, graf_pitch);
    return 1;
}
static int fp_clip(const WatcomArgs&, PortRegion* r, int max) {            // the target's rows down to clip y1
    if (max < 1) return 0;
    const int32_t n = graf_pitch * graf_clip_y1;
    r[0] = {(void*)graf_target, n > 0 ? (uint32_t)n : 0};
    return 1;
}
static int fp_clip_heap(const WatcomArgs& a, PortRegion* r, int max) {     // the same, the heap (temp buffer)
    const int n = fp_clip(a, r, max);
    return n + heap_footprint(a, r + n, max - n);
}

PORT_FN(graf_target_window, target_window_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_target_background, target_background_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_load_picture, load_picture_in, 0, fp_picture, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(graf_load_picture_raw, load_picture_raw_in, 0, fp_picture, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(graf_load_to_target, load_to_target_in, 0, fp_target_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_load_background, load_background_in, 0, fp_background_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_load_field_bitmap, load_field_bitmap_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_get_field_bitmap, get_field_bitmap_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_clear_target, clear_target_in, 0, fp_target, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_restore_background, restore_background_in, 0, fp_target, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_restore_background_rect, restore_background_rect_in, 0, fp_restore_rect, PORT_VOID, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_save_screen, save_screen_in, 0, fp_save_screen, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_blit, blit_in, 8, fp_blit, PORT_VOID, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_blit_trans, blit_trans_in, 8, fp_blit, PORT_VOID, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_fill_rect, fill_rect_in, 4, fp_fill, PORT_VOID, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_draw_frame, draw_frame_in, 0, fp_clip, PORT_VOID, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(graf_draw_frame_solid, draw_frame_solid_in, 0, fp_clip_heap, PORT_VOID, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_draw_frame_remap, draw_frame_remap_in, 0, fp_clip_heap, PORT_VOID, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_reset_clip, reset_clip_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_set_clip, set_clip_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_get_loaded_palette, get_loaded_palette_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_stub_4175c6, stub_4175c6_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
