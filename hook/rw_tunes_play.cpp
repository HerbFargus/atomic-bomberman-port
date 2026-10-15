// bmport -- rewrites from tunes.c, playback (see tunes_lib.h): the sound library's start-up and shutdown, the
// sound cache (whole files read with the C library and played as memory sounds), the sound effects (one number,
// or a random least-played one of a series), the streamed music, the start-up preloads, and the staging of music
// from the CD (.cds) onto the hard disk (.hds).
//
// The sound library is called by its original addresses (sound_allocate, sound_set_channels, sound_load,
// sound_set_data, sound_set_callback, sound_set_looping, sound_play, sound_delete, sound_update, soundInit,
// sound_exit); so are the sound list's functions (rw_tunes_list.cpp) and every tunes function called from here.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "sound_lib.h"
#include "tunes_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
uint32_t debug_print(int n, const uint32_t* args) { return cdecl_call(game::gnw_debug_print_addr, n, args); }
uint32_t debug_print1(uint32_t fmt, uint32_t a) {
    const uint32_t args[2] = {fmt, a};
    return debug_print(2, args);
}
uint32_t data_path(uint32_t name) { return watcall(game::misc_data_path_addr, name); }
uint32_t file_fd(uint32_t fp) { return *(uint32_t*)(fp + 0x10); }   // FILE._handle
bool in_list(int32_t n) { return n >= 0 && n < tunes_count; }
// `name` (a sound list name) into buf without its extension (cut at the first '.')
void base_name(char* buf, uint32_t name) {
    watcall(game::strcpy_addr, u(buf), name);
    const uint32_t dot = watcall(game::strchr_addr, u(buf), '.');
    if (dot) *(char*)dot = 0;
}

// tunes_cache_stat_add 0x427138: one hit (1) or miss (0) into the 100-entry history ring. EAX: the value.
uint32_t tunes_cache_stat_add_(uint32_t v) {
    tunes_cache_history[tunes_cache_history_at] = (int32_t)v;
    tunes_cache_history_at++;
    if (tunes_cache_history_at >= TUNES_CACHE_HISTORY) tunes_cache_history_at = 0;
    return v;
}

// tunes_cache_hits 0x42717d: the sum of the history ring (hits in the last 100 loads).
uint32_t tunes_cache_hits_() {
    int32_t sum = 0;
    for (int32_t i = 0; i < 100; i++) sum += tunes_cache_history[i];
    return (uint32_t)sum;
}

// tunes_sound_init 0x4272dd (eax = on): off -> nothing (EAX 0). On: tunes.c's memory hooks to the sound
// library, sound.ini read (always -1), then soundInit(-1, 16 buffers, 0x8000, 0x8000 bytes, 22050 Hz). EAX:
// soundInit's.
uint32_t tunes_sound_init_(uint32_t on) {
    if (!on) return on;
    watcall(game::sound_set_memory_procs_addr, game::tunes_mem_alloc_addr, game::tunes_mem_realloc_addr,
            game::tunes_mem_free_addr);
    const uint32_t ini = watcall(game::tunes_read_sound_ini_addr, 0x45a446);   // "sound.ini"
    const uint32_t args[1] = {0x5622};
    return watcall_stack(game::soundInit_addr, 1, args, ini, 0x10, 0x8000, 0x8000);
}

// tunes_stop_music 0x427342: the music deleted and cleared. EAX: sound_delete's, or the caller's (no music).
uint32_t tunes_stop_music_(uint32_t eax_in) {
    if (!tunes_music) return eax_in;
    const uint32_t r = watcall(game::sound_delete_addr, tunes_music);
    tunes_music = 0;
    return r;
}

// tunes_sfx_done_callback 0x427374 (eax = cb_data, edx = event): the sound effects' callback: event 1 (done)
// takes one off tunes_sfx_playing (not below 0). EAX: cb_data.
uint32_t tunes_sfx_done_callback_(uint32_t data, uint32_t event) {
    if (event == SND_EVENT_DONE && tunes_sfx_playing > 0) tunes_sfx_playing--;
    return data;
}

// tunes_start_music 0x4273a4 (eax = path): "ACTUALLY PLAYING TUNE '%s'", the old music deleted, then a new
// STREAMED sound (flags 16-bit | looping), stereo, loaded from path, looping 0xffff, played (results all
// unchecked: a failed allocate goes on with 0). EAX: sound_play's.
uint32_t tunes_start_music_(uint32_t path) {
    const uint32_t r = debug_print1(0x45a450, path);
    watcall(game::tunes_stop_music_addr, r);
    tunes_music = watcall(game::sound_allocate_addr, SND_TYPE_STREAMED, SND_FLAG_16BIT | SND_FLAG_LOOPING);
    watcall(game::sound_set_channels_addr, tunes_music, 3);
    watcall(game::sound_load_addr, tunes_music, path);
    watcall(game::sound_set_looping_addr, tunes_music, 0xffff);
    return watcall(game::sound_play_addr, tunes_music);
}

// tunes_play_music 0x42741e / tunes_play_music_hds 0x4274ab (eax = number): the sound's name with its
// extension replaced by `ext` (".snd" / ".hds"), through misc_data_path, to tunes_start_music. EAX: the
// number (out of the list), &tunes_files[n] (no name), else tunes_start_music's.
uint32_t play_music_ext(int32_t n, uint32_t ext) {
    char buf[0x64];
    if (!in_list(n)) return (uint32_t)n;
    if (tunes_files[n] == 0) return u(&tunes_files[n]);
    base_name(buf, tunes_files[n]);
    watcall(game::strcat_addr, u(buf), ext);
    return watcall(game::tunes_start_music_addr, data_path(u(buf)));
}
uint32_t tunes_play_music_(int32_t n) { return play_music_ext(n, 0x45a46c); }       // ".snd"
uint32_t tunes_play_music_hds_(int32_t n) { return play_music_ext(n, 0x45a471); }   // ".hds"

// tunes_play_music_random 0x427538 (eax = first): one name of the series from `first` (the run up to the first
// number without a name) picked by rand() % run (signed), its own name (".snd") as the music. EAX as
// tunes_play_music.
uint32_t tunes_play_music_random_(int32_t first) {
    int32_t run = 0;
    if (!in_list(first)) return (uint32_t)first;
    if (tunes_files[first] == 0) return u(&tunes_files[first]);
    for (int32_t i = first; i < tunes_count && tunes_files[i] != 0; i++) run++;
    const int32_t r = (int32_t)watcall(game::rand_addr);
    const int32_t k = first + r % run;
    return watcall(game::tunes_start_music_addr, data_path(tunes_files[k]));
}

// tunes_cache_evict 0x4275e3 (eax = n): n times, the used entry with the lowest stamp below the clock (signed)
// is freed (mem_free line 0x11a, tunes_cache_used -= size, data 0, name "", size 0); none -> stop. (n is
// decremented until it hits -1: a negative n runs ~4G rounds.) EAX: n (0 asked for), the last freed entry, or
// the scan's end index when nothing was found (the slot count, 0 if not positive).
uint32_t tunes_cache_evict_(int32_t n) {
    uint32_t eax = (uint32_t)n;
    for (;;) {
        n--;
        if (n == -1) return eax;
        int32_t oldest = tunes_cache_clock, best = -1, i = 0;
        tunes_cache_entry* e = tunes_cache;
        for (; i < tunes_cache_slots; i++, e++) {
            if (e->name[0] != 0 && e->stamp < oldest) {
                oldest = e->stamp;
                best = i;
            }
        }
        if (best == -1) return (uint32_t)i;
        e = tunes_cache + best;
        watcall(game::mem_free_addr, u(e->data), TUNES_FILE_TAG, 0x11a);
        tunes_cache_used -= e->size;
        e->data = 0;
        e->name[0] = 0;
        e->size = 0;
        eax = u(e);
    }
}

// tunes_cache_load 0x4276bc (eax = path): sound_update first (EAX = the path), then ++clock. An entry whose
// name matches (stricmp, free ones too: "") -> history 1 and that entry. Else evict one at a time while
// tunes_cache_used >= the budget (signed; never ends if nothing can be evicted), then up to 10 tries: the
// first free entry takes the name, fopen(path, "rb"): size = filelength, data = mem_malloc(size) (line 0x148,
// unchecked), used += size, history 0, fread(data, size, 1), fclose -> the entry; fopen failed -> name
// cleared, 0. No free entry: evict one and try again. 10 tries without one: 0.
uint32_t tunes_cache_load_(uint32_t path) {
    watcall(game::sound_update_addr, path);
    tunes_cache_clock++;
    tunes_cache_entry* e = tunes_cache;
    for (int32_t i = 0; i < tunes_cache_slots; i++, e++) {
        if (watcall(game::stricmp_addr, u(e), path) == 0) {
            watcall(game::tunes_cache_stat_add_addr, 1);
            return u(e);
        }
    }
    while (tunes_cache_used >= tunes_cache_budget) watcall(game::tunes_cache_evict_addr, 1);
    for (int32_t t = 0; t < 10; t++) {
        e = tunes_cache;
        for (int32_t i = 0; i < tunes_cache_slots; i++, e++) {
            if (e->name[0] != 0) continue;
            watcall(game::strcpy_addr, u(e), path);
            const uint32_t fp = watcall(game::fopen_addr, u(e), 0x45a476);   // "rb"
            if (!fp) {
                e->name[0] = 0;
                return 0;
            }
            e->size = (int32_t)watcall(game::filelength_addr, file_fd(fp));
            e->data = (uint8_t*)watcall(game::mem_malloc_addr, (uint32_t)e->size, TUNES_FILE_TAG, 0x148);
            tunes_cache_used += e->size;
            watcall(game::tunes_cache_stat_add_addr, 0);
            watcall(game::fread_addr, u(e->data), (uint32_t)e->size, 1, fp);
            watcall(game::fclose_addr, fp);
            return u(e);
        }
        watcall(game::tunes_cache_evict_addr, 1);
    }
    return 0;
}

// tunes_play_file 0x427859 (eax = path): value 8 < tunes_sfx_playing (signed) -> nothing (EAX value 8). The
// file through the cache (none -> 0); its stamp = the clock; a MEMORY | AUTO_DELETE sound (16-bit), stereo,
// set_data(the cached bytes, size), callback tunes_sfx_done_callback (cb_data 0), ++tunes_sfx_playing,
// sound_play. EAX: sound_play's.
uint32_t tunes_play_file_(uint32_t path) {
    const uint32_t most = watcall(game::value_get_addr, 8);
    if ((int32_t)most < tunes_sfx_playing) return most;
    tunes_cache_entry* const e = (tunes_cache_entry*)watcall(game::tunes_cache_load_addr, path);
    if (!e) return 0;
    e->stamp = tunes_cache_clock;
    const uint32_t s = watcall(game::sound_allocate_addr, SND_TYPE_MEMORY | SND_TYPE_AUTO_DELETE, SND_FLAG_16BIT);
    watcall(game::sound_set_channels_addr, s, 3);
    watcall(game::sound_set_data_addr, s, u(e->data), (uint32_t)e->size);
    watcall(game::sound_set_callback_addr, s, game::tunes_sfx_done_callback_addr, 0);
    tunes_sfx_playing++;
    return watcall(game::sound_play_addr, s);
}

// tunes_play_exact 0x4278f2 / tunes_play_stream 0x427b8c (eax = number): that sound as an effect
// (tunes_play_file) / a stream (tunes_start_stream), then tunes_play_counts[n] = the arena frame number (as
// written: not a count). EAX: the number (out of the list), &tunes_files[n] (no name), &tunes_play_counts[n].
uint32_t play_numbered(int32_t n, uint32_t player) {
    if (!in_list(n)) return (uint32_t)n;
    if (tunes_files[n] == 0) return u(&tunes_files[n]);
    watcall(player, data_path(tunes_files[n]));
    tunes_play_counts[n] = tunes_frame_no;
    return u(&tunes_play_counts[n]);
}
uint32_t tunes_play_exact_(int32_t n) { return play_numbered(n, game::tunes_play_file_addr); }
uint32_t tunes_play_stream_(int32_t n) { return play_numbered(n, game::tunes_start_stream_addr); }

// tunes_play 0x427961 / tunes_play_stream_random 0x427bfb (eax = first): the series from `first` (the run up to
// the first number without a name): the lowest play count in it (signed), then up to 200 rand() % run picks
// (signed) until one has that count (else the 200th pick stands); that one played as an effect / a stream and
// its count ++. EAX: the number (out of the list), &tunes_files[first] (no name), &tunes_play_counts[pick].
uint32_t play_series(int32_t first, uint32_t player) {
    if (!in_list(first)) return (uint32_t)first;
    if (tunes_files[first] == 0) return u(&tunes_files[first]);
    int32_t run = 0;
    for (int32_t i = first; i < tunes_count && tunes_files[i] != 0; i++) run++;
    // (run is at least 1 here: the run == 0 exit of the original is unreachable)
    int32_t least = tunes_play_counts[first];
    for (int32_t i = 0; i < run; i++)
        if (tunes_play_counts[first + i] < least) least = tunes_play_counts[first + i];
    int32_t pick = 0;
    for (int32_t t = 0; t < 200; t++) {
        const int32_t r = (int32_t)watcall(game::rand_addr);
        pick = first + r % run;
        if (tunes_play_counts[pick] == least) break;
    }
    watcall(player, data_path(tunes_files[pick]));
    tunes_play_counts[pick]++;
    return u(&tunes_play_counts[pick]);
}
uint32_t tunes_play_(int32_t n) { return play_series(n, game::tunes_play_file_addr); }
uint32_t tunes_play_stream_random_(int32_t n) { return play_series(n, game::tunes_start_stream_addr); }

// tunes_play_throttled 0x427abb (eax = first): tunes_play unless it was last played less than 3 frames ago
// (last <= frame and last + 3 > frame, signed; a last frame AHEAD of the frame plays), then last = frame.
// EAX: the number (out of the list), last + 3 (throttled), &tunes_last_frame[n].
uint32_t tunes_play_throttled_(int32_t n) {
    if (!in_list(n)) return (uint32_t)n;
    if (tunes_last_frame[n] <= tunes_frame_no) {
        const int32_t due = (int32_t)((uint32_t)tunes_last_frame[n] + 3);
        if (due > tunes_frame_no) return (uint32_t)due;
    }
    watcall(game::tunes_play_addr, (uint32_t)n);
    tunes_last_frame[n] = tunes_frame_no;
    return u(&tunes_last_frame[n]);
}

// tunes_start_stream 0x427b36 (eax = path): a STREAMED | AUTO_DELETE sound (16-bit), stereo, loaded from path,
// not looping, played (nothing kept). EAX: sound_play's.
uint32_t tunes_start_stream_(uint32_t path) {
    const uint32_t s = watcall(game::sound_allocate_addr, SND_TYPE_STREAMED | SND_TYPE_AUTO_DELETE, SND_FLAG_16BIT);
    watcall(game::sound_set_channels_addr, s, 3);
    watcall(game::sound_load_addr, s, path);
    watcall(game::sound_set_looping_addr, s, 0);
    return watcall(game::sound_play_addr, s);
}

// tunes_cache_flush 0x427d55: every entry with a name and data freed (mem_free line 0x209, used -= size, data
// 0, name "", size 0). EAX: the loop's end index (the slot count, 0 if not positive).
uint32_t tunes_cache_flush_() {
    int32_t i = 0;
    tunes_cache_entry* e = tunes_cache;
    for (; i < tunes_cache_slots; i++, e++) {
        if (e->name[0] == 0 || e->data == 0) continue;
        watcall(game::mem_free_addr, u(e->data), TUNES_FILE_TAG, 0x209);
        tunes_cache_used -= e->size;
        e->data = 0;
        e->name[0] = 0;
        e->size = 0;
    }
    return (uint32_t)i;
}

// tunes_shutdown 0x427ebc (registered with misc_register_deinit): the music deleted, the cache flushed and its
// entries freed (line 0x235, pointer cleared), the sound list freed, sound_exit. EAX: sound_exit's.
uint32_t tunes_shutdown_() {
    if (tunes_music) {
        watcall(game::sound_delete_addr, tunes_music);
        tunes_music = 0;
    }
    watcall(game::tunes_cache_flush_addr);
    uint32_t r = watcall(game::mem_free_addr, u(tunes_cache), TUNES_FILE_TAG, 0x235);
    tunes_cache = 0;
    r = watcall(game::tunes_free_list_addr, r);
    return watcall(game::sound_exit_addr, r);
}

// tunes_preload_series 0x42876b (eax = first): every name from `first` up to the first number without one
// (no bound against tunes_count) loaded into the cache. EAX: &tunes_files[] at the stop.
uint32_t tunes_preload_series_(int32_t n) {
    while (tunes_files[n] != 0) {
        watcall(game::tunes_cache_load_addr, data_path(tunes_files[n]));
        n++;
    }
    return u(&tunes_files[n]);
}

// tunes_preload_common 0x4287b9: progress bar titled message 200; the series 200, 400, 700, 1400 and 2300
// preloaded (progress 5, 20, 40, 60, 80, 100 around them). EAX: misc_progress's.
uint32_t tunes_preload_common_() {
    watcall(game::misc_progress_title_addr, watcall(game::misc_get_message_addr, 0xc8));
    watcall(game::misc_progress_addr, 5);
    watcall(game::tunes_preload_series_addr, 0xc8);
    watcall(game::misc_progress_addr, 0x14);
    watcall(game::tunes_preload_series_addr, 0x190);
    watcall(game::misc_progress_addr, 0x28);
    watcall(game::tunes_preload_series_addr, 0x2bc);
    watcall(game::misc_progress_addr, 0x3c);
    watcall(game::tunes_preload_series_addr, 0x578);
    watcall(game::misc_progress_addr, 0x50);
    watcall(game::tunes_preload_series_addr, 0x8fc);
    return watcall(game::misc_progress_addr, 0x64);
}

// tunes_preload_all 0x42884b: progress bar titled message 200; two passes over every named sound: its file
// opened ("rb", through misc_data_path) for its length and closed; one under 300,000 bytes (signed): pass 1
// adds it to the total, pass 2 to the done count, loads it into the cache and (total non-zero) shows
// done * 100 / total (signed, wrapping). Then progress 100. EAX: misc_progress's.
uint32_t tunes_preload_all_() {
    watcall(game::misc_progress_title_addr, watcall(game::misc_get_message_addr, 0xc8));
    int32_t total = 0, done = 0;
    for (int32_t pass = 1; pass <= 2; pass++) {
        for (int32_t i = 0; i < tunes_count; i++) {
            if (tunes_files[i] == 0) continue;
            const uint32_t fp = watcall(game::fopen_addr, watcall(game::misc_data_path_addr, tunes_files[i], 0x45a476),
                                        0x45a476);   // "rb" (EDX kept through misc_data_path)
            if (!fp) continue;
            const int32_t size = (int32_t)watcall(game::filelength_addr, file_fd(fp));
            watcall(game::fclose_addr, fp);
            if (size >= 300000) continue;
            if (pass == 1) {
                total += size;
                continue;
            }
            done += size;
            watcall(game::tunes_cache_load_addr, data_path(tunes_files[i]));
            if (total != 0) watcall(game::misc_progress_addr, (uint32_t)((int32_t)((uint32_t)done * 100u) / total));
        }
    }
    return watcall(game::misc_progress_addr, 0x64);
}

// tunes_init 0x42896e: cache slots = value 5 clamped to 10..200, budget = value 6 clamped to 500,000..20,000,000
// (signed; value_get called again for each use, as written); "soundonoff" from the config (cfg_get_info into
// a cleared 100-byte buffer, atoi) -> tunes_sound_on -> tunes_sound_init; the cache entries mem_calloc'd
// (0x70 x slots, line 0x350); time() -> tunes_reload_time; the sound list loaded; sound_update registered as
// a ticker and tunes_shutdown as a deinit; value 4 preloads everything, value 3 the common series. EAX:
// tunes_preload_common's, or value 3's 0.
uint32_t tunes_init_() {
    char buf[0x64];
    int32_t a, slots, b, budget;
    a = (int32_t)watcall(game::value_get_addr, 5) > 10 ? (int32_t)watcall(game::value_get_addr, 5) : 10;
    if (a > 200) slots = 200;
    else slots = (int32_t)watcall(game::value_get_addr, 5) > 10 ? (int32_t)watcall(game::value_get_addr, 5) : 10;
    tunes_cache_slots = slots;
    b = (int32_t)watcall(game::value_get_addr, 6) > 500000 ? (int32_t)watcall(game::value_get_addr, 6) : 500000;
    if (b > 20000000) budget = 20000000;
    else budget = (int32_t)watcall(game::value_get_addr, 6) > 500000 ? (int32_t)watcall(game::value_get_addr, 6) : 500000;
    tunes_cache_budget = budget;
    buf[0] = 0;
    watcall(game::cfg_get_info_addr, 0x45a5d7, u(buf));   // "soundonoff"
    tunes_sound_on = (int32_t)watcall(game::atoi_addr, u(buf));
    watcall(game::tunes_sound_init_addr, (uint32_t)tunes_sound_on, 0);
    tunes_cache = (tunes_cache_entry*)watcall(game::mem_calloc_addr, 0x70, (uint32_t)tunes_cache_slots, TUNES_FILE_TAG, 0x350);
    const uint32_t t = watcall(game::time_addr, 0x463084);
    watcall(game::tunes_load_list_addr, t);
    watcall(game::gnw_add_ticker_addr, game::sound_update_addr);
    watcall(game::misc_register_deinit_addr, game::tunes_shutdown_addr);
    if (watcall(game::value_get_addr, 4)) watcall(game::tunes_preload_all_addr);
    const uint32_t r = watcall(game::value_get_addr, 3);
    if (!r) return r;
    return watcall(game::tunes_preload_common_addr);
}

// tunes_cache_bytes 0x428bcb: tunes_cache_used.
uint32_t tunes_cache_bytes_() { return (uint32_t)tunes_cache_used; }

// tunes_stage_alloc 0x428bed: the first staging record not in use, zeroed (memset); 0 when all 100 are.
uint32_t tunes_stage_alloc_() {
    tunes_stage_rec* r = tunes_stage;
    for (int32_t i = 0; i < TUNES_STAGE_COUNT; i++, r++) {
        if (r->in_use == 0) {
            watcall(game::memset_addr, u(r), 0, 0x20);
            return u(r);
        }
    }
    return 0;
}

// tunes_stage_oldest 0x428c54: the in-use record with the lowest time (unsigned; the first in use wins ties),
// or 0. time() is called first into the running minimum, which the first in-use record overwrites.
uint32_t tunes_stage_oldest_() {
    uint32_t t = 0;
    watcall(game::time_addr, u(&t));
    tunes_stage_rec* best = 0;
    tunes_stage_rec* r = tunes_stage;
    for (int32_t i = 0; i < TUNES_STAGE_COUNT; i++, r++) {
        if (r->in_use == 0) continue;
        if (best == 0 || r->time < t) {
            best = r;
            t = r->time;
        }
    }
    return u(best);
}

// tunes_sound_stageup 0x428ce3 (eax = name, "<base>.snd"): copies <base>.cds to <base>.hds (both through
// misc_data_path) so the music streams from the hard disk. "SOUND STAGEUP: %s" (base). The first time
// (tunes_stage_ready 0): for k = 0 .. value 0x23 - 1 (value_get each round; tunes_files[1100 + k], unbounded),
// a named one whose .hds opens ("rb") fills the next record (in use, base, time(), filelength; "found: ...")
// -- records are not bounded either -- then ready = 1. Every time: the first record named "generic" (strnicmp
// 7, in use or not) gets time() + 1000. A record in use with this base (stricmp): "found musentry ...",
// time() and done. Else, limit 27,000,000 (a dead clamp of 20,000,000 / 2 before it, stack only), total =
// the in-use sizes; a fresh record (none: "ran out of meps!"); <base>.cds opened "rb" (fails: "couldn't find
// file ..."); size = filelength; bigger than the limit: message, close, done. While size + total > limit
// (signed): the oldest record's .hds is removed (message), it's freed and total drops (none: message, close,
// done). Then the music is stopped, <base>.hds opened "wb" (fails: close, message), "File '%s' opened for
// writing...", progress bar titled message 200, 16 KB copied at a time (progress (size - left) * 100 / size,
// signed; menu_get_key after each block), the buffer freed (lines 0x47b / 0x487), the record filled (in use,
// base, time()), "successfully staged up", both files closed. EAX: the last call's (time, fclose or
// gnw_debug_print).
uint32_t tunes_sound_stageup_(uint32_t name) {
    char base[0x64];
    char hds[0x64];
    char base2[0x64];
    char path[0x64];
    base_name(base, name);
    debug_print1(0x45a5e2, u(base));                                // "SOUND STAGEUP: %s\n"
    if (tunes_stage_ready == 0) {
        tunes_stage_rec* rec = tunes_stage;
        for (int32_t k = 0; (int32_t)watcall(game::value_get_addr, 0x23) > k; k++) {
            const uint32_t f = tunes_files[TUNES_STAGE_SERIES + k];
            if (f == 0) continue;
            base_name(hds, f);
            watcall(game::strcpy_addr, u(base2), u(hds));
            watcall(game::strcat_addr, u(hds), 0x45a471);           // ".hds"
            const uint32_t fp = watcall(game::fopen_addr, watcall(game::misc_data_path_addr, u(hds), 0x45a476),
                                        0x45a476);                  // "rb" (EDX kept through misc_data_path)
            if (!fp) continue;
            rec->in_use = 1;
            watcall(game::strcpy_addr, u(rec->name), u(base2));
            watcall(game::time_addr, u(&rec->time));
            rec->size = (int32_t)watcall(game::filelength_addr, file_fd(fp));
            watcall(game::fclose_addr, fp);
            const uint32_t args[3] = {0x45a5f5, u(rec->name), (uint32_t)rec->size};   // "found: '%s' with %lu bytes\n"
            debug_print(3, args);
            rec++;
        }
        tunes_stage_ready = 1;
    }
    {
        tunes_stage_rec* r = tunes_stage;
        for (int32_t i = 0; i < TUNES_STAGE_COUNT; i++, r++) {
            if (watcall(game::strnicmp_addr, u(r->name), 0x45a611, 7) == 0) {   // "generic"
                watcall(game::time_addr, u(&r->time));
                r->time += 1000;
                break;
            }
        }
    }
    {
        tunes_stage_rec* r = tunes_stage;
        for (int32_t i = 0; i < TUNES_STAGE_COUNT; i++, r++) {
            if (r->in_use == 0) continue;
            if (watcall(game::stricmp_addr, u(r->name), u(base)) != 0) continue;
            const uint32_t args[3] = {0x45a619, u(base), (uint32_t)i};   // "found musentry '%s' already loaded at table entry #%u\n"
            debug_print(3, args);
            return watcall(game::time_addr, u(&r->time));
        }
    }
    const int32_t limit = (int32_t)TUNES_STAGE_LIMIT;
    int32_t total = 0;
    {
        tunes_stage_rec* r = tunes_stage;
        for (int32_t i = 0; i < TUNES_STAGE_COUNT; i++, r++)
            if (r->in_use != 0) total += r->size;
    }
    tunes_stage_rec* const rec = (tunes_stage_rec*)watcall(game::tunes_stage_alloc_addr);
    if (!rec) {
        const uint32_t msg = 0x45a7f6;                              // "tunes_sound_stageup(): ran out of meps!\n"
        return debug_print(1, &msg);
    }
    {
        const uint32_t args[3] = {u(path), 0x45a650, u(base)};      // "%s.cds"
        cdecl_call(game::sprintf_addr, 3, args);
    }
    watcall(game::strcpy_addr, u(path), data_path(u(path)));
    const uint32_t src = watcall(game::fopen_addr, u(path), 0x45a476);   // "rb"
    if (!src) return debug_print1(0x45a7b6, u(path));               // "... couldn't find file '%s' to precache it.\n"
    debug_print1(0x45a657, u(path));                                // "File '%s' opened for reading...\n"
    rec->size = (int32_t)watcall(game::filelength_addr, file_fd(src));
    if (rec->size > limit) {
        debug_print1(0x45a678, u(path));                            // "... is bigger than all the diskspace we can use!\n"
        return watcall(game::fclose_addr, src);
    }
    int32_t need;
    while ((need = (int32_t)((uint32_t)rec->size + (uint32_t)total)) > limit) {
        tunes_stage_rec* const old = (tunes_stage_rec*)watcall(game::tunes_stage_oldest_addr);
        if (!old) {
            const uint32_t msg = 0x45a6f9;                          // "... failed to find oldest mep\n"
            debug_print(1, &msg);
            return watcall(game::fclose_addr, src);
        }
        {
            const uint32_t args[3] = {u(path), 0x45a6c7, u(old->name)};   // "%s.hds"
            cdecl_call(game::sprintf_addr, 3, args);
        }
        watcall(game::strcpy_addr, u(path), data_path(u(path)));
        debug_print1(0x45a6ce, u(path));                            // "... deleting file '%s'\n"
        watcall(game::remove_addr, u(path));
        old->in_use = 0;
        total -= old->size;
    }
    watcall(game::tunes_stop_music_addr, (uint32_t)need);
    {
        const uint32_t args[3] = {u(path), 0x45a6c7, u(base)};      // "%s.hds"
        cdecl_call(game::sprintf_addr, 3, args);
    }
    watcall(game::strcpy_addr, u(path), data_path(u(path)));
    const uint32_t dst = watcall(game::fopen_addr, u(path), 0x45a72b);   // "wb"
    if (!dst) {
        watcall(game::fclose_addr, src);
        return debug_print1(0x45a783, u(path));                     // "... unable to create file '%s'\n"
    }
    const int32_t chunk = 0x4000;
    debug_print1(0x45a72e, u(path));                                // "File '%s' opened for writing...\n"
    watcall(game::misc_progress_title_addr, watcall(game::misc_get_message_addr, 0xc8));
    const uint32_t buf = watcall(game::mem_malloc_addr, (uint32_t)chunk, TUNES_FILE_TAG, 0x47b);
    int32_t left = rec->size;
    while (left != 0) {
        const int32_t pct = (int32_t)(((uint32_t)rec->size - (uint32_t)left) * 100u) / rec->size;
        watcall(game::misc_progress_addr, (uint32_t)pct);
        const int32_t n = left < chunk ? left : chunk;
        watcall(game::fread_addr, buf, (uint32_t)n, 1, src);
        watcall(game::fwrite_addr, buf, (uint32_t)n, 1, dst);
        left -= n;
        watcall(game::menu_get_key_addr);
    }
    watcall(game::misc_progress_addr, 0x64);
    watcall(game::mem_free_addr, buf, TUNES_FILE_TAG, 0x487);
    rec->in_use = 1;
    watcall(game::strcpy_addr, u(rec->name), u(base));
    watcall(game::time_addr, u(&rec->time));
    debug_print1(0x45a74f, u(base));                                // "... successfully staged up '%s'\n"
    watcall(game::fclose_addr, dst);
    return watcall(game::fclose_addr, src);
}

// tunes_play_wave_tune 0x4293e5: the level's music. "tunes_play_wave_tune: %d, %d" (levelno, current_field);
// name = tunes_files[1100 + current_field] (unbounded). None: music 1120 (.hds). The name's .hds path equal
// (stricmp, both through misc_data_path) to the name's own path (i.e. the list names a .hds): that file as
// the music. Else, not networked (net1_get_mode 0) and levelno not -1 (random): staged up, then music
// 1100 + current_field (.hds); otherwise music 1120 (.hds). A "<base>.cds" copy is built on the stack and
// never used. EAX: tunes_start_music's / tunes_play_music_hds's.
uint32_t tunes_play_wave_tune_() {
    char hds[0x64];
    char cds[0x64];
    {
        const uint32_t args[3] = {0x45a81f, (uint32_t)tunes_levelno, (uint32_t)tunes_current_field};
        debug_print(3, args);
    }
    const uint32_t name = tunes_files[TUNES_STAGE_SERIES + tunes_current_field];
    if (name == 0) return watcall(game::tunes_play_music_hds_addr, 0x460);
    base_name(hds, name);
    watcall(game::strcat_addr, u(hds), 0x45a471);                  // ".hds"
    base_name(cds, name);
    watcall(game::strcat_addr, u(cds), 0x45a83d);                  // ".cds"
    const uint32_t own = data_path(name);
    const uint32_t hp = watcall(game::misc_data_path_addr, u(hds), own);
    if (watcall(game::stricmp_addr, hp, own) == 0)
        return watcall(game::tunes_start_music_addr, data_path(u(hds)));
    if (watcall(game::net1_get_mode_addr) == 0 && tunes_levelno != -1) {
        watcall(game::tunes_sound_stageup_addr, name);
        return watcall(game::tunes_play_music_hds_addr, (uint32_t)(tunes_current_field + TUNES_STAGE_SERIES));
    }
    return watcall(game::tunes_play_music_hds_addr, 0x460);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(cache_stat_add) { return tunes_cache_stat_add_(a.eax); }
ADAPTER(cache_hits) { (void)a; return tunes_cache_hits_(); }
ADAPTER(sound_init) { return tunes_sound_init_(a.eax); }
ADAPTER(stop_music) { return tunes_stop_music_(a.eax); }
ADAPTER(sfx_done_callback) { return tunes_sfx_done_callback_(a.eax, a.edx); }
ADAPTER(start_music) { return tunes_start_music_(a.eax); }
ADAPTER(play_music) { return tunes_play_music_((int32_t)a.eax); }
ADAPTER(play_music_hds) { return tunes_play_music_hds_((int32_t)a.eax); }
ADAPTER(play_music_random) { return tunes_play_music_random_((int32_t)a.eax); }
ADAPTER(cache_evict) { return tunes_cache_evict_((int32_t)a.eax); }
ADAPTER(cache_load) { return tunes_cache_load_(a.eax); }
ADAPTER(play_file) { return tunes_play_file_(a.eax); }
ADAPTER(play_exact) { return tunes_play_exact_((int32_t)a.eax); }
ADAPTER(play) { return tunes_play_((int32_t)a.eax); }
ADAPTER(play_throttled) { return tunes_play_throttled_((int32_t)a.eax); }
ADAPTER(start_stream) { return tunes_start_stream_(a.eax); }
ADAPTER(play_stream) { return tunes_play_stream_((int32_t)a.eax); }
ADAPTER(play_stream_random) { return tunes_play_stream_random_((int32_t)a.eax); }
ADAPTER(cache_flush) { (void)a; return tunes_cache_flush_(); }
ADAPTER(shutdown) { (void)a; return tunes_shutdown_(); }
ADAPTER(preload_series) { return tunes_preload_series_((int32_t)a.eax); }
ADAPTER(preload_common) { (void)a; return tunes_preload_common_(); }
ADAPTER(preload_all) { (void)a; return tunes_preload_all_(); }
ADAPTER(init) { (void)a; return tunes_init_(); }
ADAPTER(cache_bytes) { (void)a; return tunes_cache_bytes_(); }
ADAPTER(stage_alloc) { (void)a; return tunes_stage_alloc_(); }
ADAPTER(stage_oldest) { (void)a; return tunes_stage_oldest_(); }
ADAPTER(sound_stageup) { return tunes_sound_stageup_(a.eax); }
ADAPTER(play_wave_tune) { (void)a; return tunes_play_wave_tune_(); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// (the history ring, the counters and the staging records are static data; the cache entries, the sound list's
// arrays and the files are the heap)
PORT_FN(tunes_cache_stat_add, cache_stat_add_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_cache_hits, cache_hits_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_cache_bytes, cache_bytes_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_sfx_done_callback, sfx_done_callback_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(tunes_stage_alloc, stage_alloc_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_stage_oldest, stage_oldest_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_cache_evict, cache_evict_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_cache_flush, cache_flush_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
// (not shadowed: they reach the sound library -- DirectSound, sound_update's callbacks --, the progress bar, the
// keyboard, the deinit/ticker lists, or write and remove files)
PORT_FN(tunes_sound_init, sound_init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(tunes_stop_music, stop_music_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_start_music, start_music_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_play_music, play_music_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_play_music_hds, play_music_hds_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_play_music_random, play_music_random_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_cache_load, cache_load_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_play_file, play_file_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_play_exact, play_exact_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_play, play_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_play_throttled, play_throttled_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_start_stream, start_stream_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_play_stream, play_stream_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_play_stream_random, play_stream_random_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_shutdown, shutdown_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_preload_series, preload_series_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_preload_common, preload_common_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_preload_all, preload_all_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_init, init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_sound_stageup, sound_stageup_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_play_wave_tune, play_wave_tune_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
