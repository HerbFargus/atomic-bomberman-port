// bmport -- rewrites from extra.c, the level extras: direction arrows, warp holes, conveyors and trampolines, read
// per level from EXTRA<n>.RES into a fixed table of 100 records, and the lookups on it. The per-frame update
// and drawing, and the network transfer (extra_send_block, extra_net_end), are not here.
//
// EXTRA<n>.RES (n = the current field, "extra%u.res" through misc_data_path, C library "rt"): lines of at most
// 254 characters; only lines starting with '-' count, the rest (';' comments, blank lines) are skipped. After
// the '-' the line is split at every comma (no spaces stripped: atoi skips leading blanks):
//   -A,dir,x,y                       direction arrow  (type 0; dir n/e/s/w, first letter, any case)
//   -W,type,idno,x,y,linkto          warp hole        (type 1; links to the warp whose idno == this linkto)
//   -C,dir,x,y                       conveyor         (type 2)
//   -T,x,y  or  -T,H,...             trampoline       (type 3; 'H' in the x field = a random free cell;
//                                                      skipped in a network game)
// A wrong field count, a bad dir or an unknown letter is fatal (clue + misc_fatal_exit 0x69). A negative x or y
// counts from the far edge (the arena size added until it isn't negative); too big is clamped to the edge.
// More than 100 records: the rest are dropped.
//
//   0x45e0a8 extras: Extra[100] (heap, extra_init)
//   0x45e0ac the "extras loaded" flag (set after a load; a network client's arrive from the host)
//   0x45e0b0 extras_count: records handed out by extra_alloc
//   0x4648ac/0x4648b4 arena_w/arena_h: the grid size
//   0x46499c current_field: the level number in the file name
//   0x464a68 game_state (2 when a client gives up waiting for the host's extras)
#include "bmport.h"
#include "game_api.h"
#include "port.h"

// An extra (0x98 bytes)
#pragma pack(push, 1)
struct Extra {
    int32_t active;            // +0   0 free, 1 live, -1 awaited from the host (a network client)
    int32_t type;              // +4   0 arrow, 1 warp hole, 2 conveyor, 3 trampoline
    uint8_t unk08[0x14];       // +8
    int32_t x;                 // +1c  grid cell
    int32_t y;                 // +20
    uint8_t unk24[6];          // +24
    int16_t anim;              // +2a  (extra_update_draw)
    int16_t dir;               // +2c  arrow/conveyor: direction 0-3; warp: its idno
    int16_t link;              // +2e  warp: the idno it sends to
    int16_t unk30;             // +30  (extra_update_draw)
    uint8_t unk32[2];          // +32
    int16_t warp_type;         // +34  warp: the file's type field
    uint8_t unk36[0x5c];       // +36
    uint8_t warp_state;        // +92  warp: cleared on load
    uint8_t unk93[5];          // +93
};
#pragma pack(pop)
static_assert(sizeof(Extra) == 0x98, "Extra");

#define extras        G(Extra*, 0x45e0a8)
#define extras_loaded G(int32_t, 0x45e0ac)
#define extras_count  G(int32_t, 0x45e0b0)
#define arena_w       G(int32_t, 0x4648ac)
#define arena_h       G(int32_t, 0x4648b4)
#define current_field G(uint32_t, 0x46499c)
#define game_state    G(int32_t, 0x464a68)

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
const uint32_t k_extra_c = 0x458420;        // "extra.c" (the allocator's file tag)
const uint32_t k_eof = 0x10;                // FILE._flag's end-of-file bit (FILE +0xc)
const int32_t k_extras = 100;

bool at_eof(uint32_t fp) { return (*(uint8_t*)(fp + 0xc) & k_eof) != 0; }
uint32_t atoi_(uint32_t s) { return watcall(game::atoi_addr, s); }
uint32_t debug_print(int n, const uint32_t* args) { return cdecl_call(game::gnw_debug_print_addr, n, args); }

// ---- extra_shutdown / extra_init / extra_clear_all -----------------------------------------------------------------
// The exit handler: frees the table, clears the pointer. No table: nothing, and EAX is the caller's.
uint32_t extra_shutdown_(uint32_t eax_in) {
    if (!extras) return eax_in;
    const uint32_t r = watcall(game::mem_free_addr, u(extras), k_extra_c, 0x24);
    extras = 0;
    return r;
}

// The table (mem_calloc 0x98 x 100; not checked) and the exit handler: misc_register_deinit's result
uint32_t extra_init_() {
    extras = (Extra*)watcall(game::mem_calloc_addr, 0x98, k_extras, k_extra_c, 0x2d);
    return watcall(game::misc_register_deinit_addr, game::extra_shutdown_addr);
}

// The loaded flag and the count cleared, every record zeroed. EAX: the last record's address (the loop's step).
uint32_t extra_clear_all_() {
    extras_loaded = 0;
    extras_count = 0;
    Extra* const t = extras;
    for (int32_t i = 0; i < k_extras; i++) watcall(game::memset_addr, u(&t[i]), 0, 0x98);
    return u(&t[k_extras - 1]);
}

// ---- extra_parse_dir / extra_alloc ---------------------------------------------------------------------------------
// The string's first character (tolower): n 0, e 1, s 2, w 3, else -1
int32_t extra_parse_dir_(uint32_t s) {
    switch (watcall(game::tolower_addr, *(const uint8_t*)s)) {
    case 'n': return 0;
    case 'e': return 1;
    case 's': return 2;
    case 'w': return 3;
    default: return -1;
    }
}

// The next record, zeroed; 0 once 100 are handed out
uint32_t extra_alloc_() {
    if (extras_count >= k_extras) return 0;
    Extra* const e = &extras[extras_count++];
    watcall(game::memset_addr, u(e), 0, 0x98);
    return u(e);
}

// ---- extra_load_res ------------------------------------------------------------------------------------------------
// Negative: arena size added until it isn't (loops forever when the size is 0 or less); too big: the last cell
void wrap(int32_t& v, int32_t size) {
    while (v < 0) v += size;
    if (v >= size) v = size - 1;
}
void fatal(char* msg, uint32_t fmt) {
    const uint32_t args[2] = {u(msg), fmt};
    cdecl_call(game::sprintf_addr, 2, args);
    watcall(game::clue_addr, u(msg));
    watcall(game::misc_fatal_exit_addr, 0x69);
}
void fatal_s(char* msg, uint32_t fmt, uint32_t s) {
    const uint32_t args[3] = {u(msg), fmt, s};
    cdecl_call(game::sprintf_addr, 3, args);
    watcall(game::clue_addr, u(msg));
    watcall(game::misc_fatal_exit_addr, 0x69);
}

// The file name (also the line buffer) logged with "Opening file ...", opened or "There is no extra.res file"
// logged. Each line: first byte cleared, fgets 0xff, cut at '\n'; a '-' line is logged ("Reading: '%s'") and
// split from its second character at every comma into the field array -- unbounded in the original: fields
// 30-54 land in the message buffer (never read), field 55 overwrites the comma pointer with the field itself
// and field 56 the cursor, so a line with 56 or more fields ends with a count of 57 (always a fatal count).
// The first field's first byte picks the kind. Fatal paths carry on as written (with whatever fields there
// are). Lines are read until the EOF flag is set -- tested after each line, so a read error that never sets
// EOF loops forever. The result: fclose's, or gnw_debug_print's when there was no file.
uint32_t extra_load_res_() {
    char line[0x100];
    char msg[0x64];
    // the field array lives across lines, as in the original (stale fields from earlier lines stay; the
    // original's are uninitialised stack at the first line: zeroed here)
    uint32_t fields[30] = {};
    int32_t x = 0, y = 0;    // (also live across lines in the original; always set before use)
    {
        const uint32_t args[3] = {u(line), 0x458428, current_field};   // "extra%u.res"
        cdecl_call(game::sprintf_addr, 3, args);
    }
    const uint32_t fp = watcall(game::fopen_addr, watcall(game::misc_data_path_addr, u(line), 0x458434), 0x458434);   // "rt"
    {
        const uint32_t args[2] = {0x458437, watcall(game::misc_data_path_addr, u(line))};   // "Opening file '%s' to read extra resources\n"
        debug_print(2, args);
    }
    if (!fp) {
        const uint32_t m = 0x4585ba;   // "There is no extra.res file for this level!\n"
        return debug_print(1, &m);
    }
    do {
        line[0] = 0;
        watcall(game::fgets_addr, u(line), 0xff, fp);
        if (line[0] == 0) continue;
        const uint32_t nl = watcall(game::strchr_addr, u(line), '\n');
        if (nl) *(char*)nl = 0;
        if (line[0] != '-') continue;
        {
            const uint32_t args[2] = {0x458462, u(line)};   // "Reading: '%s'\n"
            debug_print(2, args);
        }
        int32_t n = 0;
        uint32_t cur = u(line + 1);
        for (;;) {
            uint32_t comma = watcall(game::strchr_addr, cur, ',');
            if (comma) *(char*)comma++ = 0;
            if (n == 55) comma = cur;           // field 55's slot is the comma pointer itself
            else if (n < 30) fields[n] = cur;   // (56: the cursor's own slot, unchanged; 30-54: the message buffer)
            n++;
            cur = comma;
            if (!cur) break;
        }
        const uint8_t kind = *(const uint8_t*)fields[0];
        Extra* e;
        if (kind == 'A') {
            if (n != 4) fatal(msg, 0x458471);                    // "dirarrow: needs to have 4 args total (A,dir,X,Y)"
            const int32_t d = (int32_t)watcall(game::extra_parse_dir_addr, fields[1]);
            if (d == -1) fatal_s(msg, 0x4584a2, fields[1]);      // "dirarrow: invalid dir given ('%s')"
            x = (int32_t)atoi_(fields[2]);
            y = (int32_t)atoi_(fields[3]);
            wrap(x, arena_w);
            wrap(y, arena_h);
            if ((e = (Extra*)watcall(game::extra_alloc_addr)) != 0) {
                e->active = 1;
                e->type = 0;
                e->dir = (int16_t)d;
                e->x = x;
                e->y = y;
            }
        } else if (kind == 'W') {
            if (n != 6) fatal(msg, 0x4584c5);                    // "warphole: needs to have 6 args total (W,type,idno,X,Y,linkto)"
            x = (int32_t)atoi_(fields[3]);
            y = (int32_t)atoi_(fields[4]);
            wrap(x, arena_w);
            wrap(y, arena_h);
            if ((e = (Extra*)watcall(game::extra_alloc_addr)) != 0) {
                e->active = 1;
                e->type = 1;
                e->warp_type = (int16_t)atoi_(fields[1]);
                e->dir = (int16_t)atoi_(fields[2]);
                e->link = (int16_t)atoi_(fields[5]);
                e->x = x;
                e->y = y;
                e->warp_state = 0;
            }
        } else if (kind == 'C') {
            if (n != 4) fatal(msg, 0x458503);                    // "conveyor: needs to have 4 args total (C,dir,X,Y)"
            const int32_t d = (int32_t)watcall(game::extra_parse_dir_addr, fields[1]);
            if (d == -1) fatal_s(msg, 0x458534, fields[1]);      // "conveyor: invalid dir given ('%s')"
            x = (int32_t)atoi_(fields[2]);
            y = (int32_t)atoi_(fields[3]);
            wrap(x, arena_w);
            wrap(y, arena_h);
            if ((e = (Extra*)watcall(game::extra_alloc_addr)) != 0) {
                e->active = 1;
                e->type = 2;
                e->dir = (int16_t)d;
                e->x = x;
                e->y = y;
            }
        } else if (kind == 'T') {
            if (watcall(game::net1_get_mode_addr) != 0) continue;
            if (n != 3) fatal(msg, 0x458557);                    // "trampoline: needs to have 3 args total (T,X,Y)"
            if (watcall(game::toupper_addr, *(const uint8_t*)fields[1]) == 'H') {
                // up to 100 tries for a cell with x and y of different parity and no live extra; the last
                // try is used when none is free (signed remainders; a 0 arena size divides by zero)
                for (int32_t i = 0; i < 100; i++) {
                    x = (int32_t)watcall(game::rand_addr) % arena_w;
                    y = (int32_t)watcall(game::rand_addr) % arena_h;
                    if ((x & 1) == (y & 1)) continue;
                    if (!watcall(game::extra_at_cell_addr, (uint32_t)x, (uint32_t)y)) break;
                }
            } else {
                x = (int32_t)atoi_(fields[1]);
                y = (int32_t)atoi_(fields[2]);
                wrap(x, arena_w);
                wrap(y, arena_h);
            }
            if ((e = (Extra*)watcall(game::extra_alloc_addr)) != 0) {
                e->active = 1;
                e->type = 3;
                e->x = x;
                e->y = y;
            }
        } else {
            fatal(msg, 0x458586);                                // "Unknown entry in extra*.res file (after a dash '-')"
        }
    } while (!at_eof(fp));
    return watcall(game::fclose_addr, fp);
}

// ---- extra_setup_level ---------------------------------------------------------------------------------------------
// The table cleared; a network client (mode 1) marks every record awaited (-1) and waits for the host's: a
// progress bar titled with message 0x134; each round reads a key (Esc: game_state 2, give up), services the
// network, waits 100 ms, and counts the awaited records -- for the first one, a coin flip (rand() % 2) asks
// the host for the block from it -- the bar at 100 - count; until none is awaited (forever if the host never
// sends). Then the bar to 100: the result is misc_progress's. Otherwise: EXTRA<n>.RES loaded and the
// loaded flag set; the result is extra_load_res's.
uint32_t extra_setup_level_() {
    watcall(game::extra_clear_all_addr);
    if (watcall(game::net1_get_mode_addr) != 1) {
        const uint32_t r = watcall(game::extra_load_res_addr);
        extras_loaded = 1;
        return r;
    }
    for (int32_t i = 0; i < k_extras; i++) extras[i].active = -1;
    watcall(game::misc_progress_title_addr, watcall(game::misc_get_message_addr, 0x134));
    int32_t pending = 0;
    do {
        if ((int32_t)watcall(game::menu_get_key_addr) == 0x1b) {
            game_state = 2;
            break;
        }
        watcall(game::net1_service_addr);
        watcall(game::misc_delay_addr, 100);
        pending = 0;
        for (int32_t i = 0; i < k_extras; i++) {
            if (extras[i].active != -1) continue;
            if (pending == 0 && (int32_t)watcall(game::rand_addr) % 2 != 0)
                watcall(game::net1_send_extras_request_addr, (uint32_t)i);
            pending++;
        }
        watcall(game::misc_progress_addr, (uint32_t)(100 - pending * 100 / 100));
    } while (pending != 0);
    return watcall(game::misc_progress_addr, 100);
}

// ---- lookups -------------------------------------------------------------------------------------------------------
// The first record with active != 0 (live, or awaited) on cell x,y; else 0
uint32_t extra_at_cell_(int32_t x, int32_t y) {
    Extra* const t = extras;
    for (int32_t i = 0; i < k_extras; i++)
        if (t[i].active != 0 && t[i].x == x && t[i].y == y) return u(&t[i]);
    return 0;
}

// The cell of the first other record (active != 0, type 1) whose idno (+2c) equals this one's link (+2e,
// 16-bit) -- the record's own type isn't checked -- else this record's own cell; each written through its
// pointer when that isn't null. EAX: the y pointer when given, else the x pointer, else the record (found) or
// the last record's address (the loop's step, not found).
uint32_t extra_warp_target_(uint32_t rec, int32_t* xo, int32_t* yo) {
    Extra* const t = extras;
    const Extra* const self = (const Extra*)rec;
    uint32_t eax = u(&t[k_extras - 1]);
    const Extra* src = self;
    for (int32_t i = 0; i < k_extras; i++) {
        const Extra* const e = &t[i];
        if (e->active == 0 || e == self || e->type != 1 || e->dir != self->link) continue;
        src = e;
        eax = rec;
        break;
    }
    if (xo) {
        *xo = src->x;
        eax = u(xo);
    }
    if (yo) {
        *yo = src->y;
        eax = u(yo);
    }
    return eax;
}

// Record idx (0-99, signed; else nothing) set from the network: x, y, active, type, and the three words.
// EAX: the last stack argument (set) or idx (out of range).
uint32_t extra_set_(int32_t idx, int32_t x, int32_t y, int32_t active, int32_t type, uint32_t dir, uint32_t link,
                    uint32_t warp_type) {
    if (idx < 0 || idx >= k_extras) return (uint32_t)idx;
    Extra* const e = &extras[idx];
    e->x = x;
    e->y = y;
    e->active = active;
    e->type = type;
    e->dir = (int16_t)dir;
    e->link = (int16_t)link;
    e->warp_type = (int16_t)warp_type;
    return warp_type;
}

// The loaded flag cleared (EAX is the caller's)
uint32_t extra_clear_loaded_(uint32_t eax_in) {
    extras_loaded = 0;
    return eax_in;
}

// Every live (active != 0) warp hole and trampoline freed (active 0). EAX: the last record's address.
uint32_t extra_remove_warps_trampolines_() {
    Extra* const t = extras;
    for (int32_t i = 0; i < k_extras; i++)
        if (t[i].active != 0 && ((uint32_t)t[i].type == 1 || (uint32_t)t[i].type == 3)) t[i].active = 0;
    return u(&t[k_extras - 1]);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(shutdown) { return extra_shutdown_(a.eax); }
ADAPTER(init) { (void)a; return extra_init_(); }
ADAPTER(clear_all) { (void)a; return extra_clear_all_(); }
ADAPTER(parse_dir) { return (uint32_t)extra_parse_dir_(a.eax); }
ADAPTER(alloc) { (void)a; return extra_alloc_(); }
ADAPTER(load_res) { (void)a; return extra_load_res_(); }
ADAPTER(setup_level) { (void)a; return extra_setup_level_(); }
ADAPTER(at_cell) { return extra_at_cell_((int32_t)a.eax, (int32_t)a.edx); }
ADAPTER(warp_target) { return extra_warp_target_(a.eax, (int32_t*)a.edx, (int32_t*)a.ebx); }
ADAPTER(set) {
    return extra_set_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0], a.stack[1],
                      a.stack[2], a.stack[3]);
}
ADAPTER(clear_loaded) { return extra_clear_loaded_(a.eax); }
ADAPTER(remove_warps_trampolines) { (void)a; return extra_remove_warps_trampolines_(); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_warp(const WatcomArgs& a, PortRegion* r, int max) {   // the two out-pointers
    int n = 0;
    if (a.edx && n < max) r[n++] = {(void*)a.edx, 4};
    if (a.ebx && n < max) r[n++] = {(void*)a.ebx, 4};
    return n;
}

// (the table lives in the heap; EXTRA<n>.RES goes through the C library and is replayed in shadow checks; init
// registers an exit handler and setup_level shows a progress bar and talks to the network: not shadowed)
PORT_FN(extra_shutdown, shutdown_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(extra_init, init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(extra_clear_all, clear_all_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(extra_parse_dir, parse_dir_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(extra_alloc, alloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(extra_load_res, load_res_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(extra_setup_level, setup_level_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(extra_at_cell, at_cell_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(extra_warp_target, warp_target_in, 0, fp_warp, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(extra_set, set_in, 0x10, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(extra_clear_loaded, clear_loaded_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(extra_remove_warps_trampolines, remove_warps_trampolines_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
