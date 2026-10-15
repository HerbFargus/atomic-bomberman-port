// bmport -- rewrites from ani.c, the .ANI sprite loader: every frame and sequence of the game's sprites, read
// once at start-up from the files master.ali lists.
//
// An .ANI file is "CHFILE" then a flat run of chunk headers (4-byte tag, 32-bit size, 16-bit leaf flag); a
// leaf's contents follow its header, a non-leaf's children follow it. ani_open_file reads every header into
// the chunk table of the open-file state (0x461ac4) with the file offset of its contents; then every top-level
// FRAM (its CIMG: the picture, RLE or raw RGB555, converted to the palette through the inverse table at
// 0x495390, key colour to 0, key-coloured borders cropped) and every top-level SEQ (its STAT records: three
// values and the FRAM list of frame numbers and offsets) is loaded.
//
//   0x461ac4 the open file (AniFile, 0x90 bytes)
//   0x461b54/0x461b58/0x461b5c the sequences: capacity, count, AniSeq[] (sorted by name once all are loaded)
//   0x461b60/0x461b68/0x461b6c the frames: capacity, count, AniFrame[]
//   0x461b64 bytes saved by cropping, 0x461b70 frame bytes allocated (both only logged)
//   0x464824 opt_smallmemory: some corner/xplode files are skipped
//
// ani_frame_info was the first rewrite through the generated machinery (watcom.h, game_api.h): four
// register arguments and one on the stack, and an error path that calls back into original code.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"

// The loaded frames: 12-byte records, 0x461b6c -> AniFrame[ani_frame_count (0x461b68)].
#pragma pack(push, 1)
struct AniFrame {
    int16_t ecx_out;           // +0  handed back through ECX (the hotspot x)
    int16_t stack_out;         // +2  through the stack argument (the hotspot y)
    int16_t edx_out;           // +4  through EDX (the width)
    int16_t ebx_out;           // +6  through EBX (the height)
    void* bitmap;              // +8
};
#pragma pack(pop)
#define ani_frame_count G(int, 0x461b68)
#define ani_frames      G(AniFrame*, 0x461b6c)

typedef int(__cdecl* sprintf_t)(char*, const char*, ...);

// ani_frame_info (0x41c5e0): a frame's four 16-bit values (size and hotspot; each written through its
// pointer when that isn't null) and its bitmap. An unknown frame, or one without a bitmap, is fatal:
// the message goes to the debug log (clue) and the game exits (misc_fatal_exit 0x69).
static uint32_t ani_frame_info(int frameno, int* edx_out, int* ebx_out, int* ecx_out, int* stack_out) {
    char msg[100];
    if (frameno < 0 || frameno >= ani_frame_count) {
        ((sprintf_t)game::sprintf_addr)(msg, (const char*)0x459e50, frameno);   // "undefined frameno: %u"
        game::clue((uint32_t)msg);
        game::misc_fatal_exit(0x69);
        return 0;
    }
    const AniFrame& f = ani_frames[frameno];
    if (edx_out) *edx_out = f.edx_out;
    if (ebx_out) *ebx_out = f.ebx_out;
    if (ecx_out) *ecx_out = f.ecx_out;
    if (stack_out) *stack_out = f.stack_out;
    if (!f.bitmap) {
        ((sprintf_t)game::sprintf_addr)(msg, (const char*)0x459e2e, frameno);   // "undefined .bitmap for frameno: %u"
        game::clue((uint32_t)msg);
        game::misc_fatal_exit(0x69);
    }
    return (uint32_t)ani_frames[frameno].bitmap;
}

static uint32_t __cdecl ani_frame_info_in(const WatcomArgs& a) {
    return ani_frame_info((int)a.eax, (int*)a.edx, (int*)a.ebx, (int*)a.ecx, (int*)a.stack[0]);
}
// what it writes outside the static data: its four out-pointers
static int ani_frame_info_fp(const WatcomArgs& a, PortRegion* r, int max) {
    void* p[4] = {(void*)a.edx, (void*)a.ebx, (void*)a.ecx, (void*)a.stack[0]};
    int n = 0;
    for (void* q : p) if (q && n < max) r[n++] = {q, 4};
    return n;
}
PORT_FN(ani_frame_info, ani_frame_info_in, 4, ani_frame_info_fp, 0,
        0x56, 0x57, 0x55, 0x89, 0xe5, 0x81, 0xec, 0xdc, 0, 0, 0)   // push esi; push edi; push ebp; mov ebp,esp; sub esp,0xdc

// ---- the rest of ani.c ---------------------------------------------------------------------------------------
#pragma pack(push, 1)
// A chunk header as ani_open_file keeps it (20 bytes, the table at AniFile.chunks)
struct AniChunk {
    char tag[4];               // +0   "FRAM", "CIMG", "SEQ ", "STAT", ...
    uint32_t size;             // +4   the contents' size
    uint16_t leaf;             // +8   1: contents follow (skipped when reading the headers); 0: children follow
    uint16_t pad;              // +a   (the stack's leftovers in the original)
    int32_t offset;            // +c   the file offset of the contents
    uint32_t spare;            // +10  (the stack's leftovers in the original)
};
// The open file (0x461ac4)
struct AniFile {
    char name[0x68];           // +0   the path it was opened by
    int32_t cap;               // +68  the chunk table's capacity
    int32_t count;             // +6c  its chunks
    AniChunk* chunks;          // +70
    uint32_t fp;               // +74  the FILE* (C library stream)
    int32_t first_frame;       // +78  the frame count when it was opened: its frame numbers start here
    uint8_t unused[0x14];      // +7c
};
// A frame of a state: the frame number (global) and its offset
struct AniStateFrame {
    int32_t frame;             // +0
    int32_t x;                 // +4
    int32_t y;                 // +8
};
// A state of a sequence: the STAT record's three values and the FRAM list
struct AniState {
    int32_t v0, v1, v2;        // +0, +4, +8
    int32_t nframes;           // +c
    AniStateFrame* frames;     // +10
};
// A sequence (0x461b5c, 0x3c bytes each)
struct AniSeq {
    char name[0x2a];           // +0   lowercased
    uint16_t pad;              // +2a  (never written)
    int32_t info0;             // +2c  the two words after the name in the SEQ chunk
    int32_t info1;             // +30
    int32_t nstates;           // +34
    AniState* states;          // +38
};
#pragma pack(pop)
static_assert(sizeof(AniFrame) == 0xc, "AniFrame");
static_assert(sizeof(AniChunk) == 0x14, "AniChunk");
static_assert(sizeof(AniFile) == 0x90, "AniFile");
static_assert(sizeof(AniStateFrame) == 0xc, "AniStateFrame");
static_assert(sizeof(AniState) == 0x14, "AniState");
static_assert(sizeof(AniSeq) == 0x3c, "AniSeq");

#define ani_seq_cap      G(int32_t, 0x461b54)
#define ani_seq_count    G(int32_t, 0x461b58)
#define ani_seqs         G(AniSeq*, 0x461b5c)
#define ani_frame_cap    G(int32_t, 0x461b60)
#define ani_crop_saved   G(int32_t, 0x461b64)
#define ani_frame_bytes  G(int32_t, 0x461b70)
#define opt_smallmemory  G(int32_t, 0x464824)

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
const uint32_t k_ani_c = 0x459e24;          // "ani.c" (the allocator's file tag)
const uint32_t k_fram = 0x459e66;           // "FRAM"
const uint32_t k_seq = 0x459f3e;            // "SEQ "
const uint32_t k_cur_file = 0x461ac4;
const uint32_t k_eof = 0x10;                // FILE._flag's end-of-file bit (FILE +0xc)

void clue_(uint32_t s) { watcall(game::clue_addr, s); }
void iclue_(uint32_t v) { watcall(game::iclue_addr, v); }
void fatal_(uint32_t code) { watcall(game::misc_fatal_exit_addr, code); }
uint32_t memcmp_(const void* a, uint32_t b, uint32_t n) { return watcall(game::memcmp_addr, u(a), b, n); }
void fread_(void* buf, uint32_t size, uint32_t n, uint32_t fp) { watcall(game::fread_addr, u(buf), size, n, fp); }
void fseek_(uint32_t fp, int32_t off, uint32_t whence) { watcall(game::fseek_addr, fp, (uint32_t)off, whence); }
bool at_eof(uint32_t fp) { return (*(uint8_t*)(fp + 0xc) & k_eof) != 0; }
uint32_t sprintf1(char* buf, uint32_t fmt, uint32_t a) {
    const uint32_t args[3] = {u(buf), fmt, a};
    return cdecl_call(game::sprintf_addr, 3, args);
}
uint32_t sprintf2(char* buf, uint32_t fmt, uint32_t a, uint32_t b) {
    const uint32_t args[4] = {u(buf), fmt, a, b};
    return cdecl_call(game::sprintf_addr, 4, args);
}
void debug_print0(uint32_t fmt) { cdecl_call(game::gnw_debug_print_addr, 1, &fmt); }
void debug_print1(uint32_t fmt, uint32_t a) {
    const uint32_t args[2] = {fmt, a};
    cdecl_call(game::gnw_debug_print_addr, 2, args);
}

// The run-length decoding of 16-bit pixels (enctype 0x11): a control byte 0xff ends; 0x80|n repeats the next
// pixel n+1 times; n copies n+1 pixels. It stops when the source count (control bytes and pixels' bytes) or
// the destination count runs out; a run stops only after a pixel takes the destination count below 0, so up
// to (dstlen & ~1) + 2 bytes are written. (EAX at the return is left over: callers ignore it.)
void ani_rle_decode16_(const uint8_t* src, int32_t srclen, uint8_t* dst, int32_t dstlen) {
    for (;;) {
        int32_t c = *src++;
        if (c == 0xff) return;
        srclen--;
        if (c & 0x80) {
            c &= 0x7f;
            for (int32_t i = 0; i <= c; i++) {
                *dst++ = src[0];
                *dst++ = src[1];
                dstlen -= 2;
                if (dstlen < 0) break;
            }
            src += 2;
            srclen -= 2;
        } else {
            for (int32_t i = 0; i <= c; i++) {
                *dst++ = *src++;
                *dst++ = *src++;
                srclen -= 2;
                dstlen -= 2;
                if (dstlen < 0) break;
            }
        }
        if (srclen <= 0) return;
        if (dstlen <= 0) return;
    }
}

// The next frame record, the array grown by 100 when full (not checked: out of memory crashes)
uint32_t ani_frame_alloc_() {
    if (ani_frame_count >= ani_frame_cap) {
        ani_frame_cap += 100;
        if (ani_frames)
            ani_frames = (AniFrame*)watcall(game::mem_realloc_addr, u(ani_frames), (uint32_t)(ani_frame_cap * 0xc), k_ani_c, 0x41);
        else
            ani_frames = (AniFrame*)watcall(game::mem_malloc_addr, (uint32_t)(ani_frame_cap * 0xc), k_ani_c, 0x43);
    }
    const int32_t n = ani_frame_count++;
    return u(ani_frames + n);
}

// A frame's w*h bitmap (not zeroed), counted in the frame bytes; the result is w*h
int32_t ani_frame_alloc_bitmap_(AniFrame* f) {
    f->bitmap = (void*)watcall(game::mem_malloc_addr, (uint32_t)((int32_t)f->ebx_out * (int32_t)f->edx_out), k_ani_c, 0x4b);
    const int32_t n = (int32_t)f->ebx_out * (int32_t)f->edx_out;
    ani_frame_bytes += n;
    return n;
}

// The `key`-coloured columns on the left and right and rows on the top and bottom cut off: the pixels moved up
// in place, the size made smaller and the hotspot moved by the left and top cuts. With `shrink`, the bitmap is
// reallocated to the new size (an empty result: "NF!" to the debug output and 1 byte) and the saving counted.
// A frame entirely of the key colour is cut on every side (each scan covers the whole frame), so its new
// size is negative (-w x -h): nothing is copied, its bitmap stays w*h bytes and the saving counted is 0.
// The key is compared with the pixel as 32 bits (a key above 0xff matches nothing). The result is the top cut.
int32_t ani_frame_crop_(AniFrame* f, uint32_t key, int32_t shrink) {
    int32_t left = 0, top = 0, right = 0, bottom = 0, x, y;
    const uint8_t* p;
    for (x = 0; x < f->edx_out; x++) {
        p = (const uint8_t*)f->bitmap + x;
        for (y = 0; y < f->ebx_out; y++) {
            if (*p != key) goto top_rows;
            p += f->edx_out;
        }
        left++;
    }
top_rows:
    p = (const uint8_t*)f->bitmap;
    for (y = 0; y < f->ebx_out; y++) {
        for (x = 0; x < f->edx_out; x++) {
            if (*p != key) goto right_columns;
            p++;
        }
        top++;
    }
right_columns:
    for (x = 0; x < f->edx_out; x++) {
        p = (const uint8_t*)f->bitmap + (f->edx_out - 1) - x;
        for (y = 0; y < f->ebx_out; y++) {
            if (*p != key) goto bottom_rows;
            p += f->edx_out;
        }
        right++;
    }
bottom_rows:
    p = (const uint8_t*)f->bitmap + f->edx_out * f->ebx_out - 1;
    for (y = 0; y < f->ebx_out; y++) {
        for (x = 0; x < f->edx_out; x++) {
            if (*p != key) goto cropped;
            p--;
        }
        bottom++;
    }
cropped:
    const int32_t nw = f->edx_out - (left + right);
    const int32_t nh = f->ebx_out - (top + bottom);
    const uint8_t* src = (const uint8_t*)f->bitmap + left + top * f->edx_out;
    uint8_t* dst = (uint8_t*)f->bitmap;
    const int32_t skip = f->edx_out - nw;
    for (y = 0; y < nh; y++) {
        for (x = 0; x < nw; x++) *dst++ = *src++;
        src += skip;
    }
    if (shrink) {
        ani_crop_saved += f->edx_out * f->ebx_out - nw * nh;
        int32_t size = nw * nh;
        if (size == 0) {
            debug_print0(0x459e2a);                                      // "NF!"
            size = 1;
        }
        f->bitmap = (void*)watcall(game::mem_realloc_addr, u(f->bitmap), (uint32_t)size, k_ani_c, 0xac);
    }
    f->edx_out = (int16_t)nw;
    f->ebx_out = (int16_t)nh;
    f->ecx_out = (int16_t)(f->ecx_out - left);
    f->stack_out = (int16_t)(f->stack_out - top);
    return top;
}

// The next chunk header slot of the open file, the table grown by 100 when full (first: zeroed)
uint32_t ani_chunk_alloc_(AniFile* s) {
    if (s->count >= s->cap) {
        s->cap += 100;
        if (s->chunks)
            s->chunks = (AniChunk*)watcall(game::mem_realloc_addr, u(s->chunks), (uint32_t)(s->cap * 0x14), k_ani_c, 0x108);
        else
            s->chunks = (AniChunk*)watcall(game::mem_calloc_addr, (uint32_t)(s->cap * 0x14), 1, k_ani_c, 0x10a);
    }
    const int32_t n = s->count++;
    return u(s->chunks + n);
}

// The next sequence record, the array grown by 100 when full (first: zeroed; grown: the new part not)
uint32_t ani_seq_alloc_() {
    if (ani_seq_count >= ani_seq_cap) {
        ani_seq_cap += 100;
        if (ani_seqs)
            ani_seqs = (AniSeq*)watcall(game::mem_realloc_addr, u(ani_seqs), (uint32_t)(ani_seq_cap * 0x3c), k_ani_c, 0x117);
        else
            ani_seqs = (AniSeq*)watcall(game::mem_calloc_addr, (uint32_t)(ani_seq_cap * 0x3c), 1, k_ani_c, 0x119);
    }
    const int32_t n = ani_seq_count++;
    return u(ani_seqs + n);
}

// The FRAM chunk number `idx`: the CIMG among the chunks after it (another FRAM first, or the table's end:
// fatal; the FRAM test is made on the chunk before the end test, so the slot past the table's end is read).
// The CIMG header: bits-per-unit (low 3 bits; 4 = 16-bit), flags (4: colour key), the data reference (0 is
// fatal), a second reference (unused), width, height, hotspot x and y, the key colour. At the data: the
// encoding (0 raw: both sizes must agree; 0x11 RLE; anything else fatal), a byte, the data header's size
// (its rest skipped), the source and decoded sizes, then the source. The 16-bit pixels go through the
// RGB555 inverse table (0x495390, indexed by all 16 bits), the key colour to 0; the frame is cropped (key 0,
// shrunk) unless it is exactly 40x36. Every fatal path carries on as the code after it does.
// (EAX at the return is mem_free's.)
uint32_t ani_load_frame_(AniFile* s, int32_t idx) {
    char msg[0x64];
    AniChunk* c = s->chunks + idx;
    do {
        c++;
        idx++;
        if (memcmp_(c, k_fram, 4) == 0) {
            clue_(0x459e6b);                                             // "'FRAM' record found without CIMG inside."
            iclue_((uint32_t)ani_frame_count);
            fatal_(0x69);
        }
        if (idx >= s->count) {
            clue_(0x459e95);                                             // "'FRAM' record ran past end ..."
            iclue_((uint32_t)ani_frame_count);
            fatal_(0x69);
        }
    } while (memcmp_(c, 0x459ec7, 4) != 0);                              // "CIMG"
    // (a short read leaves the original's stack as it was: these start at 0)
    uint32_t bpu = 0, flags = 0, dataref = 0, dataref2 = 0, w = 0, h = 0, hx = 0, hy = 0, key = 0;
    fseek_(s->fp, c->offset, 0);
    fread_(&bpu, 2, 1, s->fp);
    fread_(&flags, 2, 1, s->fp);
    fread_(&dataref, 4, 1, s->fp);
    fread_(&dataref2, 4, 1, s->fp);
    fread_(&w, 2, 1, s->fp);
    fread_(&h, 2, 1, s->fp);
    fread_(&hx, 2, 1, s->fp);
    fread_(&hy, 2, 1, s->fp);
    fread_(&key, 4, 1, s->fp);
    if (dataref != 0) {
        dataref -= 0x18;
    } else {
        clue_(0x459ecc);                                                 // "dataref was null!"
        fatal_(0x69);
    }
    if (dataref2 != 0) dataref2 -= 0x18;                                 // (never used)
    fseek_(s->fp, (int32_t)dataref, 1);
    uint8_t enctype = 0, unknown = 0;
    uint32_t hdrsize = 0, srclen = 0, dstlen = 0;
    fread_(&enctype, 1, 1, s->fp);
    fread_(&unknown, 1, 1, s->fp);
    fread_(&hdrsize, 2, 1, s->fp);
    fread_(&srclen, 4, 1, s->fp);
    fread_(&dstlen, 4, 1, s->fp);
    hdrsize -= 0xc;
    for (int32_t i = 0; (int32_t)(hdrsize & 0xffff) > i; i++) watcall(game::fgetc_addr, s->fp);
    const uint32_t src = watcall(game::mem_malloc_addr, srclen, k_ani_c, 0x16e);
    const uint32_t dst = watcall(game::mem_malloc_addr, dstlen, k_ani_c, 0x16f);
    fread_((void*)src, srclen, 1, s->fp);
    if (enctype == 0) {
        if (srclen != dstlen) {
            clue_(0x459ede);                                             // "enctype 0x00: buffers unequal size"
            fatal_(0x69);
        }
        watcall(game::memcpy_addr, dst, src, srclen);
    } else if (enctype == 0x11) {
        watcall(game::ani_rle_decode16_addr, src, srclen, dst, dstlen);
    } else {
        sprintf1(msg, 0x459f01, enctype);                                // "unsupported enctype: 0x%02x"
        clue_(u(msg));
        fatal_(0x69);
    }
    AniFrame* f = (AniFrame*)watcall(game::ani_frame_alloc_addr);
    f->edx_out = (int16_t)w;
    f->ebx_out = (int16_t)h;
    f->ecx_out = (int16_t)hx;
    f->stack_out = (int16_t)hy;
    watcall(game::ani_frame_alloc_bitmap_addr, u(f));
    if ((uint16_t)(bpu & 7) == 4) {
        const uint16_t* p = (const uint16_t*)dst;
        uint8_t* o = (uint8_t*)f->bitmap;
        for (int32_t y = 0; (int32_t)(int16_t)h > y; y++) {
            for (int32_t x = 0; (int32_t)(int16_t)w > x; x++) {
                *o = G(uint8_t, 0x495390 + (uint32_t)*p);
                if (((uint16_t)flags & 4) && (uint32_t)*p == key) *o = 0;
                p++;
                o++;
            }
        }
    } else {
        clue_(0x459f1d);                                                 // "unsupported bits per unit count:"
        iclue_((bpu & 7) & 0xffff);
        iclue_((uint32_t)ani_frame_count);
        fatal_(0x69);
    }
    if (f->edx_out != 0x28 || f->ebx_out != 0x24) watcall(game::ani_frame_crop_addr, u(f), 0, 1);
    watcall(game::mem_free_addr, src, k_ani_c, 0x1bd);
    return watcall(game::mem_free_addr, dst, k_ani_c, 0x1be);
}

// The SEQ chunk number `idx`: its contents (the chunk after it) are the 42-byte name (lowercased), two words,
// 32 bytes skipped, the state count and a word. Each state: the next STAT among the chunks (a SEQ first, or
// the table's end: fatal), the chunk after it holds three words; the chunk after that must be a FRAM (if not:
// fatal, and the state gets no frames) holding the frame count and per frame five words: the frame number
// (local to the file: it must be 0..frames loaded since it was opened -1, else fatal, and kept anyway),
// x, y and two unused. The result is the state count.
int32_t ani_load_sequence_(AniFile* s, int32_t idx) {
    char msg[0x64], msg2[0x64];
    char name[0x2c] = {};                                                // (the original's last 2 bytes: stack leftovers)
    uint8_t skipped[0x20];
    // (a short read leaves the original's stack as it was: these start at 0)
    uint32_t info0 = 0, info1 = 0, nstates = 0, unused = 0;
    uint32_t v0 = 0, v1 = 0, v2 = 0, nframes = 0, fno = 0, fx = 0, fy = 0, f3 = 0, f4 = 0;
    AniChunk* c = s->chunks + idx;
    c++;
    idx++;
    fseek_(s->fp, c->offset, 0);
    fread_(name, 0x2a, 1, s->fp);
    fread_(&info0, 2, 1, s->fp);
    fread_(&info1, 2, 1, s->fp);
    fread_(skipped, 2, 0x10, s->fp);
    fread_(&nstates, 2, 1, s->fp);
    fread_(&unused, 2, 1, s->fp);
    watcall(game::misc_strlwr_addr, u(name));
    AniSeq* q = (AniSeq*)watcall(game::ani_seq_alloc_addr);
    watcall(game::memcpy_addr, u(q), u(name), 0x2a);
    q->info0 = (int16_t)info0;
    q->info1 = (int16_t)info1;
    q->nstates = (int16_t)nstates;
    q->states = (AniState*)watcall(game::mem_calloc_addr, (uint32_t)(q->nstates * 0x14), 1, k_ani_c, 0x1f2);
    AniState* st = q->states;
    for (int32_t i = 0; (int32_t)(int16_t)nstates > i; i++, st++) {
        do {
            c++;
            idx++;
            if (memcmp_(c, k_seq, 4) == 0) {
                clue_(0x459f43);                                         // "'SEQ ' record found; insufficient STAT records!"
                fatal_(0x69);
            }
            if (idx >= s->count) {
                debug_print1(0x459f74, (uint32_t)i);                     // "statecnt = %u\n"
                clue_(0x459f83);                                         // "'SEQ ' record ran past end ..."
                fatal_(0x69);
            }
        } while (memcmp_(c, 0x459fc4, 4) != 0);                          // "STAT"
        c++;
        idx++;
        fseek_(s->fp, c->offset, 0);
        fread_(&v0, 2, 1, s->fp);
        fread_(&v1, 2, 1, s->fp);
        fread_(&v2, 2, 1, s->fp);
        st->v0 = (int16_t)v0;
        st->v1 = (int16_t)v1;
        st->v2 = (int16_t)v2;
        c++;
        idx++;
        if (memcmp_(c, k_fram, 4) == 0) {
            fseek_(s->fp, c->offset, 0);
            fread_(&nframes, 2, 1, s->fp);
            st->nframes = (int16_t)nframes;
            st->frames = (AniStateFrame*)watcall(game::mem_calloc_addr, (uint32_t)((int32_t)(int16_t)nframes * 0xc), 1, k_ani_c, 0x21c);
            AniStateFrame* fr = st->frames;
            for (int32_t j = 0; (int32_t)(int16_t)nframes > j; j++, fr++) {
                fread_(&fno, 2, 1, s->fp);
                fread_(&fx, 2, 1, s->fp);
                fread_(&fy, 2, 1, s->fp);
                fread_(&f3, 2, 1, s->fp);
                fread_(&f4, 2, 1, s->fp);
                if ((int16_t)fno < 0 || (int32_t)(int16_t)fno >= ani_frame_count - s->first_frame) {
                    sprintf1(msg, 0x459fc9, u(s));                       // "corrupt ani file: '%s'" (the file's name)
                    clue_(u(msg));
                    sprintf2(msg, 0x459fe0, (uint32_t)(int32_t)(int16_t)fno, (uint32_t)(i + 1));   // "invalid frameno = %d, statecnt = %u"
                    clue_(u(msg));
                    fatal_(0x69);
                }
                fr->frame = (int32_t)(int16_t)fno + s->first_frame;
                fr->x = (int16_t)fx;
                fr->y = (int16_t)fy;
            }
        } else {
            sprintf1(msg2, 0x45a004, u(name));                           // "in sequence '%s',"
            clue_(u(msg2));
            sprintf1(msg2, 0x45a016, (uint32_t)i);                       // "STAT record %u missing a FRAM!"
            clue_(u(msg2));
            fatal_(0x69);
            st->nframes = 0;
            st->frames = 0;
        }
    }
    return (int16_t)nstates;
}

// Opens `name` (C library fopen "rb"; failing is fatal, exit 0x1e) as the open file (0x461ac4, cleared first;
// its first frame the frames loaded so far), checks "CHFILE" (fatal if not) and reads every chunk header
// up to the end of the file into its table, each with the offset after it; a leaf's contents are skipped
// byte by byte. Then rewinds. The result is the open file.
uint32_t ani_open_file_(uint32_t name) {
    AniFile* const s = (AniFile*)k_cur_file;
    watcall(game::memset_addr, u(s), 0, 0x90);
    watcall(game::strcpy_addr, u(s), name);
    s->first_frame = ani_frame_count;
    s->fp = watcall(game::fopen_addr, name, 0x45a035);                  // "rb"
    if (s->fp == 0) {
        clue_(name);
        fatal_(0x1e);
    }
    uint8_t magic[8];
    fread_(magic, 6, 1, s->fp);
    if (memcmp_(magic, 0x45a038, 6) != 0) {                             // "CHFILE"
        clue_(0x45a03f);                                                 // "CHFILE not found!"
        clue_(name);
        fatal_(0x69);
    }
    // The header as read, laid out as a table entry. Its bytes +0xa..+0xb (the top of the 16-bit read's
    // dword) and +0x10..+0x13 are never written in the original: stack leftovers there, 0 here.
    AniChunk h = {};
    char tag[8];                                                         // the tag as a string (unused)
    do {
        fread_(h.tag, 4, 1, s->fp);
        fread_(&h.size, 4, 1, s->fp);
        fread_(&h.leaf, 2, 1, s->fp);
        h.offset = (int32_t)watcall(game::ftell_addr, s->fp);
        if (!at_eof(s->fp)) {
            AniChunk* c = (AniChunk*)watcall(game::ani_chunk_alloc_addr, u(s));
            watcall(game::memcpy_addr, u(c), u(&h), 0x14);
            if (c->leaf == 1)
                for (uint32_t j = 0; j < c->size; j++) watcall(game::fgetc_addr, s->fp);
            watcall(game::memcpy_addr, u(tag), u(&h), 4);
            tag[4] = 0;
        }
    } while (!at_eof(s->fp));
    watcall(game::rewind_addr, s->fp);
    return u(s);
}

// Closes the file, frees its table and clears the state (the result: memset's, the state)
uint32_t ani_close_file_(AniFile* s) {
    if (s->fp) watcall(game::fclose_addr, s->fp);
    if (s->chunks) {
        watcall(game::mem_free_addr, u(s->chunks), k_ani_c, 0x294);
        s->chunks = 0;
    }
    return watcall(game::memset_addr, u(s), 0, 0x90);
}

// One .ANI file (".ani" added when the name has no dot; through the data path): every top-level FRAM, then
// every top-level SEQ. (The result: ani_close_file's.)
uint32_t ani_load_file_(uint32_t name) {
    char buf[0x64];
    watcall(game::strcpy_addr, u(buf), name);
    if (!watcall(game::strchr_addr, u(buf), '.')) watcall(game::strcat_addr, u(buf), 0x45a051);   // ".ani"
    AniFile* s = (AniFile*)watcall(game::ani_open_file_addr, watcall(game::misc_data_path_addr, u(buf)));
    int32_t i;
    AniChunk* c;
    for (i = 0, c = s->chunks; i < s->count; i++, c++)
        if (memcmp_(c, k_fram, 4) == 0 && c->leaf == 0) watcall(game::ani_load_frame_addr, u(s), (uint32_t)i);
    for (i = 0, c = s->chunks; i < s->count; i++, c++)
        if (memcmp_(c, k_seq, 4) == 0 && c->leaf == 0) watcall(game::ani_load_sequence_addr, u(s), (uint32_t)i);
    return watcall(game::ani_close_file_addr, u(s));
}

// Frees every sequence's states' frame lists and states, the sequences, every frame bitmap and the frames
// (the exit handler). The counts and capacities are left as they are.
void ani_free_all_() {
    if (ani_seqs) {
        for (int32_t i = 0; i < ani_seq_count; i++) {
            if (ani_seqs[i].states) {
                for (int32_t j = 0; j < ani_seqs[i].nstates; j++) {
                    if (ani_seqs[i].states[j].frames) {
                        watcall(game::mem_free_addr, u(ani_seqs[i].states[j].frames), k_ani_c, 0x2cf);
                        ani_seqs[i].states[j].frames = 0;
                    }
                }
                watcall(game::mem_free_addr, u(ani_seqs[i].states), k_ani_c, 0x2d3);   // (the pointer is kept)
            }
        }
        watcall(game::mem_free_addr, u(ani_seqs), k_ani_c, 0x2d6);
        ani_seqs = 0;
    }
    if (ani_frames) {
        for (int32_t i = 0; i < ani_frame_count; i++) {
            if (ani_frames[i].bitmap) {
                watcall(game::mem_free_addr, u(ani_frames[i].bitmap), k_ani_c, 0x2dd);
                ani_frames[i].bitmap = 0;
            }
        }
        watcall(game::mem_free_addr, u(ani_frames), k_ani_c, 0x2e1);
        ani_frames = 0;
    }
}

// The sequences' order: stricmp of their names (a qsort comparator with Watcom's register convention)
uint32_t ani_seq_compare_(uint32_t a, uint32_t b) { return watcall(game::stricmp_addr, a, b); }

// Every .ANI master.ali lists (lines "-name"; the newline cut), with the progress bar (titled with message
// 0xc9) following the position in master.ali. In small-memory mode "corner<n>" with n > 0 and "xplode<n>"
// with n > 1 are skipped. No master.ali: fatal (exit 0x1e), and it carries on. Then the frame bytes and the
// cropping's saving go to the debug output, the sequences are sorted by name and ani_free_all is registered
// as an exit handler. (The result: misc_register_deinit's.)
uint32_t ani_load_all_() {
    char line[0x64];
    watcall(game::misc_progress_title_addr, watcall(game::misc_get_message_addr, 0xc9));
    ani_frame_bytes = 0;
    const uint32_t fp = watcall(game::fopen_addr, watcall(game::misc_data_path_addr, 0x45a056, 0x45a061), 0x45a061);   // "master.ali", "rt"
    if (fp) {
        const int32_t len = (int32_t)watcall(game::filelength_addr, *(uint32_t*)(fp + 0x10));   // FILE._handle
        do {
            line[0] = 0;
            const int32_t pos = (int32_t)watcall(game::ftell_addr, fp);
            watcall(game::misc_progress_addr, (uint32_t)((int32_t)((uint32_t)pos * 100u) / len));
            watcall(game::fgets_addr, u(line), 0x63, fp);
            if (line[0] == '-') {
                char* nl = (char*)watcall(game::strchr_addr, u(line), '\n');
                if (nl) *nl = 0;
                if (opt_smallmemory != 0) {
                    if (watcall(game::strncmp_addr, u(line + 1), 0x45a064, 6) == 0 &&             // "corner"
                        (int32_t)watcall(game::atoi_addr, u(line + 7)) > 0)
                        continue;
                    if (watcall(game::strncmp_addr, u(line + 1), 0x45a06b, 6) == 0 &&             // "xplode"
                        (int32_t)watcall(game::atoi_addr, u(line + 7)) > 1)
                        continue;
                }
                watcall(game::ani_load_file_addr, u(line + 1));
            }
        } while (!at_eof(fp));
        watcall(game::fclose_addr, fp);
        watcall(game::misc_progress_addr, 100);
    } else {
        clue_(watcall(game::misc_data_path_addr, 0x45a056));
        fatal_(0x1e);
    }
    debug_print1(0x45a072, (uint32_t)ani_frame_bytes);                   // "Total of %u framebytes allocated.\n"
    debug_print1(0x45a095, (uint32_t)ani_crop_saved);                    // "Total of %u framebytes saved by cropping!\n"
    watcall(game::qsort_addr, u(ani_seqs), (uint32_t)ani_seq_count, 0x3c, game::ani_seq_compare_addr);
    return watcall(game::misc_register_deinit_addr, game::ani_free_all_addr);
}

// A string list {count, items}: "name (states)" for every sequence (whose name starts with `prefix`, any
// case, when one is given), counted in a first pass, made (mem_strdup) in a second, then sorted (stricmp).
// (EAX at the return is qsort's leftover.)
struct AniList {
    int32_t count;
    uint32_t* items;
};
void ani_list_sequences_(AniList* l, uint32_t prefix) {
    char buf[0x64];
    for (int32_t pass = 1; pass <= 2; pass++) {
        int32_t n = 0;
        for (int32_t i = 0; i < ani_seq_count; i++) {
            if (prefix && watcall(game::strnicmp_addr, u(ani_seqs + i), prefix, watcall(game::strlen_addr, prefix)) != 0)
                continue;
            if (pass == 2) {
                sprintf2(buf, 0x45a0c0, u(ani_seqs + i), (uint32_t)ani_seqs[i].nstates);   // "%s (%u)"
                const uint32_t str = watcall(game::mem_strdup_addr, u(buf), k_ani_c, 0x332);
                l->items[n] = str;
            }
            n++;
        }
        if (pass == 1) {
            l->count = n;
            l->items = (uint32_t*)watcall(game::mem_malloc_addr, (uint32_t)(l->count << 2), k_ani_c, 0x338);
        }
    }
    watcall(game::qsort_addr, u(l->items), (uint32_t)l->count, 4, game::misc_strptr_cmp_addr);
}

// A sequence's number by name: a binary search (stricmp). As written it ends only on a match: a name not
// there loops for ever (the low end stays put once lo = hi - 1), and a match is fatal ("unable to find
// sequence", result -1) when lo >= hi or lo is the last sequence (so with a single sequence every lookup is).
int32_t ani_find_sequence_(uint32_t name) {
    char msg[0x64];
    int32_t lo = 0, hi = ani_seq_count, mid, c;
    do {
        mid = (lo + hi) / 2;
        c = (int32_t)watcall(game::stricmp_addr, u(ani_seqs + mid), name);
        if (c < 0) {
            lo = mid;
        } else if (c > 0) {
            hi = mid;
        } else if (lo >= hi || ani_seq_count - 1 == lo) {
            sprintf1(msg, 0x45a0c8, name);                               // "unable to find sequence '%s'"
            clue_(u(msg));
            fatal_(0x69);
            return -1;
        }
    } while (c != 0);
    return mid;
}

// The state count of a named sequence (not found: whatever precedes the array, as the search's -1 indexes it)
int32_t ani_sequence_state_count_by_name_(uint32_t name) {
    const int32_t n = (int32_t)watcall(game::ani_find_sequence_addr, name);
    return ani_seqs[n].nstates;
}

// The state count of sequence `n` (0 when out of range)
int32_t ani_sequence_state_count_(int32_t n) {
    if (n < 0 || n >= ani_seq_count) return 0;
    return ani_seqs[n].nstates;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(rle_decode16) { ani_rle_decode16_((const uint8_t*)a.eax, (int32_t)a.edx, (uint8_t*)a.ebx, (int32_t)a.ecx); return 0; }
ADAPTER(frame_alloc) { (void)a; return ani_frame_alloc_(); }
ADAPTER(frame_alloc_bitmap) { return (uint32_t)ani_frame_alloc_bitmap_((AniFrame*)a.eax); }
ADAPTER(frame_crop) { return (uint32_t)ani_frame_crop_((AniFrame*)a.eax, a.edx, (int32_t)a.ebx); }
ADAPTER(chunk_alloc) { return ani_chunk_alloc_((AniFile*)a.eax); }
ADAPTER(seq_alloc) { (void)a; return ani_seq_alloc_(); }
ADAPTER(load_frame) { return ani_load_frame_((AniFile*)a.eax, (int32_t)a.edx); }
ADAPTER(load_sequence) { return (uint32_t)ani_load_sequence_((AniFile*)a.eax, (int32_t)a.edx); }
ADAPTER(open_file) { return ani_open_file_(a.eax); }
ADAPTER(close_file) { return ani_close_file_((AniFile*)a.eax); }
ADAPTER(load_file) { return ani_load_file_(a.eax); }
ADAPTER(free_all) { (void)a; ani_free_all_(); return 0; }
ADAPTER(seq_compare) { return ani_seq_compare_(a.eax, a.edx); }
ADAPTER(load_all) { (void)a; return ani_load_all_(); }
ADAPTER(list_sequences) { ani_list_sequences_((AniList*)a.eax, a.edx); return 0; }
ADAPTER(find_sequence) { return (uint32_t)ani_find_sequence_(a.eax); }
ADAPTER(state_count_by_name) { return (uint32_t)ani_sequence_state_count_by_name_(a.eax); }
ADAPTER(state_count) { return (uint32_t)ani_sequence_state_count_((int32_t)a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_rle(const WatcomArgs& a, PortRegion* r, int max) {      // the output ((dstlen & ~1) + 2 at most), the heap
    const int32_t n = (int32_t)a.ecx >= 0 ? ((int32_t)a.ecx & ~1) + 2 : 2;
    r[0] = {(void*)a.ebx, (uint32_t)n};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_frame(const WatcomArgs& a, PortRegion* r, int max) {    // the frame record, the heap
    r[0] = {(void*)a.eax, sizeof(AniFrame)};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_file(const WatcomArgs& a, PortRegion* r, int max) {     // the file state, the heap
    r[0] = {(void*)a.eax, sizeof(AniFile)};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_list(const WatcomArgs& a, PortRegion* r, int max) {     // the list {count, items}, the heap
    r[0] = {(void*)a.eax, 8};
    return 1 + heap_footprint(a, r + 1, max - 1);
}

PORT_FN(ani_rle_decode16, rle_decode16_in, 0, fp_rle, PORT_VOID, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(ani_frame_alloc, frame_alloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ani_frame_alloc_bitmap, frame_alloc_bitmap_in, 0, fp_frame, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ani_frame_crop, frame_crop_in, 0, fp_frame, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(ani_chunk_alloc, chunk_alloc_in, 0, fp_file, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ani_seq_alloc, seq_alloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ani_load_frame, load_frame_in, 0, fp_file, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(ani_load_sequence, load_sequence_in, 0, fp_file, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
// (Not shadowed: ani_open_file's chunk tables hold the original's stack leftovers at +0xa and +0x10, never read
// but in the heap compare, and they depend on the caller's frame, so a shadow check of it or of ani_load_file
// -- whose nested ani_open_file runs as the original -- always differs. The fuzz checks open_file with those
// bytes cleared on both sides and load_file/load_all with the rewritten open_file under both; the sessions
// check all three in new mode.)
PORT_FN(ani_open_file, open_file_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ani_close_file, close_file_in, 0, fp_file, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ani_load_file, load_file_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ani_free_all, free_all_in, 0, fp_heap, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ani_seq_compare, seq_compare_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(ani_load_all, load_all_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ani_list_sequences, list_sequences_in, 0, fp_list, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(ani_find_sequence, find_sequence_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ani_sequence_state_count_by_name, state_count_by_name_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(ani_sequence_state_count, state_count_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
