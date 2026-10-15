// bmport -- rewrites from tunes.c, the sound list: the memory hooks handed to the sound library, the sound.ini
// reader, and SOUNDLST.RES -- the table from sound number to file name ("<name>.snd") that every sound effect
// and tune is played through. Playback and the sound cache are not here: they're called by their addresses.
//
// SOUNDLST.RES (the data's RES directory, C library "rt"): one entry per line, "<number>,<name>". A line counts
// only when its first character is a digit; the number is atoi's, the name runs from after the first ',' to the
// first '.', tab, space or ';'. Read twice: the first pass finds the highest number, the second fills the table.
//
//   0x463080 tunes_count: the table's size (highest number + 1)
//   0x463084 the time (C library time()) the list was last reloaded
//   0x463088 tunes_play_counts, 0x463090 tunes_last_frame: int[tunes_count] each, allocated with the table
//   0x463094 tunes_files: char*[tunes_count], 0 where no sound has that number
//   0x464824 opt_smallmemory: the series are culled harder
#include "bmport.h"
#include "game_api.h"
#include "port.h"

#define tunes_count       G(int32_t, 0x463080)
#define tunes_reload_time G(uint32_t, 0x463084)
#define tunes_play_counts G(uint32_t, 0x463088)
#define tunes_last_frame  G(uint32_t, 0x463090)
#define tunes_files       G(uint32_t*, 0x463094)
#define opt_smallmemory   G(int32_t, 0x464824)

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
const uint32_t k_tunes_c = 0x45a43c;        // "tunes.c" (the allocator's file tag)
const uint32_t k_eof = 0x10;                // FILE._flag's end-of-file bit (FILE +0xc)

bool at_eof(uint32_t fp) { return (*(uint8_t*)(fp + 0xc) & k_eof) != 0; }
uint32_t strchr_(uint32_t s, uint32_t c) { return watcall(game::strchr_addr, s, c); }
uint32_t debug_print(int n, const uint32_t* args) { return cdecl_call(game::gnw_debug_print_addr, n, args); }

// ---- the sound library's memory hooks ------------------------------------------------------------------------
uint32_t tunes_mem_alloc_(uint32_t size) { return watcall(game::mem_malloc_addr, size, k_tunes_c, 0x3b); }
uint32_t tunes_mem_realloc_(uint32_t p, uint32_t size) { return watcall(game::mem_realloc_addr, p, size, k_tunes_c, 0x3c); }
// (the result: mem_free's)
uint32_t tunes_mem_free_(uint32_t p) { return watcall(game::mem_free_addr, p, k_tunes_c, 0x3d); }

// `name` (sound.ini) through the db layer ("r"): every line (79 characters at most) cut at its '=', and nothing
// else done with it. The result is always -1 (the sound library's default for the setting it never reads).
int32_t tunes_read_sound_ini_(uint32_t name) {
    char line[0x64];
    const uint32_t s = watcall(game::gnw_db_fopen_addr, name, 0x45a444);   // "r"
    if (s) {
        while (watcall(game::gnw_db_fgets_addr, u(line), 0x50, s)) {
            const uint32_t eq = strchr_(u(line), '=');
            if (eq) *(char*)eq = 0;
        }
        watcall(game::gnw_db_fclose_addr, s);
    }
    return -1;
}

// Frees every file name, the play counts, the last frames and the table; the table pointer and the count are
// cleared (the other two pointers are left dangling). No table: nothing, and EAX is the caller's.
uint32_t tunes_free_list_(uint32_t eax_in) {
    if (!tunes_files) return eax_in;
    for (int32_t i = 0; i < tunes_count; i++) {
        if (tunes_files[i]) {
            watcall(game::mem_free_addr, tunes_files[i], k_tunes_c, 0x21b);
            tunes_files[i] = 0;
        }
    }
    watcall(game::mem_free_addr, tunes_play_counts, k_tunes_c, 0x21f);
    watcall(game::mem_free_addr, tunes_last_frame, k_tunes_c, 0x220);
    const uint32_t r = watcall(game::mem_free_addr, u(tunes_files), k_tunes_c, 0x221);
    tunes_files = 0;
    tunes_count = 0;
    return r;
}

// The series first..last: its names first packed to the front (each name swapped down into the first empty slot;
// runs at least once and reads first/first even past the table, as written), then -- when first is a number in
// the table with a name -- the run of names from `first` up to the first empty slot (not bounded by `last`) is
// cut to `keep` by freeing a random one (rand() % run, signed) and moving the rest down, one at a time. The
// result is gnw_debug_print's ("culling the %u series ..."). A negative `keep` divides by zero once the run is
// empty (as the original does).
uint32_t tunes_cull_series_(int32_t first, int32_t last, int32_t keep) {
    uint32_t* const t = tunes_files;
    int32_t i = first, j = first;
    do {
        if (t[i] != 0 && t[j] != 0) {
            i++;
            j++;
        } else if (t[j] != 0) {
            if (i != j) {
                const uint32_t x = t[i];
                t[i] = t[j];
                t[j] = x;
            }
            i++;
            j++;
        } else {
            j++;
        }
    } while (i <= last && j <= last);
    int32_t culled = 0, before = 0;
    if (first >= 0 && first < tunes_count && tunes_files[first] != 0) {
        int32_t n;
        do {
            n = 0;
            for (i = first; i < tunes_count; i++) {
                if (tunes_files[i] == 0) break;
                n++;
            }
            if (before == 0) before = n;
            if (n > keep) {
                const int32_t r = (int32_t)watcall(game::rand_addr, (uint32_t)n);   // (EAX holds the run)
                const int32_t k = first + r % n;
                watcall(game::mem_free_addr, tunes_files[k], k_tunes_c, 0x270);
                for (i = k; first + n - 1 > i; i++) tunes_files[i] = tunes_files[i + 1];
                tunes_files[first + n - 1] = 0;
                culled++;
            }
        } while (n > keep);
    }
    const uint32_t args[5] = {0x45a479, (uint32_t)first, (uint32_t)before, (uint32_t)keep, (uint32_t)culled};
    return debug_print(5, args);   // "culling the %u series down from %u to %u (culled out %u)\n"
}

// SOUNDLST.RES into the table (the old one freed first). The sound directory's "*.snd" files are listed (the
// count to the debug output). No SOUNDLST.RES: "Unable to open soundlst file." and exit(1) (carrying on after it
// as the original does). Pass 1 finds the highest number (signed; 0 floor) and allocates the three arrays
// (number + 1 entries, zeroed); pass 2 stores mem_strdup("<name>.snd") at the number, unchecked against the
// table's size (a number already there: the old name freed and " **** WARNING! duplicate ..." logged), counts
// it, then the copy's first ".snd" becomes ".rss" and every listed file with that name (stricmp) is marked
// '*'. With the KWD environment value set, the unmarked files go to unrefsnd.lst ("del %s", the current
// directory) and their count to the debug output. Then the series are culled (opt_smallmemory: to 1 each):
// 200-299 to 3, 400-499 to 7, 700-999 to 7, 1200-1299 to 2, 1400-1699 to 7, 2300-2599 to 8, 2700-2799 to 5,
// and 3000+50k..3049+50k (k = 0..8) to 4. The result is the last loop counter's 8 left in EAX.
uint32_t tunes_load_list_() {
    char line[0x100];
    char name[0x64];
    int32_t nfiles = 0;
    watcall(game::tunes_free_list_addr);
    {
        const uint32_t args[3] = {u(line), 0x45a4b9, watcall(game::misc_data_path_addr, 0x45a4b3)};   // "%s", "*.snd"
        cdecl_call(game::sprintf_addr, 3, args);
    }
    uint32_t* const files = (uint32_t*)watcall(game::misc_list_files_addr, u(line), u(&nfiles));
    {
        const uint32_t args[2] = {0x45a4bc, (uint32_t)nfiles};   // "Total of %u sounds found in the sound directory.\n"
        debug_print(2, args);
    }
    int32_t loaded = 0;
    uint32_t fp = watcall(game::fopen_addr, watcall(game::misc_data_path_addr, 0x45a4ee, 0x45a4fb), 0x45a4fb);   // "soundlst.res", "rt"
    if (fp) {
        tunes_count = 0;
        for (int32_t pass = 1; pass <= 2; pass++) {
            watcall(game::rewind_addr, fp);
            do {
                line[0] = 0;
                watcall(game::fgets_addr, u(line), 0xff, fp);
                if (line[0] == 0) continue;
                uint32_t p = strchr_(u(line), '\n');
                if (p) *(char*)p = 0;
                if (!(G(uint8_t, 0x45b608 + (uint8_t)(line[0] + 1)) & 0x20)) continue;   // the C library's isdigit table
                const int32_t id = (int32_t)watcall(game::atoi_addr, u(line));
                p = strchr_(u(line), ',');
                if (!p) continue;
                p++;
                if (pass == 1 && id >= tunes_count) tunes_count = id;
                if (pass != 2) continue;
                uint32_t q;
                if ((q = strchr_(p, '.')) != 0) *(char*)q = 0;
                if ((q = strchr_(p, '\t')) != 0) *(char*)q = 0;
                if ((q = strchr_(p, ' ')) != 0) *(char*)q = 0;
                if ((q = strchr_(p, ';')) != 0) *(char*)q = 0;
                {
                    const uint32_t args[3] = {u(name), 0x45a4fe, p};   // "%s.snd"
                    cdecl_call(game::sprintf_addr, 3, args);
                }
                if (tunes_files[id]) {
                    watcall(game::mem_free_addr, tunes_files[id], k_tunes_c, 0x2b7);
                    const uint32_t args[2] = {0x45a505, (uint32_t)id};   // " **** WARNING! duplicate sound # at %u!!\n"
                    debug_print(2, args);
                }
                tunes_files[id] = watcall(game::mem_strdup_addr, u(name), k_tunes_c, 0x2ba);
                loaded++;
                q = watcall(game::strstr_addr, u(name), 0x45a46c);        // ".snd"
                if (q) {
                    watcall(game::strcpy_addr, q, 0x45a52f);               // ".rss"
                    for (int32_t k = 0; k < nfiles; k++)
                        if (watcall(game::stricmp_addr, u(name), files[k]) == 0) *(char*)files[k] = '*';
                }
            } while (!at_eof(fp));
            if (pass == 1) {
                tunes_count++;
                tunes_files = (uint32_t*)watcall(game::mem_calloc_addr, 4, (uint32_t)tunes_count, k_tunes_c, 0x2d0);
                tunes_play_counts = watcall(game::mem_calloc_addr, 4, (uint32_t)tunes_count, k_tunes_c, 0x2d1);
                tunes_last_frame = watcall(game::mem_calloc_addr, 4, (uint32_t)tunes_count, k_tunes_c, 0x2d2);
            }
        }
        watcall(game::fclose_addr, fp);
    } else {
        const uint32_t msg = 0x45a534;                                     // "Unable to open soundlst file.\n"
        debug_print(1, &msg);
        watcall(game::exit_addr, 1);
    }
    if (watcall(game::misc_get_kwd_addr)) {
        int32_t unused = 0;
        fp = watcall(game::fopen_addr, 0x45a556, 0x45a553);               // "unrefsnd.lst", "wt"
        if (fp) {
            for (int32_t k = 0; k < nfiles; k++) {
                if (*(const char*)files[k] == '*') continue;
                const uint32_t args[3] = {fp, 0x45a563, files[k]};      // "del %s\n"
                cdecl_call(game::fprintf_addr, 3, args);
                unused++;
            }
            watcall(game::fclose_addr, fp);
        }
        const uint32_t args[2] = {0x45a56b, (uint32_t)unused};   // "Total of %u sounds were unused (see unrefsnd.lst file)\n"
        debug_print(2, args);
    }
    watcall(game::misc_free_list_addr, u(files), (uint32_t)nfiles);
    {
        const uint32_t args[3] = {0x45a5a3, (uint32_t)loaded, (uint32_t)tunes_count};   // "Total of %u sounds loaded into a %u-element array.\n"
        debug_print(3, args);
    }
    const bool smallmem = opt_smallmemory != 0;
    watcall(game::tunes_cull_series_addr, 200, 299, smallmem ? 1 : 3);
    watcall(game::tunes_cull_series_addr, 400, 499, smallmem ? 1 : 7);
    watcall(game::tunes_cull_series_addr, 700, 999, smallmem ? 1 : 7);
    watcall(game::tunes_cull_series_addr, 1200, 1299, smallmem ? 1 : 2);
    watcall(game::tunes_cull_series_addr, 1400, 1699, smallmem ? 1 : 7);
    watcall(game::tunes_cull_series_addr, 2300, 2599, smallmem ? 1 : 8);
    watcall(game::tunes_cull_series_addr, 2700, 2799, smallmem ? 1 : 5);
    int32_t k;
    for (k = 0; k < 9; k++)
        watcall(game::tunes_cull_series_addr, (uint32_t)(k * 50 + 3000), (uint32_t)(k * 50 + 3049), opt_smallmemory != 0 ? 1 : 4);
    return (uint32_t)(k - 1);
}

// With value 7 set (seconds) and that long passed since the last reload (unsigned: last + value < now), the
// sound cache is flushed and the list reloaded (progress bar titled with message 0xcd: 0, 50, 100), then
// value 4 preloads every sound and value 3 the common series. EAX at the return: 0 (value 7 or 3 unset),
// last + value (not yet time) or tunes_preload_common's.
uint32_t tunes_reload_list_() {
    if (!watcall(game::value_get_addr, 7)) return 0;
    uint32_t now = 0;
    watcall(game::time_addr, u(&now));
    const uint32_t due = watcall(game::value_get_addr, 7) + tunes_reload_time;
    if (due >= now) return due;
    watcall(game::misc_progress_title_addr, watcall(game::misc_get_message_addr, 0xcd));
    watcall(game::misc_progress_addr, 0);
    tunes_reload_time = now;
    watcall(game::tunes_cache_flush_addr);
    watcall(game::misc_progress_addr, 0x32);
    watcall(game::tunes_load_list_addr);
    watcall(game::misc_progress_addr, 0x64);
    if (watcall(game::value_get_addr, 4)) watcall(game::tunes_preload_all_addr);
    const uint32_t r = watcall(game::value_get_addr, 3);
    if (!r) return 0;
    return watcall(game::tunes_preload_common_addr);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(mem_alloc) { return tunes_mem_alloc_(a.eax); }
ADAPTER(mem_realloc) { return tunes_mem_realloc_(a.eax, a.edx); }
ADAPTER(mem_free) { return tunes_mem_free_(a.eax); }
ADAPTER(read_sound_ini) { return (uint32_t)tunes_read_sound_ini_(a.eax); }
ADAPTER(free_list) { return tunes_free_list_(a.eax); }
ADAPTER(cull_series) { return tunes_cull_series_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx); }
ADAPTER(load_list) { (void)a; return tunes_load_list_(); }
ADAPTER(reload_list) { (void)a; return tunes_reload_list_(); }
// the two wrappers: the call through the original address, its EAX handed back
ADAPTER(reload_list_2) { (void)a; return watcall(game::tunes_reload_list_addr); }
ADAPTER(reload_list_3) { (void)a; return watcall(game::tunes_reload_list_addr); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// (the table and its names live in the heap; sound.ini goes through the db layer, SOUNDLST.RES and
// unrefsnd.lst through the C library: both replayed in shadow checks)
PORT_FN(tunes_mem_alloc, mem_alloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_mem_realloc, mem_realloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(tunes_mem_free, mem_free_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_read_sound_ini, read_sound_ini_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_free_list, free_list_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_cull_series, cull_series_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(tunes_load_list, load_list_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
// (not shadowed: the progress bar, and the cache flush deletes sounds from the sound library)
PORT_FN(tunes_reload_list, reload_list_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_reload_list_2, reload_list_2_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(tunes_reload_list_3, reload_list_3_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
