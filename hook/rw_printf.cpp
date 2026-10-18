// bmport -- stage 2.1b/2.1d: the runtime's printf engine, __prtf, ported structure for structure, and
// sprintf/vsprintf on it.
//
// __prtf(dest, format, &args, putc) walks the format; each conversion is parsed into a "specs" record,
// turned into text by formstring, and sent out character by character through putc(&specs, c), which
// keeps the count in specs+0x10 (a bounded one stops counting at its end). The record, as Watcom lays it
// out (the float formatter reads and writes it too):
//
//   +0x00 dest     +0x04 width (then the padding left)   +0x08 precision (then the characters to send)
//   +0x0c leading zeros   +0x10 count   +0x14 flags   +0x15 the conversion   +0x16 the pad character
//   +0x17 a prefix ("-", "+", " ", "0x"; NUL-terminated)
//
//   flags: 0x01 #  0x02 space  0x04 +  0x08 -  0x10 h  0x20 l or w  0x40 N or L  0x80 F (16:32 pointers)
//
// %e %f %g go to the float formatter hook (0x45c9d0) that the runtime's startup installs (_EFG_Format; a
// copy of the image that hasn't run its startup has the "Floating point support not loaded" stub there);
// %hf is Watcom's 16.16 fixed point. Number text comes from the runtime's own itoa/utoa/strupr, called
// through the game's addresses. formstring and the small helpers take and return segment registers
// (ES from EDX), so they live inside this rewrite rather than as switchable functions of their own.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

#pragma pack(push, 1)
struct Specs {
    uint32_t dest;
    int32_t width;
    int32_t prec;
    int32_t n0;
    uint32_t count;
    uint8_t flags;
    uint8_t conv;
    uint8_t pad;
    char prefix[5];
    uint32_t putc;
    char nul;                       // the empty string a null %s prints
    char spare[3];
};
#pragma pack(pop)
static_assert(sizeof(Specs) == 0x24, "the specs record");

enum : uint8_t { F_ALT = 1, F_SPACE = 2, F_PLUS = 4, F_LEFT = 8, F_SHORT = 0x10, F_LONG = 0x20, F_NEAR = 0x40, F_FAR = 0x80 };

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline void put(Specs& s, uint8_t c) { watcall(s.putc, u(&s), c); }

// far_strlen: the length, up to max (-1: no limit)
int32_t bounded_strlen(const char* p, int32_t max) {
    int32_t n = 0;
    while (*p++ && n != max) n++;
    return n;
}
// far_other_strlen: the same over 16-bit characters
int32_t bounded_wcslen(const uint16_t* p, int32_t max) {
    int32_t n = 0;
    while (*p++ && n != max) n++;
    return n;
}
// fmt4hex: value in hex, zero-filled on the left to `digits`
void fmt4hex(uint32_t value, char* out, int32_t digits) {
    watcall(game::itoa_addr, value, u(out), 16);
    int32_t len = (int32_t)strlen(out);
    char* from = out + len;
    char* to = out + digits - 1;
    int32_t k = digits - 1;
    while (from != out) { *to-- = *--from; k--; }
    for (char* z = out + k; k >= 0; k--) *z-- = '0';
    out[digits] = 0;
}
// FixedPoint_Format: %hf, a 16.16 fixed-point long. The fraction is made digit by digit by multiplying
// by ten; then, if the next bit says so, rounded up by carrying back through the digits.
void fixed_point(char* buf, int32_t value, Specs& s) {
    char* p = buf;
    uint32_t v = (uint32_t)value;
    if (value < 0) { v = 0u - v; *p++ = '-'; }
    if (s.prec == -1) s.prec = 4;
    watcall(game::itoa_addr, v >> 16, u(p), 10);
    char* start = p;
    while (*p) p++;
    if (s.prec) {
        *p = '.';
        char* d = p + 1;
        for (int32_t i = 0; i < s.prec; i++) {
            v &= 0xffff;
            v *= 10;
            *d++ = (char)('0' + (v >> 16));
        }
        *d = 0;
        p = d;
    }
    if (!(v & 0x8000)) return;
    for (;;) {                                     // round up: back through the digits
        if (p == start) {                           // every digit was a 9: a 1 in front
            *start = '1';
            char* q = start + 1;
            while (*q == '0') q++;
            if (*q == '.') {
                *q = '0';
                *++q = '.';
                q++;
                while (*q == '0') q++;
            }
            *q++ = '0';
            *q = 0;
            return;
        }
        p--;
        if (*p == '.') p--;
        if (*p != '9') { (*p)++; return; }
        *p = '0';
    }
}

// getprintspecs, with evalflags: the flags, width, precision and size letter after a '%'
const char* get_print_specs(const char* f, const uint32_t** ap, Specs& s) {
    s.prefix[0] = 0;
    s.pad = ' ';
    s.flags = 0;
    for (;; f++) {
        uint8_t c = (uint8_t)*f;
        if (c == '-') s.flags |= F_LEFT;
        else if (c == '#') s.flags |= F_ALT;
        else if (c == '+') s.flags = (uint8_t)((s.flags | F_PLUS) & ~F_SPACE);
        else if (c == ' ') { if (!(s.flags & F_PLUS)) s.flags |= F_SPACE; }
        else if (c == '0') s.pad = '0';
        else break;
    }
    s.width = 0;
    if ((uint8_t)*f >= '0' && (uint8_t)*f <= '9') {
        while ((uint8_t)*f >= '0' && (uint8_t)*f <= '9') s.width = s.width * 10 + ((uint8_t)*f++ - '0');
    } else if (*f == '*') {
        s.width = (int32_t)*(*ap)++;
        if (s.width < 0) { s.width = -s.width; s.flags |= F_LEFT; }
        f++;
    }
    s.prec = -1;
    if (*f == '.') {
        f++;
        s.prec = 0;
        if (*f == '*') {
            s.prec = (int32_t)*(*ap)++;
            if (s.prec < 0) s.prec = -1;
            f++;
        } else
            while ((uint8_t)*f >= '0' && (uint8_t)*f <= '9') s.prec = s.prec * 10 + ((uint8_t)*f++ - '0');
    }
    switch ((uint8_t)*f) {
    case 'N': case 'L': s.flags |= F_NEAR; f++; break;
    case 'l': case 'w': s.flags |= F_LONG; f++; break;
    case 'h': s.flags |= F_SHORT; f++; break;
    case 'F': s.flags |= F_FAR; f++; break;
    }
    return f;
}

// formstring: one conversion's text (in buf, or the argument itself for %s), the prefix, the zeros, the
// characters to send (s.prec) and the padding left (s.width)
const char* form_string(char* buf, const uint32_t** ap, Specs& s, const char* empty) {
    bool numeric = true;
    s.n0 = 0;
    char* str = buf;                                // (ecx: where the text starts)
    char* out = buf;                                // (edi: where a number is written)
    uint32_t value = 0;
    uint8_t c = s.conv;
    int32_t len = 0;
    if (c == 'u' || c == 'o' || c == 'x' || c == 'X') {
        if (s.flags & F_LONG) value = *(*ap)++;
        else if (s.flags & F_SHORT) value = (uint16_t)*(*ap)++;
        else value = *(*ap)++;
        s.flags &= ~(F_SPACE | F_PLUS);
    }
    if (c == 'u' || c == 'o' || c == 'x' || c == 'X' || c == 'd' || c == 'i')
        if (s.prec != -1) s.pad = ' ';
    switch (c) {
    case 'f': case 'F':
        if (s.flags & F_SHORT) {
            fixed_point(buf, (int32_t)*(*ap)++, s);
            len = bounded_strlen(str, -1);
            break;
        }
        // fall through
    case 'e': case 'E': case 'g': case 'G':
        str = (char*)watcall(G(uint32_t, 0x45c9d0), u(buf), u(ap), u(&s));
        len = bounded_strlen(str, -1);
        break;
    case 'o':
        if (s.flags & F_ALT) *out++ = '0';
        watcall(game::itoa_4510aa_addr, value, u(out), 8);
        goto zero_prec;
    case 'd': case 'i':
        if (s.flags & F_LONG) watcall(game::itoa_4510aa_addr, *(*ap)++, u(out), 10);
        else if (s.flags & F_SHORT) watcall(game::itoa_4510aa_addr, (uint32_t)(int32_t)(int16_t)*(*ap)++, u(out), 10);
        else watcall(game::itoa_addr, *(*ap)++, u(out), 10);
        goto zero_prec;
    case 'x': case 'X':
        if ((s.flags & F_ALT) && value) {
            s.prefix[0] = '0';
            s.prefix[1] = (char)c;
            s.prefix[2] = 0;
        }
        // fall through
    case 'u':
        watcall(game::utoa_451060_addr, value, u(out), c == 'u' ? 10 : 16);
        if (c == 'X') watcall(game::strupr_450d0e_addr, u(out));
    zero_prec:
        if (s.prec == 0 && *out == '0') *str = 0;   // "%.0d" of 0: nothing
        len = bounded_strlen(str, -1);
        break;
    case 'p': case 'P': {
        if (!s.width) s.width = s.flags & F_FAR ? 13 : 8;
        s.flags &= ~(F_SPACE | F_PLUS);
        uint32_t off = *(*ap)++;
        if (s.flags & F_FAR) {
            fmt4hex(*(*ap)++ & 0xffff, out, 4);
            out[4] = ':';
            fmt4hex(off, out + 5, 8);
        } else fmt4hex(off, out, 8);
        if (c == 'P') watcall(game::strupr_450d0e_addr, u(out));
        len = bounded_strlen(str, -1);
        break;
    }
    case 's': case 'S': {
        const char* p;
        if (s.flags & F_FAR) {
            uint32_t off = (*ap)[0];
            uint16_t seg = (uint16_t)(*ap)[1];
            *ap += 2;
            p = off || seg ? (const char*)off : empty;
        } else {
            p = (const char*)*(*ap)++;
            if (!p) p = empty;
        }
        s.flags &= ~(F_SPACE | F_PLUS);
        numeric = false;
        str = (char*)p;
        if (c == 'S') {                             // a counted string: the first character is the length
            if (s.flags & F_LONG) { len = *(const uint16_t*)str; str += 2; }
            else len = (uint8_t)*str++;
        } else if (s.flags & F_LONG) len = bounded_wcslen((const uint16_t*)str, s.prec);
        else len = bounded_strlen(str, s.prec);
        break;
    }
    case 'c':
        buf[0] = (char)*(*ap)++;
        buf[1] = 0;
        s.prec = 1;
        s.flags &= ~(F_SPACE | F_PLUS);
        numeric = false;
        len = 1;
        break;
    default:                                        // an unknown conversion: itself, and no width
        s.width = 0;
        buf[0] = (char)c;
        buf[1] = 0;
        s.prec = 1;
        s.flags &= ~(F_SPACE | F_PLUS);
        numeric = false;
        len = 1;
        break;
    }
    if (numeric) {
        bool sign = true;
        if (*str == '-') { str++; s.prefix[0] = '-'; len--; }
        else if (s.flags & F_SPACE) s.prefix[0] = ' ';
        else if (s.flags & F_PLUS) s.prefix[0] = '+';
        else sign = false;
        if (sign) s.prefix[1] = 0;
        if (len > s.prec) s.prec = len;
        else s.n0 = s.prec - len;
    }
    if (s.pad == '*') {                             // the float formatter's overflow mark: no sign
        s.prefix[0] = 0;
        s.flags &= ~(F_SPACE | F_PLUS);
    }
    if ((s.prec == -1 || len < s.prec) && s.conv != 'c') s.prec = len;
    s.width -= bounded_strlen(s.prefix, -1) + s.prec + s.n0;
    return str;
}

}  // namespace

// __prtf: the format to putc, through the specs record; the count (as putc kept it)
uint32_t prtf_port(uint32_t dest, const char* fmt, const uint32_t** ap, uint32_t putc) {
    Specs s;
    memset(&s, 0, sizeof s);
    char buf[0x100];
    s.dest = dest;
    s.putc = putc;
    for (;;) {
        uint8_t c = (uint8_t)*fmt;
        if (!c) break;
        fmt++;
        if (c != '%') { put(s, c); continue; }
        fmt = get_print_specs(fmt, ap, s);
        s.conv = (uint8_t)*fmt++;
        if (!s.conv) break;
        if (s.conv == 'n') {                        // the count so far, as wide as asked
            uint32_t* p;
            if (s.flags & F_FAR) { p = (uint32_t*)(*ap)[0]; *ap += 2; }
            else p = (uint32_t*)*(*ap)++;
            if (s.flags & F_LONG) *p = s.count;
            else if (s.flags & F_SHORT) *(uint16_t*)p = (uint16_t)s.count;
            else *p = s.count;
            continue;
        }
        const char* str = form_string(buf, ap, s, &s.nul);
        if (!(s.flags & F_LEFT) && s.pad == ' ')
            while (--s.width >= 0) put(s, ' ');
        for (const char* p = s.prefix; *p; p++) put(s, (uint8_t)*p);
        while (s.n0-- != 0) put(s, '0');
        if (!(s.flags & F_LEFT) && s.pad != ' ')
            while (--s.width >= 0) put(s, s.pad);
        if ((s.conv == 's' || s.conv == 'S') && (s.flags & F_LONG))
            while (s.prec-- != 0) { put(s, (uint8_t)*str); str += 2; }
        else
            while (s.prec-- != 0) put(s, (uint8_t)*str++);
        if ((s.flags & F_LEFT) && s.width > 0)
            while (s.width-- != 0) put(s, ' ');
    }
    return s.count;
}

// sprintf (0x4518d0, __cdecl): buffer, format, arguments...; vsprintf (0x45292e): buffer in EAX, format in
// EDX, the caller's va_list (a pointer to the argument pointer, left advanced) in EBX
static uint32_t __cdecl sprintf_in(const WatcomArgs& a) {
    const uint32_t* ap = a.stack + 2;
    uint32_t n = prtf_port(a.stack[0], (const char*)a.stack[1], &ap, game::__sprintf_putc_addr);
    ((char*)a.stack[0])[n] = 0;
    return n;
}
static uint32_t __cdecl vsprintf_in(const WatcomArgs& a) {
    uint32_t n = prtf_port(a.eax, (const char*)a.edx, (const uint32_t**)a.ebx, game::__vsprintf_putc_addr);
    ((char*)a.eax)[n] = 0;
    return n;
}
// the footprints: the buffer, as long as the output plus its terminator (measured by a dry run whose putc
// only counts); vsprintf's va_list
#if defined(_MSC_VER)
static __declspec(naked) void count_putc() {
    __asm inc dword ptr [eax + 0x10]
    __asm ret
}
#else
static __attribute__((naked, used)) void count_putc() {
    __asm__ volatile("incl 0x10(%eax)\n\tret");
}
#endif
static uint32_t dry_run(const char* fmt, const uint32_t* ap) { return prtf_port(0, fmt, &ap, (uint32_t)&count_putc); }
uint32_t prtf_dry_run(const char* fmt, const uint32_t* ap) { return dry_run(fmt, ap); }   // (rw_stdio.cpp)
static int fp_sprintf(const WatcomArgs& a, PortRegion* r, int) {
    r[0] = {(void*)a.stack[0], dry_run((const char*)a.stack[1], a.stack + 2) + 1};
    return 1;
}
static int fp_vsprintf(const WatcomArgs& a, PortRegion* r, int) {
    r[0] = {(void*)a.eax, dry_run((const char*)a.edx, *(const uint32_t**)a.ebx) + 1};
    r[1] = {(void*)a.ebx, 4};
    return 2;
}

PORT_FN(sprintf, sprintf_in, 0, fp_sprintf, PORT_CDECL, 0x53, 0x51, 0x52, 0x83, 0xec)
PORT_FN(vsprintf, vsprintf_in, 0, fp_vsprintf, 0, 0x51, 0x56, 0x89, 0xc6, 0xb9)
