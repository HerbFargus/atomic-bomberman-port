// bmport -- stage 2.1a: the Watcom C runtime's string, memory, character and conversion functions.
//
// Portable C++ with Watcom's exact behaviour, read from its code -- not the host library's, which differs
// in ways that matter bit for bit:
//   strcmp, memcmp       return exactly -1, 0 or 1 (unsigned bytes)
//   strncmp, stricmp,    return the difference of the (case-folded) unsigned bytes
//   strnicmp
//   stricmp, strnicmp,   fold A-Z / a-z only
//   strupr, toupper,
//   tolower
//   atoi                 skips 0x09-0x0d and ' ', one sign, then decimal digits, wrapping on overflow
//   itoa                 a '-' only in base 10; lowercase digits
//   memcpy               copies forward, a 4-byte word at a time then bytes (what overlapping calls see)
//   qsort                Watcom's own: shell sort (gaps 3, 1) below 16 elements; else median-of-3
//                        (of-9 above 42) pivot, a three-way partition and an explicit stack -- the order
//                        of equal elements depends on it
//   rand / srand         x = x * 1103515245 + 12345, (x >> 16) & 0x7fff, on the runtime's per-thread state
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace crt {

static inline bool is_space(uint8_t c) { return (c >= 0x09 && c <= 0x0d) || c == ' '; }
static inline bool is_digit(uint8_t c) { return c >= '0' && c <= '9'; }
static inline uint8_t fold_lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? c + 0x20 : c; }

int abs_(int v) { return v < 0 ? (int)(0u - (uint32_t)v) : v; }

int atoi_(const char* s) {
    const uint8_t* p = (const uint8_t*)s;
    while (is_space(*p)) p++;
    uint8_t sign = *p;
    if (sign == '+' || sign == '-') p++;
    uint32_t v = 0;
    while (is_digit(*p)) v = v * 10 + (*p++ - '0');
    return sign == '-' ? (int)(0u - v) : (int)v;
}

char* utoa_(uint32_t v, char* buf, uint32_t radix) {
    char tmp[36];
    int n = 0;
    do { tmp[n++] = "0123456789abcdefghijklmnopqrstuvwxyz"[v % radix]; v /= radix; } while (v);
    char* o = buf;
    while (n) *o++ = tmp[--n];
    *o = 0;
    return buf;
}
char* itoa_(int v, char* buf, int radix) {
    char* p = buf;
    if (radix == 10 && v < 0) { *p++ = '-'; v = (int)(0u - (uint32_t)v); }
    utoa_((uint32_t)v, p, (uint32_t)radix);
    return buf;
}

int memcmp_(const void* a, const void* b, uint32_t n) {
    const uint8_t *x = (const uint8_t*)a, *y = (const uint8_t*)b;
    for (; n; n--, x++, y++) if (*x != *y) return *x < *y ? -1 : 1;
    return 0;
}
void* memcpy_(void* d, const void* s, uint32_t n) {
    uint8_t* o = (uint8_t*)d;
    const uint8_t* i = (const uint8_t*)s;
    for (uint32_t k = n >> 2; k; k--, o += 4, i += 4) { uint32_t w; memcpy(&w, i, 4); memcpy(o, &w, 4); }
    for (uint32_t k = n & 3; k; k--) *o++ = *i++;
    return d;
}
void* memmove_(void* d, const void* s, uint32_t n) {
    uint8_t* o = (uint8_t*)d;
    const uint8_t* i = (const uint8_t*)s;
    if (o == i) return d;
    if (i < o && o < i + n) { while (n--) o[n] = i[n]; return d; }   // backwards: a correct move either way
    return memcpy_(d, s, n);
}
void* memset_(void* d, int c, uint32_t n) {
    uint8_t* o = (uint8_t*)d;
    while (n--) *o++ = (uint8_t)c;
    return d;
}

uint32_t strlen_(const char* s) { const char* p = s; while (*p) p++; return (uint32_t)(p - s); }
char* strcpy_(char* d, const char* s) { char* o = d; while ((*o++ = *s++)) {} return d; }
char* strcat_(char* d, const char* s) { strcpy_(d + strlen_(d), s); return d; }
char* strchr_(const char* s, int c) {
    for (;; s++) { if ((uint8_t)*s == (uint8_t)c) return (char*)s; if (!*s) return 0; }
}
char* strrchr_(const char* s, int c) {
    const char* hit = 0;
    for (;; s++) { if ((uint8_t)*s == (uint8_t)c) hit = s; if (!*s) return (char*)hit; }
}
int strcmp_(const char* a, const char* b) {
    const uint8_t *x = (const uint8_t*)a, *y = (const uint8_t*)b;
    for (;; x++, y++) { if (*x != *y) return *x < *y ? -1 : 1; if (!*x) return 0; }
}
int strncmp_(const char* a, const char* b, uint32_t n) {
    const uint8_t *x = (const uint8_t*)a, *y = (const uint8_t*)b;
    for (; n; n--, x++, y++) { if (*x != *y) return (int)*x - (int)*y; if (!*x) return 0; }
    return 0;
}
int stricmp_(const char* a, const char* b) {
    const uint8_t *x = (const uint8_t*)a, *y = (const uint8_t*)b;
    for (;; x++, y++) {
        uint8_t p = fold_lower(*x), q = fold_lower(*y);
        if (p != q || !q) return (int)p - (int)q;
    }
}
int strnicmp_(const char* a, const char* b, uint32_t n) {
    const uint8_t *x = (const uint8_t*)a, *y = (const uint8_t*)b;
    for (; n; n--, x++, y++) {
        uint8_t p = fold_lower(*x), q = fold_lower(*y);
        if (p != q) return (int)p - (int)q;
        if (!q) return 0;
    }
    return 0;
}
char* strncpy_(char* d, const char* s, uint32_t n) {
    char* o = d;
    for (; n && *s; n--) *o++ = *s++;
    for (; n; n--) *o++ = 0;
    return d;
}
char* strstr_(const char* h, const char* n) {
    if (!*n) return (char*)h;
    for (; *h; h++) {
        const char *a = h, *b = n;
        while (*b && *a == *b) a++, b++;
        if (!*b) return (char*)h;
    }
    return 0;
}
char* strupr_(char* s) { for (char* p = s; *p; p++) if ((uint8_t)(*p - 'a') < 26) *p -= 0x20; return s; }
int tolower_(int c) { return c > 0x40 && c < 0x5b ? c + 0x20 : c; }
int toupper_(int c) { return c > 0x60 && c < 0x7b ? c - 0x20 : c; }

// The runtime keeps the random state per thread; the game's main thread is the only one that draws.
int rand_() {
    uint32_t* x = (uint32_t*)watcall(game::__get_rand_state_addr);
    if (!x) return 0;
    *x = *x * 1103515245u + 12345u;
    return (int)((*x >> 16) & 0x7fff);
}
void srand_(uint32_t seed) {
    uint32_t* x = (uint32_t*)watcall(game::__get_rand_state_addr);
    if (x) *x = seed;
}

// Watcom's qsort. The comparison function is the game's (Watcom): element in EAX, the other in EDX.
static inline int cmp_call(uint32_t cmp, const uint8_t* a, const uint8_t* b) {
    return (int)watcall(cmp, (uint32_t)a, (uint32_t)b);
}
static void swap_bytes(uint8_t* a, uint8_t* b, uint32_t n) {
    for (uint32_t k = n >> 2; k; k--, a += 4, b += 4) { uint32_t t; memcpy(&t, a, 4); memcpy(a, b, 4); memcpy(b, &t, 4); }
    for (uint32_t k = n & 3; k; k--, a++, b++) { uint8_t t = *a; *a = *b; *b = t; }
}
static const uint8_t* med3(const uint8_t* a, const uint8_t* b, const uint8_t* c, uint32_t cmp) {
    if (cmp_call(cmp, a, b) > 0) {
        if (cmp_call(cmp, a, c) <= 0) return a;
        return cmp_call(cmp, b, c) > 0 ? b : c;
    }
    if (cmp_call(cmp, a, c) >= 0) return a;
    return cmp_call(cmp, b, c) > 0 ? c : b;
}
void qsort_(void* base_, uint32_t n, uint32_t size, uint32_t cmp) {
    uint8_t* base = (uint8_t*)base_;
    // 0: 4-byte elements on 4-byte alignment, swapped as words, the pivot copied out; else swapped as bytes
    int swaptype = (((uint32_t)base | size) & 3) ? 2 : (size > 4 ? 1 : 0);
    auto swap = [&](uint8_t* a, uint8_t* b) {
        if (swaptype == 0) { uint32_t t; memcpy(&t, a, 4); memcpy(a, b, 4); memcpy(b, &t, 4); }
        else swap_bytes(a, b, size);
    };
    uint8_t* stack_base[32];
    uint32_t stack_n[32];
    int sp = 0;
    for (;;) {
        if (n > 1 && n < 16) {
            uint8_t* end = base + n * size;
            for (int32_t gap = (int32_t)(size * 3); gap > 0; gap -= (int32_t)(size * 2))
                for (uint8_t* i = base + gap; i < end; i += gap)
                    for (uint8_t* j = i; j > base; j -= gap) {
                        if (cmp_call(cmp, j - gap, j) <= 0) break;
                        swap(j, j - gap);
                    }
        } else if (n >= 16) {
            const uint8_t* pm = base + (n >> 1) * size;
            if (n > 29) {
                const uint8_t* pl = base;
                const uint8_t* pn = base + (n - 1) * size;
                if (n > 42) {
                    uint32_t d = size * (n >> 3);
                    pl = med3(base, base + d, base + 2 * d, cmp);
                    pm = med3(pm - d, pm, pm + d, cmp);
                    pn = med3(pn - 2 * d, pn - d, pn, cmp);
                }
                pm = med3(pl, pm, pn, cmp);
            }
            uint32_t tmp = 0;
            const uint8_t* pv;
            if (swaptype == 0) { memcpy(&tmp, pm, 4); pv = (const uint8_t*)&tmp; }
            else { swap(base, (uint8_t*)pm); pv = base; }
            uint8_t *pa = base, *pb = base, *pc = base + (n - 1) * size, *pd = pc;
            for (;;) {
                for (; pb <= pc; pb += size) {
                    int r = cmp_call(cmp, pb, pv);
                    if (r > 0) break;
                    if (r == 0) { swap(pa, pb); pa += size; }
                }
                for (; pb <= pc; pc -= size) {
                    int r = cmp_call(cmp, pc, pv);
                    if (r < 0) break;
                    if (r == 0) { swap(pc, pd); pd -= size; }
                }
                if (pb > pc) break;
                swap(pb, pc);
                pb += size;
                pc -= size;
            }
            uint8_t* pn = base + n * size;
            uint32_t r = (uint32_t)(pb - pa);
            if ((int32_t)(pa - base) < (int32_t)(pb - pa)) r = (uint32_t)(pa - base);
            if (r) swap_bytes(base, pb - r, r);
            uint32_t r2 = (uint32_t)(pd - pc);
            uint32_t tail = (uint32_t)(pn - size - pd);
            if (tail <= r2) r2 = tail;
            if (r2) swap_bytes(pb, pn - r2, r2);
            uint32_t left = (uint32_t)(pb - pa), right = (uint32_t)(pd - pc);
            if (right < left) {
                if (left > size) {
                    stack_base[sp] = base; stack_n[sp] = left / size; sp++;
                    base = pn - right; n = right / size;
                    continue;
                }
            } else {
                stack_base[sp] = pn - right; stack_n[sp] = right / size; sp++;
                n = left / size;
                continue;
            }
        }
        if (sp == 0) return;
        sp--;
        base = stack_base[sp];
        n = stack_n[sp];
    }
}

}  // namespace crt

// ---- entering them from the game -----------------------------------------------------------------
#define P(x) ((void*)(x))
#define S(x) ((char*)(x))
static uint32_t __cdecl abs_in(const WatcomArgs& a) { return (uint32_t)crt::abs_((int)a.eax); }
static uint32_t __cdecl atoi_in(const WatcomArgs& a) { return (uint32_t)crt::atoi_(S(a.eax)); }
static uint32_t __cdecl itoa_in(const WatcomArgs& a) { return (uint32_t)crt::itoa_((int)a.eax, S(a.edx), (int)a.ebx); }
static uint32_t __cdecl memcmp_in(const WatcomArgs& a) { return (uint32_t)crt::memcmp_(P(a.eax), P(a.edx), a.ebx); }
static uint32_t __cdecl memcpy_in(const WatcomArgs& a) { return (uint32_t)crt::memcpy_(P(a.eax), P(a.edx), a.ebx); }
static uint32_t __cdecl memmove_in(const WatcomArgs& a) { return (uint32_t)crt::memmove_(P(a.eax), P(a.edx), a.ebx); }
static uint32_t __cdecl memset_in(const WatcomArgs& a) { return (uint32_t)crt::memset_(P(a.eax), (int)a.edx, a.ebx); }
static uint32_t __cdecl strcat_in(const WatcomArgs& a) { return (uint32_t)crt::strcat_(S(a.eax), S(a.edx)); }
static uint32_t __cdecl strchr_in(const WatcomArgs& a) { return (uint32_t)crt::strchr_(S(a.eax), (int)a.edx); }
static uint32_t __cdecl strcmp_in(const WatcomArgs& a) { return (uint32_t)crt::strcmp_(S(a.eax), S(a.edx)); }
static uint32_t __cdecl strcpy_in(const WatcomArgs& a) { return (uint32_t)crt::strcpy_(S(a.eax), S(a.edx)); }
static uint32_t __cdecl stricmp_in(const WatcomArgs& a) { return (uint32_t)crt::stricmp_(S(a.eax), S(a.edx)); }
static uint32_t __cdecl strlen_in(const WatcomArgs& a) { return crt::strlen_(S(a.eax)); }
static uint32_t __cdecl strncmp_in(const WatcomArgs& a) { return (uint32_t)crt::strncmp_(S(a.eax), S(a.edx), a.ebx); }
static uint32_t __cdecl strncpy_in(const WatcomArgs& a) { return (uint32_t)crt::strncpy_(S(a.eax), S(a.edx), a.ebx); }
static uint32_t __cdecl strnicmp_in(const WatcomArgs& a) { return (uint32_t)crt::strnicmp_(S(a.eax), S(a.edx), a.ebx); }
static uint32_t __cdecl strrchr_in(const WatcomArgs& a) { return (uint32_t)crt::strrchr_(S(a.eax), (int)a.edx); }
static uint32_t __cdecl strstr_in(const WatcomArgs& a) { return (uint32_t)crt::strstr_(S(a.eax), S(a.edx)); }
static uint32_t __cdecl strupr_in(const WatcomArgs& a) { return (uint32_t)crt::strupr_(S(a.eax)); }
static uint32_t __cdecl tolower_in(const WatcomArgs& a) { return (uint32_t)crt::tolower_((int)a.eax); }
static uint32_t __cdecl toupper_in(const WatcomArgs& a) { return (uint32_t)crt::toupper_((int)a.eax); }
static uint32_t __cdecl rand_in(const WatcomArgs&) { return (uint32_t)crt::rand_(); }
static uint32_t __cdecl srand_in(const WatcomArgs& a) { crt::srand_(a.eax); return 0; }
static uint32_t __cdecl qsort_in(const WatcomArgs& a) { crt::qsort_(P(a.eax), a.edx, a.ebx, a.ecx); return 0; }

// The footprints: exactly the memory each writes, measured from what it will write (never from the
// destination's old contents, which needn't be a string). The shadow check caps a region at 64 bytes.
static int fp_dst_n(const WatcomArgs& a, PortRegion* r, int) { r[0] = {P(a.eax), a.ebx}; return a.eax && a.ebx ? 1 : 0; }
static int fp_strcpy(const WatcomArgs& a, PortRegion* r, int) {
    r[0] = {P(a.eax), crt::strlen_(S(a.edx)) + 1};
    return a.eax ? 1 : 0;
}
static int fp_strcat(const WatcomArgs& a, PortRegion* r, int) {
    r[0] = {P(a.eax), crt::strlen_(S(a.eax)) + crt::strlen_(S(a.edx)) + 1};
    return a.eax ? 1 : 0;
}
static int fp_strupr(const WatcomArgs& a, PortRegion* r, int) {
    r[0] = {P(a.eax), crt::strlen_(S(a.eax)) + 1};
    return a.eax ? 1 : 0;
}
static int fp_itoa(const WatcomArgs& a, PortRegion* r, int) {
    char tmp[40];
    if (!a.edx || a.ebx < 2 || a.ebx > 36) return 0;
    r[0] = {P(a.edx), crt::strlen_(crt::itoa_((int)a.eax, tmp, (int)a.ebx)) + 1};
    return 1;
}
static int fp_qsort(const WatcomArgs& a, PortRegion* r, int) { r[0] = {P(a.eax), a.edx * a.ebx}; return a.eax ? 1 : 0; }

PORT_FN(abs, abs_in, 0, 0, 0, 0x85, 0xc0, 0x7d, 0x02, 0xf7)
PORT_FN(atoi, atoi_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x8a, 0x10)
PORT_FN(itoa, itoa_in, 0, fp_itoa, 0, 0x51, 0x89, 0xd1, 0x83, 0xfb)
PORT_FN(memcmp, memcmp_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x89, 0xd9)
PORT_FN(memcpy, memcpy_in, 0, fp_dst_n, 0, 0x51, 0x56, 0x57, 0x89, 0xd9)
PORT_FN(memmove, memmove_in, 0, fp_dst_n, 0, 0x51, 0x56, 0x57, 0x89, 0xd9)
PORT_FN(memset, memset_in, 0, fp_dst_n, 0, 0x50, 0x51, 0x88, 0xd6, 0xc1)
PORT_FN(strcat, strcat_in, 0, fp_strcat, 0, 0x51, 0x56, 0x57, 0x89, 0xd6)
PORT_FN(strchr, strchr_in, 0, 0, 0, 0x53, 0x88, 0xd3, 0x3a, 0x18)
PORT_FN(strcmp, strcmp_in, 0, 0, 0, 0x53, 0x51, 0x89, 0xc3, 0x39)
PORT_FN(strcpy, strcpy_in, 0, fp_strcpy, 0, 0x51, 0x50, 0x8a, 0x0a, 0x88)
PORT_FN(stricmp, stricmp_in, 0, 0, 0, 0x53, 0x51, 0x89, 0xc3, 0x8a)
PORT_FN(strlen, strlen_in, 0, 0, 0, 0x51, 0x57, 0x89, 0xc7, 0x06)
PORT_FN(strncmp, strncmp_in, 0, 0, 0, 0x51, 0x85, 0xdb, 0x75, 0x04)
PORT_FN(strncpy, strncpy_in, 0, fp_dst_n, 0, 0x51, 0x56, 0x89, 0xc6, 0xeb)
PORT_FN(strnicmp, strnicmp_in, 0, 0, 0, 0x51, 0x56, 0x89, 0xc1, 0x89)
PORT_FN(strrchr, strrchr_in, 0, 0, 0, 0x53, 0x51, 0x88, 0xd1, 0x31)
PORT_FN(strstr, strstr_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(strupr, strupr_in, 0, fp_strupr, 0, 0x53, 0x51, 0x52, 0x89, 0xc1)
PORT_FN(tolower, tolower_in, 0, 0, 0, 0x83, 0xf8, 0x41, 0x7c, 0x08)
PORT_FN(toupper, toupper_in, 0, 0, 0, 0x83, 0xf8, 0x61, 0x7c, 0x08)
PORT_FN(rand, rand_in, 0, 0, 0, 0x52, 0xe8, 0xf0, 0xff, 0xff)
PORT_FN(srand, srand_in, 0, 0, PORT_VOID, 0x52, 0x89, 0xc2, 0xe8, 0xca)
PORT_FN(qsort, qsort_in, 0, fp_qsort, PORT_VOID, 0x56, 0x57, 0x06, 0x0f, 0xa0)
