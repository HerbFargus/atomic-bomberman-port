// bmport -- stage 2.1b/2.1e: the runtime's scanf engine (__scnf and its helpers), sscanf and vsscanf.
//
// __scnf reads through a source record the caller builds, as Watcom lays it out:
//
//   +0x00 cget(spec): the next character, or -1 with the end flag set   +0x04 uncget(c, spec): push back
//   +0x08 the source's own data (sscanf: the string pointer)   +0x0c the field width left (-1: none)
//   +0x10 flags: 0x01 assign (no *)  0x02 the source ran out  0x04 F (16:32 pointers)  0x08 N  0x10 h
//                0x20 l or w  0x40 L
//
// sscanf's source (__sscanf_cget_string, and a 4-byte uncget that steps the pointer back) is a string: a
// NUL sets the end flag and isn't passed. Each helper here is the original's, switchable on its own; they
// call each other directly, and the source through its pointers.
//
// Conversions: d i o u x X p c s [ n % e f g E G; modifiers * width N F h l w L. %e/%f/%g gather their
// text and hand it to the runtime's converter hook (0x45c9d4), which the runtime's startup sets to
// __cnvs2d; %hf is Watcom's 16.16 fixed point and is done here. Character classes come from the
// runtime's own table (0x45b608).
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

enum : uint8_t {
    F_ASSIGN = 0x01, F_EOF = 0x02, F_FAR = 0x04, F_NEAR = 0x08, F_SHORT = 0x10, F_LONG = 0x20, F_LDOUBLE = 0x40,
};

#pragma pack(push, 1)
struct Spec {
    uint32_t cget;
    uint32_t uncget;
    uint32_t data;
    int32_t width;
    uint8_t flags;
};
#pragma pack(pop)

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline uint8_t ctype(int c) { return G(uint8_t, 0x45b608 + (uint8_t)(c + 1)); }
inline bool is_space(int c) { return (ctype(c) & 2) != 0; }
inline bool is_digit(int c) { return (ctype(c) & 0x20) != 0; }

// Where the stores go: the arguments' memory, or (measuring a footprint) a list of regions
struct Sink {
    PortRegion* regions = 0;
    int n = 0, max = 0;
};
Sink* g_sink;                                       // set during a footprint's dry run
void store(void* p, const void* v, uint32_t size) {
    if (!g_sink) { memcpy(p, v, size); return; }
    Sink& s = *g_sink;
    if (s.n && (uint8_t*)s.regions[s.n - 1].p + s.regions[s.n - 1].n == p) { s.regions[s.n - 1].n += size; return; }
    if (s.n < s.max) s.regions[s.n++] = {p, size};
}
void put8(uint8_t*& p, uint8_t v) { store(p, &v, 1); p++; }
void put16(uint8_t*& p, uint16_t v) { store(p, &v, 2); p += 2; }
void put32(uint8_t* p, uint32_t v) { store(p, &v, 4); }

// __scnf_cget / __scnf_uncget: through the source's pointers
int cget(Spec* s) { return (int)watcall(s->cget, u(s)); }
void uncget(int c, Spec* s) { watcall(s->uncget, (uint32_t)c, u(s)); }
// __scnf_chktrunc: the next character, unless the field width is used up
int chktrunc(Spec* s) {
    if (s->width-- == 0) return -1;
    int c = cget(s);
    return s->flags & F_EOF ? -1 : c;
}
// the argument a conversion stores to
uint8_t* target(Spec* s, const uint32_t** ap) {
    if (s->flags & F_FAR) {
        // les from the 16:32 pointer: only the flat data selector is any use in Win32
        uint32_t off = (*ap)[0], sel = (*ap)[1] & 0xffff;
        *ap += 2;
        uint16_t ds_;
#if defined(_MSC_VER)
        __asm mov ds_, ds
#else
        __asm__ volatile("movw %%ds, %0" : "=rm"(ds_));
#endif
        if (sel != ds_) RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, 0);
        return (uint8_t*)off;
    }
    return (uint8_t*)*(*ap)++;
}

// __scnf_get_opt: * width N F h l w L
const char* get_opt(const char* f, Spec* s) {
    s->flags = (uint8_t)((s->flags | F_ASSIGN) & 3);
    s->width = -1;
    if (*f == '*') { s->flags &= ~F_ASSIGN; f++; }
    if (is_digit((uint8_t)*f)) {
        int32_t w = 0;
        while (is_digit((uint8_t)*f)) w = w * 10 + ((uint8_t)*f++ - '0');
        s->width = w;
    }
    if (*f == 'N') { s->flags |= F_NEAR; f++; }
    else if (*f == 'F') { s->flags |= F_FAR; f++; }
    switch (*f) {
    case 'h': s->flags |= F_SHORT; f++; break;
    case 'l': case 'w': s->flags |= F_LONG; f++; break;
    case 'L': s->flags |= F_LDOUBLE; f++; break;
    }
    return f;
}

int scan_white(Spec* s) {
    int n = 0, c;
    while (is_space(c = cget(s))) n++;
    if (!(s->flags & F_EOF)) uncget(c, s);
    return n;
}

int scan_char(Spec* s, const uint32_t** ap) {
    uint8_t* p = s->flags & F_ASSIGN ? target(s, ap) : 0;
    int32_t w = s->width == -1 ? 1 : s->width;
    int n = 0;
    while (w > 0) {
        int c = cget(s);
        if (s->flags & F_EOF) break;
        n++;
        w--;
        if (!(s->flags & F_ASSIGN)) continue;
        if (s->flags & F_LONG) put16(p, (uint16_t)c); else put8(p, (uint8_t)c);
    }
    return n;
}

int scan_string(Spec* s, const uint32_t** ap) {
    int size = s->flags & F_LONG ? 2 : 1;
    uint8_t* p = s->flags & F_ASSIGN ? target(s, ap) : 0;
    int n = 0, c;
    while (is_space(c = cget(s))) n++;              // leading white space counts
    if (s->flags & F_EOF) return 0;
    if (s->width-- == 0) uncget(c, s);
    else {
        for (;;) {
            n++;
            if (s->flags & F_ASSIGN) { if (size == 1) put8(p, (uint8_t)c); else put16(p, (uint16_t)c); }
            c = chktrunc(s);
            if (c == -1) break;
            if (is_space(c)) { uncget(c, s); break; }
        }
    }
    if (s->flags & F_ASSIGN && n > 0) { if (size == 1) put8(p, 0); else put16(p, 0); }
    return n;
}

void report_scan(Spec* s, const uint32_t** ap, int count) {
    if (!(s->flags & F_ASSIGN)) return;
    uint8_t* p = target(s, ap);
    if (s->flags & F_SHORT) { uint16_t v = (uint16_t)count; store(p, &v, 2); }
    else put32(p, (uint32_t)count);
}

const uint8_t k_bit[8] = {1, 2, 4, 8, 0x10, 0x20, 0x40, 0x80};

// __scnf_makelist: the set of %[...]: no ranges; the first character is always in it (so "[]...]" works),
// a NUL ends it (and is stepped over)
const char* makelist(const char* f, uint8_t* set) {
    memset(set, 0, 32);
    const uint8_t* q = (const uint8_t*)f;
    int c = *q++;
    if (c) {
        do { set[c >> 3] |= k_bit[c & 7]; c = *q; if (!c) break; q++; } while (c != ']');
    }
    return (const char*)q;
}
int scan_arb(Spec* s, const uint32_t** ap, const char** fmt) {
    bool negate = **fmt == '^';
    if (negate) (*fmt)++;
    uint8_t set[32];
    *fmt = makelist(*fmt, set);
    uint8_t* p = s->flags & F_ASSIGN ? target(s, ap) : 0;
    uint32_t w = (uint32_t)s->width;
    int n = 0;
    while (w) {
        int ch = cget(s);
        if (s->flags & F_EOF) break;
        bool out = !(set[ch >> 3] & k_bit[ch & 7]);
        if (out != negate) { uncget(ch, s); break; }
        n++;
        w--;
        if (s->flags & F_ASSIGN) put8(p, (uint8_t)ch);
    }
    if (s->flags & F_ASSIGN && n > 0) put8(p, 0);
    return n;
}

int radix_value(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = (int)watcall(game::tolower_addr, (uint32_t)c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return 16;
}

// d i o u x X p: base 0 is %i's (0x.. hex, 0.. octal); `sign` allows a + or -
int scan_int(Spec* s, const uint32_t** ap, int base, bool sign) {
    int skipped = 0, digits = 0, neg_sign = 0;
    uint32_t v = 0;
    int c;
    while (is_space(c = cget(s))) skipped++;
    if (s->flags & F_EOF) goto done;
    if (s->width-- == 0) goto push_back;
    neg_sign = '+';
    if (sign && (c == '+' || c == '-')) {
        skipped++;
        neg_sign = c;
        if ((c = chktrunc(s)) == -1) goto done;
    }
    if (base == 0) {
        if (c == '0') {
            digits = 1;
            if ((c = chktrunc(s)) == -1) goto done;
            if (c == 'x' || c == 'X') {
                c = chktrunc(s);
                digits = 0;
                skipped += 2;
                if (c == -1) goto done;
                base = 16;
            } else base = 8;
        } else base = 10;
    } else if (base == 16 && c == '0') {
        digits = 1;
        if ((c = chktrunc(s)) == -1) goto done;
        if (c == 'x' || c == 'X') {
            c = chktrunc(s);
            skipped += 2;
            digits = 0;
            if (c == -1) goto done;
        }
    }
    for (int d; (d = radix_value(c)) < base; ) {
        v = v * base + d;
        digits++;
        if ((c = chktrunc(s)) == -1) goto done;
    }
    // (a ':' continues the number when flag 0x80 is set -- get_opt always clears it)
push_back:
    uncget(c, s);
done:
    if (neg_sign == '-') v = 0u - v;
    if (digits <= 0) return digits;
    digits += skipped;
    if (s->flags & F_ASSIGN) {
        uint8_t* p = target(s, ap);
        if (s->flags & F_SHORT) { uint16_t h = (uint16_t)v; store(p, &h, 2); }
        else put32(p, v);
    }
    return digits;
}

// e f g E G: the text is gathered here and converted by the runtime's hook; %hf is 16.16 fixed point
int scan_float(Spec* s, const uint32_t** ap) {
    char buf[512];              // (the original's is 80 bytes on the stack; longer numbers overrun it)
    char* b = buf;
    int skipped = 0, n = 0;
    uint32_t fixed = 0;
    bool int_digits = false;
    int c;
    while (is_space(c = cget(s))) skipped++;
    if (s->flags & F_EOF) goto done;
    if (s->width-- == 0) goto push_back;
    if (c == '+' || c == '-') {
        *b++ = (char)c;
        skipped++;
        if ((c = chktrunc(s)) == -1) goto done;
    }
    if (!is_digit(c) && c != '.') goto push_back;
    if (is_digit(c)) {
        int_digits = true;
        do {
            *b++ = (char)c;
            if (s->flags & F_SHORT) fixed = (fixed & 0xffff) | (uint32_t)(uint16_t)((fixed >> 16) * 10 + c - '0') << 16;
            n++;
            if ((c = chktrunc(s)) == -1) goto done;
        } while (is_digit(c));
    }
    if (c == '.') {
        *b++ = (char)c;
        if ((c = chktrunc(s)) == -1) goto done;
        if (!int_digits && !is_digit(c)) goto push_back;
        n++;                                        // the point
        while (is_digit(c)) {
            n++;
            *b++ = (char)c;
            if ((c = chktrunc(s)) == -1) break;
        }
        if (s->flags & F_SHORT) {                   // the fraction, from the last digit back to the point
            uint32_t x = 0;
            for (const char* q = b - 1; *q != '.'; q--) x = (x | (uint32_t)(uint8_t)(*q - '0') << 16) / 10;
            fixed = (fixed & 0xffff0000) | (x & 0xffff);
        }
        if (c == -1) goto done;
    }
    if (s->flags & F_SHORT) goto push_back;
    if (c != 'e' && c != 'E') goto push_back;
    n++;
    *b++ = (char)c;
    if ((c = chktrunc(s)) == -1) goto done;
    if (c == '+' || c == '-') {
        n++;
        *b++ = (char)c;
        if ((c = chktrunc(s)) == -1) goto done;
    }
    if (!is_digit(c)) { n = 0; goto push_back; }   // an exponent without digits fails the whole field
    do {
        n++;
        *b++ = (char)c;
        if ((c = chktrunc(s)) == -1) goto done;
    } while (is_digit(c));
push_back:
    uncget(c, s);
done:
    if (n <= 0) return n;
    n += skipped;
    if (!(s->flags & F_ASSIGN)) return n;
    *b = 0;
    double d = 0;
    if (s->flags & F_SHORT) { if (buf[0] == '-') fixed = 0u - fixed; }
    else if (!g_sink) watcall(G(uint32_t, 0x45c9d4), u(buf), u(&d));   // __cnvs2d (not in a dry run: errno)
    uint8_t* p = target(s, ap);
    if (s->flags & F_SHORT) put32(p, fixed);
    else if (s->flags & (F_LONG | F_LDOUBLE)) store(p, &d, 8);
    else {
        uint32_t w[2];
        memcpy(w, &d, 8);
        put32(p, g_sink ? 0 : watcall(game::__FDFS_addr, w[0], w[1]));
    }
    return n;
}

// __scnf: the number of fields assigned, or -1 if the input ran out before any
int scnf(Spec* s, const char* fmt, const uint32_t** ap) {
    s->flags &= ~F_EOF;
    int chars = 0, assigned = 0;
    const char* f = fmt;
    for (;;) {
        int fc = (uint8_t)*f++;
        if (!fc) break;
        if (is_space(fc)) chars += scan_white(s);
        else if (fc != '%') {
            int c = cget(s);
            if (c != fc) { if (!(s->flags & F_EOF)) uncget(c, s); break; }
            chars++;
        } else {
            f = get_opt(f, s);
            int conv = (uint8_t)*f;
            if (conv) f++;
            int r = -2;                             // -2: no field (unknown conversion, %n)
            switch (conv) {
            case 'd': r = scan_int(s, ap, 10, true); break;
            case 'i': r = scan_int(s, ap, 0, true); break;
            case 'o': r = scan_int(s, ap, 8, true); break;
            case 'u': r = scan_int(s, ap, 10, false); break;
            case 'x': case 'X': case 'p': r = scan_int(s, ap, 16, true); break;
            case 'e': case 'f': case 'g': case 'E': case 'G': r = scan_float(s, ap); break;
            case 's': r = scan_string(s, ap); break;
            case '[': r = scan_arb(s, ap, &f); break;
            case 'c': r = scan_char(s, ap); break;
            case 'n': report_scan(s, ap, chars); break;
            case '%': {
                int c = cget(s);
                if (c != '%') { if (!(s->flags & F_EOF)) uncget(c, s); goto finish; }
                chars++;
                break;
            }
            }
            if (r != -2) {
                if (r <= 0) break;
                chars += r;
                if (s->flags & F_ASSIGN) assigned++;
            }
        }
        if (s->flags & F_EOF) {                     // out of input: only a %n can still be reported
            if (*f == '%') {
                f = get_opt(f + 1, s);
                if (*f == 'n') report_scan(s, ap, chars);
            }
            break;
        }
    }
finish:
    return assigned == 0 && (s->flags & F_EOF) ? -1 : assigned;
}

// sscanf's source: __sscanf_cget_string, and the 4-byte uncget at 0x446803 (the pointer back one; too
// short to take a hook, so it stays the original's)
int cget_string(Spec* s) {
    const uint8_t* p = (const uint8_t*)s->data;
    int c = *p;
    if (!c) { s->flags |= F_EOF; return -1; }
    s->data = u(p + 1);
    return c;
}
const uint32_t k_uncget_string = 0x446803;

// vsscanf: the record on the stack as the original builds it (width and flags as they come: __scnf clears
// the end flag and get_opt the rest before they're read)
int vsscanf_(const char* str, const char* fmt, const uint32_t** ap) {
    Spec s;
    s.cget = game::__sscanf_cget_string_addr;
    s.uncget = k_uncget_string;
    s.data = u(str);
    s.width = 0;
    s.flags = 0;
    return (int)watcall(game::__scnf_addr, u(&s), u(fmt), u(ap));
}

// ---- adapters ----------------------------------------------------------------------------------------
#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(scnf) { return (uint32_t)scnf((Spec*)a.eax, (const char*)a.edx, (const uint32_t**)a.ebx); }
ADAPTER(cget) { return (uint32_t)cget((Spec*)a.eax); }
ADAPTER(uncget) { uncget((int)a.eax, (Spec*)a.edx); return a.eax; }
ADAPTER(get_opt) { return u(get_opt((const char*)a.eax, (Spec*)a.edx)); }
ADAPTER(scan_white) { return (uint32_t)scan_white((Spec*)a.eax); }
ADAPTER(scan_char) { return (uint32_t)scan_char((Spec*)a.eax, (const uint32_t**)a.edx); }
ADAPTER(scan_string) { return (uint32_t)scan_string((Spec*)a.eax, (const uint32_t**)a.edx); }
ADAPTER(report_scan) { report_scan((Spec*)a.eax, (const uint32_t**)a.edx, (int)a.ebx); return a.eax; }
ADAPTER(makelist) { return u(makelist((const char*)a.eax, (uint8_t*)a.edx)); }
ADAPTER(scan_arb) { return (uint32_t)scan_arb((Spec*)a.eax, (const uint32_t**)a.edx, (const char**)a.ebx); }
ADAPTER(scan_float) { return (uint32_t)scan_float((Spec*)a.eax, (const uint32_t**)a.edx); }
ADAPTER(scan_int) { return (uint32_t)scan_int((Spec*)a.eax, (const uint32_t**)a.edx, (int)a.ebx, a.ecx != 0); }
ADAPTER(radix_value) { return (uint32_t)radix_value((int)a.eax); }
ADAPTER(chktrunc) { return (uint32_t)chktrunc((Spec*)a.eax); }
ADAPTER(cget_string) { return (uint32_t)cget_string((Spec*)a.eax); }
ADAPTER(sscanf) {
    const uint32_t* ap = a.stack + 2;
    return (uint32_t)vsscanf_((const char*)a.stack[0], (const char*)a.stack[1], &ap);
}
ADAPTER(vsscanf) { return (uint32_t)vsscanf_((const char*)a.eax, (const char*)a.edx, (const uint32_t**)a.ebx); }

// ---- footprints: a dry run over a copy of the record (reading a string source doesn't change it; the
// float converters aren't called) ------------------------------------------------------------------
int dry(Spec* s, const char* fmt, const uint32_t* ap, PortRegion* r, int max) {
    Sink sink;
    sink.regions = r;
    sink.max = max;
    Spec copy = *s;
    g_sink = &sink;
    scnf(&copy, fmt, &ap);
    g_sink = 0;
    return sink.n;
}

}  // namespace

static int fp_sscanf(const WatcomArgs& a, PortRegion* r, int max) {
    Spec s = {game::__sscanf_cget_string_addr, k_uncget_string, a.stack[0], 0, 0};
    return dry(&s, (const char*)a.stack[1], a.stack + 2, r, max);
}
static int fp_vsscanf(const WatcomArgs& a, PortRegion* r, int max) {
    Spec s = {game::__sscanf_cget_string_addr, k_uncget_string, a.eax, 0, 0};
    int n = dry(&s, (const char*)a.edx, *(const uint32_t**)a.ebx, r, max - 1);
    r[n] = {(void*)a.ebx, 4};
    return n + 1;
}
static int fp_scnf(const WatcomArgs& a, PortRegion* r, int max) {
    int n = 0;
    r[n++] = {(void*)a.eax, sizeof(Spec)};
    r[n++] = {(void*)a.ebx, 4};
    return n + dry((Spec*)a.eax, (const char*)a.edx, *(const uint32_t**)a.ebx, r + n, max - n);
}
// (the helpers run inside __scnf, whose shadow checks cover them in the game; on their own, the record and
// the argument pointer -- what they store through is the fuzz's business)
static int fp_spec(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, sizeof(Spec)}; return 1; }
static int fp_spec_va(const WatcomArgs& a, PortRegion* r, int) {
    r[0] = {(void*)a.eax, sizeof(Spec)};
    r[1] = {(void*)a.edx, 4};
    return 2;
}
static int fp_uncget(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, sizeof(Spec)}; return 1; }
static int fp_get_opt(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, sizeof(Spec)}; return 1; }
static int fp_makelist(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, 32}; return 1; }
static int fp_scan_arb(const WatcomArgs& a, PortRegion* r, int max) {
    int n = fp_spec_va(a, r, max);
    r[n++] = {(void*)a.ebx, 4};
    return n;
}

PORT_FN(__scnf, scnf_in, 0, fp_scnf, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(__scnf_cget, cget_in, 0, fp_spec, 0, 0x52, 0x89, 0xc2, 0xff, 0x12)
PORT_FN(__scnf_uncget, uncget_in, 0, fp_uncget, PORT_VOID, 0x53, 0x89, 0xd3, 0xff, 0x53)
PORT_FN(__scnf_get_opt, get_opt_in, 0, fp_get_opt, 0, 0x53, 0x51, 0x56, 0x83, 0xec)
PORT_FN(__scnf_scan_white, scan_white_in, 0, fp_spec, 0, 0x53, 0x52, 0x56, 0x89, 0xc3)
PORT_FN(__scnf_scan_char, scan_char_in, 0, fp_spec_va, 0, 0x53, 0x51, 0x56, 0x57, 0x06)
PORT_FN(__scnf_scan_string, scan_string_in, 0, fp_spec_va, 0, 0x53, 0x51, 0x56, 0x57, 0x06)
PORT_FN(__scnf_report_scan, report_scan_in, 0, fp_spec_va, PORT_VOID, 0x51, 0x56, 0x57, 0x06, 0x8a)
PORT_FN(__scnf_makelist, makelist_in, 0, fp_makelist, 0, 0x53, 0x51, 0x56, 0x89, 0xc1)
PORT_FN(__scnf_scan_arb, scan_arb_in, 0, fp_scan_arb, 0, 0x51, 0x56, 0x57, 0x06, 0x55)
PORT_FN(__scnf_scan_float, scan_float_in, 0, fp_spec_va, 0, 0x53, 0x51, 0x56, 0x57, 0x06)
PORT_FN(__scnf_scan_int, scan_int_in, 0, fp_spec_va, 0, 0x56, 0x57, 0x06, 0x55, 0x83)
PORT_FN(__scnf_radix_value, radix_value_in, 0, 0, 0, 0x83, 0xf8, 0x30, 0x7c, 0x09)
PORT_FN(__scnf_chktrunc, chktrunc_in, 0, fp_spec, 0, 0x53, 0x52, 0x89, 0xc2, 0x8b)
PORT_FN(__sscanf_cget_string, cget_string_in, 0, fp_spec, 0, 0x53, 0x52, 0x8b, 0x58, 0x08)
PORT_FN(sscanf, sscanf_in, 0, fp_sscanf, PORT_CDECL, 0x53, 0x52, 0x83, 0xec, 0x04)
PORT_FN(vsscanf, vsscanf_in, 0, fp_vsscanf, 0, 0x51, 0x56, 0x83, 0xec, 0x14)
