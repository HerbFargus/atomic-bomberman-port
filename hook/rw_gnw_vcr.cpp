// bmport -- stage 2.2c: GNW's VCR, the reachable half: what stops a recording or a playback, the pass that
// records the clock or plays the next entries back, and the entries to and from the file. (Starting either --
// vcr_record, vcr_play -- isn't reachable: the game never does, so the state stays 2, off.)
//
//   0x45c530 the state (0 recording, 1 playing, 2 off); 0x45c528 the entries (0x1000 of 0x18 bytes: type,
//   time, frame, then the event -- 1 start {x, y, layout}, 2 a key, 3 the mouse {dx, dy, buttons}), 0x45c52c
//   the next, 0x45c550 how many were loaded; 0x45c54c the file (a db stream). 0x45c534/0x45c538 the time and
//   frame now, 0x45c544 when it began; 0x4a40a0 the last entry played. 0x45c540 why it stopped, 0x45c554
//   the function told, 0x45c55c the keyboard layout to go back to, 0x45c53c/0x45c558 what stops a playback.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
struct Entry { uint32_t type, time, frame, a, b, c; };
uint32_t& state() { return G(uint32_t, 0x45c530); }
Entry*& entries() { return G(Entry*, 0x45c528); }
int32_t& next() { return G(int32_t, 0x45c52c); }
uint32_t& file() { return G(uint32_t, 0x45c54c); }
uint32_t& frame() { return G(uint32_t, 0x45c538); }
uint32_t& began() { return G(uint32_t, 0x45c544); }
uint32_t since(uint32_t t) { return watcall(game::gnw_ticks_since_addr, t); }

// The entries kept, rewound to the first (0 when there are none)
uint32_t vcr_clear_() {
    if (!entries()) return 0;
    next() = 0;
    return 1;
}
// An entry to the file: type, time, frame, then its event (1 and 3 three longs, 2 the key as a short; a
// type 0 or over 3 fails after the first three)
uint32_t vcr_write_entry_(const Entry* e, uint32_t f) {
    if (watcall(game::gnw_db_fwrite_long_addr, f, e->type) == 0xffffffff) return 0;
    if (watcall(game::gnw_db_fwrite_long_addr, f, e->time) == 0xffffffff) return 0;
    if (watcall(game::gnw_db_fwrite_long_addr, f, e->frame) == 0xffffffff) return 0;
    switch (e->type) {
    case 1:
    case 3:
        if (watcall(game::gnw_db_fwrite_long_addr, f, e->a) == 0xffffffff) return 0;
        if (watcall(game::gnw_db_fwrite_long_addr, f, e->b) == 0xffffffff) return 0;
        if (watcall(game::gnw_db_fwrite_long_addr, f, e->c) == 0xffffffff) return 0;
        return 1;
    case 2:
        return watcall(game::gnw_db_fwrite_short_addr, f, (uint16_t)e->a) == 0xffffffff ? 0 : 1;
    default:
        return 0;
    }
}
uint32_t vcr_read_entry_(Entry* e, uint32_t f) {
    if (watcall(game::gnw_db_fread_int_addr, f, u(&e->type)) == 0xffffffff) return 0;
    if (watcall(game::gnw_db_fread_int_addr, f, u(&e->time)) == 0xffffffff) return 0;
    if (watcall(game::gnw_db_fread_int_addr, f, u(&e->frame)) == 0xffffffff) return 0;
    switch (e->type) {
    case 1:
    case 3:
        if (watcall(game::gnw_db_fread_int_addr, f, u(&e->a)) == 0xffffffff) return 0;
        if (watcall(game::gnw_db_fread_int_addr, f, u(&e->b)) == 0xffffffff) return 0;
        if (watcall(game::gnw_db_fread_int_addr, f, u(&e->c)) == 0xffffffff) return 0;
        return 1;
    case 2:
        return watcall(game::gnw_db_fread_short_addr, f, u(&e->a)) == 0xffffffff ? 0 : 1;
    default:
        return 0;
    }
}
// The entries so far out to the file, and the buffer rewound (only if every one went)
uint32_t vcr_dump_() {
    if (!entries() || !file()) return 0;
    int32_t k = 0;
    for (; k < next(); k++)
        if (!watcall(game::gnw_vcr_write_entry_addr, u(&entries()[k]), file())) break;
    if (k != next()) return 0;
    return vcr_clear_();
}
// The next entries in from the file: up to 0x1000, until one doesn't read (0 when none did)
uint32_t vcr_load_() {
    int32_t count = G(int32_t, 0x45c550);
    uint32_t ok = 0;
    if (file() && vcr_clear_() == 1) {
        count = 0;
        for (;;) {
            G(int32_t, 0x45c550) = count;
            const uint32_t r = watcall(game::gnw_vcr_read_entry_addr, u(&entries()[count]), file());
            count = G(int32_t, 0x45c550);
            if (!r) break;
            if (++count >= 0x1000) break;
        }
        ok = count ? 1 : 0;
    }
    G(int32_t, 0x45c550) = count;
    return ok;
}
// Off: a recording's rest to the file, the file closed and the buffer freed; a playback also puts the
// keyboard layout back and says why it stopped. The keyboard cleared either way.
uint32_t vcr_stop_() {
    const uint32_t was = state();
    state() = 2;
    if (was == 0 || was == 1) {
        if (was == 0) watcall(game::gnw_vcr_dump_addr);
        watcall(game::gnw_db_fclose_addr, file());
        file() = 0;
        if (entries()) {
            watcall(game::gnw_vcr_clear_addr);
            watcall(game::gnw_internal_free_addr, u(entries()));
            entries() = 0;
        }
        if (was == 1) {
            watcall(game::gnw_kb_set_layout_addr, G(uint32_t, 0x45c55c));
            if (G(uint32_t, 0x45c554)) watcall(G(uint32_t, 0x45c554), G(uint32_t, 0x45c540));
        }
    }
    watcall(game::gnw_kb_clear_addr);
    return 1;
}
// Each pass: a recording counts the frame and the time (and empties a full buffer to the file); a playback
// waits for the next entry's moment (in between frames: the time spread over the frames) and plays every
// entry that's due, keeping its clock within 5 ms of the recording's. 3 when it moved the mouse.
uint32_t vcr_update_() {
    uint32_t moved = 0;
    if (state() == 0) {
        frame()++;
        G(uint32_t, 0x45c534) = since(began());
        if (next() == 0xfff) watcall(game::gnw_vcr_dump_addr);
        return 0;
    }
    if (state() != 1) return 0;
    if (next() >= G(int32_t, 0x45c550) && !watcall(game::gnw_vcr_load_addr)) {
        watcall(game::gnw_vcr_stop_addr);
        return 0;
    }
    const Entry* e = &entries()[next()];
    const uint32_t last_time = G(uint32_t, 0x4a40a4), last_frame = G(uint32_t, 0x4a40a8);
    if (last_frame < e->frame && e->time > last_time) {
        const uint32_t due = last_time + (e->time - last_time) * (frame() - last_frame) / (e->frame - last_frame);
        while (since(began()) < due) {}
    }
    frame()++;
    for (;;) {
        e = &entries()[next()];
        if (frame() < e->frame) return moved;
        const uint32_t t = since(began());
        e = &entries()[next()];
        G(uint32_t, 0x45c534) = t;
        if (t > e->time + 5 || t < e->time - 5) began() += G(uint32_t, 0x45c534) - entries()[next()].time;
        e = &entries()[next()];
        switch (e->type) {
        case 1:                                     // the start: the layout, the mouse where it was
            state() = 2;
            G(uint32_t, 0x45c55c) = watcall(game::gnw_kb_get_layout_addr);
            watcall(game::gnw_kb_set_layout_addr, entries()[next()].c);
            while (watcall(game::gnw_mouse_get_buttons_addr)) watcall(game::gnw_mouse_info_addr);
            state() = 1;
            watcall(game::gnw_mouse_hide_addr);
            watcall(game::gnw_mouse_set_position_addr, entries()[next()].a, entries()[next()].b);
            watcall(game::gnw_mouse_show_addr);
            watcall(game::gnw_kb_clear_addr);
            G(uint32_t, 0x45c53c) = G(uint32_t, 0x45c558);
            began() = watcall(game::gnw_get_time_addr);
            frame() = 0;
            break;
        case 2:
            watcall(game::gnw_kb_simulate_key_addr, (uint16_t)e->a);
            break;
        case 3:
            moved = 3;
            watcall(game::gnw_mouse_simulate_input_addr, e->a, e->b, e->c);
            break;
        default:
            break;
        }
        const int32_t k = next();
        memcpy((void*)0x4a40a0, &entries()[k], sizeof(Entry));
        next() = k + 1;
    }
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(stop) { (void)a; return vcr_stop_(); }
ADAPTER(update) { (void)a; return vcr_update_(); }
ADAPTER(clear) { (void)a; return vcr_clear_(); }
ADAPTER(dump) { (void)a; return vcr_dump_(); }
ADAPTER(load) { (void)a; return vcr_load_(); }
ADAPTER(write_entry) { return vcr_write_entry_((const Entry*)a.eax, a.edx); }
ADAPTER(read_entry) { return vcr_read_entry_((Entry*)a.eax, a.edx); }

}  // namespace

static int fp_entry(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, sizeof(Entry)}; return 1; }

// (the clock, the files and the keyboard and mouse they drive: not shadowed; the fuzz program checks them)
PORT_FN(gnw_vcr_stop, stop_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x55, 0xba)
PORT_FN(gnw_vcr_update, update_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_vcr_clear, clear_in, 0, 0, 0, 0x53, 0x83, 0x3d, 0x28, 0xc5)
PORT_FN(gnw_vcr_dump, dump_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x83)
PORT_FN(gnw_vcr_load, load_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x8b)
PORT_FN(gnw_vcr_write_entry, write_entry_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x89, 0xc1)
PORT_FN(gnw_vcr_read_entry, read_entry_in, 0, fp_entry, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x89, 0xc1)
