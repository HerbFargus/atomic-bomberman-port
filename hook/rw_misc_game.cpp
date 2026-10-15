// bmport -- rewrites from misc.c, the game's grab bag: VALUELST.RES (the tuning values, by number) and
// messages.txt (the text, by number), the deinit list run on the way out, the clue/iclue debug lines and the
// fatal exit, and small string and list helpers (case, word splitting, path cleanup, file lists).
//
// (hook/rw_misc.cpp is the C runtime's misc helpers, stage 2.1e; this file is the game's misc.c.)
//
//   0x460254/0x460258 the values: int32[] (heap) and its size; an unset value is -12345 (0xffffcfc7)
//   0x460250/0x46024c the messages: char*[] (heap, each a strdup) and its size
//   0x4604ec the five 21-byte "<<FM:%u!!>>" stand-ins for missing messages, 0x460555 (unaligned) the last used
//   0x4601c0/0x460240 the deinit functions (32 at most) and their count
//   0x460248 path case: nonzero upper, 0 lower; 0x460260 the KWD environment number
//   0x460264 the debug window is still to be set up (clue sets it up on first use); 0x46025c it is: the fatal
//   exit then waits for a click
//   0x464824 opt_smallmemory: some values overridden after loading; 0x45b608 the C library's ctype table
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

#define values_ptr     G(int32_t*, 0x460254)
#define values_count   G(int32_t, 0x460258)
#define messages_ptr   G(uint32_t*, 0x460250)
#define messages_count G(int32_t, 0x46024c)
#define fm_slot        G(int32_t, 0x460555)
#define deinits        ((uint32_t*)0x4601c0)
#define deinit_count   G(int32_t, 0x460240)
#define path_upper     G(int32_t, 0x460248)
#define kwd_value      G(int32_t, 0x460260)
#define debug_pending  G(int32_t, 0x460264)
#define debug_window   G(int32_t, 0x46025c)
#define opt_smallmemory G(int32_t, 0x464824)

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
const uint32_t k_misc_c = 0x458fb0;        // "misc.c" (the allocator's file tag)
const uint32_t k_rt = 0x458fad;            // "rt"
const int32_t k_unset = -12345;
// the C library's ctype flags (the table is indexed by c + 1): 0x20 digit, 0x02 space
bool ctype(uint8_t c, uint8_t flag) { return (G(uint8_t, 0x45b608 + (uint8_t)(c + 1)) & flag) != 0; }
bool at_eof(uint32_t fp) { return (*(uint8_t*)(fp + 0xc) & 0x10) != 0; }
uint32_t debug_print(int n, const uint32_t* args) { return cdecl_call(game::gnw_debug_print_addr, n, args); }
uint32_t strchr_(uint32_t s, uint32_t c) { return watcall(game::strchr_addr, s, c); }
uint32_t atoi_(uint32_t s) { return watcall(game::atoi_addr, s); }

// ---- values and messages ---------------------------------------------------------------------------------
// A value by number; out of range or unset: fatal (clue, then misc_fatal_exit 0x69) and 0
int32_t value_get_(int32_t n) {
    if (n >= 0 && n < values_count && values_ptr[n] != k_unset) return values_ptr[n];
    char msg[100];
    const uint32_t args[3] = {u(msg), 0x458f82, (uint32_t)n};   // "invalid valueno requested: %u"
    cdecl_call(game::sprintf_addr, 3, args);
    watcall(game::clue_addr, u(msg));
    watcall(game::misc_fatal_exit_addr, 0x69);
    return 0;
}
// Set a value (out of range: nothing). EAX: the value when stored, else the number
uint32_t value_set_(int32_t n, uint32_t v) {
    if (n < 0 || n >= values_count) return (uint32_t)n;
    values_ptr[n] = (int32_t)v;
    return v;
}
// VALUELST.RES, read twice: "n,v[,v...]" lines (the first character a digit); the first pass sizes the array,
// the second fills it from value n on. The size is the largest n (not n + 1) plus 30, per pass. The array is
// reallocated (old freed) only in the first pass, filled with -12345. No file: a message box, then
// misc_fatal_exit(0) -- which carries on when it returns. Small-memory mode overrides values 7, 0x69, 0x14a,
// 3 and 4. EAX: the values pointer in small-memory mode, else the debug print's.
uint32_t misc_load_valuelst_() {
    int32_t loaded = 0;
    const uint32_t fp = watcall(game::fopen_addr, watcall(game::misc_data_path_addr, 0x458fa0), k_rt);  // "valuelst.res"
    if (fp) {
        for (int32_t pass = 1; pass <= 2; pass++) {
            watcall(game::rewind_addr, fp);
            values_count = 0;
            do {
                char line[0x100];
                line[0] = 0;
                watcall(game::fgets_addr, u(line), 0xff, fp);
                if (!line[0]) continue;
                uint32_t p = strchr_(u(line), '\n');
                if (p) *(char*)p = 0;
                if (!ctype((uint8_t)line[0], 0x20)) continue;
                int32_t n = (int32_t)atoi_(u(line));
                p = strchr_(u(line), ',');
                if (!p) continue;
                p++;
                if (n >= values_count) values_count = n;
                if (pass != 2) continue;
                do {
                    values_ptr[n] = (int32_t)atoi_(p);
                    n++;
                    loaded++;
                    p = strchr_(p, ',');
                    if (p) p++;
                } while (p);
            } while (!at_eof(fp));
            values_count += 30;
            if (pass == 1) {
                if (values_ptr) {
                    watcall(game::mem_free_addr, u(values_ptr), k_misc_c, 0xea);
                    values_ptr = 0;
                }
                values_ptr = (int32_t*)watcall(game::mem_calloc_addr, 4, (uint32_t)values_count, k_misc_c, 0xed);
                for (int32_t i = 0; i < values_count; i++) values_ptr[i] = k_unset;
            }
        }
        watcall(game::fclose_addr, fp);
    } else {
        // "Install Error!", "Unable to open VALUELST.RES file!", the two colours
        watcall(game::misc_message_box_addr, 0x458fd9, 0x458fb7, G(uint8_t, 0x49a390), G(uint8_t, 0x49d38f));
        watcall(game::misc_fatal_exit_addr, 0);
    }
    G(int32_t, 0x464954) = 0;
    const uint32_t args[3] = {0x458fe8, (uint32_t)loaded, (uint32_t)values_count};   // "Total of %u value values..."
    uint32_t r = debug_print(3, args);
    if (opt_smallmemory) {
        values_ptr[7] = values_ptr[9];
        values_ptr[0x69] = 1;
        values_ptr[0x14a] = 1;
        values_ptr[3] = 1;
        values_ptr[4] = 0;
        r = u(values_ptr);
    }
    return r;
}
// A message by number; missing: "<<FM:n!!>>" in the next of five rotating static slots
uint32_t misc_get_message_(int32_t n) {
    if (n >= 0 && n < messages_count && messages_ptr[n]) return messages_ptr[n];
    if (++fm_slot >= 5) fm_slot = 0;
    const uint32_t args[3] = {0x4604ec + (uint32_t)(fm_slot * 0x15), 0x459022, (uint32_t)n};   // "<<FM:%u!!>>"
    cdecl_call(game::sprintf_addr, 3, args);
    return 0x4604ec + (uint32_t)(fm_slot * 0x15);
}
// messages.txt (the current directory, not the data path), read twice: "n,text" or n,"text" (to the last
// quote) lines; the size is the largest n + 1. The first pass allocates the array without freeing an old one;
// the second strdups the texts in (an n seen twice leaks the first). EAX: the last debug print's.
uint32_t misc_load_messages_() {
    int32_t loaded = 0;
    const uint32_t fp = watcall(game::fopen_addr, 0x45902e, k_rt);            // "messages.txt"
    if (fp) {
        for (int32_t pass = 1; pass <= 2; pass++) {
            watcall(game::rewind_addr, fp);
            messages_count = 0;
            do {
                char line[0x100];
                line[0] = 0;
                watcall(game::fgets_addr, u(line), 0xff, fp);
                if (!line[0]) continue;
                uint32_t p = strchr_(u(line), '\n');
                if (p) *(char*)p = 0;
                if (!ctype((uint8_t)line[0], 0x20)) continue;
                const int32_t n = (int32_t)atoi_(u(line));
                p = strchr_(u(line), ',');
                if (!p) continue;
                p++;
                if (*(char*)p == '"') {
                    p++;
                    const uint32_t q = watcall(game::strrchr_addr, p, '"');
                    if (q) *(char*)q = 0;
                }
                if (n >= messages_count) messages_count = n;
                if (pass != 2) continue;
                messages_ptr[n] = watcall(game::mem_strdup_addr, p, k_misc_c, 0x158);
                loaded++;
            } while (!at_eof(fp));
            messages_count++;
            if (pass == 1)
                messages_ptr = (uint32_t*)watcall(game::mem_calloc_addr, 4, (uint32_t)messages_count, k_misc_c, 0x162);
        }
        watcall(game::fclose_addr, fp);
    } else {
        const uint32_t msg = 0x45903b;                                        // "Unable to open messages.txt file.\n"
        debug_print(1, &msg);
    }
    const uint32_t args[3] = {0x45905e, (uint32_t)loaded, (uint32_t)messages_count};   // "Total of %u messages..."
    return debug_print(3, args);
}
// Both arrays freed and emptied (the deinit misc_init registers). EAX: the last mem_free's, or what it came with
uint32_t misc_free_values_messages_(uint32_t eax) {
    if (values_ptr) {
        eax = watcall(game::mem_free_addr, u(values_ptr), k_misc_c, 0x173);
        values_ptr = 0;
        values_count = 0;
    }
    if (messages_ptr) {
        for (int32_t i = 0; i < messages_count; i++) {
            if (messages_ptr[i]) {
                watcall(game::mem_free_addr, messages_ptr[i], k_misc_c, 0x17c);
                messages_ptr[i] = 0;
            }
        }
        eax = watcall(game::mem_free_addr, u(messages_ptr), k_misc_c, 0x180);
        messages_ptr = 0;
        messages_count = 0;
    }
    return eax;
}
// Values, messages, the KWD environment number, and the free registered as a deinit
uint32_t misc_init_() {
    watcall(game::misc_load_valuelst_addr);
    watcall(game::misc_load_messages_addr);
    const uint32_t kwd = watcall(game::getenv_addr, 0x459094);               // "KWD"
    if (kwd) kwd_value = (int32_t)atoi_(kwd);
    return watcall(game::misc_register_deinit_addr, game::misc_free_values_messages_addr);
}

// ---- debug lines and the way out -------------------------------------------------------------------------
// "clue:'%s'" to the debug output; the first time debug output is pending, the debug window is set up first
uint32_t clue_(uint32_t s) {
    if (debug_pending) {
        debug_pending = 0;
        watcall(game::gnw_debug_register_func_addr, game::gnw_win_debug_addr);
        debug_window = 1;
    }
    const uint32_t args[2] = {0x459098, s};                                   // "clue:'%s'\n"
    return debug_print(2, args);
}
uint32_t iclue_(uint32_t v) {
    const uint32_t args[2] = {0x4590a3, v};                                   // "iclue:'%d'\n"
    return debug_print(2, args);
}
// The reason logged (0xa out of memory, 0x1e file not found, 0x69 internal error; others none), "Click to
// exit..." when the debug window is up, the windows closed, the deinits run, the memory report, exit(code).
// EAX: exit's, should it return.
uint32_t misc_fatal_exit_(uint32_t code) {
    uint32_t why = 0;
    if (code == 0x69) why = 0x4590af;                                         // "internal error\n"
    else if (code == 0x1e) why = 0x4590bf;                                    // "file not found\n"
    else if (code == 0xa) why = 0x4590cf;                                     // "out of memory\n"
    uint32_t eax = code;                                                      // gnw_win_exit gets what EAX holds
    if (why) eax = debug_print(1, &why);
    if (debug_window) {
        watcall(game::arena_set_paused_addr, 1);
        watcall(game::gnw_mouse_show_addr);
        eax = watcall(game::gnw_win_msg_addr, 0x4590de, 10, 10, G(uint8_t, 0x49d0da));   // "Click to exit..."
    }
    watcall(game::gnw_win_exit_addr, eax);
    watcall(game::misc_call_deinits_addr);
    const uint32_t args[2] = {0x4590ef, watcall(game::mem_get_total_addr)};  // "Memory left allocated: %u\n"
    debug_print(2, args);
    return watcall(game::exit_addr, code);
}
// A function for misc_call_deinits (after the one-shot debug setup); past 32 it is dropped.
// EAX: the function when kept, else misc_debug_init's
uint32_t misc_register_deinit_(uint32_t fn) {
    uint32_t r = watcall(game::misc_debug_init_addr, fn);              // (EAX still the function: it may leave it)
    if (deinit_count < 0x20) {
        deinits[deinit_count++] = fn;
        r = fn;
    }
    return r;
}
// The deinits, last registered first, a "." logged after each (the count is left as it is). Each is called
// with EAX = its index * 4, as the original leaves it. EAX: the last debug print's
uint32_t misc_call_deinits_() {
    const uint32_t args[2] = {0x458e78, (uint32_t)deinit_count};              // "Calling deinitializer functions..."
    debug_print(2, args);
    for (int32_t i = deinit_count - 1; i >= 0; i--) {
        if (deinits[i]) watcall(deinits[i], (uint32_t)i << 2);
        const uint32_t dot = 0x458ea4;                                         // "."
        debug_print(1, &dot);
    }
    const uint32_t nl = 0x458ea6;                                              // "\n"
    // (the stub leaves EAX as it is: the last print's)
    return watcall(game::mem_stub_4184bb_addr, debug_print(1, &nl));
}

// ---- strings and lists -----------------------------------------------------------------------------------
// In place through tolower / toupper; EAX: the string's end (its NUL)
uint32_t case_(char* s, uint32_t fn) {
    for (; *s; s++) *s = (char)watcall(fn, (uint8_t)*s);
    return u(s);
}
// Up to `max` words (at least one, when there is a word) split in place at spaces and tabs (after leading
// spaces), their starts to out[]; the count
int32_t misc_split_words_(char* s, uint32_t* out, int32_t max) {
    int32_t n = 0;
    uint32_t p = u(s);
    for (;;) {
        while (*(char*)p && ctype((uint8_t)*(char*)p, 2)) p++;
        if (!*(char*)p) return n;
        out[n++] = p;
        const uint32_t sp = strchr_(p, ' ');
        const uint32_t tab = strchr_(p, '\t');
        if (sp && tab) p = sp < tab ? sp : tab;
        else p = sp > tab ? sp : tab;
        if (!p) return n;
        *(char*)p++ = 0;
        if (n >= max) return n;
    }
}
// A string list {count, char** items} one slot longer (the first: one slot); EAX: the list
uint32_t misc_strlist_grow_(int32_t* list) {
    if (list[1]) {
        list[0]++;
        list[1] = (int32_t)watcall(game::mem_realloc_addr, (uint32_t)list[1], (uint32_t)(list[0] << 2), k_misc_c, 0x217);
    } else {
        list[1] = (int32_t)watcall(game::mem_malloc_addr, 4, k_misc_c, 0x219);
        list[0] = 1;
    }
    return u(list);
}
// Its strings and slots freed (the count is kept); EAX: the list
uint32_t misc_strlist_free_(int32_t* list) {
    if (list[1]) {
        uint32_t* const items = (uint32_t*)list[1];
        for (int32_t i = 0; i < list[0]; i++) {
            if (items[i]) {
                watcall(game::mem_free_addr, items[i], k_misc_c, 0x227);
                items[i] = 0;
            }
        }
        watcall(game::mem_free_addr, (uint32_t)list[1], k_misc_c, 0x22b);
        list[1] = 0;
    }
    return u(list);
}
uint32_t strptr_cmp_(const uint32_t* a, const uint32_t* b) { return watcall(game::strcmp_addr, *a, *b); }
// '/' to '\', each "\\" to "\" (repeatedly, from the start), then all upper or lower case by 0x460248.
// EAX: the string's end
uint32_t misc_normalize_path_(char* s) {
    char* p = s;
    do {
        if (*p == '/') *p = '\\';
    } while (*p++);
    uint32_t q;
    do {
        q = watcall(game::strstr_addr, u(s), 0x45910a);                     // "\\\\"
        if (q) watcall(game::strcpy_addr, q, q + 1);
    } while (q);
    return case_(s, path_upper ? game::toupper_addr : game::tolower_addr);
}
// rect = {left, top, right, bottom}, inclusive, signed
uint32_t misc_point_in_rect_(const int32_t* r, int32_t x, int32_t y) {
    return x >= r[0] && x <= r[2] && y >= r[1] && y <= r[3] ? 1 : 0;
}
// The files matching a pattern (no attributes): their names strdup'd, uppercased and sorted; the count to
// *count. EAX: the list (0 when none)
uint32_t misc_list_files_(uint32_t pattern, int32_t* count) {
    int32_t n = 0;
    uint32_t* list = 0;
    uint8_t find[0x120] = {};                                                 // a find_t (0x11e bytes; name at +0x1e)
    for (uint32_t rc = watcall(game::_dos_findfirst_addr, pattern, 0, u(find)); rc == 0;
         rc = watcall(game::_dos_findnext_addr, u(find))) {
        if (n) list = (uint32_t*)watcall(game::mem_realloc_addr, u(list), (uint32_t)(n << 2) + 4, k_misc_c, 0x4a5);
        else list = (uint32_t*)watcall(game::mem_malloc_addr, 4, k_misc_c, 0x4a7);
        list[n++] = watcall(game::mem_strdup_addr, u(find + 0x1e), k_misc_c, 0x4a9);
    }
    watcall(game::_dos_findclose_addr, u(find));
    *count = n;
    if (list) {
        for (int32_t i = 0; i < *count; i++) watcall(game::misc_strupr_addr, list[i]);
        watcall(game::qsort_addr, u(list), (uint32_t)n, 4, game::misc_strptr_cmp2_addr);
    }
    return u(list);
}
// A list from misc_list_files freed (n strings, then the list). EAX: the last mem_free's (null list: 0)
uint32_t misc_free_list_(uint32_t* list, int32_t n) {
    if (!list) return 0;
    for (int32_t i = 0; i < n; i++) {
        if (list[i]) {
            watcall(game::mem_free_addr, list[i], k_misc_c, 0x4c0);
            list[i] = 0;
        }
    }
    return watcall(game::mem_free_addr, u(list), k_misc_c, 0x4c4);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(value_get) { return (uint32_t)value_get_((int32_t)a.eax); }
ADAPTER(value_set) { return value_set_((int32_t)a.eax, a.edx); }
ADAPTER(load_valuelst) { (void)a; return misc_load_valuelst_(); }
ADAPTER(get_message) { return misc_get_message_((int32_t)a.eax); }
ADAPTER(load_messages) { (void)a; return misc_load_messages_(); }
ADAPTER(free_values_messages) { return misc_free_values_messages_(a.eax); }
ADAPTER(init) { (void)a; return misc_init_(); }
ADAPTER(clue) { return clue_(a.eax); }
ADAPTER(iclue) { return iclue_(a.eax); }
ADAPTER(fatal_exit) { return misc_fatal_exit_(a.eax); }
ADAPTER(strlwr) { return case_((char*)a.eax, game::tolower_addr); }
ADAPTER(strupr) { return case_((char*)a.eax, game::toupper_addr); }
ADAPTER(split_words) { return (uint32_t)misc_split_words_((char*)a.eax, (uint32_t*)a.edx, (int32_t)a.ebx); }
ADAPTER(strlist_grow) { return misc_strlist_grow_((int32_t*)a.eax); }
ADAPTER(strlist_free) { return misc_strlist_free_((int32_t*)a.eax); }
ADAPTER(strptr_cmp) { return strptr_cmp_((const uint32_t*)a.eax, (const uint32_t*)a.edx); }
ADAPTER(normalize_path) { return misc_normalize_path_((char*)a.eax); }
ADAPTER(set_path_case) { path_upper = (int32_t)a.eax; return a.eax; }
ADAPTER(point_in_rect) { return misc_point_in_rect_((const int32_t*)a.eax, (int32_t)a.edx, (int32_t)a.ebx); }
ADAPTER(dir_name) { return G(uint32_t, 0x45bcc4 + (a.eax & 3) * 4); }   // the four direction names
ADAPTER(get_kwd) { (void)a; return (uint32_t)kwd_value; }
ADAPTER(set_kwd) { kwd_value = (int32_t)a.eax; return a.eax; }
ADAPTER(strptr_cmp2) { return strptr_cmp_((const uint32_t*)a.eax, (const uint32_t*)a.edx); }
ADAPTER(list_files) { return misc_list_files_(a.eax, (int32_t*)a.edx); }
ADAPTER(free_list) { return misc_free_list_((uint32_t*)a.eax, (int32_t)a.edx); }
ADAPTER(register_deinit) { return misc_register_deinit_(a.eax); }
ADAPTER(call_deinits) { (void)a; return misc_call_deinits_(); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_string(const WatcomArgs& a, PortRegion* r, int) {
    r[0] = {(void*)a.eax, (uint32_t)strlen((char*)a.eax) + 1};
    return 1;
}
static int fp_split(const WatcomArgs& a, PortRegion* r, int) {     // the string, and out[] (no more slots than
    const uint32_t len = (uint32_t)strlen((char*)a.eax);              // the string has characters)
    const int32_t max = (int32_t)a.ebx < 1 ? 1 : (int32_t)a.ebx;
    const uint32_t n = (uint32_t)max < len ? (uint32_t)max : len;
    r[0] = {(void*)a.eax, len + 1};
    if (!n) return 1;
    r[1] = {(void*)a.edx, n * 4};
    return 2;
}
static int fp_list(const WatcomArgs& a, PortRegion* r, int max) {  // the {count, items} record
    r[0] = {(void*)a.eax, 8};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_count(const WatcomArgs& a, PortRegion* r, int max) { // *count
    r[0] = {(void*)a.edx, 4};
    return 1 + heap_footprint(a, r + 1, max - 1);
}

// (the debug output is the debug layer's, which can't run twice: every function that prints on its normal
// path is NO_SHADOW; value_get only prints on its fatal path)
PORT_FN(value_get, value_get_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(value_set, value_set_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(misc_load_valuelst, load_valuelst_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_get_message, get_message_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_load_messages, load_messages_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_free_values_messages, free_values_messages_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_init, init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(clue, clue_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(iclue, iclue_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_fatal_exit, fatal_exit_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_strlwr, strlwr_in, 0, fp_string, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_strupr, strupr_in, 0, fp_string, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_split_words, split_words_in, 0, fp_split, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(misc_strlist_grow, strlist_grow_in, 0, fp_list, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_strlist_free, strlist_free_in, 0, fp_list, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_strptr_cmp, strptr_cmp_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(misc_normalize_path, normalize_path_in, 0, fp_string, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_set_path_case, set_path_case_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_point_in_rect, point_in_rect_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(misc_dir_name, dir_name_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_get_kwd, get_kwd_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_set_kwd, set_kwd_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_strptr_cmp2, strptr_cmp2_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(misc_list_files, list_files_in, 0, fp_count, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(misc_free_list, free_list_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(misc_register_deinit, register_deinit_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_call_deinits, call_deinits_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
