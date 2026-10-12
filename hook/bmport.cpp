// bmport -- milestone M0's proof of concept.
//
// A proxy DINPUT.dll: BM95.EXE imports one function from it (DirectInputCreateA), and Windows looks in
// the game's own folder before the system one, so a DLL of that name there loads with the game --
// BM95.EXE itself is never modified. The one export forwards to the real DirectInput; on load, the DLL
// replaces a real game function with new C++.
//
// The function is the arena cell lookup (0x425fb9, in map.c's neighbourhood): the cell value at
// column x, row y of the arena grid, or 1 (solid) off the grid. Players, bombs, flames and the AI all
// ask it. The C++ below behaves exactly like the original and counts its calls in bmport.log.
//
// Watcom's register convention: arguments in EAX, EDX, EBX, ECX, then the stack (callee pops); the
// result in EAX. A function may clobber the registers it took arguments in, and must preserve every
// other register. MSVC code clobbers ECX and EDX, so each replaced function is entered through a naked
// thunk that keeps them.
//
// Safety: nothing is patched unless the host is the known BM95.EXE (by PE timestamp) and the function
// starts with exactly the bytes it should. Otherwise it logs why and stays out of the way.
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// ---- the one export, forwarded -------------------------------------------------------------------
typedef HRESULT(WINAPI* DirectInputCreateA_t)(HINSTANCE, DWORD, void**, void*);
static HMODULE g_real_dinput;

extern "C" HRESULT WINAPI DirectInputCreateA(HINSTANCE inst, DWORD version, void** out, void* outer) {
    if (!g_real_dinput) {
        char path[MAX_PATH];
        GetSystemDirectoryA(path, MAX_PATH);             // WOW64 redirects this to SysWOW64 for us
        lstrcatA(path, "\\dinput.dll");
        g_real_dinput = LoadLibraryA(path);
    }
    DirectInputCreateA_t real = g_real_dinput ? (DirectInputCreateA_t)GetProcAddress(g_real_dinput, "DirectInputCreateA") : 0;
    return real ? real(inst, version, out, outer) : E_FAIL;
}

// ---- logging -------------------------------------------------------------------------------------
static FILE* g_log;
static void logf(const char* fmt, ...) {
    if (!g_log) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(g_log, "%02d:%02d:%02d.%03d  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fputc('\n', g_log); fflush(g_log);
}

// ---- the game ------------------------------------------------------------------------------------
static const uint32_t k_timestamp = 0x33c6e80c;           // BM95.EXE, Atomic Bomberman (USA) 1.0

#define G(type, addr) (*(type*)(addr))
#define arena_w     G(int, 0x4648ac)                       // grid columns (also the row stride)
#define arena_h     G(int, 0x4648b4)                       // grid rows
#define arena_cells G(int*, 0x46222c)                      // arena_w * arena_h cells, row-major

static volatile LONG g_calls, g_off_grid;

// The arena cell lookup, rewritten.
static int __cdecl map_cell(int x, int y) {
    LONG n = InterlockedIncrement(&g_calls);
    if (n == 1) logf("first call to the new cell lookup: (%d,%d) on a %dx%d grid", x, y, arena_w, arena_h);
    if ((n & 0xfffff) == 0) logf("%ld cell lookups so far (%ld off the grid)", n, g_off_grid);
    if (x < 0 || x >= arena_w || y < 0 || y >= arena_h) {
        InterlockedIncrement(&g_off_grid);
        return 1;
    }
    return arena_cells[y * arena_w + x];
}

// Watcom (x in EAX, y in EDX) -> map_cell; keeps ECX and EDX, which MSVC code may clobber.
static __declspec(naked) void map_cell_thunk() {
    __asm {
        push ecx
        push edx
        push edx
        push eax
        call map_cell
        add esp, 8
        pop edx
        pop ecx
        ret
    }
}

// ---- hooking -------------------------------------------------------------------------------------
static bool jmp_hook(uint32_t at, const uint8_t* expect, size_t n, void* to, const char* what) {
    if (memcmp((void*)at, expect, n) != 0) {
        logf("NOT hooking %s at %08x: its first bytes aren't the expected ones", what, at);
        return false;
    }
    uint8_t* p = (uint8_t*)at;
    DWORD old;
    VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old);
    p[0] = 0xE9;
    *(int32_t*)(p + 1) = (int32_t)((uint8_t*)to - (p + 5));
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    logf("hooked %s at %08x", what, at);
    return true;
}

static void install() {
    uint8_t* base = (uint8_t*)GetModuleHandleA(0);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    if ((uint32_t)base != 0x400000 || nt->FileHeader.TimeDateStamp != k_timestamp) {
        logf("host is not the known BM95.EXE (timestamp %08x, base %p): nothing patched",
             nt->FileHeader.TimeDateStamp, base);
        return;
    }
    logf("host is BM95.EXE 1.0 (timestamp %08x)", k_timestamp);
    // push ebx; push ecx; push esi; push edi; push ebp; mov ebp,esp; sub esp,0xc
    static const uint8_t cell_prologue[] = {0x53, 0x51, 0x56, 0x57, 0x55, 0x89, 0xe5, 0x81, 0xec, 0x0c, 0, 0, 0};
    jmp_hook(0x425fb9, cell_prologue, sizeof cell_prologue, (void*)map_cell_thunk, "the arena cell lookup");
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        char path[MAX_PATH];
        GetModuleFileNameA(0, path, MAX_PATH);
        if (char* slash = strrchr(path, '\\')) strcpy(slash + 1, "bmport.log");
        g_log = fopen(path, "w");
        install();
    } else if (reason == DLL_PROCESS_DETACH) {
        logf("exit: %ld cell lookups through the new code (%ld off the grid)", g_calls, g_off_grid);
        if (g_log) fclose(g_log);
    }
    return TRUE;
}
