// bmport -- stage 2.2c: GNW's keyboard: the key states (0x4a2ba0, one byte per scan code: 0 up, 1 down, 2 held),
// the event ring (0x4a1ea0, 64 dwords {scan code, (unset), modifier bits}; head 0x45c3b4, tail 0x45c3b8), the
// lock keys (0x45c3be: 1 Num, 2 Caps, 4 Scroll), the keys held (0x4a2ca8), the 0xE0 prefix (0x45c3bc), the
// key table each layout fills (0x4a1fa0: 256 keys x 6 words -- 1 plain, 2 Shift, 3 left Alt, 4 right Alt,
// 5 Ctrl) and the layout's decoder (0x45c3c0), the press times (0x4a2db0: 256 x {time, count}).
//
// The layouts' tables are data here (hook/gnw_kbmaps.inc, made by tools/kbmap.py running the original
// functions on each layout); their decoders (English, French, German, Italian, Spanish) Caps-shift the
// letter keys and compose the dead keys.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
uint32_t& layout() { return G(uint32_t, 0x4a2ca4); }
uint8_t& locks() { return G(uint8_t, 0x45c3be); }
uint8_t& kb_on() { return G(uint8_t, 0x45c3a8); }
uint8_t& held() { return G(uint8_t, 0x4a2ca8); }
uint32_t& head() { return G(uint32_t, 0x45c3b4); }
uint32_t& tail() { return G(uint32_t, 0x45c3b8); }
uint8_t* key_state() { return (uint8_t*)0x4a2ba0; }

struct KeyWord { uint8_t key, field; uint16_t code; };
struct KeyMapGroup { uint8_t layouts; const KeyWord* words; int n; };
#include "gnw_kbmaps.inc"

// the group a layout falls in: 0, 1, 3 and 4 have their own; every other value goes with 2
void apply_map(const KeyMapGroup* groups, int n, uint32_t L) {
    const uint32_t bit = L == 0 || L == 1 || L == 3 || L == 4 ? 1u << L : 1u << 2;
    for (int g = 0; g < n; g++)
        if (groups[g].layouts & bit)
            for (int k = 0; k < groups[g].n; k++)
                G(uint16_t, 0x4a1fa0 + groups[g].words[k].key * 12 + groups[g].words[k].field * 2) = groups[g].words[k].code;
}
#define GROUPS(a) a, (int)(sizeof a / sizeof a[0])

void kb_map_ascii_english_us_() {
    watcall(game::memset_addr, 0x4a1fa0, 0xffffffff, 0xc00);
    apply_map(GROUPS(k_english_us), layout());
}
// the others start from the US map (made for the same layout) and write the layout back as they found it
void kb_map_ascii_(const KeyMapGroup* groups, int n) {
    watcall(game::gnw_kb_map_ascii_english_us_addr);
    const uint32_t L = layout();
    apply_map(groups, n, L);
    layout() = L;
}

// The keyboard's state cleared: keys, the ring, the device, the press times
void clear_state() {
    held() = 0;
    watcall(game::__STOSB_addr, 0x4a2ba0, 0, 0, 0x100);
    head() = 0;
    tail() = 0;
}
int32_t kb_init_() {
    const uint8_t was = kb_on();
    if (was) return -1;
    kb_on() = 1;
    held() = was;
    watcall(game::__STOSB_addr, 0x4a2ba0, 0, 0, 0x100);
    head() = 0;
    tail() = 0;
    watcall(game::gnw_keyboard_device_reset_addr);
    watcall(game::gnw_clear_time_stamps_addr);
    watcall(game::gnw_kb_init_lock_status_addr);
    watcall(game::gnw_kb_set_layout_addr, 0);
    G(uint32_t, 0x4a2ca0) = watcall(game::gnw_get_time_addr);
    return 0;
}
void kb_close_() { if (kb_on()) kb_on() = 0; }
void kb_clear_() {
    if (kb_on()) clear_state();
    watcall(game::gnw_keyboard_device_reset_addr);
    watcall(game::gnw_clear_time_stamps_addr);
}
uint32_t kb_getch_() { return kb_on() ? watcall(G(uint32_t, 0x45c3c0)) : 0xffffffff; }

// The layout, and its table and decoder; a layout over 4 is refused (the old one kept)
void kb_set_layout_(uint32_t L) {
    static const uint32_t decoders[5] = {0x434104, 0x4343ac, 0x4348a4, 0x434ea8, 0x435150};
    static const uint32_t maps[5] = {0x435ec8, 0x438500, 0x438c6c, 0x4395f8, 0x439c34};
    const uint32_t old = layout();
    layout() = L;
    if (L > 4) { layout() = old; return; }
    G(uint32_t, 0x45c3c0) = decoders[L];
    watcall(maps[L]);
}

// Caps, Num and Scroll Lock as Windows has them
void kb_init_lock_status_() {
    typedef short(WINAPI * GetKeyState_t)(int);
    GetKeyState_t get = *(GetKeyState_t*)0x4a7158;
    if (get(0x14) & 1) locks() |= 2;
    if (get(0x90) & 1) locks() |= 1;
    if (get(0x91) & 1) locks() |= 4;
}

// The ring's n-th event from the tail, if there are that many (the write position doesn't count)
int32_t kb_buffer_peek_(int32_t n, uint32_t* out) {
    const uint32_t t = tail(), h = head();
    int32_t r = -1;
    if (t != h) {
        const int32_t have = (int32_t)h > (int32_t)t ? (int32_t)(h - t) - 1 : 0x40 - (int32_t)t - 1 + (int32_t)h;
        if (n <= have) {
            *out = 0x4a1ea0 + ((uint32_t)(n + (int32_t)t) & 0x3f) * 4;
            r = 0;
        }
    }
    head() = h;
    tail() = t;
    return r;
}

void clear_time_stamps_() {
    for (uint32_t k = 0; k < 0x100; k++) {
        G(uint32_t, 0x4a2db0 + k * 8) = 0xffffffff;
        G(uint16_t, 0x4a2db4 + k * 8) = 0;
    }
}

// A key going down or up (bit 7), as a scan code, 0xE0 a prefix for the next one: the vcr records it;
// the key states, the lock keys and the keys held move; a key going down is queued with the modifiers
// as they are. Pause (0xC6) down clears the keyboard.
void kb_simulate_key_(uint32_t eax) {
    uint16_t key = (uint16_t)eax;
    uint8_t bl = locks();
    if (G(uint32_t, 0x45c530) == 0 && G(uint32_t, 0x45c52c) != 0xfff) {     // the vcr recording
        const uint32_t n = G(uint32_t, 0x45c52c);
        const uint32_t rec = G(uint32_t, 0x45c528) + n * 0x18;
        G(uint32_t, rec) = 2;
        G(uint16_t, rec + 0xc) = key;
        G(uint32_t, rec + 4) = G(uint32_t, 0x45c534);
        G(uint32_t, 0x45c52c) = n + 1;
        G(uint32_t, rec + 8) = G(uint32_t, 0x45c538);
    }
    G(uint32_t, 0x4a2ca0) = watcall(game::gnw_get_time_addr);
    if (key == 0xe0) {
        G(uint16_t, 0x45c3bc) = 0x80;
        bl = locks();
    } else {
        bl = locks();
        uint16_t state;
        if (key & 0x80) {
            key &= 0x7f;                            // (the high byte cleared with it)
            state = 0;
        } else state = 1;
        key = (uint16_t)(key + G(uint16_t, 0x45c3bc));
        if (state && key_state()[key]) state = 2;
        if (key_state()[key] != state) {
            key_state()[key] = (uint8_t)state;
            if (state == 1) held()++;
            else if (state == 0) held()--;
        }
        if (state) {
            uint32_t ev = (uint8_t)key;             // (byte 1 the original's stack garbage: 0 here)
            if (key == 0x3a) {                      // Caps Lock: on; off again on the US layout only
                if (!(bl & 2)) { bl |= 2; locks() = bl; }
                else {
                    locks() = bl;
                    if (layout() == 0) { bl &= 0xfd; locks() = bl; }
                }
            } else if (key == 0x45) {
                bl ^= 1;
                locks() = bl;
            } else if (key == 0x46) {
                bl ^= 4;
                locks() = bl;
            } else {
                locks() = bl;
                if ((key == 0x2a || key == 0x36) && (locks() & 2) && layout() != 0)   // Shift ends Caps elsewhere
                    locks() = locks() & 0xfd;
            }
            bl = locks();
            uint32_t mods = 0;
            if (bl) {
                if (bl & 1) mods |= 2;
                if (bl & 2) mods |= 1;
                if (bl & 4) mods |= 4;
            }
            if (key_state()[0x2a]) mods |= 8;
            if (key_state()[0x36]) mods |= 0x10;
            if (key_state()[0x38]) mods |= 0x20;
            if (key_state()[0xb8]) mods |= 0x40;
            if (key_state()[0x1d]) mods |= 0x80;
            if (key_state()[0x9d]) mods |= 0x100;
            ev |= mods << 16;
            const uint32_t next = (head() + 1) & 0x3f;
            if (next != tail()) {
                const uint32_t at = head();
                head() = next;
                G(uint32_t, 0x4a1ea0 + at * 4) = ev;
            }
        }
        G(uint16_t, 0x45c3bc) = 0;
    }
    locks() = bl;
    if (key_state()[0xc6]) {
        if (kb_on()) {
            held() = 0;
            watcall(game::__STOSB_addr, 0x4a2ba0, 0, 0, 0x100);
            head() = 0;
            tail() = 0;
        }
        watcall(game::gnw_keyboard_device_reset_addr);
        watcall(game::gnw_clear_time_stamps_addr);
    }
}

// A DirectInput key event {scan code, down}: the extended keys (keypad Enter and /, the Alt, Ctrl and
// cursor keys) as 0xE0 and the code less 0x80; the press time kept. While the vcr plays, a key stops it.
void keyboard_event_(const uint8_t* e) {
    const uint8_t sc = e[0];
    bool ext = (sc >= 0x9c && sc <= 0x9d) || sc == 0xb5 || sc == 0xb8 || (sc >= 0xc7 && sc <= 0xc9) || sc == 0xcb ||
               sc == 0xcd || (sc >= 0xcf && sc <= 0xd3);
    uint16_t code = G(uint8_t, 0x4a2cb0 + sc);
    if (G(uint32_t, 0x45c530) == 1) {
        if (G(uint8_t, 0x45c53c) & 1) {
            G(uint32_t, 0x45c540) = 2;
            watcall(game::gnw_vcr_stop_addr);
        }
        return;
    }
    if (ext) {
        watcall(game::gnw_kb_simulate_key_addr, 0xe0);
        code = (uint16_t)(code - 0x80);
    }
    if (e[1] == 0) {
        code |= 0x80;
        G(uint32_t, 0x4a2db0 + e[0] * 8) = 0xffffffff;
    } else {
        G(uint32_t, 0x4a2db0 + e[0] * 8) = watcall(game::gnw_get_time_addr);
        G(uint16_t, 0x4a2db4 + e[0] * 8) = 0;
    }
    watcall(game::gnw_kb_simulate_key_addr, code);
}

// ---- decoding: the next event to a character -----------------------------------------------------------
// The tail event's character from the table by its modifiers (Ctrl, right Alt, left Alt, Shift); the keypad's
// keys (and its / * - + Enter) give nothing while the keypad's off (0x45c3b0). The event is taken.
int32_t take() {
    if (tail() != head()) tail() = (tail() + 1) & 0x3f;
    return -1;
}
int32_t kb_next_ascii_() {
    uint8_t* e;
    if (watcall(game::gnw_kb_buffer_peek_addr, 0, u(&e)) != 0) return -1;
    const uint8_t sc = e[0];
    if ((sc == 0xb5 || sc == 0x37 || sc == 0x4a || sc == 0x4e || sc == 0x9c) && G(uint32_t, 0x45c3b0)) return take();
    if (sc == 0x52 || sc == 0x4f || sc == 0x50 || sc == 0x51 || sc == 0x4b || sc == 0x4c || sc == 0x4d || sc == 0x47 ||
        sc == 0x48 || sc == 0x49 || sc == 0x53) {
        if (G(uint32_t, 0x45c3b0)) return take();
        const uint8_t m = e[2];
        if (!(m & 0x60) && (m & 2)) e[2] = m & 0x18 ? m & 0xe7 : m | 8;   // Num Lock: the keypad shifted
    }
    int32_t c;
    const uint32_t row = 0x4a1fa0 + e[0] * 12;
    if (G(uint16_t, (uint32_t)e + 2) & 0x180) c = G(int32_t, row + 8);       // Ctrl
    else if (e[2] & 0x20) c = G(int32_t, row + 4);                            // left Alt
    else if (e[2] & 0x40) c = G(int32_t, row + 6);                            // right Alt
    else if (e[2] & 0x18) c = G(int32_t, row + 2);                            // Shift
    else c = G(int32_t, row);
    c >>= 16;
    take();
    return c;
}

// English: Caps Lock shifts the letters (A, Q, W, Y, Z and M where the layout puts them)
bool is_letter(uint8_t sc, uint32_t L) {
    const uint8_t a = L == 1 ? 0x10 : 0x1e, m = L == 1 ? 0x27 : 0x32, q = L == 1 ? 0x1e : 0x10, w = L == 1 ? 0x2c : 0x11;
    const bool known = L == 0 || L == 1 || L == 3 || L == 4;
    const uint8_t y = known ? 0x15 : 0x2c, z = L == 1 ? 0x11 : known ? 0x2c : 0x15;
    static const uint8_t fixed[] = {0x30, 0x2e, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x31, 0x18, 0x19,
                                    0x13, 0x1f, 0x14, 0x16, 0x2f, 0x2d};
    if (sc == a || sc == m || sc == q || sc == w || sc == y || sc == z) return true;
    for (uint8_t f : fixed) if (sc == f) return true;
    return false;
}
void caps_shift(uint8_t* e) { e[2] = e[2] & 0x18 ? e[2] & 0xe7 : e[2] | 8; }
int32_t kb_next_ascii_english_us_() {
    uint8_t* e;
    if (watcall(game::gnw_kb_buffer_peek_addr, 0, u(&e)) != 0) return -1;
    if ((e[2] & 1) && is_letter(e[0], layout())) caps_shift(e);
    return (int32_t)watcall(game::gnw_kb_next_ascii_addr);
}

}  // namespace

namespace {

// The dead keys: an accent key, then (past any Shift presses) a vowel -- A (where the layout puts it), E, I, O,
// U -- makes the accented letter (Latin-1, capital when the vowel is shifted), and every event up to it is
// taken. 1 and *out the letter; 0 no vowel (nothing taken); -1 the events ran out.
const uint8_t k_grave[5][2] = {{0xe0, 0xc0}, {0xe8, 0xc8}, {0xec, 0xcc}, {0xf2, 0xd2}, {0xf9, 0xd9}};
const uint8_t k_acute[5][2] = {{0xe1, 0xc1}, {0xe9, 0xc9}, {0xed, 0xcd}, {0xf3, 0xd3}, {0xfa, 0xda}};
const uint8_t k_circumflex[5][2] = {{0xe2, 0xc2}, {0xea, 0xca}, {0xee, 0xce}, {0xf4, 0xd4}, {0xfb, 0xdb}};
const uint8_t k_diaeresis[5][2] = {{0xe4, 0xc4}, {0xeb, 0xcb}, {0xef, 0xcf}, {0xf6, 0xd6}, {0xfc, 0xdc}};
int compose(const uint8_t (*accent)[2], int32_t* out) {
    uint8_t* nx;
    int n = 1;
    if (watcall(game::gnw_kb_buffer_peek_addr, 1, u(&nx)) != 0) return -1;
    while (nx[0] == 0x2a || nx[0] == 0x36) {      // (each look is one behind the count: the original's order)
        if ((int32_t)watcall(game::gnw_kb_buffer_peek_addr, (uint32_t)n, u(&nx)) == -1) return -1;
        n++;
    }
    if (n == 1) nx[2] &= 0xe7;
    const int shifted = (G(uint16_t, (uint32_t)nx + 2) & 0x18) != 0;
    const uint8_t vowels[5] = {(uint8_t)(layout() == 1 ? 0x10 : 0x1e), 0x12, 0x17, 0x18, 0x16};
    for (int v = 0; v < 5; v++)
        if (nx[0] == vowels[v]) {
            for (; n >= 0; n--) if (tail() != head()) tail() = (tail() + 1) & 0x3f;
            *out = accent[v][shifted];
            return 1;
        }
    return 0;
}
int32_t decode_rest() { return (int32_t)watcall(game::gnw_kb_next_ascii_addr); }
// the accent's outcome: the letter, -1, or on to the plain decoder
int32_t with_accent(const uint8_t (*accent)[2]) {
    int32_t c;
    const int r = compose(accent, &c);
    if (r < 0) return -1;
    if (r > 0) return c;
    return decode_rest();
}

// French: Caps Lock is Shift; ^ (0x1A) a circumflex, Shift+^ a diaeresis
int32_t kb_next_ascii_french_() {
    uint8_t* e;
    if (watcall(game::gnw_kb_buffer_peek_addr, 0, u(&e)) == 0) {
        if (e[2] & 1) e[2] |= 8;
        if (e[0] == 0x1a) return with_accent(G(uint16_t, (uint32_t)e + 2) & 0x18 ? k_diaeresis : k_circumflex);
    }
    return decode_rest();
}
// German: Caps Lock is Shift; the accent key (0x0D) acute, Shift for grave; ^ (0x29) a circumflex
int32_t kb_next_ascii_german_() {
    uint8_t* e;
    if (watcall(game::gnw_kb_buffer_peek_addr, 0, u(&e)) == 0) {
        if (e[2] & 1) e[2] |= 8;
        if (e[0] == 0x0d) return with_accent(e[2] & 0x18 ? k_grave : k_acute);
        if (e[0] == 0x29 && !(e[2] & 0x18)) return with_accent(k_circumflex);
    }
    return decode_rest();
}
// Italian: as English
int32_t kb_next_ascii_italian_() { return kb_next_ascii_english_us_(); }
// Spanish: Caps Lock is Shift, and shifts the letters again (back to small); ` (0x1A) grave, Shift for a
// circumflex; the accent key (0x28) acute, Shift for a diaeresis
int32_t kb_next_ascii_spanish_() {
    uint8_t* e;
    if (watcall(game::gnw_kb_buffer_peek_addr, 0, u(&e)) == 0) {
        if (e[2] & 1) {
            e[2] |= 8;
            if (is_letter(e[0], layout())) caps_shift(e);
        }
        const int shifted = (e[2] & 0x18) != 0;
        if (e[0] == 0x1a) return with_accent(shifted ? k_circumflex : k_grave);
        if (e[0] == 0x28) return with_accent(shifted ? k_diaeresis : k_acute);
    }
    return decode_rest();
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(map_us) { (void)a; kb_map_ascii_english_us_(); return 0; }
ADAPTER(map_fr) { (void)a; kb_map_ascii_(GROUPS(k_french)); return 0; }
ADAPTER(map_de) { (void)a; kb_map_ascii_(GROUPS(k_german)); return 0; }
ADAPTER(map_it) { (void)a; kb_map_ascii_(GROUPS(k_italian)); return 0; }
ADAPTER(map_es) { (void)a; kb_map_ascii_(GROUPS(k_spanish)); return 0; }
ADAPTER(init) { (void)a; return (uint32_t)kb_init_(); }
ADAPTER(close) { (void)a; kb_close_(); return 0; }
ADAPTER(clear) { (void)a; kb_clear_(); return 0; }
ADAPTER(getch) { (void)a; return kb_getch_(); }
ADAPTER(is_disabled) { (void)a; return G(uint32_t, 0x45c3ac); }
ADAPTER(set_layout) { kb_set_layout_(a.eax); return 0; }
ADAPTER(get_layout) { (void)a; return layout(); }
ADAPTER(simulate_key) { kb_simulate_key_(a.eax); return 0; }
ADAPTER(lock_status) { (void)a; kb_init_lock_status_(); return 0; }
ADAPTER(peek) { return (uint32_t)kb_buffer_peek_((int32_t)a.eax, (uint32_t*)a.edx); }
ADAPTER(clear_stamps) { (void)a; clear_time_stamps_(); return 0; }
ADAPTER(key_event) { keyboard_event_((const uint8_t*)a.eax); return 0; }
ADAPTER(next) { (void)a; return (uint32_t)kb_next_ascii_(); }
ADAPTER(next_us) { (void)a; return (uint32_t)kb_next_ascii_english_us_(); }
ADAPTER(next_fr) { (void)a; return (uint32_t)kb_next_ascii_french_(); }
ADAPTER(next_de) { (void)a; return (uint32_t)kb_next_ascii_german_(); }
ADAPTER(next_it) { (void)a; return (uint32_t)kb_next_ascii_italian_(); }
ADAPTER(next_es) { (void)a; return (uint32_t)kb_next_ascii_spanish_(); }

}  // namespace

static int fp_peek(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, 4}; return 1; }

// (kb_simulate_key leaves the original's stack garbage in an event's byte 1: it and the key event are checked
// by the fuzz program and the session replays. kb_init, kb_clear and the lock status reach the platform layer.)
PORT_FN(gnw_kb_map_ascii_english_us, map_us_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_kb_map_ascii_french, map_fr_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_kb_map_ascii_german, map_de_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_kb_map_ascii_italian, map_it_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_kb_map_ascii_spanish, map_es_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_kb_init, init_in, 0, 0, PORT_NO_SHADOW, 0x51, 0x52, 0x8a, 0x25, 0xa8)
PORT_FN(gnw_kb_close, close_in, 0, 0, PORT_VOID, 0x52, 0x80, 0x3d, 0xa8, 0xc3)
PORT_FN(gnw_kb_clear, clear_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x51, 0x52, 0x80, 0x3d, 0xa8)
PORT_FN(gnw_kb_getch, getch_in, 0, 0, 0, 0x52, 0x8a, 0x15, 0xa8, 0xc3)
PORT_FN(gnw_kb_is_disabled, is_disabled_in, 0, 0, 0, 0xa1, 0xac, 0xc3, 0x45, 0x00)
PORT_FN(gnw_kb_set_layout, set_layout_in, 0, 0, PORT_VOID, 0x52, 0x8b, 0x15, 0xa4, 0x2c)
PORT_FN(gnw_kb_get_layout, get_layout_in, 0, 0, 0, 0xa1, 0xa4, 0x2c, 0x4a, 0x00)
PORT_FN(gnw_kb_simulate_key, simulate_key_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_kb_init_lock_status, lock_status_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x51, 0x52, 0x6a, 0x14, 0x2e)
PORT_FN(gnw_kb_buffer_peek, peek_in, 0, fp_peek, 0, 0x53, 0x51, 0x56, 0x57, 0x8b)
PORT_FN(gnw_clear_time_stamps, clear_stamps_in, 0, 0, PORT_VOID, 0x52, 0x31, 0xc0, 0x83, 0xc0)
PORT_FN(gnw_keyboard_event, key_event_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x89)
PORT_FN(gnw_kb_next_ascii, next_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x83)
PORT_FN(gnw_kb_next_ascii_english_us, next_us_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x83, 0xec)
PORT_FN(gnw_kb_next_ascii_french, next_fr_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_kb_next_ascii_german, next_de_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_kb_next_ascii_italian, next_it_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x83, 0xec)
PORT_FN(gnw_kb_next_ascii_spanish, next_es_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
