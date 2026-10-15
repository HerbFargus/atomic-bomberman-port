// tunes_lib.h -- shared description of tunes.c's data (0x427138-0x429520): the sound cache, the music, the
// sound list and the hard-disk staging records, so every transcription of the tunes_* functions uses the same
// names. tunes.c is the game's sound layer on top of the sound library (sound_lib.h).
//
// WHAT IT IS
//  - The sound list (SOUNDLST.RES, read by tunes_load_list, hook/rw_tunes_list.cpp): sound number ->
//    mem_strdup'd "<name>.snd" (tunes_files), with a play count and a last-played frame per number. A "series"
//    is a run of consecutive numbers with names (e.g. 200.., 400..), one of which is picked at random.
//  - The sound cache: tunes_cache_slots entries of 0x70 bytes (tunes_cache, mem_calloc'd by tunes_init). Each
//    holds a whole sound file (the full path is the key, stricmp), read with the C library (fopen "rb",
//    filelength, fread). tunes_cache_used counts the bytes held; tunes_cache_load evicts the least recently
//    stamped entries while it is at or over tunes_cache_budget. Sound effects are played from it as memory
//    sounds (sound_set_data on the cached bytes, type MEMORY|AUTO_DELETE).
//  - The music: one streamed, looping sound (tunes_music), deleted before a new one starts.
//  - The staging records (tunes_stage, 100 x 0x20 bytes): "meps" -- music files copied from the CD (.cds)
//    to the hard disk (.hds) by tunes_sound_stageup, the oldest deleted to stay under 27,000,000 bytes.
//
// The file names: tunes_files[n] is "<name>.snd" as written in SOUNDLST.RES; callers turn it into a path with
// misc_data_path (0x411d17: five rotating static buffers). Music swaps the extension (cut at the first '.')
// for ".snd" / ".hds" / ".cds".
#pragma once
#include <stdint.h>
#include <stddef.h>

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

#pragma pack(push, 1)

// A sound cache entry (0x70 bytes; the array at tunes_cache, tunes_cache_slots of them). Free when name[0] == 0.
struct tunes_cache_entry {
    char name[0x64];         // +0x00 the full path it was loaded from (strcpy'd: the stricmp key); "" = free
    uint8_t* data;           // +0x64 the whole file (mem_malloc'd, "tunes.c" line 0x148), 0 when free
    int32_t size;            // +0x68 the file's length (filelength), counted in tunes_cache_used
    int32_t stamp;           // +0x6c tunes_cache_clock when last played (tunes_play_file); evicted lowest first
                             //       (signed compare with the clock). Not set by tunes_cache_load itself.
};
static_assert(sizeof(tunes_cache_entry) == 0x70, "tunes cache entry");
static_assert(offsetof(tunes_cache_entry, data) == 0x64, "cache data");
static_assert(offsetof(tunes_cache_entry, size) == 0x68, "cache size");
static_assert(offsetof(tunes_cache_entry, stamp) == 0x6c, "cache stamp");

// A staging record ("mep", 0x20 bytes, 100 of them at tunes_stage): a .hds file on the hard disk.
struct tunes_stage_rec {
    int32_t in_use;          // +0x00 1 = the .hds file exists (tunes_stage_alloc picks the first 0, memset)
    char name[0x14];         // +0x04 the base name (no extension; strcpy'd, unchecked length)
    uint32_t time;           // +0x18 time() when staged or last asked for; oldest (unsigned) deleted first.
                             //       The "generic" record gets now + 1000 on every stageup (kept longest).
    int32_t size;            // +0x1c the file's length in bytes
};
static_assert(sizeof(tunes_stage_rec) == 0x20, "tunes stage record");
static_assert(offsetof(tunes_stage_rec, time) == 0x18, "stage time");
static_assert(offsetof(tunes_stage_rec, size) == 0x1c, "stage size");

#pragma pack(pop)

enum : uint32_t {
    TUNES_FILE_TAG = 0x45a43c,       // "tunes.c": the mem_* allocator's file tag
    TUNES_STAGE_COUNT = 100,         // staging records
    TUNES_CACHE_HISTORY = 100,       // hit/miss history ring
    TUNES_STAGE_LIMIT = 0x19bfcc0,   // 27,000,000: bytes of .hds files kept on disk
    TUNES_STAGE_SERIES = 0x44c,      // 1100: the music series staged up (tunes_files[1100 + k])
};

// ---- tunes.c's globals ----
#define tunes_stage            ((tunes_stage_rec*)0x462250)  // [100] staging records (0x462250..0x462ecf)
#define tunes_cache_history    ((int32_t*)0x462ed0)          // [100] 1 = cache hit, 0 = miss (ring, summed by tunes_cache_hits)
#define tunes_stage_ready      G(int32_t, 0x463060)          // 1 once tunes_sound_stageup has registered the .hds files already on disk
#define tunes_music            G(uint32_t, 0x463064)         // the music (snd_sound*, raw), 0 = none
#define tunes_cache_budget     G(int32_t, 0x463068)          // cache byte limit: value 6 clamped to 500,000..20,000,000
#define tunes_cache            G(tunes_cache_entry*, 0x46306c) // the cache entries (mem_calloc'd by tunes_init, freed by tunes_shutdown)
#define tunes_cache_slots      G(int32_t, 0x463070)          // number of cache entries: value 5 clamped to 10..200
#define tunes_cache_clock      G(int32_t, 0x463074)          // ++ on every tunes_cache_load; stamps entries when played
#define tunes_cache_used       G(int32_t, 0x463078)          // bytes held by the cache (sum of the entries' size)
#define tunes_sfx_playing      G(int32_t, 0x46307c)          // sound effects playing: ++ in tunes_play_file, -- in tunes_sfx_done_callback
#define tunes_count            G(int32_t, 0x463080)          // the sound list's size (highest number + 1) -- rw_tunes_list.cpp
#define tunes_reload_time      G(uint32_t, 0x463084)         // time() of the last list (re)load -- rw_tunes_list.cpp
#define tunes_play_counts      G(int32_t*, 0x463088)         // [tunes_count] times played (series pick the least played);
                                                             // tunes_play_exact / tunes_play_stream store the frame number here instead
#define tunes_cache_history_at G(int32_t, 0x46308c)          // next slot of tunes_cache_history (0..99)
#define tunes_last_frame       G(int32_t*, 0x463090)         // [tunes_count] arena frame of the last tunes_play_throttled
#define tunes_files            G(uint32_t*, 0x463094)        // [tunes_count] char* "<name>.snd", 0 = no sound with that number
#define tunes_sound_on         G(int32_t, 0x463098)          // atoi of the config's "soundonoff": 0 = no soundInit at all

// Game globals tunes.c reads (not its own)
#define tunes_frame_no         G(int32_t, 0x464994)          // the arena frame counter (frame_no)
#define tunes_levelno          G(int32_t, 0x464998)          // options "levelno": -1 = random level
#define tunes_current_field    G(int32_t, 0x46499c)          // the level number being played (current_field)
#define opt_smallmemory_tunes  G(int32_t, 0x464824)          // opt_smallmemory (used by tunes_load_list)

// The values (value_get) tunes.c reads:
//   3 preload the common series at start-up / reload    4 preload every sound (under 300,000 bytes)
//   5 cache entries (10..200)                           6 cache bytes (500,000..20,000,000)
//   7 seconds between list reloads (0 = never)          8 most sound effects playing at once
//   0x23 the number of music tracks (series 1100..) tunes_sound_stageup registers
