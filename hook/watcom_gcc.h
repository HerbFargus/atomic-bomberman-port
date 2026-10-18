// bmport -- watcom.h's helpers for the Linux build (GCC, i386; AT&T syntax). Included by watcom.h when the compiler
// isn't MSVC. Each does what its MSVC block in watcom.h does, with the same registers:
//
//   watcall          EAX, EDX, EBX, ECX loaded, the function called; the result in EAX. The callee may clobber the
//                    four (as Watcom allows a function the registers it took arguments in) and keeps ESI, EDI, EBP.
//   watcall_stack    n words pushed last to first, then the same; the callee pops them.
//   cdecl_call(_eax) n words pushed last to first (EAX loaded for the _eax one), the function called, the words
//                    popped by the caller (LEA from EBX, which a __cdecl callee keeps, as in the MSVC block).
//   WATCOM_ENTRY     the thunk: [eax, edx, ebx, ecx, &stack args] built on the stack, ECX and EDX saved, the adapter
//                    called with &WatcomArgs, EDX and ECX restored, `ret pops`.
//   WATCOM_SHADOW_ENTRY (port.h) the same, handing port_shadow_entry the PortFn too.
//
// Two differences, neither visible to the code called or calling:
//   - GCC's i386 ABI keeps ESP 16-byte aligned at calls, the game's code (and MSVC's) 4: the thunks align it before
//     they call into C++ and put it back after (through EBP, which they save).
//   - GCC addresses a function's locals from ESP, which the pushes move: the callers that push hand the assembly one
//     block of operands in ESI and keep its address in EBP (saved and restored around the call; the callee keeps it).
#pragma once
#include <stdint.h>

struct WatcomCallBlock { uint32_t fn, n; const uint32_t* args; uint32_t a, d, b, c; };

// ---- calling the original code -------------------------------------------------------------------
static __attribute__((noinline)) uint32_t watcall(uint32_t fn, uint32_t a = 0, uint32_t d = 0, uint32_t b = 0,
                                                  uint32_t c = 0) {
    __asm__ volatile("call *%4" : "+a"(a), "+d"(d), "+b"(b), "+c"(c) : "rm"(fn) : "memory", "cc");
    return a;
}

static __attribute__((noinline)) uint32_t watcall_stack(uint32_t fn, int n, const uint32_t* args, uint32_t a,
                                                        uint32_t d, uint32_t b, uint32_t c) {
    WatcomCallBlock blk = {fn, (uint32_t)n, args, a, d, b, c};
    const WatcomCallBlock* p = &blk;
    uint32_t r;
    __asm__ volatile(
        "push %%ebp\n\t"
        "mov %%esi, %%ebp\n\t"
        "mov 4(%%ebp), %%edi\n\t"            // n
        "mov 8(%%ebp), %%esi\n"              // args
        "1:\n\t"
        "test %%edi, %%edi\n\t"
        "jz 2f\n\t"
        "dec %%edi\n\t"
        "pushl (%%esi,%%edi,4)\n\t"
        "jmp 1b\n"
        "2:\n\t"
        "mov 12(%%ebp), %%eax\n\t"
        "mov 16(%%ebp), %%edx\n\t"
        "mov 20(%%ebp), %%ebx\n\t"
        "mov 24(%%ebp), %%ecx\n\t"
        "call *(%%ebp)\n\t"                  // (it pops the stack arguments)
        "pop %%ebp"
        : "=a"(r), "+S"(p)
        :
        : "edx", "ebx", "ecx", "edi", "memory", "cc");
    return r;
}

// ---- entering C++ from the original code ---------------------------------------------------------
#define WATCOM_ENTRY(thunk, impl, pops)                                                                      \
    static __attribute__((naked, used)) void thunk() {                                                       \
        __asm__ volatile(                                                                                    \
            "push %%ecx\n\t"                   /* saved ECX                      */                          \
            "push %%edx\n\t"                   /* saved EDX                      */                          \
            "lea 12(%%esp), %%edx\n\t"         /* the caller's stack arguments   */                          \
            "push %%edx\n\t"                   /* WatcomArgs.stack               */                          \
            "push %%ecx\n\t"                   /* WatcomArgs.ecx                 */                          \
            "push %%ebx\n\t"                   /* WatcomArgs.ebx                 */                          \
            "pushl 12(%%esp)\n\t"              /* WatcomArgs.edx (the saved one) */                          \
            "push %%eax\n\t"                   /* WatcomArgs.eax                 */                          \
            "mov %%esp, %%eax\n\t"             /* &WatcomArgs                    */                          \
            "push %%ebp\n\t"                                                                                 \
            "mov %%esp, %%ebp\n\t"                                                                           \
            "and $-16, %%esp\n\t"              /* aligned for the C++            */                          \
            "sub $12, %%esp\n\t"                                                                             \
            "push %%eax\n\t"                                                                                 \
            "call %P0\n\t"                                                                                   \
            "mov %%ebp, %%esp\n\t"                                                                           \
            "pop %%ebp\n\t"                                                                                  \
            "add $20, %%esp\n\t"                                                                             \
            "pop %%edx\n\t"                                                                                  \
            "pop %%ecx\n\t"                                                                                  \
            "ret $%c1"                                                                                       \
            : : "i"(impl), "i"(pops));                                                                       \
    }

// port.h's shadow thunk (port_shadow_entry is declared there before any use)
#define WATCOM_SHADOW_ENTRY(thunk, portfn, pops)                                                             \
    static __attribute__((naked, used)) void thunk() {                                                       \
        __asm__ volatile(                                                                                    \
            "push %%ecx\n\t"                                                                                 \
            "push %%edx\n\t"                                                                                 \
            "lea 12(%%esp), %%edx\n\t"                                                                       \
            "push %%edx\n\t"                                                                                 \
            "push %%ecx\n\t"                                                                                 \
            "push %%ebx\n\t"                                                                                 \
            "pushl 12(%%esp)\n\t"                                                                            \
            "push %%eax\n\t"                                                                                 \
            "mov %%esp, %%eax\n\t"                                                                           \
            "push %%ebp\n\t"                                                                                 \
            "mov %%esp, %%ebp\n\t"                                                                           \
            "and $-16, %%esp\n\t"                                                                            \
            "sub $8, %%esp\n\t"                                                                              \
            "pushl %1\n\t"                     /* the PortFn                     */                          \
            "push %%eax\n\t"                   /* &WatcomArgs                    */                          \
            "call %P0\n\t"                                                                                   \
            "mov %%ebp, %%esp\n\t"                                                                           \
            "pop %%ebp\n\t"                                                                                  \
            "add $20, %%esp\n\t"                                                                             \
            "pop %%edx\n\t"                                                                                  \
            "pop %%ecx\n\t"                                                                                  \
            "ret $%c2"                                                                                       \
            : : "i"(port_shadow_entry), "i"(&portfn), "i"(pops));                                            \
    }

// ---- calling __cdecl originals -------------------------------------------------------------------
static __attribute__((noinline)) uint32_t cdecl_call_eax(uint32_t fn, int n, const uint32_t* args, uint32_t eax_in) {
    WatcomCallBlock blk = {fn, (uint32_t)n, args, eax_in, 0, 0, 0};
    const WatcomCallBlock* p = &blk;
    uint32_t r;
    __asm__ volatile(
        "push %%ebp\n\t"
        "mov %%esi, %%ebp\n\t"
        "mov 4(%%ebp), %%edi\n\t"
        "mov 8(%%ebp), %%esi\n\t"
        "mov %%edi, %%ebx\n"
        "1:\n\t"
        "test %%edi, %%edi\n\t"
        "jz 2f\n\t"
        "dec %%edi\n\t"
        "pushl (%%esi,%%edi,4)\n\t"
        "jmp 1b\n"
        "2:\n\t"
        "mov 12(%%ebp), %%eax\n\t"
        "call *(%%ebp)\n\t"
        "lea (%%esp,%%ebx,4), %%esp\n\t"
        "pop %%ebp"
        : "=a"(r), "+S"(p)
        :
        : "edx", "ebx", "ecx", "edi", "memory", "cc");
    return r;
}
static __attribute__((noinline)) uint32_t cdecl_call(uint32_t fn, int n, const uint32_t* args) {
    WatcomCallBlock blk = {fn, (uint32_t)n, args, 0, 0, 0, 0};
    const WatcomCallBlock* p = &blk;
    uint32_t r;
    __asm__ volatile(
        "push %%ebp\n\t"
        "mov %%esi, %%ebp\n\t"
        "mov 4(%%ebp), %%edi\n\t"
        "mov 8(%%ebp), %%esi\n\t"
        "mov %%edi, %%ebx\n"
        "1:\n\t"
        "test %%edi, %%edi\n\t"
        "jz 2f\n\t"
        "dec %%edi\n\t"
        "pushl (%%esi,%%edi,4)\n\t"
        "jmp 1b\n"
        "2:\n\t"
        "call *(%%ebp)\n\t"
        "lea (%%esp,%%ebx,4), %%esp\n\t"
        "pop %%ebp"
        : "=a"(r), "+S"(p)
        :
        : "edx", "ebx", "ecx", "edi", "memory", "cc");
    return r;
}
