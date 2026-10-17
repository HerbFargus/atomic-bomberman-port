// fuzz -- the targets' side: an input generator per rewrite.
#pragma once
#include <stdint.h>
#include <string>
#include <vector>
#include <algorithm>
#include "../hook/watcom.h"
#include "../hook/port.h"

// xorshift64*: fast, and the same run for the same seed
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed ? seed : 0x9e3779b97f4a7c15ull) {}
    uint32_t next() { s ^= s >> 12; s ^= s << 25; s ^= s >> 27; return (uint32_t)((s * 2685821657736338717ull) >> 32); }
    int range(int lo, int hi) { return lo + (int)(next() % (uint32_t)(hi - lo + 1)); }   // inclusive
    bool chance(int percent) { return (int)(next() % 100) < percent; }
};

// One case: the arguments, the memory the target may write outside the static data (compared and
// restored between the two runs), and a description for reports. Memory the case owns lives in `keep`.
// An x87 call (test/x87shim.asm): the FPU set up with `cw` and the inputs (st[0] in ST0), the stack words
// and registers set; what comes back is the registers, how far ESP moved, and FNSAVE's image.
#pragma pack(push, 1)
struct X87Io {
    uint32_t cw, nst;
    uint8_t st[8][10];
    uint32_t eax, edx, ebx, ecx, esi, edi, ebp;
    uint32_t nstack, stack[8];
    uint32_t out[7], esp_moved;
    uint8_t fpu[108];
    uint32_t target;
};
#pragma pack(pop)
static_assert(sizeof(X87Io) == 296, "x87shim.asm's offsets");
extern "C" void __cdecl x87_call(X87Io* io);

struct FuzzCase {
    WatcomArgs args{};
    X87Io x87{};                   // (PORT_ASM targets)
    uint32_t stack[40]{};          // (__cdecl calls pass k_cdecl_words of it)
    std::vector<PortRegion> regions;
    std::vector<std::string> region_names;
    std::vector<std::vector<uint8_t>> keep;
    std::string describe;
    void (*normalize)() = nullptr;     // run after each side: clears what the original leaves undefined (stack garbage)
    // a buffer owned by the case, compared as a footprint region when `watch`
    uint8_t* buffer(size_t n, const char* name, bool watch = true) {
        keep.emplace_back(n + 16);
        uint8_t* p = keep.back().data();
        if (watch) { regions.push_back({p, (uint32_t)n}); region_names.push_back(name); }
        return p;
    }
};

struct FuzzTarget {
    const char* name;          // the PORT_FN name
    uint64_t iterations;       // 0 = the command line's -n; else at most this
    void (*make)(Rng&, FuzzCase&);
};
const FuzzTarget* fuzz_targets();   // ends with {0}

// the made-up OS memory (fuzz.cpp): VirtualAlloc/VirtualFree for both sides, from one arena
struct FuzzVm { uint16_t owner[1024]; };
void fuzz_vm_reset();
// the arena's size for the cases that follow, in 16 KB slots (64 = 1 MB, the default; up to 1024): a bigger
// arena is compared and put back each case too, so only the targets that need it take one
void fuzz_vm_set_slots(uint32_t n);
void fuzz_vm_regions(FuzzCase& c);
// the made-up files (fuzz.cpp): the file imports for both sides, from a few files in memory
struct FuzzFs {
    // `ro`: the data is outside (a real file, or a case's copy of one), read-only, `size` bytes
    struct File { uint8_t used; char name[39]; uint32_t size, attrs, ro; uint8_t data[12288]; } files[6];
    struct Find { uint8_t used, next; char pattern[38]; } finds[4];   // FindFirstFileA's handles
    struct Handle { uint8_t used, file, access; uint32_t pos; } handles[12];   // access: 2 read, 1 write
    uint32_t last_error;
    uint32_t calls, trace;      // how many calls came, and a hash of each one's kind and numbers
    uint16_t local_time[8];     // what GetLocalTime says (a SYSTEMTIME)
    uint32_t ticks;             // timeGetTime's clock (each call 1-20 ms on)
    uint8_t key_toggled[4];     // GetKeyState's low bit for Caps, Num and Scroll Lock (and the rest)
    uint32_t tz_id;             // what GetTimeZoneInformation returns, and fills in
    uint8_t tzi[0xac];
};
void fuzz_fs_reset(Rng& r);
// a read-only file in slot 0-5 whose bytes are elsewhere (kept by the caller for the case)
void fuzz_fs_put_ro(int slot, const char* name, const uint8_t* data, uint32_t size);
// files opened (read-only) that aren't in the slots: the provider gives their bytes (or null), for this case
typedef const uint8_t* (*FuzzFsFallback)(const char* name, uint32_t* size);
void fuzz_fs_fallback(FuzzFsFallback f);
void fuzz_fs_drop(int slot);
// the game mid-game (session snapshots, stage 2.5): how many there are, and the k-th loaded for this case (its
// static data in the image, its heap at its own address and compared); its path, or null
int fuzz_snapshot_count();
const char* fuzz_snapshot_load(int k, FuzzCase& c);
// one of the game's own files from the user's install (BMPORT_GAME_DIR, else ..\atomic-bomberman\installs\stock),
// read once and kept; `rel` like "DATA\ANI\BOMBS.ANI". Null when it isn't there.
const std::vector<uint8_t>* fuzz_real_file(const char* rel);
// the names of the install's files matching a pattern (like "DATA\ANI\*.ANI"), read once
const std::vector<std::string>& fuzz_real_list(const char* pattern);
void fuzz_fs_time(Rng& r);
void fuzz_fs_regions(FuzzCase& c);
uint32_t fuzz_fs_std_handle(int n);
const FuzzFs& fuzz_fs();
uint32_t fuzz_original(const char* name, uint32_t eax = 0, uint32_t edx = 0, uint32_t ebx = 0, uint32_t ecx = 0);
// memory at a fixed address (the game's DOS text screens at 0xb0000): 0 when it can't be had
void* fuzz_map_fixed(uint32_t addr, uint32_t n);
uint32_t fuzz_original_cdecl(const char* name, int n, const uint32_t* args);
// the made-up DirectSound (fuzz_dsound.cpp): reset for a case (its state then a compared region; each call fails
// with probability fail_rate/256, from `seed`), the IDirectSound object, a buffer made directly, a buffer's status
void fuzz_ds_reset(FuzzCase& c, uint32_t fail_rate, uint32_t seed);
uint32_t fuzz_ds_object();
uint32_t fuzz_ds_buffer(uint32_t flags, uint32_t bytes, const uint8_t* format18);
void fuzz_ds_set_status(uint32_t buffer, uint32_t status);
void fuzz_ds_set_fail_rate(uint32_t rate);
uint32_t __stdcall fake_DirectSoundCreate(uint32_t guid, uint32_t* out, uint32_t outer);
uint32_t __stdcall fake_timeSetEvent(uint32_t delay, uint32_t res, uint32_t cb, uint32_t user, uint32_t flags);
uint32_t __stdcall fake_timeKillEvent(uint32_t id);
// made-up joysticks (fuzz_joy.cpp): reset for a case (then a compared region), and the winmm imports
void fuzz_joy_reset(Rng& r, FuzzCase& c);
uint32_t __stdcall fake_joyGetNumDevs();
uint32_t __stdcall fake_joyGetDevCapsA(uint32_t id, uint8_t* caps, uint32_t size);
uint32_t __stdcall fake_joyGetPosEx(uint32_t id, uint32_t* info);
// for this case only, calls to an original go to its rewrite, on both sides (a callee whose stack leftovers
// would differ by the caller's frame: the caller is compared with the callee's checked rewrite under it)
void fuzz_use_rewrite(const char* name);
// for this case only, an original's entry jumps to `to` (a stub of the generator's), on both sides
void fuzz_patch_jmp(uint32_t addr, const void* to);
// ends the side running now as a normal finish (its state is compared): for stubs of calls that never return
// (exit), or input that has run out; `why` is noted in the case's log by the caller
[[noreturn]] void fuzz_end_case();
// a setup call to an original by address with `n` stack arguments (stack[0] pushed last)
uint32_t fuzz_original_stack(uint32_t addr, int n, const uint32_t* stack, uint32_t eax, uint32_t edx, uint32_t ebx,
                             uint32_t ecx, const char* name);
// a setup call to an original by address (one with no rewrite yet)
uint32_t fuzz_original_at(uint32_t addr, uint32_t eax = 0, uint32_t edx = 0, uint32_t ebx = 0, uint32_t ecx = 0, const char* name = "(by address)");

#define G(type, addr) (*(type*)(addr))
