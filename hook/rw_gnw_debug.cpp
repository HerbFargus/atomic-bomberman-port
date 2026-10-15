// bmport -- stage 2.2d: GNW's debug output: where debug_print's text goes (nowhere, a log file, the screen
// through printf, a function of the caller's, or a monochrome text screen at 0xb0000 -- DOS's, which a
// Windows process doesn't have), and that screen's writer.
//
//   0x45bfd0 the current output function (0 none); 0x45bfc4 the log file; 0x45bfc8/0x45bfcc the mono
//   screen's column and row (80 x 25, two bytes a cell: the character, then 7).
#include "bmport.h"
#include "game_api.h"
#include "port.h"

namespace {

const uint32_t k_mono = 0x42c184, k_screen = 0x42c1e8, k_log = 0x42c1a8;
uint32_t& output() { return G(uint32_t, 0x45bfd0); }
uint32_t& log_file() { return G(uint32_t, 0x45bfc4); }
int32_t& col() { return G(int32_t, 0x45bfc8); }
int32_t& row() { return G(int32_t, 0x45bfcc); }
uint8_t* cell(int32_t r, int32_t c) { return (uint8_t*)(0xb0000 + r * 160 + c * 2); }

// A new output: the log file closed (when it changes)
void switch_to(uint32_t fn) {
    if (log_file()) {
        watcall(game::fclose_addr, log_file());
        log_file() = 0;
    }
    output() = fn;
}
void debug_register_mono_() {
    if (output() == k_mono) return;
    switch_to(k_mono);
    watcall(game::gnw_debug_clear_addr);
}
// The log: only for "wt" or "at" (opened, even if it doesn't open)
void debug_register_log_(uint32_t name, const char* mode) {
    if ((mode[0] != 'w' && mode[0] != 'a') || mode[1] != 't') return;
    if (log_file()) watcall(game::fclose_addr, log_file());
    log_file() = watcall(game::fopen_addr, name, (uint32_t)mode);
    output() = k_log;
}
void debug_register_func_(uint32_t fn) {
    if (fn != output()) switch_to(fn);
}
// printf-style into 256 bytes, to the output (-1 with none)
uint32_t debug_print_(const uint32_t* stack) {
    if (!output()) return 0xffffffff;
    char buf[0x100];
    uint32_t ap = (uint32_t)(stack + 1);
    watcall(game::vsprintf_addr, (uint32_t)buf, stack[0], (uint32_t)&ap);
    return watcall(output(), (uint32_t)buf);
}
// The text screen blanked (the mono one at 0xb0000, or the colour one at 0xb8000 for the screen output)
void debug_clear_() {
    uint8_t* p = output() == k_mono ? (uint8_t*)0xb0000 : output() == k_screen ? (uint8_t*)0xb8000 : 0;
    if (!p) return;
    for (int r = 0; r < 25; r++)
        for (int c = 0; c < 80; c++) {
            *p++ = 0x20;
            *p++ = 7;
        }
    col() = 0;
    row() = 0;
}
// The mono screen up a row, the last blanked
void debug_scroll_() {
    uint8_t* p = (uint8_t*)0xb0000;
    for (int k = 0; k < 24 * 160; k++, p++) *p = p[160];
    for (int c = 0; c < 80; c++) {
        *p++ = 0x20;
        *p++ = 7;
    }
}
void newline() {
    col() = 0;
    if (++row() > 0x18) {
        row() = 0x18;
        watcall(game::gnw_debug_scroll_addr);
    }
}
// One character on the mono screen: bell (printf'd), backspace, tab (to a multiple of 4, plus 1), line
// feed, carriage return, else written
void debug_putc_(uint32_t c) {
    switch (c) {
    case 7: {
        const uint32_t st[1] = {0x45a9f8};
        cdecl_call(game::printf_addr, 1, st);
        return;
    }
    case 8:
        if (col() > 0) {
            col()--;
            uint8_t* p = cell(row(), col());
            p[0] = 0x20;
            p[1] = 7;
        }
        return;
    case 9:
        do watcall(game::gnw_debug_putc_addr, 0x20);
        while ((col() - 1) % 4 != 0);
        return;
    case 10:
        newline();
        return;
    case 13:
        col() = 0;
        return;
    default: {
        uint8_t* p = cell(row(), col());
        p[0] = (uint8_t)c;
        p[1] = 7;
        if (++col() > 0x4f) newline();
    }
    }
}
// The outputs themselves: each writes only while it's the current one
uint32_t debug_mono_(const uint8_t* s) {
    if (output() == k_mono)
        while (*s) watcall(game::gnw_debug_putc_addr, *s++);
    return 0;
}
uint32_t debug_screen_(uint32_t s) {
    if (output() == k_screen) {
        const uint32_t st[1] = {s};
        cdecl_call(game::printf_addr, 1, st);
    }
    return 0;
}
uint32_t debug_log_(uint32_t s) {
    if (output() != k_log) return 0;
    if (!log_file()) return 0xffffffff;
    const uint32_t st[2] = {log_file(), s};
    if ((int32_t)cdecl_call(game::fprintf_addr, 2, st) < 0) return 0xffffffff;
    if (watcall(game::fflush_addr, log_file()) == 0xffffffff) return 0xffffffff;
    return 0;
}
void debug_exit_() {
    if (log_file()) watcall(game::fclose_addr, log_file());
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(init) { (void)a; return watcall(game::atexit_addr, 0x42c368); }
ADAPTER(register_mono) { (void)a; debug_register_mono_(); return 0; }
ADAPTER(register_log) { debug_register_log_(a.eax, (const char*)a.edx); return 0; }
ADAPTER(register_func) { debug_register_func_(a.eax); return 0; }
ADAPTER(print) { return debug_print_(a.stack); }
ADAPTER(clear) { (void)a; debug_clear_(); return 0; }
ADAPTER(scroll) { (void)a; debug_scroll_(); return 0; }
ADAPTER(putc) { debug_putc_(a.eax); return 0; }
ADAPTER(mono) { return debug_mono_((const uint8_t*)a.eax); }
ADAPTER(screen) { return debug_screen_(a.eax); }
ADAPTER(log) { return debug_log_(a.eax); }
ADAPTER(exit) { (void)a; debug_exit_(); return 0; }

}  // namespace

// (files and the text screen: outside effects, not shadowed)
PORT_FN(gnw_debug_init, init_in, 0, 0, PORT_NO_SHADOW, 0xb8, 0x68, 0xc3, 0x42, 0x00)
PORT_FN(gnw_debug_register_mono, register_mono_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x81, 0x3d, 0xd0)
PORT_FN(gnw_debug_register_log, register_log_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x56, 0x89, 0xc3)
PORT_FN(gnw_debug_register_func, register_func_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x51, 0x52, 0x56, 0x89, 0xc2)
PORT_FN(gnw_debug_print, print_in, 0, 0, PORT_NO_SHADOW | PORT_CDECL, 0x53, 0x52, 0x81, 0xec, 0x04)
PORT_FN(gnw_debug_clear, clear_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x8b, 0x15)
PORT_FN(gnw_debug_scroll, scroll_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0xb8, 0x00)
PORT_FN(gnw_debug_putc, putc_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_debug_mono, mono_in, 0, 0, PORT_NO_SHADOW, 0x52, 0x89, 0xc2, 0x81, 0x3d)
PORT_FN(gnw_debug_screen, screen_in, 0, 0, PORT_NO_SHADOW, 0x81, 0x3d, 0xd0, 0xbf, 0x45)
PORT_FN(gnw_debug_log, log_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x81, 0x3d, 0xd0, 0xbf)
PORT_FN(gnw_debug_exit, exit_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x52, 0x8b, 0x15, 0xc4, 0xbf)
