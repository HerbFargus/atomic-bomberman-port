// bmport -- stage 2.1b: sscanf and vsscanf, a port of Watcom's scanf engine (__scnf and its helpers).
//
// The source is a string read the way the original's callbacks do: a NUL sets the end flag and isn't
// passed, and pushing a character back just steps the pointer back.
//
// Conversions: d i o u x X p c s [ n % e f g E G; modifiers * width N F h l w L. %e/%f/%g gather their
// text and then call the runtime's converter hook, which in BM95 is the "Floating point support not
// loaded" stub; %hf is Watcom's 16.16 fixed point and is done here. Character classes come from the
// runtime's own table (0x45b608).
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace crt { int tolower_(int c); }

namespace {

// the per-conversion flags (Watcom's names in brackets)
enum : uint8_t {
    F_ASSIGN = 0x01,   // not suppressed with *
    F_EOF = 0x02,      // the source ran out
    F_FAR = 0x04,      // F: the pointer argument is 16:32 (offset, then selector)
    F_NEAR = 0x08,     // N
    F_SHORT = 0x10,    // h
    F_LONG = 0x20,     // l, w
    F_LDOUBLE = 0x40,  // L
};

inline uint8_t ctype(int c) { return G(uint8_t, 0x45b608 + (uint8_t)(c + 1)); }
inline bool is_space(int c) { return (ctype(c) & 2) != 0; }
inline bool is_digit(int c) { return (ctype(c) & 0x20) != 0; }

// Where the stores go: the arguments' memory, or (measuring a footprint) a list of regions
struct Sink {
    PortRegion* regions = 0;
    int n = 0, max = 0;
    void store(void* p, const void* v, uint32_t size) {
        if (!regions) { memcpy(p, v, size); return; }
        if (n && (uint8_t*)regions[n - 1].p + regions[n - 1].n == p) { regions[n - 1].n += size; return; }
        if (n < max) regions[n++] = {p, size};
    }
};

struct Scan {
    const uint8_t* s;          // the string
    int32_t width;             // the field width left (-1: none)
    uint8_t flags;
    const uint32_t** ap;       // the argument pointer, advanced in place (vsscanf's va_list)
    Sink* sink;

    int cget() {
        int c = *s;
        if (!c) { flags |= F_EOF; return -1; }
        s++;
        return c;
    }
    void uncget() { s--; }
    // the next character, unless the field width is used up
    int chktrunc() {
        if (width-- == 0) return -1;
        int c = cget();
        return flags & F_EOF ? -1 : c;
    }
    // the argument a conversion stores to
    uint8_t* target() {
        const uint32_t*& a = *ap;
        if (flags & F_FAR) {
            // les from the 16:32 pointer: only the flat data selector is any use in Win32
            uint32_t off = a[0], sel = a[1] & 0xffff;
            a += 2;
            uint16_t ds_;
            __asm mov ds_, ds
            if (sel != ds_) RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, 0);
            return (uint8_t*)off;
        }
        return (uint8_t*)*a++;
    }
    void put8(uint8_t*& p, uint8_t v) { sink->store(p, &v, 1); p++; }
    void put16(uint8_t*& p, uint16_t v) { sink->store(p, &v, 2); p += 2; }
    void put32(uint8_t* p, uint32_t v) { sink->store(p, &v, 4); }
};

// * width N F h l w L
const char* get_opt(const char* f, Scan& sc) {
    sc.flags = (uint8_t)((sc.flags | F_ASSIGN) & 3);
    sc.width = -1;
    if (*f == '*') { sc.flags &= ~F_ASSIGN; f++; }
    if (is_digit((uint8_t)*f)) {
        int32_t w = 0;
        while (is_digit((uint8_t)*f)) w = w * 10 + ((uint8_t)*f++ - '0');
        sc.width = w;
    }
    if (*f == 'N') { sc.flags |= F_NEAR; f++; }
    else if (*f == 'F') { sc.flags |= F_FAR; f++; }
    switch (*f) {
    case 'h': sc.flags |= F_SHORT; f++; break;
    case 'l': case 'w': sc.flags |= F_LONG; f++; break;
    case 'L': sc.flags |= F_LDOUBLE; f++; break;
    }
    return f;
}

int scan_white(Scan& sc) {
    int n = 0;
    while (is_space(sc.cget())) n++;
    if (!(sc.flags & F_EOF)) sc.uncget();
    return n;
}

int scan_char(Scan& sc) {
    uint8_t* p = sc.flags & F_ASSIGN ? sc.target() : 0;
    int32_t w = sc.width == -1 ? 1 : sc.width;
    int n = 0;
    while (w > 0) {
        int c = sc.cget();
        if (sc.flags & F_EOF) break;
        n++;
        w--;
        if (!(sc.flags & F_ASSIGN)) continue;
        if (sc.flags & F_LONG) sc.put16(p, (uint16_t)c); else sc.put8(p, (uint8_t)c);
    }
    return n;
}

int scan_string(Scan& sc) {
    int size = sc.flags & F_LONG ? 2 : 1;
    uint8_t* p = sc.flags & F_ASSIGN ? sc.target() : 0;
    int n = 0, c;
    while (is_space(c = sc.cget())) n++;          // leading white space counts
    if (sc.flags & F_EOF) return 0;
    if (sc.width-- == 0) { sc.uncget(); }
    else {
        for (;;) {
            n++;
            if (sc.flags & F_ASSIGN) { if (size == 1) sc.put8(p, (uint8_t)c); else sc.put16(p, (uint16_t)c); }
            c = sc.chktrunc();
            if (c == -1) break;
            if (is_space(c)) { sc.uncget(); break; }
        }
    }
    if (sc.flags & F_ASSIGN && n > 0) { if (size == 1) sc.put8(p, 0); else sc.put16(p, 0); }
    return n;
}

void report_scan(Scan& sc, int count) {
    if (!(sc.flags & F_ASSIGN)) return;
    uint8_t* p = sc.target();
    if (sc.flags & F_SHORT) sc.put16(p, (uint16_t)count);
    else sc.put32(p, (uint32_t)count);
}

const uint8_t k_bit[8] = {1, 2, 4, 8, 0x10, 0x20, 0x40, 0x80};

// %[...]: no ranges; the first character is always in the set (so "[]...]" works), a NUL ends it
int scan_arb(Scan& sc, const char*& f) {
    bool negate = *f == '^';
    if (negate) f++;
    uint8_t set[32] = {0};
    const uint8_t* q = (const uint8_t*)f;
    int c = *q++;
    if (c) {
        do { set[c >> 3] |= k_bit[c & 7]; c = *q; if (!c) break; q++; } while (c != ']');
    }
    f = (const char*)q;
    uint8_t* p = sc.flags & F_ASSIGN ? sc.target() : 0;
    uint32_t w = (uint32_t)sc.width;
    int n = 0;
    while (w) {
        int ch = sc.cget();
        if (sc.flags & F_EOF) break;
        bool out = !(set[ch >> 3] & k_bit[ch & 7]);
        if (out != negate) { sc.uncget(); break; }
        n++;
        w--;
        if (sc.flags & F_ASSIGN) sc.put8(p, (uint8_t)ch);
    }
    if (sc.flags & F_ASSIGN && n > 0) sc.put8(p, 0);
    return n;
}

int radix_value(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = crt::tolower_(c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return 16;
}

// d i o u x X p: base 0 is %i's (0x.. hex, 0.. octal); `sign` allows a + or -
int scan_int(Scan& sc, int base, bool sign) {
    int skipped = 0, digits = 0, neg_sign = 0;
    uint32_t v = 0;
    int c;
    while (is_space(c = sc.cget())) skipped++;
    if (sc.flags & F_EOF) goto done;
    if (sc.width-- == 0) goto push_back;
    neg_sign = '+';
    if (sign && (c == '+' || c == '-')) {
        skipped++;
        neg_sign = c;
        if ((c = sc.chktrunc()) == -1) goto done;
    }
    if (base == 0) {
        if (c == '0') {
            digits = 1;
            if ((c = sc.chktrunc()) == -1) goto done;
            if (c == 'x' || c == 'X') {
                c = sc.chktrunc();
                digits = 0;
                skipped += 2;
                if (c == -1) goto done;
                base = 16;
            } else base = 8;
        } else base = 10;
    } else if (base == 16 && c == '0') {
        digits = 1;
        if ((c = sc.chktrunc()) == -1) goto done;
        if (c == 'x' || c == 'X') {
            c = sc.chktrunc();
            skipped += 2;
            digits = 0;
            if (c == -1) goto done;
        }
    }
    for (int d; (d = radix_value(c)) < base; ) {
        v = v * base + d;
        digits++;
        if ((c = sc.chktrunc()) == -1) goto done;
    }
    // (a ':' continues the number when flag 0x80 is set -- get_opt always clears it)
push_back:
    sc.uncget();
done:
    if (neg_sign == '-') v = 0u - v;
    if (digits <= 0) return digits;
    digits += skipped;
    if (sc.flags & F_ASSIGN) {
        uint8_t* p = sc.target();
        if (sc.flags & F_SHORT) sc.put16(p, (uint16_t)v);
        else sc.put32(p, v);
    }
    return digits;
}

// e f g E G: the text is gathered here and converted by the runtime's hook; %hf is 16.16 fixed point
int scan_float(Scan& sc) {
    char buf[512];              // (the original's is 80 bytes on the stack; longer numbers overrun it)
    char* b = buf;
    int skipped = 0, n = 0;
    uint32_t fixed = 0;
    bool int_digits = false;
    int c;
    while (is_space(c = sc.cget())) skipped++;
    if (sc.flags & F_EOF) goto done;
    if (sc.width-- == 0) goto push_back;
    if (c == '+' || c == '-') {
        *b++ = (char)c;
        skipped++;
        if ((c = sc.chktrunc()) == -1) goto done;
    }
    if (!is_digit(c) && c != '.') goto push_back;
    fixed = 0;
    if (is_digit(c)) {
        int_digits = true;
        do {
            *b++ = (char)c;
            if (sc.flags & F_SHORT) fixed = (fixed & 0xffff) | (uint32_t)(uint16_t)((fixed >> 16) * 10 + c - '0') << 16;
            n++;
            if ((c = sc.chktrunc()) == -1) goto done;
        } while (is_digit(c));
    }
    if (c == '.') {
        *b++ = (char)c;
        if ((c = sc.chktrunc()) == -1) goto done;
        if (!int_digits && !is_digit(c)) goto push_back;
        n++;                                        // the point
        while (is_digit(c)) {
            n++;
            *b++ = (char)c;
            if ((c = sc.chktrunc()) == -1) break;
        }
        if (sc.flags & F_SHORT) {                   // the fraction, from the last digit back to the point
            uint32_t x = 0;
            for (const char* q = b - 1; *q != '.'; q--) x = (x | (uint32_t)(uint8_t)(*q - '0') << 16) / 10;
            fixed = (fixed & 0xffff0000) | (x & 0xffff);
        }
        if (c == -1) goto done;
    }
    if (sc.flags & F_SHORT) goto push_back;
    if (c != 'e' && c != 'E') goto push_back;
    n++;
    *b++ = (char)c;
    if ((c = sc.chktrunc()) == -1) goto done;
    if (c == '+' || c == '-') {
        n++;
        *b++ = (char)c;
        if ((c = sc.chktrunc()) == -1) goto done;
    }
    if (!is_digit(c)) { n = 0; goto push_back; }   // an exponent without digits fails the whole field
    do {
        n++;
        *b++ = (char)c;
        if ((c = sc.chktrunc()) == -1) goto done;
    } while (is_digit(c));
push_back:
    sc.uncget();
done:
    if (n <= 0) return n;
    n += skipped;
    if (!(sc.flags & F_ASSIGN)) return n;
    *b = 0;
    double d = 0;
    bool measuring = sc.sink->regions != 0;         // (a footprint's dry run converts nothing)
    if (sc.flags & F_SHORT) { if (buf[0] == '-') fixed = 0u - fixed; }
    else if (!measuring) watcall(G(uint32_t, 0x45c9d4), (uint32_t)buf, (uint32_t)&d);   // __cnvs2d, or the no-FP stub
    uint8_t* p = sc.target();
    if (sc.flags & F_SHORT) sc.put32(p, fixed);
    else if (sc.flags & (F_LONG | F_LDOUBLE)) sc.sink->store(p, &d, 8);
    else {
        uint32_t w[2];
        memcpy(w, &d, 8);
        sc.put32(p, measuring ? 0 : watcall(game::__FDFS_addr, w[0], w[1]));
    }
    return n;
}

}  // namespace

// __scnf over a string: the number of fields assigned, or -1 if the input ran out before any
int bm_vsscanf(const char* str, const char* fmt, const uint32_t*& ap, Sink* sink) {
    Sink none;
    Scan sc{(const uint8_t*)str, -1, 0, &ap, sink ? sink : &none};
    int chars = 0, assigned = 0;
    const char* f = fmt;
    for (;;) {
        int fc = (uint8_t)*f++;
        if (!fc) break;
        if (is_space(fc)) chars += scan_white(sc);
        else if (fc != '%') {
            if (sc.cget() != fc) { if (!(sc.flags & F_EOF)) sc.uncget(); break; }
            chars++;
        } else {
            f = get_opt(f, sc);
            int conv = (uint8_t)*f;
            if (conv) f++;
            int r = -2;                             // -2: no field (unknown conversion, %n)
            switch (conv) {
            case 'd': r = scan_int(sc, 10, true); break;
            case 'i': r = scan_int(sc, 0, true); break;
            case 'o': r = scan_int(sc, 8, true); break;
            case 'u': r = scan_int(sc, 10, false); break;
            case 'x': case 'X': case 'p': r = scan_int(sc, 16, true); break;
            case 'e': case 'f': case 'g': case 'E': case 'G': r = scan_float(sc); break;
            case 's': r = scan_string(sc); break;
            case '[': r = scan_arb(sc, f); break;
            case 'c': r = scan_char(sc); break;
            case 'n': report_scan(sc, chars); break;
            case '%': {
                int c = sc.cget();
                if (c != '%') { if (!(sc.flags & F_EOF)) sc.uncget(); goto finish; }
                chars++;
                break;
            }
            }
            if (r != -2) {
                if (r <= 0) break;
                chars += r;
                if (sc.flags & F_ASSIGN) assigned++;
            }
        }
        if (sc.flags & F_EOF) {                     // out of input: only a %n can still be reported
            if (*f == '%') {
                f = get_opt(f + 1, sc);
                if (*f == 'n') report_scan(sc, chars);
            }
            break;
        }
    }
finish:
    return assigned == 0 && (sc.flags & F_EOF) ? -1 : assigned;
}

// sscanf (0x44682e, __cdecl): string, format, pointers...
static uint32_t __cdecl sscanf_in(const WatcomArgs& a) {
    const uint32_t* ap = a.stack + 2;
    return (uint32_t)bm_vsscanf((const char*)a.stack[0], (const char*)a.stack[1], ap, 0);
}
// vsscanf (0x446807): string in EAX, format in EDX, the caller's va_list (a pointer to the argument
// pointer, left advanced) in EBX
static uint32_t __cdecl vsscanf_in(const WatcomArgs& a) {
    const uint32_t*& ap = *(const uint32_t**)a.ebx;
    return (uint32_t)bm_vsscanf((const char*)a.eax, (const char*)a.edx, ap, 0);
}
// the footprints: every store the scan will make (a dry run into a Sink); vsscanf's va_list too
static int fp_sscanf(const WatcomArgs& a, PortRegion* r, int max) {
    Sink s;
    s.regions = r;
    s.max = max;
    const uint32_t* ap = a.stack + 2;
    bm_vsscanf((const char*)a.stack[0], (const char*)a.stack[1], ap, &s);
    return s.n;
}
static int fp_vsscanf(const WatcomArgs& a, PortRegion* r, int max) {
    Sink s;
    s.regions = r;
    s.max = max - 1;
    const uint32_t* ap = *(const uint32_t**)a.ebx;
    bm_vsscanf((const char*)a.eax, (const char*)a.edx, ap, &s);
    r[s.n] = {(void*)a.ebx, 4};
    return s.n + 1;
}

PORT_FN(sscanf, sscanf_in, 0, fp_sscanf, PORT_CDECL, 0x53, 0x52, 0x83, 0xec, 0x04)
PORT_FN(vsscanf, vsscanf_in, 0, fp_vsscanf, 0, 0x51, 0x56, 0x83, 0xec, 0x14)
