// bmport -- stage 2.1h: printf's floating-point formats, the C side: _EFG_Format (%e %f %g, installed in
// __prtf's hook by __setEFGfmt), the zeros %g trims, and _FtoS's text helpers (the exponent, the digits
// around the point, right-justifying, "inf"/"nan"). The number work itself -- _FtoS, __CvtDbl, strtod and
// their hand-written helpers -- is x87 and Watcom assembly, in hook/x87_math.asm (rw_x87.cpp).
//
//   __prtf's specs record (rw_printf.cpp): +8 precision (-1 none), +0xc n0, +0x14 flags (bit 0 '#'),
//   +0x15 the conversion letter, +0x16 the pad character
//   0x45c9d0 / 0x45c9d4 the float hooks: printf's formatter and scanf's converter (__cnvs2d)
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }

// Into `buf` (0x100 bytes): the next double from the argument pointer *ap, as the specs ask; returns where
// the text starts (past _FtoS's leading blanks). A letter that isn't e/E/f/F/g/G takes nothing.
char* efg_format_(char* buf, uint32_t* ap, uint8_t* specs) {
    int32_t& prec = *(int32_t*)(specs + 8);
    *(uint32_t*)(specs + 0xc) = 0;
    const uint8_t conv = specs[0x15];
    uint8_t letter = conv;
    uint32_t e_style = 0;
    switch (conv) {
    case 'G': case 'g':
        if (prec == 0) prec = 1;
        letter -= 2;                                // %g is %e's letter, trimmed
        e_style = 1;
        break;
    case 'E': case 'e': e_style = 1; break;
    case 'F': case 'f': break;
    default: return buf;
    }
    uint32_t v[2];                                  // (the bits, not loaded as a double: a signalling NaN stays one)
    uint32_t* arg = (uint32_t*)*ap;
    *ap += 8;
    v[0] = arg[0];
    v[1] = arg[1];
    if (prec == -1) prec = 6;
    const uint32_t st[5] = {0xff, e_style, 3, letter, (uint32_t)(conv & 0x5f)};
    watcall_stack(game::_FtoS_addr, 5, st, u(buf), u(v), (uint32_t)prec, 0);
    if (buf[0] == '*') specs[0x16] = '*';           // (the field didn't fit)
    buf[0xff] = 0;
    char* s = buf;
    while (*s == ' ') s++;
    watcall(game::__efg_trim_zeros_addr, u(s), u(specs));
    prec = -1;
    return s;
}

// %g without '#': the zeros at the end of the fraction go, and the point with them if nothing's left
char* efg_trim_zeros_(char* s, const uint8_t* specs) {
    if (specs[0x14] & 1) return s;
    char* exp = s;
    while (*exp && *exp != 'e' && *exp != 'E') exp++;
    char* q = exp - 1;
    if (specs[0x15] == 'G' || specs[0x15] == 'g')
        while (*q == '0') q--;
    if (*q != '.') q++;
    char c;
    do { c = *exp++; *q++ = c; } while (c);
    return q;
}

// The exponent: its sign and at least `want` digits (0: two, or three when it needs them), if they fit in
// `room`; returns how many characters that is (written or not)
int32_t fmt_exponent_(char* out, int32_t e, int32_t want, int32_t room) {
    char sign = '+';
    if (e < 0) { sign = '-'; e = (int32_t)(0u - (uint32_t)e); }   // (INT_MIN stays itself)
    int32_t div, n;
    if (e >= 100) { div = 100; n = 3; }
    else if (e >= 10) { div = 10; n = 2; }
    else { div = 1; n = 1; }
    if (want == 0) want = n == 3 ? 3 : 2;
    int32_t len = want + 1;
    if (len > room) return len;
    if (n > want) return n + 1;
    *out++ = sign;
    while (want > n) { want--; *out++ = '0'; }
    do {
        *out++ = (char)(e / div + '0');
        e %= div;
        div /= 10;
    } while (div);
    return len;
}

// The digits with the point placed: `whole` of them before it (zeros once they run out), then `frac`
// after (the point's own zeros first when `whole` is negative); returns the end
char* fmt_digits_(char* out, const char* digits, int32_t whole, int32_t frac) {
    if (frac == 0 && whole <= 0) {
        *out++ = '0';
        *out++ = '.';
        return out;
    }
    while (whole > 0 && *digits) { *out++ = *digits++; whole--; }
    while (whole > 0) { whole--; *out++ = '0'; }
    *out++ = '.';
    if (frac > 0)
        while (whole != 0) {
            whole++;
            *out++ = '0';
            if (--frac == 0) break;
        }
    if (frac > 0) {
        while (frac != 0 && *digits) { *out++ = *digits++; frac--; }
        while (frac != 0) { frac--; *out++ = '0'; }
    }
    return out;
}

// `len` characters moved to end at `width`, blanks before them; ".5" gains its "0", and so does "-.5"
char* right_justify_(char* buf, int32_t len, int32_t width) {
    if (len == width) return buf;
    const uint8_t second = (uint8_t)buf[1];
    char* from = buf + len;
    char* to = buf + width;
    do { *--to = *--from; width--; } while (from != buf);
    const uint8_t first = (uint8_t)buf[0];
    if (first == '.') {
        width--;
        buf[width] = '0';
    } else if ((first == '+' || first == '-') && second == '.') {
        buf[width] = '0';
        width--;
        buf[width] = buf[0];
    }
    return (char*)watcall(game::memset_addr, u(buf), ' ', (uint32_t)width);
}

// "inf" or "nan" (after a '-' for a negative one) for a double that is either; 1 if it was
uint32_t fmt_inf_nan_(const uint32_t* v, char* out) {
    const uint16_t top = (uint16_t)(v[1] >> 16);
    if ((top & 0x7ff0) != 0x7ff0) return 0;
    char* p = out;
    if (top & 0x8000) { *out = '-'; p = out + 1; }
    const uint32_t mant = (v[0] & 0xffff) | (v[0] >> 16) | (v[1] & 0xffff) | (top & 0xf);
    *(uint32_t*)p = G(uint32_t, mant ? 0x45b5d0 : 0x45b5cc);
    return 1;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(efg_format) { return u(efg_format_((char*)a.eax, (uint32_t*)a.edx, (uint8_t*)a.ebx)); }
ADAPTER(efg_trim_zeros) { return u(efg_trim_zeros_((char*)a.eax, (const uint8_t*)a.edx)); }
ADAPTER(fmt_exponent) { return (uint32_t)fmt_exponent_((char*)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx); }
ADAPTER(fmt_digits) { return u(fmt_digits_((char*)a.eax, (const char*)a.edx, (int32_t)a.ebx, (int32_t)a.ecx)); }
ADAPTER(right_justify) { return u(right_justify_((char*)a.eax, (int32_t)a.edx, (int32_t)a.ebx)); }
ADAPTER(fmt_inf_nan) { return fmt_inf_nan_(a.stack, (char*)a.stack[2]); }
ADAPTER(set_efg_fmt) {
    G(uint32_t, 0x45c9d0) = game::_EFG_Format_addr;
    G(uint32_t, 0x45c9d4) = game::__cnvs2d_addr;
    return a.eax;
}
ADAPTER(no_fp_support) {                            // the hooks' default: printf of a float without the support
    watcall(game::__fatal_runtime_error_addr, 0x45b45c, 1);
    return a.eax;
}

}  // namespace

static int fp_buf256(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, 0x100}; return 1; }
static int fp_efg(const WatcomArgs& a, PortRegion* r, int) {
    r[0] = {(void*)a.eax, 0x100};
    r[1] = {(void*)a.edx, 4};
    r[2] = {(void*)a.ebx, 0x24};
    return 3;
}
static int fp_trim(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, (uint32_t)strlen((char*)a.eax) + 1}; return 1; }
static int fp_justify(const WatcomArgs& a, PortRegion* r, int) {
    int32_t n = (int32_t)a.edx > (int32_t)a.ebx ? (int32_t)a.edx : (int32_t)a.ebx;
    r[0] = {(void*)a.eax, n > 0 ? (uint32_t)n + 1 : 1};
    return 1;
}
static int fp_inf_nan(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.stack[2], 5}; return 1; }

PORT_FN(_EFG_Format, efg_format_in, 0, fp_efg, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(__efg_trim_zeros, efg_trim_zeros_in, 0, fp_trim, 0, 0x53, 0x89, 0xd3, 0x8a, 0x52)
PORT_FN(__fmt_exponent, fmt_exponent_in, 0, fp_buf256, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(__fmt_digits, fmt_digits_in, 0, fp_buf256, 0, 0x56, 0x89, 0xde, 0x85, 0xc9)
PORT_FN(__right_justify, right_justify_in, 0, fp_justify, 0, 0x55, 0x89, 0xe5, 0x51, 0x56)
PORT_FN(__fmt_inf_nan, fmt_inf_nan_in, 12, fp_inf_nan, 0, 0x53, 0x52, 0x83, 0xec, 0x08)
PORT_FN(__setEFGfmt, set_efg_fmt_in, 0, 0, 0, 0x53, 0x52, 0xba, 0x96, 0x40)
// (it ends the program)
PORT_FN(__no_fp_support_loaded, no_fp_support_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x52, 0xba, 0x01, 0x00, 0x00)
