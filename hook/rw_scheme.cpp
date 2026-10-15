// bmport -- rewrites from scheme.c: the level scheme (the map grid, the ten start positions and the powerup
// settings), its .SCH file reader and writer, and the built-in default and empty schemes.
//
// A .SCH file (the data path's SCHEMES directory, C library "rt"): lines of at most 98 characters (fgets 99; a
// longer line goes on as the next one). A line counts when it starts with '-'; its fields are the text after
// each ',' (at most 10, each cut at the next ','); the letter after the '-' (upper case only) picks the kind:
//   -V,<version>                          must be 2 (else a message box; loading carries on)
//   -N,<name>                             the scheme's name (0x464700)
//   -B,<density>                          brick density (0x4647a0)
//   -R,<row>,<cells>                      exactly 2 fields; cells must be `width` characters ('#' solid,
//                                         ':' brick, else blank); also a message box per row unless -V,2 came first
//   -S,<player>,<x>,<y>[,<team>]          3 or 4 fields; player 0-9
//   -P,<id>,<bornwith>,<has_override>,<override>,<forbidden>[,comment]   5+ fields; id 0-12
// Any other letter: a message box. Lines not starting with '-' (';' comments, blank lines) are skipped.
//
//   0x45e040 scheme_rows: char*[height], each width+1 bytes (calloc'd)
//   0x45e044 the title read by scheme_read_title (char[100]; 0x45e0a8 follows)
//   0x4648ac width (15), 0x4648b4 height (11)
//   0x46481c scheme_starts: SchemeStart[10] (malloc'd)
//   0x46460c / 0x46465c int[10]: copies of the start x / y
//   0x464700 the scheme's name (char[0xa0]), 0x4647a0 brick density
//   0x4647a4 bornwith, 0x464764 has_override, 0x4646c4 override value, 0x4647e0 forbidden: int[15] each
//            (13 used by the file; scheme_set_default clears 15)
//   0x4648c4 opt schemefilename (char[0x64])
//   0x49a390 / 0x49d37a the two colour bytes every message box is given
#include "bmport.h"
#include "game_api.h"
#include "port.h"

#pragma pack(push, 1)
// A start position (0x46481c, 12 bytes each)
struct SchemeStart {
    int32_t x;                 // +0
    int32_t y;                 // +4
    int32_t team;              // +8   0/1
};
#pragma pack(pop)
static_assert(sizeof(SchemeStart) == 0xc, "SchemeStart");

#define scheme_rows      G(uint32_t*, 0x45e040)
#define scheme_width     G(int32_t, 0x4648ac)
#define scheme_height    G(int32_t, 0x4648b4)
#define scheme_starts    G(SchemeStart*, 0x46481c)
#define scheme_density   G(int32_t, 0x4647a0)

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
const uint32_t k_scheme_c = 0x458130;       // "scheme.c" (the allocator's file tag)
const uint32_t k_dot_sch = 0x458139;        // ".sch"
const uint32_t k_rt = 0x4583c9;             // "rt"
const uint32_t k_name = 0x464700;           // the scheme's name
const uint32_t k_title = 0x45e044;          // scheme_read_title's buffer
const uint32_t k_start_x = 0x46460c;        // int[10]
const uint32_t k_start_y = 0x46465c;        // int[10]
const uint32_t k_bornwith = 0x4647a4;
const uint32_t k_has_override = 0x464764;
const uint32_t k_override = 0x4646c4;
const uint32_t k_forbidden = 0x4647e0;
const uint32_t k_eof = 0x10;                // FILE._flag's end-of-file bit (FILE +0xc)

int32_t& arr(uint32_t base, int32_t i) { return G(int32_t, base + (uint32_t)i * 4); }
bool at_eof(uint32_t fp) { return (*(uint8_t*)(fp + 0xc) & k_eof) != 0; }
int32_t atoi_(uint32_t s) { return (int32_t)watcall(game::atoi_addr, s); }
// wrapping adds (the original's 32-bit arithmetic; a width/height <= 0 makes the wrap loops spin forever)
int32_t add(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
int32_t sub(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
// into 0..n-1 by whole steps of n, as the start positions from VALUELST are
int32_t wrap(int32_t v, int32_t n) {
    while (v < 0) v = add(v, n);
    while (v >= n) v = sub(v, n);
    return v;
}
// misc_message_box(msg(text), msg(caption)) -- the second message is fetched first, the colours before both
uint32_t error_box(uint32_t first_id, uint32_t second_id) {
    const uint32_t c = G(uint8_t, 0x49d37a), b = G(uint8_t, 0x49a390);
    const uint32_t m2 = watcall(game::misc_get_message_addr, second_id);
    const uint32_t m1 = watcall(game::misc_get_message_addr, first_id);
    return watcall(game::misc_message_box_addr, m1, m2, b, c);
}

// ---- scheme_shutdown -----------------------------------------------------------------------------------------
// The exit handler: frees every row and the row table, then the start table; both pointers cleared. EAX:
// the last mem_free's, or the caller's when neither table is there.
uint32_t scheme_shutdown_(uint32_t eax_in) {
    uint32_t r = eax_in;
    if (scheme_rows) {
        for (int32_t i = 0; i < scheme_height; i++) {
            watcall(game::mem_free_addr, scheme_rows[i], k_scheme_c, 0x33);
            scheme_rows[i] = 0;
        }
        r = watcall(game::mem_free_addr, u(scheme_rows), k_scheme_c, 0x36);
        scheme_rows = 0;
    }
    if (scheme_starts) {
        r = watcall(game::mem_free_addr, u(scheme_starts), k_scheme_c, 0x3a);
        scheme_starts = 0;
    }
    return r;
}

// ---- scheme_init ---------------------------------------------------------------------------------------------
// The row table (height pointers) and height rows of width+1 zeroed bytes, the start table (malloc, not
// zeroed), scheme_shutdown registered as an exit handler (its result returned). Allocations unchecked.
uint32_t scheme_init_() {
    scheme_rows = (uint32_t*)watcall(game::mem_calloc_addr, 4, (uint32_t)scheme_height, k_scheme_c, 0x45);
    for (int32_t i = 0; i < scheme_height; i++) {
        const uint32_t row = watcall(game::mem_calloc_addr, (uint32_t)(scheme_width + 1), 1, k_scheme_c, 0x47);
        scheme_rows[i] = row;
    }
    scheme_starts = (SchemeStart*)watcall(game::mem_malloc_addr, 0x78, k_scheme_c, 0x49);
    return watcall(game::misc_register_deinit_addr, game::scheme_shutdown_addr);
}

// ---- scheme_save ---------------------------------------------------------------------------------------------
// The original's frame (ebp-0x74): the name buffer overflows into the locals after it, as in the original
#pragma pack(push, 1)
struct SaveFrame {
    char buf[100];             // ebp-0x74
    uint32_t fp;               // ebp-0x10
    uint32_t name;             // ebp-0xc  (re-read after the strcat: a name of 104+ characters clobbers it)
    int32_t i;                 // ebp-8
    uint32_t dot;              // ebp-4
};
#pragma pack(pop)
static_assert(sizeof(SaveFrame) == 0x74, "SaveFrame");
uint32_t fprintf_(int n, const uint32_t* args) { return cdecl_call(game::fprintf_addr, n, args); }
// Writes the current scheme to `name` (its data path, "wt"): the comment header, -V,2, -N, -B, every row,
// the ten starts and the 13 powerups (each with its message 0x320+i as the comment). Quirk: the name is copied,
// its extension cut and ".sch" appended (unbounded strcpy into 100 bytes) -- and the copy is never used; the
// file opened is the name as given. Not opened: "<message 0x2c6>" with the path (sprintf into the same 100
// bytes) in a message box. EAX: fclose's, or misc_message_box's.
uint32_t scheme_save_(uint32_t name) {
    SaveFrame f;
    f.name = name;
    watcall(game::strcpy_addr, u(f.buf), f.name);
    f.dot = watcall(game::strrchr_addr, u(f.buf), '.');
    if (f.dot) *(char*)f.dot = 0;
    watcall(game::strcat_addr, u(f.buf), k_dot_sch);
    f.fp = watcall(game::fopen_addr, watcall(game::misc_data_path_addr, f.name), 0x45813e);   // "wt"
    if (!f.fp) {
        const uint32_t path = watcall(game::misc_data_path_addr, f.name);
        const uint32_t args[3] = {u(f.buf), watcall(game::misc_get_message_addr, 0x2c6), path};
        cdecl_call(game::sprintf_addr, 3, args);
        const uint32_t c = G(uint8_t, 0x49d37a), b = G(uint8_t, 0x49a390);
        return watcall(game::misc_message_box_addr, u(f.buf), 0, b, c);
    }
    const uint32_t fp = f.fp;
    { const uint32_t a[2] = {fp, 0x458141}; fprintf_(2, a); }   // "\n; NOTE! This is an Atomic Bomberman Scheme File.\n"
    { const uint32_t a[2] = {fp, 0x458174}; fprintf_(2, a); }   // "; Modify at your own risk.  It is machine-generated ..."
    { const uint32_t a[2] = {fp, 0x4581b7}; fprintf_(2, a); }   // "\n; this is an internal version control number\n"
    { const uint32_t a[3] = {fp, 0x4581e6, 2}; fprintf_(3, a); }   // "-V,%u\n"
    { const uint32_t a[2] = {fp, 0x4581ed}; fprintf_(2, a); }   // "\n; this is the textual name of the scheme\n"
    { const uint32_t a[3] = {fp, 0x458218, k_name}; fprintf_(3, a); }   // "-N,%s\n"
    { const uint32_t a[2] = {fp, 0x45821f}; fprintf_(2, a); }   // "\n; scheme brick density (0-100 percent)\n"
    { const uint32_t a[3] = {fp, 0x458248, (uint32_t)scheme_density}; fprintf_(3, a); }   // "-B,%u\n"
    { const uint32_t a[2] = {fp, 0x45824f}; fprintf_(2, a); }   // "\n; actual array data (# is solid, : is brick, . is blank)\n"
    { const uint32_t a[2] = {fp, 0x45828a}; fprintf_(2, a); }   // ";               11111\n"
    { const uint32_t a[2] = {fp, 0x4582a1}; fprintf_(2, a); }   // ";     012345678901234\n"
    for (f.i = 0; f.i < scheme_height; f.i++) {
        const uint32_t a[4] = {fp, 0x4582b8, (uint32_t)f.i, scheme_rows[f.i]};   // "-R,%2u,%s\n"
        fprintf_(4, a);
    }
    { const uint32_t a[2] = {fp, 0x4582c3}; fprintf_(2, a); }   // "\n; player starting locations (playerno,X,Y)\n"
    for (f.i = 0; f.i < 10; f.i++) {
        const SchemeStart& s = scheme_starts[f.i];
        const uint32_t a[6] = {fp, 0x4582f0, (uint32_t)f.i, (uint32_t)s.x, (uint32_t)s.y, (uint32_t)s.team};   // "-S,%u,%d,%d,%d\n"
        fprintf_(6, a);
    }
    { const uint32_t a[2] = {fp, 0x458300}; fprintf_(2, a); }   // "\n; powerup information; the fields are:\n"
    { const uint32_t a[2] = {fp, 0x458329}; fprintf_(2, a); }   // ";   powerup #, bornwith, has_override, override_value, forbidden\n"
    { const uint32_t a[2] = {fp, 0x45836b}; fprintf_(2, a); }   // ";   (note the last text field has no effect; ...)\n"
    for (f.i = 0; f.i < 13; f.i++) {
        const uint32_t msg = watcall(game::misc_get_message_addr, (uint32_t)(f.i + 0x320));
        const uint32_t a[8] = {fp, 0x4583af, (uint32_t)f.i,                      // "-P,%2u,%2d,%d,%2d,%2d,%s\n"
                               (uint32_t)arr(k_bornwith, f.i), (uint32_t)arr(k_has_override, f.i),
                               (uint32_t)arr(k_override, f.i), (uint32_t)arr(k_forbidden, f.i), msg};
        fprintf_(8, a);
    }
    return watcall(game::fclose_addr, f.fp);
}

// ---- scheme_load ---------------------------------------------------------------------------------------------
// The original's frame (ebp-0xac .. ebp-4): the line buffer overflows into the field table and the locals after
// it, as in the original (the name is strcpy'd into it unbounded; a name of 168+ characters clobbers `version`)
#pragma pack(push, 1)
struct LoadFrame {
    char line[100];            // ebp-0xac
    uint32_t field[10];        // ebp-0x48  after the 1st..10th ','
    uint32_t name;             // ebp-0x20
    uint32_t p;                // ebp-0x1c
    uint32_t fp;               // ebp-0x18
    int32_t count;             // ebp-0x14  the ','s found (at most 10)
    int32_t i;                 // ebp-0x10
    int32_t x;                 // ebp-0xc
    int32_t y;                 // ebp-8
    int32_t version;           // ebp-4
};
#pragma pack(pop)
static_assert(sizeof(LoadFrame) == 0xac, "LoadFrame");
// One line's -R: exactly two fields, the row in range and `width` cells; a bad row number is silently ignored,
// a wrong length logs "wrong width of line..." and shows the same box as a bad field count.
void load_row(LoadFrame& f) {
    if (f.version != 2) error_box(0x2d5, 0x2d6);
    if (f.count == 2) {
        f.y = atoi_(f.field[0]);
        if (f.y < 0 || f.y >= scheme_height) return;
        if ((int32_t)watcall(game::strlen_addr, f.field[1]) == scheme_width) {
            watcall(game::memcpy_addr, scheme_rows[f.y], f.field[1], (uint32_t)scheme_width);
            return;
        }
        watcall(game::clue_addr, 0x4583cc);   // "wrong width of line..."
    }
    error_box(0x61, 0x2ee);
}
// -S: player, x, y (negative: + width/height until >= 0; above width/height: that - 1 -- equal is kept), and
// the team (0/1) when there are four fields. All three atoi'd before the player is checked (0-9, else ignored).
void load_start(LoadFrame& f) {
    if (f.count != 3 && f.count != 4) {
        error_box(0x61, 0x2ef);
        return;
    }
    const int32_t player = atoi_(f.field[0]);
    f.x = atoi_(f.field[1]);
    f.y = atoi_(f.field[2]);
    while (f.x < 0) f.x = add(f.x, scheme_width);
    while (f.y < 0) f.y = add(f.y, scheme_height);
    if (f.x > scheme_width) f.x = scheme_width - 1;
    if (f.y > scheme_height) f.y = scheme_height - 1;
    if (player < 0 || player >= 10) return;
    scheme_starts[player].x = f.x;
    scheme_starts[player].y = f.y;
    arr(k_start_x, player) = f.x;
    arr(k_start_y, player) = f.y;
    if (f.count == 4) scheme_starts[player].team = atoi_(f.field[3]) != 0 ? 1 : 0;
}
// -P: five fields atoi'd, then id 0-12 (else ignored): bornwith (negative -> 0), has_override (0/1), the
// override value as is, forbidden (0/1).
void load_powerup(LoadFrame& f) {
    if (f.count < 5) {
        error_box(0x61, 0x2f0);
        return;
    }
    const int32_t id = atoi_(f.field[0]);
    int32_t born = atoi_(f.field[1]);
    const int32_t has = atoi_(f.field[2]);
    const int32_t value = atoi_(f.field[3]);
    const int32_t forbid = atoi_(f.field[4]);
    if (id < 0 || id >= 13) return;
    if (born < 0) born = 0;
    arr(k_bornwith, id) = born;
    arr(k_has_override, id) = has != 0 ? 1 : 0;
    arr(k_override, id) = value;
    arr(k_forbidden, id) = forbid != 0 ? 1 : 0;
}
// Loads `name` (its extension replaced by ".sch", through the data path, "rt") over the default scheme. First
// the start copies (0x46460c/0x46465c) come from VALUELST values 600+2i / 601+2i wrapped into the grid (a
// width or height <= 0 spins forever). Lines until the stream's EOF flag (tested after each line: a read error
// that never sets it loops forever). Quirks: -V without a ',' atoi's a null pointer; the -V check is a message
// box only (a version other than 2 still loads, and every -R line repeats the box); an -S x or y equal to the
// width/height is kept. Not opened: "<message 0x2c7>" with the path in a message box (sprintf into the
// 100-byte line, which the name already filled). Then always: you_set_team(i, start team) for the ten starts
// and, per powerup, value 50+i = bornwith when > 0 and value 400+i = the override when has_override. EAX: 12
// (the last loop counter).
uint32_t scheme_load_(uint32_t name) {
    LoadFrame f;
    f.name = name;
    for (f.i = 0; f.i < 10; f.i++) {
        int32_t x = (int32_t)watcall(game::value_get_addr, (uint32_t)(f.i * 2 + 0x258));
        int32_t y = (int32_t)watcall(game::value_get_addr, (uint32_t)(f.i * 2 + 0x259));
        x = wrap(x, scheme_width);
        y = wrap(y, scheme_height);
        arr(k_start_x, f.i) = x;
        arr(k_start_y, f.i) = y;
    }
    f.version = 0;
    watcall(game::scheme_set_default_addr);
    watcall(game::strcpy_addr, u(f.line), f.name);
    f.p = watcall(game::strrchr_addr, u(f.line), '.');
    if (f.p) *(char*)f.p = 0;
    watcall(game::strcat_addr, u(f.line), k_dot_sch);
    f.fp = watcall(game::fopen_addr, watcall(game::misc_data_path_addr, u(f.line)), k_rt);
    if (f.fp) {
        do {
            f.line[0] = 0;
            watcall(game::fgets_addr, u(f.line), 0x63, f.fp);
            if (f.line[0] == 0) continue;
            f.p = watcall(game::strchr_addr, u(f.line), '\n');
            if (f.p) *(char*)f.p = 0;
            f.p = u(f.line);
            for (f.count = 0; f.count < 10; f.count++) {
                f.field[f.count] = watcall(game::strchr_addr, f.p, ',');
                if (!f.field[f.count]) break;
                *(char*)f.field[f.count] = 0;
                f.field[f.count]++;
                f.p = f.field[f.count];
            }
            if (f.line[0] != '-') continue;
            switch ((uint8_t)f.line[1]) {
            case 'V':
                f.version = atoi_(f.field[0]);   // (no field check: a null pointer without a ',')
                if (f.version != 2) error_box(0x2d5, 0x2d6);
                break;
            case 'N':
                if (f.count != 0) watcall(game::strcpy_addr, k_name, f.field[0]);
                break;
            case 'B':
                if (f.count != 0) scheme_density = atoi_(f.field[0]);
                break;
            case 'R': load_row(f); break;
            case 'S': load_start(f); break;
            case 'P': load_powerup(f); break;
            default: error_box(0x61, 0x2f1); break;
            }
        } while (!at_eof(f.fp));
        watcall(game::fclose_addr, f.fp);
    } else {
        const uint32_t path = watcall(game::misc_data_path_addr, u(f.line));
        const uint32_t args[3] = {u(f.line), watcall(game::misc_get_message_addr, 0x2c7), path};
        cdecl_call(game::sprintf_addr, 3, args);
        const uint32_t c = G(uint8_t, 0x49d37a), b = G(uint8_t, 0x49a390);
        watcall(game::misc_message_box_addr, u(f.line), 0, b, c);
    }
    for (int32_t k = 0; k < 10; k++) watcall(game::you_set_team_addr, (uint32_t)k, (uint32_t)scheme_starts[k].team);
    for (f.i = 0; f.i < 13; f.i++) {
        if (arr(k_bornwith, f.i) > 0) watcall(game::value_set_addr, (uint32_t)(f.i + 0x32), (uint32_t)arr(k_bornwith, f.i));
        if (arr(k_has_override, f.i) != 0)
            watcall(game::value_set_addr, (uint32_t)(f.i + 0x190), (uint32_t)arr(k_override, f.i));
    }
    return 12;
}

// ---- scheme_get_cell -----------------------------------------------------------------------------------------
// 1 off the grid or '#', 2 ':', else 0 (':' tested first).
uint32_t scheme_get_cell_(int32_t x, int32_t y) {
    if (x < 0 || x >= scheme_width) return 1;
    if (y < 0 || y >= scheme_height) return 1;
    const char c = *(const char*)(scheme_rows[y] + (uint32_t)x);
    if (c == ':') return 2;
    if (c == '#') return 1;
    return 0;
}

// ---- scheme_set_cell -----------------------------------------------------------------------------------------
// Writes '#' for 1, ':' for 2, '.' for anything else (unsigned) at x,y; off the grid nothing. EAX: x (x off
// the grid or y < 0), y (y >= height), else the row table's slot address with its low byte the character.
uint32_t scheme_set_cell_(int32_t x, int32_t y, uint32_t type) {
    if (x < 0 || x >= scheme_width) return (uint32_t)x;
    if (y < 0) return (uint32_t)x;
    if (y >= scheme_height) return (uint32_t)y;
    const uint8_t c = type == 1 ? '#' : type == 2 ? ':' : '.';
    *(uint8_t*)(scheme_rows[y] + (uint32_t)x) = c;
    return ((u(scheme_rows) + (uint32_t)y * 4) & 0xffffff00u) | c;
}

// ---- scheme_fix_filename -------------------------------------------------------------------------------------
// The current scheme file name's last extension cut and ".sch" appended (unbounded). EAX: strcat's.
uint32_t scheme_fix_filename_() {
    const uint32_t dot = watcall(game::strrchr_addr, 0x4648c4, '.');
    if (dot) *(char*)dot = 0;
    return watcall(game::strcat_addr, 0x4648c4, k_dot_sch);
}

// ---- scheme_set_default --------------------------------------------------------------------------------------
// 'Basic grid pattern', density 90; odd rows ":#:#:#:#:#:#:#:", even rows all ':' (width bytes memcpy'd from the
// 15-character strings, reading past them for a wider grid); starts from VALUELST values 600+2i / 601+2i wrapped
// into the grid (spins forever for a width/height <= 0), team i&1; the four powerup arrays cleared for 15
// entries (13 used). EAX: 14 (the last loop counter).
uint32_t scheme_set_default_() {
    watcall(game::strcpy_addr, k_name, 0x4583e3);   // "Basic grid pattern"
    scheme_density = 0x5a;
    for (int32_t i = 0; i < scheme_height; i++) {
        const uint32_t src = (i & 1) ? 0x4583f6 : 0x458406;   // ":#:#:#:#:#:#:#:" / ":::::::::::::::"
        watcall(game::memcpy_addr, scheme_rows[i], src, (uint32_t)scheme_width);
    }
    for (int32_t i = 0; i < 10; i++) {
        int32_t x = (int32_t)watcall(game::value_get_addr, (uint32_t)(i * 2 + 0x258));
        int32_t y = (int32_t)watcall(game::value_get_addr, (uint32_t)(i * 2 + 0x259));
        x = wrap(x, scheme_width);
        y = wrap(y, scheme_height);
        scheme_starts[i].x = x;
        scheme_starts[i].y = y;
        scheme_starts[i].team = i & 1;
    }
    for (int32_t i = 0; i < 15; i++) {
        arr(k_bornwith, i) = 0;
        arr(k_has_override, i) = 0;
        arr(k_override, i) = 0;
        arr(k_forbidden, i) = 0;
    }
    return 14;
}

// ---- scheme_set_all_clear ------------------------------------------------------------------------------------
// The default scheme, renamed 'All Clear', density 100, every row all ':' (its argument unused). EAX: the row
// counter at the end (height, or 0 when height <= 0).
uint32_t scheme_set_all_clear_() {
    watcall(game::scheme_set_default_addr);
    watcall(game::strcpy_addr, k_name, 0x458416);   // "All Clear"
    scheme_density = 0x64;
    int32_t i;
    for (i = 0; i < scheme_height; i++) watcall(game::memcpy_addr, scheme_rows[i], 0x458406, (uint32_t)scheme_width);
    return (uint32_t)i;
}

// ---- scheme_read_title ---------------------------------------------------------------------------------------
// The title (0x45e044) starts as message 0x2d7; `name` (data path, "rt", no extension change) is read line by
// line (fgets 255) until a line starting "-N" with a ',' somewhere: the line is cut at its 99th byte and the text
// after that ',' copied (unbounded: a ',' beyond the cut copies the rest of the 255-byte line, past the
// 100-byte buffer into 0x45e0a8), cut at its '\n'. Stops at EOF (flag tested after each line). EAX: 0x45e044.
uint32_t scheme_read_title_(uint32_t name) {
    char line[0x100];
    watcall(game::strcpy_addr, k_title, watcall(game::misc_get_message_addr, 0x2d7));
    const uint32_t fp = watcall(game::fopen_addr, watcall(game::misc_data_path_addr, name), k_rt);
    if (!fp) return k_title;
    do {
        line[0] = 0;
        watcall(game::fgets_addr, u(line), 0xff, fp);
        if (line[0] != '-' || line[1] != 'N') continue;
        uint32_t p = watcall(game::strchr_addr, u(line), ',');
        if (!p) continue;
        p++;
        line[0x63] = 0;
        watcall(game::strcpy_addr, k_title, p);
        p = watcall(game::strchr_addr, k_title, '\n');
        if (p) *(char*)p = 0;
        break;
    } while (!at_eof(fp));
    watcall(game::fclose_addr, fp);
    return k_title;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(shutdown) { return scheme_shutdown_(a.eax); }
ADAPTER(init) { (void)a; return scheme_init_(); }
ADAPTER(save) { return scheme_save_(a.eax); }
ADAPTER(load) { return scheme_load_(a.eax); }
// the wrapper: scheme_load through its original address on the current scheme file name, its EAX handed back
ADAPTER(load_current) { (void)a; return watcall(game::scheme_load_addr, 0x4648c4); }
ADAPTER(get_cell) { return scheme_get_cell_((int32_t)a.eax, (int32_t)a.edx); }
ADAPTER(set_cell) { return scheme_set_cell_((int32_t)a.eax, (int32_t)a.edx, a.ebx); }
ADAPTER(fix_filename) { (void)a; return scheme_fix_filename_(); }
ADAPTER(set_default) { (void)a; return scheme_set_default_(); }
ADAPTER(set_all_clear) { (void)a; return scheme_set_all_clear_(); }
ADAPTER(read_title) { return scheme_read_title_(a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// (the rows and the start table live in the heap; the .SCH files go through the C library, replayed in shadow
// checks. scheme_init registers an exit handler; save and load can show message boxes: not shadowed)
PORT_FN(scheme_shutdown, shutdown_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(scheme_init, init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(scheme_save, save_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(scheme_load, load_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(scheme_load_current, load_current_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(scheme_get_cell, get_cell_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(scheme_set_cell, set_cell_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(scheme_fix_filename, fix_filename_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(scheme_set_default, set_default_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(scheme_set_all_clear, set_all_clear_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(scheme_read_title, read_title_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
