// bmport -- stage 2.1b: the runtime's printf family, on one formatter matching Watcom's __prtf.
//
// bm_vformat reads its arguments as the 32-bit stack words Watcom code passes (a double is two words), so
// it serves sprintf/vsprintf now and fprintf/printf with the runtime's stdio (2.1d). Conversions: d i u o
// x X c s p n %, %hf (16.16 fixed point; e E f g G end the program, as
// the original's do), flags - + space # 0, width and precision (numbers or *), modifiers h l L N F.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <stdio.h>
#include <string.h>

struct FmtOut {
    char* buf;                      // sprintf: where the characters go (0: just count)
    void (*put)(FmtOut*, char);     // or a sink of the caller's (stdio)
    void* ctx;
    uint32_t count;
};
static inline void out_c(FmtOut& o, char c) {
    if (o.put) o.put(&o, c);
    else if (o.buf) o.buf[o.count] = c;
    o.count++;
}
static void out_n(FmtOut& o, char c, int n) { while (n-- > 0) out_c(o, c); }
static void out_s(FmtOut& o, const char* s, int n) { while (n-- > 0) out_c(o, *s++); }

// %hf: Watcom's fixed point -- the integer part from the high 16 bits, the fraction exact from the low 16,
// rounded half up at the precision; no point when the precision is 0 (# or not)
static void fixed_16_16(FmtOut& o, int32_t v, int width, int prec, bool left, bool plus, bool space, bool zero) {
    uint32_t a = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
    uint32_t ip = a >> 16, fr = a & 0xffff;
    char frac[512];
    int nf = prec < (int)sizeof frac ? prec : (int)sizeof frac - 1;
    for (int k = 0; k < nf; k++) { fr *= 10; frac[k] = (char)('0' + (fr >> 16)); fr &= 0xffff; }
    if (fr >= 0x8000) {                             // round half up, carrying into the integer part
        int k = nf - 1;
        while (k >= 0 && frac[k] == '9') frac[k--] = '0';
        if (k >= 0) frac[k]++; else ip++;
    }
    char ib[16];
    int ni = sprintf(ib, "%u", ip);
    const char* sign = v < 0 ? "-" : plus ? "+" : space ? " " : "";
    int ns = (int)strlen(sign);
    int total = ns + ni + (nf ? 1 + nf : 0);
    if (!left && !zero) out_n(o, ' ', width - total);
    out_s(o, sign, ns);
    if (!left && zero) out_n(o, '0', width - total);
    out_s(o, ib, ni);
    if (nf) { out_c(o, '.'); out_s(o, frac, nf); }
    if (left) out_n(o, ' ', width - total);
}

uint32_t bm_vformat(FmtOut& o, const char* fmt, const uint32_t*& ap) {
    for (const char* p = fmt; *p; p++) {
        if (*p != '%') { out_c(o, *p); continue; }
        p++;
        bool left = false, plus = false, space = false, alt = false, zero = false;
        for (;; p++) {
            if (*p == '-') left = true;
            else if (*p == '+') plus = true;
            else if (*p == ' ') space = true;
            else if (*p == '#') alt = true;
            else if (*p == '0') zero = true;
            else break;
        }
        int width = 0, prec = -1;
        if (*p == '*') { width = (int)*ap++; if (width < 0) { left = true; width = -width; } p++; }
        else while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        if (*p == '.') {
            p++;
            prec = 0;
            if (*p == '*') { prec = (int)*ap++; if (prec < 0) prec = -1; p++; }
            else while (*p >= '0' && *p <= '9') prec = prec * 10 + (*p++ - '0');
        }
        // one modifier character at most, any of N F h l L ("%lld" and "%Nld" print "ld": the second
        // letter is taken as an unknown conversion)
        char len = 0;
        bool far_ = false;
        if (*p == 'N' || *p == 'F') far_ = *p++ == 'F';
        else if (*p == 'h' || *p == 'l' || *p == 'L') len = *p++;
        char conv = *p;
        if (!conv) { p--; break; }
        char num[64];
        const char* body = num;
        int blen = 0;
        const char* prefix = "";
        switch (conv) {
        case '%': out_c(o, '%'); continue;
        case 'c': {
            char ch = (char)*ap++;
            int pad = width - 1;
            if (!left) out_n(o, zero ? '0' : ' ', pad);
            out_c(o, ch);
            if (left) out_n(o, ' ', pad);
            continue;
        }
        case 's': {
            const char* s = (const char*)*ap++;
            if (!s) s = "";                         // Watcom prints nothing for a null %s
            int n = 0;
            while (s[n] && (prec < 0 || n < prec)) n++;
            if (!left) out_n(o, zero ? '0' : ' ', width - n);
            out_s(o, s, n);
            if (left) out_n(o, ' ', width - n);
            continue;
        }
        case 'n': *(int*)*ap++ = (int)o.count; continue;
        case 'p': {
            // Watcom: the pointer as text ("oooooooo", or "ssss:oooooooo" with F, the segment its own
            // argument), then zeros on the left up to the precision, then the width with spaces
            uint32_t off = *ap++;
            char t[64];
            int n = far_ ? sprintf(t, "%04x:%08x", *ap++ & 0xffff, off) : sprintf(t, "%08x", off);
            int zeros = prec > n ? prec - n : 0;
            if (zero && !left && width > n + zeros) zeros = width - n;   // the 0 flag pads even with a precision
            int total = zeros + n;
            if (!left) out_n(o, ' ', width - total);
            out_n(o, '0', zeros);
            out_s(o, t, n);
            if (left) out_n(o, ' ', width - total);
            continue;
        }
        case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': {
            uint32_t v = *ap++;
            if (len == 'h') v = (conv == 'd' || conv == 'i') ? (uint32_t)(int32_t)(int16_t)v : (uint16_t)v;
            bool neg = false;
            if ((conv == 'd' || conv == 'i') && (int32_t)v < 0) { neg = true; v = 0u - v; }

            uint32_t base = conv == 'o' ? 8 : (conv == 'x' || conv == 'X') ? 16 : 10;
            const char* digits = conv == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            char tmp[40];
            int n = 0;
            if (v || prec != 0) do { tmp[n++] = digits[v % base]; v /= base; } while (v);
            int zeros = prec > n ? prec - n : 0;
            if (conv == 'o' && alt && n && !zeros) zeros = 1;  // Watcom: a leading 0 unless the precision gave one
            if (neg) prefix = "-";
            else if ((conv == 'd' || conv == 'i') && plus) prefix = "+";
            else if ((conv == 'd' || conv == 'i') && space) prefix = " ";
            else if (alt && (conv == 'x' || conv == 'X') && n && !(n == 1 && tmp[0] == '0')) prefix = conv == 'x' ? "0x" : "0X";
            int total = (int)strlen(prefix) + zeros + n;
            if (zero && !left && prec < 0 && width > total) zeros += width - total, total = width;
            if (!left) out_n(o, ' ', width - total);
            out_s(o, prefix, (int)strlen(prefix));
            out_n(o, '0', zeros);
            while (n) out_c(o, tmp[--n]);
            if (left) out_n(o, ' ', width - total);
            continue;
        }
        case 'f': case 'F':                         // (F: after another modifier, the conversion)
            if (len == 'h') {                       // %hf: a 16.16 fixed-point long, done by __prtf itself
                fixed_16_16(o, (int32_t)*ap++, width, prec < 0 ? 4 : prec, left, plus, space, zero);
                continue;
            }
            // fall through
        case 'e': case 'E': case 'g': case 'G':
            // BM95 was linked without the floating-point printf: the original's __EFG_printf hook is the
            // stub that ends the program with "Floating point support not loaded"
            game::__no_fp_support_loaded();
            continue;
        default:                                   // an unknown conversion: just its letter, unpadded
            out_c(o, conv);
            continue;
        }
        (void)body; (void)blen;
    }
    return o.count;
}

// sprintf (0x4518d0, __cdecl): buffer, format, arguments...
static uint32_t __cdecl sprintf_in(const WatcomArgs& a) {
    FmtOut o = {(char*)a.stack[0], 0, 0, 0};
    const uint32_t* ap = a.stack + 2;
    uint32_t n = bm_vformat(o, (const char*)a.stack[1], ap);
    o.buf[n] = 0;
    return n;
}
// vsprintf (0x45292e): buffer in EAX, format in EDX, and in EBX the caller's va_list -- Watcom's is an
// array type, so this points at the argument pointer, which the formatter leaves advanced past what it used
static uint32_t __cdecl vsprintf_in(const WatcomArgs& a) {
    FmtOut o = {(char*)a.eax, 0, 0, 0};
    const uint32_t*& ap = *(const uint32_t**)a.ebx;
    uint32_t n = bm_vformat(o, (const char*)a.edx, ap);
    o.buf[n] = 0;
    return n;
}
// the footprints: the buffer, as long as the output (counted first) plus its terminator; vsprintf's va_list
static int fp_sprintf(const WatcomArgs& a, PortRegion* r, int) {
    FmtOut o = {0, 0, 0, 0};
    const uint32_t* ap = a.stack + 2;
    r[0] = {(void*)a.stack[0], bm_vformat(o, (const char*)a.stack[1], ap) + 1};
    return 1;
}
static int fp_vsprintf(const WatcomArgs& a, PortRegion* r, int) {
    FmtOut o = {0, 0, 0, 0};
    const uint32_t* ap = *(const uint32_t**)a.ebx;
    r[0] = {(void*)a.eax, bm_vformat(o, (const char*)a.edx, ap) + 1};
    r[1] = {(void*)a.ebx, 4};
    return 2;
}

PORT_FN(sprintf, sprintf_in, 0, fp_sprintf, PORT_CDECL, 0x53, 0x51, 0x52, 0x83, 0xec)
PORT_FN(vsprintf, vsprintf_in, 0, fp_vsprintf, 0, 0x51, 0x56, 0x89, 0xc6, 0xb9)
