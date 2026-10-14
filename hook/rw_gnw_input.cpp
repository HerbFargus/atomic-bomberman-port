// bmport -- stage 2.2c: GNW's input: get_input (each loop's pass: messages, the tickers, then the next key or
// click), the 40-entry input queue, the tickers (background functions run each pass), the pause key and its
// window, the screen-dump key and its BMP writer, and the millisecond clock.
//
//   0x4a35b0 the queue: 40 {key, x, y}; 0x4a37c0 where the next goes in, 0x4a37b8 the next out (-1 empty);
//   0x4a37a0/0x4a37a4 where the mouse was for the last key out. 0x4a37a8 the tickers {flags (1 removed),
//   function, next}; 0x4a37ac paused, 0x4a37c4 tickers off, 0x4a37c8 when they last ran. 0x4a37b4 the pause
//   key and 0x4a37bc its window's maker; 0x4a37b0 the dump key, 0x4a3798 the dump writer, 0x4a379c the
//   screen copied while dumping. The clock is timeGetTime (the import at 0x4a71dc).
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

void __cdecl frame_pace();                    // bmport.cpp: hands the frame to the display, waits for the next

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
struct Entry { int32_t key, x, y; };
struct Ticker { uint8_t flags, pad[3]; uint32_t fn; Ticker* next; };
Entry* queue() { return (Entry*)0x4a35b0; }
int32_t& q_in() { return G(int32_t, 0x4a37c0); }
int32_t& q_out() { return G(int32_t, 0x4a37b8); }
Ticker*& tickers() { return G(Ticker*, 0x4a37a8); }
const int32_t* screen() { return (const int32_t*)0x4a3be0; }
uint32_t time_now() { return ((uint32_t(__stdcall*)())G(uint32_t, 0x4a71dc))(); }

// The clock, and the time since a reading (0x7fffffff when the reading is ahead: the clock wrapped)
uint32_t get_time_() { return time_now(); }
uint32_t ticks_since_(uint32_t then) {
    const uint32_t now = time_now();
    return then > now ? 0x7fffffff : now - then;
}

// The queue: in at q_in with where the mouse is (full when it reaches q_out); out from q_out, which becomes
// -1 when it catches up (and q_in goes back to 0). The pause and dump keys don't go in: they act.
uint32_t add_input_buffer_(int32_t key) {
    if (key == -1) return (uint32_t)key;
    if (key == G(int32_t, 0x4a37b4)) return watcall(game::gnw_do_pause_addr);
    if (key == G(int32_t, 0x4a37b0)) return watcall(game::gnw_dump_screen_addr);
    if (q_in() == q_out()) return (uint32_t)q_in();
    Entry& e = queue()[q_in()];
    e.key = key;
    watcall(game::gnw_mouse_get_position_addr, u(&e.x), u(&e.y));
    if (++q_in() == 40) {
        q_in() = 0;
        return 0;
    }
    if (q_out() == -1) q_out() = 0;
    return 0;
}
int32_t get_input_buffer_() {
    int32_t out = q_out();
    if (out == -1) return -1;
    const Entry& e = queue()[out];
    const int32_t key = e.key;
    G(int32_t, 0x4a37a0) = e.x;
    G(int32_t, 0x4a37a4) = e.y;
    if (++out == 40) out = 0;
    if (out == q_in()) {
        out = -1;
        q_in() = 0;
    }
    q_out() = out;
    return key;
}
void flush_input_buffer_() {
    q_in() = 0;
    q_out() = -1;
}

// The tickers: unless paused or off, each runs (one marked removed is unlinked and freed instead)
void process_bk_() {
    if (G(int32_t, 0x4a37ac) || G(int32_t, 0x4a37c4)) return;
    G(uint32_t, 0x4a37c8) = time_now();
    Ticker** link = &tickers();
    for (Ticker* t = *link; t;) {
        Ticker* const next = t->next;
        if (t->flags & 1) {
            *link = next;
            watcall(game::gnw_internal_free_addr, u(t));
        } else {
            watcall(t->fn);
            link = &t->next;
        }
        t = next;
    }
}
// Add one (one marked removed is brought back; one there already stays as it is), or mark one removed
void add_ticker_(uint32_t fn) {
    for (Ticker* t = tickers(); t; t = t->next)
        if (t->fn == fn) {
            if (t->flags & 1) t->flags &= 0xfe;
            return;
        }
    Ticker* t = (Ticker*)watcall(game::gnw_mem_malloc_addr, 0xc);
    if (!t) return;
    *(uint32_t*)t = 0;
    t->fn = fn;
    t->next = tickers();
    tickers() = t;
}
void remove_ticker_(uint32_t fn) {
    for (Ticker* t = tickers(); t; t = t->next)
        if (t->fn == fn) {
            t->flags |= 1;
            return;
        }
}

// The tickers' pass, then a key from the window buttons or the keyboard into the queue
uint32_t run_tickers_() {
    watcall(game::gnw_process_bk_addr);
    if (watcall(game::gnw_vcr_update_addr) != 3) watcall(game::gnw_mouse_info_addr);
    uint32_t key = watcall(game::gnw_win_check_all_buttons_addr);
    if (key == 0xffffffff) {
        key = watcall(game::gnw_kb_getch_addr);
        if (key == 0xffffffff) return key;
    }
    return watcall(game::gnw_add_input_buffer_addr, key);
}
// Each loop's pass: the frame to the display (the port's pacing), Windows' messages (waiting while the game
// isn't in front), the tickers, then the next key -- or -2 for a click with nothing queued
int32_t get_input_() {
    frame_pace();
    watcall(game::gnw_process_messages_addr);
    if (!G(int32_t, 0x45c4e0)) watcall(game::gnw_wait_while_inactive_addr);
    watcall(game::gnw_run_tickers_addr);
    const uint32_t key = watcall(game::gnw_get_input_buffer_addr);
    if (key == 0xffffffff && (watcall(game::gnw_mouse_get_buttons_addr) & 0x33)) {
        watcall(game::gnw_mouse_get_position_addr, 0x4a37a0, 0x4a37a4);
        return -2;
    }
    return (int32_t)watcall(game::gnw_check_menu_bars_addr, key);
}

// The pause: its window up until Escape (get_input runs everything else meanwhile)
uint32_t do_pause_(uint32_t eax) {
    if (G(int32_t, 0x4a37ac)) return eax;
    G(int32_t, 0x4a37ac) = 1;
    const uint32_t win = watcall(G(uint32_t, 0x4a37bc));
    while (watcall(game::gnw_get_input_addr) != 0x1b) {}
    G(int32_t, 0x4a37ac) = 0;
    return watcall(game::gnw_window_destroy_addr, win);
}
// GNW's pause window: "Paused" and a Done button (Escape), in the middle of the screen
int32_t default_pause_window_() {
    const uint32_t paused = 0x45ab24, done = 0x45ab2c;
    const int32_t w = (int32_t)watcall(G(uint32_t, 0x45c380), paused) + 0x20;
    const int32_t h = (int32_t)watcall(G(uint32_t, 0x45c37c)) * 3 + 0x10;
    const int32_t y = (screen()[3] - screen()[1] + 1 - h) / 2;
    const int32_t x = (screen()[2] - screen()[0] + 1 - w) / 2;
    const uint32_t st[2] = {0x100, 0x14};
    const uint32_t win = watcall_stack(game::gnw_window_create_addr, 2, st, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
    if (win == 0xffffffff) return -1;
    watcall(game::gnw_window_draw_border_addr, win);
    const uint32_t buf = watcall(game::gnw_window_get_buffer_addr, win, (uint32_t)(w * 8)) + (uint32_t)(w * 8 + 0x10);
    const uint32_t ink[1] = {G(uint8_t, 0x49cf90)};
    watcall_stack(G(uint32_t, 0x45c378), 1, ink, buf, paused, (uint32_t)w, (uint32_t)w);
    const int32_t by = h - 8 - (int32_t)watcall(G(uint32_t, 0x45c37c)) - 6;
    const int32_t bx = (w - (int32_t)watcall(G(uint32_t, 0x45c380), done, (uint32_t)w) - 0x10) / 2;
    const uint32_t bst[5] = {0xffffffff, 0xffffffff, 0x1b, done, 0};
    watcall_stack(game::gnw_button_create_text_addr, 5, bst, win, (uint32_t)bx, (uint32_t)by, 0xffffffff);
    watcall(game::gnw_window_refresh_addr, win);
    return (int32_t)win;
}
uint32_t register_pause_(uint32_t key, uint32_t maker) {
    G(uint32_t, 0x4a37b4) = key;
    G(uint32_t, 0x4a37bc) = maker ? maker : 0x43a7c0;
    return key;
}

// The dump: the windows drawn into a copy of the screen (the screen blits pointed at buf_blit_to_dump, the
// cursor left out), then the writer called with it and the palette
void dump_screen_() {
    const int32_t w = screen()[2] - screen()[0] + 1, h = screen()[3] - screen()[1] + 1;
    G(uint32_t, 0x4a379c) = watcall(game::gnw_mem_malloc_addr, (uint32_t)(w * h));
    if (!G(uint32_t, 0x4a379c)) return;
    const uint32_t to_dump = 0x43a978;
    const uint32_t win_blit = G(uint32_t, 0x4a3c08), plain = G(uint32_t, 0x49d7fc);
    G(uint32_t, 0x4a3c08) = to_dump;
    G(uint32_t, 0x49d7fc) = to_dump;
    const uint32_t keyed = G(uint32_t, 0x49d7f8);
    G(uint32_t, 0x49d7f8) = 0;
    watcall(game::gnw_window_refresh_all_addr, 0x4a3be0);
    G(uint32_t, 0x49d7f8) = keyed;
    G(uint32_t, 0x49d7fc) = plain;
    G(uint32_t, 0x4a3c08) = win_blit;
    const uint32_t pal = watcall(game::gnw_get_system_palette_addr);
    watcall(G(uint32_t, 0x4a3798), (uint32_t)w, (uint32_t)h, G(uint32_t, 0x4a379c), pal);
    watcall(game::gnw_internal_free_addr, G(uint32_t, 0x4a379c));
}
// A screen blit's arguments (buf, pitch, h, sx, sy, w, h, x, y): that rectangle into the copy
uint32_t buf_blit_to_dump_(const uint32_t* a) {
    const int32_t W = screen()[2] - screen()[0] + 1;
    const uint32_t src = a[0] + a[3] + a[4] * a[1];
    const uint32_t dst = G(uint32_t, 0x4a379c) + a[7] + a[8] * (uint32_t)W;
    const uint32_t st[6] = {src, a[5], a[6], a[1], dst, (uint32_t)W};
    return cdecl_call(game::gnw_buf_to_buf_addr, 6, st);
}
// GNW's writer: the first scr%05d.bmp that isn't there, as an 8-bit BMP (rows bottom up, the 6-bit palette
// made 8-bit)
int32_t default_screendump_(int32_t w, int32_t h, const uint8_t* buf, const uint8_t* pal) {
    char name[0x10];
    int32_t n = 0;
    for (;;) {
        const uint32_t st[3] = {u(name), 0x45ab34, (uint32_t)n};      // "scr%.5d.bmp"
        cdecl_call(game::sprintf_addr, 3, st);
        const uint32_t f = watcall(game::fopen_addr, u(name), 0x45ab40);   // "rb"
        if (!f) break;
        n++;
        watcall(game::fclose_addr, f);
        if (n >= 100000) break;
    }
    if (n == 100000) return -1;
    const uint32_t f = watcall(game::fopen_addr, u(name), 0x45ab44);      // "wb"
    if (!f) return -1;
    auto put = [&](uint32_t v, uint32_t size) { watcall(game::fwrite_addr, u(&v), size, 1, f); };
    put(0x4d42, 2);                                     // "BM"
    put((uint32_t)(w * h) + 0x436, 4);
    put(0, 2);
    put(0, 2);
    put(0x436, 4);
    put(0x28, 4);
    put((uint32_t)w, 4);
    put((uint32_t)h, 4);
    put(1, 2);
    put(8, 2);
    for (int k = 0; k < 6; k++) put(0, 4);
    for (int k = 0; k < 256; k++, pal += 3) {
        uint8_t q[4] = {(uint8_t)(pal[2] << 2), (uint8_t)(pal[1] << 2), (uint8_t)(pal[0] << 2), 0};
        for (int c = 0; c < 4; c++) watcall(game::fwrite_addr, u(&q[c]), 1, 1, f);
    }
    for (int32_t y = h - 1; y >= 0; y--) watcall(game::fwrite_addr, u(buf + y * w), 1, (uint32_t)w, f);
    watcall(game::fflush_addr, f);
    watcall(game::fclose_addr, f);
    return 0;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(get_time) { (void)a; return get_time_(); }
ADAPTER(ticks_since) { return ticks_since_(a.eax); }
ADAPTER(add_input_buffer) { return add_input_buffer_((int32_t)a.eax); }
ADAPTER(get_input_buffer) { (void)a; return (uint32_t)get_input_buffer_(); }
ADAPTER(flush_input_buffer) { (void)a; flush_input_buffer_(); return 0; }
ADAPTER(process_bk) { (void)a; process_bk_(); return 0; }
ADAPTER(add_ticker) { add_ticker_(a.eax); return 0; }
ADAPTER(remove_ticker) { remove_ticker_(a.eax); return 0; }
ADAPTER(run_tickers) { (void)a; return run_tickers_(); }
ADAPTER(get_input) { (void)a; return (uint32_t)get_input_(); }
ADAPTER(do_pause) { return do_pause_(a.eax); }
ADAPTER(default_pause_window) { (void)a; return (uint32_t)default_pause_window_(); }
ADAPTER(register_pause) { return register_pause_(a.eax, a.edx); }
ADAPTER(dump_screen) { (void)a; dump_screen_(); return 0; }
ADAPTER(buf_blit_to_dump) { return buf_blit_to_dump_(a.stack); }
ADAPTER(default_screendump) {
    return (uint32_t)default_screendump_((int32_t)a.eax, (int32_t)a.edx, (const uint8_t*)a.ebx, (const uint8_t*)a.ecx);
}

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_dump(const WatcomArgs&, PortRegion* r, int) {          // the screen copy
    const int32_t* s = (const int32_t*)0x4a3be0;
    if (!G(uint32_t, 0x4a379c)) return 0;
    r[0] = {(void*)G(uint32_t, 0x4a379c), (uint32_t)((s[2] - s[0] + 1) * (s[3] - s[1] + 1))};
    return 1;
}

// (the clock, the tickers, the pause loop, the files and the windows: outside effects, not shadowed)
PORT_FN(gnw_get_time, get_time_in, 0, 0, PORT_NO_SHADOW, 0x51, 0x52, 0x2e, 0xff, 0x15)
PORT_FN(gnw_ticks_since, ticks_since_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x89, 0xc3)
PORT_FN(gnw_add_input_buffer, add_input_buffer_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x52, 0x57, 0x89, 0xc2)
PORT_FN(gnw_get_input_buffer, get_input_buffer_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x8b)
PORT_FN(gnw_flush_input_buffer, flush_input_buffer_in, 0, 0, PORT_VOID, 0x53, 0x52, 0x31, 0xd2, 0xbb)
PORT_FN(gnw_process_bk, process_bk_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x83, 0x3d)
PORT_FN(gnw_add_ticker, add_ticker_in, 0, fp_heap, PORT_VOID, 0x52, 0x89, 0xc2, 0xa1, 0xa8)
PORT_FN(gnw_remove_ticker, remove_ticker_in, 0, 0, PORT_VOID, 0x52, 0x89, 0xc2, 0xa1, 0xa8)
PORT_FN(gnw_run_tickers, run_tickers_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0xe8, 0x33, 0x01, 0x00, 0x00)
PORT_FN(gnw_get_input, get_input_in, 0, 0, PORT_NO_SHADOW, 0x52, 0xe8, 0xde, 0x10, 0x00)
PORT_FN(gnw_do_pause, do_pause_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x51, 0x52, 0x83, 0x3d, 0xac)
PORT_FN(gnw_default_pause_window, default_pause_window_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_register_pause, register_pause_in, 0, 0, 0, 0xa3, 0xb4, 0x37, 0x4a, 0x00)
PORT_FN(gnw_dump_screen, dump_screen_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_buf_blit_to_dump, buf_blit_to_dump_in, 0, fp_dump, PORT_CDECL | PORT_VOID, 0x53, 0x56, 0x57, 0x55, 0xa1)
PORT_FN(gnw_default_screendump, default_screendump_in, 0, 0, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x83, 0xec)
