// bmport -- stage 2.1c: the game's memory manager (Interplay's memory.c, the one Fallout has).
//
// Every block gets a 4-byte header holding its size, and the bytes handed out are counted in a running
// total (0x45bd60) that must never go negative. The heap is reached through three replaceable procs
// (0x45bd64 malloc, 0x45bd68 realloc, 0x45bd6c free; the defaults call the runtime's), and errors go
// through a print callback (0x45bd5c) and then exit(1). The debug hooks are compiled out to stubs; the
// file/line arguments only reach the error messages.
//
// Calls out (the procs, the callback, the runtime's malloc/printf/vsprintf/exit/memset/strlen/strcpy)
// go through the game's addresses, so each piece stays switchable on its own.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <initializer_list>

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);   // rw_heap.cpp: every mini heap

namespace {

uint32_t& g_mem_total = G(uint32_t, 0x45bd60);
uint32_t& g_mem_print = G(uint32_t, 0x45bd5c);
uint32_t& g_proc_malloc = G(uint32_t, 0x45bd64);
uint32_t& g_proc_realloc = G(uint32_t, 0x45bd68);
uint32_t& g_proc_free = G(uint32_t, 0x45bd6c);
char* const g_mem_message = (char*)0x461698;          // where mem_print_error formats

const char* const k_fmt_s = (const char*)0x45969c;     // "%s"
const char* const k_fmt_alloc = (const char*)0x45969f; // "%s: Error allocating block of size %ld (%x), %s %d\n"
const char* const k_fmt_negative = (const char*)0x4596d3;   // "Total went negative!!!\n"
const char* const k_name_malloc = (const char*)0x4596eb;
const char* const k_name_calloc = (const char*)0x4596f2;
const char* const k_name_realloc = (const char*)0x4596f9;
const char* const k_fmt_null_free = (const char*)0x459701;  // "free: free of a null ptr, %s %d\n"
const char* const k_name_strdup = (const char*)0x459722;

inline uint32_t u(const void* p) { return (uint32_t)p; }

uint32_t print_error(const char* fmt, std::initializer_list<uint32_t> args) {
    uint32_t st[8] = {u(fmt)};
    int n = 1;
    for (uint32_t v : args) st[n++] = v;
    return cdecl_call(game::mem_print_error_addr, n, st);
}
[[noreturn]] void exit1() {
    watcall(game::exit_addr, 1);
    for (;;) {}
}

uint32_t mem_print_error_(const char* fmt, const uint32_t* args) {
    if (!g_mem_print) return 0;
    const uint32_t* ap = args;
    uint32_t n = watcall(game::vsprintf_addr, u(g_mem_message), u(fmt), u(&ap));
    watcall(g_mem_print, u(g_mem_message));
    return n;
}

[[noreturn]] void fatal_alloc_error_(const char* what, uint32_t size, uint32_t file, uint32_t line) {
    print_error(k_fmt_alloc, {u(what), size, size, file, line});
    exit1();
}
[[noreturn]] void fatal_alloc_error(const char* what, uint32_t size, uint32_t file, uint32_t line) {
    watcall(game::mem_fatal_alloc_error_addr, u(what), size, file, line);
    for (;;) {}
}

uint32_t check_total(int32_t total) {
    if (total < 0) {
        print_error(k_fmt_negative, {});
        exit1();
    }
    return 1;
}

uint8_t* internal_malloc(uint32_t size, uint32_t file, uint32_t line) {
    uint32_t* p = (uint32_t*)watcall(g_proc_malloc, size + 4);
    if (!p) fatal_alloc_error(k_name_malloc, size, file, line);
    g_mem_total += size;
    watcall(game::mem_check_total_addr, g_mem_total);
    *p = size;
    return (uint8_t*)(p + 1);
}

uint8_t* mem_malloc_(uint32_t size, uint32_t file, uint32_t line) {
    watcall(game::mem_stub_41848b_addr, file, line);
    return (uint8_t*)watcall(game::mem_internal_malloc_addr, size, file, line);
}

uint8_t* mem_calloc_(uint32_t count, uint32_t size, uint32_t file, uint32_t line) {
    watcall(game::mem_stub_41848b_addr, file, line);
    uint32_t* p = (uint32_t*)watcall(g_proc_malloc, count * size + 4);
    if (!p) fatal_alloc_error(k_name_calloc, count * size, file, line);
    g_mem_total += count * size;
    watcall(game::mem_check_total_addr, g_mem_total);
    *p = count * size;
    p++;
    watcall(game::memset_addr, u(p), 0, count * size);
    return (uint8_t*)p;
}

uint8_t* mem_realloc_(uint8_t* ptr, uint32_t size, uint32_t file, uint32_t line) {
    watcall(game::mem_stub_41848b_addr, file, line);
    g_mem_total -= *(uint32_t*)(ptr - 4);
    watcall(game::mem_check_total_addr, g_mem_total);
    uint32_t* p = (uint32_t*)watcall(g_proc_realloc, u(ptr - 4), size + 4);
    if (!p) fatal_alloc_error(k_name_realloc, size, file, line);
    g_mem_total += size;
    watcall(game::mem_check_total_addr, g_mem_total);
    *p = size;
    return (uint8_t*)(p + 1);
}

void mem_free_(uint8_t* ptr, uint32_t file, uint32_t line) {
    if (!ptr) {
        print_error(k_fmt_null_free, {file, line});
        exit1();
    }
    g_mem_total -= *(uint32_t*)(ptr - 4);
    watcall(game::mem_check_total_addr, g_mem_total);
    watcall(game::mem_stub_41848b_addr, file, line);
    watcall(g_proc_free, u(ptr - 4));
}

uint8_t* mem_strdup_(const char* s, uint32_t file, uint32_t line) {
    uint32_t n = watcall(game::strlen_addr, u(s));
    uint8_t* p = (uint8_t*)watcall(game::mem_malloc_addr, n + 1, file, line);
    if (!p) fatal_alloc_error(k_name_strdup, n + 1, file, line);
    watcall(game::strcpy_addr, u(p), u(s));
    return p;
}

// the adapters (Watcom: the arguments in EAX, EDX, EBX, ECX; what each leaves in EAX is its result)
uint32_t __cdecl default_print_error_in(const WatcomArgs& a) {
    uint32_t st[2] = {u(k_fmt_s), a.eax};
    return cdecl_call(game::printf_addr, 2, st);
}
uint32_t __cdecl set_print_error_func_in(const WatcomArgs& a) { return g_mem_print = a.eax; }
uint32_t __cdecl print_error_in(const WatcomArgs& a) { return mem_print_error_(*(const char**)a.stack, a.stack + 1); }
uint32_t __cdecl fatal_alloc_error_in(const WatcomArgs& a) { fatal_alloc_error_((const char*)a.eax, a.edx, a.ebx, a.ecx); }
uint32_t __cdecl default_malloc_in(const WatcomArgs& a) { return watcall(game::malloc_addr, a.eax); }
uint32_t __cdecl default_realloc_in(const WatcomArgs& a) { return watcall(game::realloc_addr, a.eax, a.edx); }
uint32_t __cdecl default_free_in(const WatcomArgs& a) { return watcall(game::free_addr, a.eax); }
uint32_t __cdecl check_total_in(const WatcomArgs& a) { return check_total((int32_t)a.eax); }
uint32_t __cdecl set_procs_in(const WatcomArgs& a) {
    g_proc_malloc = a.eax;
    g_proc_realloc = a.edx;
    g_proc_free = a.ebx;
    return a.ebx;
}
uint32_t __cdecl internal_malloc_in(const WatcomArgs& a) { return u(internal_malloc(a.eax, a.edx, a.ebx)); }
uint32_t __cdecl stub_eax_in(const WatcomArgs& a) { return a.eax; }      // the debug hooks: nothing, EAX as it was
uint32_t __cdecl stub_zero_in(const WatcomArgs&) { return 0; }
uint32_t __cdecl malloc_in(const WatcomArgs& a) { return u(mem_malloc_(a.eax, a.edx, a.ebx)); }
uint32_t __cdecl calloc_in(const WatcomArgs& a) { return u(mem_calloc_(a.eax, a.edx, a.ebx, a.ecx)); }
uint32_t __cdecl realloc_in(const WatcomArgs& a) { return u(mem_realloc_((uint8_t*)a.eax, a.edx, a.ebx, a.ecx)); }
uint32_t __cdecl free_in(const WatcomArgs& a) { mem_free_((uint8_t*)a.eax, a.edx, a.ebx); return 0; }
uint32_t __cdecl strdup_in(const WatcomArgs& a) { return u(mem_strdup_((const char*)a.eax, a.edx, a.ebx)); }
uint32_t __cdecl get_total_in(const WatcomArgs&) { return g_mem_total; }

}  // namespace

// The printing and exiting ones have outside effects; the allocating ones change the heap (its footprint).
PORT_FN(mem_default_print_error, default_print_error_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(mem_set_print_error_func, set_print_error_func_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(mem_print_error, print_error_in, 0, 0, PORT_CDECL | PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(mem_fatal_alloc_error, fatal_alloc_error_in, 0, 0, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(mem_default_malloc, default_malloc_in, 0, heap_footprint, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(mem_default_realloc, default_realloc_in, 0, heap_footprint, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(mem_default_free, default_free_in, 0, heap_footprint, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(mem_check_total, check_total_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(mem_set_procs, set_procs_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(mem_internal_malloc, internal_malloc_in, 0, heap_footprint, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(mem_stub_41848b, stub_eax_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(mem_stub_4184a6, stub_eax_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(mem_stub_4184bb, stub_eax_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(mem_malloc, malloc_in, 0, heap_footprint, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(mem_calloc, calloc_in, 0, heap_footprint, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(mem_realloc, realloc_in, 0, heap_footprint, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(mem_free, free_in, 0, heap_footprint, PORT_VOID, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(mem_strdup, strdup_in, 0, heap_footprint, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(mem_get_total, get_total_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(mem_stub_418735, stub_zero_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(mem_stub_418756, stub_zero_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
