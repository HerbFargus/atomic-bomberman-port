// bmport -- stage 2.1c: the runtime's heap, a port of Watcom's 32-bit near heap (malloc, free, realloc,
// calloc, _msize, _expand, _heapshrink, _heapenable and what's under them).
//
// The heap is a list of "mini heaps", each a VirtualAlloc'd region kept in address order:
//
//   +0x00 len        the region's size less 4          +0x18 numalloc   allocated blocks
//   +0x04 prev, +0x08 next (the list)                   +0x1c numfree    free blocks
//   +0x0c rover      where the last search stopped      +0x20 freehead   the free list's sentinel (a block:
//   +0x10 b4rover    the largest free block before it                   len 0, prev, next)
//   +0x14 largest    the largest free block (an upper bound)   +0x2c the first block
//
// A block starts with its length (bit 0 set when it's allocated); a free block also has prev/next links,
// and the free list is in address order. The region ends with a length of -1. Every pointer, length and
// counter here lives in the game's memory, so the same calls leave the same heap, block for block.
//
// The region comes from VirtualAlloc and goes back with VirtualFree, called through the game's own import
// thunks (so the fuzz harness can hand both sides the same memory). The heap lock is the runtime's hook
// pair (0x45c64c / 0x45c654: __NullRtn unless the threaded runtime set real ones).
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

struct FreeBlk {
    uint32_t len;
    FreeBlk* prev;
    FreeBlk* next;
};
struct MiniHeap {
    uint32_t len;
    MiniHeap* prev;
    MiniHeap* next;
    FreeBlk* rover;
    uint32_t b4rover;
    uint32_t largest;
    uint32_t numalloc;
    uint32_t numfree;
    FreeBlk freehead;
};
static_assert(sizeof(MiniHeap) == 0x2c, "the mini heap header");

MiniHeap*& g_heap_head = G(MiniHeap*, 0x45cc68);     // __nheapbeg: the list, lowest address first
MiniHeap*& g_heap_rover = G(MiniHeap*, 0x45cc6c);    // where malloc's last search ended
uint32_t& g_largest_before = G(uint32_t, 0x45cc70);  // the largest free block in the heaps before it
MiniHeap*& g_free_cache = G(MiniHeap*, 0x4a6068);    // the heap the last free went to
uint8_t& g_heap_clean = G(uint8_t, 0x4a6070);        // (cleared by malloc and free)
uint8_t& g_heap_clean2 = G(uint8_t, 0x4a6071);       // (cleared by _expand)
uint32_t& g_heap_enabled = G(uint32_t, 0x45cd24);    // _heapenable's flag: may the heap grow
int32_t& g_heap_no_grow = G(int32_t, 0x45c924);      // -2: never grow
uint32_t& g_amblksiz = G(uint32_t, 0x45ca44);        // the growth granule (0x8000)

inline void heap_lock() { watcall(G(uint32_t, 0x45c64c)); }
inline void heap_unlock() { watcall(G(uint32_t, 0x45c654)); }

typedef void* (__stdcall* VirtualAllocFn)(void*, uint32_t, uint32_t, uint32_t);
typedef int (__stdcall* VirtualFreeFn)(void*, uint32_t, uint32_t);
inline void* os_alloc(uint32_t n) { return ((VirtualAllocFn)game::VirtualAlloc_addr)(0, n, MEM_COMMIT, PAGE_EXECUTE_READWRITE); }
inline int os_free(void* p) { return ((VirtualFreeFn)game::VirtualFree_addr)(p, 0, MEM_RELEASE); }

inline FreeBlk* at(void* p, uint32_t off) { return (FreeBlk*)((uint8_t*)p + off); }
inline uint32_t u(const void* p) { return (uint32_t)p; }

// the heap a block belongs to: the last one starting at or below it before the next one
MiniHeap* owner(uint8_t* p) {
    MiniHeap* h = g_heap_head;
    for (MiniHeap* n; (n = h->next) != 0; h = h->next)
        if (u(h) <= u(p) && u(p) < u(n)) break;
    return h;
}

// __MemAllocator: first fit from the rover, splitting off what's left if it can be a block
uint8_t* mem_allocator(uint32_t size, MiniHeap* h) {
    if (!size) return 0;
    uint32_t n = size + 0xb;
    if (n < size) return 0;
    n &= ~7u;
    if (n < 0x10) n = 0x10;
    if (n > h->largest) return 0;
    FreeBlk* p = h->rover;
    uint32_t big = h->b4rover;
    if (n <= big) { p = h->freehead.next; big = 0; }
    while (n > p->len) {
        if (p->len > big) big = p->len;
        p = p->next;
        if (p == &h->freehead) { h->largest = big; return 0; }
    }
    uint32_t rest = p->len - n;
    h->b4rover = big;
    h->numalloc++;
    FreeBlk* next = p->next;
    if (rest >= 0x10) {
        FreeBlk* q = at(p, n);
        h->rover = q;
        q->len = rest;
        p->len = n;
        FreeBlk* prev = p->prev;
        q->prev = prev;
        q->next = next;
        prev->next = q;
        next->prev = q;
    } else {
        h->numfree--;
        FreeBlk* prev = p->prev;
        prev->next = next;
        next->prev = prev;
        h->rover = prev;
    }
    p->len |= 1;
    return (uint8_t*)p + 4;
}

// __MemFree: back into the address-ordered free list, joining the neighbours when they're free
void mem_free(uint8_t* ptr, MiniHeap* h) {
    if (!ptr) return;
    FreeBlk* p = (FreeBlk*)(ptr - 4);
    uint32_t len = p->len;
    if (!(len & 1)) return;
    len &= ~1u;
    FreeBlk* q = at(p, len);
    FreeBlk* before;                                // the free block p goes in front of
    if (!(q->len & 1)) {                            // the next block is free: take it in, and its place
        if (q == h->rover) h->rover = p;
        p->len = len + q->len;
        FreeBlk* qp = q->prev;
        before = q->next;
        qp->next = before;
        before->prev = qp;
        h->numfree--;
    } else {
        p->len = len;
        FreeBlk* r = h->rover;
        if (u(p) < u(r)) {
            if (u(p) > u(r->prev)) { before = r; goto insert; }
            before = h->freehead.next;
            if (u(p) < u(before)) goto insert;
        } else {
            before = r->next;
            if (u(p) < u(before)) goto insert;
            before = &h->freehead;
            if (u(p) > u(h->freehead.prev)) goto insert;
        }
        // Somewhere in the middle. If free blocks are few next to allocated ones, walk the blocks after p
        // (a bounded number, or all when allocations dominate) for the next free one; else search the list.
        uint32_t nf = h->numfree, k = h->numalloc / (nf + 1);
        if (k < nf) {
            k = h->numalloc - nf <= nf ? 0 : k * 2;
            FreeBlk* w = at(p, p->len);
            for (;;) {
                uint32_t l = w->len;
                if (!(l & 1)) { before = w; goto insert; }
                if (l == 0xffffffff) break;
                w = at(w, l & ~1u);
                if (--k == 0) break;
            }
        }
        before = h->rover;
        if (u(p) < u(before)) before = h->freehead.next;
        while (u(p) >= u(before)) before = before->next;
    }
insert:
    FreeBlk* prev = before->prev;
    uint32_t l = p->len;
    if (u(prev) + prev->len == u(p)) {              // the previous free block ends here: grow it
        l += prev->len;
        prev->len = l;
        if (p == h->rover) h->rover = prev;
        p = prev;
    } else {
        h->numfree++;
        p->next = before;
        p->prev = prev;
        prev->next = p;
        before->prev = p;
    }
    h->numalloc--;
    if (u(p) < u(h->rover) && l > h->b4rover) h->b4rover = l;
    if (l > h->largest) h->largest = l;
}

// __LinkUpNewMHeap: into the list by address, with one free block of everything after the header
FreeBlk* link_up_new_mheap(MiniHeap* h) {
    MiniHeap* prev = 0;
    MiniHeap* cur = g_heap_head;
    while (cur && u(h) >= u(cur)) { prev = cur; cur = cur->next; }
    h->prev = prev;
    h->next = cur;
    if (prev) prev->next = h; else g_heap_head = h;
    if (cur) cur->prev = h;
    uint32_t len = h->len - 0x2c;
    h->freehead.len = 0;
    h->b4rover = 0;
    h->numalloc = 0;
    h->numfree = 0;
    h->freehead.prev = &h->freehead;
    h->freehead.next = &h->freehead;
    h->rover = &h->freehead;
    FreeBlk* b = at(h, 0x2c);
    b->len = len;
    at(b, len)->len = 0xffffffff;
    return b;
}

// __AdjustAmount: a growth request, plus room for the headers, at least _amblksiz, in whole pages
bool adjust_amount(uint32_t& amt) {
    uint32_t a = (amt + 0xb) & ~7u;
    if (!a) return false;
    amt = a;
    uint32_t b = a + 0x3c;
    if (b < amt) return false;
    if (b < g_amblksiz) b = g_amblksiz & ~1u;
    amt = b;
    uint32_t c = b + 0xfff;
    if (c < amt) return false;
    amt = c & ~0xfffu;
    return amt != 0;
}

void free_(uint8_t* p);

// __ExpandDGROUP: a new mini heap from the OS, its one block handed to free
int expand_dgroup(uint32_t amount) {
    if (!g_heap_enabled || g_heap_no_grow == -2) return 0;
    if (!adjust_amount(amount)) return 0;
    uint8_t* m = (uint8_t*)os_alloc(amount);
    if (!m) return 0;
    uint32_t a = amount - 4;
    if (a > amount || a < 0x38) return 0;           // (the region is kept)
    MiniHeap* h = (MiniHeap*)m;
    h->len = a;
    FreeBlk* b = link_up_new_mheap(h);
    b->len |= 1;
    h->largest = 0xffffffff;
    h->numalloc++;
    free_((uint8_t*)b + 4);
    return 1;
}

// __ReleaseMiniHeap / __UnlinkMiniHeap
int release_mini_heap(MiniHeap* h) {
    MiniHeap* next = h->next;
    if (!os_free(h)) return -1;
    if (h == g_heap_rover) {
        if (next) g_heap_rover = next;
        else { g_largest_before = 0; g_heap_rover = g_heap_head; }
    }
    if (h == g_free_cache) g_free_cache = 0;
    return 0;
}
void unlink_mini_heap(MiniHeap* h) {
    MiniHeap* prev = h->prev;
    MiniHeap* next = h->next;
    if (release_mini_heap(h)) return;
    if (!prev) g_heap_head = next; else prev->next = next;
    if (next) next->prev = prev;
}

// _heapshrink: every mini heap that is one free block goes back to the OS
uint32_t heapshrink_() {
    heap_lock();
    for (MiniHeap* h = g_heap_head; h; ) {
        uint32_t whole = h->len - 0x2c;
        uint32_t last = h->freehead.prev->len;
        MiniHeap* next = h->next;
        if (whole == last) unlink_mini_heap(h);
        h = next;
    }
    heap_unlock();
    return 0;
}

uint8_t* malloc_(uint32_t size) {
    if (!size || size > 0xffffffd4) return 0;
    uint32_t r = (size + 3) & ~3u;
    bool grown = false;
    uint8_t* res = 0;
    heap_lock();
    for (;;) {
        uint32_t want = r < 0xc ? 0xc : r;
        MiniHeap* h;
        if (want <= g_largest_before || !g_heap_rover) {   // something before the rover fits: from the top
            g_largest_before = 0;
            h = g_heap_head;
        } else h = g_heap_rover;
        for (; h; h = h->next) {
            g_heap_rover = h;
            if ((res = mem_allocator(size, h)) != 0) goto done;
            if (h->largest > g_largest_before) g_largest_before = h->largest;
        }
        if (!grown) {                               // __heap_grow: give back what's free, then grow
            heapshrink_();
            if (expand_dgroup(size)) { grown = true; continue; }
        }
        break;                                      // (__nmemneed: no retry)
    }
done:
    g_heap_clean = 0;
    heap_unlock();
    return res;
}

void free_(uint8_t* p) {
    if (!p) return;
    heap_lock();
    MiniHeap* h = g_free_cache;
    if (!h || u(h) > u(p) || u(p) >= u(h->next)) h = owner(p);
    mem_free(p, h);
    MiniHeap* rov = g_heap_rover;
    g_free_cache = h;
    if (u(h) < u(rov) && h->largest > g_largest_before) g_largest_before = h->largest;
    g_heap_clean = 0;
    heap_unlock();
}

uint32_t msize_(uint8_t* p) { return (*(uint32_t*)(p - 4) & ~1u) - 4; }

// __HeapManager_expand: 0 done, 1 the next block is in use, 2 the heap's end; *growth: what was still needed
int heap_manager_expand(uint8_t* p, uint32_t size, uint32_t* growth) {
    uint32_t n = (size + 7) & ~3u;
    if (n < size) n = 0xffffffff;
    if (n < 0xc) n = 0xc;
    FreeBlk* blk = (FreeBlk*)(p - 4);
    uint32_t cur = blk->len & ~1u;
    if (n <= cur) {                                 // smaller: the rest becomes a block and is freed
        uint32_t excess = cur - n;
        if (excess < 0xc) return 0;
        blk->len = n | 1;
        FreeBlk* nb = at(blk, n);
        nb->len = excess | 1;
        owner(p)->numalloc++;
        free_((uint8_t*)nb + 4);
        return 0;
    }
    uint32_t need = n - cur;
    FreeBlk* q = at(blk, cur);
    for (;;) {
        *growth = need;
        uint32_t ql = q->len;
        if (ql == 0xffffffff) return 2;
        if (ql & 1) return 1;
        FreeBlk* qn = q->next;
        FreeBlk* qp = q->prev;
        MiniHeap* h = owner(p);
        if (h->rover == q) h->rover = q->prev;
        if (ql >= *growth && ql - *growth >= 0xc) {  // part of the free block, the rest stays free
            FreeBlk* nb = at(q, *growth);
            nb->len = ql - *growth;
            nb->prev = qp;
            nb->next = qn;
            qp->next = nb;
            qn->prev = nb;
            blk->len += *growth;
            g_heap_clean2 = 0;
            return 0;
        }
        qp->next = qn;                              // all of it
        qn->prev = qp;
        blk->len += ql;
        h->numfree--;
        g_heap_clean2 = 0;
        if (ql >= *growth) return 0;
        need = *growth - ql;
        q = at(q, ql);
    }
}

uint8_t* expand_(uint8_t* p, uint32_t size) {
    heap_lock();
    uint32_t growth;
    int r = heap_manager_expand(p, size, &growth);
    heap_unlock();
    return r ? 0 : p;
}

uint8_t* realloc_(uint8_t* p, uint32_t size) {
    if (!p) return malloc_(size);
    if (!size) { free_(p); return 0; }
    uint32_t old = msize_(p);
    if (expand_(p, size)) return p;
    uint8_t* n = malloc_(size);
    if (n) {
        memcpy(n, p, old);                          // (all of the old block, even when shrinking)
        free_(p);
        return n;
    }
    expand_(p, old);                                // whatever _expand took, back to the old size
    return 0;
}

uint8_t* calloc_(uint32_t n, uint32_t size) {
    uint32_t t = n * size;
    uint8_t* p = malloc_(t);
    if (p) memset(p, 0, t);
    return p;
}

uint32_t heapenable_(uint32_t on) {
    heap_lock();
    uint32_t old = g_heap_enabled;
    g_heap_enabled = on;
    heap_unlock();
    return old;
}

uint32_t __cdecl malloc_in(const WatcomArgs& a) { return u(malloc_(a.eax)); }
uint32_t __cdecl free_in(const WatcomArgs& a) { free_((uint8_t*)a.eax); return 0; }
uint32_t __cdecl realloc_in(const WatcomArgs& a) { return u(realloc_((uint8_t*)a.eax, a.edx)); }
uint32_t __cdecl calloc_in(const WatcomArgs& a) { return u(calloc_(a.eax, a.edx)); }
uint32_t __cdecl msize_in(const WatcomArgs& a) { return msize_((uint8_t*)a.eax); }
uint32_t __cdecl expand_in(const WatcomArgs& a) { return u(expand_((uint8_t*)a.eax, a.edx)); }
uint32_t __cdecl heapshrink_in(const WatcomArgs&) { return heapshrink_(); }
uint32_t __cdecl heapenable_in(const WatcomArgs& a) { return heapenable_(a.eax); }

// the internals, switchable on their own (Watcom passes the data segment in EDX to __MemAllocator and
// __MemFree, and in EAX to __HeapManager_expand: flat here)
uint32_t __cdecl mem_allocator_in(const WatcomArgs& a) { return u(mem_allocator(a.eax, (MiniHeap*)a.ebx)); }
uint32_t __cdecl mem_free_in(const WatcomArgs& a) { mem_free((uint8_t*)a.eax, (MiniHeap*)a.ebx); return 0; }
uint32_t __cdecl link_up_in(const WatcomArgs& a) { return u(link_up_new_mheap((MiniHeap*)a.eax)); }
uint32_t __cdecl expand_dgroup_in(const WatcomArgs& a) { return (uint32_t)expand_dgroup(a.eax); }
uint32_t __cdecl heap_grow_in(const WatcomArgs& a) { heapshrink_(); return (uint32_t)expand_dgroup(a.eax); }
uint32_t __cdecl adjust_amount_in(const WatcomArgs& a) { return adjust_amount(*(uint32_t*)a.eax) ? 1 : 0; }
uint32_t __cdecl hm_expand_in(const WatcomArgs& a) { return (uint32_t)heap_manager_expand((uint8_t*)a.edx, a.ebx, (uint32_t*)a.ecx); }
uint32_t __cdecl release_in(const WatcomArgs& a) { return (uint32_t)release_mini_heap((MiniHeap*)a.eax); }
uint32_t __cdecl unlink_in(const WatcomArgs& a) {
    MiniHeap* h = (MiniHeap*)a.eax;
    MiniHeap* prev = h->prev;
    MiniHeap* next = h->next;
    int r = release_mini_heap(h);
    if (!r) {
        if (!prev) g_heap_head = next; else prev->next = next;
        if (next) next->prev = prev;
    }
    return (uint32_t)r;
}

}  // namespace

// The footprint of every heap function: every mini heap, whole (the shadow check saves and compares them)
int heap_footprint(const WatcomArgs&, PortRegion* r, int max) {
    int n = 0;
    for (MiniHeap* h = g_heap_head; h && n < max; h = h->next) r[n++] = {h, h->len + 4};
    return n;
}

PORT_FN(malloc, malloc_in, 0, heap_footprint, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(free, free_in, 0, heap_footprint, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x55)
PORT_FN(realloc, realloc_in, 0, heap_footprint, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(calloc, calloc_in, 0, heap_footprint, 0, 0x53, 0x0f, 0xaf, 0xc2, 0x89, 0xc3)
PORT_FN(_msize, msize_in, 0, 0, 0, 0x8b, 0x40, 0xfc, 0x24, 0xfe)
PORT_FN(_expand, expand_in, 0, heap_footprint, 0, 0x53, 0x51, 0x56, 0x83, 0xec, 0x04)
PORT_FN(_heapshrink, heapshrink_in, 0, heap_footprint, 0, 0x53, 0x51, 0x52, 0x56, 0xff)
PORT_FN(_heapenable, heapenable_in, 0, 0, 0, 0x53, 0x52, 0x89, 0xc3, 0xff)
static int fp_link_up(const WatcomArgs& a, PortRegion* r, int max) {   // the new region too (not listed yet)
    r[0] = {(void*)a.eax, *(uint32_t*)a.eax + 4};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_adjust(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, 4}; return 1; }
static int fp_hm_expand(const WatcomArgs& a, PortRegion* r, int max) {
    r[0] = {(void*)a.ecx, 4};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
PORT_FN(__MemAllocator, mem_allocator_in, 0, heap_footprint, 0, 0x56, 0x57, 0x51, 0x1e, 0x8e)
PORT_FN(__MemFree, mem_free_in, 0, heap_footprint, PORT_VOID, 0x56, 0x57, 0x51, 0x1e, 0x8e)
PORT_FN(__LinkUpNewMHeap, link_up_in, 0, fp_link_up, 0, 0x53, 0x52, 0x89, 0xc2, 0xa1)
PORT_FN(__ExpandDGROUP, expand_dgroup_in, 0, heap_footprint, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(__heap_grow, heap_grow_in, 0, heap_footprint, 0, 0x52, 0x89, 0xc2, 0xe8, 0x1f)
PORT_FN(__AdjustAmount, adjust_amount_in, 0, fp_adjust, 0, 0x51, 0x52, 0x89, 0xc2, 0x8b)
PORT_FN(__HeapManager_expand, hm_expand_in, 0, fp_hm_expand, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(__ReleaseMiniHeap, release_in, 0, heap_footprint, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(__UnlinkMiniHeap, unlink_in, 0, heap_footprint, 0, 0x53, 0x52, 0x8b, 0x58, 0x04)
// (__nmemneed, 3 bytes in front of _msize, can't take a hook: it lives inside malloc's rewrite)
