// bmport -- the per-function switch: every rewrite registered once, run as `new`, `original` or `shadow`.
//
//   PORT_FN(map_cell, map_cell_in, 0, 0, 0,  0x53, 0x51, 0x56, 0x57, 0x55)
//           name      adapter      pops footprint flags  the original's first bytes (at least 5): checked
//                                                        before they're replaced (tools/prologue.py prints them)
//
// `name` must be the function's name in game_api.h (its address is game::<name>_addr). The adapter has
// the uniform signature (`uint32_t adapter(const WatcomArgs&)`, watcom.h).
//
// Modes, from [port] in bmport.ini: default=new|original|shadow, and <name>=... per function.
//   new       the rewrite runs (jumped to from the original's first bytes)
//   original  nothing is hooked
//   shadow    every call (or every Nth: <name>_every=N, default shadow_every=N) runs both. The game's
//             static data (0x458000-0x4a6200) and the function's footprint are saved; the original runs
//             (a relocated whole copy of it, port.cpp); its results are kept; the start is restored; the rewrite runs;
//             everything is compared, byte for byte, and the return value; then the original's results
//             are put back, so the game always carries on as the original would. A mismatch is logged
//             with the nearest named global (game_globals.inc). Calls that aren't sampled, and calls
//             made inside another shadow check, run the original.
//
// The footprint (optional) lists memory outside the static data the function may write, from its
// arguments (out-pointers, heap records): `int fp(const WatcomArgs&, PortRegion* out, int max)`.
//
// Flags: PORT_CDECL for __cdecl (varargs) functions. PORT_NO_SHADOW for functions with outside effects that can't run twice (I/O, messages, the
// tickers); they can only be `new` or `original`, and the session replay is their check. PORT_VOID when
// the return value means nothing (EAX left over), so it isn't compared.
#pragma once
#include "watcom.h"

struct PortRegion { void* p; uint32_t n; };
typedef int (*PortFootprint)(const WatcomArgs&, PortRegion* out, int max);

enum { PORT_NO_SHADOW = 1, PORT_VOID = 2, PORT_CDECL = 4, PORT_ASM = 8 };
// PORT_CDECL: a __cdecl function (Watcom's varargs ones): everything on the stack, the caller pops (pops = 0).
// Its shadow check passes the original k_cdecl_words of the caller's stack, enough for any of its formats.
static const int k_cdecl_words = 32;

struct PortFn {
    const char* name;
    uint32_t addr;
    const uint8_t* prologue;
    int prologue_len;
    void* thunk_new;               // enters the adapter (WATCOM_ENTRY)
    void* thunk_shadow;            // enters port_shadow_entry with this PortFn
    WatcomImpl impl;
    int pops;
    PortFootprint footprint;
    uint32_t flags;
    // set at install / while running
    int mode;                      // 0 original, 1 new, 2 shadow
    uint32_t every;
    void* trampoline;              // the original's first bytes, then a jump back into it
    uint64_t calls, checked, mismatches;
    PortFn* next;
};

void port_register(PortFn* f);
void port_install_all();
void port_report();
int port_mode(const char* name);      // 0 original, 1 new, 2 shadow, -1 none
extern "C" uint32_t __cdecl port_shadow_entry(const WatcomArgs& a, PortFn* f);

// The shadow thunk: like WATCOM_ENTRY, but it hands port_shadow_entry this function's PortFn too.
#if defined(_MSC_VER)   // (GCC: watcom_gcc.h)
#define WATCOM_SHADOW_ENTRY(thunk, portfn, pops)                                                             \
    static __declspec(naked) void thunk() {                                                                  \
        __asm push ecx                                                                                       \
        __asm push edx                                                                                       \
        __asm lea edx, [esp + 12]                                                                            \
        __asm push edx                                                                                       \
        __asm push ecx                                                                                       \
        __asm push ebx                                                                                       \
        __asm push dword ptr [esp + 12]                                                                      \
        __asm push eax                                                                                       \
        __asm mov eax, esp                                                                                   \
        __asm push offset portfn                                                                             \
        __asm push eax                                                                                       \
        __asm call port_shadow_entry                                                                         \
        __asm add esp, 28                                                                                    \
        __asm pop edx                                                                                        \
        __asm pop ecx                                                                                        \
        __asm ret pops                                                                                       \
    }
#endif

#define PORT_FN(name, adapter, pops, footprint, flags, ...)                                                  \
    static const uint8_t name##_prologue[] = {__VA_ARGS__};                                                 \
    extern PortFn name##_port;                                                                               \
    WATCOM_ENTRY(name##_thunk_new, adapter, pops)                                                            \
    WATCOM_SHADOW_ENTRY(name##_thunk_shadow, name##_port, pops)                                              \
    PortFn name##_port = {#name, game::name##_addr, name##_prologue, (int)sizeof name##_prologue,            \
                          (void*)name##_thunk_new, (void*)name##_thunk_shadow, adapter, pops, footprint, flags}; \
    static struct name##_registrar { name##_registrar() { port_register(&name##_port); } } name##_registrar_;

// PORT_ASM(name, addr, symbol, the original's first bytes...): a rewrite written in assembly (the x87 maths,
// hook/x87_*.asm): the original's first bytes jump straight to `symbol`, which takes the original's
// registers, stack and FPU stack as they are. No adapter, so `new` or `original` only (the fuzz program and
// the session replay are its check). `addr` is given, since some of these have no name in game_api.h.
#define PORT_ASM(name, addr, symbol, ...)                                                                        extern "C" void symbol();                                                                                    static const uint8_t name##_prologue[] = {__VA_ARGS__};                                                     PortFn name##_port = {#name, addr, name##_prologue, (int)sizeof name##_prologue, (void*)symbol, 0, 0, 0,                           0, PORT_NO_SHADOW | PORT_ASM};                                                         static struct name##_registrar { name##_registrar() { port_register(&name##_port); } } name##_registrar_;
