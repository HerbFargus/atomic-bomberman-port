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
#include <map>
#include <algorithm>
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
static const uint32_t k_vm_slot = 0x4000, k_vm_max = 1024;
static uint32_t k_vm_slots = 64;
static uint8_t* g_vm_arena;
static FuzzVm g_vm;

static void* __stdcall fake_VirtualAlloc(void* addr, uint32_t size, uint32_t, uint32_t) {
    if (addr || !size) return 0;
    uint32_t n = (size + k_vm_slot - 1) / k_vm_slot;
    for (uint32_t i = 0; i + n <= k_vm_slots; i++) {
        uint32_t k = 0;
        while (k < n && !g_vm.owner[i + k]) k++;
        if (k < n) { i += k; continue; }
        for (k = 0; k < n; k++) g_vm.owner[i + k] = (uint16_t)(i + 1);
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
    // (64 MB reserved past the arena and never committed, and 64 KB before it: an original's runaway fill or copy
    // faults there -- a skipped case -- instead of running on into this program's own memory)
    if (!g_vm_arena) {
        uint8_t* base = (uint8_t*)VirtualAlloc(0, 0x10000 + k_vm_slot * k_vm_max + 0x4000000, MEM_RESERVE, PAGE_NOACCESS);
        g_vm_arena = base ? (uint8_t*)VirtualAlloc(base + 0x10000, k_vm_slot * k_vm_max, MEM_COMMIT, PAGE_READWRITE) : nullptr;
    }
    memset(&g_vm, 0, sizeof g_vm);
    memset(g_vm_arena, 0xdd, k_vm_slot * k_vm_slots);
}
void fuzz_vm_set_slots(uint32_t n) { k_vm_slots = n < 1 ? 1 : n > k_vm_max ? k_vm_max : n; }
void fuzz_vm_regions(FuzzCase& c) {
    c.regions.push_back({g_vm_arena, k_vm_slot * k_vm_slots});
    c.region_names.push_back("the heap's memory");
    c.regions.push_back({&g_vm, sizeof g_vm});
    c.region_names.push_back("the OS's allocations");
}
// ---- the OS's files, made up --------------------------------------------------------------------------
// The file imports the runtime uses answer from FuzzFs (fuzz.h): a few files in memory, a handle table,
// the three standard handles (character devices: writes vanish, reads get nothing) and a last error of its
// own (GetLastError reads it). Like the arena, it is a case's region: compared and put back.
static FuzzFs g_fs;
static const uint8_t* g_ro_data[6];        // the read-only files' bytes (kept outside: they don't change)
static const uint32_t k_std_handle[3] = {0x10, 0x14, 0x18};
static const uint32_t k_fs_handle0 = 0x100;

static void fs_note(uint32_t kind, uint32_t a, uint32_t b) {   // the calls themselves are compared too
    g_fs.calls++;
    for (uint32_t v : {kind, a, b}) g_fs.trace = (g_fs.trace ^ v) * 16777619u;
}
static int fs_handle(uint32_t h) {                 // -1 bad, -2..-4 standard, else a slot
    for (int i = 0; i < 3; i++) if (h == k_std_handle[i]) return -2 - i;
    uint32_t k = (h - k_fs_handle0) / 4;
    if (h < k_fs_handle0 || (h - k_fs_handle0) % 4 || k >= 12 || !g_fs.handles[k].used) return -1;
    return (int)k;
}
static int fs_find(const char* name) {
    for (int i = 0; i < 6; i++) if (g_fs.files[i].used && !_stricmp(g_fs.files[i].name, name)) return i;
    return -1;
}
// a generator's provider of files not in the slots (the install's sound files): opened read-only into a free slot,
// marked used = 2 and let go when its last handle closes
static FuzzFsFallback g_fs_fallback;
void fuzz_fs_fallback(FuzzFsFallback f) { g_fs_fallback = f; }
// a slot emptied (a setup done with a file: room for the provider's)
void fuzz_fs_drop(int slot) { if (slot >= 0 && slot < 6) memset(&g_fs.files[slot], 0, sizeof g_fs.files[slot]); }
static void* __stdcall fake_CreateFileA(const char* name, uint32_t access, uint32_t, void*, uint32_t disp, uint32_t, void*) {
    fs_note(1, access, disp);
    if (getenv("FS_DEBUG")) fprintf(stderr, "  CreateFileA(%s)\n", name);
    int f = fs_find(name);
    if (f < 0 && g_fs_fallback && disp == OPEN_EXISTING && !(access & GENERIC_WRITE) && strlen(name) < sizeof g_fs.files[0].name) {
        uint32_t size = 0;
        if (const uint8_t* d = g_fs_fallback(name, &size)) {
            int s = 0;
            while (s < 6 && g_fs.files[s].used) s++;
            if (s == 6) { g_fs.last_error = ERROR_TOO_MANY_OPEN_FILES; return INVALID_HANDLE_VALUE; }
            fuzz_fs_put_ro(s, name, d, size);
            g_fs.files[s].used = 2;
            f = s;
        }
    }
    if (disp < 1 || disp > 5) { g_fs.last_error = ERROR_INVALID_PARAMETER; return INVALID_HANDLE_VALUE; }
    if (f < 0 && (disp == OPEN_EXISTING || disp == TRUNCATE_EXISTING)) { g_fs.last_error = ERROR_FILE_NOT_FOUND; return INVALID_HANDLE_VALUE; }
    if (f >= 0 && disp == CREATE_NEW) { g_fs.last_error = ERROR_FILE_EXISTS; return INVALID_HANDLE_VALUE; }
    int h = 0;
    while (h < 12 && g_fs.handles[h].used) h++;
    if (h == 12) { g_fs.last_error = ERROR_TOO_MANY_OPEN_FILES; return INVALID_HANDLE_VALUE; }
    uint32_t err = 0;
    if (f < 0) {
        f = 0;
        while (f < 6 && g_fs.files[f].used) f++;
        if (f == 6 || strlen(name) >= sizeof g_fs.files[0].name) { g_fs.last_error = ERROR_DISK_FULL; return INVALID_HANDLE_VALUE; }
        memset(&g_fs.files[f], 0, sizeof g_fs.files[f]);
        g_fs.files[f].used = 1;
        strcpy(g_fs.files[f].name, name);
    } else {
        if (disp == CREATE_ALWAYS || disp == OPEN_ALWAYS) err = ERROR_ALREADY_EXISTS;
        if (disp == CREATE_ALWAYS || disp == TRUNCATE_EXISTING) g_fs.files[f].size = 0;
    }
    memset(&g_fs.handles[h], 0, sizeof g_fs.handles[h]);                // (the padding too: it's compared)
    g_fs.handles[h].used = 1;
    g_fs.handles[h].file = (uint8_t)f;
    g_fs.handles[h].access = (uint8_t)(access >> 30);                    // bit 1 read, bit 0 write
    g_fs.last_error = err;
    return (void*)(k_fs_handle0 + 4 * h);
}
static int __stdcall fake_ReadFile(uint32_t h, uint8_t* buf, uint32_t n, uint32_t* got, void*) {
    fs_note(2, h, n);
    int k = fs_handle(h);
    if (got) *got = 0;
    if (k == -1) { g_fs.last_error = ERROR_INVALID_HANDLE; return 0; }
    if (k < -1) {                                   // the console: a short line per read
        static const char line[] = "ab\r\ncd";
        uint32_t c = n < 6 ? n : 6;
        memcpy(buf, line, c);
        if (got) *got = c;
        return 1;
    }
    FuzzFs::Handle& hd = g_fs.handles[k];
    if (!(hd.access & 2)) { g_fs.last_error = ERROR_ACCESS_DENIED; return 0; }
    FuzzFs::File& f = g_fs.files[hd.file];
    uint32_t c = hd.pos >= f.size ? 0 : f.size - hd.pos < n ? f.size - hd.pos : n;
    memcpy(buf, (f.ro ? g_ro_data[hd.file] : f.data) + hd.pos, c);
    hd.pos += c;
    if (got) *got = c;
    return 1;
}
static int __stdcall fake_WriteFile(uint32_t h, const uint8_t* buf, uint32_t n, uint32_t* put, void*) {
    fs_note(3, h, n);
    int k = fs_handle(h);
    if (put) *put = 0;
    if (k == -1) { g_fs.last_error = ERROR_INVALID_HANDLE; return 0; }
    if (k < -1) { if (put) *put = n; return 1; }
    FuzzFs::Handle& hd = g_fs.handles[k];
    if (!(hd.access & 1)) { g_fs.last_error = ERROR_ACCESS_DENIED; return 0; }
    FuzzFs::File& f = g_fs.files[hd.file];
    if (f.ro) { g_fs.last_error = ERROR_ACCESS_DENIED; return 0; }   // (the game never writes its data files)
    const uint32_t cap = sizeof f.data;
    if (hd.pos > f.size && hd.pos < cap) memset(f.data + f.size, 0, hd.pos - f.size);
    uint32_t c = hd.pos >= cap ? 0 : cap - hd.pos < n ? cap - hd.pos : n;
    memcpy(f.data + hd.pos, buf, c);
    hd.pos += c;
    if (hd.pos > f.size) f.size = hd.pos > cap ? cap : hd.pos;
    if (put) *put = c;
    // full: files 1, 3 and 5 take what fits and say so (as a pipe can), the others fail like a disk
    if (c < n && !(hd.file & 1)) { g_fs.last_error = ERROR_DISK_FULL; return 0; }
    return 1;
}
static uint32_t __stdcall fake_SetFilePointer(uint32_t h, int32_t lo, int32_t* hi, uint32_t method) {
    fs_note(4, h, (uint32_t)lo ^ (method << 28));
    int k = fs_handle(h);
    if (k == -1) { g_fs.last_error = ERROR_INVALID_HANDLE; return INVALID_SET_FILE_POINTER; }
    if (k < -1) { g_fs.last_error = 0; return 0; }
    FuzzFs::Handle& hd = g_fs.handles[k];
    int64_t d = hi ? ((int64_t)*hi << 32) | (uint32_t)lo : lo;
    int64_t base = method == FILE_BEGIN ? 0 : method == FILE_CURRENT ? hd.pos : method == FILE_END ? g_fs.files[hd.file].size : -1;
    if (base < 0) { g_fs.last_error = ERROR_INVALID_PARAMETER; return INVALID_SET_FILE_POINTER; }
    int64_t at = base + d;
    if (at < 0 || at > 0x7fffffff) { g_fs.last_error = ERROR_NEGATIVE_SEEK; return INVALID_SET_FILE_POINTER; }
    hd.pos = (uint32_t)at;
    if (hi) *hi = 0;
    g_fs.last_error = 0;
    return hd.pos;
}
static int __stdcall fake_CloseHandle(uint32_t h) {
    fs_note(5, h, 0);
    int k = fs_handle(h);
    if (k == -1) { g_fs.last_error = ERROR_INVALID_HANDLE; return 0; }
    if (k >= 0) {
        g_fs.handles[k].used = 0;
        const int f = g_fs.handles[k].file;
        bool open = false;
        for (int i = 0; i < 12; i++) if (g_fs.handles[i].used && g_fs.handles[i].file == f) open = true;
        if (g_fs.files[f].used == 2 && !open) memset(&g_fs.files[f], 0, sizeof g_fs.files[f]);   // (a provided file: let go)
    }
    return 1;
}
static uint32_t __stdcall fake_GetFileType(uint32_t h) {
    int k = fs_handle(h);
    if (k == -1) { g_fs.last_error = ERROR_INVALID_HANDLE; return FILE_TYPE_UNKNOWN; }
    return k < -1 ? FILE_TYPE_CHAR : FILE_TYPE_DISK;
}
static int __stdcall fake_DeleteFileA(const char* name) {
    int f = fs_find(name);
    if (f < 0) { g_fs.last_error = ERROR_FILE_NOT_FOUND; return 0; }
    for (auto& hd : g_fs.handles) if (hd.used && hd.file == f) { g_fs.last_error = ERROR_SHARING_VIOLATION; return 0; }
    g_fs.files[f].used = 0;
    return 1;
}
static uint32_t __stdcall fake_GetFileAttributesA(const char* name) {
    if (fs_find(name) < 0) { g_fs.last_error = ERROR_FILE_NOT_FOUND; return INVALID_FILE_ATTRIBUTES; }
    return FILE_ATTRIBUTE_ARCHIVE;
}
// finds: the pattern's last part (after any \ or /) against the names, * and ? (any case; "*.*" is all)
static bool fs_match(const char* p, const char* n) {
    if (!strcmp(p, "*.*")) return true;
    for (;; p++, n++) {
        if (*p == '*') {
            for (const char* k = n;; k++) { if (fs_match(p + 1, k)) return true; if (!*k) return false; }
        }
        if (!*p) return !*n;
        if (!*n) return false;
        if (*p != '?' && tolower((uint8_t)*p) != tolower((uint8_t)*n)) return false;
    }
}
static const uint32_t k_find_handle0 = 0x200;
static bool fs_find_fill(FuzzFs::Find& f, uint8_t* fd) {
    for (; f.next < 6; f.next++) {
        FuzzFs::File& file = g_fs.files[f.next];
        if (!file.used || !fs_match(f.pattern, file.name)) continue;
        memset(fd, 0, 0x140);
        *(uint32_t*)fd = file.attrs;
        uint64_t t = 0x01bc000000000000ull + (uint64_t)f.next * 864000000000ull * 37 + file.size * 10000000ull;
        for (int k = 0; k < 3; k++) memcpy(fd + 4 + 8 * k, &t, 8);
        *(uint32_t*)(fd + 0x20) = file.size;
        strcpy((char*)fd + 0x2c, file.name);
        f.next++;
        return true;
    }
    return false;
}
static const uint32_t INVALID_HANDLE_VALUE_U = 0xffffffff;
static uint32_t __stdcall fake_FindFirstFileA(const char* path, uint8_t* fd) {
    fs_note(6, (uint32_t)strlen(path), 0);
    const char* base = path;
    for (const char* q = path; *q; q++) if (*q == '\\' || *q == '/') base = q + 1;
    int k = 0;
    while (k < 4 && g_fs.finds[k].used) k++;
    if (k == 4 || strlen(base) >= sizeof g_fs.finds[0].pattern) { g_fs.last_error = ERROR_NO_MORE_FILES; return INVALID_HANDLE_VALUE_U; }
    FuzzFs::Find& f = g_fs.finds[k];
    memset(&f, 0, sizeof f);
    f.used = 1;
    strcpy(f.pattern, base);
    if (!fs_find_fill(f, fd)) { f.used = 0; g_fs.last_error = ERROR_FILE_NOT_FOUND; return INVALID_HANDLE_VALUE_U; }
    return k_find_handle0 + 4 * k;
}
static int fs_find_handle(uint32_t h) {
    uint32_t k = (h - k_find_handle0) / 4;
    return h >= k_find_handle0 && !((h - k_find_handle0) % 4) && k < 4 && g_fs.finds[k].used ? (int)k : -1;
}
static int __stdcall fake_FindNextFileA(uint32_t h, uint8_t* fd) {
    fs_note(7, h, 0);
    int k = fs_find_handle(h);
    if (k < 0) { g_fs.last_error = ERROR_INVALID_HANDLE; return 0; }
    if (!fs_find_fill(g_fs.finds[k], fd)) { g_fs.last_error = ERROR_NO_MORE_FILES; return 0; }
    return 1;
}
static int __stdcall fake_FindClose(uint32_t h) {
    fs_note(8, h, 0);
    int k = fs_find_handle(h);
    if (k < 0) { g_fs.last_error = ERROR_INVALID_HANDLE; return 0; }
    g_fs.finds[k].used = 0;
    return 1;
}
static uint32_t __stdcall fake_GetLastError() { return g_fs.last_error; }
static int __stdcall fake_SetConsoleCtrlHandler(uint32_t fn, int add) { fs_note(11, fn, (uint32_t)add); return 1; }
static void __stdcall fake_GetLocalTime(uint16_t* st) { fs_note(9, 0, 0); memcpy(st, g_fs.local_time, 16); }
static uint32_t __stdcall fake_GetTimeZoneInformation(uint8_t* tzi) {
    fs_note(10, 0, 0);
    memcpy(tzi, g_fs.tzi, 0xac);
    return g_fs.tz_id;
}
// a clock and a zone for the case: any date 1970-2105, any time, an OS zone with names and biases
void fuzz_fs_time(Rng& r) {
    uint16_t* t = g_fs.local_time;
    t[0] = (uint16_t)(r.chance(10) ? r.range(1601, 2200) : r.range(1970, 2105));
    t[1] = (uint16_t)r.range(1, 12);
    t[2] = (uint16_t)r.range(0, 6);
    t[3] = (uint16_t)r.range(1, 28 + (r.chance(30) ? 3 : 0));
    t[4] = (uint16_t)r.range(0, 23);
    t[5] = (uint16_t)r.range(0, 59);
    t[6] = (uint16_t)r.range(0, 59);
    t[7] = (uint16_t)r.range(0, 999);
    static const uint32_t ids[] = {0, 1, 2, 2, 2, 0xffffffff};
    g_fs.tz_id = ids[r.range(0, 5)];
    memset(g_fs.tzi, 0, sizeof g_fs.tzi);
    *(int32_t*)g_fs.tzi = r.range(-14, 14) * 60 + (r.chance(20) ? 30 : 0);          // Bias
    static const char* names[] = {"Pacific Standard Time", "W. Europe Daylight Time", "UTC", " lead", "A  B"};
    const char* sn = names[r.range(0, 4)];
    const char* dn = names[r.range(0, 4)];
    for (int i = 0; sn[i] && i < 31; i++) ((uint16_t*)(g_fs.tzi + 4))[i] = (uint8_t)sn[i];
    for (int i = 0; dn[i] && i < 31; i++) ((uint16_t*)(g_fs.tzi + 0x58))[i] = (uint8_t)dn[i];
    *(int32_t*)(g_fs.tzi + 0x54) = r.chance(80) ? 0 : r.range(-60, 60);              // StandardBias
    *(int32_t*)(g_fs.tzi + 0xa8) = r.chance(80) ? -60 : r.range(-120, 60);           // DaylightBias
}
static uint32_t __stdcall fake_GetCurrentProcessId() { return 0x5a3c; }
static uint32_t __stdcall fake_timeGetTime() { g_fs.ticks += 1 + (g_fs.ticks * 2654435761u >> 27); return g_fs.ticks; }
static short __stdcall fake_GetKeyState(int vk) {
    const int k = vk == 0x14 ? 0 : vk == 0x90 ? 1 : vk == 0x91 ? 2 : 3;
    return (short)(g_fs.key_toggled[k] & 1);
}
static uint32_t __stdcall fake_GetStdHandle(int32_t n) { return n >= -12 && n <= -10 ? k_std_handle[-10 - n] : (uint32_t)-1; }
static int __stdcall fake_SetStdHandle(int32_t, uint32_t) { return 1; }

void fuzz_fs_reset(Rng& r) {
    memset(&g_fs, 0, sizeof g_fs);
    g_fs_fallback = nullptr;
    g_fs.ticks = r.next();
    for (int k = 0; k < 4; k++) g_fs.key_toggled[k] = (uint8_t)r.range(0, 1);
    static const char* names[] = {"a.txt", "B.DAT", "scheme.sch", "c"};
    for (int i = 0; i < 4; i++) {
        if (r.chance(25)) continue;
        FuzzFs::File& f = g_fs.files[i];
        f.used = 1;
        strcpy(f.name, names[i]);
        f.attrs = i == 3 ? 0x10 : i == 1 && r.chance(50) ? 0x21 : r.chance(10) ? 0 : 0x20;   // ("c" a directory)
        f.size = r.chance(20) ? 0 : (uint32_t)r.range(1, r.chance(70) ? 300 : (int)sizeof f.data);
        bool text = r.chance(60);
        for (uint32_t k = 0; k < f.size; k++) {
            if (!text) { f.data[k] = (uint8_t)r.next(); continue; }
            int c = r.range(0, 99);
            f.data[k] = c < 8 ? '\n' : c < 14 ? '\r' : c < 15 ? 0x1a : c < 25 ? ' ' : (uint8_t)r.range('0', 'z');
        }
    }
}
void fuzz_fs_put_ro(int slot, const char* name, const uint8_t* data, uint32_t size) {
    FuzzFs::File& f = g_fs.files[slot];
    memset(&f, 0, sizeof f - sizeof f.data);
    f.used = 1;
    strncpy(f.name, name, sizeof f.name - 1);
    f.size = size;
    f.attrs = 0x21;
    f.ro = 1;
    g_ro_data[slot] = data;
}
static std::string real_path(const char* rel) {
    char dir[MAX_PATH];
    if (!GetEnvironmentVariableA("BMPORT_GAME_DIR", dir, sizeof dir)) strcpy(dir, "..\\atomic-bomberman\\installs\\stock");
    return std::string(dir) + "\\" + rel;
}
const std::vector<uint8_t>* fuzz_real_file(const char* rel) {
    static std::map<std::string, std::vector<uint8_t>> cache;
    auto it = cache.find(rel);
    if (it != cache.end()) return it->second.empty() ? nullptr : &it->second;
    std::vector<uint8_t>& v = cache[rel];
    FILE* f = fopen(real_path(rel).c_str(), "rb");
    if (!f) return nullptr;
    fseek(f, 0, SEEK_END);
    v.resize((size_t)ftell(f));
    fseek(f, 0, SEEK_SET);
    if (!v.empty() && fread(v.data(), 1, v.size(), f) != v.size()) v.clear();
    fclose(f);
    return v.empty() ? nullptr : &v;
}
const std::vector<std::string>& fuzz_real_list(const char* pattern) {
    static std::map<std::string, std::vector<std::string>> cache;
    auto it = cache.find(pattern);
    if (it != cache.end()) return it->second;
    std::vector<std::string>& v = cache[pattern];
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(real_path(pattern).c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) v.push_back(fd.cFileName);
        while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    std::sort(v.begin(), v.end());
    return v;
}
void fuzz_fs_regions(FuzzCase& c) {
    c.regions.push_back({&g_fs, sizeof g_fs});
    c.region_names.push_back("the files");
}
uint32_t fuzz_fs_std_handle(int n) { return k_std_handle[n]; }
const FuzzFs& fuzz_fs() { return g_fs; }

static const struct { const char* name; void* fn; } k_faked[] = {
    {"!VirtualAlloc", (void*)fake_VirtualAlloc}, {"!VirtualFree", (void*)fake_VirtualFree},
    {"!CreateFileA", (void*)fake_CreateFileA}, {"!ReadFile", (void*)fake_ReadFile},
    {"!WriteFile", (void*)fake_WriteFile}, {"!SetFilePointer", (void*)fake_SetFilePointer},
    {"!CloseHandle", (void*)fake_CloseHandle}, {"!GetFileType", (void*)fake_GetFileType},
    {"!DeleteFileA", (void*)fake_DeleteFileA}, {"!GetFileAttributesA", (void*)fake_GetFileAttributesA},
    {"!GetLastError", (void*)fake_GetLastError}, {"!GetStdHandle", (void*)fake_GetStdHandle},
    {"!SetStdHandle", (void*)fake_SetStdHandle}, {"!GetCurrentProcessId", (void*)fake_GetCurrentProcessId},
    {"!FindFirstFileA", (void*)fake_FindFirstFileA}, {"!FindNextFileA", (void*)fake_FindNextFileA},
    {"!FindClose", (void*)fake_FindClose}, {"!GetLocalTime", (void*)fake_GetLocalTime},
    {"!SetConsoleCtrlHandler", (void*)fake_SetConsoleCtrlHandler},
    {"!timeGetTime", (void*)fake_timeGetTime}, {"!GetKeyState", (void*)fake_GetKeyState},
    {"!GetTimeZoneInformation", (void*)fake_GetTimeZoneInformation},
    {"!DirectSoundCreate", (void*)fake_DirectSoundCreate}, {"!timeSetEvent", (void*)fake_timeSetEvent},
    {"!timeKillEvent", (void*)fake_timeKillEvent},
    {"!joyGetNumDevs", (void*)fake_joyGetNumDevs}, {"!joyGetDevCapsA", (void*)fake_joyGetDevCapsA},
    {"!joyGetPosEx", (void*)fake_joyGetPosEx},
    // pure conversions: the real ones (the same answers for both sides)
    {"!FileTimeToLocalFileTime", (void*)FileTimeToLocalFileTime}, {"!LocalFileTimeToFileTime", (void*)LocalFileTimeToFileTime},
    {"!FileTimeToDosDateTime", (void*)FileTimeToDosDateTime}, {"!DosDateTimeToFileTime", (void*)DosDateTimeToFileTime},
};

static int caught(EXCEPTION_POINTERS* e);
static bool setup_call(uint32_t fn, uint32_t a, uint32_t d, uint32_t b, uint32_t c, uint32_t* r) {
    __try { *r = watcall(fn, a, d, b, c); return true; }
    __except (caught(GetExceptionInformation())) { return false; }
}
// an original, called directly (a generator's setup)
static PortFn* find(const char* name);
uint32_t fuzz_original(const char* name, uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    PortFn* f = find(name);
    if (!f) { fprintf(stderr, "a generator's setup call names %s, which has no rewrite (use fuzz_original_at)\n", name); ExitProcess(3); }
    return fuzz_original_at(f->addr, eax, edx, ebx, ecx, name);
}
void* fuzz_map_fixed(uint32_t addr, uint32_t n) {
    void* p = VirtualAlloc((void*)addr, n, MEM_COMMIT, PAGE_READWRITE);     // (reserved at the start)
    return p ? p : VirtualAlloc((void*)addr, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}
uint32_t fuzz_original_at(uint32_t addr, uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx, const char* name) {
    static bool trace = GetEnvironmentVariableA("FUZZ_TRACE_SETUP", 0, 0) != 0;
    if (trace) fprintf(stderr, "  setup: %s(0x%x, 0x%x, 0x%x, 0x%x)", name, eax, edx, ebx, ecx);
    uint32_t r = 0;
    if (!setup_call(addr, eax, edx, ebx, ecx, &r)) {
        fprintf(stderr, "a generator's setup call %s(0x%x, 0x%x, 0x%x, 0x%x) reached %s\n", name, eax, edx, ebx, ecx, g_trap_name);
        ExitProcess(3);
    }
    if (trace) fprintf(stderr, " = 0x%x\n", r);
    return r;
}

static bool setup_call_stack(uint32_t fn, int n, const uint32_t* st, uint32_t a, uint32_t d, uint32_t b, uint32_t c, uint32_t* r) {
    __try { *r = watcall_stack(fn, n, st, a, d, b, c); return true; }
    __except (caught(GetExceptionInformation())) { return false; }
}
uint32_t fuzz_original_stack(uint32_t addr, int n, const uint32_t* stack, uint32_t eax, uint32_t edx, uint32_t ebx,
                             uint32_t ecx, const char* name) {
    uint32_t r = 0;
    if (!setup_call_stack(addr, n, stack, eax, edx, ebx, ecx, &r)) {
        fprintf(stderr, "a generator's setup call %s reached %s\n", name, g_trap_name);
        ExitProcess(3);
    }
    return r;
}
uint32_t fuzz_original_cdecl(const char* name, int n, const uint32_t* args) {
    return cdecl_call(find(name)->addr, n, args);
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
            for (const auto& fk : k_faked)
                if (bang && !strcmp(bang, fk.name)) slots->u1.Function = (DWORD)(uintptr_t)fk.fn;
            sp += 16;
        }
    }
    // Game functions that are outside effects themselves, trapped at their first byte like an import:
    // exit (its runtime teardown also unhooks the SEH chain the runs depend on).
    static const struct { uint32_t addr; const char* name; } k_trapped[] = {{0x44c98b, "exit"}, {0x44c7b5, "__exit"}};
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
    // what the runtime's startup does that the rewrites depend on: the float formatter and scanner
    // installed in __prtf's and __scnf's hooks (__setEFGfmt, from the init table)
    watcall(0x4534b9);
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
// A hang: a side that runs longer than FUZZ_HANG_MS (10 s) is stopped by a watchdog thread, which suspends the
// main thread, notes where it was (and the code addresses on its stack), and sends it to raise k_hang_code --
// so the case ends like a fault: skipped when it's the original's, a difference when only the rewrite hangs.
static const DWORD k_hang_code = 0xe0000b0b;
static HANDLE g_main_thread;
static volatile LONG g_watch_armed;
static volatile DWORD g_watch_start;
static char g_hang_where[120];
static void hang_raise() { RaiseException(k_hang_code, 0, 0, 0); }
static DWORD WINAPI watchdog(void*) {
    char v[16];
    const DWORD limit = GetEnvironmentVariableA("FUZZ_HANG_MS", v, sizeof v) ? (DWORD)atoi(v) : 10000;
    for (;;) {
        Sleep(200);
        if (!g_watch_armed || GetTickCount() - g_watch_start < limit) continue;
        SuspendThread(g_main_thread);
        CONTEXT ctx;
        ctx.ContextFlags = CONTEXT_FULL;
        if (g_watch_armed && GetThreadContext(g_main_thread, &ctx)) {
            int n = sprintf(g_hang_where, "at 0x%08lx", ctx.Eip);
            const uint32_t* sp = (const uint32_t*)ctx.Esp;
            for (int k = 0, m = 0; k < 256 && m < 6; k++)
                if (sp[k] >= 0x401000 && sp[k] < 0x458000) { n += sprintf(g_hang_where + n, " %x", sp[k]); m++; }
            ctx.Esp = (ctx.Esp - 256) & ~15u;
            ctx.Eip = (DWORD)(uintptr_t)hang_raise;
            SetThreadContext(g_main_thread, &ctx);
            g_watch_armed = 0;
        }
        ResumeThread(g_main_thread);
    }
}
static void watch_arm() { g_watch_start = GetTickCount(); g_watch_armed = 1; }
static void watch_disarm() { g_watch_armed = 0; }

// Both sides run under one handler: a trapped import or a fault ends the run, named in g_trap_name; a stub's
// fuzz_end_case ends it as a finish.
static const DWORD k_end_code = 0xE0F00002;
static bool g_case_ended;
[[noreturn]] void fuzz_end_case() { RaiseException(k_end_code, 0, 0, 0); for (;;) {} }
static int caught(EXCEPTION_POINTERS* e) {
    DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == k_end_code) { g_case_ended = true; return EXCEPTION_EXECUTE_HANDLER; }
    if (code == k_hang_code) sprintf(g_trap_name, "a hang (stopped %s)", g_hang_where);
    else if (code != k_trap_code) sprintf(g_trap_name, "a fault (0x%08lx at 0x%p)", code, e->ExceptionRecord->ExceptionAddress);
    {
        static bool trace = GetEnvironmentVariableA("FUZZ_TRACE_SETUP", 0, 0) != 0;
        if (trace) {                                         // (the code addresses on the stack: who got there)
            const uint32_t* sp = (const uint32_t*)e->ContextRecord->Esp;
            fprintf(stderr, "\n  fault stack:");
            for (int k = 0; k < 64; k++) if (sp[k] >= 0x401000 && sp[k] < 0x458000) fprintf(stderr, " %x", sp[k]);
            fprintf(stderr, "\n");
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}
static uint32_t call_original_raw(PortFn* f, const WatcomArgs& a) {
    if (f->flags & PORT_CDECL) return cdecl_call_eax(f->addr, k_cdecl_words, a.stack, a.eax);
    return f->pops ? watcall_stack(f->addr, f->pops / 4, a.stack, a.eax, a.edx, a.ebx, a.ecx)
                   : watcall(f->addr, a.eax, a.edx, a.ebx, a.ecx);
}
static bool ended(uint32_t* ret) {                         // (a stub's end: a finish, returning nothing)
    if (!g_case_ended) return false;
    g_case_ended = false;
    *ret = 0;
    return true;
}
static bool run_original(PortFn* f, const WatcomArgs& a, uint32_t* ret) {
    __try { *ret = call_original_raw(f, a); return true; }
    __except (caught(GetExceptionInformation())) { return ended(ret); }
}
static bool run_rewrite(PortFn* f, const WatcomArgs& a, uint32_t* ret) {
    __try { *ret = f->impl(a); return true; }
    __except (caught(GetExceptionInformation())) { return ended(ret); }
}
// an assembly rewrite: the same call shim for both, to the original's address or the rewrite's symbol
static bool run_x87(X87Io* io, uint32_t target) {
    io->target = target;
    __try { x87_call(io); return true; }
    __except (caught(GetExceptionInformation())) {
        __asm fninit
        return false;
    }
}
// what two x87 calls left that differs, or "": the registers, ESP, and the FPU's control, status and tag
// words and its eight registers (not the last instruction and operand addresses, which are the code's own)
static std::string x87_differs(const X87Io& n, const X87Io& o) {
    static const char* const reg[] = {"EAX", "EDX", "EBX", "ECX", "ESI", "EDI", "EBP"};
    char m[200];
    for (int i = 0; i < 7; i++)
        if (n.out[i] != o.out[i]) { sprintf(m, "%s 0x%x, the original 0x%x", reg[i], n.out[i], o.out[i]); return m; }
    if (n.esp_moved != o.esp_moved) { sprintf(m, "ESP moved %d, the original %d", (int)n.esp_moved, (int)o.esp_moved); return m; }
    static const char* const word[] = {"control word", "status word", "tag word"};
    for (int i = 0; i < 3; i++) {
        uint16_t a = *(const uint16_t*)(n.fpu + 4 * i), b = *(const uint16_t*)(o.fpu + 4 * i);
        if (a != b) { sprintf(m, "FPU %s 0x%04x, the original 0x%04x", word[i], a, b); return m; }
    }
    for (int r = 0; r < 8; r++)
        if (memcmp(n.fpu + 28 + 10 * r, o.fpu + 28 + 10 * r, 10)) {
            auto hex = [](const uint8_t* p) { char t[24]; sprintf(t, "%04x:%016llx", *(const uint16_t*)(p + 8), *(const uint64_t*)p); return std::string(t); };
            sprintf(m, "ST%d %s, the original %s", r, hex(n.fpu + 28 + 10 * r).c_str(), hex(o.fpu + 28 + 10 * r).c_str());
            return m;
        }
    return "";
}

// Code patches a case asked for (fuzz_use_rewrite): the code isn't in the restored static data, so each is
// undone before the next case
static std::vector<std::pair<uint32_t, uint64_t>> g_code_patches;
static void undo_code_patches() {
    for (auto it = g_code_patches.rbegin(); it != g_code_patches.rend(); ++it) memcpy((void*)it->first, &it->second, 5);
    g_code_patches.clear();
}
void fuzz_patch_jmp(uint32_t addr, const void* to) {
    uint64_t was = 0;
    memcpy(&was, (void*)addr, 5);
    g_code_patches.push_back({addr, was});
    *(uint8_t*)addr = 0xe9;                                   // jmp to
    *(int32_t*)(addr + 1) = (int32_t)((uint32_t)to - (addr + 5));
}
void fuzz_use_rewrite(const char* name) {
    PortFn* f = find(name);
    if (!f) { fprintf(stderr, "fuzz_use_rewrite: no rewrite named %s\n", name); ExitProcess(3); }
    fuzz_patch_jmp(f->addr, f->thunk_new);
}

static int fuzz_target(const FuzzTarget& t, uint64_t iterations, uint64_t seed) {
    // "name@variant": another generator for the same function
    std::string base = t.name;
    if (base.find('@') != std::string::npos) base.resize(base.find('@'));
    PortFn* f = find(base.c_str());
    if (!f) { printf("%-22s no PORT_FN rewrite of that name\n", t.name); return 1; }
    Rng rng(seed ^ (uint64_t)std::hash<std::string>()(t.name));
    uint64_t bad = 0, shown = 0, impure = 0;
    for (uint64_t it = 0; it < iterations; it++) {
        FuzzCase c;
        undo_code_patches();
        t.make(rng, c);
        static bool trace = GetEnvironmentVariableA("FUZZ_TRACE", 0, 0) != 0;   // each case, before it runs
        if (trace) fprintf(stderr, "%s %llu: %s\n", t.name, it, c.describe.c_str());
        for (uint32_t pg : dirty_pages()) memcpy(ref_page(pg), (void*)pg, k_page);   // the case's own setup
        std::vector<std::vector<uint8_t>> rstart, rorig;
        for (auto& r : c.regions) rstart.emplace_back((uint8_t*)r.p, (uint8_t*)r.p + r.n);

        // the original: what it leaves, then back to the start (the FPU control word too: _control87)
        uint16_t cw0;
        __asm fnstcw cw0
        uint32_t r_orig = 0;
        const bool asm_fn = (f->flags & PORT_ASM) != 0;
        X87Io x_orig = c.x87;
        watch_arm();
        bool ran = asm_fn ? run_x87(&x_orig, f->addr) : run_original(f, c.args, &r_orig);
        watch_disarm();
        if (ran && c.normalize) c.normalize();
        if (trace) fprintf(stderr, "  the original %s\n", ran ? "ran" : "stopped");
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
        __asm fldcw cw0
        uint32_t r_new = 0;
        X87Io x_new = c.x87;
        watch_arm();
        bool ran_new = asm_fn ? run_x87(&x_new, (uint32_t)f->thunk_new) : run_rewrite(f, c.args, &r_new);
        watch_disarm();
        if (ran_new && c.normalize) c.normalize();
        __asm fldcw cw0
        std::vector<uint32_t> d2 = dirty_pages();
        std::string why;
        char m[200];
        if (!ran_new) { sprintf(m, "the rewrite reached %s, the original didn't", g_trap_name); why = m; }
        std::string ret_why;
        if (ran_new && !(f->flags & PORT_VOID) && r_new != r_orig) { sprintf(m, "returned 0x%x, the original 0x%x", r_new, r_orig); ret_why = m; }
        if (ran_new && asm_fn) ret_why = x87_differs(x_new, x_orig);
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
                static bool dump = GetEnvironmentVariableA("FUZZ_DUMP_DIFF", 0, 0) != 0;
                if (dump) {                                  // the bytes around it, both sides
                    const size_t from = k < 48 ? 0 : (k - 48) & ~(size_t)15;
                    for (int side = 0; side < 2; side++) {
                        const uint8_t* p = side ? rorig[i].data() : (const uint8_t*)c.regions[i].p;
                        fprintf(stderr, "%s", side ? "  orig:" : "  ours:");
                        for (size_t j = from; j < from + 96 && j < c.regions[i].n; j++) fprintf(stderr, "%s%02x", j % 16 ? " " : "\n   ", p[j]);
                        fprintf(stderr, "\n");
                    }
                }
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
    undo_code_patches();
    printf("%-22s %llu cases: %s\n", t.name, iterations,
           bad ? (std::to_string(bad) + " DIFFERENT").c_str() : "all IDENTICAL");
    if (impure) printf("%-22s (%llu cases where the original reached an import or faulted were skipped)\n", t.name, impure);
    return bad ? 1 : 0;
}

// Start this program again, suspended, with 0x400000-0x500000 reserved before Windows sets the process up.
// ---- snapshots (stage 2.5): the game's state mid-game, from a session replay ---------------------------------
// A .snap file (session.cpp's [session] snapshot=<n>): a header {magic, version, frame, static address, static size,
// heap address, heap size, 0}, the static data, the heap block. Loading one puts the static data in the image and
// the heap block at its address (reserved at start-up), and adds the heap block to the case's compared regions.
// The files are found under BMPORT_SNAPSHOTS, else ..\atomic-bomberman\installs\port\sessions\*\snap; a few
// are kept in memory at a time.
struct SnapFile { std::string path; std::vector<uint8_t> bytes; };
static std::vector<std::string> g_snap_paths;
static std::vector<SnapFile> g_snap_cache;
static uint32_t g_snap_committed;
static void snap_list() {
    if (!g_snap_paths.empty()) return;
    char root[MAX_PATH];
    if (!GetEnvironmentVariableA("BMPORT_SNAPSHOTS", root, MAX_PATH)) strcpy(root, "..\\atomic-bomberman\\installs\\port\\sessions");
    WIN32_FIND_DATAA d, e;
    HANDLE h = FindFirstFileA((std::string(root) + "\\*").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || d.cFileName[0] == '.') continue;
        const std::string dir = std::string(root) + "\\" + d.cFileName + "\\snap\\";
        HANDLE g = FindFirstFileA((dir + "*.snap").c_str(), &e);
        if (g == INVALID_HANDLE_VALUE) continue;
        do g_snap_paths.push_back(dir + e.cFileName); while (FindNextFileA(g, &e));
        FindClose(g);
    } while (FindNextFileA(h, &d));
    FindClose(h);
    std::sort(g_snap_paths.begin(), g_snap_paths.end());
}
int fuzz_snapshot_count() { snap_list(); return (int)g_snap_paths.size(); }
const char* fuzz_snapshot_load(int k, FuzzCase& c) {
    snap_list();
    if (g_snap_paths.empty()) return nullptr;
    const std::string& path = g_snap_paths[(size_t)k % g_snap_paths.size()];
    SnapFile* sf = nullptr;
    for (SnapFile& s : g_snap_cache) if (s.path == path) sf = &s;
    if (!sf) {
        if (g_snap_cache.size() >= 6) g_snap_cache.erase(g_snap_cache.begin());
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) return nullptr;
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        SnapFile s{path, std::vector<uint8_t>((size_t)(n > 0 ? n : 0))};
        if (n <= 32 || fread(s.bytes.data(), 1, (size_t)n, f) != (size_t)n) { fclose(f); return nullptr; }
        fclose(f);
        g_snap_cache.push_back(std::move(s));
        sf = &g_snap_cache.back();
    }
    const uint32_t* h = (const uint32_t*)sf->bytes.data();
    if (h[0] != 0x50414e53 || h[1] != 1 || 32 + (size_t)h[4] + h[6] > sf->bytes.size()) return nullptr;
    memcpy((void*)(uintptr_t)h[3], sf->bytes.data() + 32, h[4]);
    if (h[6] > g_snap_committed) {
        if (!VirtualAlloc((void*)(uintptr_t)h[5], h[6], MEM_COMMIT, PAGE_EXECUTE_READWRITE)) return nullptr;
        g_snap_committed = h[6];
    }
    memcpy((void*)(uintptr_t)h[5], sf->bytes.data() + 32 + h[4], h[6]);
    c.regions.push_back({(void*)(uintptr_t)h[5], h[6]});
    c.region_names.push_back("the game's heap (the snapshot's)");
    return path.c_str();
}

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
    // and the DOS text screens' 0xb0000 (GNW's debug output writes there), if it's free
    VirtualAllocEx(pi.hProcess, (void*)0xb0000, 0x10000, MEM_RESERVE, PAGE_READWRITE);
    // and the snapshots' heap block (the game's heap where a snapshot replay put it: session.cpp)
    VirtualAllocEx(pi.hProcess, (void*)0x50000000, 0x10000000, MEM_RESERVE, PAGE_READWRITE);
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD rc = 2;
    GetExitCodeProcess(pi.hProcess, &rc);
    return (int)rc;
}

int main(int argc, char** argv) {
    if (!GetEnvironmentVariableA("BMPORT_FUZZ_CHILD", 0, 0)) return relaunch();
    setvbuf(stdout, 0, _IONBF, 0);                     // a crash mustn't swallow the report
    SetThreadAffinityMask(GetCurrentThread(), 1);      // one core: CPUID's EBX holds the APIC ID of the one it ran on
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_main_thread, 0, FALSE,
                    DUPLICATE_SAME_ACCESS);
    CloseHandle(CreateThread(0, 0, watchdog, 0, 0, 0));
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
