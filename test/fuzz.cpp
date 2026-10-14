// fuzz -- run each rewrite against its original on random inputs, outside the game.
//
//   fuzz.exe [path\to\BM95.EXE] [target ...] [-n iterations] [-seed s]
//
// BM95.EXE is mapped at its own address (0x400000) in this process: headers and sections copied, the .bss
// zeroed, and every import slot pointed at a trap naming the import, so a function that reaches the
// outside world is reported instead of run. Windows maps system files at 0x400000 before a program
// starts, so fuzz.exe starts a copy of itself suspended, reserves 0x400000-0x500000 in it first, and lets
// the copy do the work.
//
// The rewrites are the same rw_*.cpp files the DLL builds, found through their PORT_FN registrations.
// Each target has an input generator (fuzz_targets.cpp). Each case runs the original, keeps its results,
// goes back to the start, runs the rewrite, and compares the static data (0x458000-0x4a6200), the case's
// footprint and the return value. The static data is compared only where something wrote (Windows'
// write-watch on the mapping). Exit code 0 when every target matched, 1 otherwise.
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include "../hook/port.h"
#include "fuzz.h"

static const uint32_t k_base = 0x400000, k_static_lo = 0x458000, k_static_hi = 0x4a6200;
static const uint32_t k_page = 0x1000;
static const uint32_t k_watch_lo = k_static_lo, k_watch_hi = (k_static_hi + k_page - 1) & ~(k_page - 1);

// ---- mapping BM95.EXE --------------------------------------------------------------------------------
// A trapped import raises this exception; the runs catch it and any fault the same way.
static const DWORD k_trap_code = 0xE0F00001;
static char g_trap_name[160];
static std::vector<std::string> g_import_names;

extern "C" void __cdecl trap_import(int idx) {
    sprintf(g_trap_name, "the import %s", idx >= 0 && idx < (int)g_import_names.size() ? g_import_names[idx].c_str() : "?");
    RaiseException(k_trap_code, 0, 0, 0);
}

// ---- the OS's memory, made up -------------------------------------------------------------------------
// VirtualAlloc and VirtualFree aren't trapped: both sides get the same answers from a 1 MB arena of
// 16 KB slots, lowest fit first, zeroed when handed out. The arena and its slot table are a case's
// regions (fuzz_vm_regions), so they are compared and put back like the rest of its memory.
static const uint32_t k_vm_slot = 0x4000, k_vm_slots = 64;
static uint8_t* g_vm_arena;
static FuzzVm g_vm;

static void* __stdcall fake_VirtualAlloc(void* addr, uint32_t size, uint32_t, uint32_t) {
    if (addr || !size) return 0;
    uint32_t n = (size + k_vm_slot - 1) / k_vm_slot;
    for (uint32_t i = 0; i + n <= k_vm_slots; i++) {
        uint32_t k = 0;
        while (k < n && !g_vm.owner[i + k]) k++;
        if (k < n) { i += k; continue; }
        for (k = 0; k < n; k++) g_vm.owner[i + k] = (uint8_t)(i + 1);
        memset(g_vm_arena + i * k_vm_slot, 0, n * k_vm_slot);
        return g_vm_arena + i * k_vm_slot;
    }
    return 0;
}
static int __stdcall fake_VirtualFree(void* addr, uint32_t size, uint32_t type) {
    uint32_t off = (uint32_t)((uint8_t*)addr - g_vm_arena);
    if (type != MEM_RELEASE || size || off % k_vm_slot || off / k_vm_slot >= k_vm_slots) return 0;
    uint32_t i = off / k_vm_slot;
    if (g_vm.owner[i] != i + 1) return 0;
    for (uint32_t k = i; k < k_vm_slots && g_vm.owner[k] == i + 1; k++) {
        g_vm.owner[k] = 0;
        memset(g_vm_arena + k * k_vm_slot, 0xdd, k_vm_slot);
    }
    return 1;
}
void fuzz_vm_reset() {
    if (!g_vm_arena) g_vm_arena = (uint8_t*)VirtualAlloc(0, k_vm_slot * k_vm_slots, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    memset(&g_vm, 0, sizeof g_vm);
    memset(g_vm_arena, 0xdd, k_vm_slot * k_vm_slots);
}
void fuzz_vm_regions(FuzzCase& c) {
    c.regions.push_back({g_vm_arena, k_vm_slot * k_vm_slots});
    c.region_names.push_back("the heap's memory");
    c.regions.push_back({&g_vm, sizeof g_vm});
    c.region_names.push_back("the OS's allocations");
}
// an original, called directly (a generator's setup)
static PortFn* find(const char* name);
uint32_t fuzz_original(const char* name, uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    static bool trace = GetEnvironmentVariableA("FUZZ_TRACE_SETUP", 0, 0) != 0;
    if (trace) fprintf(stderr, "  setup: %s(0x%x, 0x%x, 0x%x, 0x%x)", name, eax, edx, ebx, ecx);
    uint32_t r = watcall(find(name)->addr, eax, edx, ebx, ecx);
    if (trace) fprintf(stderr, " = 0x%x\n", r);
    return r;
}

static bool map_exe(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) { printf("can't open %s\n", path); return false; }
    std::vector<uint8_t> d;
    fseek(f, 0, SEEK_END); d.resize(ftell(f)); fseek(f, 0, SEEK_SET);
    fread(d.data(), 1, d.size(), f); fclose(f);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(d.data() + ((IMAGE_DOS_HEADER*)d.data())->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != 0x33c6e80c) { printf("%s isn't BM95.EXE 1.0\n", path); return false; }
    uint32_t size = nt->OptionalHeader.SizeOfImage;
    // the parent reserved it; again here with write-watch, so the static data can be compared page by page
    VirtualFree((void*)k_base, 0, MEM_RELEASE);
    uint8_t* base = (uint8_t*)VirtualAlloc((void*)k_base, size, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH,
                                           PAGE_EXECUTE_READWRITE);
    if (base != (uint8_t*)k_base) {
        MEMORY_BASIC_INFORMATION mi;
        for (uint32_t q = k_base; q < k_base + size; q = (uint32_t)mi.BaseAddress + mi.RegionSize) {
            if (!VirtualQuery((void*)q, &mi, sizeof mi)) break;
            printf("  0x%08x +0x%06x state %lx type %lx alloc base %p\n", (unsigned)mi.BaseAddress, (unsigned)mi.RegionSize,
                   mi.State, mi.Type, mi.AllocationBase);
        }
        printf("0x%x isn't free in this process (error %lu)\n", k_base, GetLastError());
        return false;
    }
    memcpy(base, d.data(), nt->OptionalHeader.SizeOfHeaders);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (s[i].SizeOfRawData) memcpy(base + s[i].VirtualAddress, d.data() + s[i].PointerToRawData, s[i].SizeOfRawData);
    // every import slot -> its own stub: mov eax, idx; push eax; call trap_import
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    uint8_t* stubs = (uint8_t*)VirtualAlloc(0, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    uint8_t* sp = stubs;
    for (IMAGE_IMPORT_DESCRIPTOR* id = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); id->Name; id++) {
        IMAGE_THUNK_DATA* names = (IMAGE_THUNK_DATA*)(base + (id->OriginalFirstThunk ? id->OriginalFirstThunk : id->FirstThunk));
        IMAGE_THUNK_DATA* slots = (IMAGE_THUNK_DATA*)(base + id->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            char nm[128];
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) sprintf(nm, "%s!#%u", (char*)base + id->Name, (unsigned)IMAGE_ORDINAL(names->u1.Ordinal));
            else sprintf(nm, "%s!%s", (char*)base + id->Name, (char*)((IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData))->Name);
            int idx = (int)g_import_names.size();
            g_import_names.push_back(nm);
            sp[0] = 0xB8; *(int32_t*)(sp + 1) = idx;                                       // mov eax, idx
            sp[5] = 0x50;                                                                   // push eax
            sp[6] = 0xE8; *(int32_t*)(sp + 7) = (int32_t)((uint8_t*)trap_import - (sp + 11)); // call trap_import
            slots->u1.Function = (DWORD)(uintptr_t)sp;
            const char* bang = strrchr(nm, '!');
            if (bang && !strcmp(bang, "!VirtualAlloc")) slots->u1.Function = (DWORD)(uintptr_t)fake_VirtualAlloc;
            if (bang && !strcmp(bang, "!VirtualFree")) slots->u1.Function = (DWORD)(uintptr_t)fake_VirtualFree;
            sp += 16;
        }
    }
    // Game functions that are outside effects themselves, trapped at their first byte like an import:
    // exit (its runtime teardown also unhooks the SEH chain the runs depend on) and printf (stdio isn't
    // set up here).
    static const struct { uint32_t addr; const char* name; } k_trapped[] = {{0x44c98b, "exit"}, {0x4528a6, "printf"}};
    for (const auto& t : k_trapped) {
        int idx = (int)g_import_names.size();
        g_import_names.push_back(std::string("the game's ") + t.name);
        sp[0] = 0xB8; *(int32_t*)(sp + 1) = idx;
        sp[5] = 0x50;
        sp[6] = 0xE8; *(int32_t*)(sp + 7) = (int32_t)((uint8_t*)trap_import - (sp + 11));
        uint8_t* fn = (uint8_t*)t.addr;
        fn[0] = 0xE9; *(int32_t*)(fn + 1) = (int32_t)(sp - (fn + 5));                    // jmp to the stub
        sp += 16;
    }
    printf("mapped %s at 0x%x (%u bytes, %zu imports trapped)\n", path, k_base, size, g_import_names.size());
    return true;
}

// ---- the registry (port.h's, without hooking) -------------------------------------------------------
static PortFn* g_fns;
void port_register(PortFn* f) { f->next = g_fns; g_fns = f; }
static PortFn* find(const char* name) {
    for (PortFn* f = g_fns; f; f = f->next) if (!strcmp(f->name, name)) return f;
    return 0;
}

// ---- the static data, page by page ------------------------------------------------------------------
// g_ref is kept equal to memory at each case's start.
static std::vector<uint8_t> g_ref;

static std::vector<uint32_t> dirty_pages() {
    void* addrs[256];
    ULONG_PTR n = 256;
    DWORD gran;
    std::vector<uint32_t> out;
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, (void*)k_watch_lo, k_watch_hi - k_watch_lo, addrs, &n, &gran) == 0)
        for (ULONG_PTR i = 0; i < n; i++) out.push_back((uint32_t)addrs[i]);
    return out;
}
static uint8_t* ref_page(uint32_t page) { return g_ref.data() + (page - k_watch_lo); }

// ---- running a target ---------------------------------------------------------------------------------
// Both sides run under one handler: a trapped import or a fault ends the run, named in g_trap_name.
static int caught(EXCEPTION_POINTERS* e) {
    DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code != k_trap_code)
        sprintf(g_trap_name, "a fault (0x%08lx at 0x%p)", code, e->ExceptionRecord->ExceptionAddress);
    return EXCEPTION_EXECUTE_HANDLER;
}
static uint32_t call_original_raw(PortFn* f, const WatcomArgs& a) {
    if (f->flags & PORT_CDECL) return cdecl_call(f->addr, k_cdecl_words, a.stack);
    return f->pops ? watcall_stack(f->addr, f->pops / 4, a.stack, a.eax, a.edx, a.ebx, a.ecx)
                   : watcall(f->addr, a.eax, a.edx, a.ebx, a.ecx);
}
static bool run_original(PortFn* f, const WatcomArgs& a, uint32_t* ret) {
    __try { *ret = call_original_raw(f, a); return true; }
    __except (caught(GetExceptionInformation())) { return false; }
}
static bool run_rewrite(PortFn* f, const WatcomArgs& a, uint32_t* ret) {
    __try { *ret = f->impl(a); return true; }
    __except (caught(GetExceptionInformation())) { return false; }
}

static int fuzz_target(const FuzzTarget& t, uint64_t iterations, uint64_t seed) {
    PortFn* f = find(t.name);
    if (!f) { printf("%-22s no PORT_FN rewrite of that name\n", t.name); return 1; }
    Rng rng(seed ^ (uint64_t)std::hash<std::string>()(t.name));
    uint64_t bad = 0, shown = 0, impure = 0;
    for (uint64_t it = 0; it < iterations; it++) {
        FuzzCase c;
        t.make(rng, c);
        static bool trace = GetEnvironmentVariableA("FUZZ_TRACE", 0, 0) != 0;   // each case, before it runs
        if (trace) fprintf(stderr, "%s %llu: %s\n", t.name, it, c.describe.c_str());
        for (uint32_t pg : dirty_pages()) memcpy(ref_page(pg), (void*)pg, k_page);   // the case's own setup
        std::vector<std::vector<uint8_t>> rstart, rorig;
        for (auto& r : c.regions) rstart.emplace_back((uint8_t*)r.p, (uint8_t*)r.p + r.n);

        // the original: what it leaves, then back to the start
        uint32_t r_orig = 0;
        bool ran = run_original(f, c.args, &r_orig);
        std::vector<uint32_t> d1 = dirty_pages();
        std::vector<std::vector<uint8_t>> after1;
        for (uint32_t pg : d1) {
            after1.emplace_back((uint8_t*)pg, (uint8_t*)pg + k_page);
            memcpy((void*)pg, ref_page(pg), k_page);
        }
        if (!ran) {
            if (impure++ == 0) printf("%-22s the original reached %s (cases like that are skipped)\n", t.name, g_trap_name);
            dirty_pages();
            continue;
        }
        for (auto& r : c.regions) rorig.emplace_back((uint8_t*)r.p, (uint8_t*)r.p + r.n);
        for (size_t i = 0; i < c.regions.size(); i++) memcpy(c.regions[i].p, rstart[i].data(), c.regions[i].n);
        dirty_pages();

        // the rewrite, and the comparison
        uint32_t r_new = 0;
        bool ran_new = run_rewrite(f, c.args, &r_new);
        std::vector<uint32_t> d2 = dirty_pages();
        std::string why;
        char m[200];
        if (!ran_new) { sprintf(m, "the rewrite reached %s, the original didn't", g_trap_name); why = m; }
        std::string ret_why;
        if (ran_new && !(f->flags & PORT_VOID) && r_new != r_orig) { sprintf(m, "returned 0x%x, the original 0x%x", r_new, r_orig); ret_why = m; }
        std::vector<uint32_t> pages = d1;
        for (uint32_t pg : d2) if (std::find(pages.begin(), pages.end(), pg) == pages.end()) pages.push_back(pg);
        std::sort(pages.begin(), pages.end());
        for (uint32_t pg : pages) {
            if (!why.empty()) break;
            auto at = std::find(d1.begin(), d1.end(), pg);
            const uint8_t* want = at != d1.end() ? after1[at - d1.begin()].data() : ref_page(pg);
            const uint8_t* now = (const uint8_t*)pg;
            uint32_t hi = pg + k_page > k_static_hi ? k_static_hi - pg : k_page;
            for (uint32_t k = 0; k < hi; k++)
                if (now[k] != want[k]) {
                    sprintf(m, "static data differs at 0x%x: 0x%02x, the original 0x%02x", pg + k, now[k], want[k]);
                    why = m;
                    break;
                }
        }
        for (size_t i = 0; i < c.regions.size() && why.empty(); i++)
            if (memcmp(c.regions[i].p, rorig[i].data(), c.regions[i].n)) {
                size_t k = 0;
                while (((uint8_t*)c.regions[i].p)[k] == rorig[i][k]) k++;
                sprintf(m, "%s differs at +%zu: 0x%02x, the original 0x%02x", c.region_names[i].c_str(), k,
                        ((uint8_t*)c.regions[i].p)[k], rorig[i][k]);
                why = m;
                // text output: both sides, so a formatting difference reads at a glance
                if (c.region_names[i] == "the output") {
                    auto shown = [](const uint8_t* p, size_t n) {
                        std::string s = "\"";
                        for (size_t j = 0; j < n && p[j] && p[j] != 0xcc; j++) s += p[j] >= 32 && p[j] < 127 ? (char)p[j] : '?';
                        return s + "\"";
                    };
                    why += "\n        ours " + shown((uint8_t*)c.regions[i].p, c.regions[i].n) +
                           "\n        orig " + shown(rorig[i].data(), c.regions[i].n);
                }
            }
        if (why.empty()) why = ret_why;
        else if (!ret_why.empty()) why = ret_why + "; " + why;
        if (!why.empty()) {
            bad++;
            if (shown++ < 5) printf("%-22s DIFFERS (iteration %llu: %s): %s\n", t.name, it, c.describe.c_str(), why.c_str());
        }
        for (uint32_t pg : pages) memcpy((void*)pg, ref_page(pg), k_page);   // back to the case's start
        dirty_pages();
    }
    printf("%-22s %llu cases: %s\n", t.name, iterations,
           bad ? (std::to_string(bad) + " DIFFERENT").c_str() : "all IDENTICAL");
    if (impure) printf("%-22s (%llu cases where the original reached an import or faulted were skipped)\n", t.name, impure);
    return bad ? 1 : 0;
}

// Start this program again, suspended, with 0x400000-0x500000 reserved before Windows sets the process up.
static int relaunch() {
    char cmd[32768];
    lstrcpynA(cmd, GetCommandLineA(), sizeof cmd);
    SetEnvironmentVariableA("BMPORT_FUZZ_CHILD", "1");
    STARTUPINFOA si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(0, cmd, 0, 0, TRUE, CREATE_SUSPENDED, 0, 0, &si, &pi)) {
        printf("can't start the fuzzing process (error %lu)\n", GetLastError());
        return 2;
    }
    if (!VirtualAllocEx(pi.hProcess, (void*)k_base, 0x100000, MEM_RESERVE, PAGE_EXECUTE_READWRITE)) {
        printf("can't reserve 0x%x in the fuzzing process (error %lu)\n", k_base, GetLastError());
        TerminateProcess(pi.hProcess, 2);
        return 2;
    }
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD rc = 2;
    GetExitCodeProcess(pi.hProcess, &rc);
    return (int)rc;
}

int main(int argc, char** argv) {
    if (!GetEnvironmentVariableA("BMPORT_FUZZ_CHILD", 0, 0)) return relaunch();
    setvbuf(stdout, 0, _IONBF, 0);                     // a crash mustn't swallow the report
    const char* exe = "out\\bm95.exe";
    uint64_t n = 1000000, seed = 1;
    std::vector<std::string> only;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-n") && i + 1 < argc) n = _strtoui64(argv[++i], 0, 10);
        else if (!strcmp(argv[i], "-seed") && i + 1 < argc) seed = _strtoui64(argv[++i], 0, 10);
        else if (strstr(argv[i], ".exe") || strstr(argv[i], ".EXE")) exe = argv[i];
        else only.push_back(argv[i]);
    }
    if (!map_exe(exe)) return 2;
    // -probe "<format>" args...: Watcom's sprintf and ours, side by side. An argument is a number (0x.. hex),
    // s:<text> for a string, null for a null pointer, or d:<value> for a double (two words).
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-probe") || i + 1 >= argc) continue;
        static char text[64][128];
        uint32_t st[40] = {0};
        static char out_o[4096], out_n[4096];
        int w = 2, nt = 0;
        for (int k = i + 2; k < argc && w < 38; k++) {
            const char* v = argv[k];
            if (!strncmp(v, "s:", 2)) { strcpy(text[nt], v + 2); st[w++] = (uint32_t)text[nt++]; }
            else if (!strcmp(v, "null")) st[w++] = 0;
            else if (!strncmp(v, "d:", 2)) { double dv = atof(v + 2); memcpy(&st[w], &dv, 8); w += 2; }
            else st[w++] = (uint32_t)strtoul(v, 0, 0);
        }
        st[1] = (uint32_t)argv[i + 1];
        PortFn* sp = find("sprintf");
        memset(out_o, 0, sizeof out_o); memset(out_n, 0, sizeof out_n);
        st[0] = (uint32_t)out_o;
        uint32_t ro = cdecl_call(sp->addr, k_cdecl_words, st);
        st[0] = (uint32_t)out_n;
        WatcomArgs wa{}; wa.stack = st;
        uint32_t rn = sp->impl(wa);
        printf("format \"%s\"\n  orig %3u \"%s\"\n  ours %3u \"%s\"%s\n", argv[i + 1], ro, out_o, rn, out_n,
               ro == rn && !strcmp(out_o, out_n) ? "" : "   <-- differs");
        return 0;
    }
    // -sprobe "<input>" "<format>": Watcom's sscanf and ours, with up to 8 fields (32 bytes each) shown
    for (int i = 1; i + 2 < argc; i++) {
        if (strcmp(argv[i], "-sprobe")) continue;
        static uint8_t fo[8][32], fn[8][32];
        uint32_t st[40] = {0};
        PortFn* sp = find("sscanf");
        st[0] = (uint32_t)argv[i + 1];
        st[1] = (uint32_t)argv[i + 2];
        memset(fo, 0xcc, sizeof fo); memset(fn, 0xcc, sizeof fn);
        for (int k = 0; k < 8; k++) st[2 + k] = (uint32_t)fo[k];
        uint32_t ro = cdecl_call(sp->addr, k_cdecl_words, st);
        for (int k = 0; k < 8; k++) st[2 + k] = (uint32_t)fn[k];
        WatcomArgs wa{}; wa.stack = st;
        uint32_t rn = sp->impl(wa);
        printf("input \"%s\" format \"%s\"\n  returned: orig %d, ours %d%s\n", argv[i + 1], argv[i + 2], (int)ro,
               (int)rn, ro == rn ? "" : "   <-- differs");
        for (int k = 0; k < 8; k++) {
            if (!memcmp(fo[k], fn[k], 32) && fo[k][0] == 0xcc) continue;
            printf("  field %d orig:", k);
            for (int j = 0; j < 12; j++) printf(" %02x", fo[k][j]);
            printf("\n          ours:");
            for (int j = 0; j < 12; j++) printf(" %02x", fn[k][j]);
            printf("%s\n", memcmp(fo[k], fn[k], 32) ? "   <-- differs" : "");
        }
        return 0;
    }
    g_ref.assign((uint8_t*)k_watch_lo, (uint8_t*)k_watch_hi);
    dirty_pages();
    int failed = 0, ran = 0;
    for (const FuzzTarget* t = fuzz_targets(); t->name; t++) {
        if (!only.empty() && std::find(only.begin(), only.end(), t->name) == only.end()) continue;
        failed += fuzz_target(*t, t->iterations ? (n < t->iterations ? n : t->iterations) : n, seed);
        ran++;
    }
    printf("%d target(s), %d with differences\n", ran, failed);
    return failed ? 1 : 0;
}
