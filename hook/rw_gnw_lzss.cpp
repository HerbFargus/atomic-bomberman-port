// bmport -- stage 2.2b: GNW's LZSS decoder (the DAT's compressed files and blocks): a 4 KB ring started at 0xfee
// and filled with blanks, a flag byte per 8 items (bit set: a literal byte; clear: two bytes, a 12-bit ring
// offset and a length of 3..18), the input read 0x400 bytes at a time into its own buffer.
//
//   0x4a49fc the input buffer (0x400), 0x4a4dfc its cursor, 0x4a4e08 its end, 0x4a4e00 bytes still in the
//   file, 0x4a4e04 the ring's position, 0x4a4e0c the ring
//
// As compiled: while more than 16 input bytes are left, whole groups of 8 (the buffer topped up first when
// it has under 17); then at most two more groups, item by item, stopping when the count reaches exactly 0
// (a pair taken with 1 byte left goes past 0 and carries on); only the first of those tops up.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"

namespace {

const uint32_t k_in = 0x4a49fc;
uint32_t& cursor() { return G(uint32_t, 0x4a4dfc); }
uint32_t& in_end() { return G(uint32_t, 0x4a4e08); }
uint32_t& file_left() { return G(uint32_t, 0x4a4e00); }
uint32_t& ring_at() { return G(uint32_t, 0x4a4e04); }
uint8_t* ring() { return (uint8_t*)0x4a4e0c; }

struct Lzss {
    uint32_t file;
    uint8_t* out;
    uint32_t left;                                  // packed bytes still to take (EDI)

    void put(uint8_t b) {
        *out++ = b;
        ring()[ring_at()] = b;
        ring_at() = (ring_at() + 1) & 0xfff;
    }
    void item(uint8_t flags, int bit) {
        uint8_t* p = (uint8_t*)cursor();
        if (flags >> bit & 1) {                     // a literal
            cursor() = (uint32_t)(p + 1);
            left--;
            put(*p);
            return;
        }
        left -= 2;
        const uint32_t lo = p[0], hi = p[1];
        cursor() = (uint32_t)(p + 2);
        const uint32_t from = lo | (hi & 0xf0) << 4;
        const int n = (int)(hi & 0xf) + 3;
        for (int k = 0; k < n; k++) put(ring()[(from + (uint32_t)k) & 0xfff]);
    }
    // the input buffer topped up, its unread bytes moved to the front first
    void refill(int32_t avail, uint32_t at) {
        if (file_left() == 0 || avail >= 0x11) return;
        if (at != in_end()) {
            watcall(game::memmove_addr, k_in, at, (uint32_t)avail);
            in_end() = k_in + (in_end() - cursor());
            cursor() = k_in;
        } else in_end() = cursor() = k_in;
        uint32_t n = 0x400 - (in_end() - k_in);
        if (n > file_left()) n = file_left();
        const uint32_t got = watcall(game::fread_addr, in_end(), 1, n, file);
        in_end() += got;
        file_left() -= got;
    }
    uint8_t flags_byte() {
        uint8_t* p = (uint8_t*)cursor();
        cursor() = (uint32_t)(p + 1);
        left--;
        return *p;
    }
};

// Decode `packed` bytes of `file` into `out`; returns how many bytes came out
uint32_t lzss_decode_to_buf_(uint32_t file, uint8_t* out, uint32_t packed) {
    watcall(game::memset_addr, (uint32_t)ring(), ' ', 0xfee);
    file_left() = packed;
    ring_at() = 0xfee;
    in_end() = cursor() = k_in;
    Lzss z{file, out, packed};
    int32_t avail;
    uint32_t at;
    for (;;) {
        avail = (int32_t)(in_end() - cursor());
        at = cursor();
        if (z.left <= 0x10) break;
        z.refill(avail, at);
        const uint8_t f = z.flags_byte();
        for (int bit = 0; bit < 8; bit++) z.item(f, bit);
    }
    for (int group = 0; group < 2; group++) {
        if (z.left == 0) break;
        if (group == 0) z.refill(avail, at);
        const uint8_t f = z.flags_byte();
        if (z.left == 0) break;
        int bit = 0;
        for (; bit < 7; bit++) {
            z.item(f, bit);
            if (z.left == 0) break;
        }
        if (bit < 7) break;
        z.item(f, 7);
        if (group == 1) break;                      // (the last item: no count check, the end)
    }
    return (uint32_t)(z.out - out);
}

uint32_t __cdecl lzss_in(const WatcomArgs& a) { return lzss_decode_to_buf_(a.eax, (uint8_t*)a.edx, a.ebx); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// (the output goes to a heap block: the heap is the footprint)
PORT_FN(gnw_lzss_decode_to_buf, lzss_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
