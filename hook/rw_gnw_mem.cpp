// bmport -- stage 2.2b: GNW's memory: its allocator hooks (malloc/realloc/free through 0x45c4f8/fc/500, which
// default to the checking allocator) and memchk, the checking allocator itself: every block is the C heap's,
// 12 bytes bigger, {size, 0xfeedface, data..., 0xbeefcafe}, filled with 0xcc when made and when freed, with
// the live count (0x45c504) and its peak (0x45c508), and the live bytes (0x45c50c) and their peak (0x45c510).
// A guard that's been overwritten is reported through debug_print (and nothing else).
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
#define MG(a) G(uint32_t, a)

void fill_cc(uint32_t p, uint32_t n) {
    const uint32_t st[1] = {0xcc};
    watcall_stack(game::gnw_buf_fill_addr, 1, st, p, n, 1, n);
}
uint32_t debug_print(uint32_t fmt, uint32_t a1 = 0, uint32_t a2 = 0) {
    const uint32_t st[3] = {fmt, a1, a2};
    return cdecl_call(game::gnw_debug_print_addr, 3, st);
}
uint32_t guard(uint32_t b, uint32_t size) {           // memchk_prep_block
    G(uint32_t, b) = size;
    G(uint32_t, b + 4) = 0xfeedface;
    G(uint32_t, b + size - 4) = 0xbeefcafe;
    return b + 8;
}
void count_bytes(uint32_t n) {
    MG(0x45c50c) += n;
    if (MG(0x45c50c) > MG(0x45c510)) MG(0x45c510) = MG(0x45c50c);
}
void count_block() {
    const int32_t live = (int32_t)++MG(0x45c504);
    if (live > (int32_t)MG(0x45c508)) MG(0x45c508) = (uint32_t)live;
}

uint32_t my_malloc_(uint32_t n) {
    if (!n) return 0;
    const uint32_t size = n + 12;
    const uint32_t b = watcall(game::malloc_addr, size);
    if (!b) return 0;
    fill_cc(b, size);
    G(uint32_t, b) = size;
    G(uint32_t, b + 4) = 0xfeedface;
    count_block();
    G(uint32_t, b + size - 4) = 0xbeefcafe;
    count_bytes(size);
    return b + 8;
}

uint32_t memchk_realloc_(uint32_t p, uint32_t n) {
    uint32_t b = p, old = 0;
    if (p) {
        b = p - 8;
        old = G(uint32_t, b);
        MG(0x45c50c) -= old;
        watcall(game::memchk_validate_block_addr, b);
    }
    if (n) n += 12;
    const uint32_t q = watcall(game::realloc_addr, b, n);
    if (!q) {
        if (!n) MG(0x45c504)--;
        else if (b) {
            MG(0x45c50c) += old;
            debug_print(0x45ae30, 0x45ae24, 0xca);   // "(%s,%u): " memory.c, line 202
            debug_print(0x45ae3c);                    // "Realloc failure."
        }
        return 0;
    }
    if (!b) count_block();
    count_bytes(n);
    return guard(q, n);
}

void memchk_free_(uint32_t p) {
    if (!p) return;
    const uint32_t b = p - 8;
    watcall(game::memchk_validate_block_addr, b);
    const uint32_t size = G(uint32_t, b);
    MG(0x45c50c) -= size;
    fill_cc(b, size);
    watcall(game::free_addr, b);
    MG(0x45c504)--;
}

void memchk_validate_block_(uint32_t b) {
    if (G(uint32_t, b + 4) != 0xfeedface) debug_print(0x45aec0);           // "Memory header stomped."
    if (G(uint32_t, b + G(uint32_t, b) - 4) != 0xbeefcafe) debug_print(0x45aed8);   // "Memory footer stomped."
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(mem_malloc) { return watcall(MG(0x45c4f8), a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(internal_free) { return watcall(MG(0x45c500), a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(mem_realloc) { return watcall(MG(0x45c4fc), a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(my_malloc) { return my_malloc_(a.eax); }
ADAPTER(memchk_realloc) { return memchk_realloc_(a.eax, a.edx); }
ADAPTER(memchk_free) { memchk_free_(a.eax); return 0; }
ADAPTER(prep_block) { return guard(a.eax, a.edx); }
ADAPTER(validate_block) { memchk_validate_block_(a.eax); return 0; }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_prep(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, a.edx}; return 1; }

PORT_FN(gnw_mem_malloc, mem_malloc_in, 0, fp_heap, 0, 0xff, 0x15, 0xf8, 0xc4, 0x45)
PORT_FN(gnw_internal_free, internal_free_in, 0, fp_heap, PORT_VOID, 0xff, 0x15, 0x00, 0xc5, 0x45)
PORT_FN(gnw_mem_realloc, mem_realloc_in, 0, fp_heap, 0, 0xff, 0x15, 0xfc, 0xc4, 0x45)
PORT_FN(gnw_my_malloc, my_malloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(memchk_realloc, memchk_realloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(memchk_free, memchk_free_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x89)
PORT_FN(memchk_prep_block, prep_block_in, 0, fp_prep, 0, 0x53, 0x89, 0xd3, 0x89, 0x10)
// (the debug output is GNW's: its return is what's left in EAX)
PORT_FN(memchk_validate_block, validate_block_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x57, 0x89)
