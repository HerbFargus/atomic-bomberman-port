// bmport -- stage 2.1e: the runtime's small helpers: number text, strdup/strncat/__stpcpy, getenv and
// the environment, delay, _bprintf, the thread-data and handle-table thunks, the fill and stack-probe
// helpers the compiler calls, qsort's median of three.
//
// A few take or keep registers C++ can't (qsort_swap's ESI/EDI, __STK and __GRO under __CHK) and stay
// inside the rewrites of their callers; one-to-three-byte routines (matherr, __NullRtn, the null hooks)
// are too short to take a hook.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
const char* const k_digits_utoa = (const char*)0x44ffbb;   // "0123456789abcdefghijklmnopqrstuvwxyz"
const char* const k_digits_utoa2 = (const char*)0x45103b;

// utoa (both copies): digits from the least significant, then reversed into the buffer
char* utoa_with(uint32_t v, char* buf, uint32_t radix, const char* digits) {
    char tmp[0x24];
    char* p = tmp;
    *p++ = 0;
    do {
        uint32_t q = v / radix;
        *p++ = digits[v % radix];
        v = q;
    } while (v);
    char* out = buf;
    do *out = *--p; while (*out++);
    return buf;
}
char* itoa_4510aa_(int32_t v, char* buf, uint32_t radix) {
    char* p = buf;
    uint32_t x = (uint32_t)v;
    if (radix == 10 && v < 0) { x = 0u - x; *p++ = '-'; }
    watcall(game::utoa_451060_addr, x, u(p), radix);
    return buf;
}
// the %X/%P copy of strupr: what it returns is toupper's last answer (or the string, if it's empty)
uint32_t strupr_450d0e_(char* s) {
    uint32_t r = u(s);
    for (; *s; s++) {
        r = watcall(game::toupper_addr, (uint8_t)*s);
        *s = (char)r;
    }
    return r;
}
char* stpcpy_(char* d, const char* s) {
    while ((*d = *s) != 0) { d++; s++; }
    return d;
}
char* strdup_(const char* s) {
    uint32_t n = (uint32_t)strlen(s) + 1;
    char* p = (char*)watcall(game::malloc_addr, n);
    if (p) memcpy(p, s, n);
    return p;
}
char* strncat_(char* d, const char* s, uint32_t n) {
    char* p = d + strlen(d);
    for (; n; n--) {
        char c = *s++;
        *p = c;
        if (!c) break;
        p++;
    }
    *p = 0;
    return d;
}

// getenv: "NAME=" in environ (0x45cc74), the name compared without case
const char* getenv_(const char* name) {
    const char** env = G(const char**, 0x45cc74);
    if (!env || !name) return 0;
    uint32_t n = (uint32_t)strlen(name);
    for (; *env; env++)
        if (!watcall(game::strnicmp_addr, u(*env), u(name), n) && (*env)[n] == '=') return *env + n + 1;
    return 0;
}
// __setenvp: environ from the OS's block (0x45c959): the strings copied into one block, the pointers and
// a NULL in another, and after them one flag byte per variable (0x45cc78), zeroed
void setenvp_() {
    if (G(uint32_t, 0x45cc74)) return;
    const char* block = G(const char*, 0x45c959);
    uint32_t count = 0;
    const char* p = block;
    while (*p) { while (*p++) {} count++; }
    uint32_t size = (uint32_t)(p - block);
    if (!size) size = 1;
    char* strings = (char*)watcall(game::malloc_addr, size);
    if (!strings) return;
    char** env = (char**)watcall(game::malloc_addr, count * 4 + 4 + count);
    if (!env) { watcall(game::free_addr, u(strings)); return; }
    G(char**, 0x45cc74) = env;
    uint32_t i = 0;
    for (p = block; *p; i++) {
        G(char**, 0x45cc74)[i] = strings;
        while ((*strings++ = *p++) != 0) {}
    }
    G(char**, 0x45cc74)[i] = 0;
    uint8_t* flags = (uint8_t*)&G(char**, 0x45cc74)[i + 1];
    G(uint8_t*, 0x45cc78) = flags;
    watcall(game::memset_addr, u(flags), 0, count);
}

// __STOSB: EDX's bytes from EAX for ECX bytes (aligning a byte at a time, the pattern turning as it
// goes; the tail writes DL, DH, DL); EAX is left where the tail starts
uint32_t stosb_(uint8_t* p, uint32_t pat, uint32_t n) {
    if (!n) return u(p);
    while (u(p) & 3) {
        *p++ = (uint8_t)pat;
        pat = (pat >> 8) | (pat << 24);
        if (!--n) return u(p);
    }
    p = (uint8_t*)watcall(game::__STOSD_addr, u(p), pat, 0, n >> 2);
    n &= 3;
    if (n) { p[0] = (uint8_t)pat; if (--n) { p[1] = (uint8_t)(pat >> 8); if (--n) p[2] = (uint8_t)pat; } }
    return u(p);
}
// __STOSD: EDX in ECX dwords from EAX; EAX is left after them
uint32_t stosd_(uint32_t* p, uint32_t pat, uint32_t n) {
    while (n--) *p++ = pat;
    return u(p);
}

// __GRO's touch, from this helper's own stack pointer down -- below everything live (a C++ loop starting at
// one of chk_'s locals wrote over chk_'s own saved registers; nothing reached __CHK until the network drivers)
#if defined(_MSC_VER)
__declspec(naked) void __stdcall gro_touch(uint32_t size) {
    __asm {
        push eax
        push ebx
        mov eax, [esp + 0xc]
        mov ebx, 0xfffffffc
    touch:
        mov [esp + ebx], ebx
        sub ebx, 0x1000
        sub eax, 0x1000
        jg touch
        pop ebx
        pop eax
        ret 4
    }
}
#else
// (GCC: the same instructions)
__attribute__((naked, noinline)) void __stdcall gro_touch(uint32_t) {
    __asm__ volatile(
        "push %eax\n\t"
        "push %ebx\n\t"
        "mov 0xc(%esp), %eax\n\t"
        "mov $0xfffffffc, %ebx\n"
        "1:\n\t"
        "mov %ebx, (%esp,%ebx)\n\t"
        "sub $0x1000, %ebx\n\t"
        "sub $0x1000, %eax\n\t"
        "jg 1b\n\t"
        "pop %ebx\n\t"
        "pop %eax\n\t"
        "ret $4");
}
#endif

// __CHK: the stack probe at a function's start (its size pushed): too little left above the thread's
// stack bottom is fatal; else the pages it will use are touched (gro_touch, as __GRO does)
uint32_t chk_(const WatcomArgs& a) {
    uint32_t size = a.stack[0];
    uint32_t esp = u(a.stack) - 4 - 8;              // ESP as __STK compares it (its return address and EAX pushed)
    if (size >= esp || esp - size <= *(uint32_t*)watcall(G(uint32_t, 0x45c630)))
        watcall(game::__fatal_runtime_error_addr, 0x45c590, 1);   // "Stack Overflow!"
    gro_touch(size);
    return a.eax;
}

// qsort_med3: the median of three elements by the comparator (EAX, EDX in; < 0, 0, > 0 out)
uint32_t med3_(uint32_t a, uint32_t b, uint32_t c, uint32_t cmp) {
    if ((int32_t)watcall(cmp, a, b) > 0) {
        if ((int32_t)watcall(cmp, a, c) <= 0) return a;
        return (int32_t)watcall(cmp, b, c) > 0 ? b : c;
    }
    if ((int32_t)watcall(cmp, a, c) >= 0) return a;
    return (int32_t)watcall(cmp, b, c) > 0 ? c : b;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(utoa) { return u(utoa_with(a.eax, (char*)a.edx, a.ebx, k_digits_utoa)); }
ADAPTER(utoa2) { return u(utoa_with(a.eax, (char*)a.edx, a.ebx, k_digits_utoa2)); }
ADAPTER(itoa2) { return u(itoa_4510aa_((int32_t)a.eax, (char*)a.edx, a.ebx)); }
ADAPTER(strupr2) { return strupr_450d0e_((char*)a.eax); }
ADAPTER(stpcpy) { return u(stpcpy_((char*)a.eax, (const char*)a.edx)); }
ADAPTER(strdup) { return u(strdup_((const char*)a.eax)); }
ADAPTER(strncat) { return u(strncat_((char*)a.eax, (const char*)a.edx, a.ebx)); }
ADAPTER(getenv) { return u(getenv_((const char*)a.eax)); }
ADAPTER(setenvp) { (void)a; setenvp_(); return 0; }
ADAPTER(delay) { ((void(__stdcall*)(uint32_t))game::Sleep_addr)(a.eax); return 0; }
ADAPTER(bprintf) {
    const uint32_t* ap = a.stack + 3;
    return watcall(game::_vbprintf_addr, a.stack[0], a.stack[1], a.stack[2], u(&ap));
}
ADAPTER(rand_state) { (void)a; return watcall(G(uint32_t, 0x45c630)) + 0xc; }
// stackavail: from ESP as the original sees it (its return address and EDX pushed); a stack grown past the
// recorded bottom moves the bottom
ADAPTER(stackavail) {
    uint32_t esp = u(a.stack) - 4 - 4;
    uint32_t limit;
#if defined(_MSC_VER)
    __asm mov eax, fs:[8]
    __asm mov limit, eax
#else
    limit = plat::os::stack_limit();                 // (Linux: no TEB; the same value, see plat.h)
#endif
    uint32_t* td = (uint32_t*)watcall(G(uint32_t, 0x45c630));
    if (limit > *td) return esp - limit;
    *(uint32_t*)watcall(G(uint32_t, 0x45c630)) = limit;
    return esp - *(uint32_t*)watcall(G(uint32_t, 0x45c630));
}
ADAPTER(register_tds) { uint32_t old = G(uint32_t, 0x45ca3c); G(uint32_t, 0x45ca3c) = old + a.eax; return old; }
ADAPTER(thunk_matherr) { return watcall(0x451181, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(thread_ptr) { (void)a; return G(uint32_t, 0x4a5e28); }
ADAPTER(alloc_posix_thunk) { return watcall(game::__allocPOSIXHandle_addr, a.eax); }
ADAPTER(free_posix_thunk) { return watcall(game::__freePOSIXHandle_addr, a.eax); }
ADAPTER(stosb) { return stosb_((uint8_t*)a.eax, a.edx, a.ecx); }
ADAPTER(stosd) { return stosd_((uint32_t*)a.eax, a.edx, a.ecx); }
ADAPTER(chk) { return chk_(a); }
ADAPTER(init_amblksiz) { (void)a; G(uint32_t, 0x45ca44) = 0x8000; return a.eax; }
ADAPTER(med3) { return med3_(a.eax, a.edx, a.ebx, a.ecx); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_utoa(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, 34}; return 1; }
static int fp_string(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, (uint32_t)strlen((char*)a.eax) + 1}; return 1; }
static int fp_stpcpy(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, (uint32_t)strlen((char*)a.edx) + 1}; return 1; }
static int fp_strncat(const WatcomArgs& a, PortRegion* r, int) {
    uint32_t at = (uint32_t)strlen((char*)a.eax), add = (uint32_t)strlen((char*)a.edx);
    r[0] = {(void*)a.eax, at + (add < a.ebx ? add : a.ebx) + 1};
    return 1;
}
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_bprintf(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.stack[0], a.stack[1]}; return 1; }
static int fp_stosb(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, a.ecx}; return 1; }
static int fp_stosd(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, a.ecx * 4}; return 1; }

PORT_FN(utoa, utoa_in, 0, fp_utoa, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(utoa_451060, utoa2_in, 0, fp_utoa, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(itoa_4510aa, itoa2_in, 0, fp_utoa, 0, 0x51, 0x89, 0xd1, 0x83, 0xfb)
PORT_FN(strupr_450d0e, strupr2_in, 0, fp_string, 0, 0x52, 0x89, 0xc2, 0x80, 0x3a)
PORT_FN(__stpcpy, stpcpy_in, 0, fp_stpcpy, 0, 0x53, 0x8a, 0x1a, 0x88, 0x18)
PORT_FN(strdup, strdup_in, 0, fp_heap, 0, 0x51, 0x52, 0x56, 0x57, 0x89)
PORT_FN(strncat, strncat_in, 0, fp_strncat, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(getenv, getenv_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(__setenvp, setenvp_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(delay, delay_in, 0, 0, PORT_VOID, 0x51, 0x52, 0x50, 0xe8, 0xce)
PORT_FN(_bprintf, bprintf_in, 0, fp_bprintf, PORT_CDECL, 0x53, 0x51, 0x52, 0x83, 0xec)
PORT_FN(__get_rand_state, rand_state_in, 0, 0, 0, 0xff, 0x15, 0x30, 0xc6, 0x45)
// (stackavail and __CHK answer from where the stack is: in a shadow check the original runs from deeper in
// the check's own frames, so they're checked by replays in new mode instead)
PORT_FN(stackavail, stackavail_in, 0, 0, PORT_NO_SHADOW, 0x52, 0x64, 0xa1, 0x08, 0x00)
PORT_FN(__RegisterThreadDataSize, register_tds_in, 0, 0, 0, 0x53, 0x52, 0x89, 0xc2, 0xa1)
PORT_FN(thunk_matherr, thunk_matherr_in, 0, 0, 0, 0xe9, 0x76, 0x00, 0x00, 0x00)
// (5 bytes that fall into __NullRtn: no shadow -- a whole-function copy would run off its end)
PORT_FN(__GetThreadPtr_single, thread_ptr_in, 0, 0, PORT_NO_SHADOW, 0xa1, 0x28, 0x5e, 0x4a, 0x00)
PORT_FN(__allocPOSIXHandle_thunk, alloc_posix_thunk_in, 0, fp_heap, 0, 0xe9, 0x1d, 0x2b, 0x00, 0x00)
PORT_FN(__freePOSIXHandle_thunk, free_posix_thunk_in, 0, fp_heap, PORT_VOID, 0xe9, 0x2d, 0x2c, 0x00, 0x00)
PORT_FN(__STOSB, stosb_in, 0, fp_stosb, 0, 0x09, 0xc9, 0x74, 0x2c, 0x38)
PORT_FN(__STOSD, stosd_in, 0, fp_stosd, 0, 0x09, 0xc9, 0x74, 0x67, 0xa8)
PORT_FN(__CHK, chk_in, 4, 0, PORT_NO_SHADOW, 0x87, 0x44, 0x24, 0x04, 0xe8)
PORT_FN(__init_amblksiz, init_amblksiz_in, 0, 0, 0, 0xc7, 0x05, 0x44, 0xca, 0x45)
PORT_FN(qsort_med3, med3_in, 0, 0, 0, 0x56, 0x57, 0x06, 0x0f, 0xa0)
