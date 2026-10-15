// bmport -- rewrites of the options file code: options.ini (the name at 0x45b910) loaded at start-up, keyword
// by keyword, into the option globals, clamped, and written back by an exit handler.
//
// The file: "keyword=value" lines, keywords case-insensitive (the game's stricmp), values through the game's
// atoi (strcpy for the two strings); "keydef=set,key,scancode" fills the key table. Other lines with an '='
// are logged as unknown; lines without one, or shorter than two characters, are skipped.
//
//   0x464998 levelno            0x464a7c num_to_win_match     0x464974 enclosement_depth
//   0x464930 conveyor_speed     0x464964 team_play            0x464940 stomped_bombs_detonate
//   0x464ae8 random_start       0x46497c win_by_kills         0x4648bc goldman
//   0x4648c4 schemefilename (char[0x64])                      0x464948 playtime (seconds, 1001 = no limit)
//   0x464968 assign_keyboards   0x464990 diseases_destroyable 0x464928 lost_net_revert_ai
//   0x4648c0 disable_game_music 0x464970 modemport            0x46482c modembaud
//   0x4648b8 modemirq           0x464830 modemdial (char[0x88]) 0x464828 netprotocol
//   0x464824 smallmemory        0x4645bc the key table: int[2][10] scancodes (two keyboard sets)
//   0x4a2ca4 the keyboard layout (1 = AZERTY)
#include "bmport.h"
#include "game_api.h"
#include "port.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
const uint32_t k_ini_name = 0x45b910;     // -> "options.ini"
const uint32_t k_keys = 0x4645bc;         // the key table, int[2][10]
int32_t& opt(uint32_t addr) { return G(int32_t, addr); }

// fprintf(f, fmt, v) through the game's (__cdecl)
uint32_t fprintf3(uint32_t f, uint32_t fmt, uint32_t v) {
    const uint32_t args[3] = {f, fmt, v};
    return cdecl_call(game::fprintf_addr, 3, args);
}

// ---- options_save_ini ----------------------------------------------------------------------------------------
// The exit handler: every option then the 20 key definitions, written in this order (stomped_bombs_detonate after
// random_start, unlike the reader's). Not opened: 0 (fopen's); else fclose's result.
struct SaveLine { uint32_t fmt, var; bool by_addr; };
const SaveLine k_save[] = {
    {0x4587c4, 0x464998, false},   // "levelno=%d\n"
    {0x4587d0, 0x464a7c, false},   // "num_to_win_match=%u\n"
    {0x4587e5, 0x464974, false},   // "enclosement_depth=%u\n"
    {0x4587fb, 0x464930, false},   // "conveyor_speed=%u\n"
    {0x45880e, 0x464964, false},   // "team_play=%u\n"
    {0x45881c, 0x464ae8, false},   // "random_start=%u\n"
    {0x45882d, 0x464940, false},   // "stomped_bombs_detonate=%u\n"
    {0x458848, 0x46497c, false},   // "win_by_kills=%u\n"
    {0x458859, 0x4648bc, false},   // "goldman=%u\n"
    {0x458865, 0x4648c4, true},    // "schemefilename=%s\n"
    {0x458878, 0x464948, false},   // "playtime=%u\n"
    {0x458885, 0x464968, false},   // "assign_keyboards=%u\n"
    {0x45889a, 0x464990, false},   // "diseases_destroyable=%u\n"
    {0x4588b3, 0x464928, false},   // "lost_net_revert_ai=%u\n"
    {0x4588ca, 0x4648c0, false},   // "disable_game_music=%u\n"
    {0x4588e1, 0x464970, false},   // "modemport=%u\n"
    {0x4588ef, 0x46482c, false},   // "modembaud=%u\n"
    {0x4588fd, 0x4648b8, false},   // "modemirq=%u\n"
    {0x45890a, 0x464830, true},    // "modemdial=%s\n"
    {0x458918, 0x464828, false},   // "netprotocol=%u\n"
    {0x458928, 0x464824, false},   // "smallmemory=%u\n"
};
uint32_t options_save_ini_() {
    const uint32_t f = watcall(game::fopen_addr, G(uint32_t, k_ini_name), 0x4587a7);   // "wt"
    if (!f) return f;
    const uint32_t a0[2] = {f, 0x4587aa};                              // ";Bomberman Options file.\n"
    cdecl_call(game::fprintf_addr, 2, a0);
    for (const SaveLine& l : k_save) fprintf3(f, l.fmt, l.by_addr ? l.var : G(uint32_t, l.var));
    for (int32_t set = 0; set < 2; set++)
        for (int32_t key = 0; key < 10; key++) {
            const uint32_t a[5] = {f, 0x458938, (uint32_t)set, (uint32_t)key,   // "keydef=%u,%u,%u\n"
                                   G(uint32_t, k_keys + set * 0x28 + key * 4)};
            cdecl_call(game::fprintf_addr, 5, a);
        }
    return watcall(game::fclose_addr, f);
}

// ---- options_first_run ---------------------------------------------------------------------------------------
// options.ini there: load it and VALUELST.RES. Not there (the first run): ask high or low memory (a list of
// messages 0x51e/0x51f titled 0x514) into smallmemory, show its help page, load VALUELST.RES; cancelled (< 0):
// nothing set or loaded. The result: misc_load_valuelst's, or gnw_mouse_hide's.
uint32_t options_first_run_() {
    const uint32_t f = watcall(game::fopen_addr, G(uint32_t, k_ini_name), 0x458949);   // "rt"
    if (f) {
        watcall(game::fclose_addr, f);
        watcall(game::options_load_ini_addr);
        return watcall(game::misc_load_valuelst_addr);
    }
    uint32_t items[2];
    items[0] = watcall(game::misc_get_message_addr, 0x51e);
    items[1] = watcall(game::misc_get_message_addr, 0x51f);
    watcall(game::gnw_mouse_show_addr);
    const uint32_t colour = G(uint8_t, 0x49d38f);       // read before the title is fetched, as the original does
    const uint32_t title = watcall(game::misc_get_message_addr, 0x514);
    const uint32_t st[3] = {100, 100, colour};
    const int32_t r = (int32_t)watcall_stack(game::misc_list_select_addr, 3, st, title, u(items), 2, 0);
    if (r >= 0) {
        opt(0x464824) = r;
        if (opt(0x464824) != 0)
            watcall(game::misc_text_viewer_addr, 0x45894c);    // "lowmem.bm"
        else
            watcall(game::misc_text_viewer_addr, 0x458956);    // "highmem.bm"
        watcall(game::misc_load_valuelst_addr);
    }
    return watcall(game::gnw_mouse_hide_addr);
}

// ---- options_default_keys ------------------------------------------------------------------------------------
// Set A: up, right, down, left, space, enter; set B: R, G, F, D, S and a sixth key by layout (A, Q on AZERTY).
// The result: that last scancode.
uint32_t options_default_keys_() {
    int32_t* const k = &G(int32_t, k_keys);
    k[0] = 0xc8; k[1] = 0xcd; k[2] = 0xd0; k[3] = 0xcb; k[4] = 0x39; k[5] = 0x1c;
    k[10] = 0x13; k[11] = 0x22; k[12] = 0x21; k[13] = 0x20; k[14] = 0x1f;
    const int32_t layout = G(int32_t, 0x4a2ca4);
    const int32_t v = layout == 1 ? 0x10 : 0x1e;        // (layouts 0, 3, 4 and the rest all 0x1e)
    k[15] = v;
    return (uint32_t)v;
}

// ---- options_load_ini ----------------------------------------------------------------------------------------
// The keywords in the original's (unrolled) test order; the first match wins
struct Keyword { uint32_t name, var; bool str; };
const Keyword k_keywords[] = {
    {0x458961, 0x464998, false},   // "levelno"
    {0x458969, 0x464a7c, false},   // "num_to_win_match"
    {0x45897a, 0x464974, false},   // "enclosement_depth"
    {0x45898c, 0x464930, false},   // "conveyor_speed"
    {0x45899b, 0x464964, false},   // "team_play"
    {0x4589a5, 0x464940, false},   // "stomped_bombs_detonate"
    {0x4589bc, 0x464ae8, false},   // "random_start"
    {0x4589c9, 0x46497c, false},   // "win_by_kills"
    {0x4589d6, 0x4648bc, false},   // "goldman"
    {0x4589de, 0x4648c4, true},    // "schemefilename" (strcpy, unbounded)
    {0x4589ed, 0x464948, false},   // "playtime"
    {0x4589f6, 0x464968, false},   // "assign_keyboards"
    {0x458a07, 0x464990, false},   // "diseases_destroyable"
    {0x458a1c, 0x464928, false},   // "lost_net_revert_ai"
    {0x458a2f, 0x4648c0, false},   // "disable_game_music"
    {0x458a42, 0x464970, false},   // "modemport"
    {0x458a4c, 0x46482c, false},   // "modembaud"
    {0x458a56, 0x4648b8, false},   // "modemirq"
    {0x458a5f, 0x464830, true},    // "modemdial" (strcpy, unbounded)
    {0x458a69, 0x464828, false},   // "netprotocol"
    {0x458a75, 0x464824, false},   // "smallmemory"
};
uint32_t atoi_(uint32_t s) { return watcall(game::atoi_addr, s); }
// 0 or 1
void to_bool(uint32_t addr) { opt(addr) = opt(addr) != 0 ? 1 : 0; }
// Below the value-list maximum (id): else that maximum - 1 (value_get called again for it)
void clamp_below(uint32_t addr, uint32_t id) {
    if (!((int32_t)watcall(game::value_get_addr, id) > opt(addr))) opt(addr) = (int32_t)watcall(game::value_get_addr, id) - 1;
}
// Lines read up to 255 bytes with fgets until the stream's EOF flag (FILE +0xc bit 0x10) is set -- tested after
// each line, so a read error that never sets EOF loops forever. A line is skipped when its SECOND byte is 0 (so
// a one-character line is), or has no '='; the value ends at the first '\n'. Then the clamps, the clock limit
// (playtime) and the 0/1 flags run whether or not the file opened; team play turns win_by_kills off.
// The result: smallmemory (0 or 1), left in EAX by the last flag.
uint32_t options_load_ini_() {
    const uint32_t f = watcall(game::fopen_addr, G(uint32_t, k_ini_name), 0x458949);   // "rt"
    if (f) {
        char line[0x100];
        do {
            watcall(game::memset_addr, u(line), 0, 0x100);
            line[0] = 0;
            watcall(game::fgets_addr, u(line), 0xff, f);
            if (line[1] == 0) continue;
            uint32_t val = watcall(game::strchr_addr, u(line), '=');
            if (!val) continue;
            *(char*)val++ = 0;
            const uint32_t nl = watcall(game::strchr_addr, val, '\n');
            if (nl) *(char*)nl = 0;
            bool done = false;
            for (const Keyword& k : k_keywords) {
                if (watcall(game::stricmp_addr, u(line), k.name) != 0) continue;
                if (k.str) watcall(game::strcpy_addr, k.var, val);
                else opt(k.var) = (int32_t)atoi_(val);
                done = true;
                break;
            }
            if (done) continue;
            if (watcall(game::stricmp_addr, u(line), 0x458a81) == 0) {      // "keydef": set (0-1),key (0-9),scancode
                const int32_t set = (int32_t)atoi_(val);
                if (set < 0 || set > 1) continue;
                uint32_t p = watcall(game::strchr_addr, val, ',');
                if (!p) continue;
                p++;
                const int32_t key = (int32_t)atoi_(p);
                if (key < 0 || key >= 10) continue;
                uint32_t q = watcall(game::strchr_addr, p, ',');
                if (!q) continue;
                q++;
                const uint32_t code = atoi_(q);
                G(uint32_t, k_keys + set * 0x28 + key * 4) = code;
                continue;
            }
            // "WARNING: undefined equality in file '%s'\n", then "Text: '%s' == '%s'\n"
            const uint32_t w1[2] = {0x458a88, G(uint32_t, k_ini_name)};
            cdecl_call(game::gnw_debug_print_addr, 2, w1);
            const uint32_t w2[3] = {0x458ab2, u(line), val};
            cdecl_call(game::gnw_debug_print_addr, 3, w2);
        } while (!(G(uint8_t, f + 0xc) & 0x10));
        watcall(game::fclose_addr, f);
    }
    if (opt(0x464998) < -1) opt(0x464998) = -1;             // levelno: -1 (random) up to value 0x23 - 1
    clamp_below(0x464998, 0x23);
    if (opt(0x464a7c) < 1) opt(0x464a7c) = 1;               // num_to_win_match
    if (opt(0x464974) < 0) opt(0x464974) = 0;               // enclosement_depth
    clamp_below(0x464974, 0x1c);
    if (opt(0x464930) < 0) opt(0x464930) = 0;               // conveyor_speed
    clamp_below(0x464930, 0xbd);
    if (opt(0x464948) < 60) opt(0x464948) = 60;             // playtime: 60..600, or 1001
    if (opt(0x464948) != 1001 && opt(0x464948) > 600) opt(0x464948) = 600;
    if (opt(0x464828) < 0) opt(0x464828) = 0;               // netprotocol 0..3
    if (opt(0x464828) > 3) opt(0x464828) = 3;
    watcall(game::clock_set_limit_addr, (uint32_t)opt(0x464948));
    to_bool(0x464964);     // team_play
    to_bool(0x464ae8);     // random_start
    to_bool(0x464940);     // stomped_bombs_detonate
    to_bool(0x46497c);     // win_by_kills
    to_bool(0x4648bc);     // goldman
    to_bool(0x464968);     // assign_keyboards
    to_bool(0x464824);     // smallmemory
    if (opt(0x464964) != 0) opt(0x46497c) = 0;
    return (uint32_t)opt(0x464824);
}

// ---- options_init --------------------------------------------------------------------------------------------
// Defaults (levelno 0, modem port 2, 19200 baud, irq 3, dial "555-1212", the keys, scheme "BASIC.SCH"
// uppercased), options.ini loaded over them, options_save_ini registered as an exit handler. The result:
// misc_register_deinit's.
uint32_t options_init_() {
    opt(0x464998) = 0;
    opt(0x464970) = 2;
    opt(0x46482c) = 0x4b00;
    opt(0x4648b8) = 3;
    watcall(game::strcpy_addr, 0x464830, 0x458ac6);         // "555-1212"
    watcall(game::options_default_keys_addr);
    watcall(game::strcpy_addr, 0x4648c4, 0x458acf);         // "BASIC.SCH"
    watcall(game::misc_strupr_addr, 0x4648c4);
    watcall(game::options_load_ini_addr);
    return watcall(game::misc_register_deinit_addr, game::options_save_ini_addr);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(save_ini) { (void)a; return options_save_ini_(); }
ADAPTER(first_run) { (void)a; return options_first_run_(); }
ADAPTER(default_keys) { (void)a; return options_default_keys_(); }
ADAPTER(load_ini) { (void)a; return options_load_ini_(); }
ADAPTER(init) { (void)a; return options_init_(); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// (the file I/O goes through the C library and is replayed in shadow checks; first_run shows UI, init registers
// an exit handler, so those two aren't shadowed)
PORT_FN(options_save_ini, save_ini_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_first_run, first_run_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_default_keys, default_keys_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_load_ini, load_ini_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_init, init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
