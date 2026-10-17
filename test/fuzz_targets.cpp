// fuzz -- the input generators, one per rewrite. Each fills in arguments and the game state the
// function reads, from the random source, within what the game can produce.
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unordered_map>
#include <unordered_set>
#include "fuzz.h"

// map_cell (rw_map.cpp): any grid up to 20 x 20, any cell values, x/y on and off the grid
static void make_map_cell(Rng& r, FuzzCase& c) {
    int w = r.range(1, 20), h = r.range(1, 20);
    int* cells = (int*)c.buffer(w * h * 4, "the grid", false);
    for (int i = 0; i < w * h; i++) cells[i] = (int)r.next();
    G(int, 0x4648ac) = w;
    G(int, 0x4648b4) = h;
    G(int*, 0x46222c) = cells;
    c.args.eax = (uint32_t)r.range(-3, w + 3);
    c.args.edx = (uint32_t)r.range(-3, h + 3);
    char d[64]; sprintf(d, "(%d,%d) on %dx%d", (int)c.args.eax, (int)c.args.edx, w, h);
    c.describe = d;
}

// ani_frame_info (rw_ani.cpp): a frame table of up to 64 frames, a valid frame number (the error path
// exits the game), each out-pointer null or not; every frame has a bitmap
static void make_ani_frame_info(Rng& r, FuzzCase& c) {
    int n = r.range(1, 64);
    uint8_t* frames = c.buffer(n * 12, "the frames", false);
    for (int i = 0; i < n * 12; i++) frames[i] = (uint8_t)r.next();
    for (int i = 0; i < n; i++) if (!*(uint32_t*)(frames + i * 12 + 8)) *(uint32_t*)(frames + i * 12 + 8) = 1;
    G(int, 0x461b68) = n;
    G(uint8_t*, 0x461b6c) = frames;
    c.args.eax = (uint32_t)r.range(0, n - 1);
    const char* outs[4] = {"*edx", "*ebx", "*ecx", "*stack[0]"};
    uint32_t ptrs[4];
    for (int k = 0; k < 4; k++) {
        if (r.chance(80)) {
            uint8_t* p = c.buffer(4, outs[k]);
            *(uint32_t*)p = r.next();
            ptrs[k] = (uint32_t)p;
        } else {
            ptrs[k] = 0;
        }
    }
    c.args.edx = ptrs[0]; c.args.ebx = ptrs[1]; c.args.ecx = ptrs[2];
    c.stack[0] = ptrs[3];
    c.args.stack = c.stack;
    char d[64]; sprintf(d, "frame %d of %d", (int)c.args.eax, n);
    c.describe = d;
}

// ---- stage 2.1a: the runtime's string, memory and conversion functions -----------------------------
// a random string: letters of both cases, digits, signs, spaces and tabs, bytes above 127
static void rand_string(Rng& r, char* out, int maxlen) {
    static const char pool[] = "aAbBzZmMyY09+- \t\n\r\x01\x7f\x80\xe9\xff_.@[`{";
    int n = r.range(0, maxlen);
    for (int i = 0; i < n; i++) out[i] = r.chance(70) ? pool[r.next() % (sizeof pool - 1)] : (char)(r.next() & 0xff ? r.next() & 0xff : 'x');
    out[n] = 0;
}
// two strings that often share a prefix, so comparisons go deep
static void rand_pair(Rng& r, char* a, char* b, int maxlen) {
    rand_string(r, a, maxlen);
    if (r.chance(60)) {
        strcpy(b, a);
        int n = (int)strlen(b);
        if (n && r.chance(70)) {
            int k = r.range(0, n - 1);
            b[k] = r.chance(50) ? (char)(b[k] ^ 0x20) : (char)r.next();
            if (!b[k]) b[k] = 'q';
        }
        if (r.chance(20)) b[r.range(0, n)] = 0;
    } else {
        rand_string(r, b, maxlen);
    }
}
static void str1(Rng& r, FuzzCase& c, int maxlen = 40) {
    char* s = (char*)c.buffer(maxlen + 80, "the string");
    rand_string(r, s, maxlen);
    c.args.eax = (uint32_t)s;
    c.describe = std::string("\"") + s + "\"";
}
static void str2(Rng& r, FuzzCase& c) {
    char* a = (char*)c.buffer(200, "a");
    char* b = (char*)c.buffer(200, "b");
    rand_pair(r, a, b, 40);
    c.args.eax = (uint32_t)a; c.args.edx = (uint32_t)b;
    c.args.ebx = (uint32_t)r.range(0, 50);
    c.describe = std::string("\"") + a + "\" \"" + b + "\"";
}
static void make_int(Rng& r, FuzzCase& c) {
    int v = r.chance(30) ? r.range(-300, 300) : (int)r.next();
    if (r.chance(5)) v = (int)0x80000000;
    c.args.eax = (uint32_t)v;
    c.describe = std::to_string(v);
}
static void make_atoi(Rng& r, FuzzCase& c) {
    char* s = (char*)c.buffer(80, "the string");
    int n = 0;
    while (r.chance(30)) s[n++] = " \t\n\v\f\r"[r.range(0, 5)];
    if (r.chance(40)) s[n++] = "+-"[r.range(0, 1)];
    int digits = r.range(0, 14);
    for (int i = 0; i < digits; i++) s[n++] = (char)('0' + r.range(0, 9));
    if (r.chance(40)) s[n++] = (char)r.next();
    s[n] = 0;
    c.args.eax = (uint32_t)s;
    c.describe = std::string("\"") + s + "\"";
}
static void make_itoa(Rng& r, FuzzCase& c) {
    make_int(r, c);
    c.args.edx = (uint32_t)c.buffer(40, "the buffer");
    c.args.ebx = (uint32_t)(r.chance(50) ? 10 : r.range(2, 36));
}
static void mem3(Rng& r, FuzzCase& c, bool overlap) {
    uint8_t* buf = c.buffer(256, "the memory");
    for (int i = 0; i < 256; i++) buf[i] = (uint8_t)r.next();
    int n = r.range(0, 90);
    int a = r.range(0, 256 - n - 1), b = overlap && r.chance(60) ? a + r.range(-8, 8) : r.range(0, 256 - n - 1);
    if (b < 0) b = 0;
    if (b > 256 - n - 1) b = 256 - n - 1;
    c.args.eax = (uint32_t)(buf + a); c.args.edx = (uint32_t)(buf + b); c.args.ebx = (uint32_t)n;
    char d[64]; sprintf(d, "dst +%d, src +%d, %d bytes", a, b, n); c.describe = d;
}
static void make_memcmp(Rng& r, FuzzCase& c) {
    uint8_t* a = c.buffer(100, "a");
    uint8_t* b = c.buffer(100, "b");
    for (int i = 0; i < 100; i++) a[i] = b[i] = (uint8_t)r.next();
    if (r.chance(70)) b[r.range(0, 99)] = (uint8_t)r.next();
    c.args.eax = (uint32_t)a; c.args.edx = (uint32_t)b; c.args.ebx = (uint32_t)r.range(0, 100);
}
static void make_memset(Rng& r, FuzzCase& c) {
    uint8_t* buf = c.buffer(200, "the memory");
    int n = r.range(0, 120), at = r.range(0, 200 - n);
    c.args.eax = (uint32_t)(buf + at); c.args.edx = r.next(); c.args.ebx = (uint32_t)n;
}
static void make_strcat(Rng& r, FuzzCase& c) {
    char* a = (char*)c.buffer(200, "dst");
    char* b = (char*)c.buffer(80, "src");
    rand_string(r, a, 40); rand_string(r, b, 40);
    c.args.eax = (uint32_t)a; c.args.edx = (uint32_t)b;
}
static void make_strcpy(Rng& r, FuzzCase& c) { make_strcat(r, c); }
static void make_strncpy(Rng& r, FuzzCase& c) { make_strcat(r, c); c.args.ebx = (uint32_t)r.range(0, 60); }
static void make_strchr(Rng& r, FuzzCase& c) {
    str1(r, c);
    const char* s = (const char*)c.args.eax;
    int n = (int)strlen(s);
    c.args.edx = r.chance(60) && n ? (uint8_t)s[r.range(0, n - 1)] | (r.next() & 0xffffff00) : (r.chance(20) ? 0 : r.next());
}
static void make_strstr(Rng& r, FuzzCase& c) {
    char* h = (char*)c.buffer(100, "haystack");
    char* n = (char*)c.buffer(60, "needle");
    rand_string(r, h, 40);
    int hl = (int)strlen(h);
    if (hl && r.chance(60)) { int a = r.range(0, hl - 1), l = r.range(0, hl - a); memcpy(n, h + a, l); n[l] = 0; if (r.chance(20) && l) n[l - 1] ^= 1; }
    else rand_string(r, n, 4);
    c.args.eax = (uint32_t)h; c.args.edx = (uint32_t)n;
}
static void make_char(Rng& r, FuzzCase& c) { c.args.eax = r.chance(70) ? (uint32_t)r.range(0, 255) : r.next(); }

// qsort: elements of 1-12 bytes, sometimes misaligned (all three swap modes), up to 80 of them, and a
// comparison that looks at one byte (many ties) -- a Watcom-convention function, like the game's
static uint32_t g_cmp_byte;
static uint32_t __cdecl fuzz_cmp_in(const WatcomArgs& a) {
    int x = ((const uint8_t*)a.eax)[g_cmp_byte] & 7, y = ((const uint8_t*)a.edx)[g_cmp_byte] & 7;
    return (uint32_t)(x - y);
}
WATCOM_ENTRY(fuzz_cmp_thunk, fuzz_cmp_in, 0)
static void make_qsort(Rng& r, FuzzCase& c) {
    uint32_t size = r.chance(40) ? 4 : (uint32_t)r.range(1, 12);
    uint32_t n = (uint32_t)(r.chance(30) ? r.range(0, 16) : r.range(0, 80));
    uint8_t* buf = c.buffer(n * size + 8, "the array");
    uint32_t off = r.chance(70) ? 0 : (uint32_t)r.range(1, 3);
    c.regions.back().p = buf + off;
    c.regions.back().n = n * size;
    for (uint32_t i = 0; i < n * size; i++) buf[off + i] = (uint8_t)r.next();
    g_cmp_byte = r.next() % size;
    c.args.eax = (uint32_t)(buf + off); c.args.edx = n; c.args.ebx = size; c.args.ecx = (uint32_t)fuzz_cmp_thunk;
    char d[64]; sprintf(d, "%u x %u bytes at +%u", n, size, off); c.describe = d;
}

// ---- stage 2.1b: the printf family ------------------------------------------------------------------
// A random format with arguments to match: 1-4 conversions with any flags, widths and precisions
// (numbers or *), modifiers, the whole conversion set weighted to what the game uses, literal text
// between, now and then an unknown conversion letter.
static double rand_double(Rng& r) {
    switch (r.range(0, 8)) {
    case 0: return (double)r.range(-1000, 1000);
    case 1: return r.range(-100000, 100000) / 1000.0;
    case 2: return (double)(int)r.next() / (double)(r.next() | 1);
    case 3: return (r.next() / 4294967296.0) * 1e20 * (r.chance(50) ? 1 : -1);
    case 4: return (r.next() / 4294967296.0) * 1e-6;
    case 5: return r.chance(50) ? 0.0 : -0.0;
    case 6: return 0.5 + r.range(-3, 3);              // halfway cases
    case 7: {                                         // what doesn't fit: huge, tiny, infinite, not a number
        static const double odd[] = {1e300, -1e300, 1e-300, 1.7976931348623157e308, 4.9e-324};
        int k = r.range(0, 6);
        if (k < 5) return odd[k];
        uint64_t bits = k == 5 ? 0x7ff0000000000000ull : 0x7ff8000000000001ull;
        if (r.chance(50)) bits |= 1ull << 63;
        double d;
        memcpy(&d, &bits, 8);
        return d;
    }
    default: return r.range(0, 99999) / 100.0 + 0.005;
    }
}
static uint32_t rand_arg_int(Rng& r) {
    switch (r.range(0, 4)) {
    case 0: return (uint32_t)r.range(-20, 20);
    case 1: return (uint32_t)r.range(0, 70000);
    case 2: return 0x80000000u;
    default: return r.next();
    }
}
static void build_format(Rng& r, FuzzCase& c, std::string& fmt, std::vector<uint32_t>& args) {
    static const char convs[] = "ssssuuuudddiioxxXXccpneEfgG%S";   // (S: a counted string, its first byte the length)
    int nspec = r.range(1, 4);
    for (int k = 0; k < nspec; k++) {
        if (r.chance(60)) fmt += "ab:"[r.range(0, 2)];
        fmt += '%';
        while (r.chance(25)) fmt += "-+ #0"[r.range(0, 4)];
        if (r.chance(15)) { fmt += '*'; args.push_back((uint32_t)r.range(-30, 30)); }
        else if (r.chance(45)) fmt += std::to_string(r.range(0, 25));
        if (r.chance(30)) {
            fmt += '.';
            if (r.chance(15)) { fmt += '*'; args.push_back((uint32_t)r.range(-5, 20)); }
            else if (r.chance(85)) fmt += std::to_string(r.range(0, 20));
        }
        char mod = r.chance(20) ? "hlLNF"[r.range(0, 4)] : 0;
        char conv = r.chance(3) ? "ykqZ"[r.range(0, 3)] : convs[r.next() % (sizeof convs - 1)];
        if (conv == 's' && (mod == 'l' || mod == 'F')) mod = 0;   // %ls, %Fs: out of scope (not used)
        if (mod == 'h' && strchr("eEgG", conv)) mod = 0;           // the original faults on %he/%hg
        if (mod) fmt += mod;
        if (mod && r.chance(10)) {                 // two modifiers: Watcom takes the second as the conversion
            fmt += "hlLN"[r.range(0, 3)];           // (unknown: printed, no argument) and the rest as text
            if (conv != '%') fmt += conv;            // (a '%' here would start a spec with the next one's)
            continue;
        }
        fmt += conv;
        switch (conv) {
        case 's': {
            if (r.chance(10)) { args.push_back(0); break; }
            char* s = (char*)c.buffer(64, "a string", false);
            rand_string(r, s, 40);
            args.push_back((uint32_t)s);
            break;
        }
        case 'S': {                                // a counted string: its length first (a word with l)
            uint8_t* s = c.buffer(300, "a counted string", false);
            for (int i = 0; i < 300; i++) s[i] = (uint8_t)r.range('a', 'z');
            s[0] = (uint8_t)r.range(0, 60);
            s[1] = mod == 'l' ? 0 : s[1];
            args.push_back((uint32_t)s);
            break;
        }
        case 'n': args.push_back((uint32_t)c.buffer(4, "%n's int")); break;
        case 'e': case 'E': case 'f': case 'g': case 'G': {
            if (mod == 'h') { args.push_back(rand_arg_int(r)); break; }   // %hf: a 16.16 fixed-point long
            double d = rand_double(r);
            uint32_t w[2];
            memcpy(w, &d, 8);
            args.push_back(w[0]); args.push_back(w[1]);
            break;
        }
        case '%': case 'y': case 'k': case 'q': case 'Z': break;   // these take no argument
        default:
            args.push_back(rand_arg_int(r));
            if (conv == 'p' && mod == 'F') args.push_back(rand_arg_int(r));   // %Fp: offset, then segment
        }
    }
    if (r.chance(30)) fmt += "!";
}
static void make_sprintf(Rng& r, FuzzCase& c) {
    std::string fmt;
    std::vector<uint32_t> args;
    build_format(r, c, fmt, args);
    char* f = (char*)c.buffer(fmt.size() + 1, "the format", false);
    memcpy(f, fmt.c_str(), fmt.size() + 1);
    uint8_t* out = c.buffer(4096, "the output");
    memset(out, 0xcc, 4096);
    c.stack[0] = (uint32_t)out;
    c.stack[1] = (uint32_t)f;
    for (size_t i = 0; i < args.size() && i < 30; i++) c.stack[2 + i] = args[i];
    c.args.stack = c.stack;
    c.describe = "\"" + fmt + "\"";
}
static void make_vsprintf(Rng& r, FuzzCase& c) {
    make_sprintf(r, c);
    uint32_t* va = (uint32_t*)c.buffer(4, "the va_list");
    *va = (uint32_t)(c.stack + 2);
    c.args.eax = c.stack[0];
    c.args.edx = c.stack[1];
    c.args.ebx = (uint32_t)va;
}

// sscanf: input text from what numbers, strings and sets are made of, and a format of 1-5 fields
static void make_sscanf(Rng& r, FuzzCase& c) {
    static const char alpha[] = "0123456789000111+-xX.eE  \t\nabcfAF:%[]^zq";
    // half the time the input is made field by field to suit the format, so scans get past the first
    bool fitted = r.chance(50);
    std::string text;
    auto digits = [&](const char* set, int lo, int hi) { for (int i = r.range(lo, hi); i > 0; i--) text += set[r.next() % strlen(set)]; };
    std::string fmt;
    std::vector<uint32_t> args;
    int nspec = r.range(1, 5);
    for (int k = 0; k < nspec; k++) {
        if (r.chance(25)) { char w = " \t"[r.range(0, 1)]; fmt += w; text += w; }
        if (r.chance(15)) { char l = "x:.-"[r.range(0, 3)]; fmt += l; if (!r.chance(10)) text += l; }
        fmt += '%';
        bool assign = !r.chance(15);
        if (!assign) fmt += '*';
        if (r.chance(30)) fmt += std::to_string(r.range(0, 12));
        if (r.chance(5)) fmt += 'N';
        if (r.chance(25)) fmt += "hlLw"[r.range(0, 3)];
        char conv = "ddddiiiioouuxxXpccss[[nnneEfgG%y"[r.next() % 32];
        fmt += conv;
        std::string set;
        if (conv == '[') {
            if (r.chance(30)) fmt += '^';
            if (r.chance(15)) set += "]^"[r.range(0, 1)];
            for (int i = r.range(1, 4); i > 0; i--) set += alpha[r.next() % 24];
            fmt += set;
            if (r.chance(90)) fmt += ']';
        }
        if (assign && conv != '%' && conv != 'y') args.push_back((uint32_t)c.buffer(128, "a field"));
        if (r.chance(30)) text += "  \t"[r.range(0, 2)];
        if (r.chance(20)) text += "+-"[r.range(0, 1)];
        switch (conv) {
        case 'd': case 'u': digits("0123456789", 0, 7); break;
        case 'i': {
            int form = r.range(0, 2);
            if (form == 1) { text += r.chance(50) ? "0x" : "0X"; digits("0123456789abcdefABCDEFg", 0, 6); }
            else if (form == 2) { text += '0'; digits("012345678", 0, 6); }
            else digits("0123456789", 1, 7);
            break;
        }
        case 'o': digits("0123456789", 0, 7); break;
        case 'x': case 'X': case 'p':
            if (r.chance(40)) text += r.chance(50) ? "0x" : "0X";
            digits("0123456789abcdefABCDEFxg", 0, 8);
            break;
        case 'e': case 'E': case 'f': case 'g': case 'G':
            digits("0123456789", 0, 5);
            if (r.chance(70)) { text += '.'; digits("0123456789", 0, 6); }
            if (r.chance(30)) { text += "eE"[r.range(0, 1)]; if (r.chance(50)) text += "+-"[r.range(0, 1)]; digits("0123456789", 0, 3); }
            break;
        case 's': case 'c': digits("abcqz019.-x]^", 1, 8); break;
        case '[': if (!set.empty()) digits(set.c_str(), 0, 6); digits("abcq01", 0, 2); break;
        case '%': if (r.chance(85)) text += '%'; break;
        }
    }
    char* in = (char*)c.buffer(80, "the input", false);
    if (!fitted) {
        text.clear();
        for (int i = r.range(0, 40); i > 0; i--) text += alpha[r.next() % (sizeof alpha - 1)];
    } else if (r.chance(20) && !text.empty()) text.resize(r.range(0, (int)text.size() - 1));   // cut short
    if (text.size() > 79) text.resize(79);
    memcpy(in, text.c_str(), text.size() + 1);
    for (auto& k : c.keep) if (k.size() == 128 + 16) memset(k.data(), 0xcc, k.size());
    char* f = (char*)c.buffer(fmt.size() + 1, "the format", false);
    memcpy(f, fmt.c_str(), fmt.size() + 1);
    c.stack[0] = (uint32_t)in;
    c.stack[1] = (uint32_t)f;
    for (size_t i = 0; i < args.size() && i < 30; i++) c.stack[2 + i] = args[i];
    c.args.stack = c.stack;
    c.describe = "\"" + std::string(in) + "\" with \"" + fmt + "\"";
}
static void make_vsscanf(Rng& r, FuzzCase& c) {
    make_sscanf(r, c);
    uint32_t* va = (uint32_t*)c.buffer(4, "the va_list");
    *va = (uint32_t)(c.stack + 2);
    c.args.eax = c.stack[0];
    c.args.edx = c.stack[1];
    c.args.ebx = (uint32_t)va;
}
// __scnf and its helpers on the game's own source record (the string source sscanf builds); a helper gets
// the record as the original get_opt leaves it for a random option string
static uint32_t* scnf_record(FuzzCase& c, const char* text) {
    uint32_t* s = (uint32_t*)c.buffer(0x14, "the record");
    s[0] = 0x4467da;                                // __sscanf_cget_string
    s[1] = 0x446803;                                // (its uncget)
    s[2] = (uint32_t)text;
    s[3] = 0;
    s[4] = 0;
    return s;
}
static void make_scnf(Rng& r, FuzzCase& c) {
    make_vsscanf(r, c);
    uint32_t* s = scnf_record(c, (const char*)c.args.eax);
    c.args.eax = (uint32_t)s;
}
static void make_scnf_helper(Rng& r, FuzzCase& c) {   // EAX record, EDX &va, EBX base, ECX signed
    make_vsscanf(r, c);
    uint32_t* s = scnf_record(c, (const char*)c.args.eax);
    static const char* opts[] = {"", "*", "3", "12", "0", "h", "l", "L", "N", "w", "*2l", "5h", "1", "40"};
    char* o = (char*)c.buffer(8, "the options", false);
    strcpy(o, opts[r.range(0, 13)]);
    fuzz_original("__scnf_get_opt", (uint32_t)o, (uint32_t)s);
    if (r.chance(10)) s[4] |= 2;                    // the source already out
    static const uint32_t bases[] = {0, 8, 10, 16};
    uint32_t va = c.args.ebx;
    c.args = {(uint32_t)s, va, bases[r.range(0, 3)], (uint32_t)r.range(0, 1), c.stack};
}
static void make_scnf_get_opt(Rng& r, FuzzCase& c) {
    make_scnf_helper(r, c);
    char* o = (char*)c.buffer(12, "the options", false);
    static const char* opts[] = {"d", "*d", "12s", "0c", "hd", "ld", "Lf", "Nd", "Fd", "wd", "*12lx", "5hn", "999d", "h"};
    strcpy(o, opts[r.range(0, 13)]);
    c.args.edx = c.args.eax;
    c.args.eax = (uint32_t)o;
}
static void make_scnf_uncget(Rng& r, FuzzCase& c) {
    make_scnf_helper(r, c);
    c.args.edx = c.args.eax;
    c.args.eax = (uint32_t)r.range(-1, 255);
}
static void make_scnf_report(Rng& r, FuzzCase& c) {
    make_scnf_helper(r, c);
    uint32_t* va = (uint32_t*)c.args.edx;
    uint8_t* out = c.buffer(8, "the count");
    memset(out, 0xcc, 8);
    *(uint32_t*)(*va) = (uint32_t)out;
    c.args.ebx = (uint32_t)r.range(0, 70000);
}
static void make_scnf_makelist(Rng& r, FuzzCase& c) {
    char* f = (char*)c.buffer(12, "the set", false);
    static const char alpha[] = "abc]^0123-";
    int n = r.range(0, 8);
    for (int i = 0; i < n; i++) f[i] = alpha[r.next() % (sizeof alpha - 1)];
    f[n] = 0;
    uint8_t* set = c.buffer(32, "the bits");
    memset(set, 0xcc, 32);
    c.args = {(uint32_t)f, (uint32_t)set, 0, 0, c.stack};
    c.describe = std::string("[") + f;
}
static void make_scnf_arb(Rng& r, FuzzCase& c) {
    make_scnf_helper(r, c);
    char* f = (char*)c.buffer(12, "the set", false);
    static const char alpha[] = "abc]^0123 x";
    int n = r.range(0, 8);
    for (int i = 0; i < n; i++) f[i] = alpha[r.next() % (sizeof alpha - 1)];
    f[n] = 0;
    uint32_t* fp = (uint32_t*)c.buffer(4, "the format pointer");
    *fp = (uint32_t)f;
    c.args.ebx = (uint32_t)fp;
}
static void make_scnf_radix(Rng& r, FuzzCase& c) {
    c.args = {(uint32_t)r.range(-2, 300), 0, 0, 0, c.stack};
    c.describe = "radix";
}
static void make_scnf_record_only(Rng& r, FuzzCase& c) {   // cget, chktrunc, scan_white, cget_string
    make_scnf_helper(r, c);
}

// ---- the heap -----------------------------------------------------------------------------------------
// Each case starts from an empty heap (and empty made-up OS memory), runs up to 120 random calls of the
// *original* malloc/free/realloc/_expand/_heapshrink to build a heap, then the target call once.
static std::vector<uint32_t> g_live;

static uint32_t heap_size(Rng& r) {
    int k = r.range(0, 99);
    if (k < 60) return (uint32_t)r.range(1, 64);
    if (k < 85) return (uint32_t)r.range(65, 2000);
    if (k < 98) return (uint32_t)r.range(2001, 40000);
    static const uint32_t odd[] = {0, 0xffffffd4, 0xffffffd5, 0xffffffff, 0x7fffffff, 0x200000};
    return odd[r.range(0, 5)];
}
static uint32_t heap_pick(Rng& r, bool remove) {
    if (g_live.empty() || r.chance(3)) return 0;
    size_t i = r.next() % g_live.size();
    uint32_t p = g_live[i];
    if (remove) { g_live[i] = g_live.back(); g_live.pop_back(); }
    return p;
}
static uint32_t g_vm_slots_next = 64;                     // the next case's arena (a generator asks before its setup)
static void heap_setup(Rng& r, FuzzCase& c) {
    fuzz_vm_set_slots(g_vm_slots_next);
    g_vm_slots_next = 64;
    fuzz_vm_reset();
    // the thread's data (errno at +4, _doserrno +8, the random state +0xc, gmtime's tm +0x14): the
    // startup that would allocate it never ran in this image
    uint8_t* td = c.buffer(0x100, "the thread data");
    memset(td, 0, 0x100);
    G(uint32_t, 0x4a5e28) = (uint32_t)td;
    G(uint32_t, 0x45cc68) = 0;
    G(uint32_t, 0x45cc6c) = 0;
    G(uint32_t, 0x45cc70) = 0;
    G(uint32_t, 0x4a6068) = 0;
    G(uint16_t, 0x4a6070) = 0;
    G(uint32_t, 0x45cd24) = 1;
    G(uint32_t, 0x45c924) = 0;
    static const uint32_t blk[] = {0x1000, 0x2001, 0x8000, 0x8000};   // (0x2001: _amblksiz is used even)
    G(uint32_t, 0x45ca44) = blk[r.range(0, 3)];
    g_live.clear();
    // A block that stays, as the game always has some: Watcom's _heapshrink, releasing the only heap
    // while it's malloc's rover, leaves the rover on it (it falls back to the list head -- the same heap),
    // and the next malloc reads the freed region.
    fuzz_original("malloc", (uint32_t)r.range(1, 64));
    for (int ops = r.range(0, 120); ops > 0; ops--) {
        int k = r.range(0, 99);
        if (k < 55) {
            uint32_t p = fuzz_original("malloc", heap_size(r));
            if (p) g_live.push_back(p);
        } else if (k < 85) {
            fuzz_original("free", heap_pick(r, true));
        } else if (k < 95) {
            uint32_t p = heap_pick(r, true);
            uint32_t size = heap_size(r) & 0xffff;
            uint32_t q = fuzz_original("realloc", p, size);
            if (q) g_live.push_back(q); else if (p && size) g_live.push_back(p);   // (size 0 freed it)
        } else if (k < 98) {
            uint32_t p = heap_pick(r, false);
            if (p) fuzz_original("_expand", p, heap_size(r) & 0xffff);
        } else fuzz_original("_heapshrink");
    }
    fuzz_vm_regions(c);
    c.args.stack = c.stack;
}
static void make_malloc(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    c.args.eax = heap_size(r);
    c.describe = "malloc(" + std::to_string(c.args.eax) + ") with " + std::to_string(g_live.size()) + " blocks";
}
static void make_free(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    c.args.eax = heap_pick(r, false);
    c.describe = "free, " + std::to_string(g_live.size()) + " blocks";
}
static void make_realloc(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    c.args.eax = heap_pick(r, false);
    c.args.edx = heap_size(r);
    c.describe = "realloc(" + std::to_string(c.args.edx) + "), " + std::to_string(g_live.size()) + " blocks";
}
static void make_calloc(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    c.args.eax = r.chance(5) ? r.next() : (uint32_t)r.range(0, 20);
    c.args.edx = r.chance(5) ? r.next() : (uint32_t)r.range(0, 300);
    c.describe = "calloc(" + std::to_string(c.args.eax) + ", " + std::to_string(c.args.edx) + ")";
}
static void make_msize(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    c.args.eax = heap_pick(r, false);
    if (!c.args.eax) c.args.eax = fuzz_original("malloc", 10);
    c.describe = "_msize";
}
static void make_expand(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    c.args.eax = heap_pick(r, false);
    if (!c.args.eax) c.args.eax = fuzz_original("malloc", heap_size(r) & 0xfff);
    c.args.edx = heap_size(r);
    c.describe = "_expand(" + std::to_string(c.args.edx) + "), " + std::to_string(g_live.size()) + " blocks";
}
static void make_heapshrink(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    c.describe = "_heapshrink, " + std::to_string(g_live.size()) + " blocks";
}
static void make_heapenable(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    c.args.eax = r.chance(80) ? (uint32_t)r.range(0, 1) : r.next();
    c.describe = "_heapenable";
}

// ---- memory.c: blocks with a size header, a running total, procs and an error callback ---------------
// On top of a random heap: up to 40 mem_malloc'd blocks (originals), the total sometimes knocked off so
// the "went negative" check fires (it prints and exits: the original reaches an import, skipped).
static std::vector<uint32_t> g_mlive;
static uint32_t g_file;

static void mem_setup(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    char* file = (char*)c.buffer(16, "the file name", false);
    strcpy(file, "bm.c");
    g_file = (uint32_t)file;
    G(uint32_t, 0x45bd5c) = r.chance(80) ? 0x418225 : 0;    // the print callback (default, or none)
    G(uint32_t, 0x45bd60) = 0;
    G(uint32_t, 0x45bd64) = 0x41831f;
    G(uint32_t, 0x45bd68) = 0x418347;
    G(uint32_t, 0x45bd6c) = 0x418373;
    g_mlive.clear();
    g_mlive.push_back(fuzz_original("mem_malloc", (uint32_t)r.range(1, 100), g_file, 1));   // always one
    for (int ops = r.range(0, 40); ops > 0; ops--) {
        if (!g_mlive.empty() && r.chance(30)) {
            size_t i = r.next() % g_mlive.size();
            fuzz_original("mem_free", g_mlive[i], g_file, 7);
            g_mlive[i] = g_mlive.back();
            g_mlive.pop_back();
        } else g_mlive.push_back(fuzz_original("mem_malloc", heap_size(r) & 0x3fff, g_file, (uint32_t)r.range(1, 900)));
    }
    if (r.chance(10)) G(uint32_t, 0x45bd60) = r.next() % 2 ? r.next() : 0;
}
static uint32_t mem_pick(Rng& r) { return g_mlive.empty() ? 0 : g_mlive[r.next() % g_mlive.size()]; }
static uint32_t mem_size(Rng& r) { return r.chance(3) ? r.next() : heap_size(r) & 0x7fff; }

static void make_mem_malloc(Rng& r, FuzzCase& c) {
    mem_setup(r, c);
    c.args = {mem_size(r), g_file, (uint32_t)r.range(0, 999), 0, c.stack};
    c.describe = "mem_malloc(" + std::to_string(c.args.eax) + ")";
}
static void make_mem_internal_malloc(Rng& r, FuzzCase& c) {
    make_mem_malloc(r, c);
    c.describe = "mem_internal_malloc(" + std::to_string(c.args.eax) + ")";
}
static void make_mem_calloc(Rng& r, FuzzCase& c) {
    mem_setup(r, c);
    c.args = {r.chance(5) ? r.next() : (uint32_t)r.range(0, 30), r.chance(5) ? r.next() : (uint32_t)r.range(0, 300),
              g_file, (uint32_t)r.range(0, 999), c.stack};
    c.describe = "mem_calloc(" + std::to_string(c.args.eax) + ", " + std::to_string(c.args.edx) + ")";
}
static void make_mem_realloc(Rng& r, FuzzCase& c) {
    mem_setup(r, c);
    c.args = {mem_pick(r), mem_size(r), g_file, (uint32_t)r.range(0, 999), c.stack};
    c.describe = "mem_realloc(" + std::to_string(c.args.edx) + ")";
}
static void make_mem_free(Rng& r, FuzzCase& c) {
    mem_setup(r, c);
    c.args = {r.chance(5) ? 0 : mem_pick(r), g_file, (uint32_t)r.range(0, 999), 0, c.stack};
    c.describe = "mem_free";
}
static void make_mem_strdup(Rng& r, FuzzCase& c) {
    mem_setup(r, c);
    char* s = (char*)c.buffer(300, "the string", false);
    rand_string(r, s, r.range(0, 250));
    c.args = {(uint32_t)s, g_file, (uint32_t)r.range(0, 999), 0, c.stack};
    c.describe = "mem_strdup";
}
static void make_mem_check_total(Rng& r, FuzzCase& c) {
    mem_setup(r, c);
    c.args = {r.chance(30) ? (uint32_t)r.range(-3, 3) : r.chance(50) ? r.next() : (uint32_t)r.range(-5, 100000), 0, 0, 0, c.stack};
    c.describe = "mem_check_total";
}
static void make_mem_any(Rng& r, FuzzCase& c) {      // the setters, the getter, the stubs, the default procs
    mem_setup(r, c);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
    c.describe = "registers";
}
static void make_mem_default_malloc(Rng& r, FuzzCase& c) {
    mem_setup(r, c);
    c.args = {mem_size(r), 0, 0, 0, c.stack};
    c.describe = "mem_default_malloc(" + std::to_string(c.args.eax) + ")";
}
static void make_mem_default_realloc(Rng& r, FuzzCase& c) {
    mem_setup(r, c);
    uint32_t p = mem_pick(r);
    c.args = {p ? p - 4 : 0, mem_size(r), 0, 0, c.stack};
    c.describe = "mem_default_realloc(" + std::to_string(c.args.edx) + ")";
}
static void make_mem_default_free(Rng& r, FuzzCase& c) {
    mem_setup(r, c);
    uint32_t p = mem_pick(r);
    c.args = {p ? p - 4 : 0, 0, 0, 0, c.stack};
    c.describe = "mem_default_free";
}
static void make_mem_print_error(Rng& r, FuzzCase& c) {
    mem_setup(r, c);
    G(uint32_t, 0x45bd5c) = 0;                       // (with the callback it prints: an import)
    char* f = (char*)c.buffer(64, "the format", false);
    strcpy(f, r.chance(50) ? "%s: %d\n" : "plain");
    c.stack[0] = (uint32_t)f;
    c.stack[1] = g_file;
    c.stack[2] = r.next();
    c.args.stack = c.stack;
    c.describe = "mem_print_error";
}

// ---- low-level I/O: made-up files, the runtime's handle tables ---------------------------------------
// A random heap, fresh made-up files, the POSIX handle table built by the original __initPOSIXHandles,
// the I/O modes as the image starts them, then up to 6 files opened by the original sopen with random
// modes (the fds that worked are kept).
static std::vector<uint32_t> g_fds;
static const char* const k_io_names[] = {"a.txt", "B.DAT", "scheme.sch", "c", "new.txt", "A.TXT", "missing"};

static uint32_t io_open_mode(Rng& r) {
    uint32_t m = (uint32_t)r.range(0, 2);
    if (r.chance(5)) m = 3;
    if (r.chance(20)) m |= 0x10;
    if (r.chance(40)) m |= 0x20;
    if (r.chance(20)) m |= 0x40;
    if (r.chance(35)) m |= 0x100;
    if (r.chance(35)) m |= 0x200;
    if (r.chance(10)) m |= 0x400;
    return m;
}
static uint32_t io_open(Rng& r, FuzzCase& c, bool original, uint32_t* stack) {
    char* name = (char*)c.buffer(16, "a name", false);
    strcpy(name, k_io_names[r.range(0, 6)]);
    static const uint32_t shares[] = {0, 0x10, 0x20, 0x30, 0x40};
    static const uint32_t perms[] = {0, 0x80, 0x100, 0x180};
    stack[0] = (uint32_t)name;
    stack[1] = io_open_mode(r);
    stack[2] = shares[r.range(0, 4)];
    stack[3] = perms[r.range(0, 3)];
    return original ? fuzz_original_cdecl("sopen", 4, stack) : 0;
}
static bool g_io_plain;                                   // the next io_setup: no files left open, no full table
static void io_setup(Rng& r, FuzzCase& c) {
    const bool plain = g_io_plain;
    g_io_plain = false;
    heap_setup(r, c);
    fuzz_fs_reset(r);
    fuzz_fs_regions(c);
    static const uint32_t modes[20] = {1, 2, 2, 3, 2};
    memcpy((void*)0x45c9e8, modes, sizeof modes);
    G(uint32_t, 0x45ca38) = 0x45c9e8;
    G(uint32_t, 0x45cc5d) = r.chance(80) ? 0x100 : 0x200;   // _fmode
    G(uint32_t, 0x45cc7c) = r.chance(80) ? 0 : 0x80;        // umask
    fuzz_original("__initPOSIXHandles");
    g_fds.clear();
    for (int k = plain ? 0 : r.range(0, 6); k > 0; k--) {
        uint32_t st[4];
        uint32_t fd = io_open(r, c, true, st);
        if (fd != 0xffffffff) {
            g_fds.push_back(fd);
            if (r.chance(35)) fuzz_original("lseek", fd, (uint32_t)r.range(11000, 12287), 0);   // near the 12 KB end
        }
    }
    if (!plain && r.chance(5)) for (int k = 0; k < 20; k++) fuzz_original("__allocPOSIXHandle", 0x500 + k);   // a full table
}
static uint32_t io_fd(Rng& r) {
    int k = r.range(0, 99);
    if (k < 70 && !g_fds.empty()) return g_fds[r.next() % g_fds.size()];
    if (k < 85) return (uint32_t)r.range(0, 2);
    return (uint32_t)r.range(0, 22);
}
static uint32_t io_count(Rng& r) { return r.chance(10) ? 0 : (uint32_t)r.range(1, r.chance(80) ? 200 : 1500); }

static void make_sopen(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    io_open(r, c, false, c.stack);
    c.args.stack = c.stack;
    c.describe = std::string("sopen(\"") + (char*)c.stack[0] + "\", 0x" + std::to_string(c.stack[1]) + ")";
}
static void make_open(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    io_open(r, c, false, c.stack);
    c.stack[2] = c.stack[3];
    c.args.stack = c.stack;
    c.describe = std::string("open(\"") + (char*)c.stack[0] + "\")";
}
static void make_io_fd(Rng& r, FuzzCase& c) {      // close, __close, tell, filelength, isatty, __GetIOMode, ...
    io_setup(r, c);
    c.args.eax = io_fd(r);
    c.args.stack = c.stack;
    c.describe = "fd " + std::to_string(c.args.eax);
}
static void make_io_read(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    uint32_t n = io_count(r);
    uint8_t* b = c.buffer(n + 16, "the buffer");
    memset(b, 0xcc, n + 16);
    c.args = {io_fd(r), (uint32_t)b, n, 0, c.stack};
    c.describe = "fd " + std::to_string(c.args.eax) + ", " + std::to_string(n) + " bytes";
}
static void make_io_write(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    uint32_t n = r.chance(40) ? (uint32_t)r.range(1000, 2500) : io_count(r);   // (long ones fill the disk)
    uint8_t* b = c.buffer(n + 16, "the data", false);
    for (uint32_t i = 0; i < n; i++) b[i] = r.chance(15) ? '\n' : r.chance(5) ? '\r' : (uint8_t)r.range(' ', 'z');
    c.args = {io_fd(r), (uint32_t)b, n, 0, c.stack};
    c.describe = "fd " + std::to_string(c.args.eax) + ", " + std::to_string(n) + " bytes";
}
static void make_lseek(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    c.args = {io_fd(r), (uint32_t)r.range(-300, 5000), (uint32_t)(r.chance(95) ? r.range(0, 2) : r.range(3, 9)), 0, c.stack};
    c.describe = "lseek";
}
static void make_io_name(Rng& r, FuzzCase& c) {    // remove, access, chdir
    io_setup(r, c);
    char* name = (char*)c.buffer(16, "a name", false);
    strcpy(name, k_io_names[r.range(0, 6)]);
    c.args = {(uint32_t)name, (uint32_t)r.range(0, 7), 0, 0, c.stack};
    c.describe = std::string("\"") + name + "\"";
}
static void make_io_regs(Rng& r, FuzzCase& c) {    // the errno setters, the table helpers
    io_setup(r, c);
    c.args = {r.chance(50) ? (uint32_t)r.range(-2, 300) : r.next(), (uint32_t)r.range(-2, 30), 0, 0, c.stack};
    c.describe = "registers " + std::to_string(c.args.eax) + ", " + std::to_string(c.args.edx);
}
static void make_set_io_mode(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    c.args = {(uint32_t)r.range(0, 19), r.next(), 0, 0, c.stack};
    c.describe = "__SetIOMode";
}
static void make_nt_attr(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    uint8_t* p = c.buffer(8, "the attributes");
    memset(p, 0xcc, 8);
    static const uint32_t v[] = {0, 1, 2, 3, 7, 0x10, 0x20, 0x30, 0x40, 0x41};
    c.args = {v[r.range(0, 9)], (uint32_t)p, (uint32_t)(p + 4), 0, c.stack};
    c.describe = "attr " + std::to_string(c.args.eax);
}

// ---- stdio: streams on the made-up files -------------------------------------------------------------
// On top of io_setup: the static FILEs as the image starts them (stdin/stdout/stderr), empty open and
// free lists, up to 5 streams fopen'd (originals) with random modes, then up to 30 random original calls
// (getc, putc, reads, writes, seeks, ungets, flushes, a close or two) to leave buffers mid-way.
static std::vector<uint32_t> g_streams, g_closed;
static uint8_t g_iob0[0x208];
static const char* const k_modes[] = {"r", "w", "a", "r+", "w+", "a+", "rb", "wb", "ab", "rt", "r+b", "w+b",
                                      "rb+", "wt+", "at+", "rt+", "x", "", "R", "Wb", "a+t", "bw"};

static uint32_t st_pick(Rng& r) {
    int k = r.range(0, 99);
    if (k < 75 && !g_streams.empty()) return g_streams[r.next() % g_streams.size()];
    if (k < 85 && !g_closed.empty()) return g_closed[r.next() % g_closed.size()];
    return 0x45ca54 + 0x1a * r.range(0, 2);
}
static char* st_text(Rng& r, FuzzCase& c, int n) {
    char* s = (char*)c.buffer(n + 1, "a text", false);
    for (int i = 0; i < n; i++) s[i] = r.chance(12) ? '\n' : r.chance(4) ? '\r' : r.chance(2) ? 0x1a : (char)r.range(' ', 'z');
    s[n] = 0;
    return s;
}
static void st_setup(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    static bool saved = false;
    if (!saved) { memcpy(g_iob0, (void*)0x45ca54, sizeof g_iob0); saved = true; }
    memcpy((void*)0x45ca54, g_iob0, sizeof g_iob0);
    G(uint32_t, 0x4a606c) = 0;
    G(uint32_t, 0x4a6064) = 0;
    g_streams.clear();
    g_closed.clear();
    for (int k = r.range(0, 5); k > 0; k--) {
        char* name = (char*)c.buffer(16, "a name", false);
        strcpy(name, k_io_names[r.range(0, 6)]);
        char* mode = (char*)c.buffer(8, "a mode", false);
        strcpy(mode, k_modes[r.range(0, 21)]);
        uint32_t fp = fuzz_original("fopen", (uint32_t)name, (uint32_t)mode);
        if (fp) g_streams.push_back(fp);
    }
    // (C asks for a seek or flush between reading and writing a stream; Watcom's fwrite after an ungetc
    // copies past the buffer's end, so the setup keeps to the rule -- the game does)
    std::vector<std::pair<uint32_t, int>> dir;      // the stream's last direction: 1 read, 2 write
    auto turn = [&](uint32_t fp, int want) {
        for (auto& d : dir)
            if (d.first == fp) {
                if (d.second && d.second != want) fuzz_original("fseek", fp, 0, 1);
                d.second = want;
                return;
            }
        dir.push_back({fp, want});
    };
    for (int k = r.range(0, 30); k > 0 && !g_streams.empty(); k--) {
        uint32_t fp = g_streams[r.next() % g_streams.size()];
        int op = r.range(0, 9);
        if (op == 0 || op == 1 || op == 3 || op == 6) turn(fp, 1);
        if (op == 2 || op == 4) turn(fp, 2);
        if (op == 5 || op == 7) turn(fp, 0);
        switch (op) {
        case 0: case 1: fuzz_original("fgetc", fp); break;
        case 2: fuzz_original("fputc", r.chance(20) ? '\n' : (uint32_t)r.range(' ', 'z'), fp); break;
        case 3: { uint8_t* b = c.buffer(600, "scratch", false); fuzz_original("fread", (uint32_t)b, 1, (uint32_t)r.range(0, 600), fp); break; }
        case 4: { int n = r.range(0, 700); fuzz_original("fwrite", (uint32_t)st_text(r, c, n), 1, (uint32_t)n, fp); break; }
        case 5: fuzz_original("fseek", fp, (uint32_t)r.range(-50, 600), (uint32_t)r.range(0, 2)); break;
        case 6: fuzz_original("ungetc", (uint32_t)r.range('a', 'z'), fp); break;
        case 7: fuzz_original("fflush", fp); break;
        case 8: fuzz_original("ftell", fp); break;
        case 9:
            if (r.chance(30)) {
                fuzz_original("fclose", fp);
                g_closed.push_back(fp);
                g_streams.erase(std::find(g_streams.begin(), g_streams.end(), fp));
            }
            break;
        }
    }
}
static void make_st_fp(Rng& r, FuzzCase& c) {       // one stream in EAX
    st_setup(r, c);
    c.args = {st_pick(r), (uint32_t)r.range(0, 1), 0, 0, c.stack};
    c.describe = "stream";
}
static void make_st_none(Rng& r, FuzzCase& c) {
    st_setup(r, c);
    c.args = {r.chance(70) ? 0xffffffff : r.next() & 0x3fff, 0, 0, 0, c.stack};
    c.describe = "-";
}
static void make_st_open(Rng& r, FuzzCase& c) {     // fopen, _fsopen, __open_flags, freopen
    st_setup(r, c);
    char* name = (char*)c.buffer(16, "a name", false);
    strcpy(name, k_io_names[r.range(0, 6)]);
    char* mode = (char*)c.buffer(8, "a mode", false);
    strcpy(mode, k_modes[r.range(0, 21)]);
    c.args = {(uint32_t)name, (uint32_t)mode, (uint32_t)(r.chance(80) ? 0 : 0x20), 0, c.stack};
    c.describe = std::string("\"") + name + "\" \"" + mode + "\"";
}
static void make_freopen(Rng& r, FuzzCase& c) {
    make_st_open(r, c);
    c.args.ebx = st_pick(r);
}
static void make_open_flags(Rng& r, FuzzCase& c) {
    make_st_open(r, c);
    c.args.eax = c.args.edx;
}
static void make_doopen(Rng& r, FuzzCase& c) {
    make_st_open(r, c);
    const char* mode = (const char*)c.args.edx;
    c.args.edx = (uint8_t)mode[0];
    c.args.ebx = fuzz_original("__open_flags", (uint32_t)mode);
    c.args.ecx = r.chance(80) ? 0 : 0x20;
    c.stack[0] = fuzz_original("__allocfp");
    if (!c.args.ebx || !c.stack[0]) c.stack[0] = fuzz_original("__allocfp"), c.args.ebx = 1;
}
static void make_st_io(Rng& r, FuzzCase& c) {       // fgetc/fputc/ungetc(c, fp)/fputs/fgets/fread/fwrite
    st_setup(r, c);
    uint32_t fp = st_pick(r);
    int n = r.range(0, r.chance(70) ? 100 : r.chance(70) ? 1200 : 12000);   // (past a 4 KB buffer: direct I/O)
    uint8_t* buf = c.buffer(n + 16, "the buffer");
    memset(buf, 0xcc, n + 16);
    char* text = st_text(r, c, n);
    uint32_t size = r.chance(80) ? 1 : (uint32_t)r.range(0, 7);
    c.args = {(uint32_t)r.range(-1, 300), fp, (uint32_t)buf, (uint32_t)text, c.stack};
    c.stack[0] = (uint32_t)n;
    c.stack[1] = size;
    c.describe = std::to_string(n) + " bytes";
}
#define ST_ADAPT(name, ...) static void make_##name(Rng& r, FuzzCase& c) { make_st_io(r, c); uint32_t c0 = c.args.eax, fp = c.args.edx, buf = c.args.ebx, text = c.args.ecx, n = c.stack[0], sz = c.stack[1]; (void)c0; (void)fp; (void)buf; (void)text; (void)n; (void)sz; c.args = {__VA_ARGS__, c.stack}; }
ST_ADAPT(fgetc, fp, 0, 0, 0)
ST_ADAPT(fputc, c0, fp, 0, 0)
static void make_ungetc(Rng& r, FuzzCase& c) {
    make_st_io(r, c);
    uint32_t fp = c.args.edx, ch = c.args.eax;
    const uint8_t* ptr = *(uint8_t**)fp;
    const uint8_t* base = *(uint8_t**)(fp + 8);
    if (r.chance(40) && ptr && base && ptr > base) ch = ptr[-1] + (r.chance(50) ? 256 : 0);   // the byte it would put back
    c.args = {ch, fp, 0, 0, c.stack};
}
ST_ADAPT(fputs, text, fp, 0, 0)
ST_ADAPT(fgets, buf, n, fp, 0)
ST_ADAPT(fread, buf, sz, sz ? n / sz : n, fp)
ST_ADAPT(fwrite, text, sz, sz ? n / sz : n, fp)
static void make_fseek(Rng& r, FuzzCase& c) {
    st_setup(r, c);
    c.args = {st_pick(r), (uint32_t)r.range(-80, 900), (uint32_t)(r.chance(95) ? r.range(0, 2) : 5), 0, c.stack};
    c.describe = "fseek";
}
static void make_fseek_in_buffer(Rng& r, FuzzCase& c) {
    st_setup(r, c);
    c.args = {(uint32_t)r.range(-600, 600), st_pick(r), 0, 0, c.stack};
    c.describe = "in buffer";
}
static void make_mktmp(Rng& r, FuzzCase& c) {
    st_setup(r, c);
    uint8_t* b = c.buffer(16, "the name");
    memset(b, 0xcc, 16);
    c.args = {(uint32_t)b, (uint32_t)r.range(0, 255), 0, 0, c.stack};
    c.describe = "mktmp";
}
static void make_vfprintf(Rng& r, FuzzCase& c) {
    st_setup(r, c);
    std::string fmt;
    std::vector<uint32_t> args;
    build_format(r, c, fmt, args);
    char* f = (char*)c.buffer(fmt.size() + 1, "the format", false);
    memcpy(f, fmt.c_str(), fmt.size() + 1);
    uint32_t* va = (uint32_t*)c.buffer(4 * 34, "the va_list");
    for (size_t i = 0; i < args.size() && i < 30; i++) va[1 + i] = args[i];
    va[0] = (uint32_t)(va + 1);
    c.args = {st_pick(r), (uint32_t)f, (uint32_t)va, 0, c.stack};
    c.stack[0] = c.args.eax;                         // fprintf: fp, fmt, args...
    c.stack[1] = (uint32_t)f;
    for (size_t i = 0; i < args.size() && i < 30; i++) c.stack[2 + i] = args[i];
    c.describe = "\"" + fmt + "\"";
}
static void make_printf(Rng& r, FuzzCase& c) {
    make_vfprintf(r, c);
    for (int i = 0; i < 38; i++) c.stack[i] = c.stack[i + 1];
}
static void make_prtf(Rng& r, FuzzCase& c) {        // __prtf into a sprintf buffer, or a bounded one
    make_vfprintf(r, c);
    uint8_t* out = c.buffer(4096, "the output");
    memset(out, 0xcc, 4096);
    if (r.chance(50)) {
        c.args.eax = (uint32_t)out;                  // dest for __sprintf_putc: the buffer itself
        c.args.ecx = 0x4518bd;
    } else {
        uint32_t* b = (uint32_t*)c.buffer(8, "the bounds");
        b[0] = (uint32_t)out;
        b[1] = (uint32_t)r.range(0, 40);
        c.args.eax = (uint32_t)b;
        c.args.ecx = 0x44e0a0;
    }
    c.args.edx = c.stack[1];
    c.args.ebx = c.args.ebx;
}
static void make_vbprintf(Rng& r, FuzzCase& c) {
    make_vfprintf(r, c);
    uint8_t* out = c.buffer(4096, "the output");
    memset(out, 0xcc, 4096);
    uint32_t va = c.args.ebx;
    c.args = {(uint32_t)out, (uint32_t)r.range(1, 60), c.stack[1], va, c.stack};
}
static void make_putc_cb(Rng& r, FuzzCase& c) {     // __sprintf_putc/__vsprintf_putc/__bprintf_putc(specs, c)
    st_setup(r, c);
    uint32_t* specs = (uint32_t*)c.buffer(0x24, "the specs");
    uint8_t* out = c.buffer(16, "the output");
    uint32_t* b = (uint32_t*)c.buffer(8, "the bounds");
    b[0] = (uint32_t)out;
    b[1] = (uint32_t)r.range(0, 3);
    specs[0] = r.chance(50) ? (uint32_t)out : (uint32_t)b;
    specs[4] = (uint32_t)r.range(0, 4);
    c.args = {(uint32_t)specs, (uint32_t)r.range(0, 255), 0, 0, c.stack};
    c.describe = "putc";
}
static void make_fprtf_putc(Rng& r, FuzzCase& c) {
    st_setup(r, c);
    uint32_t* specs = (uint32_t*)c.buffer(0x24, "the specs");
    specs[0] = st_pick(r);
    specs[4] = (uint32_t)r.range(0, 4);
    c.args = {(uint32_t)specs, (uint32_t)r.range(0, 255), 0, 0, c.stack};
    c.describe = "fprtf putc";
}

// ---- the heap's internals, on the same random heaps -------------------------------------------------
static std::vector<uint32_t> heap_list() {
    std::vector<uint32_t> v;
    for (uint32_t h = G(uint32_t, 0x45cc68); h; h = *(uint32_t*)(h + 8)) v.push_back(h);
    return v;
}
static uint32_t heap_owner(uint32_t p) {
    uint32_t best = 0;
    for (uint32_t h : heap_list()) if (h <= p) best = h;
    return best;
}
static uint16_t ds_selector() {
    uint16_t s;
    __asm mov s, ds
    return s;
}
static void make_mem_allocator(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    auto hs = heap_list();
    c.args.eax = heap_size(r);
    c.args.edx = ds_selector();
    c.args.ebx = hs.empty() ? 0 : hs[r.next() % hs.size()];
    if (!c.args.ebx) c.args.ebx = fuzz_original("malloc", 8), c.args.ebx = heap_owner(c.args.ebx);
    c.describe = "__MemAllocator(" + std::to_string(c.args.eax) + ")";
}
static void make_mem_free_internal(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    uint32_t p = heap_pick(r, false);
    if (!p) p = fuzz_original("malloc", 16);
    c.args = {p, ds_selector(), heap_owner(p), 0, c.stack};
    c.describe = "__MemFree";
}
static void make_link_up(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    typedef void*(__stdcall * VA)(void*, uint32_t, uint32_t, uint32_t);
    uint32_t n = 0x1000 * (uint32_t)r.range(1, 8);
    uint32_t* h = (uint32_t*)((VA)0x457b74)(0, n, 0x1000, 0x40);   // (MEM_COMMIT, PAGE_EXECUTE_READWRITE)
    if (h) *h = n - 4;
    c.args = {(uint32_t)h, 0, 0, 0, c.stack};
    c.describe = "__LinkUpNewMHeap(" + std::to_string(n) + ")";
}
static void make_heap_amount(Rng& r, FuzzCase& c) {   // __ExpandDGROUP, __heap_grow
    heap_setup(r, c);
    c.args = {r.chance(90) ? heap_size(r) : r.next(), 0, 0, 0, c.stack};
    c.describe = "amount " + std::to_string(c.args.eax);
}
static void make_adjust_amount(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    uint32_t* p = (uint32_t*)c.buffer(4, "the amount");
    *p = r.chance(80) ? heap_size(r) : r.next();
    c.args = {(uint32_t)p, 0, 0, 0, c.stack};
    c.describe = "__AdjustAmount(" + std::to_string(*p) + ")";
}
static void make_hm_expand(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    uint32_t p = heap_pick(r, false);
    if (!p) p = fuzz_original("malloc", 16);
    uint32_t* g = (uint32_t*)c.buffer(4, "the growth");
    *g = 0xcccccccc;
    c.args = {ds_selector(), p, heap_size(r), (uint32_t)g, c.stack};
    c.describe = "__HeapManager_expand(" + std::to_string(c.args.ebx) + ")";
}
static void make_heap_pick_heap(Rng& r, FuzzCase& c) {   // __ReleaseMiniHeap, __UnlinkMiniHeap
    heap_setup(r, c);
    auto hs = heap_list();
    c.args = {hs.empty() ? 0 : hs[r.next() % hs.size()], 0, 0, 0, c.stack};
    if (!c.args.eax) c.args.eax = heap_owner(fuzz_original("malloc", 8));
    c.describe = "a heap";
}

// ---- 2.1e helpers ------------------------------------------------------------------------------------
static void make_utoa(Rng& r, FuzzCase& c) {        // utoa, utoa_451060, itoa_4510aa
    uint8_t* b = c.buffer(40, "the digits");
    memset(b, 0xcc, 40);
    uint32_t radix = r.chance(60) ? 10 : r.chance(50) ? 16 : (uint32_t)r.range(2, 36);
    c.args = {r.chance(50) ? r.next() : (uint32_t)r.range(-1000, 1000), (uint32_t)b, radix, 0, c.stack};
    c.describe = "radix " + std::to_string(radix);
}
static void make_one_string(Rng& r, FuzzCase& c) {  // strupr_450d0e
    char* s = (char*)c.buffer(64, "the string");
    rand_string(r, s, 50);
    c.args = {(uint32_t)s, 0, 0, 0, c.stack};
    c.describe = "string";
}
static void make_stpcpy(Rng& r, FuzzCase& c) {
    char* d = (char*)c.buffer(64, "the copy");
    memset(d, 0xcc, 64);
    char* s = (char*)c.buffer(64, "the source", false);
    rand_string(r, s, 50);
    c.args = {(uint32_t)d, (uint32_t)s, 0, 0, c.stack};
    c.describe = "stpcpy";
}
static void make_strdup(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    char* s = (char*)c.buffer(300, "the source", false);
    rand_string(r, s, 250);
    c.args = {(uint32_t)s, 0, 0, 0, c.stack};
    c.describe = "strdup";
}
static void make_strncat(Rng& r, FuzzCase& c) {
    char* d = (char*)c.buffer(128, "the destination");
    memset(d, 0xcc, 128);
    rand_string(r, d, 40);
    char* s = (char*)c.buffer(64, "the source", false);
    rand_string(r, s, 40);
    c.args = {(uint32_t)d, (uint32_t)s, (uint32_t)r.range(0, 60), 0, c.stack};
    c.describe = "strncat";
}
static const char* k_env_names[] = {"PATH", "path", "TEMP", "BMPATH", "COMSPEC", "X", "", "PA"};
static void make_env(Rng& r, FuzzCase& c) {         // getenv, __setenvp
    heap_setup(r, c);
    char* block = (char*)c.buffer(400, "the environment block", false);
    char* p = block;
    for (int k = r.range(0, 6); k > 0; k--) {
        const char* n = k_env_names[r.range(0, 5)];
        p += sprintf(p, "%s=%d", n, r.range(0, 99999)) + 1;
    }
    *p = 0;
    G(uint32_t, 0x45c959) = (uint32_t)block;
    G(uint32_t, 0x45cc74) = 0;
    if (r.chance(70)) fuzz_original("__setenvp");
    char* q = (char*)c.buffer(16, "the name", false);
    strcpy(q, k_env_names[r.range(0, 7)]);
    c.args = {r.chance(5) ? 0 : (uint32_t)q, 0, 0, 0, c.stack};
    c.describe = std::string("getenv(") + q + ")";
}
static void make_bprintf(Rng& r, FuzzCase& c) {
    make_sprintf(r, c);
    uint8_t* out = (uint8_t*)c.stack[0];
    memmove(c.stack + 3, c.stack + 2, 30 * 4);      // buf, size, fmt, args...
    c.stack[2] = c.stack[1];
    c.stack[1] = (uint32_t)r.range(1, 60);
    c.stack[0] = (uint32_t)out;
}
static void make_regs(Rng& r, FuzzCase& c) {        // the trivial ones
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
    c.describe = "registers";
}
static void make_stos(Rng& r, FuzzCase& c) {        // __STOSB (byte count), __STOSD (dword count)
    uint8_t* b = c.buffer(1100, "the memory");
    memset(b, 0xcc, 1100);
    c.args = {(uint32_t)(b + r.range(0, 7) * (r.chance(50) ? 1 : 4)), r.next(), 0, (uint32_t)r.range(0, 250), c.stack};
    c.describe = "fill " + std::to_string(c.args.ecx);
}
static void make_posix_thunk(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    c.args = {r.chance(50) ? io_fd(r) : 0x700 + r.next() % 50, 0, 0, 0, c.stack};
    c.describe = "thunk";
}
static void make_med3(Rng& r, FuzzCase& c) {
    uint8_t* e = c.buffer(3, "the elements", false);
    for (int i = 0; i < 3; i++) e[i] = (uint8_t)r.range(0, 3);
    g_cmp_byte = 0;
    c.args = {(uint32_t)&e[0], (uint32_t)&e[1], (uint32_t)&e[2], (uint32_t)fuzz_cmp_thunk, c.stack};
    c.describe = "med3";
}

// ---- directories on the made-up files --------------------------------------------------------------------
static const char* const k_paths[] = {"*.*", "*.txt", "a*", "?.DAT", "c", "c\\", "dir\\*.dat", "missing*", "", ".",
                                      "scheme.sch", "x/*.*", "b.dat", "*", "*.?", "S*.SCH", "dir/", "c/*.*"};
static char* dir_path(Rng& r, FuzzCase& c) {
    char* p = (char*)c.buffer(32, "a path", false);
    strcpy(p, k_paths[r.range(0, 17)]);
    return p;
}
static uint32_t dir_mask(Rng& r) {
    static const uint32_t m[] = {0xfffffff7, 0xffffffe7, 0x10, 0x20, 0x21, 0xff, 0, 1, 0x80};
    return m[r.range(0, 8)];
}
static std::vector<uint32_t> g_dirs;
static void dir_setup(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    g_dirs.clear();
    for (int k = r.range(0, 3); k > 0; k--) {
        uint32_t d = fuzz_original("opendir", (uint32_t)dir_path(r, c));
        if (!d) continue;
        for (int n = r.range(0, 3); n > 0; n--) fuzz_original("readdir", d);
        g_dirs.push_back(d);
    }
}
static uint32_t dir_pick(Rng& r) { return g_dirs.empty() || r.chance(5) ? 0 : g_dirs[r.next() % g_dirs.size()]; }
static void make_opendir(Rng& r, FuzzCase& c) {     // opendir, __opendir, __opendir_is_dir_path
    dir_setup(r, c);
    c.args = {(uint32_t)dir_path(r, c), dir_mask(r), 0, 0, c.stack};
    c.describe = std::string("\"") + (char*)c.args.eax + "\"";
}
static void make_dir_record(Rng& r, FuzzCase& c) {  // readdir, closedir
    dir_setup(r, c);
    c.args = {dir_pick(r), 0, 0, 0, c.stack};
    c.describe = "a DIR";
}
static void make_find_first(Rng& r, FuzzCase& c) {  // __opendir_find_first, _dos_findfirst
    dir_setup(r, c);
    uint8_t* rec = c.buffer(0x121, "the record");
    memset(rec, 0xcc, 0x121);
    c.args = {(uint32_t)dir_path(r, c), dir_mask(r), (uint32_t)rec, 0, c.stack};
    c.describe = std::string("\"") + (char*)c.args.eax + "\"";
}
static void make_find_t(Rng& r, FuzzCase& c) {      // _dos_findnext, _dos_findclose
    dir_setup(r, c);
    uint8_t* rec = c.buffer(0x121, "the record");
    memset(rec, 0xcc, 0x121);
    fuzz_original("_dos_findfirst", (uint32_t)dir_path(r, c), dir_mask(r), (uint32_t)rec);
    for (int n = r.range(0, 2); n > 0; n--) fuzz_original("_dos_findnext", (uint32_t)rec);
    c.args = {(uint32_t)rec, 0, 0, 0, c.stack};
    c.describe = "a find_t";
}
static uint8_t* find_data(Rng& r, FuzzCase& c, uint32_t* handle) {
    uint8_t* fd = c.buffer(0x140, "the find data");
    memset(fd, 0, 0x140);
    typedef uint32_t(__stdcall * FF)(const char*, void*);
    *handle = ((FF)0x457dde)(dir_path(r, c), fd);    // (the game's FindFirstFileA thunk: the made-up files)
    if (*handle == 0xffffffff) {
        for (int i = 0; i < 0x140; i++) fd[i] = (uint8_t)r.next();
        fd[0x2c + r.range(0, 30)] = 0;
    }
    if (r.chance(20)) *(uint32_t*)fd = r.chance(50) ? 0 : r.next();
    return fd;
}
static void make_dir_info(Rng& r, FuzzCase& c) {
    dir_setup(r, c);
    uint32_t h;
    uint8_t* fd = find_data(r, c, &h);
    uint8_t* rec = c.buffer(0x121, "the record");
    memset(rec, 0xcc, 0x121);
    c.args = {(uint32_t)rec, (uint32_t)fd, 0, 0, c.stack};
    c.describe = "dir info";
}
static void make_find_next_attr(Rng& r, FuzzCase& c) {
    dir_setup(r, c);
    uint32_t h;
    uint8_t* fd = find_data(r, c, &h);
    c.args = {h, dir_mask(r), (uint32_t)fd, 0, c.stack};
    c.describe = "next with attr";
}
static void make_dos_dt(Rng& r, FuzzCase& c) {      // __MakeDOSDT(ft, &date, &time); ECX set: __FromDOSDT(date, time, &ft)
    uint8_t* ft = c.buffer(8, "the file time");
    uint64_t t = 0x01b0000000000000ull + ((uint64_t)r.next() << 20);
    memcpy(ft, &t, 8);
    uint8_t* d = c.buffer(4, "the date and time");
    memset(d, 0xcc, 4);
    if (!c.args.ecx) c.args = {(uint32_t)ft, (uint32_t)d, (uint32_t)(d + 2), 0, c.stack};
    else {                                          // (a valid DOS date and time: see __FromDOSDT)
        uint32_t date = (uint32_t)r.range(0, 119) << 9 | (uint32_t)r.range(1, 12) << 5 | (uint32_t)r.range(1, 28);
        uint32_t time = (uint32_t)r.range(0, 23) << 11 | (uint32_t)r.range(0, 59) << 5 | (uint32_t)r.range(0, 29);
        c.args = {date, time, (uint32_t)ft, 0, c.stack};
    }
    c.describe = "dos dt";
}

static void make_from_dos_dt(Rng& r, FuzzCase& c) { c.args.ecx = 1; make_dos_dt(r, c); }

// ---- time: a made-up clock and OS zone, TZ in the environment or not -----------------------------------
static uint8_t g_tz0[0xa0];                          // 0x45cc80..0x45cd20 as the image starts
static const char* const k_tz[] = {"PST8PDT", "EST5EDT,M3.2.0/2,M11.1.0", "CET-1CEST,M3.5.0,M10.5.0/3", "GMT0",
                                   "JST-9", "AEST-10AEDT,M10.1.0,M4.1.0/3", "XYZ+3:30ABC", "EST5EDT,J60,J300",
                                   "UTC", "NZST-12NZDT,M9.5.0,M4.1.0/3", "A+1B,100,200/1:30:15", ":ABC-5:45:10DEF",
                                   "LONGERTHANTHIRTYCHARACTERSZONENAME5X", "E5E,M3.5.6/23:59:59,M10.5.6",
                                   "AA3BB2:30,M3.2.0,M10.1.0", "Q-1:15R-2:45:30,J1,J365", "GMT0", "UTC0DST,M1.5.4,M12.5.4"};
static void time_setup(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    fuzz_fs_reset(r);
    fuzz_fs_time(r);
    fuzz_fs_regions(c);
    static bool saved = false;
    if (!saved) { memcpy(g_tz0, (void*)0x45cc80, sizeof g_tz0); saved = true; }
    memcpy((void*)0x45cc80, g_tz0, sizeof g_tz0);
    char* env = (char*)c.buffer(80, "the environment", false);
    char** environ_ = (char**)c.buffer(16, "environ", false);
    if (r.chance(60)) {
        sprintf(env, "TZ=%s", k_tz[r.range(0, 17)]);
        environ_[0] = env;
        environ_[1] = 0;
    } else environ_[0] = 0;
    G(uint32_t, 0x45cc74) = (uint32_t)environ_;
    if (r.chance(50)) fuzz_original("tzset");
}
static int32_t* tm_buffer(Rng& r, FuzzCase& c, const char* name, bool random) {
    int32_t* tm = (int32_t*)c.buffer(36, name);
    if (!random) { memset(tm, 0xcc, 36); return tm; }
    tm[0] = r.range(-100, 200); tm[1] = r.range(-100, 200); tm[2] = r.range(-30, 60);
    tm[3] = r.range(-5, 40); tm[4] = r.chance(80) ? r.range(0, 11) : r.range(-30, 40);
    tm[5] = r.chance(80) ? r.range(70, 205) : r.range(-10, 300); tm[6] = r.range(0, 6); tm[7] = r.range(0, 365);
    tm[8] = r.range(-1, 1);
    return tm;
}
static void make_time(Rng& r, FuzzCase& c) {        // time, __getlocaltime_tm, tzset, __GetNTTimeZoneInfo, __set_tz_cache
    time_setup(r, c);
    c.args = {r.chance(30) ? 0 : (uint32_t)tm_buffer(r, c, "the out", false), (uint32_t)r.range(0, 1), 0, 0, c.stack};
    c.describe = "time";
}
static void make_mktime(Rng& r, FuzzCase& c) {       // mktime, __isindst
    time_setup(r, c);
    int32_t* tm = tm_buffer(r, c, "the tm", true);
    int k = r.range(0, 9);
    if (k < 2) {                                     // around the epoch: 1969-12-31 / 1970-01-01
        bool dec = r.chance(50);
        tm[5] = dec ? 69 : 70; tm[4] = dec ? 11 : 0; tm[3] = dec ? 31 : 1; tm[2] = r.chance(50) ? 23 : 0;
    } else if (k < 6) {                              // in a rule's month, near its end, a real weekday
        const int32_t* rule = (const int32_t*)(r.chance(50) ? 0x45cc80 : 0x45cca4);
        tm[4] = rule[4] >= 0 && rule[4] < 12 ? rule[4] : r.range(0, 11);
        tm[3] = r.range(20, 31);
        tm[0] = rule[0] + r.range(-1, 1); tm[1] = rule[1] + r.range(-1, 1); tm[2] = rule[2] + r.range(-1, 1);
        int32_t probe[9];
        memcpy(probe, tm, 36);
        probe[8] = 0;
        fuzz_original("mktime", (uint32_t)probe);   // (for its weekday and day of the year)
        tm[6] = probe[6]; tm[7] = probe[7];
        tm[8] = -1;
    }
    c.args = {(uint32_t)tm, 0, 0, 0, c.stack};
    c.describe = "tm";
}
static void make_rule(Rng& r, FuzzCase& c) {         // __dst_rule_yday, __dst_rules_inverted
    time_setup(r, c);
    c.args = {0x45cc80, r.chance(50) ? 0x45cca4u : 0x45cc80u, (uint32_t)r.range(60, 210), 0, c.stack};
    c.args.edx = r.chance(50) ? (uint32_t)r.range(60, 210) : c.args.edx;   // (yday takes the year in EDX)
    c.args.ebx = (uint32_t)r.range(60, 210);
    c.describe = "rule";
}
static void make_time_less(Rng& r, FuzzCase& c) {
    c.args = {(uint32_t)tm_buffer(r, c, "a", true), (uint32_t)tm_buffer(r, c, "b", true), 0, 0, c.stack};
    c.describe = "time_less";
}
static void make_brktime(Rng& r, FuzzCase& c) {
    time_setup(r, c);
    c.args = {(uint32_t)r.range(0, 80000), r.next() % 200000, (uint32_t)r.range(-90000, 90000), (uint32_t)tm_buffer(r, c, "the tm", false), c.stack};
    c.describe = "brktime";
}
static void make_gmtime(Rng& r, FuzzCase& c) {       // _gmtime(t*, tm), gmtime(t*)
    time_setup(r, c);
    uint32_t* t = (uint32_t*)c.buffer(4, "the time", false);
    *t = r.next();
    c.args = {(uint32_t)t, (uint32_t)tm_buffer(r, c, "the tm", false), 0, 0, c.stack};
    c.describe = "gmtime";
}
static void make_leapyear(Rng& r, FuzzCase& c) {
    c.args = {r.chance(80) ? (uint32_t)r.range(1500, 2500) : r.next(), 0, 0, 0, c.stack};
    c.describe = "leap";
}
static void make_tz_parse(Rng& r, FuzzCase& c) {     // __tz_parse_num, _name_offset, _rule
    time_setup(r, c);
    char* s = (char*)c.buffer(48, "the text", false);
    const char* src = k_tz[r.range(0, 17)];
    strcpy(s, src + r.range(0, (int)strlen(src)));
    uint8_t* a = c.buffer(40, "out 1");
    uint8_t* b = c.buffer(40, "out 2");
    memset(a, 0xcc, 40);
    memset(b, 0xcc, 40);
    c.args = {(uint32_t)s, (uint32_t)a, (uint32_t)b, 0, c.stack};
    c.describe = std::string("\"") + s + "\"";
}

// ---- the way out: atexit, fini, signals, _control87 (the ends of the road are trapped) -----------------
static const uint32_t k_null_rtn = 0x44c63d;         // __NullRtn: a routine that does nothing
static void exit_setup(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    uint32_t* t = (uint32_t*)G(uint32_t, 0x4a5e28);
    static const uint32_t handlers[] = {1, 2, 3, k_null_rtn, 0};
    for (int s = 0; s < 13; s++) {
        t[(0x58 + s * 8) / 4] = handlers[r.range(0, 4)];
        t[(0x5c + s * 8) / 4] = r.chance(50) ? 0 : 1;
    }
    G(uint8_t, 0x45c628) = (uint8_t)r.range(0, 1);  // the Ctrl handler installed?
    G(uint8_t, 0x45c9ac) = (uint8_t)(r.chance(70) ? 1 : 0);   // an FPU present
    G(uint32_t, 0x4a3e90) = r.chance(10) ? 0x21 : (uint32_t)r.range(0, 32);
    for (int i = 0; i < 32; i++) G(uint32_t, 0x4a3e10 + i * 4) = k_null_rtn;
    uint8_t* fini = (uint8_t*)0x45ce64;
    for (int i = 0; i < 3; i++) {
        fini[i * 6] = (uint8_t)(r.chance(20) ? 2 : 0);
        fini[i * 6 + 1] = (uint8_t)r.range(0, 40);
        *(uint32_t*)(fini + i * 6 + 2) = r.chance(10) ? 0 : k_null_rtn;
    }
    G(uint8_t, 0x45c9cc) = 0;                       // (no Watcom debugger)
}
static void make_exit_regs(Rng& r, FuzzCase& c) {
    exit_setup(r, c);
    static const uint32_t fns[] = {1, 2, 3, k_null_rtn};
    uint32_t a = (uint32_t)r.range(-1, 14);
    c.args = {a, r.chance(70) ? fns[r.range(0, 3)] : (uint32_t)r.range(0, 40), 0, 0, c.stack};
    c.describe = "args " + std::to_string((int32_t)a);
}
static void make_control87(Rng& r, FuzzCase& c) {
    exit_setup(r, c);
    c.args = {r.next() & 0xffff, r.chance(30) ? 0 : r.next() & 0x1f3f, 0, 0, c.stack};
    c.describe = "_control87";
}

// ---- the x87 maths (PORT_ASM: test/x87shim.asm calls the original and the rewrite the same way) ---------
static void to_ext(double d, uint8_t* t) {
    __asm {
        fld d
        mov eax, t
        fstp tbyte ptr [eax]
    }
}
static double from_bits(uint64_t b) { double d; memcpy(&d, &b, 8); return d; }
static uint64_t rand64(Rng& r) { return (uint64_t)r.next() << 32 | r.next(); }
static double x87_double(Rng& r) {
    static const double pi = 3.14159265358979323846;
    static const uint64_t specials[] = {0, 0x8000000000000000ull, 0x3ff0000000000000ull, 0xbff0000000000000ull,
        0x3fe0000000000000ull, 0x4000000000000000ull, 0x7ff0000000000000ull, 0xfff0000000000000ull,
        0x7ff8000000000000ull, 0xfff8000000000000ull, 0x7ff0000000000001ull, 0x0010000000000000ull,
        0x0000000000000001ull, 0x800fffffffffffffull, 0x7fefffffffffffffull, 0xffefffffffffffffull,
        0x43e0000000000000ull, 0x43f0000000000000ull, 0x40862e42fefa39efull, 0xc0874385446d71c3ull};
    switch (r.range(0, 11)) {
    case 0: return from_bits(specials[r.range(0, 19)]);
    case 1: return from_bits(rand64(r));
    case 2: return (double)r.range(-40, 40);
    case 3: return ((int32_t)r.next() / 2147483648.0) * 10;
    case 4: return from_bits((uint64_t)r.range(0x43c, 0x7fe) << 52 | (rand64(r) & 0xfffffffffffffull)) * (r.chance(50) ? -1 : 1);
    case 5: return from_bits((uint64_t)r.range(0, 0x3c0) << 52 | (rand64(r) & 0xfffffffffffffull)) * (r.chance(50) ? -1 : 1);
    case 6: return r.range(-12, 12) * pi / 2 + (r.chance(50) ? 0 : ((int32_t)r.next() / 2147483648.0) * 1e-9);
    case 7: return ((int32_t)r.next() / 2147483648.0) * 800;
    case 8: return from_bits(0x3ff0000000000000ull | (rand64(r) & 0xfffffffffffffull)) * (r.chance(30) ? -1 : 1);
    default: return ((int32_t)r.next() / 2147483648.0) * 1000;
    }
}
static void x87_ext(Rng& r, uint8_t* t) {
    if (r.chance(8)) {                                         // any 80 bits (unnormals, pseudo-NaNs, ...)
        uint64_t m = rand64(r);
        memcpy(t, &m, 8);
        uint16_t e = (uint16_t)(r.chance(50) ? r.next() : (r.range(0x3fb0, 0x4050) | (r.chance(50) ? 0x8000 : 0)));
        memcpy(t + 8, &e, 2);
    } else to_ext(x87_double(r), t);
}
static void x87_setup(Rng& r, FuzzCase& c, int nst) {
    io_setup(r, c);
    G(uint8_t, 0x45c564) = (uint8_t)(r.chance(50) ? 1 : 0);   // the FDIV bug's checks on
    X87Io& x = c.x87;
    static const uint32_t pcs[] = {0, 2, 3, 3};
    uint32_t masks = r.chance(95) ? 0x3f : 0x3f & ~(1u << r.range(0, 5));
    x.cw = 0x40 | masks | pcs[r.range(0, 3)] << 8 | (uint32_t)r.range(0, 3) << 10;
    x.nst = (uint32_t)nst;
    for (int i = 0; i < nst; i++) x87_ext(r, x.st[i]);
    uint32_t* regs = &x.eax;
    for (int i = 0; i < 7; i++) regs[i] = r.next();
    char t[200];
    sprintf(t, "cw 0x%x eax 0x%x", x.cw, x.eax);
    c.describe = t;
    for (int i = 0; i < nst; i++) {
        sprintf(t, " st%d %04x:%016llx", i, *(uint16_t*)(x.st[i] + 8), *(uint64_t*)x.st[i]);
        c.describe += t;
    }
}
static void x87_stack_double(Rng& r, FuzzCase& c, double d) {
    memcpy(&c.x87.stack[c.x87.nstack], &d, 8);
    c.x87.nstack += 2;
    char t[64];
    sprintf(t, " arg %.17g", d);
    c.describe += t;
}
static void make_x87_st(Rng& r, FuzzCase& c) { x87_setup(r, c, r.range(1, 3)); }      // ST0 (and what's under it)
static void make_x87_st2(Rng& r, FuzzCase& c) { x87_setup(r, c, r.range(2, 4)); }     // ST0, ST1
static void make_x87_st8(Rng& r, FuzzCase& c) {                                       // the FDIV stubs' pairings
    x87_setup(r, c, r.range(2, 8));
    c.x87.eax = (uint32_t)r.range(0, 63);
}
static void make_x87_log_chk(Rng& r, FuzzCase& c) {
    make_x87_st(r, c);
    static const uint8_t al[] = {9, 10, 11, 11};   // (the callers' three; 0 names no function, and matherr reads past its table)
    c.x87.eax = (c.x87.eax & ~0xffu) | al[r.range(0, 3)];
}
static void make_x87_exp_chk(Rng& r, FuzzCase& c) {
    make_x87_st(r, c);
    c.x87.eax = (c.x87.eax & ~0xffu) | (r.chance(50) ? 4 : 7);
}
static void make_x87_pow_int(Rng& r, FuzzCase& c) {
    make_x87_st(r, c);
    c.x87.eax = (c.x87.eax & ~0xffffu) | (uint32_t)(r.chance(70) ? r.range(0, 70) : r.range(0, 0xffff));
}
static void make_x87_arg(Rng& r, FuzzCase& c) { x87_setup(r, c, r.range(0, 2)); x87_stack_double(r, c, x87_double(r)); }
static void make_x87_pow(Rng& r, FuzzCase& c) {
    x87_setup(r, c, r.range(0, 2));
    double x = x87_double(r), y = r.chance(40) ? (double)r.range(-70, 70) : r.chance(20) ? r.range(-9, 9) + 0.5 : x87_double(r);
    if (r.chance(20)) x = -x;
    x87_stack_double(r, c, x);
    x87_stack_double(r, c, y);
}
// a divisor whose top mantissa bits are the ones the FDIV bug's check looks at, half the time
static uint32_t fdiv_hi(Rng& r, uint32_t hi) { return r.chance(50) ? hi | 0x07000000 : hi; }
static void make_x87_fdiv_m32(Rng& r, FuzzCase& c) {
    x87_setup(r, c, r.range(1, 4));
    uint32_t f = r.chance(50) ? (uint32_t)r.range(0, 1) << 31 | (uint32_t)r.range(0, 255) << 23 | (r.next() & 0x7fffff) : r.next();
    if (r.chance(50)) f |= 0x003c0000;
    c.x87.stack[0] = f;
    c.x87.nstack = 1;
}
static void make_x87_fdiv_m64(Rng& r, FuzzCase& c) {
    x87_setup(r, c, r.range(1, 4));
    double d = x87_double(r);
    uint64_t b;
    memcpy(&b, &d, 8);
    if (r.chance(50)) b |= 0x0007800000000000ull;
    memcpy(&d, &b, 8);
    x87_stack_double(r, c, d);
}
static void make_x87_fdiv_operands(Rng& r, FuzzCase& c) {      // two 80-bit operands on the stack
    x87_setup(r, c, r.range(0, 2));
    uint8_t a[12] = {0}, b[12] = {0};
    x87_ext(r, a);
    x87_ext(r, b);
    uint32_t hi;
    memcpy(&hi, b + 4, 4);
    hi = fdiv_hi(r, hi);
    memcpy(b + 4, &hi, 4);
    memcpy(&c.x87.stack[0], b, 12);                             // the divisor at +4, the dividend at +0x10
    memcpy(&c.x87.stack[3], a, 12);
    c.x87.nstack = 6;
}
static void make_x87_fdfs(Rng& r, FuzzCase& c) {
    x87_setup(r, c, 0);
    double d = x87_double(r);
    uint64_t b;
    memcpy(&b, &d, 8);
    if (r.chance(30)) {                       // exponents at a float's edges: flushed, denormal, normal, overflow
        static const int edges[] = {0x369, 0x380, 0x47f};
        b = (uint64_t)(edges[r.range(0, 2)] + r.range(-3, 3)) << 52 | (rand64(r) & 0x800fffffffffffffull);
    }
    c.x87.eax = (uint32_t)b;
    c.x87.edx = (uint32_t)(b >> 32);
    char t[40];
    sprintf(t, " edx:eax %016llx", b);
    c.describe += t;
}

// rand, srand: the state is the thread data's +0xc, so the thread data is a compared region
static void make_rand(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    G(uint32_t, G(uint32_t, 0x4a5e28) + 0xc) = r.chance(10) ? 1 : r.next();
    c.args = {r.next(), 0, 0, 0, c.stack};
    c.describe = "seed " + std::to_string(c.args.eax);
}

// ---- floating-point text: printf's side (_FtoS, __CvtDbl and their helpers) and strtod -----------------
static double* double_buffer(FuzzCase& c, const char* name, bool watch, double v) {
    double* d = (double*)c.buffer(8, name, watch);
    memcpy(d, &v, 8);
    return d;
}
static int x87_prec(Rng& r) { return r.chance(70) ? r.range(0, 20) : r.chance(70) ? r.range(21, 60) : r.range(-1, 300); }
static void make_ftos(Rng& r, FuzzCase& c) {        // _FtoS(buf, &v, prec, flags; width, scale, exp digits, letter, conv)
    x87_setup(r, c, r.range(0, 2));
    uint8_t* buf = c.buffer(0x400, "the text");
    memset(buf, 0xcc, 0x400);
    double v = x87_double(r);
    double* d = double_buffer(c, "the double", false, v);
    static const char convs[] = "EFG";
    char conv = convs[r.range(0, 2)];
    char letter = conv == 'F' ? 'F' : 'E';
    if (r.chance(50)) letter += 0x20;
    int prec = x87_prec(r);
    if (prec > 120 && r.chance(80)) prec = 120;
    c.x87.eax = (uint32_t)buf;
    c.x87.edx = (uint32_t)d;
    c.x87.ebx = (uint32_t)prec;
    c.x87.ecx = r.next();
    uint32_t* st = c.x87.stack;
    st[0] = r.chance(80) ? 0xff : (uint32_t)r.range(1, 60);
    st[1] = (uint32_t)(r.chance(80) ? r.range(0, 1) : r.range(-4, 4));
    st[2] = (uint32_t)(r.chance(70) ? 3 : r.range(0, 4));
    st[3] = (uint8_t)letter;
    st[4] = (uint8_t)conv;
    c.x87.nstack = 5;
    char t[160];
    sprintf(t, " %%%c (%c) %.17g prec %d width %u scale %d", conv, letter, v, prec, st[0], (int)st[1]);
    c.describe += t;
}
static void make_cvtdbl(Rng& r, FuzzCase& c) {      // __CvtDbl(v, digits, &exp, &sign, letter, buf)
    x87_setup(r, c, r.range(0, 2));
    x87_stack_double(r, c, x87_double(r));
    uint32_t* st = c.x87.stack;
    st[2] = (uint32_t)(r.chance(80) ? r.range(0, 20) : r.range(-10, 40));
    st[3] = (uint32_t)c.buffer(4, "the exponent");
    st[4] = (uint32_t)c.buffer(4, "the sign");
    st[5] = r.chance(50) ? 'E' : 'F';
    uint8_t* buf = c.buffer(0x40, "the digits");
    memset(buf, 0xcc, 0x40);
    st[6] = (uint32_t)buf;
    c.x87.nstack = 7;
    c.describe += " digits " + std::to_string((int)st[2]) + " " + (char)st[5];
}
static void make_fp_double_arg(Rng& r, FuzzCase& c) {   // __fp_floor_log10(v)
    x87_setup(r, c, r.range(0, 3));
    x87_stack_double(r, c, x87_double(r));
}
static void make_fp_double_out(Rng& r, FuzzCase& c) {   // __fp_round_store(v, &out), __fp_binexp(v, &exp)
    make_fp_double_arg(r, c);
    c.x87.stack[2] = (uint32_t)c.buffer(8, "the result");
    c.x87.nstack = 3;
}
static void make_fp_scale10(Rng& r, FuzzCase& c) {      // __fp_scale10(v, power of ten)
    make_fp_double_arg(r, c);
    c.x87.stack[2] = (uint32_t)(r.chance(60) ? r.range(-40, 40) : r.range(-700, 700));
    c.x87.nstack = 3;
    c.describe += " by 10^" + std::to_string((int)c.x87.stack[2]);
}
static void make_fp_scale_round(Rng& r, FuzzCase& c) {  // __fp_scale_round(have, v, want, &u64)
    make_fp_double_arg(r, c);
    c.x87.stack[2] = (uint32_t)r.range(0, 17);
    c.x87.stack[3] = (uint32_t)c.buffer(8, "the integer");
    c.x87.nstack = 4;
    c.x87.eax = r.chance(30) ? c.x87.stack[2] : (uint32_t)(r.chance(70) ? r.range(-25, 25) : r.range(-330, 330));
}
static void make_modf(Rng& r, FuzzCase& c) {            // modf(&v -> fraction, &whole)
    x87_setup(r, c, 0);
    double* v = double_buffer(c, "the value", true, x87_double(r));
    c.x87.eax = (uint32_t)v;
    c.x87.edx = r.chance(10) ? (uint32_t)v : (uint32_t)double_buffer(c, "the whole part", true, 0);
}
static void make_digits_to_double(Rng& r, FuzzCase& c) {
    x87_setup(r, c, 0);
    int n = r.range(0, 26);
    char* s = (char*)c.buffer(32, "the digits", false);
    for (int i = 0; i < n; i++) s[i] = r.chance(95) ? (char)('0' + r.range(0, 9)) : (char)r.range(1, 255);
    s[n] = 0;
    c.x87.eax = (uint32_t)s;
    c.x87.edx = (uint32_t)c.buffer(8, "the double");
    c.describe += std::string(" \"") + s + "\"";
}
static void make_normalize_mantissa(Rng& r, FuzzCase& c) {   // EDX:EAX, EDI the exponent's bits
    x87_setup(r, c, 0);
    uint64_t m = rand64(r) >> r.range(0, 63);
    if (r.chance(5)) m = 0;
    c.x87.eax = (uint32_t)m;
    c.x87.edx = (uint32_t)(m >> 32);
    c.x87.edi = r.chance(70) ? (uint32_t)r.range(0, 0x7ff) << 20 : r.next();
}
static uint64_t* u64_buffer(FuzzCase& c, const char* name, bool watch, uint64_t v) {
    uint64_t* p = (uint64_t*)c.buffer(8, name, watch);
    *p = v;
    return p;
}
static uint64_t decimal_u64(Rng& r) {
    static const uint64_t p10[] = {1ull, 10ull, 100ull, 1000ull, 10000ull, 100000ull, 1000000ull, 10000000ull,
        100000000ull, 1000000000ull, 10000000000ull, 100000000000ull, 1000000000000ull, 10000000000000ull,
        100000000000000ull, 1000000000000000ull, 10000000000000000ull, 100000000000000000ull,
        1000000000000000000ull, 10000000000000000000ull};
    switch (r.range(0, 3)) {
    case 0: return p10[r.range(0, 19)] + (uint64_t)(int64_t)r.range(-1, 1);
    case 1: return rand64(r);
    default: return rand64(r) % p10[r.range(1, 19)];
    }
}
static void make_pow10_index(Rng& r, FuzzCase& c) {     // (index, &u64): the index of the power at or under it
    x87_setup(r, c, 0);
    uint64_t v = decimal_u64(r);
    c.x87.eax = (uint32_t)r.range(0, 19);
    c.x87.edx = (uint32_t)u64_buffer(c, "the integer", false, v);
}
static void make_double_to_u64(Rng& r, FuzzCase& c) {   // (&v, &u64), v at most 2^64
    x87_setup(r, c, 0);
    double v = x87_double(r);
    uint64_t b;
    memcpy(&b, &v, 8);
    if (r.chance(60)) b = (uint64_t)r.range(0x380, 0x43e) << 52 | (rand64(r) & 0xfffffffffffffull);
    memcpy(&v, &b, 8);
    c.x87.eax = (uint32_t)double_buffer(c, "the double", false, v);
    c.x87.edx = (uint32_t)c.buffer(8, "the integer");
}
static void make_u64_to_digits(Rng& r, FuzzCase& c) {   // (&u64, buf, how many digits)
    x87_setup(r, c, 0);
    c.x87.eax = (uint32_t)u64_buffer(c, "the integer", false, decimal_u64(r));
    uint8_t* buf = c.buffer(32, "the digits");
    memset(buf, 0xcc, 32);
    c.x87.edx = (uint32_t)buf;
    c.x87.ebx = (uint32_t)r.range(1, 20);
}
// number text for strtod: signs, digits, points, exponents, inf/nan, blanks, and the odd wrong character
static char* number_text(Rng& r, FuzzCase& c) {
    char* s = (char*)c.buffer(128, "the text", false);
    std::string t;
    for (int i = r.chance(20) ? r.range(1, 3) : 0; i > 0; i--) t += " \t\n"[r.range(0, 2)];
    if (r.chance(30)) t += r.chance(50) ? '-' : '+';
    if (r.chance(8)) {
        static const char* const words[] = {"inf", "INF", "infinity", "nan", "NAN", "nan(123)", "in", "na"};
        t += words[r.range(0, 7)];
    } else {
        int whole = r.chance(15) ? 0 : r.chance(80) ? r.range(1, 6) : r.range(7, 40);
        for (int i = 0; i < whole; i++) t += (char)('0' + (r.chance(20) ? 0 : r.range(0, 9)));
        if (r.chance(60)) {
            t += '.';
            int frac = r.chance(80) ? r.range(0, 8) : r.range(9, 40);
            for (int i = 0; i < frac; i++) t += (char)('0' + r.range(0, 9));
        }
        if (r.chance(35)) {
            t += r.chance(50) ? 'e' : 'E';
            if (r.chance(50)) t += r.chance(50) ? '-' : '+';
            int e = r.chance(70) ? r.range(0, 40) : r.range(0, 99999);
            if (!r.chance(5)) t += std::to_string(e);
        }
    }
    if (r.chance(20)) t += "x.5e9 "[r.range(0, 5)];
    strcpy(s, t.c_str());
    c.describe += " \"" + t + "\"";
    return s;
}
static void make_strtod(Rng& r, FuzzCase& c) {          // strtod(text, &end)
    x87_setup(r, c, r.range(0, 2));
    c.x87.eax = (uint32_t)number_text(r, c);
    c.x87.edx = r.chance(15) ? 0 : (uint32_t)c.buffer(4, "the end");
}
static void make_cnvs2d(Rng& r, FuzzCase& c) {          // __cnvs2d(text, &double): scanf's converter
    x87_setup(r, c, r.range(0, 2));
    c.x87.eax = (uint32_t)number_text(r, c);
    c.x87.edx = (uint32_t)c.buffer(8, "the double");
}

// the C side (rw_efg.cpp)
static uint8_t* efg_specs(Rng& r, FuzzCase& c, char conv) {
    uint8_t* sp = c.buffer(0x24, "the specs");
    for (int i = 0; i < 0x24; i++) sp[i] = (uint8_t)r.next();
    int prec = x87_prec(r);
    *(int32_t*)(sp + 8) = r.chance(20) ? -1 : prec > 120 ? 120 : prec;
    sp[0x14] = (uint8_t)(r.chance(50) ? 0 : r.next());
    sp[0x15] = (uint8_t)conv;
    sp[0x16] = r.chance(80) ? ' ' : '0';
    return sp;
}
static void make_efg_format(Rng& r, FuzzCase& c) {      // _EFG_Format(buf, &arg pointer, specs)
    io_setup(r, c);
    static const char convs[] = "eEfFgGgxd";
    uint8_t* buf = c.buffer(0x100, "the text");
    memset(buf, 0xcc, 0x100);
    double v = x87_double(r);
    double* arg = double_buffer(c, "the argument", false, v);
    uint32_t* ap = (uint32_t*)c.buffer(4, "the argument pointer");
    *ap = (uint32_t)arg;
    uint8_t* sp = efg_specs(r, c, convs[r.range(0, 8)]);
    c.args = {(uint32_t)buf, (uint32_t)ap, (uint32_t)sp, r.next(), c.stack};
    char t[100];
    sprintf(t, "%%%c prec %d flags 0x%x: %.17g", sp[0x15], *(int32_t*)(sp + 8), sp[0x14], v);
    c.describe = t;
}
static void make_efg_trim_zeros(Rng& r, FuzzCase& c) {  // (text, specs)
    static const char* const texts[] = {"1.2300e+05", "100.000", "0.", "0.000", "5.", "1.5", "120", "1.000E-10",
                                         "-0.0100", "9e+00", "", "1.0e", ".0", "100"};
    char* s = (char*)c.buffer(24, "the text", false);
    strcpy(s, texts[r.range(0, 13)]);
    c.regions.push_back({s, (uint32_t)strlen(s) + 1});
    c.region_names.push_back("the text");
    static const char convs[] = "gGeEf";
    uint8_t* sp = efg_specs(r, c, convs[r.range(0, 4)]);
    c.args = {(uint32_t)s, (uint32_t)sp, r.next(), r.next(), c.stack};
    c.describe = std::string("\"") + s + "\" %" + (char)sp[0x15];
}
static void make_fmt_exponent(Rng& r, FuzzCase& c) {    // (out, exponent, digits wanted, room)
    uint8_t* out = c.buffer(16, "the text");
    memset(out, 0xcc, 16);
    int e = r.chance(60) ? r.range(-120, 120) : r.chance(90) ? r.range(-999, 999) : (int)r.next();
    c.args = {(uint32_t)out, (uint32_t)e, (uint32_t)r.range(0, 4), (uint32_t)r.range(-1, 6), c.stack};
    c.describe = "exponent " + std::to_string(e) + " want " + std::to_string((int)c.args.ebx) + " room " + std::to_string((int)c.args.ecx);
}
static void make_fmt_digits(Rng& r, FuzzCase& c) {      // (out, digits, before the point, after)
    uint8_t* out = c.buffer(0x100, "the text");
    memset(out, 0xcc, 0x100);
    char* d = (char*)c.buffer(24, "the digits", false);
    int n = r.range(0, 18);
    for (int i = 0; i < n; i++) d[i] = (char)('0' + r.range(0, 9));
    d[n] = 0;
    c.args = {(uint32_t)out, (uint32_t)d, (uint32_t)r.range(-30, 40), (uint32_t)r.range(-3, 60), c.stack};
    c.describe = std::string("\"") + d + "\" " + std::to_string((int)c.args.ebx) + "." + std::to_string((int)c.args.ecx);
}
static void make_right_justify(Rng& r, FuzzCase& c) {   // (buf, length, width)
    int len = r.range(1, 30), width = len + (r.chance(10) ? 0 : r.range(1, 30));
    uint8_t* buf = c.buffer(64, "the text");
    memset(buf, 0xcc, 64);
    for (int i = 0; i < len; i++) buf[i] = (uint8_t)('0' + r.range(0, 9));
    if (r.chance(60)) buf[0] = ".+-"[r.range(0, 2)];
    if (len > 1 && r.chance(50)) buf[1] = '.';
    c.args = {(uint32_t)buf, (uint32_t)len, (uint32_t)width, r.next(), c.stack};
    c.describe = std::to_string(len) + " to " + std::to_string(width);
}
static void make_fmt_inf_nan(Rng& r, FuzzCase& c) {     // (v on the stack, out)
    double v = r.chance(50) ? from_bits((r.chance(50) ? 0x7ff0000000000000ull : 0xfff0000000000000ull) |
                                        (r.chance(40) ? 0 : rand64(r) >> r.range(12, 63))) : x87_double(r);
    memcpy(c.stack, &v, 8);
    uint8_t* out = c.buffer(8, "the text");
    memset(out, 0xcc, 8);
    c.stack[2] = (uint32_t)out;
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
    char t[40];
    sprintf(t, "%.17g", v);
    c.describe = t;
}

// ---- GNW 2.2a: drawing, the blits, colour -------------------------------------------------------------
// The platform layer (2.8) stays out of the fuzz: its entries return at once (both sides call them)
static void gnw_stub_platform() {
    static const uint32_t k_platform[] = {0x443608 /* gnw_dd_set_palette */, 0x44372c /* gnw_dd_get_palette */,
                                          0x44495c /* gnw_keyboard_device_reset */};
    for (uint32_t a : k_platform) *(uint8_t*)a = 0xc3;    // (the image is mapped writable)
}
struct Canvas { uint8_t* p; int32_t w, h, pitch; };
static Canvas gnw_canvas(Rng& r, FuzzCase& c) {
    Canvas k;
    k.w = r.range(1, 64);
    k.h = r.range(1, 48);
    k.pitch = k.w + (r.chance(50) ? 0 : r.range(1, 16));
    k.p = c.buffer((uint32_t)(k.pitch * k.h + 8), "the pixels");
    for (int i = 0; i < k.pitch * k.h + 8; i++) k.p[i] = (uint8_t)(r.chance(70) ? r.range(0, 3) : r.next());
    return k;
}
static uint32_t gnw_color(Rng& r) { return r.chance(85) ? (uint32_t)r.range(0, 255) : r.next(); }
static void make_draw_line(Rng& r, FuzzCase& c) {      // (buf, pitch, x0, y0; x1, y1, colour[, colour 2])
    Canvas k = gnw_canvas(r, c);
    int32_t x0 = r.range(0, k.w - 1), y0 = r.range(0, k.h - 1), x1 = r.range(0, k.w - 1), y1 = r.range(0, k.h - 1);
    if (r.chance(15)) x1 = x0;
    if (r.chance(15)) y1 = y0;
    c.stack[0] = (uint32_t)x1;
    c.stack[1] = (uint32_t)y1;
    c.stack[2] = gnw_color(r);
    c.stack[3] = gnw_color(r);
    c.args = {(uint32_t)k.p, (uint32_t)k.pitch, (uint32_t)x0, (uint32_t)y0, c.stack};
    c.describe = "(" + std::to_string(x0) + "," + std::to_string(y0) + ")-(" + std::to_string(x1) + "," +
                 std::to_string(y1) + ") pitch " + std::to_string(k.pitch);
}
static void make_buf_rows(Rng& r, FuzzCase& c) {       // (buf, w, h, pitch[, colour a, colour b])
    Canvas k = gnw_canvas(r, c);
    int32_t w = r.range(0, k.w), h = r.range(0, k.h);
    for (int i = 0; i < 256; i++) G(uint8_t, 0x475423 + i * 256) = (uint8_t)r.next();   // lighten_buf's level
    uint8_t a = (uint8_t)r.range(0, 3), b = (uint8_t)r.range(0, 3);
    c.stack[0] = r.chance(90) ? (r.chance(85) ? a : gnw_color(r)) : r.next();
    c.stack[1] = r.chance(90) ? (r.chance(85) ? b : gnw_color(r)) : r.next();
    c.args = {(uint32_t)k.p, (uint32_t)w, (uint32_t)h, (uint32_t)k.pitch, c.stack};
    c.describe = std::to_string(w) + "x" + std::to_string(h) + " pitch " + std::to_string(k.pitch);
}
static void make_buf_texture(Rng& r, FuzzCase& c) {    // (buf, w, h, pitch; texture, x, y)
    Canvas k = gnw_canvas(r, c);
    int16_t tw = (int16_t)r.range(1, 20), th = (int16_t)r.range(1, 20);
    int16_t* tex = (int16_t*)c.buffer(4 + tw * th, "the texture", false);
    tex[0] = tw;
    tex[1] = th;
    for (int i = 0; i < tw * th; i++) ((uint8_t*)(tex + 2))[i] = (uint8_t)r.next();
    c.stack[0] = (uint32_t)tex;
    c.stack[1] = (uint32_t)(r.chance(70) ? r.range(0, 40) : r.range(0, 100000));
    c.stack[2] = (uint32_t)(r.chance(70) ? r.range(0, 40) : r.range(0, 100000));
    c.args = {(uint32_t)k.p, (uint32_t)r.range(0, k.w), (uint32_t)r.range(0, k.h), (uint32_t)k.pitch, c.stack};
    c.describe = std::to_string(tw) + "x" + std::to_string(th) + " texture";
}
// (src, w, h, src pitch, dst, dst pitch), cdecl; MMX on or off
static void blit_args(Rng& r, FuzzCase& c, uint32_t* st) {
    G(uint32_t, 0x45c4c8) = r.chance(50) ? 1 : 0;
    Canvas s = gnw_canvas(r, c), d = gnw_canvas(r, c);
    // (h at least 1: the transparent blit's non-MMX loop doesn't check for none, and runs off the buffers)
    int32_t w = r.range(0, s.w < d.w ? s.w : d.w), h = r.range(1, s.h < d.h ? s.h : d.h);
    st[0] = (uint32_t)(s.p + (r.chance(70) ? 0 : r.range(0, 7))); st[1] = (uint32_t)w; st[2] = (uint32_t)h;
    st[3] = (uint32_t)s.pitch;
    st[4] = (uint32_t)d.p; st[5] = (uint32_t)d.pitch;
    if (w && st[0] + (h - 1) * s.pitch + w > (uint32_t)s.p + s.pitch * s.h) st[0] = (uint32_t)s.p;
    c.describe = std::to_string(w) + "x" + std::to_string(h) + (G(uint32_t, 0x45c4c8) ? " MMX" : "");
}
static void make_buf_to_buf(Rng& r, FuzzCase& c) {
    blit_args(r, c, c.stack);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_mmx_blit(Rng& r, FuzzCase& c) {       // the blits themselves: (dst, dst pitch, src, src pitch, w, h)
    x87_setup(r, c, r.range(0, 2));
    uint32_t s[6];
    blit_args(r, c, s);
    const uint32_t st[6] = {s[4], s[5], s[0], s[3], s[1], s[2]};
    memcpy(c.x87.stack, st, sizeof st);
    c.x87.nstack = 6;
}
static void make_mmx_probe(Rng& r, FuzzCase& c) { x87_setup(r, c, r.range(0, 3)); }
// the colour state: palette (6-bit), which colours are valid, the 15-bit inverse table, the intensity tables
// (after the case's io_setup or x87_setup)
static void gnw_colour_setup(Rng& r) {
    gnw_stub_platform();
    for (int i = 0; i < 768; i++) G(uint8_t, 0x45c000 + i) = (uint8_t)(r.chance(95) ? r.range(0, 63) : r.next());
    for (int i = 0; i < 256; i++) G(uint8_t, 0x465290 + i) = (uint8_t)(r.chance(85) ? 1 : 0);
    uint32_t* inv = (uint32_t*)0x495390;
    for (int i = 0; i < 0x8000 / 4; i++) inv[i] = r.next();
    uint32_t* inten = (uint32_t*)0x475390;
    for (int i = 0; i < 0x10000 / 4; i++) inten[i] = r.next();
}
static void make_set_mix_table_color(Rng& r, FuzzCase& c) {    // EAX the colour
    x87_setup(r, c, r.range(0, 2));
    gnw_colour_setup(r);
    c.x87.eax = (uint32_t)r.range(0, 255);
}
static void make_color_set_brightness(Rng& r, FuzzCase& c) {   // a double on the stack (the gamma)
    x87_setup(r, c, r.range(0, 2));
    gnw_colour_setup(r);
    double g = r.chance(70) ? r.range(5, 20) / 10.0 : x87_double(r);
    x87_stack_double(r, c, g);
}

// rectangles: {x0, y0, x1, y1, next}, from GNW's allocator; the free list at 0x45c560
static uint32_t gnw_alloc(uint32_t n) { return fuzz_original_at(0x4444b0, n, 0, 0, 0, "gnw_mem_malloc"); }
static int32_t rect_coord(Rng& r) { return r.chance(85) ? r.range(-5, 40) : (int32_t)r.next(); }
static void random_rect(Rng& r, int32_t* p) {
    p[0] = rect_coord(r); p[1] = rect_coord(r);
    p[2] = r.chance(80) ? p[0] + r.range(0, 30) : rect_coord(r);
    p[3] = r.chance(80) ? p[1] + r.range(0, 30) : rect_coord(r);
}
static void rect_setup(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    G(uint32_t, 0x45c560) = 0;
    for (int n = r.chance(40) ? 0 : r.range(1, 12); n > 0; n--) {
        uint32_t p = gnw_alloc(0x14);
        if (!p) break;
        G(uint32_t, p + 0x10) = G(uint32_t, 0x45c560);
        G(uint32_t, 0x45c560) = p;
    }
}
static int32_t* rect_buffer(Rng& r, FuzzCase& c, const char* name, bool watch = false) {
    int32_t* p = (int32_t*)c.buffer(20, name, watch);
    random_rect(r, p);
    p[4] = (int32_t)r.next();
    return p;
}
static void make_rect_pair(Rng& r, FuzzCase& c) {      // intersection(a, b, out), clip(a, b)
    rect_setup(r, c);
    int32_t* a = rect_buffer(r, c, "rect a");
    int32_t* b = rect_buffer(r, c, "rect b");
    if (r.chance(20)) memcpy(b, a, 16);
    c.args = {(uint32_t)a, (uint32_t)b, (uint32_t)c.buffer(16, "the overlap"), r.next(), c.stack};
    c.describe = "(" + std::to_string(a[0]) + "," + std::to_string(a[1]) + "," + std::to_string(a[2]) + "," +
                 std::to_string(a[3]) + ") and (" + std::to_string(b[0]) + "," + std::to_string(b[1]) + "," +
                 std::to_string(b[2]) + "," + std::to_string(b[3]) + ")";
}
static void make_rect_clip_list(Rng& r, FuzzCase& c) { // (&list, cut)
    rect_setup(r, c);
    uint32_t* head = (uint32_t*)c.buffer(4, "the list head");
    *head = 0;
    uint32_t* link = head;
    int n = r.range(0, 8);
    for (int i = 0; i < n; i++) {
        uint32_t p = gnw_alloc(0x14);
        if (!p) break;
        random_rect(r, (int32_t*)p);
        G(uint32_t, p + 0x10) = 0;
        *link = p;
        link = (uint32_t*)(p + 0x10);
    }
    int32_t* cut = rect_buffer(r, c, "the cut");
    if (r.chance(15)) { cut[0] = -5; cut[1] = -5; cut[2] = 639; cut[3] = 479; }   // the screen: covers them all
    c.args = {(uint32_t)head, (uint32_t)cut, r.next(), r.next(), c.stack};
    c.describe = std::to_string(n) + " rects, cut (" + std::to_string(cut[0]) + "," + std::to_string(cut[1]) + "," +
                 std::to_string(cut[2]) + "," + std::to_string(cut[3]) + ")";
}
static void make_rect_regs(Rng& r, FuzzCase& c) {      // malloc, exit; free(a node)
    rect_setup(r, c);
    uint32_t node = gnw_alloc(0x14);
    c.args = {node, r.next(), r.next(), r.next(), c.stack};
    c.describe = "registers";
}
static void make_mmx_set_enabled(Rng& r, FuzzCase& c) {
    x87_setup(r, c, 0);                     // (the probe is asm: run through the shim's state anyway)
    G(uint32_t, 0x45c4cc) = r.chance(50) ? 1 : 0;
    G(uint32_t, 0x4a3c0c) = r.chance(50) ? 1 : 0;
    G(uint32_t, 0x45c4c8) = r.next() & 1;
    c.args = {(uint32_t)r.range(0, 1), r.next(), r.next(), r.next(), c.stack};
    c.describe = "on " + std::to_string(c.args.eax);
}

// the colour module's I/O callbacks: open (EAX name, EDX mode) -> 7 or -1, read (EAX fd, EDX to, EBX n)
// from a stream kept in a compared buffer (so both sides read the same), close
struct PalStream { uint32_t pos, len, opens, closes, fail; uint8_t data[0x8000 + 0x300 + 4 + 0x30000]; };
static PalStream* g_pal;
static uint32_t __cdecl pal_open_in(const WatcomArgs& a) { (void)a; g_pal->opens++; return g_pal->fail ? 0xffffffff : 7; }
static uint32_t __cdecl pal_read_in(const WatcomArgs& a) {
    uint32_t n = a.ebx;
    if (g_pal->pos + n > g_pal->len) n = g_pal->len - g_pal->pos;
    memcpy((void*)a.edx, g_pal->data + g_pal->pos, n);
    g_pal->pos += n;
    return n;
}
static uint32_t __cdecl pal_close_in(const WatcomArgs& a) { (void)a; g_pal->closes++; return 0; }
WATCOM_ENTRY(pal_open_thunk, pal_open_in, 0)
WATCOM_ENTRY(pal_read_thunk, pal_read_in, 0)
WATCOM_ENTRY(pal_close_thunk, pal_close_in, 0)
static const uint32_t k_free = 0x452b35, k_malloc = 0x4529cc;
// colour state plus blend tables (some colours have one: heap blocks with a reference count before them)
static void gnw_colour_full_setup(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    gnw_colour_setup(r);
    for (int i = 0; i < 256; i++) G(uint8_t, 0x464e50 + i) = (uint8_t)r.next();
    for (int i = 0; i < 256; i++) G(uint32_t, 0x464e90 + i * 4) = 0;
    for (int n = r.range(0, 3); n > 0; n--) {
        uint32_t p = fuzz_original("malloc", 0x1004);
        if (!p) break;
        G(uint32_t, p) = (uint32_t)r.range(1, 3);
        G(uint32_t, 0x464e90 + r.range(0, 255) * 4) = p + 4;
    }
    G(uint32_t, 0x45bff0) = k_malloc;
    G(uint32_t, 0x45bff8) = k_free;
    G(uint32_t, 0x49d390) = 0;
    for (int n = r.range(0, 3); n > 0; n--) {
        uint32_t p = fuzz_original("malloc", 16);
        if (!p) break;
        G(uint32_t, 0x464b10 + G(uint32_t, 0x49d390) * 4) = p;
        G(uint32_t, 0x49d390)++;
    }
}
static void pal_setup(Rng& r, FuzzCase& c) {
    g_pal = (PalStream*)c.buffer(sizeof(PalStream), "the palette file");
    g_pal->pos = g_pal->opens = g_pal->closes = 0;
    g_pal->fail = r.chance(5);
    uint8_t* d = g_pal->data;
    for (int i = 0; i < 0x300; i++) d[i] = (uint8_t)(r.chance(97) ? r.range(0, 63) : r.next());
    for (int i = 0; i < 0x8000; i++) d[0x300 + i] = (uint8_t)r.next();
    bool newc = r.chance(30);
    uint32_t tag = newc ? 0x4e455743 : r.next();
    memcpy(d + 0x8300, &tag, 4);
    uint32_t len = 0x8304;
    if (newc) for (int i = 0; i < 0x30000; i++) d[len++] = (uint8_t)r.next();
    g_pal->len = r.chance(5) ? r.range(0, (int)len) : len;          // (a short file: reads run dry)
    G(uint32_t, 0x49d3f0) = r.chance(5) ? 0 : (uint32_t)pal_open_thunk;
    G(uint32_t, 0x49d3e8) = (uint32_t)pal_read_thunk;
    G(uint32_t, 0x49d3ec) = r.chance(10) ? 0 : (uint32_t)pal_close_thunk;
    G(uint32_t, 0x45bffc) = r.chance(50) ? 0 : 0x44c63d;      // the "before" hook: __NullRtn
    G(uint32_t, 0x45bfe0) = 0;
}
static void make_palette_load(Rng& r, FuzzCase& c) {   // EAX the name
    gnw_colour_full_setup(r, c);
    pal_setup(r, c);
    c.args = {0x45aaa0, r.next(), r.next(), r.next(), c.stack};
    c.describe = "palette";
}
static void make_init_colors(Rng& r, FuzzCase& c) {
    x87_setup(r, c, 0);                     // (brightness is x87: the FPU set up the same for both)
    gnw_colour_setup(r);
    for (int i = 0; i < 256; i++) G(uint32_t, 0x464e90 + i * 4) = 0;
    pal_setup(r, c);
    G(uint32_t, 0x45bfe4) = r.chance(10) ? 1 : 0;
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
    c.describe = "init";
}
static void make_colour_regs(Rng& r, FuzzCase& c) {    // EAX a colour (or a level), EDX a colour
    gnw_colour_full_setup(r, c);
    uint32_t a = r.chance(80) ? (uint32_t)r.range(0, 255) : r.next();
    if (r.chance(30)) a = (uint32_t)r.range(0, 0x1ffff);               // calculate_color's level
    c.args = {a, r.chance(80) ? (uint32_t)r.range(0, 255) : r.next(), r.next(), r.next(), c.stack};
    c.describe = "eax " + std::to_string(a);
}
static void make_calculate_color(Rng& r, FuzzCase& c) {
    gnw_colour_full_setup(r, c);
    c.args = {(uint32_t)r.range(0, 0x1ffff), r.chance(80) ? (uint32_t)r.range(0, 255) : r.next(), r.next(), r.next(), c.stack};
    c.describe = "level " + std::to_string(c.args.eax);
}
static void make_set_system_palette(Rng& r, FuzzCase& c) {
    gnw_colour_full_setup(r, c);
    uint8_t* p = c.buffer(0x300, "the palette", false);
    for (int i = 0; i < 0x300; i++) p[i] = (uint8_t)r.next();
    c.args = {(uint32_t)p, r.next(), r.next(), r.next(), c.stack};
    c.describe = "palette";
}
static void make_build_blend_table(Rng& r, FuzzCase& c) {
    gnw_colour_full_setup(r, c);
    uint8_t* t = c.buffer(0x1000, "the blend table");
    c.args = {(uint32_t)t, r.chance(80) ? (uint32_t)r.range(0, 255) : r.next(), r.next(), r.next(), c.stack};
    c.describe = "colour " + std::to_string(c.args.edx & 0xff);
}
static void make_free_default(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    c.args = {r.chance(10) ? 0 : fuzz_original("malloc", (uint32_t)r.range(1, 100)), r.next(), r.next(), r.next(), c.stack};
    c.describe = "block";
}
// the inverse table's build: a palette of 8-bit RGB, which entries to skip
static void make_build_inverse_table(Rng& r, FuzzCase& c) {
    gnw_colour_full_setup(r, c);
    uint8_t* pal = c.buffer(0x300, "the palette", false);
    for (int i = 0; i < 0x300; i++) pal[i] = (uint8_t)r.next();
    uint8_t* skip = 0;
    if (r.chance(50)) {
        skip = c.buffer(0x100, "skip", false);
        for (int i = 0; i < 0x100; i++) skip[i] = (uint8_t)(r.chance(20) ? 1 : 0);
    }
    c.args = {(uint32_t)pal, (uint32_t)skip, r.next(), r.next(), c.stack};
    c.describe = skip ? "with skips" : "all";
}
// The search's state as build_inverse_table leaves it before a colour's red loop: one colour's cell
// and distances, the distance cube part-filled (as after some colours)
static uint32_t* inv_setup(Rng& r, FuzzCase& c) {
    gnw_colour_full_setup(r, c);
    uint32_t* dist = (uint32_t*)c.buffer(0x20000, "the distances");
    for (int i = 0; i < 0x8000; i++) dist[i] = r.chance(60) ? 0xffffffff : r.next() % 3000;
    G(uint32_t, 0x49d39c) = 0x20; G(uint32_t, 0x49d3a0) = 0x40; G(uint32_t, 0x49d3e0) = 0x20;
    G(uint32_t, 0x49d3e4) = 0x400; G(uint32_t, 0x49d398) = 8;
    uint32_t i = (uint32_t)r.range(0, 255);
    G(uint32_t, 0x49d394) = i;
    int32_t rr = r.range(0, 255), gg = r.range(0, 255), bb = r.range(0, 255);
    int32_t cr = rr >> 3, cg = gg >> 3, cb = bb >> 3;
    G(uint32_t, 0x49d3cc) = cr; G(uint32_t, 0x49d3bc) = cg; G(uint32_t, 0x49d3c0) = cb;
    int32_t dr = rr - (cr * 8 + 4), dg = gg - (cg * 8 + 4), db = bb - (cb * 8 + 4);
    G(uint32_t, 0x49d3c8) = (uint32_t)(dr * dr) / 9 + (uint32_t)(dg * dg) / 0x24 + (uint32_t)(db * db);
    G(uint32_t, 0x49d3a4) = (uint32_t)((0x40 * (cr + 1) - rr * 8) * 2);
    G(uint32_t, 0x49d3ac) = (uint32_t)((0x40 * (cg + 1) - gg * 8) * 2);
    G(uint32_t, 0x49d3a8) = (uint32_t)((0x40 * (cb + 1) - bb * 8) * 2);
    uint32_t at = (uint32_t)(cr * 0x400 + cg * 0x20 + cb);
    G(uint32_t, 0x49d3b4) = (uint32_t)(dist + at);
    G(uint32_t, 0x49d3b8) = 0x495390 + at;
    c.describe = "colour " + std::to_string(i) + " rgb " + std::to_string(rr) + "," + std::to_string(gg) + "," + std::to_string(bb);
    return dist;
}
static void make_inv_red(Rng& r, FuzzCase& c) { inv_setup(r, c); c.args = {r.next(), r.next(), r.next(), r.next(), c.stack}; }
// the green loop as the red one starts it (or, EAX 0, carrying on from where the last row left it)
static void make_inv_green(Rng& r, FuzzCase& c) {
    inv_setup(r, c);
    G(uint32_t, 0x49d3d0) = G(uint32_t, 0x49d3c8);
    G(uint32_t, 0x49d3b0) = G(uint32_t, 0x49d3b4);
    G(uint32_t, 0x49d3d4) = G(uint32_t, 0x49d3b8);
    uint32_t first = r.chance(70) ? 1 : 0;
    G(uint32_t, 0x49d714) = G(uint32_t, 0x49d3bc);
    G(uint32_t, 0x49d70c) = 0x1f;
    G(uint32_t, 0x49d710) = 0;
    G(uint32_t, 0x49d708) = G(uint32_t, 0x49d3ac);
    c.args = {first, r.next(), r.next(), r.next(), c.stack};
}
static void make_inv_blue(Rng& r, FuzzCase& c) {
    inv_setup(r, c);
    G(uint32_t, 0x49d3dc) = G(uint32_t, 0x49d3c8);
    G(uint32_t, 0x49d3c4) = G(uint32_t, 0x49d3b4);
    G(uint32_t, 0x49d3d8) = G(uint32_t, 0x49d3b8);
    uint32_t first = r.chance(70) ? 1 : 0;
    G(uint32_t, 0x49d724) = G(uint32_t, 0x49d3c0);
    G(uint32_t, 0x49d71c) = 0x1f;
    G(uint32_t, 0x49d720) = 0;
    G(uint32_t, 0x49d718) = G(uint32_t, 0x49d3a8);
    c.args = {first, r.next(), r.next(), r.next(), c.stack};
}

// free_color_blend_table: mostly a colour that has a table (its count 1, 2 or 3)
static void make_free_blend(Rng& r, FuzzCase& c) {
    make_colour_regs(r, c);
    std::vector<uint32_t> have;
    for (uint32_t i = 0; i < 256; i++) if (G(uint32_t, 0x464e90 + i * 4)) have.push_back(i);
    if (!have.empty() && r.chance(75)) c.args.eax = have[r.next() % have.size()] | (r.chance(20) ? r.next() & ~0xffu : 0);
    c.describe = "colour " + std::to_string(c.args.eax & 0xff);
}

// ---- GNW 2.2b: memory (memchk), assoc arrays ------------------------------------------------------------
// GNW's allocator as the startup leaves it (memchk), the counters part-way
static void gnw_mem_setup(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    G(uint32_t, 0x45c4f8) = 0x4444b8;               // gnw_my_malloc
    G(uint32_t, 0x45c4fc) = 0x444550;               // memchk_realloc
    G(uint32_t, 0x45c500) = 0x444638;               // memchk_free
    G(uint32_t, 0x45c504) = (uint32_t)r.range(0, 50);
    G(uint32_t, 0x45c508) = G(uint32_t, 0x45c504) + (uint32_t)r.range(0, 5);
    G(uint32_t, 0x45c50c) = (uint32_t)r.range(0, 100000);
    G(uint32_t, 0x45c510) = G(uint32_t, 0x45c50c) + (uint32_t)(r.chance(50) ? 0 : r.range(0, 1000));
}
static uint32_t gnw_block(Rng& r) {
    uint32_t p = gnw_alloc((uint32_t)r.range(1, 200));
    if (p && r.chance(10)) G(uint8_t, p - 4 + r.range(0, 3)) ^= 0xff;                  // the header stomped
    if (p && r.chance(10)) G(uint8_t, p - 8 + G(uint32_t, p - 8) - 4) ^= 0x5a;         // the footer stomped
    return p;
}
static void make_gnw_mem(Rng& r, FuzzCase& c) {    // EAX a size or a block, EDX a size
    gnw_mem_setup(r, c);
    uint32_t size = r.chance(10) ? 0 : (uint32_t)(r.chance(80) ? r.range(1, 300) : r.range(1, 20000));
    uint32_t block = r.chance(15) ? 0 : gnw_block(r);
    bool use_block = r.chance(50);
    c.args = {use_block ? block : size, r.chance(15) ? 0 : (uint32_t)r.range(1, 400), r.next(), r.next(), c.stack};
    c.describe = use_block ? "a block" : "size " + std::to_string(size);
}
static void make_gnw_mem_block(Rng& r, FuzzCase& c) { // memchk_realloc/free/validate: EAX a block (or 0)
    gnw_mem_setup(r, c);
    uint32_t block = r.chance(10) ? 0 : gnw_block(r);
    c.args = {block, r.chance(15) ? 0 : (uint32_t)(r.chance(80) ? r.range(1, 400) : r.range(1, 20000)), r.next(), r.next(), c.stack};
    c.describe = block ? "a block" : "null";
}
static void make_prep_block(Rng& r, FuzzCase& c) {  // (memory, size)
    uint32_t n = (uint32_t)r.range(12, 200);
    uint8_t* b = c.buffer(n, "the block");
    c.args = {(uint32_t)b, n, r.next(), r.next(), c.stack};
    c.describe = std::to_string(n) + " bytes";
}

// assoc arrays: sorted keys (malloc'd), optional values
static const char* const k_assoc_words[] = {"apple", "Apple (2)", "apple [x]", "apple/TL", "applesauce", "banana",
    "BANANA", "cherry", "cherry pie", "date", "elder", "fig", "grape", "grape (red)", "kiwi", "lemon", "lime", "mango",
    "", "a", "z", "zz top"};
static void assoc_setup(Rng& r, FuzzCase& c) {
    heap_setup(r, c);
    G(uint32_t, 0x45c5a8) = 0x449ed0;
    G(uint32_t, 0x45c5ac) = 0x449ed8;
    G(uint32_t, 0x45c5b0) = 0x449ee0;
}
static uint32_t* make_assoc(Rng& r, FuzzCase& c, bool valid = true) {
    uint32_t* a = (uint32_t*)c.buffer(0x28, "the array");
    for (int i = 0; i < 10; i++) a[i] = r.next();
    if (!valid && r.chance(50)) return a;
    std::vector<std::string> keys;
    int n = r.range(0, 12);
    for (int i = 0; i < n; i++) {
        std::string k = k_assoc_words[r.range(0, 21)];
        bool dup = false;
        for (auto& x : keys) if (!_stricmp(x.c_str(), k.c_str())) dup = true;
        if (!dup) keys.push_back(k);
    }
    std::sort(keys.begin(), keys.end(), [](const std::string& x, const std::string& y) { return _stricmp(x.c_str(), y.c_str()) < 0; });
    uint32_t vsize = r.chance(40) ? 0 : (uint32_t)r.range(1, 16);
    int cap = (int)keys.size() + r.range(0, 4);
    a[0] = 0xfebafeba; a[1] = (uint32_t)keys.size(); a[2] = (uint32_t)cap; a[3] = vsize;
    for (int i = 4; i < 9; i++) a[i] = 0;
    a[9] = cap ? fuzz_original("malloc", (uint32_t)cap * 8) : 0;
    for (size_t i = 0; i < keys.size(); i++) {
        uint32_t k = fuzz_original("malloc", (uint32_t)keys[i].size() + 1);
        strcpy((char*)k, keys[i].c_str());
        G(uint32_t, a[9] + i * 8) = k;
        uint32_t v = 0;
        if (vsize && r.chance(80)) { v = fuzz_original("malloc", vsize); memset((void*)v, 0x5c, vsize); }
        G(uint32_t, a[9] + i * 8 + 4) = v;
    }
    return a;
}
static void make_assoc_init(Rng& r, FuzzCase& c) {      // (array, capacity, value size, hooks)
    assoc_setup(r, c);
    uint32_t* a = (uint32_t*)c.buffer(0x28, "the array");
    for (int i = 0; i < 10; i++) a[i] = r.next();
    uint32_t* hooks = 0;
    if (r.chance(50)) { hooks = (uint32_t*)c.buffer(20, "hooks", false); for (int i = 0; i < 5; i++) hooks[i] = r.next(); }
    c.args = {(uint32_t)a, (uint32_t)(r.chance(80) ? r.range(0, 30) : r.range(0, 5000)), (uint32_t)r.range(0, 32), (uint32_t)hooks, c.stack};
    c.describe = "capacity " + std::to_string((int)c.args.edx);
}
static void make_assoc_ops(Rng& r, FuzzCase& c) {       // free, search, find_index (EBX the index's place)
    assoc_setup(r, c);
    uint32_t* a = make_assoc(r, c, r.chance(90));
    char* key = (char*)c.buffer(32, "the key", false);
    std::string k = k_assoc_words[r.range(0, 21)];
    if (r.chance(30)) for (auto& ch : k) ch = (char)toupper((unsigned char)ch);
    if (r.chance(20) && !k.empty()) k.resize(r.range(0, (int)k.size()));
    strcpy(key, k.c_str());
    c.args = {(uint32_t)a, (uint32_t)key, (uint32_t)c.buffer(4, "the index"), r.next(), c.stack};
    c.describe = "\"" + k + "\" in " + std::to_string((int)a[1]) + " keys";
}
// a file of big-endian ints and entries for the readers; EAX the stream
static uint32_t g_iob_saved[0x1a * 20 / 4];
static void stdio_reset() {                           // Watcom's FILEs as the image starts: no open list, no free list
    static bool saved = false;
    if (!saved) { memcpy(g_iob_saved, (void*)0x45ca54, sizeof g_iob_saved); saved = true; }
    memcpy((void*)0x45ca54, g_iob_saved, sizeof g_iob_saved);
    G(uint32_t, 0x4a606c) = 0;
    G(uint32_t, 0x4a6064) = 0;
}
static uint32_t open_file_with(Rng& r, FuzzCase& c, const std::vector<uint8_t>& bytes) {
    stdio_reset();
    FuzzFs& fs = const_cast<FuzzFs&>(fuzz_fs());
    FuzzFs::File& f = fs.files[0];
    f.used = 1;
    strcpy(f.name, "a.txt");
    f.attrs = 0x20;
    f.size = (uint32_t)std::min(bytes.size(), sizeof f.data);
    memcpy(f.data, bytes.data(), f.size);
    char* name = (char*)c.buffer(8, "a name", false);
    strcpy(name, "a.txt");
    char* mode = (char*)c.buffer(4, "a mode", false);
    strcpy(mode, "rb");
    return fuzz_original("fopen", (uint32_t)name, (uint32_t)mode);
}
static void be32(std::vector<uint8_t>& v, uint32_t x) { for (int s = 24; s >= 0; s -= 8) v.push_back((uint8_t)(x >> s)); }
static void make_assoc_file(Rng& r, FuzzCase& c) {      // read_header(f, a), load(f, a, arg); read_int32(f, &out)
    assoc_setup(r, c);
    std::vector<uint8_t> d;
    int n = r.range(0, 8), vsize = r.chance(40) ? 0 : r.range(1, 12);
    be32(d, (uint32_t)n);
    be32(d, (uint32_t)(n + r.range(0, 3) - (r.chance(5) ? n + 1 : 0)));
    be32(d, (uint32_t)vsize);
    be32(d, r.next());
    for (int i = 0; i < n; i++) {
        std::string k = k_assoc_words[r.range(0, 21)];
        d.push_back((uint8_t)k.size());
        for (char ch : k) d.push_back((uint8_t)ch);
        for (int j = 0; j < vsize; j++) d.push_back((uint8_t)r.next());
    }
    if (r.chance(15)) d.resize(r.range(0, (int)d.size()));
    io_setup(r, c);
    G(uint32_t, 0x45c5a8) = 0x449ed0; G(uint32_t, 0x45c5ac) = 0x449ed8; G(uint32_t, 0x45c5b0) = 0x449ee0;
    uint32_t fp = open_file_with(r, c, d);
    uint32_t* a = make_assoc(r, c, r.chance(95));
    c.args = {fp, (uint32_t)a, r.next(), r.next(), c.stack};
    c.describe = std::to_string(n) + " entries, value size " + std::to_string(vsize) + ", " + std::to_string(d.size()) + " bytes";
}
static void make_assoc_prefix(Rng& r, FuzzCase& c) {    // find_prefix(a, prefix, from)
    make_assoc_ops(r, c);
    int32_t n = (int32_t)G(uint32_t, c.args.eax + 4);
    c.args.ebx = (uint32_t)(r.chance(50) ? -1 : r.range(-1, n < 0 || n > 64 ? 0 : n));
}
static void make_assoc_int(Rng& r, FuzzCase& c) {
    make_assoc_file(r, c);
    c.args.edx = (uint32_t)c.buffer(4, "the int");
}

static void make_raw_realloc(Rng& r, FuzzCase& c) {    // the C heap's realloc(block or 0, size)
    heap_setup(r, c);
    uint32_t b = r.chance(15) ? 0 : fuzz_original("malloc", (uint32_t)r.range(1, 200));
    c.args = {b, r.chance(10) ? 0 : (uint32_t)r.range(1, 500), r.next(), r.next(), c.stack};
    c.describe = b ? "a block" : "null";
}

static void make_validate_block(Rng& r, FuzzCase& c) {  // EAX the block's header (8 before the data)
    gnw_mem_setup(r, c);
    uint32_t p = gnw_block(r);
    if (!p) p = gnw_alloc(8);
    c.args = {p - 8, r.next(), r.next(), r.next(), c.stack};
    c.describe = "a block";
}

// ---- GNW 2.2b: the db file layer --------------------------------------------------------------------------
// A DAT built here: the directory tree as GNW's assoc dumps (directories, then each one's files with
// 16-byte entries {flags, offset, size, packed}), then the files' bytes: stored (0x20), LZSS whole (0x10,
// or flags 0), or LZSS in blocks (0x40: big-endian block heads, bit 15 for a stored block)
struct LzssOut { std::vector<uint8_t> packed; uint32_t size; std::vector<uint32_t> ends; };   // ends: where each group stops
static LzssOut lzss_encode(Rng& r, int groups) {      // valid streams of whole groups: the decoded size known
    LzssOut o{{}, 0, {}};
    for (int g = 0; g < groups; g++) {
        uint8_t flags = (uint8_t)r.next();
        if (r.chance(30)) flags = 0xff;
        o.packed.push_back(flags);
        for (int b = 0; b < 8; b++) {
            if (flags >> b & 1) {
                o.packed.push_back((uint8_t)(r.chance(15) ? 13 : r.chance(15) ? 10 : r.chance(60) ? r.range('a', 'z') : r.next()));
                o.size++;
                continue;
            }
            uint32_t off = (uint32_t)r.range(0, 0xfff), len = (uint32_t)r.range(0, 15);
            o.packed.push_back((uint8_t)off);
            o.packed.push_back((uint8_t)((off >> 4 & 0xf0) | len));
            o.size += len + 3;
        }
        o.ends.push_back((uint32_t)o.packed.size());
    }
    return o;
}
struct DatEntry { std::string dir, name; uint32_t flags, size; std::vector<uint8_t> data; uint32_t offset; };
static const char* const k_dat_dirs[] = {".", "ART", "SND"};
static const char* const k_dat_names[] = {"A.TXT", "B.BIN", "LONGNAME.DAT", "X", "ZZ.PAL"};
static std::vector<uint8_t> build_dat(Rng& r, std::vector<DatEntry>& files) {
    files.clear();
    int ndirs = r.range(1, 3);
    for (int d = 0; d < ndirs; d++) {
        int nf = r.range(0, 3);
        std::vector<std::string> names;
        for (int k = 0; k < nf; k++) {
            std::string n = k_dat_names[r.range(0, 4)];
            if (std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n);
        }
        std::sort(names.begin(), names.end(), [](const std::string& x, const std::string& y) { return _stricmp(x.c_str(), y.c_str()) < 0; });
        for (auto& n : names) {
            DatEntry e{k_dat_dirs[d], n, 0, 0, {}, 0};
            int kind = r.range(0, 3);
            if (kind == 0) {                                    // stored
                e.flags = 0x20;
                e.size = (uint32_t)r.range(0, 300);
                for (uint32_t i = 0; i < e.size; i++) e.data.push_back((uint8_t)(r.chance(10) ? '\r' : r.chance(10) ? '\n' : r.range('0', 'z')));
            } else if (kind == 1 || kind == 2) {                // LZSS whole (flags 0 means the same)
                e.flags = kind == 1 ? 0x10 : 0;
                LzssOut z = lzss_encode(r, r.range(0, 12));
                e.data = z.packed;
                e.size = z.size;
            } else {                                            // LZSS blocks
                e.flags = 0x40;
                e.size = 0;
                for (int b = r.range(1, 3); b > 0; b--) {
                    if (r.chance(40)) {
                        uint32_t n = (uint32_t)r.range(1, 200);
                        e.data.push_back((uint8_t)((0x8000 | n) >> 8)); e.data.push_back((uint8_t)n);
                        for (uint32_t i = 0; i < n; i++) e.data.push_back((uint8_t)r.next());
                        e.size += n;
                    } else {
                        LzssOut z = lzss_encode(r, r.chance(30) ? r.range(60, 110) : r.range(1, 8));   // (110 groups: < 0x4000 out)
                        e.data.push_back((uint8_t)(z.packed.size() >> 8)); e.data.push_back((uint8_t)z.packed.size());
                        e.data.insert(e.data.end(), z.packed.begin(), z.packed.end());
                        e.size += z.size;
                    }
                }
            }
            files.push_back(e);
        }
    }
    // the header, then the data (offsets known once the header's length is)
    auto header = [&](uint32_t data_at) {
        std::vector<uint8_t> h;
        be32(h, (uint32_t)ndirs); be32(h, (uint32_t)ndirs); be32(h, 0x28); be32(h, 0x12345678);
        for (int d = 0; d < ndirs; d++) {
            std::string n = k_dat_dirs[d];
            h.push_back((uint8_t)n.size());
            for (char ch : n) h.push_back((uint8_t)ch);
            for (int k = 0; k < 0x28; k++) h.push_back((uint8_t)k);
        }
        uint32_t at = data_at;
        for (int d = 0; d < ndirs; d++) {
            std::vector<DatEntry*> in;
            for (auto& e : files) if (e.dir == k_dat_dirs[d]) in.push_back(&e);
            be32(h, (uint32_t)in.size()); be32(h, (uint32_t)in.size()); be32(h, 0x10); be32(h, 0);
            for (auto* e : in) {
                h.push_back((uint8_t)e->name.size());
                for (char ch : e->name) h.push_back((uint8_t)ch);
                e->offset = at;
                be32(h, e->flags); be32(h, at); be32(h, e->size); be32(h, (uint32_t)e->data.size());
                at += (uint32_t)e->data.size();
            }
        }
        return h;
    };
    std::vector<uint8_t> h = header(0);
    h = header((uint32_t)h.size());
    for (auto& e : files) h.insert(h.end(), e.data.begin(), e.data.end());
    h.insert(h.end(), 256, 0);                      // (room past the end: a read with the progress callback on
    return h;                                       //  loops forever at the end of a file, in the original too)
}
// the fake disk: "B.DAT" the archive, two loose files (the patches directory is the current one)
static std::vector<DatEntry> g_dat;
static void put_fake_file(int slot, const char* name, const std::vector<uint8_t>& bytes) {
    FuzzFs& fs = const_cast<FuzzFs&>(fuzz_fs());
    FuzzFs::File& f = fs.files[slot];
    f.used = 1;
    strcpy(f.name, name);
    f.attrs = 0x20;
    f.size = (uint32_t)std::min(bytes.size(), sizeof f.data);
    memcpy(f.data, bytes.data(), f.size);
}
static uint32_t* g_progress_calls;                  // (a compared buffer of the case's)
static uint32_t __cdecl db_progress_in(const WatcomArgs& a) { (void)a; ++*g_progress_calls; return 0; }
WATCOM_ENTRY(db_progress_thunk, db_progress_in, 0)
static void db_normalize() {                        // init_database's fifth dir hook: the original's stack garbage
    for (int i = 0; i < 10; i++) {
        uint32_t db = G(uint32_t, 0x4a39b0 + i * 4);
        if (db < 0x10000 || db == 0xffffffff || G(uint32_t, db + 0x3c) < 0x10000) continue;   // (the generators' fake slots)
        for (uint32_t k = 0; k < G(uint32_t, db + 0x18) && k < 16; k++) G(uint32_t, G(uint32_t, db + 0x3c) + k * 0x28 + 0x20) = 0;
    }
}
static char* db_text(FuzzCase& c, const std::string& s) {
    char* t = (char*)c.buffer((uint32_t)s.size() + 1, "a name", false);
    strcpy(t, s.c_str());
    return t;
}
static std::string db_some_name(Rng& r) {
    if (!g_dat.empty() && r.chance(60)) {
        const DatEntry& e = g_dat[r.next() % g_dat.size()];
        std::string n = (e.dir == "." ? (r.chance(50) ? "" : ".\\") : e.dir + "\\") + e.name;
        if (r.chance(20)) for (auto& ch : n) ch = (char)tolower((unsigned char)ch);
        return n;
    }
    static const char* const loose[] = {"a.txt", "loose.bin", "nothere", "@a.txt", "ART\\NONE", "c\\deep"};
    return loose[r.range(0, 5)];
}
// The world before a db call: GNW's allocators, a DAT and loose files on the fake disk, a database (or
// not) made by the original, streams open on it with some reading done
static uint32_t db_setup(Rng& r, FuzzCase& c, bool with_db = true, int streams = -1) {
    io_setup(r, c);
    stdio_reset();
    gnw_stub_platform();
    G(uint32_t, 0x45c4f8) = 0x4444b8; G(uint32_t, 0x45c4fc) = 0x444550; G(uint32_t, 0x45c500) = 0x444638;
    G(uint32_t, 0x45c5a8) = 0x449ed0; G(uint32_t, 0x45c5ac) = 0x449ed8; G(uint32_t, 0x45c5b0) = 0x449ee0;
    G(uint32_t, 0x45c494) = 0x442084; G(uint32_t, 0x45c498) = 0x44208c; G(uint32_t, 0x45c49c) = 0x442094;
    for (int i = 0; i < 10; i++) G(uint32_t, 0x4a39b0 + i * 4) = 0;
    G(uint32_t, 0x45c48c) = 0;
    G(uint32_t, 0x45c4a0) = r.chance(50) ? 1 : 0;
    G(uint32_t, 0x45c4a8) = (uint32_t)r.range(1, 64);
    G(uint32_t, 0x45c4a4) = (uint32_t)r.range(0, (int)G(uint32_t, 0x45c4a8) - 1);
    G(uint32_t, 0x45c4ac) = r.chance(40) ? (uint32_t)db_progress_thunk : 0;
    g_progress_calls = (uint32_t*)c.buffer(4, "progress calls");
    *g_progress_calls = 0;
    put_fake_file(1, "B.DAT", build_dat(r, g_dat));
    std::vector<uint8_t> loose;
    for (int i = r.range(400, 800); i > 0; i--) loose.push_back((uint8_t)(r.chance(8) ? '\r' : r.chance(8) ? '\n' : r.range(' ', 'z')));
    put_fake_file(0, "a.txt", loose);
    put_fake_file(2, "loose.bin", std::vector<uint8_t>(loose.rbegin(), loose.rend()));
    c.normalize = db_normalize;
    if (!with_db) return 0;
    char* dat = db_text(c, "B.DAT");
    char* patches = db_text(c, r.chance(80) ? "" : "c");
    uint32_t db = fuzz_original_at(0x43e750, r.chance(90) ? (uint32_t)dat : 0, r.chance(50) ? 0 : (uint32_t)db_text(c, r.chance(50) ? "ART" : "\\SND"),
                                   r.chance(90) ? (uint32_t)patches : 0, 0, "gnw_db_init");
    for (int k = streams < 0 ? r.range(0, 4) : streams; k > 0; k--) {
        static const char* const modes[] = {"rb", "rt", "r", "wb", "a", "r+"};
        uint32_t s = fuzz_original_at(0x43f134, (uint32_t)db_text(c, db_some_name(r)), (uint32_t)db_text(c, modes[r.range(0, 5)]), 0, 0, "gnw_db_fopen");
        if (!s || (G(uint32_t, s + 4) & 1 && G(uint32_t, s + 4) & 4)) continue;
        for (int op = r.range(0, 4); op > 0; op--) {
            if (r.chance(60)) fuzz_original_at(0x43fa10, s, 0, 0, 0, "gnw_db_fgetc");
            else fuzz_original_at(0x43fd08, s, (uint32_t)r.range(0, 40), (uint32_t)r.range(0, 1), 0, "gnw_db_fseek");
        }
    }
    return db;
}
static uint32_t db_some_stream(Rng& r) {             // an open stream of the current database, or 0
    uint32_t db = G(uint32_t, 0x45c48c);
    if (!db || r.chance(5)) return 0;
    std::vector<uint32_t> open;
    for (int i = 0; i < 10; i++) if (G(uint8_t, db + 0x4c + i * 0x24)) open.push_back(db + 0x44 + i * 0x24);
    return open.empty() ? 0 : open[r.next() % open.size()];
}
static void make_db_stream(Rng& r, FuzzCase& c) {      // fgetc/ftell/rewind/fclose/filelength/preload(s); fputc(c, s)
    db_setup(r, c, true, r.range(1, 4));
    uint32_t s = db_some_stream(r);
    c.args = {s, s, r.next() & 0x1ff, r.next(), c.stack};
    c.describe = s ? "a stream, flags 0x" + std::to_string(G(uint32_t, s + 4)) : "no stream";
}
static void make_db_fputc(Rng& r, FuzzCase& c) {
    make_db_stream(r, c);
    c.args.eax = (uint32_t)r.range(0, 255);
}
static void make_db_fread(Rng& r, FuzzCase& c) {       // (buf, size, count, s); read(s, buf, n)
    db_setup(r, c, true, r.range(1, 4));
    uint32_t s = db_some_stream(r);
    uint32_t size = (uint32_t)(r.chance(60) ? 1 : r.range(1, 8)), count = (uint32_t)r.range(0, 80);
    if (G(uint32_t, 0x45c4ac) && s && (G(uint32_t, s + 4) & 0x24) && size * count > 100) count = 100 / size;   // (see build_dat)
    if (s && (G(uint32_t, s + 4) & 4)) G(uint32_t, 0x45c4ac) = 0;   // (a disk file's end loops with it on: make_db_fread_disk)
    uint8_t* buf = c.buffer(size * count + 16, "the read");
    if (r.chance(3)) buf = 0;
    c.args = {(uint32_t)buf, size, count, s, c.stack};
    char t[120];
    uint32_t file = s && (G(uint32_t, s + 4) & 4) ? G(uint32_t, s + 0xc) : 0;
    sprintf(t, "%u x %u, stream flags 0x%x left %u, progress %s every %u, FILE flags 0x%x handle %d", size, count,
            s ? G(uint32_t, s + 4) : 0, s ? G(uint32_t, s + 0x10) : 0, G(uint32_t, 0x45c4ac) ? "on" : "off",
            G(uint32_t, 0x45c4a8), file ? G(uint16_t, file + 0xc) : 0, file ? (int)G(uint32_t, file + 0x10) : -1);
    c.describe = t;
}
static void make_db_read(Rng& r, FuzzCase& c) {
    make_db_fread(r, c);
    uint32_t buf = c.args.eax, n = c.args.edx * c.args.ebx, s = c.args.ecx;
    c.args = {s, buf, n, r.next(), c.stack};
}
static void make_db_fgets(Rng& r, FuzzCase& c) {       // (buf, n, s)
    db_setup(r, c, true, r.range(1, 4));
    uint32_t s = db_some_stream(r);
    uint32_t n = (uint32_t)r.range(1, 60);         // (0: n - 1 wraps, and both sides copy the rest of the line past it)
    c.args = {(uint32_t)c.buffer(n + 8, "the line"), n, s, r.next(), c.stack};
    c.describe = "n " + std::to_string(n);
}
static void make_db_fseek(Rng& r, FuzzCase& c) {       // (s, offset, whence)
    db_setup(r, c, true, r.range(1, 4));
    uint32_t s = db_some_stream(r);
    int32_t off = r.chance(70) ? r.range(-20, 400) : (int32_t)r.next();
    if (s && !(G(uint32_t, s + 4) & 4) && r.chance(50)) off = r.range(-20, (int32_t)G(uint32_t, s + 0xc) + 20);   // across the file
    c.args = {s, (uint32_t)off, (uint32_t)r.range(0, 3), r.next(), c.stack};
    c.describe = "offset " + std::to_string(off) + " whence " + std::to_string((int)c.args.ebx);
}
static void make_db_typed(Rng& r, FuzzCase& c) {       // fread_short/int(s, &out); fwrite_byte/short/long(s, v)
    db_setup(r, c, true, r.range(1, 4));
    uint32_t s = db_some_stream(r);
    c.args = {s, r.chance(50) ? (uint32_t)c.buffer(4, "the value") : r.next(), r.next(), r.next(), c.stack};
    c.describe = "typed";
}
static void make_db_typed_read(Rng& r, FuzzCase& c) { make_db_typed(r, c); c.args.edx = (uint32_t)c.buffer(4, "the value"); }
static void make_db_open(Rng& r, FuzzCase& c) {        // fopen(name, mode); fopen_flags(name, flags)
    db_setup(r, c, r.chance(95), r.range(0, 9));
    static const char* const modes[] = {"rb", "rt", "r", "wb", "a", "r+", "", "x", "br"};
    c.args = {(uint32_t)db_text(c, db_some_name(r)), (uint32_t)db_text(c, modes[r.range(0, 8)]), r.next(), r.next(), c.stack};
    c.describe = std::string((char*)c.args.eax) + " \"" + (char*)c.args.edx + "\"";
}
static void make_db_open_flags(Rng& r, FuzzCase& c) {
    make_db_open(r, c);
    static const uint32_t fl[] = {0, 1, 0x10, 0x100, 0x200, 0x201, 0x110, 0x300};
    c.args.edx = fl[r.range(0, 7)];
}
static void make_db_lifecycle(Rng& r, FuzzCase& c) {   // db_init(dat, path, patches); close/close_database/
    uint32_t db = db_setup(r, c, r.chance(70), r.range(0, 3));   // patches(db); create_hash_table/reset(db)
    char* dat = db_text(c, r.chance(85) ? "B.DAT" : "none.dat");
    (void)dat;
    c.args = {db, r.chance(40) ? 0 : (uint32_t)db_text(c, r.chance(50) ? "ART" : "\\"),
              r.chance(30) ? 0 : (uint32_t)db_text(c, r.chance(70) ? "" : "c\\"), r.next(), c.stack};
    c.args.eax = db;
    c.describe = db ? "a database" : "none";
}
static void make_db_init(Rng& r, FuzzCase& c) {        // the db_init itself: (dat, path, patches)
    db_setup(r, c, r.chance(40), 0);
    c.args = {r.chance(85) ? (uint32_t)db_text(c, r.chance(85) ? "B.DAT" : "none.dat") : 0,
              r.chance(40) ? 0 : (uint32_t)db_text(c, r.chance(50) ? "ART" : "\\"),
              r.chance(30) ? 0 : (uint32_t)db_text(c, r.chance(70) ? "" : "c"), r.next(), c.stack};
    c.describe = "init";
}
static void make_db_init_database(Rng& r, FuzzCase& c) {   // (db, dat, path) on a fresh database
    db_setup(r, c, false);
    uint32_t* out = (uint32_t*)c.buffer(4, "the database", false);
    fuzz_original_at(0x441318, (uint32_t)out, 0, 0, 0, "gnw_db_create_database");
    c.args = {*out, r.chance(85) ? (uint32_t)db_text(c, r.chance(85) ? "B.DAT" : "none.dat") : 0,
              r.chance(40) ? 0 : (uint32_t)db_text(c, r.chance(50) ? "ART" : "\\"), r.next(), c.stack};
    c.describe = "init_database";
}
static void make_db_create_database(Rng& r, FuzzCase& c) {
    db_setup(r, c, false);
    for (int i = 0; i < 10; i++) if (r.chance(30)) G(uint32_t, 0x4a39b0 + i * 4) = 1;   // (some slots taken)
    c.args = {(uint32_t)c.buffer(4, "the database"), r.next(), r.next(), r.next(), c.stack};
    c.describe = "slots";
}
static void make_db_hash(Rng& r, FuzzCase& c) {        // add_hash_entry/search(db, name, sep, &out); string_to_index(name, sep, &out)
    uint32_t db = db_setup(r, c, true, 0);
    static const char* const names[] = {"a.txt", "A.TXT", "c\\deep\\file.ext", "", "x/y", "longer_name_here.dat"};
    c.args = {db, (uint32_t)db_text(c, names[r.range(0, 5)]), r.chance(70) ? '\\' : (uint32_t)r.range(0, 255),
              (uint32_t)c.buffer(4, "the result"), c.stack};
    c.describe = std::string((char*)c.args.edx);
}
static void make_db_hash_index(Rng& r, FuzzCase& c) {
    make_db_hash(r, c);
    c.args = {c.args.edx, c.args.ebx, c.args.ecx, r.next(), c.stack};
}
static void make_db_set_bit(Rng& r, FuzzCase& c) {     // (db, index, on)
    uint32_t db = db_setup(r, c, true, 0);
    if (db && db != 0xffffffff && G(uint32_t, db + 0x1ac))
        for (int i = 0; i < 0xfff; i++) G(uint8_t, G(uint32_t, db + 0x1ac) + i) = (uint8_t)r.next();
    c.args = {db, (uint32_t)(r.chance(80) ? r.range(0, 0x7fff) : r.range(-20, 0x8010)), (uint32_t)(r.chance(60) ? 1 : r.range(0, 3)), r.next(), c.stack};
    c.describe = "bit " + std::to_string((int)c.args.edx);
}
static void make_db_build_hash(Rng& r, FuzzCase& c) {  // (db, dir)
    uint32_t db = db_setup(r, c, true, 0);
    c.args = {db, (uint32_t)db_text(c, r.chance(70) ? "" : "c\\"), r.next(), r.next(), c.stack};
    c.describe = "build";
}
static void make_db_find_dir_entry(Rng& r, FuzzCase& c) {  // (name, &entry): an upper-case path
    db_setup(r, c, true, 0);
    std::string n = db_some_name(r);
    for (auto& ch : n) ch = (char)toupper((unsigned char)ch);
    char* t = (char*)c.buffer((uint32_t)n.size() + 1, "the name");
    strcpy(t, n.c_str());
    c.args = {(uint32_t)t, (uint32_t)c.buffer(16, "the entry"), r.next(), r.next(), c.stack};
    uint32_t db = G(uint32_t, 0x45c48c);
    c.describe = n + (db && G(uint32_t, db) ? " (a DAT open)" : " (no DAT)");
}
static void make_db_add_fp_rec(Rng& r, FuzzCase& c) {  // (FILE, buf, size, flags)
    db_setup(r, c, true, r.range(0, 9));
    char* dat = db_text(c, "B.DAT");
    char* rb = db_text(c, "rb");
    uint32_t f = fuzz_original("fopen", (uint32_t)dat, (uint32_t)rb);
    static const uint32_t fl[] = {1, 2, 5, 6, 0x11, 0x12, 0x21, 0x22, 0x41, 0x4a, 0x31, 0x1d};
    c.args = {f, fuzz_original("malloc", 0x4000), (uint32_t)r.range(0, 500), fl[r.range(0, 11)], c.stack};
    c.describe = "flags " + std::to_string(c.args.ecx);
}
static void make_db_find_empty(Rng& r, FuzzCase& c) {
    db_setup(r, c, true, r.range(0, 10));
    c.args = {r.chance(5) ? 0 : (uint32_t)c.buffer(4, "the index"), r.next(), r.next(), r.next(), c.stack};
    c.describe = "slots";
}
static void make_db_raw(Rng& r, FuzzCase& c) {         // fread_long/short_raw(FILE, &out); fwrite_long_raw(FILE, v); dir entries
    db_setup(r, c, false);
    static const char* const modes[] = {"rb", "r+b", "wb", "ab"};
    uint32_t f = fuzz_original("fopen", (uint32_t)db_text(c, r.chance(50) ? "a.txt" : "B.DAT"), (uint32_t)db_text(c, modes[r.range(0, 3)]));
    for (int k = r.range(0, 30); k > 0 && f; k--) fuzz_original("fgetc", f);
    uint32_t* v = (uint32_t*)c.buffer(16, "the value");
    for (int i = 0; i < 4; i++) v[i] = r.next();
    c.args = {f, (uint32_t)v, (uint32_t)(r.chance(85) ? 0x10 : r.range(0, 32)), r.next(), c.stack};
    c.describe = f ? "a FILE" : "no FILE";
}
static void make_db_raw_value(Rng& r, FuzzCase& c) { make_db_raw(r, c); c.args.edx = r.next(); }
static void make_db_thunk(Rng& r, FuzzCase& c) {       // db_malloc/free and the defaults: a size, a block or a string
    db_setup(r, c, false);
    uint32_t b = fuzz_original("malloc", (uint32_t)r.range(1, 100));
    if (b) strcpy((char*)b, "a string");
    c.args = {r.chance(50) ? (uint32_t)r.range(0, 500) : b, r.next(), r.next(), r.next(), c.stack};
    c.describe = "thunk";
}
static void make_db_free_thunk(Rng& r, FuzzCase& c) {
    db_setup(r, c, false);
    c.args = {r.chance(10) ? 0 : fuzz_original("malloc", (uint32_t)r.range(1, 100)), r.next(), r.next(), r.next(), c.stack};
    c.describe = "block";
}
static void make_db_strdup(Rng& r, FuzzCase& c) {
    db_setup(r, c, false);
    c.args = {(uint32_t)db_text(c, r.chance(50) ? "hello" : ""), r.next(), r.next(), r.next(), c.stack};
    c.describe = "string";
}
// the LZSS decoder on its own: a FILE at a stream's start, the output buffer big enough for it
static void make_lzss(Rng& r, FuzzCase& c) {
    db_setup(r, c, false);
    LzssOut z = lzss_encode(r, r.chance(40) ? r.range(100, 600) : r.range(0, 30));
    std::vector<uint8_t> bytes = z.packed;
    uint32_t packed = (uint32_t)bytes.size();
    if (r.chance(15) && !z.ends.empty()) packed = z.ends[r.next() % z.ends.size()];   // cut short, at a group's end
    for (int i = 0; i < 64; i++) bytes.push_back((uint8_t)r.next());        // (what follows in the file)
    put_fake_file(3, "z.lz", bytes);
    uint32_t f = fuzz_original("fopen", (uint32_t)db_text(c, "z.lz"), (uint32_t)db_text(c, "rb"));
    uint8_t* out = c.buffer(z.size + 18 * 16 + 64, "the output");
    c.args = {f, (uint32_t)out, packed, r.next(), c.stack};
    c.describe = std::to_string(packed) + " packed of " + std::to_string(z.packed.size()) + ", " + std::to_string(z.size) + " out";
}

// fread on a file from disk with the progress callback on: a fresh stream on a 2 KB file, short reads
static void make_db_fread_disk(Rng& r, FuzzCase& c) {
    db_setup(r, c, true, 0);
    std::vector<uint8_t> big;
    for (int i = 0; i < 2048; i++) big.push_back((uint8_t)(r.chance(8) ? 13 : r.chance(8) ? 10 : r.range(' ', 'z')));
    put_fake_file(0, "a.txt", big);
    uint32_t s = fuzz_original_at(0x43f134, (uint32_t)db_text(c, "a.txt"), (uint32_t)db_text(c, r.chance(50) ? "rb" : "rt"), 0, 0, "gnw_db_fopen");
    G(uint32_t, 0x45c4ac) = (uint32_t)db_progress_thunk;
    uint32_t size = (uint32_t)r.range(1, 4), count = (uint32_t)r.range(0, 200 / size);
    c.args = {(uint32_t)c.buffer(size * count + 16, "the read"), size, count, s, c.stack};
    c.describe = std::to_string(size) + " x " + std::to_string(count) + " from disk, progress every " + std::to_string(G(uint32_t, 0x45c4a8));
}

// fseek on a block-compressed file over 0x2000 bytes, freshly opened: the slow path (whole blocks, then the rest).
// Its own DAT: one directory ".", one file BIG.BIN of 2-3 compressed blocks of 0x2800..0x3f00 bytes each
static void make_db_fseek_blocks(Rng& r, FuzzCase& c) {
    db_setup(r, c, false);
    std::vector<uint8_t> data;
    uint32_t size = 0;
    for (int b = r.range(2, 3); b > 0; b--) {
        LzssOut z;
        do {                                         // whole groups until it lands in 0x2800..0x3f00
            z = lzss_encode(r, 0);
            while (z.size < 0x2800) {
                LzssOut g = lzss_encode(r, 1);
                z.packed.insert(z.packed.end(), g.packed.begin(), g.packed.end());
                z.size += g.size;
            }
        } while (z.size > 0x3f00);
        data.push_back((uint8_t)(z.packed.size() >> 8)); data.push_back((uint8_t)z.packed.size());
        data.insert(data.end(), z.packed.begin(), z.packed.end());
        size += z.size;
    }
    std::vector<uint8_t> d;
    auto dat = [&](uint32_t at) {
        d.clear();
        be32(d, 1); be32(d, 1); be32(d, 0x28); be32(d, 0);
        d.push_back(1); d.push_back('.');
        for (int k = 0; k < 0x28; k++) d.push_back(0);
        be32(d, 1); be32(d, 1); be32(d, 0x10); be32(d, 0);
        d.push_back(7); for (char ch : std::string("BIG.BIN")) d.push_back((uint8_t)ch);
        be32(d, 0x40); be32(d, at); be32(d, size); be32(d, (uint32_t)data.size());
    };
    dat(0);
    dat((uint32_t)d.size());
    d.insert(d.end(), data.begin(), data.end());
    d.insert(d.end(), 64, 0);
    put_fake_file(1, "B.DAT", d);
    g_dat.clear();
    uint32_t db = fuzz_original_at(0x43e750, (uint32_t)db_text(c, "B.DAT"), 0, (uint32_t)db_text(c, ""), 0, "gnw_db_init");
    uint32_t s = db && db != 0xffffffff ? fuzz_original_at(0x43f134, (uint32_t)db_text(c, "BIG.BIN"), (uint32_t)db_text(c, "rb"), 0, 0, "gnw_db_fopen") : 0;
    if (s && r.chance(40)) fuzz_original_at(0x43fa10, s, 0, 0, 0, "gnw_db_fgetc");
    int32_t off = r.range(0, (int32_t)size);
    c.args = {s, (uint32_t)off, r.chance(80) ? 0u : 1u, r.next(), c.stack};
    c.describe = std::string(s ? "" : "(not opened) ") + "block file of " + std::to_string(size) + ", to " + std::to_string(off);
}

// ---- GNW 2.2c: the keyboard --------------------------------------------------------------------------------
// The keyboard's state: keys down, the event ring, the locks, the layout, the key table, the vcr recording
static const uint8_t k_scans[] = {0x1e, 0x10, 0x30, 0x2e, 0x12, 0x17, 0x18, 0x16, 0x11, 0x2c, 0x15, 0x32, 0x27, 0x2a,
    0x36, 0x1d, 0x38, 0x3a, 0x45, 0x46, 0x1a, 0x0d, 0x29, 0x28, 0x02, 0x1c, 0x4b, 0x52, 0x53, 0x37, 0x4a, 0x4e, 0x9c,
    0xb5, 0xb8, 0xc8, 0xcb, 0xd3, 0xc6, 0x9d, 0x01, 0x39};
static uint8_t kb_scan(Rng& r) { return r.chance(85) ? k_scans[r.range(0, (int)sizeof k_scans - 1)] : (uint8_t)r.next(); }
// an event's byte 1: kb_simulate_key leaves the original's stack garbage there (nothing reads it)
static void kb_normalize() { for (int k = 0; k < 64; k++) G(uint8_t, 0x4a1ea0 + k * 4 + 1) = 0; }
static void kb_setup(Rng& r, FuzzCase& c, bool io = true) {
    if (io) io_setup(r, c);
    gnw_stub_platform();
    uint8_t* keys = (uint8_t*)0x4a2ba0;
    memset(keys, 0, 0x100);
    for (int k = r.range(0, 4); k > 0; k--) keys[kb_scan(r)] = (uint8_t)r.range(1, 2);
    if (r.chance(80)) keys[0xc6] = 0;
    G(uint8_t, 0x4a2ca8) = (uint8_t)r.range(0, 4);
    G(uint8_t, 0x45c3be) = (uint8_t)r.range(0, 7);
    G(uint8_t, 0x45c3a8) = (uint8_t)(r.chance(85) ? 1 : 0);
    G(uint32_t, 0x45c3ac) = r.next() & 1;
    G(uint32_t, 0x45c3b0) = r.chance(70) ? 0 : 1;
    G(uint16_t, 0x45c3bc) = r.chance(80) ? 0 : 0x80;
    static const uint32_t layouts[] = {0, 1, 2, 3, 4, 0, 1, 2, 3, 4, 5, 7, 0x100};
    G(uint32_t, 0x4a2ca4) = layouts[r.range(0, 12)];
    static const uint32_t decoders[] = {0x434104, 0x4343ac, 0x4348a4, 0x434ea8, 0x435150};
    G(uint32_t, 0x45c3c0) = decoders[r.range(0, 4)];
    // the ring: a few events in a row from the tail
    uint32_t t = (uint32_t)r.range(0, 63), n = (uint32_t)(r.chance(10) ? 0 : r.range(1, 6));
    G(uint32_t, 0x45c3b8) = t;
    G(uint32_t, 0x45c3b4) = (t + n) & 0x3f;
    if (r.chance(5)) G(uint32_t, 0x45c3b4) = (t + 63) & 0x3f;                 // full
    for (uint32_t k = 0; k < 64; k++) {
        uint8_t* e = (uint8_t*)(0x4a1ea0 + k * 4);
        e[0] = kb_scan(r);
        e[1] = (uint8_t)r.next();
        uint16_t m = (uint16_t)(r.chance(50) ? 0 : r.next() & 0x1ff);
        if (r.chance(30)) m |= 1;                                                   // Caps
        memcpy(e + 2, &m, 2);
    }
    // what the decoders look for, from the tail: a dead key, perhaps Shift, then a vowel; or a letter with Caps
    if (n >= 1 && r.chance(60)) {
        static const uint8_t dead[] = {0x1a, 0x0d, 0x29, 0x28}, vowels[] = {0x1e, 0x10, 0x12, 0x17, 0x18, 0x16, 0x2c, 0x15};
        uint8_t* e = (uint8_t*)(0x4a1ea0 + t * 4);
        if (r.chance(60)) {
            e[0] = dead[r.range(0, 3)];
            uint32_t k = 1;
            if (r.chance(30)) { ((uint8_t*)(0x4a1ea0 + ((t + k) & 0x3f) * 4))[0] = r.chance(50) ? 0x2a : 0x36; k++; }
            ((uint8_t*)(0x4a1ea0 + ((t + k) & 0x3f) * 4))[0] = vowels[r.range(0, 7)];
            G(uint32_t, 0x45c3b4) = (t + k + 1 + (uint32_t)r.range(0, 2)) & 0x3f;
        } else e[0] = vowels[r.range(0, 7)];
        if (r.chance(50)) e[2] |= 1;
    }
    // the key table: words, some 0xffff
    uint16_t* table = (uint16_t*)0x4a1fa0;
    for (int k = 0; k < 0x600; k++) table[k] = (uint16_t)(r.chance(20) ? 0xffff : r.range(0, 255));
    for (int k = 0; k < 256; k++) G(uint8_t, 0x4a2cb0 + k) = (uint8_t)(r.chance(80) ? k : r.next());   // DirectInput -> scan
    // the vcr: recording into a buffer (0x45c530 0), playing (1) or off
    G(uint32_t, 0x45c530) = (uint32_t)(r.chance(60) ? 0 : r.chance(50) ? 1 : 2);
    G(uint32_t, 0x45c528) = gnw_alloc(0x18 * 0x1000);       // (GNW's heap, whole: vcr_stop frees it, a dump writes it all)
    if (G(uint32_t, 0x45c528)) memset((void*)G(uint32_t, 0x45c528), 0, 0x18 * 0x1000);
    G(uint32_t, 0x45c52c) = (uint32_t)(r.chance(10) ? 0xfff : r.range(0, 7));
    G(uint32_t, 0x45c534) = r.next();
    G(uint32_t, 0x45c538) = r.next();
    G(uint8_t, 0x45c53c) = (uint8_t)r.next();
    c.normalize = kb_normalize;
}
static void make_kb(Rng& r, FuzzCase& c) {          // most of them: EAX a key or a layout
    kb_setup(r, c);
    // (keys are bytes: one past the table writes memory outside what the fuzz restores between the sides)
    uint32_t a = r.chance(70) ? kb_scan(r) | (r.chance(40) ? 0x80 : 0) : r.chance(50) ? 0xe0 : r.next() & 0xff;
    if (r.chance(15)) a = r.chance(60) ? 0x3a : r.chance(50) ? 0x45 : 0x46;      // the lock keys
    if (r.chance(15)) a = (uint32_t)r.range(0, 6);
    c.args = {a, (uint32_t)c.buffer(4, "the result"), r.next(), r.next(), c.stack};
    char t[160];
    uint16_t key = (uint16_t)a;
    if (key & 0x80) key &= 0x7f;
    key = (uint16_t)(key + G(uint16_t, 0x45c3bc));
    sprintf(t, "eax 0x%x, layout %u, key 0x%x at 0x%x = %u, held %u", a, G(uint32_t, 0x4a2ca4), key, 0x4a2ba0 + key, G(uint8_t, 0x4a2ba0 + key), G(uint8_t, 0x4a2ca8));
    c.describe = t;
}
static void make_kb_peek(Rng& r, FuzzCase& c) {     // (n, &event)
    kb_setup(r, c);
    c.args = {(uint32_t)r.range(-2, 66), (uint32_t)c.buffer(4, "the event"), r.next(), r.next(), c.stack};
    c.describe = "n " + std::to_string((int)c.args.eax);
}
static void make_kb_event(Rng& r, FuzzCase& c) {    // a DirectInput event {scan, down}
    kb_setup(r, c);
    uint8_t* e = c.buffer(8, "the event", false);
    e[0] = r.chance(80) ? kb_scan(r) : (uint8_t)r.next();
    e[1] = (uint8_t)(r.chance(50) ? 0 : r.range(1, 255));
    c.args = {(uint32_t)e, r.next(), r.next(), r.next(), c.stack};
    c.describe = "scan 0x" + std::to_string(e[0]) + (e[1] ? " down" : " up");
}

// ---- GNW 2.2c: text -----------------------------------------------------------------------------------------
// A font: {count, height, spacing, glyphs, bits}, glyphs {width, offset} (always 256 of them, the ones past the
// count random), the bits rows of (width + 7) / 8 bytes. As a file: the header, `count` glyphs, the bits.
struct FuzzFont { int32_t count, height, spacing; std::vector<int32_t> glyphs; std::vector<uint8_t> bits; };
static FuzzFont random_font(Rng& r) {
    FuzzFont f;
    f.count = r.chance(70) ? 256 : r.chance(80) ? r.range(1, 255) : r.range(0, 3);
    f.height = r.chance(10) ? r.range(0, 1) : r.range(2, 12);
    f.spacing = r.range(0, 3);
    int32_t at = 0;
    for (int k = 0; k < 256; k++) {
        const int32_t w = r.chance(5) ? 0 : r.range(1, r.chance(80) ? 9 : 16);
        f.glyphs.push_back(w);
        f.glyphs.push_back(at);
        at += ((w + 7) >> 3) * f.height;
    }
    for (int k = 0; k < at + 8; k++) f.bits.push_back((uint8_t)(r.chance(50) ? 0 : r.next()));
    return f;
}
static std::vector<uint8_t> font_file(Rng& r, const FuzzFont& f) {
    std::vector<uint8_t> v(0x14);
    memcpy(v.data(), &f.count, 4);
    memcpy(v.data() + 4, &f.height, 4);
    memcpy(v.data() + 8, &f.spacing, 4);
    for (int k = 0; k < f.count * 2; k++) {
        const uint8_t* b = (const uint8_t*)&f.glyphs[k];
        v.insert(v.end(), b, b + 4);
    }
    const int32_t used = f.count ? ((f.glyphs[(f.count - 1) * 2] + 7) >> 3) * f.height + f.glyphs[(f.count - 1) * 2 + 1] : 0;
    v.insert(v.end(), f.bits.begin(), f.bits.begin() + used);
    if (r.chance(10)) v.resize((size_t)r.range(0, (int)v.size()));          // cut short
    return v;
}
static uint32_t k_text_manager[11];                         // GNW's own, as the code holds it (0x431af0)
static void text_setup(Rng& r, FuzzCase& c) {
    db_setup(r, c, true, 0);
    G(uint32_t, 0x45c4ac) = 0;     // no progress callback (the game sets none; with one a short read never ends)
    memcpy(k_text_manager, (void*)0x431af0, 0x2c);
    // the font files: three of font0..9
    std::string files_desc;
    for (int slot = 3; slot < 6; slot++) {
        if (r.chance(15)) continue;
        char name[16];
        sprintf(name, "font%d.fon", r.chance(60) ? slot - 3 : r.range(0, 9));
        FuzzFont f = random_font(r);
        if (!f.count) f.count = 1;          // (0: the original sizes the bits from glyph -1, garbage)
        const std::vector<uint8_t> ff = font_file(r, f);
        put_fake_file(slot, name, ff);
        files_desc += std::string(" ") + name + ":" + std::to_string(f.count) + "/" + std::to_string(f.height) + "/" + std::to_string(ff.size());
    }
    // the fonts already loaded
    int loaded[10], n_loaded = 0;
    for (int n = 0; n < 10; n++) {
        uint32_t* p = (uint32_t*)(0x49d810 + n * 0x14);
        memset(p, 0, 0x14);
        if (n && r.chance(30)) continue;
        FuzzFont f = random_font(r);
        p[0] = (uint32_t)f.count;
        p[1] = (uint32_t)f.height;
        p[2] = (uint32_t)f.spacing;
        p[3] = gnw_alloc(256 * 8);
        p[4] = gnw_alloc((uint32_t)f.bits.size());
        if (!p[3] || !p[4]) { p[0] = 0; continue; }
        memcpy((void*)p[3], f.glyphs.data(), 256 * 8);
        memcpy((void*)p[4], f.bits.data(), f.bits.size());
        loaded[n_loaded++] = n;
    }
    G(uint32_t, 0x49da90) = 0x49d810 + (n_loaded ? loaded[r.range(0, n_loaded - 1)] : 0) * 0x14;
    // the managers: GNW's (0-9), and others over other fonts with the same functions
    const int nm = r.chance(10) ? 0 : r.range(1, 4);
    for (int k = 0; k < 10; k++) memset((void*)(0x49d8d8 + k * 0x2c), 0, 0x2c);
    for (int k = 0; k < nm; k++) {
        uint32_t* m = (uint32_t*)(0x49d8d8 + k * 0x2c);
        memcpy(m, k_text_manager, 0x2c);
        if (k || r.chance(20)) { m[0] = (uint32_t)r.range(10 * k, 10 * k + 5); m[1] = m[0] + (uint32_t)r.range(0, 9); }
    }
    G(int32_t, 0x45c374) = r.chance(3) ? 10 : nm;
    G(int32_t, 0x45c370) = r.range(0, 9);
    for (int k = 0; k < 8; k++) G(uint32_t, 0x45c378 + k * 4) = k_text_manager[3 + k];
    G(uint8_t, 0x495390) = (uint8_t)r.next();
    char t[80];
    sprintf(t, "font %d (%d loaded), %d managers", (int)((G(uint32_t, 0x49da90) - 0x49d810) / 0x14), n_loaded, nm);
    c.describe = t + files_desc;
}
static char* text_string(Rng& r, FuzzCase& c) {
    const int n = r.chance(5) ? 0 : r.range(1, 24);
    char* s = (char*)c.buffer((size_t)n + 1, "the string", false);
    for (int k = 0; k < n; k++) s[k] = (char)(r.chance(80) ? r.range(' ', '~') : r.range(1, 255));
    s[n] = 0;
    return s;
}
static void make_text(Rng& r, FuzzCase& c) {            // no arguments, a font number, or a string
    text_setup(r, c);
    const uint32_t n = r.chance(90) ? (uint32_t)r.range(0, 9) : r.chance(50) ? 10u : (uint32_t)r.range(11, 40);
    c.args = {n, (uint32_t)c.buffer(4, "the manager found"), r.next(), r.next(), c.stack};
    c.describe += " n " + std::to_string(n);
}
static void make_text_string(Rng& r, FuzzCase& c) {     // (string)
    text_setup(r, c);
    char* s = text_string(r, c);
    c.args = {(uint32_t)s, r.next(), r.next(), r.next(), c.stack};
    c.describe += std::string(" \"") + s + "\"";
}
static void make_text_char(Rng& r, FuzzCase& c) {       // (character; the high bytes ignored)
    text_setup(r, c);
    c.args = {r.chance(70) ? (uint32_t)r.range(0, 255) : r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_text_add_manager(Rng& r, FuzzCase& c) {
    text_setup(r, c);
    uint32_t* m = (uint32_t*)c.buffer(0x2c, "the new manager", false);
    memcpy(m, k_text_manager, 0x2c);
    m[0] = (uint32_t)r.range(-2, 50);
    m[1] = r.chance(80) ? m[0] + (uint32_t)r.range(0, 9) : (uint32_t)r.range(-2, 50);
    c.args = {r.chance(5) ? 0 : (uint32_t)m, r.next(), r.next(), r.next(), c.stack};
    c.describe += " fonts " + std::to_string((int32_t)m[0]) + ".." + std::to_string((int32_t)m[1]);
}
static void make_text_to_buf(Rng& r, FuzzCase& c) {     // (buf, string, width, pitch; colour and flags)
    text_setup(r, c);
    char* s = text_string(r, c);
    const int32_t pitch = r.range(1, 200), width = r.chance(80) ? r.range(0, pitch) : r.range(0, 300);
    const int32_t h = G(int32_t, G(uint32_t, 0x49da90) + 4);
    // (a row before it: a height-0 font underlines the row above)
    uint8_t* buf = c.buffer((size_t)((h + 3) * pitch + width + 64), "the pixels") + pitch;
    c.stack[0] = (uint32_t)r.range(0, 255) | (uint32_t)(r.chance(50) ? 0 : r.range(1, 7)) << 16 | (r.chance(10) ? r.next() & 0xfff80000 : 0);
    c.args = {(uint32_t)buf, (uint32_t)s, (uint32_t)width, (uint32_t)pitch, c.stack};
    c.describe += std::string(" \"") + s + "\" width " + std::to_string(width) + " pitch " + std::to_string(pitch);
}

// ---- GNW 2.2c: the mouse ------------------------------------------------------------------------------------
// The DirectInput mouse (0x45c518): Acquire, Unacquire and GetDeviceState answer what the case says
static struct { int32_t acquire, unacquire, state, dx, dy; uint8_t left, right; } g_dimouse;
static long __stdcall dim_acquire(void*) { return g_dimouse.acquire; }
static long __stdcall dim_unacquire(void*) { return g_dimouse.unacquire; }
static long __stdcall dim_state(void*, uint32_t n, uint8_t* s) {
    if (g_dimouse.state == 0 && n == 0x10) {
        memset(s, 0, 0x10);
        memcpy(s, &g_dimouse.dx, 4);
        memcpy(s + 4, &g_dimouse.dy, 4);
        s[0xc] = g_dimouse.left;
        s[0xd] = g_dimouse.right;
    }
    return g_dimouse.state;
}
static void* g_dim_vtbl[10] = {0, 0, 0, 0, 0, 0, 0, (void*)dim_acquire, (void*)dim_unacquire, (void*)dim_state};
static void* g_dim_object[1] = {g_dim_vtbl};
// The screen blits (0x49d7f8 keyed, 0x49d7fc plain): what they were asked for is logged, and compared
static uint32_t g_blit_log[24];
static void blit_log(int n, const uint32_t* a) {
    uint32_t* at = &g_blit_log[g_blit_log[0] < 2 ? 1 + g_blit_log[0] * 11 : 12];
    at[0] = (uint32_t)n;
    for (int k = 0; k < n; k++) at[1 + k] = a[k];
    g_blit_log[0]++;
}
static void __cdecl blit_keyed(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6,
                               uint32_t a7, uint32_t a8, uint32_t a9) {
    const uint32_t a[10] = {a0, a1, a2, a3, a4, a5, a6, a7, a8, a9 & 0xff};
    blit_log(10, a);
}
static void __cdecl blit_plain(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6,
                               uint32_t a7, uint32_t a8) {
    const uint32_t a[9] = {a0, a1, a2, a3, a4, a5, a6, a7, a8};
    blit_log(9, a);
}
static int32_t mouse_coord(Rng& r) { return r.chance(85) ? r.range(-40, 680) : (int32_t)r.next(); }
static void mouse_setup(Rng& r, FuzzCase& c, bool io = true) {
    if (io) io_setup(r, c);
    gnw_stub_platform();
    memset(&g_dimouse, 0, sizeof g_dimouse);
    g_dimouse.acquire = r.chance(85) ? 0 : r.chance(50) ? 1 : (int32_t)0x80070005;
    g_dimouse.unacquire = r.chance(85) ? 0 : 1;
    g_dimouse.state = r.chance(85) ? 0 : (int32_t)0x8007001e;
    g_dimouse.dx = r.chance(30) ? 0 : r.chance(85) ? r.range(-30, 30) : (int32_t)r.next();
    g_dimouse.dy = r.chance(30) ? 0 : r.chance(85) ? r.range(-30, 30) : (int32_t)r.next();
    g_dimouse.left = (uint8_t)(r.chance(60) ? 0 : r.chance(80) ? 0x80 : r.next());
    g_dimouse.right = (uint8_t)(r.chance(70) ? 0 : r.chance(80) ? 0x80 : r.next());
    G(uint32_t, 0x45c518) = r.chance(90) ? (uint32_t)g_dim_object : 0;
    memset(g_blit_log, 0, sizeof g_blit_log);
    c.regions.push_back({g_blit_log, sizeof g_blit_log});
    c.region_names.push_back("the screen blits asked for");
    // the screen, no windows (window_refresh_all off or on: either way only the cursor is drawn)
    int32_t* scr = (int32_t*)0x4a3be0;
    if (r.chance(80)) { scr[0] = 0; scr[1] = 0; scr[2] = 639; scr[3] = 479; }
    else { scr[0] = r.range(-5, 50); scr[1] = r.range(-5, 50); scr[2] = scr[0] + r.range(0, 400); scr[3] = scr[1] + r.range(0, 300); }
    G(uint32_t, 0x45c468) = r.next() & 1;
    G(uint32_t, 0x4a3994) = 0;
    // the arrow and the colours it's given
    for (int k = 0; k < 0x40; k++) {
        static const uint8_t v[] = {0, 1, 0xf, 0, 1, 0xf, 2, 0xff};
        G(uint8_t, 0x45c310 + k) = r.chance(90) ? v[r.range(0, 7)] : (uint8_t)r.next();
    }
    G(uint8_t, 0x49d38f) = (uint8_t)r.next();
    G(uint8_t, 0x497498) = (uint8_t)r.next();
    G(uint8_t, 0x495390) = (uint8_t)(r.chance(20) ? 1 : r.next());
    // the cursor
    G(int32_t, 0x49d7dc) = r.chance(85) ? 1 : 0;
    G(int32_t, 0x49d7b4) = r.chance(50) ? 1 : 0;
    G(int32_t, 0x49d7d0) = r.chance(85) ? 0 : 1;
    const int32_t w = r.chance(10) ? r.range(0, 2) : r.range(1, 32), h = r.chance(10) ? r.range(0, 2) : r.range(1, 32);
    const int32_t pitch = w + (r.chance(50) ? 0 : r.range(1, 8));
    G(int32_t, 0x49d7e4) = w;
    G(int32_t, 0x49d7bc) = h;
    G(int32_t, 0x49d7e0) = pitch;
    G(int32_t, 0x49d7f0) = r.chance(85) ? r.range(0, w > 0 ? w - 1 : 0) : r.range(-5, 40);
    G(int32_t, 0x49d7ec) = r.chance(85) ? r.range(0, h > 0 ? h - 1 : 0) : r.range(-5, 40);
    G(int32_t, 0x49d7cc) = mouse_coord(r);
    G(int32_t, 0x49d7c8) = mouse_coord(r);
    G(int32_t, 0x49d7b8) = mouse_coord(r);
    G(int32_t, 0x49d7c0) = mouse_coord(r);
    G(uint8_t, 0x49d800) = (uint8_t)(r.chance(60) ? r.range(0, 2) : r.next());
    const int frames = r.range(1, 4);
    const int ns = pitch * h * frames + w * h * frames + 64;
    uint8_t* s = c.buffer((uint32_t)ns, "the shapes", false);
    for (int k = 0; k < ns; k++) s[k] = (uint8_t)(r.chance(70) ? r.range(0, 3) : r.next());
    G(uint32_t, 0x45c358) = (uint32_t)s;
    // the buffer it's composited into: always there (with none, show -> win_get_mouse_buf -> refresh_all(rect, 0)
    // -> show recurses for ever: the game never has a cursor without one)
    G(uint32_t, 0x45c354) = gnw_alloc((uint32_t)(w * h > 0 ? w * h : 1));
    if (G(uint32_t, 0x45c354)) memset((void*)G(uint32_t, 0x45c354), 0x5a, (size_t)(w * h));
    G(uint32_t, 0x45c35c) = r.chance(40) ? (uint32_t)s : 0;
    G(int32_t, 0x49d7e8) = frames;
    G(int32_t, 0x49d7d8) = r.chance(30) ? frames - 1 : r.range(0, frames - 1);
    const uint32_t now = fuzz_fs().ticks;
    G(uint32_t, 0x49d7b0) = (uint32_t)r.range(0, 300);
    G(uint32_t, 0x45c368) = now - (uint32_t)r.range(-50, 400);
    // tickers: none, or the cursor's
    uint32_t* node = (uint32_t*)c.buffer(0x20, "the ticker");
    memset(node, 0, 0x20);
    node[1] = 0x431100;
    G(uint32_t, 0x4a37a8) = r.chance(50) ? (uint32_t)node : 0;
    // the buttons
    G(uint32_t, 0x45c36c) = (uint32_t)r.range(0, 3);
    G(uint32_t, 0x49d7d4) = r.chance(70) ? (uint32_t)r.range(0, 0x3f) : r.next();
    G(uint32_t, 0x49d80c) = (uint32_t)r.range(0, 0x3f);
    G(uint32_t, 0x49d7c4) = r.next();
    // when the buttons went down: often just about 250 ms ago (the clock moves 1-20 ms a call)
    G(uint32_t, 0x49d808) = now - (uint32_t)(r.chance(40) ? r.range(230, 250) : r.range(-50, 400));
    G(uint32_t, 0x49d804) = now - (uint32_t)(r.chance(40) ? r.range(230, 250) : r.range(-50, 400));
    G(uint32_t, 0x45c350) = r.next() & 1;
    G(uint32_t, 0x49d7f4) = r.next();
    G(uint32_t, 0x49d7f8) = r.chance(50) ? (uint32_t)blit_keyed : 0;
    G(uint32_t, 0x49d7fc) = (uint32_t)blit_plain;
    // the sensitivity
    static const double sens[] = {1.0, 1.0, 0.5, 2.0, 1.5, 0.25, 2.5};
    double d = r.chance(90) ? sens[r.range(0, 6)] : r.range(0, 1000) / 100.0;
    memcpy((void*)0x45c360, &d, 8);
    // the vcr: recording (0x45c530 0), playing (1) or off; what stops playing (0x45c53c)
    G(uint32_t, 0x45c530) = (uint32_t)(r.chance(40) ? 0 : r.chance(50) ? 1 : 2);
    // (a whole one from GNW's heap: vcr_dump writes all 0x1000 entries, vcr_stop frees it)
    G(uint32_t, 0x45c528) = gnw_alloc(0x18 * 0x1000);
    if (G(uint32_t, 0x45c528)) memset((void*)G(uint32_t, 0x45c528), 0, 0x18 * 0x1000);
    G(uint32_t, 0x45c52c) = (uint32_t)(r.chance(3) ? 0xfff : r.range(0, 7));
    G(uint32_t, 0x45c534) = r.next();
    G(uint32_t, 0x45c538) = r.next();
    G(uint8_t, 0x45c53c) = (uint8_t)r.next();
    G(uint32_t, 0x45c540) = r.next();
    char t[120];
    sprintf(t, "at %d,%d %dx%d hot %d,%d hidden %d present %d", G(int32_t, 0x49d7cc), G(int32_t, 0x49d7c8), w, h,
            G(int32_t, 0x49d7f0), G(int32_t, 0x49d7ec), G(int32_t, 0x49d7b4), G(int32_t, 0x49d7dc));
    c.describe = t;
}
static void make_mouse(Rng& r, FuzzCase& c) {           // no arguments (or a point)
    mouse_setup(r, c);
    c.args = {(uint32_t)mouse_coord(r), (uint32_t)mouse_coord(r), r.next(), r.next(), c.stack};
}
static void make_mouse_anim(Rng& r, FuzzCase& c) {      // the ticker: only registered with a frame strip
    mouse_setup(r, c);
    G(uint32_t, 0x45c35c) = G(uint32_t, 0x45c358);
}
static void make_mouse_rect(Rng& r, FuzzCase& c) {      // (l, t, r, b) near the hotspot
    mouse_setup(r, c);
    int32_t k[4];
    for (int i = 0; i < 2; i++) {
        const int32_t at = G(int32_t, i ? 0x49d7c8 : 0x49d7cc) + G(int32_t, i ? 0x49d7ec : 0x49d7f0);
        k[i] = r.chance(80) ? at + r.range(-10, 10) : mouse_coord(r);
        k[i + 2] = r.chance(80) ? k[i] + r.range(-2, 20) : mouse_coord(r);
    }
    c.args = {(uint32_t)k[0], (uint32_t)k[1], (uint32_t)k[2], (uint32_t)k[3], c.stack};
    c.describe += " rect " + std::to_string(k[0]) + "," + std::to_string(k[1]) + "-" + std::to_string(k[2]) + "," + std::to_string(k[3]);
}
static void make_mouse_out(Rng& r, FuzzCase& c) {       // (&a, &b): out-pointers
    mouse_setup(r, c);
    c.args = {(uint32_t)c.buffer(16, "the result"), (uint32_t)c.buffer(4, "the second result"), r.next(), r.next(), c.stack};
}
static void make_mouse_shape(Rng& r, FuzzCase& c) {     // (shape, w, h, pitch; hot x, hot y, key)
    mouse_setup(r, c);
    const int32_t w = r.chance(40) ? G(int32_t, 0x49d7e4) : r.range(1, 32);
    const int32_t h = r.chance(40) ? G(int32_t, 0x49d7bc) : r.range(1, 32);
    const int32_t p = w + (r.chance(50) ? 0 : r.range(1, 8));
    uint8_t* s = c.buffer((uint32_t)(p * h + 8), "the new shape", false);
    for (int k = 0; k < p * h + 8; k++) s[k] = (uint8_t)(r.chance(70) ? r.range(0, 3) : r.next());
    c.stack[0] = (uint32_t)(r.chance(85) ? r.range(0, w > 0 ? w - 1 : 0) : r.range(-5, 40));
    c.stack[1] = (uint32_t)(r.chance(85) ? r.range(0, h > 0 ? h - 1 : 0) : r.range(-5, 40));
    c.stack[2] = r.chance(70) ? (uint32_t)r.range(0, 2) : r.next();
    c.args = {r.chance(20) ? 0 : (uint32_t)s, (uint32_t)w, (uint32_t)h, (uint32_t)p, c.stack};
    c.describe += " new " + std::to_string(w) + "x" + std::to_string(h) + (c.args.eax ? "" : " (the arrow)");
}
static void make_mouse_input(Rng& r, FuzzCase& c) {     // (dx, dy, buttons)
    mouse_setup(r, c);
    auto delta = [&]() -> uint32_t {
        if (r.chance(35)) return 0;
        if (r.chance(85)) return (uint32_t)r.range(-30, 30);
        return r.chance(50) ? 0x10000u + (uint32_t)r.range(-3, 3) : r.next();
    };
    const uint32_t dx = delta(), dy = delta();
    const uint32_t b = r.chance(40) ? G(uint32_t, 0x45c36c) : r.chance(90) ? (uint32_t)r.range(0, 3) : r.next();
    c.args = {dx, dy, b, r.next(), c.stack};
    c.describe += " move " + std::to_string((int32_t)dx) + "," + std::to_string((int32_t)dy) + " buttons " + std::to_string(b);
}
static void make_mouse_info(Rng& r, FuzzCase& c) {      // the read (x87: the sensitivity sum)
    x87_setup(r, c, r.range(0, 2));
    const std::string d = c.describe;
    mouse_setup(r, c, false);
    c.describe = d + " " + c.describe + " read " + std::to_string(g_dimouse.dx) + "," + std::to_string(g_dimouse.dy);
}

// ---- GNW 2.2c: the input queue, tickers, the dump, the clock --------------------------------------------------
// Tickers the case makes: each logs that it ran (and keeps ECX/EDX, as GNW's process_bk needs of a ticker)
static uint32_t g_tick_log[8];
static void __cdecl tick_note(uint32_t k) { g_tick_log[0]++; g_tick_log[1 + (g_tick_log[0] & 3)] = k + g_tick_log[0] * 16; }
static __declspec(naked) void fake_ticker_1() {
    __asm push ecx
    __asm push edx
    __asm push 1
    __asm call tick_note
    __asm add esp, 4
    __asm pop edx
    __asm pop ecx
    __asm ret
}
static __declspec(naked) void fake_ticker_2() {
    __asm push ecx
    __asm push edx
    __asm push 2
    __asm call tick_note
    __asm add esp, 4
    __asm pop edx
    __asm pop ecx
    __asm ret
}
static __declspec(naked) void fake_ticker_3() {
    __asm push ecx
    __asm push edx
    __asm push 3
    __asm call tick_note
    __asm add esp, 4
    __asm pop edx
    __asm pop ecx
    __asm ret
}
static uint32_t ticker_fn(Rng& r) {
    static const uint32_t fns[] = {(uint32_t)fake_ticker_1, (uint32_t)fake_ticker_2, (uint32_t)fake_ticker_3, 0x431100};
    return fns[r.range(0, 3)];
}
static void input_setup(Rng& r, FuzzCase& c, bool io = true) {
    mouse_setup(r, c, io);
    kb_setup(r, c, false);
    if (io) stdio_reset();                                   // (the dump writes its BMP with fopen/fwrite)
    G(uint32_t, 0x45c35c) = G(uint32_t, 0x45c358);           // (the cursor's ticker may be in the list: its strip)
    G(uint32_t, 0x45c518) = r.chance(90) ? (uint32_t)g_dim_object : 0;     // (kb_setup's stubs leave it)
    memset(g_tick_log, 0, sizeof g_tick_log);
    c.regions.push_back({g_tick_log, sizeof g_tick_log});
    c.region_names.push_back("the tickers run");
    // the queue: some keys in it (or none, or full)
    for (int k = 0; k < 40; k++) {
        int32_t* e = (int32_t*)(0x4a35b0 + k * 12);
        e[0] = r.chance(80) ? r.range(0, 0x200) : (int32_t)r.next();
        e[1] = mouse_coord(r);
        e[2] = mouse_coord(r);
    }
    const int32_t out = r.chance(25) ? -1 : r.range(0, 39);
    const int32_t n = out == -1 ? 0 : r.chance(10) ? 40 : r.range(1, 39);
    G(int32_t, 0x4a37b8) = out;
    G(int32_t, 0x4a37c0) = out == -1 ? (r.chance(80) ? 0 : r.range(0, 39)) : (out + n) % 40;
    G(int32_t, 0x4a37a0) = r.next();
    G(int32_t, 0x4a37a4) = r.next();
    // the pause key never comes (its loop waits on get_input); the dump key sometimes; GNW's dump writer
    G(uint32_t, 0x4a37b4) = 0x7ffffff0;
    G(uint32_t, 0x4a37bc) = 0x43a7c0;
    G(uint32_t, 0x4a37b0) = r.chance(70) ? 0x200 + (uint32_t)r.range(0, 8) : 0x7ffffff1;
    G(uint32_t, 0x4a3798) = 0x43a9d0;
    G(uint32_t, 0x4a379c) = 0;
    G(uint32_t, 0x4a3c08) = (uint32_t)blit_plain;
    if (r.chance(70)) {                                      // a small screen (the dump fits the file)
        int32_t* scr = (int32_t*)0x4a3be0;
        scr[0] = r.range(0, 5); scr[1] = r.range(0, 5); scr[2] = scr[0] + r.range(0, 60); scr[3] = scr[1] + r.range(0, 40);
    }
    // the tickers: a list of 0-4 from GNW's heap, some marked removed
    G(uint32_t, 0x4a37a8) = 0;
    for (int k = r.range(0, 4); k > 0; k--) {
        uint32_t* t = (uint32_t*)gnw_alloc(12);
        if (!t) break;
        t[0] = r.chance(25) ? 1 : 0;
        t[1] = ticker_fn(r);
        t[2] = G(uint32_t, 0x4a37a8);
        G(uint32_t, 0x4a37a8) = (uint32_t)t;
    }
    G(int32_t, 0x4a37ac) = r.chance(85) ? 0 : 1;
    G(int32_t, 0x4a37c4) = r.chance(85) ? 0 : 1;
    G(uint32_t, 0x4a37c8) = r.next();
    // the vcr off, mostly (the game never starts it); the timed messages' ticker idle
    G(uint32_t, 0x45c530) = r.chance(80) ? 2 : 0;           // (playing back: the vcr targets' own setup)
    G(uint32_t, 0x45c528) = gnw_alloc(0x18 * 0x1000);
    if (G(uint32_t, 0x45c528)) memset((void*)G(uint32_t, 0x45c528), 0, 0x18 * 0x1000);
    G(int32_t, 0x45c52c) = r.range(0, 7);
    G(int32_t, 0x45c550) = 0x7fffffff;                       // (playing: no file, nothing to load)
    G(uint32_t, 0x45c54c) = 0;
    G(uint32_t, 0x45c544) = fuzz_fs().ticks;
    G(uint32_t, 0x45c554) = 0;
    G(int32_t, 0x49d798) = -1;
    G(int32_t, 0x45c308) = 0;
    char t[80];
    sprintf(t, " queue %d+%d tickers %s", out, n, G(uint32_t, 0x4a37a8) ? "some" : "none");
    c.describe += t;
}
static void make_input(Rng& r, FuzzCase& c) {           // no arguments, a key, a function or a reading
    input_setup(r, c);
    uint32_t a = r.chance(60) ? (uint32_t)r.range(0, 0x210) : r.chance(30) ? 0xffffffff : r.next();
    if (r.chance(15)) a = G(uint32_t, 0x4a37b0);
    if (r.chance(20)) a = ticker_fn(r);
    if (r.chance(15)) a = fuzz_fs().ticks + (uint32_t)r.range(-100, 100);
    c.args = {a, r.chance(50) ? 0u : 0x43a7c0u, r.next(), r.next(), c.stack};
    c.describe += " eax 0x" + std::to_string(a);
}
static void make_blit_to_dump(Rng& r, FuzzCase& c) {    // a screen blit's 9 arguments, into the dump's copy
    input_setup(r, c);
    const int32_t* s = (const int32_t*)0x4a3be0;
    const int32_t W = s[2] - s[0] + 1, H = s[3] - s[1] + 1;
    G(uint32_t, 0x4a379c) = (uint32_t)c.buffer((size_t)(W * H + 64), "the screen copy");
    const int32_t w = r.range(1, 32), h = r.range(1, 32);
    uint8_t* src = c.buffer((size_t)(w * h), "the cursor", false);
    for (int k = 0; k < w * h; k++) src[k] = (uint8_t)r.next();
    const int32_t sx = r.range(0, w - 1), sy = r.range(0, h - 1);
    const int32_t cw = r.range(0, w - sx), ch = r.range(0, h - sy);
    const int32_t x = r.range(0, W - 1 > 0 ? W - 1 : 0), y = r.range(0, H - 1 > 0 ? H - 1 : 0);
    const int32_t cw2 = cw < W - x ? cw : W - x, ch2 = ch < H - y ? ch : H - y;
    const uint32_t a[9] = {(uint32_t)src, (uint32_t)w, (uint32_t)h, (uint32_t)sx, (uint32_t)sy, (uint32_t)cw2, (uint32_t)ch2, (uint32_t)x, (uint32_t)y};
    memcpy(c.stack, a, sizeof a);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_screendump(Rng& r, FuzzCase& c) {      // (w, h, pixels, palette)
    input_setup(r, c);
    const int32_t w = r.range(0, 40), h = r.range(0, 30);
    uint8_t* px = c.buffer((size_t)(w * h + 1), "the pixels", false);
    for (int k = 0; k < w * h; k++) px[k] = (uint8_t)r.next();
    uint8_t* pal = c.buffer(0x300, "the palette", false);
    for (int k = 0; k < 0x300; k++) pal[k] = (uint8_t)(r.chance(90) ? r.range(0, 63) : r.next());
    if (r.chance(30)) put_fake_file(3, "scr00000.bmp", std::vector<uint8_t>(10, 1));   // one there already
    if (r.chance(15)) put_fake_file(4, "scr00001.bmp", std::vector<uint8_t>(10, 2));
    c.args = {(uint32_t)w, (uint32_t)h, (uint32_t)px, (uint32_t)pal, c.stack};
    c.describe += " " + std::to_string(w) + "x" + std::to_string(h);
}

// ---- GNW 2.2c: the vcr -----------------------------------------------------------------------------------
static void vcr_random_entry(Rng& r, uint32_t* e, uint32_t& t, uint32_t& f) {
    t += (uint32_t)r.range(0, 60);
    f += (uint32_t)(r.chance(70) ? r.range(0, 2) : r.range(0, 10));
    e[0] = r.chance(10) ? 1 : r.chance(45) ? 2 : r.chance(90) ? 3 : (uint32_t)r.range(0, 6);
    e[1] = t;
    e[2] = f;
    // (a key as kb_simulate_key records it: a scan code; past 0xff a press indexes outside the key table,
    // into memory the fuzz doesn't put back between the two runs)
    e[3] = e[0] == 2 ? (uint32_t)(r.chance(80) ? kb_scan(r) : r.next() & 0xff) : (uint32_t)r.range(-20, 20);
    e[4] = (uint32_t)r.range(-20, 20);
    e[5] = e[0] == 1 ? (uint32_t)r.range(0, 4) : (uint32_t)r.range(0, 3);
    if (e[0] == 1) { e[3] = (uint32_t)r.range(0, 600); e[4] = (uint32_t)r.range(0, 400); }
}
static void vcr_setup(Rng& r, FuzzCase& c, int state) {
    db_setup(r, c, true, 0);
    G(uint32_t, 0x45c4ac) = 0;
    input_setup(r, c, false);
    G(uint32_t, 0x45c530) = (uint32_t)state;
    // a playback's start waits for the buttons to come up: they do (and with a cursor that can't take
    // the mouse's news, no event is left over)
    g_dimouse.left = g_dimouse.right = 0;
    G(int32_t, 0x49d7d0) = 0;                                // (disabled, mouse_info never reads them: it waits for ever)
    if (!G(int32_t, 0x49d7dc) || G(int32_t, 0x49d7b4) || G(int32_t, 0x49d7d0)) G(uint32_t, 0x49d7d4) = 0;
    // the entries in memory: a run of times and frames from where the playback is
    uint32_t* e = (uint32_t*)G(uint32_t, 0x45c528);
    uint32_t t = (uint32_t)r.range(0, 100), f = (uint32_t)r.range(0, 5);
    const int n = r.range(0, 12);
    for (int k = 0; k < n && e; k++) vcr_random_entry(r, e + k * 6, t, f);
    for (int k = n; k < 0x1000 && e; k++) e[k * 6 + 2] = 0xffffffff;   // (never due: a playback stops there)
    G(int32_t, 0x45c52c) = r.chance(10) ? 0xfff : r.range(0, n);
    G(int32_t, 0x45c550) = r.chance(20) ? r.range(0, n) : n;
    if (e && state != 1 && r.chance(10)) G(uint32_t, 0x45c528) = 0;   // (none while playing: the game never)
    // the last played, the frame and the clock near the next entry's
    uint32_t* last = (uint32_t*)0x4a40a0;
    for (int k = 0; k < 6; k++) last[k] = 0;
    const uint32_t* nx = e && G(int32_t, 0x45c52c) < 0x1000 ? e + G(int32_t, 0x45c52c) * 6 : 0;
    // (the frame never behind the last one played: the wait's sum would wrap and wait for ever)
    const bool loads = G(int32_t, 0x45c52c) >= G(int32_t, 0x45c550);
    last[1] = nx && nx[1] && !loads ? nx[1] - (uint32_t)r.range(0, 40) : 0;
    last[2] = nx && nx[2] < 0xffffff00 && !loads ? nx[2] - (uint32_t)r.range(0, nx[2] < 3 ? (int)nx[2] : 3) : 0;
    G(uint32_t, 0x45c538) = nx && nx[2] < 0xffffff00 ? nx[2] + (uint32_t)r.range(0, 3) : (uint32_t)r.range(0, 9);
    G(uint32_t, 0x45c544) = fuzz_fs().ticks - (nx ? nx[1] : 0) + (uint32_t)r.range(-30, 30);
    G(uint32_t, 0x45c540) = r.next();
    G(uint32_t, 0x45c554) = 0;
    G(uint32_t, 0x45c55c) = (uint32_t)r.range(0, 4);
    G(uint32_t, 0x45c558) = (uint32_t)r.range(0, 7);
    // the file: a recording's (written to) or a playback's (entries big-endian, maybe cut short)
    if (r.chance(85)) {
        std::vector<uint8_t> v;
        uint32_t ft = 0, ff = 0;
        for (int k = r.range(0, 10); k > 0; k--) {
            uint32_t fe[6];
            vcr_random_entry(r, fe, ft, ff);
            for (int i = 0; i < 3; i++) be32(v, fe[i]);
            if (fe[0] == 2) { v.push_back((uint8_t)(fe[3] >> 8)); v.push_back((uint8_t)fe[3]); }
            else if (fe[0] == 1 || fe[0] == 3) for (int i = 3; i < 6; i++) be32(v, fe[i]);
        }
        if (r.chance(15) && !v.empty()) v.resize((size_t)r.range(0, (int)v.size() - 1));
        put_fake_file(3, "vcr.dat", v);
        static const char* const modes[] = {"rb", "wb", "ab"};
        const char* mode = modes[state == 1 ? (r.chance(85) ? 0 : 1) : r.range(0, 2)];
        G(uint32_t, 0x45c54c) = fuzz_original_at(0x43f134, (uint32_t)db_text(c, "vcr.dat"), (uint32_t)db_text(c, mode), 0, 0, "gnw_db_fopen");
    }
    char d[80];
    sprintf(d, " vcr %d: next %d of %d, file %s", state, G(int32_t, 0x45c52c), G(int32_t, 0x45c550), G(uint32_t, 0x45c54c) ? "open" : "none");
    c.describe += d;
}
static void make_vcr(Rng& r, FuzzCase& c) {             // stop/update/clear/dump/load: any state
    vcr_setup(r, c, r.chance(45) ? 1 : r.chance(60) ? 0 : 2);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_vcr_entry(Rng& r, FuzzCase& c) {       // write_entry/read_entry: (entry, stream)
    vcr_setup(r, c, 2);
    uint32_t* e = (uint32_t*)c.buffer(0x18, "the entry");
    uint32_t t = 0, f = 0;
    vcr_random_entry(r, e, t, f);
    if (e[0] == 2 && r.chance(40)) e[3] = r.next() & 0xffff;   // (only stored here: any 16 bits)
    c.args = {(uint32_t)e, G(uint32_t, 0x45c54c), r.next(), r.next(), c.stack};
}

// ---- GNW 2.2c: the timed messages ---------------------------------------------------------------------------
static void tm_setup(Rng& r, FuzzCase& c) {
    input_setup(r, c);
    G(uint32_t, 0x45c468) = 0;                               // (no windows: destroying one does nothing)
    for (int k = 0; k < 50; k++) G(int32_t, 0x4a3800 + k * 4) = -1;   // (window ids: none in use)
    G(uint32_t, 0x45c37c) = 0x432114;                        // the text height (GNW's), of a font
    G(uint32_t, 0x49da90) = 0x49d810;
    G(int32_t, 0x49d814) = r.range(0, 16);
    const int32_t first = r.chance(20) ? -1 : r.range(0, 4);
    G(int32_t, 0x49d798) = first;
    G(int32_t, 0x49d7a0) = first == -1 ? (r.chance(80) ? 0 : r.range(0, 4)) : r.range(0, 4);
    const uint32_t now = fuzz_fs().ticks;
    for (int k = 0; k < 5; k++) {
        uint32_t* m = (uint32_t*)(0x49d758 + k * 12);
        m[0] = now - (uint32_t)(r.chance(50) ? r.range(2990, 3010) : r.range(0, 6000));
        m[1] = r.chance(20) ? 0xffffffff : (uint32_t)r.range(0, 6);   // (-1: the button's, with no windows)
        m[2] = (uint32_t)r.range(0, 4);
        G(int32_t, 0x49d728 + k * 8) = r.range(0, 1);
        G(int32_t, 0x49d72c + k * 8) = r.range(0, 480);
    }
    G(uint32_t, 0x49d794) = r.chance(80) ? 3000 : (uint32_t)r.range(0, 5000);
    G(int32_t, 0x45c308) = r.chance(90) ? 0 : 1;
    if (r.chance(50)) {                                      // its ticker registered
        uint32_t* t = (uint32_t*)gnw_alloc(12);
        if (t) { t[0] = 0; t[1] = 0x430b28; t[2] = G(uint32_t, 0x4a37a8); G(uint32_t, 0x4a37a8) = (uint32_t)t; }
    }
    char d[60];
    sprintf(d, " messages %d..%d", first, G(int32_t, 0x49d7a0));
    c.describe += d;
}
static void make_tm(Rng& r, FuzzCase& c) {              // no arguments, a ring index (0-4), or a button
    tm_setup(r, c);
    c.args = {(uint32_t)r.range(0, 4), r.next(), r.next(), r.next(), c.stack};
}

// ---- GNW 2.2d: debug output ------------------------------------------------------------------------------
// The text screens (mono 0xb0000, colour 0xb8000): mapped here, where DOS had them (a Windows process doesn't)
static uint8_t* text_screens() {
    static uint8_t* p = (uint8_t*)fuzz_map_fixed(0xb0000, 0x10000);
    return p;
}
static void debug_setup(Rng& r, FuzzCase& c) {
    io_setup(r, c);
    stdio_reset();
    uint8_t* scr = text_screens();
    if (scr) {
        for (int k = 0; k < 0x10000; k++) scr[k] = (uint8_t)(r.chance(80) ? 0x20 + (k & 1) * (7 - 0x20) : r.next());
        c.regions.push_back({scr, 0x10000});
        c.region_names.push_back("the text screens");
    }
    static const uint32_t outs[] = {0, 0x42c184, 0x42c1e8, 0x42c1a8, 0x42c184, 0x42c1a8};
    G(uint32_t, 0x45bfd0) = scr || r.chance(50) ? outs[r.range(0, 5)] : 0x42c1a8;
    G(uint32_t, 0x45bfc4) = r.chance(60) ? fuzz_original("fopen", (uint32_t)db_text(c, r.chance(80) ? "debug.log" : "a.txt"),
                                                         (uint32_t)db_text(c, r.chance(70) ? "wt" : "at")) : 0;
    G(int32_t, 0x4a3e90) = r.range(0, 32);                   // the atexit list's count (startup never ran here)
    G(int32_t, 0x45bfc8) = r.chance(85) ? r.range(0, 79) : r.range(76, 81);
    G(int32_t, 0x45bfcc) = r.chance(85) ? r.range(0, 24) : r.range(22, 25);
    if (!scr) G(uint32_t, 0x45bfd0) = r.chance(50) ? 0 : 0x42c1a8;    // (no screen to write)
    char t[60];
    sprintf(t, "output 0x%x, log %s, at %d,%d", G(uint32_t, 0x45bfd0), G(uint32_t, 0x45bfc4) ? "open" : "none",
            G(int32_t, 0x45bfc8), G(int32_t, 0x45bfcc));
    c.describe = t;
}
static char* debug_text(Rng& r, FuzzCase& c) {
    const int n = r.range(0, 120);
    char* s = (char*)c.buffer((size_t)n + 1, "the text", false);
    static const char ctl[] = {7, 8, 9, 10, 13, 11, 12};
    // (no '%': the log and screen outputs pass the text to fprintf/printf as the format, which then reads
    // the caller's stack garbage)
    for (int k = 0; k < n; k++) s[k] = r.chance(15) ? ctl[r.range(0, 6)] : (char)r.range(' ', '$');
    for (int k = 0; k < n; k++) if (s[k] != 7 && s[k] >= ' ' && r.chance(70)) s[k] = (char)r.range('&', '~');
    s[n] = 0;
    return s;
}
static void make_debug(Rng& r, FuzzCase& c) {           // nothing, a string, a character, an output function
    debug_setup(r, c);
    uint32_t a = (uint32_t)debug_text(r, c);
    if (r.chance(30)) a = r.chance(60) ? (uint32_t)"\a\b\t\n\r\x0b\x0c"[r.range(0, 6)] : (uint32_t)r.range(0, 255);
    if (r.chance(15)) { static const uint32_t fns[] = {0, 0x42c184, 0x42c1e8, 0x42c1a8}; a = fns[r.range(0, 3)]; }
    c.args = {a, r.next(), r.next(), r.next(), c.stack};
}
static void make_debug_str(Rng& r, FuzzCase& c) {       // (string): an output
    debug_setup(r, c);
    c.args = {(uint32_t)debug_text(r, c), r.next(), r.next(), r.next(), c.stack};
}
static void make_debug_log(Rng& r, FuzzCase& c) {       // (name, mode)
    debug_setup(r, c);
    static const char* const modes[] = {"wt", "at", "w", "rt", "a", "wb", "at+", ""};
    c.args = {(uint32_t)db_text(c, r.chance(70) ? "debug.log" : "a.txt"), (uint32_t)db_text(c, modes[r.range(0, 7)]), r.next(), r.next(), c.stack};
    c.describe += std::string(" mode ") + (char*)c.args.edx;
}
static void make_debug_print(Rng& r, FuzzCase& c) {     // (format, ...): __cdecl
    debug_setup(r, c);
    static const char* const fmts[] = {"%s %d\n", "frame %d: %x\n", "plain\n", "%c%c%c", "\t%5d|%-4s|\n", "%s"};
    c.stack[0] = (uint32_t)db_text(c, fmts[r.range(0, 5)]);
    for (int k = 1; k < 6; k++) c.stack[k] = r.chance(50) ? (uint32_t)debug_text(r, c) : (uint32_t)r.range(-500, 500);
    if (strstr((char*)c.stack[0], "%s")) c.stack[1] = (uint32_t)db_text(c, "abc");
    if (strstr((char*)c.stack[0], "%d") && !strstr((char*)c.stack[0], "%s")) c.stack[1] = (uint32_t)r.range(-99, 999);
    if (!strcmp((char*)c.stack[0], "%s %d\n")) c.stack[2] = (uint32_t)r.range(0, 9);
    if (!strcmp((char*)c.stack[0], "\t%5d|%-4s|\n")) { c.stack[1] = (uint32_t)r.range(0, 99); c.stack[2] = (uint32_t)db_text(c, "xy"); }
    for (int k = 0; strchr("%c%c%c", 'c') && !strcmp((char*)c.stack[0], "%c%c%c") && k < 3; k++) c.stack[1 + k] = (uint32_t)r.range(1, 127);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
    c.describe += std::string(" format ") + (char*)c.stack[0];
}

// ---- GNW 2.2d: windows and buttons ----------------------------------------------------------------------
// Callbacks the buttons and groups call (watcall: id in EAX, the key or group in EDX): logged, and they keep
// ECX/EDX as GNW's own callbacks do
static uint32_t g_cb_log[10];
static void __cdecl cb_note(uint32_t which, uint32_t a, uint32_t b) {
    g_cb_log[0]++;
    g_cb_log[1 + (g_cb_log[0] % 3) * 3] = which;
    g_cb_log[2 + (g_cb_log[0] % 3) * 3] = a;
    g_cb_log[3 + (g_cb_log[0] % 3) * 3] = b;
}
#define FAKE_CB(n)                                                                                             \
    static __declspec(naked) void fake_cb_##n() {                                                              \
        __asm push ecx                                                                                         \
        __asm push edx                                                                                         \
        __asm push edx                                                                                         \
        __asm push eax                                                                                         \
        __asm push n                                                                                           \
        __asm call cb_note                                                                                     \
        __asm add esp, 12                                                                                      \
        __asm pop edx                                                                                          \
        __asm pop ecx                                                                                          \
        __asm ret                                                                                              \
    }
FAKE_CB(1)
FAKE_CB(2)
FAKE_CB(3)
FAKE_CB(4)
static uint32_t fake_cb(Rng& r) {
    static const uint32_t fns[] = {0, 0, (uint32_t)fake_cb_1, (uint32_t)fake_cb_2, (uint32_t)fake_cb_3, (uint32_t)fake_cb_4};
    return fns[r.range(0, 5)];
}
static uint32_t gnw_image(Rng& r, int32_t w, int32_t h) {
    const uint32_t p = gnw_alloc((uint32_t)(w * h > 0 ? w * h : 1));
    for (int32_t k = 0; p && k < w * h; k++) G(uint8_t, p + k) = (uint8_t)(r.chance(30) ? 0 : r.next());
    return p;
}
static int32_t g_win_ids[50], g_n_wins;
static uint32_t g_btn[64], g_n_btns;
// A screen, window 0 and up to five windows (each with up to four buttons, some in a radio group), the screen
// copy, the texture, GNW's colours; the screen blit logs what it's asked
static void win_setup(Rng& r, FuzzCase& c, bool io = true) {
    if (io) text_setup(r, c);
    mouse_setup(r, c, false);
    G(uint32_t, 0x45c35c) = G(uint32_t, 0x45c358);           // (the cursor's ticker may be in the list: its strip)
    G(uint32_t, 0x45c4ac) = 0;
    memset(g_cb_log, 0, sizeof g_cb_log);
    c.regions.push_back({g_cb_log, sizeof g_cb_log});
    c.region_names.push_back("the callbacks called");
    int32_t* scr = (int32_t*)0x4a3be0;
    scr[0] = 0; scr[1] = 0; scr[2] = r.range(40, 200); scr[3] = r.range(30, 150);
    const int32_t W = scr[2] + 1, H = scr[3] + 1;
    G(int32_t, 0x45c468) = r.chance(95) ? 1 : 0;
    G(uint32_t, 0x4a3998) = r.chance(70) ? 0 : (uint32_t)r.range(0, 3) | (r.chance(30) ? 0x100 : 0);
    G(uint32_t, 0x4a3c08) = (uint32_t)blit_plain;
    G(uint32_t, 0x49d7fc) = (uint32_t)blit_plain;
    G(uint32_t, 0x45c484) = r.chance(70) ? gnw_image(r, W, H) : 0;
    G(uint32_t, 0x4a399c) = G(uint32_t, 0x45c484) && r.chance(50) ? 1 : 0;
    G(uint32_t, 0x4a39a8) = 0;
    G(uint32_t, 0x4a39a0) = (uint32_t)r.range(0, 255);
    if (r.chance(30)) {
        const int tw = r.range(1, 20), th = r.range(1, 20);
        int16_t* tex = (int16_t*)gnw_alloc((uint32_t)(4 + tw * th));
        if (tex) { tex[0] = (int16_t)tw; tex[1] = (int16_t)th; for (int k = 0; k < tw * th; k++) ((uint8_t*)(tex + 2))[k] = (uint8_t)r.next(); }
        G(uint32_t, 0x4a39ac) = (uint32_t)tex;
    } else G(uint32_t, 0x4a39ac) = 0;
    for (uint32_t a = 0x45c46c; a <= 0x45c480; a += 4) G(uint32_t, a) = (uint32_t)r.range(0, 0x7fff);
    G(uint32_t, 0x45c560) = 0;                               // (the rect allocator's free list: empty)
    for (int k = 0; k < 0x8000; k += 97) G(uint8_t, 0x495390 + k) = (uint8_t)r.next();
    G(int32_t, 0x45c398) = r.chance(50) ? -1 : r.range(0, 6);
    // the windows
    for (int k = 0; k < 50; k++) G(int32_t, 0x4a3800 + k * 4) = -1;
    const int n = r.range(0, 5);
    g_n_wins = 0;
    g_n_btns = 0;
    int32_t ids[6] = {0, 1, 2, 3, 4, 5};
    for (int k = 5; k > 1; k--) { const int j = r.range(1, k); const int32_t t = ids[k]; ids[k] = ids[j]; ids[j] = t; }
    G(int32_t, 0x4a3994) = 1 + n;
    for (int i = 0; i <= n; i++) {
        uint32_t* w = (uint32_t*)gnw_alloc(0x44);
        if (!w) { G(int32_t, 0x4a3994) = i; break; }
        memset(w, 0, 0x44);
        const int32_t id = i == 0 ? 0 : ids[i];
        int32_t ww = W, wh = H, x = 0, y = 0;
        if (i) {                                             // (on the screen, as window_move keeps them)
            ww = r.chance(85) ? r.range(12 < W ? 12 : W, W) : r.range(1, W);
            wh = r.chance(85) ? r.range(12 < H ? 12 : H, H) : r.range(1, H);
            x = r.range(0, W - ww); y = r.range(0, H - wh);
        }
        w[0] = (uint32_t)id;
        static const uint32_t fl[] = {0, 0, 2, 4, 8, 0x10, 0x20, 0x40, 0x80, 0x100, 0x24, 0x90};
        w[1] = i ? fl[r.range(0, 11)] | (r.chance(20) ? fl[r.range(0, 11)] : 0) : 0;
        w[2] = (uint32_t)x; w[3] = (uint32_t)y; w[4] = (uint32_t)(x + ww - 1); w[5] = (uint32_t)(y + wh - 1);
        w[6] = (uint32_t)ww; w[7] = (uint32_t)wh;
        w[8] = r.chance(30) ? 0x100 : (uint32_t)r.range(0, 255);
        w[9] = r.next() & 0xfffe; w[10] = r.next() & 0xfffe;
        w[11] = i ? gnw_image(r, ww, wh) : 0;
        w[16] = r.chance(80) ? 0x4428e4 : 0x4428b4;
        G(uint32_t, 0x4a38c8 + i * 4) = (uint32_t)w;
        G(int32_t, 0x4a3800 + id * 4) = i;
        g_win_ids[g_n_wins++] = id;
        // buttons
        uint32_t* group = 0;
        if (i && r.chance(30)) {
            group = (uint32_t*)gnw_alloc(0x10 + 4 * 8);
            if (group) { memset(group, 0, 0x30); group[0] = (uint32_t)r.range(1, 3); group[1] = (uint32_t)r.range(0, 2); group[2] = fake_cb(r); }
        }
        uint32_t prev = 0;
        for (int b = i ? r.range(0, 4) : 0; b > 0 && g_n_btns < 64; b--) {
            uint32_t* bt = (uint32_t*)gnw_alloc(0x7c);
            if (!bt) break;
            memset(bt, 0, 0x7c);
            const int32_t bw = r.range(1, ww), bh = r.range(1, wh);
            const int32_t bx = r.range(0, ww - bw), by = r.range(0, wh - bh);
            bt[0] = (uint32_t)(r.chance(90) ? 1 + (int)g_n_btns : r.range(1, 70));
            static const uint32_t bf[] = {0, 0, 1, 3, 5, 7, 8, 0x10, 0x20, 0x40, 0x20000, 0x40000, 0x80000, 0x21, 0x10000,
                                          0x20001, 0x20003, 0x20007, 0x40001, 0x80003, 0x60003};
            bt[1] = bf[r.range(0, 20)] | (r.chance(40) ? bf[r.range(0, 20)] : 0);
            bt[2] = (uint32_t)bx; bt[3] = (uint32_t)by; bt[4] = (uint32_t)(bx + bw - 1); bt[5] = (uint32_t)(by + bh - 1);
            for (int k = 6; k < 12; k++) bt[k] = r.chance(80) ? (uint32_t)r.range(0, 0x200) : 0xffffffff;
            for (int k = 12; k < 15; k++) bt[k] = k == 12 || r.chance(70) ? gnw_image(r, bw, bh) : 0;
            for (int k = 15; k < 18; k++) bt[k] = r.chance(20) ? gnw_image(r, bw, bh) : 0;
            bt[18] = r.chance(50) ? bt[12] : r.chance(50) ? bt[13] : 0;
            if (r.chance(20)) { bt[19] = gnw_image(r, bw, bh); for (int k = 0; bt[19] && k < bw * bh; k++) G(uint8_t, bt[19] + k) = (uint8_t)(r.chance(60) ? 1 : 0); }
            for (int k = 20; k < 28; k++) bt[k] = fake_cb(r);
            if (group && r.chance(70) && group[3] < 8) { bt[28] = (uint32_t)group; group[4 + group[3]++] = (uint32_t)bt; }
            else if (group && r.chance(15)) bt[28] = (uint32_t)group;     // (its group doesn't list it)
            bt[29] = prev;
            if (prev) ((uint32_t*)prev)[30] = (uint32_t)bt;
            else w[12] = (uint32_t)bt;
            prev = (uint32_t)bt;
            g_btn[g_n_btns++] = (uint32_t)bt;
        }
        // the button the mouse is over, the one pressed
        if (w[12] && r.chance(50)) w[13] = g_btn[g_n_btns - 1 - r.range(0, 0)];
        if (w[12] && r.chance(40)) w[14] = w[12];
    }
    // the cursor on the screen (mouse_clip keeps it there: its hotspot within the screen's rectangle)
    G(int32_t, 0x49d7cc) = r.range(0, W - 1) - G(int32_t, 0x49d7f0);
    G(int32_t, 0x49d7c8) = r.range(0, H - 1) - G(int32_t, 0x49d7ec);
    // the mouse: over a button, or a window, often; its buttons' state a press, a release or nothing
    if (g_n_btns && r.chance(40)) {
        const uint32_t* b = (const uint32_t*)g_btn[r.range(0, (int)g_n_btns - 1)];
        for (int i = 1; i < G(int32_t, 0x4a3994); i++) {
            uint32_t* w = (uint32_t*)G(uint32_t, 0x4a38c8 + 4 * i);
            for (uint32_t x = w[12]; x; x = ((uint32_t*)x)[30])
                if (x == (uint32_t)b) {
                    G(int32_t, 0x49d7cc) = (int32_t)(w[2] + b[2]) + r.range(0, (int)(b[4] - b[2])) - G(int32_t, 0x49d7f0);
                    G(int32_t, 0x49d7c8) = (int32_t)(w[3] + b[3]) + r.range(0, (int)(b[5] - b[3])) - G(int32_t, 0x49d7ec);
                    if (r.chance(50)) w[13] = (uint32_t)b;
                    if (r.chance(30)) w[14] = (uint32_t)b;
                }
        }
    } else
    if (G(int32_t, 0x4a3994) > 1 && r.chance(70)) {
        const uint32_t* w = (const uint32_t*)G(uint32_t, 0x4a38c8 + 4 * r.range(1, G(int32_t, 0x4a3994) - 1));
        G(int32_t, 0x49d7cc) = (int32_t)w[2] + r.range(-3, (int)w[6] + 3) - G(int32_t, 0x49d7f0);
        G(int32_t, 0x49d7c8) = (int32_t)w[3] + r.range(-3, (int)w[7] + 3) - G(int32_t, 0x49d7ec);
    }
    static const uint32_t ev[] = {0, 0, 1, 2, 4, 8, 0x10, 0x20, 5, 3, 0x30, 0xc};
    G(uint32_t, 0x49d7d4) = ev[r.range(0, 11)];
    G(uint32_t, 0x45c36c) = r.chance(50) ? 0 : 1;              // (win_drag's loop: a release comes)
    g_dimouse.left = g_dimouse.right = 0;
    G(uint32_t, 0x45c530) = 2;                               // (the vcr off: playing back, a drag never sees the release)
    // a press starts a drag, which waits for the release: the cursor must be able to take the mouse's news
    // (shown, there, enabled) and a press must be what came before (the release follows only that)
    if (!G(int32_t, 0x49d7dc) || G(int32_t, 0x49d7b4) || G(int32_t, 0x49d7d0)) G(uint32_t, 0x49d7d4) &= ~3u;
    if (G(uint32_t, 0x49d7d4) & 3) G(uint32_t, 0x45c36c) = G(uint32_t, 0x49d7d4) & 3;
    char t[80];
    sprintf(t, " screen %dx%d, %d windows, %u buttons, composite %u", W, H, G(int32_t, 0x4a3994), g_n_btns, G(uint32_t, 0x4a399c));
    c.describe += t;
}
static uint32_t some_win_id(Rng& r) { return r.chance(90) && g_n_wins ? (uint32_t)g_win_ids[r.range(0, g_n_wins - 1)] : (uint32_t)r.range(-1, 8); }
static uint32_t some_win(Rng& r) {
    const int n = G(int32_t, 0x4a3994);
    return n ? G(uint32_t, 0x4a38c8 + 4 * r.range(0, n - 1)) : 0;
}
static uint32_t some_drawn_win_id(Rng& r) {             // a window with pixels (not the screen's), or none
    return g_n_wins > 1 && r.chance(90) ? (uint32_t)g_win_ids[r.range(1, g_n_wins - 1)] : (uint32_t)(r.chance(50) ? -1 : r.range(6, 9));
}
static uint32_t some_btn(Rng& r) { return g_n_btns ? g_btn[r.range(0, (int)g_n_btns - 1)] : 0; }
static uint32_t win_rect(Rng& r, FuzzCase& c, const char* name = "the rectangle") {
    int32_t* p = (int32_t*)c.buffer(16, name);
    const int32_t* s = (const int32_t*)0x4a3be0;
    p[0] = r.range(-5, s[2] + 5); p[1] = r.range(-5, s[3] + 5);
    p[2] = r.chance(85) ? p[0] + r.range(0, 60) : r.range(-5, s[2] + 5);
    p[3] = r.chance(85) ? p[1] + r.range(0, 40) : r.range(-5, s[3] + 5);
    return (uint32_t)p;
}
static uint32_t win_color(Rng& r) {
    static const uint32_t big[] = {0x1000000, 0x1000000, 0x2000000, 0x4000000, 0x40000, 0x10000, 0x20000, 0x3000000};
    uint32_t c = r.chance(30) ? 0x100 : (uint32_t)r.range(0, 255);
    // (a GNW colour number, bits 8-15: 0x45c068 indexed by the low 16 bits -- past the palette, GNW's
    // globals from 0x45c468; the ones before the screen copy's pointer hold small values)
    if (r.chance(20)) c = 0x101 + (uint32_t)r.range(0, 5);
    if (r.chance(40)) c |= big[r.range(0, 7)];
    return c;
}
static void make_win(Rng& r, FuzzCase& c) {             // (id, x, y, w; h, colour): a window's own coordinates
    win_setup(r, c);
    // a window that has pixels (not the screen's), and a rectangle inside it, mostly
    const int n = G(int32_t, 0x4a3994);
    const uint32_t* w = n > 1 ? (const uint32_t*)G(uint32_t, 0x4a38c8 + 4 * r.range(1, n - 1)) : 0;
    uint32_t id = w && r.chance(90) ? w[0] : (uint32_t)(r.chance(50) ? -1 : r.range(6, 9));   // (or none)
    const int32_t ww = w ? (int32_t)w[6] : 1, wh = w ? (int32_t)w[7] : 1;
    const int32_t x = r.range(0, ww - 1), y = r.range(0, wh - 1);
    const int32_t cw = r.range(1, ww - x), ch = r.range(1, wh - y);
    c.stack[0] = (uint32_t)ch;
    c.stack[1] = win_color(r);
    c.stack[2] = win_color(r);
    c.args = {id, (uint32_t)x, (uint32_t)y, (uint32_t)cw, c.stack};
    char t[100];
    sprintf(t, " args %d %d %d %d; %d 0x%x", (int)c.args.eax, (int)c.args.edx, (int)c.args.ebx, (int)c.args.ecx, (int)c.stack[0], c.stack[1]);
    c.describe += t;
}
static void make_win_border(Rng& r, FuzzCase& c) {     // (id): a window big enough for a border (12x12 up)
    make_win(r, c);
    const int n = G(int32_t, 0x4a3994);
    c.args.eax = (uint32_t)(r.chance(50) ? -1 : r.range(6, 9));
    for (int i = n - 1; i >= 1; i--) {
        const uint32_t* w = (const uint32_t*)G(uint32_t, 0x4a38c8 + 4 * i);
        if (w[6] >= 12 && w[7] >= 12 && r.chance(80)) { c.args.eax = w[0]; break; }
    }
}
static void make_win_rect_draw(Rng& r, FuzzCase& c) {   // draw_rect (id, l, t, r; b, colour): corners in either order
    make_win(r, c);
    if (r.chance(50)) { const uint32_t k = c.args.edx; c.args.edx = c.args.edx + c.args.ecx - 1; c.args.ecx = k; }
    else c.args.ecx = c.args.edx + c.args.ecx - 1;
    c.stack[0] = c.args.ebx + c.stack[0] - 1;
    if (r.chance(50)) { const uint32_t k = c.args.ebx; c.args.ebx = c.stack[0]; c.stack[0] = k; }
}
static void make_win_move(Rng& r, FuzzCase& c) {        // move (id, x, y): anywhere
    make_win(r, c);
    c.args.edx = (uint32_t)r.range(-20, 220);
    c.args.ebx = (uint32_t)r.range(-20, 170);
}
static void make_win_create(Rng& r, FuzzCase& c) {      // (x, y, w, h; colour, flags)
    win_setup(r, c);
    const int32_t* s = (const int32_t*)0x4a3be0;
    c.stack[0] = win_color(r) & 0xffff;
    static const uint32_t fl[] = {0, 1, 2, 4, 8, 0x10, 0x20, 0x100, 5, 0x104};
    c.stack[1] = fl[r.range(0, 9)];
    c.args = {(uint32_t)r.range(-10, s[2]), (uint32_t)r.range(-10, s[3]), (uint32_t)r.range(1, s[2] + 3), (uint32_t)r.range(1, s[3] + 3), c.stack};
}
static bool g_text_many;
static void make_win_text(Rng& r, FuzzCase& c) {        // draw_text (id, str, width, x; y, colour); win_text (id, strs, n, width; x, y, colour)
    win_setup(r, c);
    const int n = r.range(0, 4);
    uint32_t* strs = (uint32_t*)c.buffer(4 * 5, "the strings", false);
    for (int k = 0; k < 5; k++) strs[k] = (uint32_t)(r.chance(30) ? db_text(c, "") : text_string(r, c));
    const bool many = g_text_many;
    c.stack[0] = (uint32_t)r.range(-2, 30);
    c.stack[1] = many ? (uint32_t)r.range(-2, 30) : win_color(r);
    c.stack[2] = win_color(r);
    c.args = {some_win_id(r), many ? (uint32_t)strs : strs[0], many ? (uint32_t)n : (uint32_t)r.range(0, 60), (uint32_t)r.range(0, 60), c.stack};
    const int nw = G(int32_t, 0x4a3994);
    const uint32_t* w = nw > 1 ? (const uint32_t*)G(uint32_t, 0x4a38c8 + 4 * r.range(1, nw - 1)) : 0;
    c.args.eax = w && r.chance(90) ? w[0] : (uint32_t)(r.chance(50) ? -1 : r.range(6, 9));   // (or none)
    const int32_t ww = w ? (int32_t)w[6] : 1, wh = w ? (int32_t)w[7] : 1;
    if (many) { c.stack[0] = (uint32_t)r.range(0, ww - 1); c.stack[1] = (uint32_t)r.range(0, wh - 1); c.args.ecx = (uint32_t)r.range(0, ww - (int32_t)c.stack[0]); }
    else {
        c.args.ecx = (uint32_t)r.range(0, ww - 1);
        c.stack[0] = (uint32_t)r.range(0, wh - 1);
        c.args.ebx = r.chance(40) ? 0 : (uint32_t)r.range(1, ww - (int32_t)c.args.ecx);
    }
}
static void make_win_ptr(Rng& r, FuzzCase& c) {         // (win*, rect*, buf): win_refresh, win_clip, button_refresh
    win_setup(r, c);
    const uint32_t rect = win_rect(r, c);
    const int32_t* p = (const int32_t*)rect;
    const int32_t bw = p[2] - p[0] + 1, bh = p[3] - p[1] + 1;
    uint32_t buf = 0;
    if (r.chance(40) && bw > 0 && bh > 0) buf = (uint32_t)c.buffer((size_t)(bw * bh), "the buffer");
    if (r.chance(10)) buf = G(uint32_t, 0x45c484);
    if (r.chance(30)) G(uint32_t, 0x4a39a8) = 1;             // (called from refresh_all, as it mostly is)
    c.args = {some_win(r), rect, buf, r.next(), c.stack};
}
static void make_win_clip(Rng& r, FuzzCase& c) {        // (win*, &rects, buf)
    win_setup(r, c);
    uint32_t* head = (uint32_t*)c.buffer(4, "the list head");
    *head = 0;
    for (int k = r.range(0, 3); k > 0; k--) {
        uint32_t* n = (uint32_t*)fuzz_original_at(0x445818, 0, 0, 0, 0, "gnw_rect_malloc");
        if (!n) break;
        const int32_t* q = (const int32_t*)win_rect(r, c, "a rect");
        memcpy(n, q, 16);
        n[4] = *head;
        *head = (uint32_t)n;
    }
    c.args = {some_win(r), (uint32_t)head, r.chance(50) ? 0 : G(uint32_t, 0x45c484), r.next(), c.stack};
}
static void make_win_rects(Rng& r, FuzzCase& c) {       // (rect*, buf): refresh_all, window_refresh_all; get_mouse_buf (buf)
    win_setup(r, c);
    const uint32_t rect = win_rect(r, c);
    const int32_t* p = (const int32_t*)rect;
    const int32_t bw = p[2] - p[0] + 1, bh = p[3] - p[1] + 1;
    uint32_t buf = 0;
    if (r.chance(40) && bw > 0 && bh > 0) buf = (uint32_t)c.buffer((size_t)(bw * bh + 4096), "the buffer");
    c.args = {rect, buf, r.next(), r.next(), c.stack};
}
static void make_win_get_mouse_buf(Rng& r, FuzzCase& c) {
    win_setup(r, c);
    c.args = {(uint32_t)c.buffer(32 * 32 + 64, "the buffer"), r.next(), r.next(), r.next(), c.stack};
}
static void make_win_out(Rng& r, FuzzCase& c) {         // (id, &out): get_rect, button_get_button
    win_setup(r, c);
    uint32_t id = some_win_id(r);
    if (r.chance(50)) id = g_n_btns ? *(uint32_t*)some_btn(r) : (uint32_t)r.range(0, 10);
    c.args = {id, r.chance(50) && c.describe.size() ? (uint32_t)c.buffer(16, "the result") : (uint32_t)c.buffer(16, "the result"), r.next(), r.next(), c.stack};
}
static void make_win_key(Rng& r, FuzzCase& c) {         // check_menu_bars (key); check_all_buttons
    win_setup(r, c);
    c.args = {r.chance(50) ? (uint32_t)r.range(0, 0x200) : 0xffffffff, r.next(), r.next(), r.next(), c.stack};
}
// buttons
static void make_btn_id(Rng& r, FuzzCase& c) {          // (button id, ...): destroy, get_window_id, set_mouse_callbacks
    win_setup(r, c);
    c.stack[0] = fake_cb(r);
    c.args = {g_n_btns && r.chance(85) ? *(uint32_t*)some_btn(r) : (uint32_t)r.range(0, 70), fake_cb(r), fake_cb(r), fake_cb(r), c.stack};
}
static void make_btn_ptr(Rng& r, FuzzCase& c) {         // (button*, rect*/win*, image, now; rect, sound)
    win_setup(r, c);
    if (!g_n_btns) {                                            // (none: a bare one, off any window)
        uint32_t* b = (uint32_t*)gnw_alloc(0x7c);
        memset(b, 0, 0x7c);
        b[4] = 3; b[5] = 3;
        g_btn[g_n_btns++] = (uint32_t)b;
    }
    const uint32_t* b = (const uint32_t*)some_btn(r);
    uint32_t win = 0;                                           // its window
    for (int i = 0; i < G(int32_t, 0x4a3994); i++)
        for (uint32_t x = ((uint32_t*)G(uint32_t, 0x4a38c8 + 4 * i))[12]; x; x = ((uint32_t*)x)[30])
            if (x == (uint32_t)b) win = G(uint32_t, 0x4a38c8 + 4 * i);
    const uint32_t* w = (const uint32_t*)win;
    int32_t* rr = (int32_t*)c.buffer(16, "the rectangle");
    rr[0] = (int32_t)(b[2] + (w ? w[2] : 0)) + r.range(-3, 3); rr[1] = (int32_t)(b[3] + (w ? w[3] : 0)) + r.range(-3, 3);
    rr[2] = (int32_t)(b[4] + (w ? w[2] : 0)) + r.range(-3, 3); rr[3] = (int32_t)(b[5] + (w ? w[3] : 0)) + r.range(-3, 3);
    static const int img[] = {12, 13, 14, 15, 16, 17};
    c.stack[0] = r.chance(50) ? 0 : (uint32_t)rr;
    c.stack[1] = r.next() & 1;
    c.args = {(uint32_t)b, r.chance(50) ? (uint32_t)rr : win, r.chance(10) ? 0 : b[img[r.range(0, 5)]], r.next() & 1, c.stack};
    if (!c.args.edx) c.args.edx = (uint32_t)rr;
    c.describe += " button " + std::to_string(b[0]);
}
static void make_btn_draw(Rng& r, FuzzCase& c) {        // (button*, win*, image, now; rect, sound)
    make_btn_ptr(r, c);
    if (!c.args.eax) return;
    const uint32_t b = c.args.eax;
    for (int i = 0; i < G(int32_t, 0x4a3994); i++)
        for (uint32_t x = ((uint32_t*)G(uint32_t, 0x4a38c8 + 4 * i))[12]; x; x = ((uint32_t*)x)[30])
            if (x == b) c.args.edx = G(uint32_t, 0x4a38c8 + 4 * i);
    if (c.stack[0]) {                                           // a clip in the window's coordinates? no: the screen's
    }
}
static void make_btn_refresh(Rng& r, FuzzCase& c) {     // (win*, rect*)
    win_setup(r, c);
    c.args = {some_win(r), win_rect(r, c), r.next(), r.next(), c.stack};
}
static void make_check_buttons(Rng& r, FuzzCase& c) {   // (win*, &key)
    win_setup(r, c);
    int32_t* key = (int32_t*)c.buffer(4, "the key");
    *key = r.range(-1, 9);
    c.args = {some_win(r), (uint32_t)key, r.next(), r.next(), c.stack};
}
static void make_btn_create(Rng& r, FuzzCase& c) {      // create/create_internal (win, x, y, w; h, enter, exit, down, up, normal, pressed, hover, flags)
    win_setup(r, c);
    const int32_t bw = r.range(1, 40), bh = r.range(1, 30);
    for (int k = 1; k < 5; k++) c.stack[k] = (uint32_t)r.range(-1, 0x200);
    c.stack[0] = (uint32_t)bh;
    c.stack[5] = r.chance(85) ? gnw_image(r, bw, bh) : 0;
    c.stack[6] = r.chance(60) ? gnw_image(r, bw, bh) : 0;
    c.stack[7] = r.chance(40) ? gnw_image(r, bw, bh) : 0;
    static const uint32_t bf[] = {0, 1, 2, 3, 4, 5, 7, 8, 0x10, 0x20, 0x40, 0x23};
    c.stack[8] = bf[r.range(0, 11)];
    c.args = {some_drawn_win_id(r), (uint32_t)r.range(-3, 60), (uint32_t)r.range(-3, 40), (uint32_t)bw, c.stack};
}
static void make_btn_create_internal(Rng& r, FuzzCase& c) {    // (win, x, y, w; h, enter, exit, down, up, flags, normal, pressed, hover)
    make_btn_create(r, c);
    const uint32_t f = c.stack[8];
    c.stack[8] = c.stack[7]; c.stack[7] = c.stack[6]; c.stack[6] = c.stack[5]; c.stack[5] = f;
}
static void make_btn_create_text(Rng& r, FuzzCase& c) { // (win, x, y, enter; exit, down, up, title, flags)
    win_setup(r, c);
    for (int k = 0; k < 3; k++) c.stack[k] = (uint32_t)r.range(-1, 0x200);
    c.stack[3] = (uint32_t)text_string(r, c);
    static const uint32_t bf[] = {0, 1, 3, 8, 0x20, 0x40};
    c.stack[4] = bf[r.range(0, 5)];
    c.args = {some_drawn_win_id(r), (uint32_t)r.range(-3, 60), (uint32_t)r.range(-3, 40), (uint32_t)r.range(-1, 0x200), c.stack};
}
static void make_btn_group(Rng& r, FuzzCase& c) {       // check_group (button*); free (button*)
    win_setup(r, c);
    c.args = {some_btn(r), r.next(), r.next(), r.next(), c.stack};
    if (!c.args.eax) {
        uint32_t* b = (uint32_t*)gnw_alloc(0x7c);
        memset(b, 0, 0x7c);
        c.args.eax = (uint32_t)b;
    }
}
static void make_win_drag(Rng& r, FuzzCase& c) {        // (id): the mouse loop until the buttons come up
    win_setup(r, c);
    G(int32_t, 0x49d7dc) = 1;                                // (a press, the cursor shown: the release ends it)
    G(int32_t, 0x49d7b4) = 0;
    G(int32_t, 0x49d7d0) = 0;
    G(uint32_t, 0x49d7d4) = (uint32_t)r.range(1, 3);
    G(uint32_t, 0x45c36c) = G(uint32_t, 0x49d7d4);
    c.args = {some_win_id(r), r.next(), r.next(), r.next(), c.stack};
}

static void make_win_text_one(Rng& r, FuzzCase& c) { g_text_many = false; make_win_text(r, c); }
static void make_win_text_many(Rng& r, FuzzCase& c) { g_text_many = true; make_win_text(r, c); }
static void make_win_rr(Rng& r, FuzzCase& c) {          // (id, rect*): refresh_rect
    make_win(r, c);
    c.args.edx = win_rect(r, c);
}

// ---- GNW 2.2d: dialogs and menus ----------------------------------------------------------------------------
// Their loops run on get_input: Windows' messages stubbed (the pump returns at once), the game in front, and the
// keys a script in GNW's input queue -- some keys the dialog reacts to, ending with ones that close it
// a font the dialogs can lay out with (6+ high, 128+ glyphs: a 0-1 high font makes their sizes negative and
// their fills run away, as no game font is)
static void dlg_font(Rng& r) {
    for (int n = 0; n < 10; n++) {
        const uint32_t* f = (const uint32_t*)(0x49d810 + n * 0x14);
        if ((int32_t)f[1] >= 6 && (int32_t)f[0] >= 0x80 && f[3] && f[4]) { G(uint32_t, 0x49da90) = (uint32_t)f; return; }
    }
    FuzzFont ff = random_font(r);
    ff.count = 256;
    ff.height = r.range(6, 12);
    int32_t at = 0;
    for (int k = 0; k < 256; k++) { ff.glyphs[k * 2 + 1] = at; at += ((ff.glyphs[k * 2] + 7) >> 3) * ff.height; }
    ff.bits.resize((size_t)at + 8);
    uint32_t* f = (uint32_t*)(0x49d810 + 9 * 0x14);
    f[0] = 256; f[1] = (uint32_t)ff.height; f[2] = (uint32_t)ff.spacing;
    f[3] = gnw_alloc(256 * 8);
    f[4] = gnw_alloc((uint32_t)ff.bits.size());
    if (f[3]) memcpy((void*)f[3], ff.glyphs.data(), 256 * 8);
    if (f[4]) memcpy((void*)f[4], ff.bits.data(), ff.bits.size());
    G(uint32_t, 0x49da90) = (uint32_t)f;
}
static void dlg_setup(Rng& r, FuzzCase& c, const uint32_t* keys, int nkeys) {
    win_setup(r, c);
    dlg_font(r);
    *(uint8_t*)0x43b5ec = 0xc3;                               // gnw_process_messages: nothing to pump
    G(int32_t, 0x45c4e0) = 1;                                 // in front (no waiting while inactive)
    G(int32_t, 0x45c468) = 1;                                 // GNW set up (else get_input's menu-bar check gives -1 for ever)
    G(int32_t, 0x4a37ac) = 0;                                 // not paused, tickers on
    G(int32_t, 0x4a37c4) = 0;
    G(uint32_t, 0x45c3b4) = G(uint32_t, 0x45c3b8);           // the keyboard's ring empty
    G(uint32_t, 0x4a37b4) = 0x7ffffff0;                       // no pause key, no dump key
    G(uint32_t, 0x4a37b0) = 0x7ffffff1;
    G(uint32_t, 0x49d7d4) = 0;                                // no clicks (a click is -2)
    G(uint32_t, 0x45c36c) = 0;
    const int n = r.range(0, 30);
    int at = 0;
    for (int k = 0; k < n && at < 36; k++) {
        int32_t* e = (int32_t*)(0x4a35b0 + at++ * 12);
        e[0] = r.chance(70) && nkeys ? (int32_t)keys[r.range(0, nkeys - 1)] : r.range(0x20, 0x7e);
        e[1] = r.range(0, 200);
        e[2] = r.range(0, 150);
    }
    static const int32_t ends[] = {0x1b, 0x0d, 0x1b, 0x0d};
    for (int k = 0; k < 4; k++) {
        int32_t* e = (int32_t*)(0x4a35b0 + at++ * 12);
        e[0] = ends[k];
        e[1] = 0;
        e[2] = 0;
    }
    G(int32_t, 0x4a37b8) = 0;
    G(int32_t, 0x4a37c0) = at;
    char t[40];
    sprintf(t, " %d keys queued", at);
    c.describe += t;
}
// a window for a dialog to work in, made by the original window_create (and so in the list properly)
static const uint32_t* dlg_window(Rng& r, int32_t w, int32_t h) {
    const int32_t* s = (const int32_t*)0x4a3be0;
    if (w > s[2] + 1) w = s[2] + 1;
    if (h > s[3] + 1) h = s[3] + 1;
    const uint32_t st[2] = {(uint32_t)r.range(0, 255), 0};
    const uint32_t id = watcall_stack(0x43c734, 2, st, (uint32_t)r.range(0, s[2] + 1 - w), (uint32_t)r.range(0, s[3] + 1 - h),
                                      (uint32_t)w, (uint32_t)h);
    if (id == 0xffffffff) return 0;
    g_win_ids[g_n_wins++] = (int32_t)id;
    return (const uint32_t*)fuzz_original_at(0x43dd7c, id, 0, 0, 0, "gnw_window_get_window");
}
// the keys GNW's dialogs react to: arrows, page keys, home/end, backspace/delete, y/n, Tab, letters
static const uint32_t k_dlg_keys[] = {0x148, 0x150, 0x14b, 0x14d, 0x149, 0x151, 0x147, 0x14f, 0x8, 0x153, 0x79, 0x6e,
                                      0x59, 0x4e, 0x9, 0x61, 0x62, 0x63, 0x41, 0x31, 0x20, 0x152, 0x0d};
static char** dlg_list(Rng& r, FuzzCase& c, int n) {
    char** list = (char**)c.buffer(4 * (size_t)(n + 1), "the list", false);
    for (int k = 0; k < n; k++) list[k] = text_string(r, c);
    list[n] = 0;
    return list;
}
// menus: a menu bar on a window (0x23c bytes: window id, rect, count, 15 menus of 0x24 -- title rect, key,
// item count, items, colours -- then the bar's colours)
static uint32_t dlg_menu_bar(Rng& r, FuzzCase& c) {
    uint32_t* w = (uint32_t*)dlg_window(r, r.range(40, 200), r.range(12, 60));
    if (!w) return 0;
    uint32_t* bar = (uint32_t*)gnw_alloc(0x23c);
    if (!bar) return 0;
    memset(bar, 0, 0x23c);
    const int bh = r.range(1, (int)w[7] < 12 ? (int)w[7] : 12);
    bar[0] = w[0];
    bar[1] = w[2]; bar[2] = w[3]; bar[3] = w[4]; bar[4] = w[3] + (uint32_t)bh - 1;
    const int m = r.range(1, 4);
    bar[5] = (uint32_t)m;
    int x = 0;
    for (int j = 0; j < m; j++) {
        uint32_t* e = bar + 6 + j * 9;
        const int tw = r.range(1, (int)w[6] < 20 ? (int)w[6] : 20);
        if (x + tw > (int)w[6]) x = 0;
        e[0] = (uint32_t)x; e[1] = 0; e[2] = (uint32_t)(x + tw - 1); e[3] = (uint32_t)(bh - 1);
        x += tw;
        e[4] = (uint32_t)r.range(0x100, 0x110);
        e[5] = (uint32_t)r.range(1, 6);
        char** items = dlg_list(r, c, (int)e[5]);
        for (int k = 0; k < (int)e[5]; k++) if (r.chance(15)) items[k] = db_text(c, "");
        e[6] = (uint32_t)items;
        e[7] = (uint32_t)r.range(0, 255); e[8] = (uint32_t)r.range(0, 255);
    }
    bar[0x234 / 4] = (uint32_t)r.range(0, 255); bar[0x238 / 4] = (uint32_t)r.range(0, 255);
    w[15] = (uint32_t)bar;
    G(uint32_t, 0x45c304) = 0;
    return (uint32_t)bar;
}
static void make_dlg_width(Rng& r, FuzzCase& c) {       // width_needed (items, n)
    win_setup(r, c);
    const int n = r.range(0, 8);
    c.args = {(uint32_t)dlg_list(r, c, n), (uint32_t)n, r.next(), r.next(), c.stack};
}
static void make_dlg_letter(Rng& r, FuzzCase& c) {      // find_first_letter (c, items, n)
    win_setup(r, c);
    const int n = r.range(0, 8);
    c.args = {(uint32_t)r.range(0x10, 0x7e), (uint32_t)dlg_list(r, c, n), (uint32_t)n, r.next(), c.stack};
}
static void make_dlg_create_pull_down(Rng& r, FuzzCase& c) {   // (items, n, x, y; fg, bg, &rect)
    win_setup(r, c);
    const int n = r.range(0, 6);
    c.stack[0] = (uint32_t)r.range(0, 255); c.stack[1] = (uint32_t)r.range(0, 255);
    c.stack[2] = (uint32_t)c.buffer(16, "the rect");
    c.args = {(uint32_t)dlg_list(r, c, n), (uint32_t)n, (uint32_t)r.range(0, 40), (uint32_t)r.range(0, 40), c.stack};
}
static void make_dlg_pull_down(Rng& r, FuzzCase& c) {   // (win, &rect, items, n; fg, bg, bar, j): a window as the menu
    dlg_setup(r, c, k_dlg_keys, (int)(sizeof k_dlg_keys / 4));
    const uint32_t bar = r.chance(60) ? dlg_menu_bar(r, c) : 0;
    const uint32_t* w = dlg_window(r, r.range(30, 160), r.range(30, 120));
    if (!w) { c.args = {0xffffffff, 0, 0, 0, c.stack}; return; }
    int32_t* rect = (int32_t*)c.buffer(16, "the rect");
    memcpy(rect, w + 2, 16);
    const int n = r.range(1, 6);
    char** list = dlg_list(r, c, n);
    for (int k = 0; k < n; k++) if (r.chance(15)) list[k] = db_text(c, "");
    c.stack[0] = (uint32_t)r.range(0, 255); c.stack[1] = (uint32_t)r.range(0, 255);
    c.stack[2] = bar; c.stack[3] = bar ? (uint32_t)r.range(0, (int)((uint32_t*)bar)[5] - 1) : 0;
    c.args = {w[0], (uint32_t)rect, (uint32_t)list, (uint32_t)n, c.stack};
}
static void make_dlg_process_menu(Rng& r, FuzzCase& c) {        // (bar, j)
    dlg_setup(r, c, k_dlg_keys, (int)(sizeof k_dlg_keys / 4));
    const uint32_t bar = dlg_menu_bar(r, c);
    if (r.chance(5)) G(uint32_t, 0x45c304) = 1;
    c.args = {bar, bar ? (uint32_t)r.range(0, (int)((uint32_t*)bar)[5] - 1) : 0, r.next(), r.next(), c.stack};
}
// the dialogs make their own windows (up to 300x192 for the debug one): a screen they fit on, no screen copy
static void dlg_big_screen(Rng& r) {
    int32_t* scr = (int32_t*)0x4a3be0;
    scr[2] = r.range(380, 639); scr[3] = r.range(280, 479);
    G(uint32_t, 0x45c484) = 0;
    G(uint32_t, 0x4a399c) = 0;
}
static void make_dlg_list_select(Rng& r, FuzzCase& c) {   // (title, list, count, callback; x, y, colour, start)
    static uint32_t keys[64];
    int nk = 0;
    for (uint32_t k : k_dlg_keys) keys[nk++] = k;
    for (int i = 0; i < 8; i++) { keys[nk++] = 0x200 + (uint32_t)i; keys[nk++] = 0x400 + (uint32_t)i; }
    keys[nk++] = 0x800; keys[nk++] = 0x800;
    dlg_setup(r, c, keys, nk);
    dlg_big_screen(r);
    const int n = r.chance(10) ? 0 : r.range(1, 25);
    c.stack[0] = (uint32_t)r.range(0, 200); c.stack[1] = (uint32_t)r.range(0, 150);
    c.stack[2] = r.chance(70) ? (uint32_t)r.range(0, 255) : win_color(r) & 0xff00ffff;
    c.stack[3] = (uint32_t)r.range(-2, n + 2);
    c.args = {(uint32_t)text_string(r, c), (uint32_t)dlg_list(r, c, n), (uint32_t)n, r.chance(30) ? fake_cb(r) : 0, c.stack};
}
static void make_dlg_get_str(Rng& r, FuzzCase& c) {      // (dest, length, title, x; y)
    static const uint32_t keys[] = {0x8, 0x8, 0x41, 0x62, 0x33, 0x20, 0x7e, 0x148, 0x1ff, 0x0d};
    dlg_setup(r, c, keys, 10);
    dlg_big_screen(r);
    const int len = r.range(0, 12);
    char* dest = (char*)c.buffer((size_t)len + 3, "the string");
    const int have = r.range(0, len);
    for (int k = 0; k < have; k++) dest[k] = (char)r.range('a', 'z');
    dest[have] = 0;
    c.stack[0] = (uint32_t)r.range(0, 150);
    c.args = {(uint32_t)dest, (uint32_t)len, (uint32_t)text_string(r, c), (uint32_t)r.range(0, 150), c.stack};
}
static void make_dlg_yes_no(Rng& r, FuzzCase& c) {       // yes_no/msg (text, x, y, colour)
    static const uint32_t keys[] = {0x79, 0x59, 0x6e, 0x4e, 0x20, 0x0d, 0x1b, 0x61, 0x148};
    dlg_setup(r, c, keys, 9);
    dlg_big_screen(r);
    c.args = {(uint32_t)text_string(r, c), (uint32_t)r.range(0, 200), (uint32_t)r.range(0, 150), win_color(r) & 0xff00ffff, c.stack};
}
static void make_dlg_debug(Rng& r, FuzzCase& c) {        // win_debug (text)
    win_setup(r, c);
    dlg_font(r);
    dlg_big_screen(r);
    G(int32_t, 0x45c300) = r.chance(70) || g_n_wins < 2 ? -1 : g_win_ids[r.range(1, g_n_wins - 1)];
    G(int32_t, 0x49d7ac) = r.range(9, 0x100);
    G(int32_t, 0x49d7a8) = r.range(0x1a, 0x90);
    const int n = r.range(0, 120);
    char* s = (char*)c.buffer((size_t)n + 1, "the text", false);
    for (int k = 0; k < n; k++) s[k] = r.chance(8) ? '\n' : (char)r.range(' ', '~');
    s[n] = 0;
    c.args = {(uint32_t)s, r.next(), r.next(), r.next(), c.stack};
}
static void make_dlg_debug_close(Rng& r, FuzzCase& c) {
    win_setup(r, c);
    G(int32_t, 0x45c300) = r.chance(20) || g_n_wins < 2 ? -1 : g_win_ids[r.range(1, g_n_wins - 1)];
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_dlg_input_str(Rng& r, FuzzCase& c) {    // (win, dest, max, x; y, ink, paper): room in the window for max+2 glyphs
    static const uint32_t keys[] = {0x8, 0x8, 0x41, 0x62, 0x33, 0x20, 0x7e, 0x148, 0x1ff, 0, 0x0d, 0x7f, 0x80, 0xe9, 0xff, 0x100};
    dlg_setup(r, c, keys, 16);
    const int32_t fh = G(int32_t, G(uint32_t, 0x49da90) + 4);
    const uint32_t* w = dlg_window(r, r.range(40, 200), r.range(fh + 2, fh + 40));
    if (!w || (int32_t)w[7] < fh + 2 || (int32_t)w[6] < 40) { c.args = {0xffffffff, 0, 0, 0, c.stack}; c.describe += " (no window)"; return; }
    const int32_t x = r.range(0, 8);
    const int maxc = r.range(0, ((int32_t)w[6] - x) / 17 - 2 > 0 ? ((int32_t)w[6] - x) / 17 - 2 : 0);
    char* dest = (char*)c.buffer((size_t)maxc + 4, "the string");
    const int have = r.range(0, maxc);
    for (int k = 0; k < have; k++) dest[k] = (char)r.range('a', 'z');
    dest[have] = 0;
    c.stack[0] = (uint32_t)r.range(0, (int32_t)w[7] - fh - 2);
    c.stack[1] = (uint32_t)r.range(0, 255);
    c.stack[2] = (uint32_t)r.range(0, 255);
    c.args = {w[0], (uint32_t)dest, (uint32_t)maxc, (uint32_t)x, c.stack};
    c.describe += " win " + std::to_string(w[0]) + " max " + std::to_string(maxc) + " have " + std::to_string(have) + " x " + std::to_string(x) + " y " + std::to_string((int)c.stack[0]) + " ww " + std::to_string(w[6]) + " wh " + std::to_string(w[7]);
}

// ---- 2.3a: images (datafile.c, pcx.c) -------------------------------------------------------------------------
// The game's own image files, from the user's install (never in the repo): as they are, or damaged (bytes
// changed, the end cut off), served read-only from the made-up files
static uint32_t g_loader_log[4];
static void __cdecl loader_note(uint32_t name, uint32_t pal, uint32_t pw, uint32_t ph) {
    g_loader_log[0]++;
    g_loader_log[1] = (uint32_t)strlen((const char*)name);
    g_loader_log[2] = pal;
    g_loader_log[3] = (pw ? 1 : 0) | (ph ? 2 : 0);
}
static __declspec(naked) void fake_loader() {                // (name, palette, &w, &h): logs, loads nothing
    __asm push ecx
    __asm push edx
    __asm push ebx
    __asm push ecx
    __asm push ebx
    __asm push edx
    __asm push eax
    __asm call loader_note
    __asm add esp, 16
    __asm pop ebx
    __asm pop edx
    __asm pop ecx
    __asm xor eax, eax
    __asm ret
}
static const char* real_image(Rng& r, std::string& rel) {
    const std::vector<std::string>& pcx = fuzz_real_list("DATA\\RES\\*.PCX");
    if (pcx.empty()) return nullptr;
    rel = "DATA\\RES\\" + pcx[r.range(0, (int)pcx.size() - 1)];
    return rel.c_str();
}
static int g_img_min;                                     // the shortest a damaged file is cut to
// a file in slot 3 named `name`: a real image (maybe damaged), or (no install) a few random bytes
static void img_file(Rng& r, FuzzCase& c, const char* name) {
    std::string rel;
    const std::vector<uint8_t>* real = real_image(r, rel) ? fuzz_real_file(rel.c_str()) : nullptr;
    uint32_t n = real ? (uint32_t)real->size() : (uint32_t)r.range(0, 200);
    uint8_t* d = c.buffer(n + 16, "the file's bytes", false);
    for (uint32_t k = 0; k < n; k++) d[k] = real ? (*real)[k] : (uint8_t)r.next();
    if (real && r.chance(40)) {                             // damaged
        // (not the picture's size -- window, planes, bytes per line: a width past the bytes per line walks
        // the original's row pointer off its block, as it would crash the game)
        for (int k = r.range(1, 6); k > 0; k--) {
            int at = r.chance(60) ? r.range(0, 127) : r.range(0, (int)n - 1);
            if ((at >= 4 && at < 0xc) || (at >= 0x41 && at < 0x44)) at = 0x80 + at;
            if (at < (int)n) d[at] = (uint8_t)r.next();
        }
        if (r.chance(30)) n = (uint32_t)r.range(g_img_min < (int)n ? g_img_min : (int)n, (int)n);
    }
    fuzz_fs_put_ro(3, name, d, n);
    std::string in_c = std::string("c") + (char)92 + name;      // (and in the patches directory "c", when that's the one)
    fuzz_fs_put_ro(4, in_c.c_str(), d, n);
    c.describe += " " + (real ? rel : std::string("random")) + " (" + std::to_string(n) + " bytes)";
}
static void img_setup(Rng& r, FuzzCase& c) {
    g_vm_slots_next = 160;                                  // (a 640x480 picture and its copies)
    g_io_plain = true;                                      // (the C library's files free: the loaders open theirs)
    db_setup(r, c, false, 0);
    G(uint32_t, 0x45c4ac) = 0;
    memset(g_loader_log, 0, sizeof g_loader_log);
    c.regions.push_back({g_loader_log, sizeof g_loader_log});
    c.region_names.push_back("the loader's calls");
    G(uint32_t, 0x45be38) = 0x41bb56;                       // the default name mangler
    G(uint32_t, 0x45be34) = r.chance(50) ? (uint32_t)fake_loader : 0;
    G(uint8_t, 0x45bec8) = (uint8_t)(r.chance(70) ? 0 : r.range(0, 63));
    G(uint8_t, 0x45bec9) = (uint8_t)r.next();
    for (int i = 0; i < 0x8000; i += 61) G(uint8_t, 0x495390 + i) = (uint8_t)r.next();
}
// the database as the game makes it (no DAT, loose files from the current directory): after the files are
// there, as db_init lists the patch files then
static void img_db(FuzzCase& c) {
    G(uint32_t, 0x45c4a0) = 0;                              // (no patches name table, as the game has it)
    const uint32_t db = fuzz_original_at(0x43e750, 0, 0, (uint32_t)db_text(c, ""), 0, "gnw_db_init");
    // (the name table's pointer is only set with the table on: the game's database is among the first blocks,
    // fresh memory, so it's 0 there; here it would be whatever the random heap left)
    if (db + 1 > 1) G(uint32_t, db + 0x1ac) = 0;
}
static uint32_t img_stream(Rng& r, FuzzCase& c) {         // the file open through the db layer
    img_file(r, c, "f.pcx");
    img_db(c);
    return fuzz_original_at(0x43f134, (uint32_t)db_text(c, "f.pcx"), (uint32_t)db_text(c, "rb"), 0, 0, "gnw_db_fopen");
}
static void make_pcx_stream(Rng& r, FuzzCase& c) {        // read_word (s); read_header (hdr, s); read_palette (hdr, pal, s)
    img_setup(r, c);
    const uint32_t s = img_stream(r, c);
    if (s && r.chance(50)) fuzz_original_at(0x43fd08, s, (uint32_t)r.range(0, 2000), 0, 0, "gnw_db_fseek");
    uint8_t* hdr = c.buffer(0x80, "the header");
    for (int k = 0; k < 0x80; k++) hdr[k] = (uint8_t)r.next();
    hdr[1] = (uint8_t)(r.chance(70) ? 5 : r.range(0, 6));
    uint8_t* pal = c.buffer(0x300, "the palette");
    c.args = {s, (uint32_t)hdr, (uint32_t)pal, r.next(), c.stack};
}
// (the header from inside the file: a word read past its end is pcx_read_word's uninitialised stack word, which
// depends on the caller's frame)
static void make_pcx_header(Rng& r, FuzzCase& c) {
    g_img_min = 0x80;
    make_pcx_stream(r, c);
    g_img_min = 0;
    const uint32_t s = c.args.eax;
    if (s) fuzz_original_at(0x43fd08, s, 0, 0, 0, "gnw_db_fseek");
    if (s && fuzz_original_at(0x441284, s, 0, 0, 0, "gnw_db_filelength") < 0x80) c.args.eax = 0;
    c.args = {c.args.edx, c.args.eax, r.next(), r.next(), c.stack};
    if (!c.args.edx) c.args.eax = (uint32_t)c.buffer(0x80, "the header");    // (no stream: nothing to read, all -1)
}
static void make_pcx_palette(Rng& r, FuzzCase& c) { make_pcx_stream(r, c); c.args = {c.args.edx, c.args.ebx, c.args.eax, r.next(), c.stack}; }
static void make_pcx_line(Rng& r, FuzzCase& c) {          // decode_line (buf, width, s)
    img_setup(r, c);
    const uint32_t s = img_stream(r, c);
    if (s) fuzz_original_at(0x43fd08, s, (uint32_t)(r.chance(60) ? 128 : r.range(0, 4000)), 0, 0, "gnw_db_fseek");
    const int32_t w = r.chance(90) ? r.range(0, 700) : r.range(-3, 0);
    c.args = {(uint32_t)c.buffer((size_t)(w > 0 ? w : 1) + 64, "the line"), (uint32_t)w, s, r.next(), c.stack};
}
static void make_img_load(Rng& r, FuzzCase& c) {          // pcx_load (name, &w, &h, pal); datafile_read(_raw) (name, &w, &h); load_palette/load_block
    img_setup(r, c);
    static const char* const names[] = {"f.pcx", "f.pcx", "F.PCX", "f.ani", "f", "nofile.pcx", "f.pcx.x"};
    const char* name = names[r.range(0, 6)];
    img_file(r, c, r.chance(85) ? name : "other.pcx");
    img_db(c);
    c.args = {(uint32_t)db_text(c, name), (uint32_t)c.buffer(4, "w"), (uint32_t)c.buffer(4, "h"), (uint32_t)c.buffer(0x300, "the palette"), c.stack};
    c.describe += std::string(" as ") + name;
}
static void make_img_convert(Rng& r, FuzzCase& c) {       // convert(_vga) (pixels, palette, w, h)
    img_setup(r, c);
    const int32_t w = r.range(0, 64), h = r.range(0, 48);
    uint8_t* px = c.buffer((size_t)(w * h + 1), "the pixels");
    for (int k = 0; k < w * h; k++) px[k] = (uint8_t)r.next();
    uint8_t* pal = c.buffer(0x300, "the palette", false);
    for (int k = 0; k < 0x300; k++) pal[k] = (uint8_t)r.next();
    c.args = {(uint32_t)px, (uint32_t)pal, (uint32_t)w, (uint32_t)h, c.stack};
}
static void make_img_convert_vga(Rng& r, FuzzCase& c) {   // a VGA palette: 6-bit (more indexes past the inverse table)
    make_img_convert(r, c);
    uint8_t* pal = (uint8_t*)c.args.edx;
    for (int k = 0; k < 0x300; k++) pal[k] &= 0x3f;
}
static int32_t* g_trim_w, * g_trim_h;
static void trim_normalize() { if (*g_trim_h == 0) *g_trim_w = 0; }      // (no row kept: the original's width is stack garbage)
static void make_img_trim(Rng& r, FuzzCase& c) {          // trim (pixels, &w, &h)
    img_setup(r, c);
    const int32_t w = r.range(0, 40), h = r.range(0, 30);
    uint8_t* px = c.buffer((size_t)(w * h + 1), "the pixels");
    const int32_t cw = r.range(0, w), ch = r.range(0, h);
    for (int32_t y = 0; y < h; y++)
        for (int32_t x = 0; x < w; x++) px[y * w + x] = (uint8_t)(y < ch && x < cw ? r.range(1, 255) : r.chance(70) ? 0 : r.next());
    g_trim_w = (int32_t*)c.buffer(4, "w");
    g_trim_h = (int32_t*)c.buffer(4, "h");
    *g_trim_w = w;
    *g_trim_h = h;
    c.normalize = trim_normalize;
    c.args = {(uint32_t)px, (uint32_t)g_trim_w, (uint32_t)g_trim_h, r.next(), c.stack};
}
static void make_img_misc(Rng& r, FuzzCase& c) {          // the setters, the default mangler, get_palette
    img_setup(r, c);
    c.args = {r.chance(50) ? (uint32_t)fake_loader : r.next(), r.next(), r.next(), r.next(), c.stack};
}

// ---- the game's own world, for its data loaders (2.3) ----------------------------------------------------------
// The C library's files free (the loaders open their own), no database, and what the game sets at start-up
// that the fuzz image holds garbage in: misc_data_path's rotating buffer, memory.c's procs, the message table
// (none: each message a "missing" text), the progress bar (its window not made, no window system so it never
// is), GNW's text height
static void game_globals(Rng& r);
static void game_setup(Rng& r, FuzzCase& c, uint32_t slots = 64) {
    g_vm_slots_next = slots;
    g_io_plain = true;
    db_setup(r, c, false, 0);
    game_globals(r);
}
// (the globals alone: after another setup that made its own world, e.g. GNW's windows)
static void game_globals(Rng& r) {
    G(uint32_t, 0x464824) = r.chance(80) ? 0 : 1;           // small-memory mode
    G(int32_t, 0x4604e8) = r.range(0, 4);
    G(uint32_t, 0x45bd5c) = 0;                              // memory.c: no print callback, its procs, no total
    G(uint32_t, 0x45bd60) = 0;
    G(uint32_t, 0x45bd64) = 0x41831f;
    G(uint32_t, 0x45bd68) = 0x418347;
    G(uint32_t, 0x45bd6c) = 0x418373;
    G(int32_t, 0x46024c) = 0;
    G(uint32_t, 0x460250) = 0;
    G(int32_t, 0x460555) = r.range(0, 4);
    G(int32_t, 0x45bcc0) = -1;
    G(uint32_t, 0x45c468) = 0;
    // GNW's text manager, as text_init installs it (to_buf, height, width, char width, mono width, spacing, size, max)
    { static const uint32_t m[] = {0x431f70, 0x432114, 0x432120, 0x432164, 0x432178, 0x432198, 0x4321a4, 0x4321b8};
      for (int k = 0; k < 8; k++) G(uint32_t, 0x45c378 + 4 * k) = m[k]; }
    G(uint32_t, 0x49da90) = 0x49d810;
    G(int32_t, 0x49d814) = r.range(6, 16);
    for (uint32_t a = 0x46024c; a <= 0x460258; a += 4) G(uint32_t, a) = 0;   // no messages, no values loaded
    G(int32_t, 0x460240) = 0;                               // no deinits registered yet
    G(char, 0x4649a0) = 0;                                  // the data directories (the install's, the CD's): empty
    G(char, 0x464a80) = 0;
    G(uint32_t, 0x460c04) = 0;                              // cfg.ini not read yet (cfg_get_info reads it once)
    G(uint32_t, 0x4a37a8) = 0;                              // GNW's tickers: none
    G(uint32_t, 0x46025c) = 0;                              // no debug window: a fatal exit goes straight out (not via the mouse)
    G(uint32_t, 0x460264) = 0;
    G(uint32_t, 0x460c08) = 0;
    G(uint32_t, 0x45bcd4) = 0;                              // misc_debug_init's one-shot: done
}

// ---- 2.3a: .ANI sprite files (ani.c) ----------------------------------------------------------------------------
// The game's own .ANI files from the user's install (never in the repo), served read-only under the path the
// game asks for (misc_data_path's, asked of the original). Damage never touches "CHFILE" or a chunk header (a
// damaged size has the header walk read byte by byte for up to 4 GB); the setups only ever open whole files,
// as a fatal exit in a setup ends the run.
static std::string ani_pick(Rng& r) {
    // (the files master.ali loads: others in the folder have encodings the loader rejects, fatally)
    static std::vector<std::string> v;
    if (v.empty()) {
        const std::vector<uint8_t>* ali = fuzz_real_file("DATA\\ANI\\MASTER.ALI");
        std::string line;
        for (size_t k = 0; ali && k <= ali->size(); k++) {
            const char ch = k < ali->size() ? (char)(*ali)[k] : '\n';
            if (ch != '\n' && ch != '\r') { line += (char)toupper((uint8_t)ch); continue; }
            if (line.size() > 1 && line[0] == '-' && fuzz_real_file(("DATA\\ANI\\" + line.substr(1)).c_str())) v.push_back(line.substr(1));
            line.clear();
        }
    }
    if (v.empty()) return "";
    for (int k = 0; k < 8; k++) {                           // (mostly the small ones: every case compares the arena)
        const std::string& n = v[r.range(0, (int)v.size() - 1)];
        const std::vector<uint8_t>* d = fuzz_real_file(("DATA\\ANI\\" + n).c_str());
        if (d && (d->size() < 40000 || r.chance(15))) return n;
    }
    return v[0];
}
static std::string ani_base(const std::string& file) {     // "KFACE.ANI" -> "kface"
    std::string n = file.substr(0, file.find('.'));
    for (char& ch : n) ch = (char)tolower((uint8_t)ch);
    return n;
}
static int g_ani_slot;
static bool g_ani_seq_damage_only;                        // (load_sequence's setup loads the frames: whole CIMGs)
// Every chunk header of the served files: size, leaf and offset. A chunk table entry's bytes +0xa..+0xb and
// +0x10..+0x13 are the original's stack leftovers; tables are grown (realloc) and freed, so normalize finds them
// wherever they are in the heap by their size, leaf and offset (not the tag: in a freed block the allocator's
// link is written over the first one), and clears those
static std::unordered_set<uint64_t> g_ani_keys;
static std::unordered_set<uint64_t> g_ani_any;                // (the same without the size)
static uint64_t ani_key(uint32_t size, uint16_t leaf, uint32_t offset) { return size | (uint64_t)(offset | (uint32_t)leaf << 31) << 32; }
static uint8_t* g_ani_heap;
static uint32_t g_ani_heap_n;
static void ani_chunks_normalize() {
    for (uint32_t at = 0; g_ani_heap && at + 0x14 <= g_ani_heap_n; at += 2) {     // (blocks: 2-aligned)
        uint8_t* e = g_ani_heap + at;
        const uint16_t leaf = *(const uint16_t*)(e + 8);
        const uint32_t offset = *(const uint32_t*)(e + 0xc);
        if (leaf > 1 || offset < 16 || offset > 0x1000000) continue;
        const uint32_t size = *(const uint32_t*)(e + 4);
        const bool link = size - (uint32_t)g_ani_heap < g_ani_heap_n;   // (a freed block's first: links over tag and size)
        if (g_ani_keys.count(ani_key(link ? 0 : size, leaf, offset)) || (link && g_ani_any.count(ani_key(0, leaf, offset)))) {
            *(uint16_t*)(e + 0xa) = 0;
            *(uint32_t*)(e + 0x10) = 0;
        }
    }
}
// a real .ANI (maybe damaged) at `path` in the next free slot (3, 4, 5); false when it couldn't be
static bool ani_serve(Rng& r, FuzzCase& c, const std::string& file, const std::string& path, bool damage) {
    const std::vector<uint8_t>* real = file.empty() ? nullptr : fuzz_real_file(("DATA\\ANI\\" + file).c_str());
    if (!real || g_ani_slot > 5 || path.size() >= 38) return false;
    uint32_t n = (uint32_t)real->size();
    uint8_t* d = c.buffer(n + 16, "an .ANI's bytes", false);
    memcpy(d, real->data(), n);
    if (damage && r.chance(40)) {                           // fields the real files never vary
        bool after_seq = false;
        for (uint32_t at = 6; at + 10 <= n;) {
            const uint32_t size = *(const uint32_t*)(d + at + 4);
            uint16_t& leaf = *(uint16_t*)(d + at + 8);
            const uint32_t body = at + 10;
            if (!g_ani_seq_damage_only && leaf == 1 && !memcmp(d + at, "CIMG", 4) && body + 0x18 <= n && r.chance(25))
                d[body + 0x16 + r.range(0, 1)] = (uint8_t)r.next();          // the key colour's top half
            if (leaf == 1 && after_seq && body + 0x2e <= n && r.chance(30))
                d[body + 0x2b + 2 * r.range(0, 1)] |= 0x80;                    // info0/info1 negative
            after_seq = !memcmp(d + at, "SEQ ", 4);
            if (after_seq && leaf == 0 && r.chance(10)) leaf = 1;              // a SEQ made a leaf
            at += 10 + (leaf == 1 ? size : 0);
            if (at < 16) break;
        }
    }
    if (damage && !g_ani_seq_damage_only && r.chance(30)) {
        std::vector<bool> hdr(n, false);                    // "CHFILE" and every chunk header
        for (uint32_t k = 0; k < 6 && k < n; k++) hdr[k] = true;
        for (uint32_t at = 6; at + 10 <= n;) {
            for (uint32_t k = 0; k < 10; k++) hdr[at + k] = true;
            const uint32_t size = *(const uint32_t*)(d + at + 4);
            const bool leaf = *(const uint16_t*)(d + at + 8) == 1;
            at += 10 + (leaf ? size : 0);
        }
        for (int k = r.range(1, 4); k > 0; k--) {
            const uint32_t at = (uint32_t)r.range(0, (int)n - 1);
            if (!hdr[at]) d[at] = (uint8_t)(r.chance(50) ? r.next() : d[at] ^ (1 << r.range(0, 7)));
        }
        if (r.chance(25)) n = (uint32_t)r.range((int)n / 2, (int)n);
    }
    for (uint32_t at = 6; at + 10 <= n;) {                  // the headers ani_open_file will keep (normalize's)
        const uint32_t size = *(const uint32_t*)(d + at + 4);
        const uint16_t leaf = *(const uint16_t*)(d + at + 8);
        g_ani_keys.insert(ani_key(size, leaf, at + 10)); g_ani_any.insert(ani_key(0, leaf, at + 10));
        at += 10 + (leaf == 1 ? size : 0);
        if (at < 16) break;                                 // (wrapped)
    }
    fuzz_fs_put_ro(g_ani_slot++, path.c_str(), d, n);
    c.describe += " " + file + (n != real->size() ? " (cut)" : "");
    return true;
}
static std::string ani_path(FuzzCase& c, const std::string& name) {    // misc_data_path's path for a name
    const uint32_t p = fuzz_original_at(0x411d17, (uint32_t)db_text(c, name), 0, 0, 0, "misc_data_path");
    return p ? std::string((const char*)p) : name;
}
static void ani_setup(Rng& r, FuzzCase& c, int preload = 70) {
    game_setup(r, c, 1024);                                 // (decoded frames: a 16 MB arena)
    g_ani_slot = 3;
    g_ani_keys.clear();
    g_ani_any.clear();
    g_ani_heap = nullptr;
    for (size_t k = 0; k < c.region_names.size(); k++)
        if (c.region_names[k] == "the heap's memory") { g_ani_heap = (uint8_t*)c.regions[k].p; g_ani_heap_n = c.regions[k].n; }
    c.normalize = ani_chunks_normalize;
    for (uint32_t a = 0x461b54; a <= 0x461b70; a += 4) G(uint32_t, a) = 0;
    memset((void*)0x461ac4, 0, 0x90);
    if (r.chance(preload)) {                          // files loaded already: frames and sequences there
        for (int k = r.range(1, 2); k > 0; k--) {
            const std::string f = ani_pick(r);
            if (!ani_serve(r, c, f, ani_path(c, ani_base(f) + ".ani"), false)) continue;
            fuzz_original_at(0x41d3b5, (uint32_t)db_text(c, ani_base(f)), 0, 0, 0, "ani_load_file");
        }
        if (G(int32_t, 0x461b58) > 1)                       // sorted, as ani_load_all leaves them (find needs it)
            fuzz_original_at(0x452231, G(uint32_t, 0x461b5c), G(uint32_t, 0x461b58), 0x3c, 0x41d669, "qsort");
    }
}
static void make_ani_rle(Rng& r, FuzzCase& c) {           // (src, srclen, dst, dstlen)
    ani_setup(r, c, 0);
    const int sn = r.range(0, 200), dn = r.range(0, 300);
    uint8_t* src = c.buffer((size_t)sn + 1100, "the source", false);   // (a run reads on past srclen)
    for (int k = 0; k < sn + 1100; k++)
        src[k] = (uint8_t)(r.chance(5) ? 0xff : r.chance(30) ? 0x80 | r.range(0, 6) : r.chance(40) ? r.range(0, 6) : r.next());
    c.args = {(uint32_t)src, (uint32_t)sn, (uint32_t)c.buffer((size_t)dn + 300, "the pixels"), (uint32_t)dn, c.stack};
}
static void make_ani_state(Rng& r, FuzzCase& c) {         // frame_alloc, seq_alloc, free_all; state_count (n)
    ani_setup(r, c);
    if (r.chance(20)) { G(int32_t, 0x461b68) = G(int32_t, 0x461b60); G(int32_t, 0x461b58) = G(int32_t, 0x461b54); }   // full
    c.args = {(uint32_t)r.range(-2, G(int32_t, 0x461b58) + 2), r.next(), r.next(), r.next(), c.stack};
}
static void make_ani_frame(Rng& r, FuzzCase& c) {         // alloc_bitmap (frame); crop (frame, key, shrink)
    ani_setup(r, c, 0);
    int16_t* f = (int16_t*)c.buffer(12, "the frame");
    const int w = r.chance(10) ? 40 : r.range(0, 44), h = r.chance(10) ? 36 : r.range(0, 40);
    f[0] = (int16_t)r.range(-5, 40); f[1] = (int16_t)r.range(-5, 40); f[2] = (int16_t)w; f[3] = (int16_t)h;
    uint8_t* bm = (uint8_t*)fuzz_original_at(0x4184d0, (uint32_t)(w * h > 0 ? w * h : 1), (uint32_t)db_text(c, "fuzz"), 1, 0, "mem_malloc");
    const int l = r.range(0, w), rt = r.range(0, w - l), t = r.range(0, h), b = r.range(0, h - t);
    const uint32_t key = r.chance(70) ? 0 : r.chance(90) ? (uint32_t)r.range(0, 255) : 0x100;
    for (int y = 0; bm && y < h; y++)
        for (int x = 0; x < w; x++)
            bm[y * w + x] = (x < l || x >= w - rt || y < t || y >= h - b || r.chance(20)) ? (uint8_t)key : (uint8_t)r.next();
    *(uint32_t*)(f + 4) = (uint32_t)bm;
    c.args = {(uint32_t)f, key, (uint32_t)(r.chance(60) ? 1 : 0), r.next(), c.stack};
}
static void ani_open(Rng& r, FuzzCase& c) {               // an .ANI open by the original ani_open_file
    const std::string f = ani_pick(r);
    if (ani_serve(r, c, f, "x.ani", true)) fuzz_original_at(0x41d1a7, (uint32_t)db_text(c, "x.ani"), 0, 0, 0, "ani_open_file");
}
// the number of a top-level chunk with this tag in the open file (or any chunk, now and then)
static int ani_chunk_of(Rng& r, const char* tag) {
    const int32_t n = G(int32_t, 0x461ac4 + 0x6c);
    const uint8_t* t = (const uint8_t*)G(uint32_t, 0x461ac4 + 0x70);
    if (!t || n <= 0) return 0;
    std::vector<int> hits;
    for (int i = 0; i < n; i++) if (!memcmp(t + i * 0x14, tag, 4) && !*(const uint16_t*)(t + i * 0x14 + 8)) hits.push_back(i);
    return hits.empty() || r.chance(3) ? r.range(0, n - 1) : hits[r.range(0, (int)hits.size() - 1)];
}
static void make_ani_load_frame(Rng& r, FuzzCase& c) {    // (file, FRAM number)
    ani_setup(r, c);
    ani_open(r, c);
    c.args = {0x461ac4, (uint32_t)ani_chunk_of(r, "FRAM"), r.next(), r.next(), c.stack};
}
static void make_ani_load_seq(Rng& r, FuzzCase& c) {      // (file, SEQ number): the file's frames loaded first
    ani_setup(r, c);
    g_ani_seq_damage_only = true;
    ani_open(r, c);
    g_ani_seq_damage_only = false;
    const int32_t n = G(int32_t, 0x461ac4 + 0x6c);
    const uint8_t* t = (const uint8_t*)G(uint32_t, 0x461ac4 + 0x70);
    const bool all = r.chance(95);
    for (int i = 0; i < n; i++)
        if (all || r.chance(80)) if (!memcmp(t + i * 0x14, "FRAM", 4) && !*(const uint16_t*)(t + i * 0x14 + 8))
            fuzz_original_at(0x41c837, 0x461ac4, (uint32_t)i, 0, 0, "ani_load_frame");
    c.args = {0x461ac4, (uint32_t)ani_chunk_of(r, "SEQ "), r.next(), r.next(), c.stack};
}
static void make_ani_file(Rng& r, FuzzCase& c) {          // chunk_alloc, close_file (file)
    ani_setup(r, c);
    if (r.chance(80)) ani_open(r, c);
    if (r.chance(15)) G(int32_t, 0x461ac4 + 0x6c) = G(int32_t, 0x461ac4 + 0x68);   // (the table full)
    c.args = {0x461ac4, r.next(), r.next(), r.next(), c.stack};
}
static void make_ani_open(Rng& r, FuzzCase& c) {          // open_file (path)
    ani_setup(r, c);
    const bool there = ani_serve(r, c, ani_pick(r), "x.ani", true);
    c.args = {(uint32_t)db_text(c, there || r.chance(50) ? "x.ani" : "y.ani"), r.next(), r.next(), r.next(), c.stack};
}
static void make_ani_load_file(Rng& r, FuzzCase& c) {     // load_file (name, with ".ani" or without)
    ani_setup(r, c);
    const std::string f = ani_pick(r), name = ani_base(f);
    ani_serve(r, c, f, ani_path(c, name + ".ani"), true);
    c.args = {(uint32_t)db_text(c, r.chance(40) ? name + ".ani" : name), r.next(), r.next(), r.next(), c.stack};
    fuzz_use_rewrite("ani_open_file");                     // (its chunk tables' stack leftovers: none)
}
static void make_ani_load_all(Rng& r, FuzzCase& c) {      // master.ali naming one or two real files, and comments
    ani_setup(r, c, 0);
    G(uint32_t, 0x464824) = r.chance(50) ? 0 : 1;           // (small-memory mode half the time here)
    std::string ali = ";\r\n; a list\r\n\r\n";
    for (int k = r.range(1, 2); k > 0; k--) {
        static const char* const sm[] = {"CORNER0.ANI", "CORNER1.ANI", "XPLODE1.ANI", "XPLODE2.ANI"};   // (the small-memory skips)
        const std::string f = r.chance(30) && fuzz_real_file((std::string("DATA") + (char)92 + "ANI" + (char)92 + sm[0]).c_str()) ? sm[r.range(0, 3)] : ani_pick(r);
        const std::string name = ani_base(f);
        ani_serve(r, c, f, ani_path(c, name + ".ani"), true);
        ali += (r.chance(15) ? ";-" : "-") + name + ".ani\r\n" + (r.chance(50) ? "\r\n" : "");
    }
    if (r.chance(20)) ali += "-corner5.ani\r\n";             // (skipped in small-memory mode; else no file: fatal)
    if (r.chance(30)) ali.resize(ali.size() - 2);           // (no newline at the end)
    uint8_t* d = c.buffer(ali.size() + 1, "master.ali", false);
    memcpy(d, ali.data(), ali.size());
    if (r.chance(95)) fuzz_fs_put_ro(2, ani_path(c, "master.ali").c_str(), d, (uint32_t)ali.size());
    fuzz_use_rewrite("ani_open_file");
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static std::string ani_some_seq(Rng& r) {                 // a loaded sequence's name (in another case now and then)
    const int32_t n = G(int32_t, 0x461b58);
    std::string s = n > 0 ? std::string((const char*)(G(uint32_t, 0x461b5c) + 0x3c * (uint32_t)r.range(0, n - 1))) : "";
    if (r.chance(30)) for (char& ch : s) ch = (char)toupper((uint8_t)ch);
    return s;
}
static void make_ani_list(Rng& r, FuzzCase& c) {          // list_sequences (list, prefix or 0)
    ani_setup(r, c);
    uint32_t* l = (uint32_t*)c.buffer(8, "the list");
    l[0] = l[1] = 0;
    const std::string s = ani_some_seq(r);
    c.args = {(uint32_t)l, r.chance(30) ? 0 : (uint32_t)db_text(c, s.substr(0, r.range(0, (int)s.size()))), r.next(), r.next(), c.stack};
}
static void make_ani_find(Rng& r, FuzzCase& c) {          // find / state count by name (name): one loaded (a
    ani_setup(r, c, 100);                                        // missing one loops for ever in the original)
    c.args = {(uint32_t)db_text(c, ani_some_seq(r)), r.next(), r.next(), r.next(), c.stack};
}
static void make_ani_compare(Rng& r, FuzzCase& c) {       // seq_compare (a, b)
    ani_setup(r, c, 0);
    static const char* const ns[] = {"bomb", "Bomb", "bombs", "flame", "", "a", "BOMB"};
    uint8_t* a = c.buffer(0x3c, "a", false);
    uint8_t* b = c.buffer(0x3c, "b", false);
    strcpy((char*)a, ns[r.range(0, 6)]);
    strcpy((char*)b, ns[r.range(0, 6)]);
    c.args = {(uint32_t)a, (uint32_t)b, r.next(), r.next(), c.stack};
}

// ---- 2.3b: text data (misc.c, options.c, tunes.c) -------------------------------------------------------------
// Text files: the install's own (VALUELST.RES, MESSAGES.TXT, options.ini, SOUNDLST.RES) or made up, changed as
// a person editing them might: lines dropped, doubled or swapped, numbers changed, signs and spaces, a line
// longer than the readers' buffers, CRs dropped or added, the case changed, the end cut off or the last newline
// gone
static void text_mutate(Rng& r, std::string& s, int edits) {
    for (int e = 0; e < edits && !s.empty(); e++) {
        const size_t at = (size_t)r.range(0, (int)s.size() - 1);
        size_t bol = s.rfind('\n', at);
        bol = bol == std::string::npos ? 0 : bol + 1;
        size_t eol = s.find('\n', at);
        eol = eol == std::string::npos ? s.size() : eol + 1;
        switch (r.range(0, 11)) {
        case 0: s.erase(bol, eol - bol); break;                                           // a line dropped
        case 1: s.insert(eol, s.substr(bol, eol - bol)); break;                           // doubled
        case 2: if (isdigit((uint8_t)s[at])) s[at] = (char)('0' + r.range(0, 9)); break;  // a digit
        case 3: s.insert(at, r.chance(50) ? "-" : r.chance(50) ? " " : "\t"); break;
        case 4: s.insert(at, std::string((size_t)r.range(250, 600), (char)r.range('a', 'z'))); break;   // too long
        case 5: { size_t cr = s.find('\r', at); if (cr != std::string::npos) s.erase(cr, 1); else s.insert(at, "\r"); } break;
        case 6: s[at] = (char)(isupper((uint8_t)s[at]) ? tolower((uint8_t)s[at]) : toupper((uint8_t)s[at])); break;
        case 7: s.resize((size_t)r.range(0, (int)s.size())); break;                       // cut off
        case 8: s.insert(at, std::to_string(r.chance(50) ? r.range(-5, 400) : (int)r.next())); break;
        case 9: s.insert(at, std::string(1, "=,;:\"%#\\"[r.range(0, 7)])); break;
        case 10: s[at] = (char)r.range(1, 255); break;
        case 11: if (!s.empty() && s.back() == '\n') s.pop_back(); if (!s.empty() && s.back() == '\r') s.pop_back(); break;
        }
    }
}
// a text file in `slot` named `path`: the install's `rel` (maybe changed), or `made` when there's no install
static std::string text_serve(Rng& r, FuzzCase& c, int slot, const std::string& path, const char* rel, int change_pct = 60) {
    const std::vector<uint8_t>* real = rel ? fuzz_real_file(rel) : nullptr;
    std::string s = real ? std::string(real->begin(), real->end()) : std::string();
    if (r.chance(change_pct)) text_mutate(r, s, r.range(1, 6));
    static const char* dump = getenv("FUZZ_TEXT_DUMP");     // (the last file served, to look at a case that hangs)
    if (dump) if (FILE* f = fopen(dump, "wb")) { fwrite(s.data(), 1, s.size(), f); fclose(f); }
    uint8_t* d = c.buffer(s.size() + 1, "a text file's bytes", false);
    memcpy(d, s.data(), s.size());
    fuzz_fs_put_ro(slot, path.c_str(), d, (uint32_t)s.size());
    c.describe += std::string(" ") + (rel ? rel : "made") + " (" + std::to_string(s.size()) + " bytes)";
    return s;
}

// VALUELST.RES loaded by the original, as the game has it before options or schemes are read (value_get of a
// number not there is fatal); slot 5
static void values_load(Rng& r, FuzzCase& c, int slot = 5) {
    const uint32_t p = fuzz_original_at(0x411d17, (uint32_t)db_text(c, "valuelst.res"), 0, 0, 0, "misc_data_path");
    text_serve(r, c, slot, (const char*)p, "DATA\\RES\\VALUELST.RES", 0);
    fuzz_original_at(0x4121ff, 0, 0, 0, 0, "misc_load_valuelst");
}
// options.c's globals: the 21 option values (two strings) and the two key sets
static const uint32_t k_opt_ints[] = {0x464998, 0x464a7c, 0x464974, 0x464930, 0x464964, 0x464940, 0x464ae8, 0x46497c,
    0x4648bc, 0x464948, 0x464968, 0x464990, 0x464928, 0x4648c0, 0x464970, 0x46482c, 0x4648b8, 0x464828, 0x464824};
static void options_random(Rng& r) {
    for (uint32_t a : k_opt_ints) G(int32_t, a) = r.chance(60) ? r.range(-2, 3) : r.chance(50) ? r.range(-100, 2000) : (int32_t)r.next();
    static const char* const s[] = {"BASIC.SCH", "x", "", "555-1212", "A LONGER NAME.SCH"};
    strcpy((char*)0x4648c4, s[r.range(0, 4)]);
    strcpy((char*)0x464830, s[r.range(0, 4)]);
    for (int k = 0; k < 20; k++) G(int32_t, 0x4645bc + 4 * k) = r.chance(70) ? r.range(0, 255) : (int32_t)r.next();
    G(uint32_t, 0x45b910) = 0x458654;                       // the ini's name: "options.ini"
    G(int32_t, 0x4a2ca4) = r.range(0, 5);                   // the keyboard layout
}
static std::string options_made(Rng& r) {                 // an options.ini of the keywords, in any order
    static const char* const kw[] = {"levelno", "num_to_win_match", "enclosement_depth", "conveyor_speed", "team_play",
        "random_start", "stomped_bombs_detonate", "win_by_kills", "goldman", "schemefilename", "playtime",
        "assign_keyboards", "diseases_destroyable", "lost_net_revert_ai", "disable_game_music", "modemport", "modembaud",
        "modemirq", "modemdial", "netprotocol", "smallmemory", "keydef", "unknown_thing", "LevelNo"};
    std::string s = ";Bomberman Options file.\n";
    for (int k = r.range(0, 40); k > 0; k--) {
        s += kw[r.range(0, 23)];
        s += "=";
        if (r.chance(30)) s += std::to_string(r.range(-1, 2)) + "," + std::to_string(r.range(-1, 10)) + (r.chance(80) ? "," : "") + std::to_string(r.range(0, 255));
        else if (r.chance(10)) s += std::string((size_t)r.range(60, 140), 'Q');
        else s += std::to_string(r.chance(70) ? r.range(-3, 700) : r.range(-100000, 100000));
        s += r.chance(30) ? "\r\n" : "\n";
        if (r.chance(5)) s += "x\n";                         // (a one-character line)
        if (r.chance(5)) s += std::string("playtime=") + (r.chance(50) ? "1001" : "1000") + "\n";
    }
    return s;
}
static void options_setup(Rng& r, FuzzCase& c, bool ini = true) {
    game_setup(r, c);
    values_load(r, c);
    options_random(r);
    if (!ini || r.chance(10)) return;                       // (no options.ini)
    if (r.chance(50)) { text_serve(r, c, 3, "options.ini", "options.ini"); return; }
    std::string s = options_made(r);
    if (r.chance(40)) text_mutate(r, s, r.range(1, 3));
    uint8_t* d = c.buffer(s.size() + 1, "options.ini", false);
    memcpy(d, s.data(), s.size());
    fuzz_fs_put_ro(3, "options.ini", d, (uint32_t)s.size());
    c.describe += " made options.ini (" + std::to_string(s.size()) + " bytes)";
}
static void make_options(Rng& r, FuzzCase& c) { options_setup(r, c); c.args = {r.next(), r.next(), r.next(), r.next(), c.stack}; }
static void make_options_save(Rng& r, FuzzCase& c) {      // (options.ini written: no file there, or one read-only)
    options_setup(r, c, r.chance(10));
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_options_first_run(Rng& r, FuzzCase& c) { // (the path with options.ini: without it, a list box)
    options_setup(r, c);
    text_serve(r, c, 3, "options.ini", "options.ini");
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}

// tunes.c's sound list from SOUNDLST.RES (slot 4; whole for a setup's load: no file is fatal), sound.ini through
// the db layer
static uint32_t tunes_list_serve(Rng& r, FuzzCase& c, int change_pct) {
    const uint32_t p = fuzz_original_at(0x411d17, (uint32_t)db_text(c, "soundlst.res"), 0, 0, 0, "misc_data_path");
    // (a changed list keeps a number at the end that covers the culls, which go up to 3449: a shorter table has
    // them swap the heap past it about, in the original as in the rewrite, and a later case hangs)
    const std::vector<uint8_t>* real = fuzz_real_file("DATA\\RES\\SOUNDLST.RES");
    std::string s = real ? std::string(real->begin(), real->end()) : std::string();
    if (r.chance(change_pct)) {
        text_mutate(r, s, r.range(1, 6));
        s += "\r\n3550,LAST\r\n";
    }
    uint8_t* d = c.buffer(s.size() + 1, "SOUNDLST.RES", false);
    memcpy(d, s.data(), s.size());
    fuzz_fs_put_ro(4, (const char*)p, d, (uint32_t)s.size());
    c.describe += " SOUNDLST.RES (" + std::to_string(s.size()) + " bytes)";
    return p;
}
static void tunes_setup(Rng& r, FuzzCase& c, bool loaded) {
    game_setup(r, c, 256);
    values_load(r, c);
    for (uint32_t a = 0x463080; a <= 0x463094; a += 4) G(uint32_t, a) = 0;
    G(uint32_t, 0x460260) = 0;                              // KWD: off (on, the list writes unrefsnd.lst)
    if (loaded) {
        tunes_list_serve(r, c, 0);
        fuzz_original_at(0x42814b, 0, 0, 0, 0, "tunes_load_list");
    }
}
static void make_tunes_mem(Rng& r, FuzzCase& c) {         // alloc (n); realloc/free (p, n): p a mem_malloc block
    tunes_setup(r, c, false);
    const uint32_t p = fuzz_original_at(0x4184d0, (uint32_t)r.range(1, 3000), (uint32_t)db_text(c, "fuzz"), 1, 0, "mem_malloc");
    const uint32_t n = r.chance(90) ? (uint32_t)r.range(0, 5000) : r.next() % 0x100000;
    c.args = {p, n, r.next(), r.next(), c.stack};
}
static void make_tunes_alloc(Rng& r, FuzzCase& c) { make_tunes_mem(r, c); c.args.eax = c.args.edx; }
static void make_tunes_read_ini(Rng& r, FuzzCase& c) {    // sound.ini (made: the install has none) through the db layer
    tunes_setup(r, c, false);
    if (r.chance(70)) {
        std::string s;
        for (int k = r.range(0, 12); k > 0; k--) s += std::string(r.chance(50) ? "key" : "a_long_key_name_" + std::string((size_t)r.range(0, 90), 'k')) + (r.chance(80) ? "=" : "") + std::to_string(r.range(0, 99)) + (r.chance(50) ? "\r\n" : "\n");
        uint8_t* d = c.buffer(s.size() + 1, "sound.ini", false);
        memcpy(d, s.data(), s.size());
        fuzz_fs_put_ro(3, "sound.ini", d, (uint32_t)s.size());
    }
    img_db(c);
    c.args = {(uint32_t)db_text(c, r.chance(90) ? "sound.ini" : "none.ini"), r.next(), r.next(), r.next(), c.stack};
}
static void make_tunes_loaded(Rng& r, FuzzCase& c) {      // free_list; reload_list(_2, _3) (not due, or values off)
    tunes_setup(r, c, r.chance(85));
    G(uint32_t, 0x463084) = r.chance(50) ? 0x7fffffff : 0;  // the last reload
    // the sound cache: a few 0x70-byte entries (a name, the data at +0x64 and its size at +0x68), their bytes
    const int32_t nc = r.range(0, 4);
    uint8_t* cache = c.buffer(0x70 * (size_t)(nc + 1), "the sound cache");
    uint32_t bytes = 0;
    for (int k = 0; k < nc; k++) {
        uint8_t* e = cache + 0x70 * k;
        memset(e, 0, 0x70);
        if (r.chance(30)) continue;
        strcpy((char*)e, "SOUND.RSS");
        const uint32_t n = (uint32_t)r.range(1, 2000);
        *(uint32_t*)(e + 0x64) = r.chance(90) ? fuzz_original_at(0x4184d0, n, (uint32_t)db_text(c, "fuzz"), 1, 0, "mem_malloc") : 0;
        *(uint32_t*)(e + 0x68) = n;
        bytes += n;
    }
    G(uint32_t, 0x46306c) = (uint32_t)cache;
    G(int32_t, 0x463070) = nc;
    G(uint32_t, 0x463078) = bytes;
    uint32_t* v = (uint32_t*)G(uint32_t, 0x460254);
    if (v && r.chance(70)) v[r.chance(50) ? 3 : 7] = 0;
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_tunes_cull(Rng& r, FuzzCase& c) {        // cull_series (first, last, keep)
    tunes_setup(r, c, true);
    static const int ranges[][3] = {{200, 299, 3}, {400, 499, 7}, {700, 999, 7}, {1200, 1299, 2}, {1400, 1699, 7}, {2300, 2599, 8}, {2700, 2799, 5}, {3000, 3049, 4}, {3050, 3099, 4}, {3400, 3449, 4}};
    const int* g = ranges[r.range(0, 9)];
    const int32_t n = G(int32_t, 0x463080);
    int first = g[0], last = g[1];
    if (r.chance(20)) { first = r.range(0, n > 1 ? n - 1 : 0); last = first + r.range(0, 50); }
    const uint32_t* files = (const uint32_t*)G(uint32_t, 0x463094);
    if (r.chance(30) && files) {                            // (a range ending on an entry)
        last = first;
        for (int k = first; k < n && k < first + 120; k++) if (files[k] && r.chance(30)) { last = k; break; }
    }
    c.args = {(uint32_t)first, (uint32_t)last, (uint32_t)(r.chance(10) ? r.range(0, 1) : r.range(1, 8)), r.next(), c.stack};
}
static void make_tunes_load(Rng& r, FuzzCase& c) {        // load_list: the real list (changed), KWD sometimes on
    tunes_setup(r, c, false);
    if (r.chance(97)) tunes_list_serve(r, c, 70);
    if (r.chance(20)) G(uint32_t, 0x460260) = 1;
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}

// misc.c: MESSAGES.TXT from the current directory (slot 3), loaded by the original
static void messages_load(Rng& r, FuzzCase& c, int change_pct = 0) {
    const std::vector<uint8_t>* real = fuzz_real_file("MESSAGES.TXT");
    std::string s = real ? std::string(real->begin(), real->end()) : std::string();
    if (r.chance(40)) s = "0,\"message zero\"\r\n" + s;                 // (the file has none)
    if (r.chance(change_pct)) text_mutate(r, s, r.range(1, 6));
    uint8_t* d = c.buffer(s.size() + 1, "messages.txt", false);
    memcpy(d, s.data(), s.size());
    fuzz_fs_put_ro(3, "messages.txt", d, (uint32_t)s.size());
    fuzz_original_at(0x412547, 0, 0, 0, 0, "misc_load_messages");
}
static void misc_setup(Rng& r, FuzzCase& c, bool values = true, bool messages = false) {
    game_setup(r, c, 128);
    for (uint32_t a = 0x46024c; a <= 0x460264; a += 4) if (a != 0x460260) G(uint32_t, a) = 0;
    G(uint32_t, 0x460264) = 0;                              // (no debug window set up on the first clue)
    G(uint32_t, 0x45bcd4) = 0;                              // misc_debug_init's one-shot: done
    G(uint32_t, 0x46025c) = 0;
    G(int32_t, 0x460260) = r.chance(80) ? 0 : r.range(-3, 3);   // KWD
    G(int32_t, 0x460248) = r.chance(50) ? 0 : 1;            // the path case
    G(int32_t, 0x460240) = r.chance(70) ? r.range(0, 6) : r.range(28, 32);    // the deinits registered
    for (int k = 0; k < 32; k++)                            // misc_get_kwd (no trace), misc_set_kwd (KWD = its EAX), none
        G(uint32_t, 0x4601c0 + 4 * k) = r.chance(50) ? 0x413d01 : r.chance(80) ? 0x413d23 : 0;
    if (values) values_load(r, c);
    if (messages) messages_load(r, c);
}
static char* misc_text(Rng& r, FuzzCase& c, size_t extra = 0) {   // a writable string: paths, words, cases
    static const char* const s[] = {"Hello World", "  two  words\tand a tab ", "DATA@B@RES@B@@B@X.PCX", "a/b//c@B@@B@@B@d",
        "", " ", "\t\tx", "MiXeD cAsE 123 !@#", "one", "a b c d e f g h i j k l m n o p", "@B@@B@", "c:/Games/Bomb/../X.Y"};
    std::string t = s[r.range(0, 11)];
    for (size_t k; (k = t.find("@B@")) != std::string::npos;) t.replace(k, 3, std::string(1, (char)92));
    if (r.chance(20)) for (int k = r.range(1, 20); k > 0; k--) t += (char)r.range(1, 255);
    char* p = (char*)c.buffer(t.size() + 1 + extra, "the string");
    memcpy(p, t.c_str(), t.size() + 1);
    return p;
}
static void make_value_get(Rng& r, FuzzCase& c) {         // value_get / value_set (n, v)
    misc_setup(r, c);
    const int32_t n = G(int32_t, 0x460258);
    const int32_t* v = (const int32_t*)G(uint32_t, 0x460254);
    static const int32_t edge[] = {0, -1, 1, 2, -2};
    int32_t k = r.range(-3, n + 3);                         // (mostly a value that's there: one not is fatal)
    if (r.chance(25)) {                                     // (the edges: 0, n - 1, n, n + 1, -1)
        const int32_t e = edge[r.range(0, 4)];
        c.args = {(uint32_t)(e == 0 ? 0 : e == -1 ? n - 1 : e == 1 ? n : e == 2 ? n + 1 : -1), r.next(), r.next(), r.next(), c.stack};
        return;
    }
    for (int tries = 0; tries < 50 && r.chance(95) && v && n > 0; tries++)
        if (v[k = r.range(0, n - 1)] != -12345) break;
    c.args = {(uint32_t)k, r.next(), r.next(), r.next(), c.stack};
}
static void make_load_valuelst(Rng& r, FuzzCase& c) {     // VALUELST.RES changed; an earlier array or not
    misc_setup(r, c, r.chance(50));
    const uint32_t p = fuzz_original_at(0x411d17, (uint32_t)db_text(c, "valuelst.res"), 0, 0, 0, "misc_data_path");
    text_serve(r, c, 5, (const char*)p, "DATA\\RES\\VALUELST.RES", 70);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_load_messages(Rng& r, FuzzCase& c) {     // MESSAGES.TXT changed (or none)
    misc_setup(r, c, true, r.chance(30));
    if (r.chance(95)) text_serve(r, c, 4, "messages.txt", "MESSAGES.TXT", 70);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_get_message(Rng& r, FuzzCase& c) {       // get_message (n)
    misc_setup(r, c, false, r.chance(85));
    const int32_t n = G(int32_t, 0x46024c);
    c.args = {(uint32_t)(r.chance(80) ? r.range(0, n + 2) : (int32_t)r.next()), r.next(), r.next(), r.next(), c.stack};
}
static void make_misc_loaded(Rng& r, FuzzCase& c) {       // free_values_messages; init; call_deinits
    misc_setup(r, c, r.chance(80), r.chance(80));
    text_serve(r, c, 4, "messages.txt", "MESSAGES.TXT", 10);
    if (G(uint32_t, 0x460254) == 0) {                       // (misc_init's own load: no VALUELST.RES is fatal)
        const uint32_t p = fuzz_original_at(0x411d17, (uint32_t)db_text(c, "valuelst.res"), 0, 0, 0, "misc_data_path");
        text_serve(r, c, 5, (const char*)p, "DATA\\RES\\VALUELST.RES", 0);
    }
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_clue(Rng& r, FuzzCase& c) {              // clue (string); iclue (n)
    misc_setup(r, c, false);
    c.args = {r.chance(50) ? (uint32_t)misc_text(r, c) : r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_misc_string(Rng& r, FuzzCase& c) {       // strlwr / strupr / normalize_path (s)
    misc_setup(r, c, false);
    c.args = {(uint32_t)misc_text(r, c), r.next(), r.next(), r.next(), c.stack};
}
static void make_split_words(Rng& r, FuzzCase& c) {       // (s, out[], max)
    misc_setup(r, c, false);
    char* s = misc_text(r, c);
    const int32_t max = r.chance(10) ? r.range(-2, 0) : r.range(1, 20);
    c.args = {(uint32_t)s, (uint32_t)c.buffer(4 * 40, "the words"), (uint32_t)max, r.next(), c.stack};
}
static void make_strlist(Rng& r, FuzzCase& c) {           // strlist_grow / strlist_free ({count, items})
    misc_setup(r, c, false);
    uint32_t* l = (uint32_t*)c.buffer(8, "the list");
    l[0] = l[1] = 0;
    for (int k = r.range(0, 6); k > 0; k--) {
        fuzz_original_at(0x412b89, (uint32_t)l, 0, 0, 0, "misc_strlist_grow");
        ((uint32_t*)l[1])[l[0] - 1] = r.chance(80) ? fuzz_original_at(0x4184d0, (uint32_t)r.range(1, 40), (uint32_t)db_text(c, "fuzz"), 1, 0, "mem_malloc") : 0;
    }
    c.args = {(uint32_t)l, r.next(), r.next(), r.next(), c.stack};
}
static void make_strptr_cmp(Rng& r, FuzzCase& c) {        // (&a, &b)
    misc_setup(r, c, false);
    uint32_t* a = (uint32_t*)c.buffer(4, "a");
    uint32_t* b = (uint32_t*)c.buffer(4, "b");
    a[0] = (uint32_t)misc_text(r, c);
    b[0] = r.chance(20) ? a[0] : (uint32_t)misc_text(r, c);
    c.args = {(uint32_t)a, (uint32_t)b, r.next(), r.next(), c.stack};
}
static void make_misc_small(Rng& r, FuzzCase& c) {        // set_path_case, dir_name, get/set_kwd (n); point_in_rect (rect, x, y)
    misc_setup(r, c, false);
    int32_t* rc = (int32_t*)c.buffer(16, "the rect");
    for (int k = 0; k < 4; k++) rc[k] = r.range(-5, 20);
    c.args = {r.chance(50) ? (uint32_t)rc : (uint32_t)r.range(-2, 6), (uint32_t)r.range(-6, 25), (uint32_t)r.range(-6, 25), r.next(), c.stack};
}
static void make_point_in_rect(Rng& r, FuzzCase& c) {    // (rect, x, y): often on an edge
    make_misc_small(r, c);
    int32_t* rc = (int32_t*)c.buffer(16, "the rect");
    for (int k = 0; k < 4; k++) rc[k] = r.range(-5, 20);
    c.args.eax = (uint32_t)rc;
    if (r.chance(60)) c.args.edx = (uint32_t)(rc[r.chance(50) ? 0 : 2] + r.range(-1, 1));
    if (r.chance(60)) c.args.ebx = (uint32_t)(rc[r.chance(50) ? 1 : 3] + r.range(-1, 1));
}
static void make_list_files(Rng& r, FuzzCase& c) {        // list_files (pattern, &count)
    misc_setup(r, c, false);
    static const char* const pats[] = {"*.*", "*.txt", "*.TXT", "*.snd", "a*", "*.dat", "nothing*", "*"};
    c.args = {(uint32_t)db_text(c, pats[r.range(0, 7)]), (uint32_t)c.buffer(4, "the count"), r.next(), r.next(), c.stack};
}
static void make_free_list(Rng& r, FuzzCase& c) {         // free_list (list, n): a list_files list
    misc_setup(r, c, false);
    uint32_t* n = (uint32_t*)c.buffer(4, "the count");
    const uint32_t l = r.chance(90) ? fuzz_original_at(0x41404b, (uint32_t)db_text(c, "*.*"), (uint32_t)n, 0, 0, "misc_list_files") : 0;
    c.args = {l, l ? *n : (uint32_t)r.range(0, 3), r.next(), r.next(), c.stack};
}
static void make_register_deinit(Rng& r, FuzzCase& c) {   // (fn)
    misc_setup(r, c, false);
    c.args = {r.chance(70) ? 0x413d01u : r.next(), r.next(), r.next(), r.next(), c.stack};
}

// ---- 2.3c: level data (scheme.c, extra.c, campaign.c) ----------------------------------------------------------
// extra.c's table (100 records of 0x98 at 0x45e0a8, made by the original extra_init), the arena's size, the
// network mode (never a client: a client waits for the host for ever), the current field; sometimes a level's
// extras already loaded by the original from the install's EXTRA<n>.RES (slot 4)
static const int k_extra_fields[] = {2, 3, 4, 9, 10};
static uint32_t extra_serve(Rng& r, FuzzCase& c, int field, int change_pct) {
    char name[16];
    sprintf(name, "extra%d.res", field);
    const uint32_t p = fuzz_original_at(0x411d17, (uint32_t)db_text(c, name), 0, 0, 0, "misc_data_path");
    char rel[32];
    sprintf(rel, "DATA%cRES%cEXTRA%d.RES", 92, 92, field);
    text_serve(r, c, 4, (const char*)p, rel, change_pct);
    return p;
}
static void extra_setup(Rng& r, FuzzCase& c, bool loaded) {
    game_setup(r, c, 128);
    G(int32_t, 0x4648ac) = r.chance(85) ? 15 : r.range(1, 20);    // the arena's width and height
    G(int32_t, 0x4648b4) = r.chance(85) ? 11 : r.range(1, 20);
    G(int32_t, 0x460058) = r.chance(80) ? 0 : 2;            // net1_get_mode: alone, or the host
    G(int32_t, 0x46499c) = k_extra_fields[r.range(0, 4)];   // the current field
    G(uint32_t, 0x45e0a8) = 0;
    G(int32_t, 0x45e0ac) = r.range(0, 1);
    G(int32_t, 0x45e0b0) = 0;
    fuzz_original_at(0x404d16, 0, 0, 0, 0, "extra_init");
    if (loaded && r.chance(80)) {
        extra_serve(r, c, G(int32_t, 0x46499c), 0);
        fuzz_original_at(0x404e99, 0, 0, 0, 0, "extra_load_res");
    }
    if (r.chance(15)) G(int32_t, 0x45e0b0) = r.range(95, 100);    // (nearly full)
    uint8_t* t = (uint8_t*)G(uint32_t, 0x45e0a8);
    if (t && r.chance(25))                                  // (records awaited from the host: active -1)
        for (int k = 0; k < 100; k++) if (r.chance(10)) *(int32_t*)(t + 0x98 * k) = -1;
}
static uint8_t* extra_rec(Rng& r) {                       // a record of the table (a used one, mostly)
    uint8_t* t = (uint8_t*)G(uint32_t, 0x45e0a8);
    const int32_t n = G(int32_t, 0x45e0b0);
    return t + 0x98 * (n > 0 && r.chance(85) ? r.range(0, n - 1) : r.range(0, 99));
}
static void make_extra(Rng& r, FuzzCase& c) {             // shutdown, clear_all, alloc, clear_loaded, remove_warps; at_cell (x, y)
    extra_setup(r, c, true);
    int32_t x = r.range(-1, 16), y = r.range(-1, 12);
    if (r.chance(60) && G(int32_t, 0x45e0b0) > 0) { const uint8_t* e = extra_rec(r); x = *(const int32_t*)(e + 0x1c); y = *(const int32_t*)(e + 0x20); }
    c.args = {(uint32_t)x, (uint32_t)y, r.next(), r.next(), c.stack};
}
static void make_extra_parse_dir(Rng& r, FuzzCase& c) {   // (s)
    extra_setup(r, c, false);
    static const char* const s[] = {"N", "e", "South", "w", "x", "", " n", "E,1"};
    c.args = {(uint32_t)db_text(c, s[r.range(0, 7)]), r.next(), r.next(), r.next(), c.stack};
}
static void make_extra_warp(Rng& r, FuzzCase& c) {        // warp_target (rec, &x, &y)
    extra_setup(r, c, true);
    uint8_t* e = extra_rec(r);
    if (r.chance(30)) *(uint16_t*)(e + 0x2e) = *(uint16_t*)(extra_rec(r) + 0x2c);   // (linked to another's id)
    if (r.chance(20)) { *(int32_t*)(e + 4) = 1; *(uint16_t*)(e + 0x2e) = *(uint16_t*)(e + 0x2c); }   // (a warp linked to itself)
    c.args = {(uint32_t)e, r.chance(80) ? (uint32_t)c.buffer(4, "x") : 0, r.chance(80) ? (uint32_t)c.buffer(4, "y") : 0, r.next(), c.stack};
}
static void make_extra_set(Rng& r, FuzzCase& c) {         // (idx, x, y, active; type, +0x2c, +0x2e, +0x34)
    extra_setup(r, c, r.chance(50));
    c.stack[0] = (uint32_t)r.range(0, 3);
    c.stack[1] = r.next() & 0xffff;
    c.stack[2] = r.next() & 0xffff;
    c.stack[3] = r.next();
    static const int32_t edges[] = {-1, 0, 99, 100, 101};
    c.args = {(uint32_t)(r.chance(80) ? r.range(0, 99) : edges[r.range(0, 4)]), (uint32_t)r.range(-2, 16), (uint32_t)r.range(-2, 12), (uint32_t)r.range(-1, 1), c.stack};
}
static std::string extra_made(Rng& r) {                   // an EXTRA<n>.RES of every kind of line, and wrong ones now and then
    std::string s = "; made\r\n";
    static const char* const dirs[] = {"N", "e", "S", "w", "x"};
    for (int k = r.range(0, 30); k > 0; k--) {
        const int kind = r.range(0, 8) + (k == 1 && r.chance(25));   // (a fatal line: only last, in a quarter)
        auto num = [&]() { return std::to_string(r.chance(80) ? r.range(-16, 16) : r.range(-100, 100)); };
        if (kind < 3) s += std::string("-A,") + dirs[r.chance(99) ? r.range(0, 3) : 4] + "," + num() + "," + num();
        else if (kind < 5) s += std::string("-C,") + dirs[r.chance(99) ? r.range(0, 3) : 4] + "," + num() + "," + num();
        else if (kind < 7) s += "-W," + std::to_string(r.range(0, 3)) + "," + std::to_string(r.range(0, 5)) + "," + num() + "," + num() + "," + std::to_string(r.range(0, 5));
        else if (kind < 9) s += r.chance(50) ? std::string("-T,H,H") : "-T," + num() + "," + num();
        else s += r.chance(50) ? std::string("-Z,1,2") : std::string("-A,N,1");      // (fatal)
        s += r.chance(30) ? "\n" : "\r\n";
    }
    return s;
}
static void make_extra_load(Rng& r, FuzzCase& c) {        // load_res; setup_level: a real file changed, or made, or none
    extra_setup(r, c, false);
    if (r.chance(45)) extra_serve(r, c, G(int32_t, 0x46499c), 30);
    else if (r.chance(90)) {
        char name[16];
        sprintf(name, "extra%d.res", G(int32_t, 0x46499c));
        const uint32_t p = fuzz_original_at(0x411d17, (uint32_t)db_text(c, name), 0, 0, 0, "misc_data_path");
        std::string s = extra_made(r);
        uint8_t* d = c.buffer(s.size() + 1, "EXTRA.RES", false);
        memcpy(d, s.data(), s.size());
        fuzz_fs_put_ro(4, (const char*)p, d, (uint32_t)s.size());
        c.describe += " made extras (" + std::to_string(s.size()) + " bytes)";
    }
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
// campaign.c: a .CAM (the install's, changed, or made) in slot 3, its table (0x45e010, count 0x45e014)
static std::string campaign_made(Rng& r) {
    std::string s = ";c\r\n";
    for (int k = r.range(0, 12); k > 0; k--) {
        s += r.chance(90) ? "-C," : r.chance(50) ? "-c," : "-X,";
        s += std::string((size_t)r.range(0, 60), 'n');
        for (int f = r.chance(90) ? 8 : r.range(5, 11); f > 0; f--) s += "," + (r.chance(15) ? std::string((size_t)r.range(0, 40), 's') : std::to_string(r.range(-5, 600)));
        s += "\r\n";
    }
    return s;
}
static void campaign_setup(Rng& r, FuzzCase& c, bool loaded) {
    game_setup(r, c, 64);
    G(uint32_t, 0x45e010) = 0;
    G(int32_t, 0x45e014) = r.range(0, 5);
    G(int32_t, 0x45e018) = r.range(0, 1);
    static const char* const cams[] = {"DATA\\RES\\SIMPLE.CAM", "DATA\\RES\\GHOSTS.CAM", "DATA\\RES\\CROUTON.CAM"};
    if (r.chance(70)) text_serve(r, c, 3, "c.cam", cams[r.range(0, 2)], loaded ? 0 : 50);
    else {
        std::string s = campaign_made(r);
        uint8_t* d = c.buffer(s.size() + 1, "c.cam", false);
        memcpy(d, s.data(), s.size());
        fuzz_fs_put_ro(3, "c.cam", d, (uint32_t)s.size());
        c.describe += " made campaign (" + std::to_string(s.size()) + " bytes)";
    }
    if (loaded && r.chance(85)) fuzz_original_at(0x401085, (uint32_t)db_text(c, "c.cam"), 0, 0, 0, "campaign_load");
}
static void make_campaign(Rng& r, FuzzCase& c) {          // free_list, shutdown, init
    campaign_setup(r, c, true);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_campaign_load(Rng& r, FuzzCase& c) {     // load (name)
    campaign_setup(r, c, r.chance(30));
    c.args = {(uint32_t)db_text(c, r.chance(95) ? "c.cam" : "none.cam"), r.next(), r.next(), r.next(), c.stack};
}

// misc_message_box (text, caption, colours) stubbed on both sides: each box logged (its arguments, the first
// characters of its text), so a box shown or not -- what a player would see -- is compared
// (the texts, not their addresses: one is formatted into the caller's stack, whose address differs)
static uint32_t g_boxes[1 + 8 * 34];
static void __cdecl box_note(uint32_t text, uint32_t caption, uint32_t c1, uint32_t c2) {
    if (g_boxes[0] >= 8) return;
    uint32_t* e = g_boxes + 1 + 34 * g_boxes[0]++;
    e[0] = c1 & 0xff;
    e[1] = c2 & 0xff;
    if (text) strncpy((char*)(e + 2), (const char*)text, 63);
    if (caption) strncpy((char*)(e + 18), (const char*)caption, 63);
}
static __declspec(naked) void box_stub() {
    __asm push ecx
    __asm push edx
    __asm push ebx
    __asm push ecx
    __asm push ebx
    __asm push edx
    __asm push eax
    __asm call box_note
    __asm add esp, 16
    __asm pop ebx
    __asm pop edx
    __asm pop ecx
    __asm xor eax, eax
    __asm ret
}
static void boxes_log(FuzzCase& c) {
    memset(g_boxes, 0, sizeof g_boxes);
    c.regions.push_back({g_boxes, sizeof g_boxes});
    c.region_names.push_back("the message boxes");
    fuzz_patch_jmp(0x414340, (const void*)box_stub);        // misc_message_box
}
// scheme.c: the grid (rows at 0x45e040, width 0x4648ac, height 0x4648b4), the starts and the power-up settings,
// made by the original scheme_init/set_default; .SCH files from the install's DATA\SCHEMES (changed, or made)
static std::string scheme_pick(Rng& r) {
    const std::vector<std::string>& v = fuzz_real_list("DATA\\SCHEMES\\*.SCH");
    return v.empty() ? std::string("BASIC.SCH") : v[r.range(0, (int)v.size() - 1)];
}
static std::string scheme_made(Rng& r) {                  // a .SCH of every kind of line, some wrong
    std::string s = ";made\r\n";
    if (r.chance(90)) s += r.chance(90) ? "-V,2\r\n" : "-V,3\r\n";
    if (r.chance(80)) s += "-N," + std::string((size_t)r.range(0, 40), 'N') + "\r\n";
    if (r.chance(80)) s += "-B," + std::to_string(r.range(-5, 110)) + "\r\n";
    for (int y = 0; y < 11; y++) {
        if (r.chance(10)) continue;
        std::string row;
        const int w = r.chance(90) ? 15 : r.range(13, 17);
        for (int x = 0; x < w; x++) row += ":#. "[r.range(0, 3)];
        s += "-R," + std::to_string(r.chance(95) ? y : r.range(-2, 14)) + "," + row + "\r\n";
    }
    for (int k = r.range(0, 12); k > 0; k--) {
        s += "-S," + std::to_string(r.range(-1, 10)) + "," + std::to_string(r.range(-16, 16)) + "," + std::to_string(r.range(-12, 12));
        if (r.chance(60)) s += "," + std::to_string(r.range(-2, 2));
        s += "\r\n";
    }
    for (int k = r.range(0, 15); k > 0; k--) {
        s += "-P," + std::to_string(r.range(-1, 13));
        for (int f = r.chance(90) ? 4 : r.range(2, 6); f > 0; f--) s += "," + std::to_string(r.range(-3, 12));
        s += r.chance(50) ? ",comment\r\n" : "\r\n";
    }
    if (r.chance(5)) s += "-Q,1\r\n";                       // (an unknown letter: a box)
    return s;
}
// a .SCH served at misc_data_path(name) in slot 3: the install's (changed sometimes) or made
static void scheme_serve(Rng& r, FuzzCase& c, const std::string& name, int change_pct) {
    const uint32_t p = fuzz_original_at(0x411d17, (uint32_t)db_text(c, name), 0, 0, 0, "misc_data_path");
    if (r.chance(75)) {
        const std::string rel = std::string("DATA") + (char)92 + "SCHEMES" + (char)92 + scheme_pick(r);
        text_serve(r, c, 3, (const char*)p, rel.c_str(), change_pct);
    } else {
        std::string s = scheme_made(r);
        if (r.chance(change_pct)) text_mutate(r, s, r.range(1, 3));
        uint8_t* d = c.buffer(s.size() + 1, "a .SCH", false);
        memcpy(d, s.data(), s.size());
        fuzz_fs_put_ro(3, (const char*)p, d, (uint32_t)s.size());
        c.describe += " made scheme (" + std::to_string(s.size()) + " bytes)";
    }
}
static void scheme_setup(Rng& r, FuzzCase& c) {
    game_setup(r, c, 128);
    values_load(r, c);
    messages_load(r, c);
    G(int32_t, 0x4648ac) = r.chance(90) ? 15 : r.range(1, 17);  // the grid's width and height
    G(int32_t, 0x4648b4) = r.chance(90) ? 11 : r.range(1, 13);
    G(uint32_t, 0x45e040) = 0;
    G(uint32_t, 0x46481c) = 0;
    fuzz_original_at(0x403b73, 0, 0, 0, 0, "scheme_init");
    fuzz_original_at(0x4049c0, 0, 0, 0, 0, "scheme_set_default");
    strcpy((char*)0x4648c4, "BASIC.SCH");                   // options' scheme name
    // the power-up settings past the 13 the files set (set_default clears 15)
    for (uint32_t a : {0x4647a4u, 0x464764u, 0x4646c4u, 0x4647e0u})
        for (int k = 13; k < 15; k++) G(int32_t, a + 4 * k) = r.chance(50) ? 0 : r.range(-3, 9);
    boxes_log(c);
}
static void make_scheme(Rng& r, FuzzCase& c) {            // shutdown, init, set_default, set_all_clear, fix_filename, load_current
    scheme_setup(r, c);
    static const char* const n[] = {"BASIC.SCH", "basic", "x.y.z", "NOEXT", "LONG_SCHEME_NAME_THAT_IS_LONG.SCH"};
    strcpy((char*)0x4648c4, n[r.range(0, 4)]);
    scheme_serve(r, c, "BASIC.sch", 40);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_scheme_cell(Rng& r, FuzzCase& c) {       // get_cell (x, y); set_cell (x, y, type)
    scheme_setup(r, c);
    c.args = {(uint32_t)r.range(-2, G(int32_t, 0x4648ac) + 1), (uint32_t)r.range(-2, G(int32_t, 0x4648b4) + 1),
              r.chance(80) ? (uint32_t)r.range(0, 3) : r.next(), r.next(), c.stack};
}
static void make_scheme_load(Rng& r, FuzzCase& c) {       // load / read_title (name)
    scheme_setup(r, c);
    std::string name = scheme_pick(r);
    if (r.chance(20)) for (char& ch : name) ch = (char)tolower((uint8_t)ch);
    const std::string as = r.chance(50) ? name : name.substr(0, name.find('.')) + ".sch";   // (load swaps the extension)
    if (r.chance(95)) scheme_serve(r, c, as, 50);
    c.args = {(uint32_t)db_text(c, name), r.next(), r.next(), r.next(), c.stack};
}
static void make_scheme_save(Rng& r, FuzzCase& c) {       // save (name): after a load, or the defaults
    scheme_setup(r, c);
    if (r.chance(60)) {                                     // (a whole real scheme: a box in a setup ends the run)
        const uint32_t p = fuzz_original_at(0x411d17, (uint32_t)db_text(c, "BASIC.sch"), 0, 0, 0, "misc_data_path");
        text_serve(r, c, 3, (const char*)p, (std::string("DATA") + (char)92 + "SCHEMES" + (char)92 + scheme_pick(r)).c_str(), 0);
        fuzz_original_at(0x403eee, (uint32_t)db_text(c, "BASIC.SCH"), 0, 0, 0, "scheme_load");
    }
    c.args = {(uint32_t)db_text(c, r.chance(90) ? "out.sch" : "OUT"), r.next(), r.next(), r.next(), c.stack};
}

// ---- 2.4a: the sound library (sound.c) on a made-up DirectSound ------------------------------------------------
// The library initialised by the original soundInit against the fake (fuzz_dsound.cpp), some sounds made by the
// original sound_allocate and loaded by the original sound_load from the install's .RSS files (raw PCM, served
// read-only), some playing; then DirectSound may fail now and then (a schedule both sides share).
static uint32_t g_snd[6];                                  // the sounds the setup made
static int g_snd_n;
static std::string rss_pick(Rng& r) {                      // a small .RSS (the fake's buffers hold 512 KB in all)
    const std::vector<std::string>& v = fuzz_real_list("DATA\\SOUND\\*.RSS");
    if (v.empty()) return "";
    for (int k = 0; k < 20; k++) {
        const std::string& n = v[r.range(0, (int)v.size() - 1)];
        const std::vector<uint8_t>* d = fuzz_real_file(("DATA\\SOUND\\" + n).c_str());
        if (d && d->size() < 40000) return n;
    }
    return v[0];
}
// a .RSS (the install's, cut sometimes) in `slot` as `name`
static void rss_serve(Rng& r, FuzzCase& c, int slot, const char* name) {
    const std::string f = rss_pick(r);
    const std::vector<uint8_t>* d = f.empty() ? nullptr : fuzz_real_file(("DATA\\SOUND\\" + f).c_str());
    uint32_t n = d ? (uint32_t)d->size() : (uint32_t)r.range(0, 3000);
    if (d && r.chance(15)) n = (uint32_t)r.range(0, (int)n);
    uint8_t* b = c.buffer(n + 16, "a .RSS's bytes", false);
    for (uint32_t k = 0; k < n; k++) b[k] = d ? (*d)[k] : (uint8_t)r.next();
    fuzz_fs_put_ro(slot, name, b, n);
    c.describe += " " + (d ? f : std::string("noise")) + " (" + std::to_string(n) + " bytes)";
}
static void sound_setup(Rng& r, FuzzCase& c, bool init = true, int sounds = -1, uint32_t slots = 256) {
    game_setup(r, c, slots);
    fuzz_ds_reset(c, 0, r.next());
    for (uint32_t a = 0x461798; a <= 0x4617c0; a += 4) G(uint32_t, a) = 0;   // the library's globals: not set up
    G(uint32_t, 0x45bd70) = 0;                              // no fades, none free, no fade timer
    G(uint32_t, 0x45bd74) = 0;
    G(int32_t, 0x45bd78) = -1;
    G(uint32_t, 0x45bd80) = 0x418777;                       // the memory procs: the defaults
    G(uint32_t, 0x45bd84) = 0x41879f;
    G(uint32_t, 0x45bd88) = 0x4187cb;
    G(uint32_t, 0x45bdac) = 0x4189a0;                       // the name mangler: the default
    G(uint32_t, 0x45c4d0) = 0x1234;                         // the game's window
    g_snd_n = 0;
    if (!init) return;
    const uint32_t rate[] = {r.chance(70) ? 22050u : r.chance(50) ? 11025u : 44100u};
    fuzz_original_stack(0x418ff7, 1, rate, r.next(), (uint32_t)r.range(2, 8), r.next(), r.chance(80) ? 0x1000u : (uint32_t)r.range(1, 8) * 0x400,
                        "soundInit");
    for (int k = sounds < 0 ? r.range(0, 3) : sounds; k > 0 && g_snd_n < 3; k--) {   // (slots 3-5)
        static const uint32_t types[] = {1, 2, 5, 6, 0x11, 0x12, 0x22, 0x32};
        const uint32_t type = types[r.range(0, 7)], flags = (uint32_t)(r.chance(50) ? 2 : 0) | (r.chance(50) ? 8 : 0) | (r.chance(30) ? 4 : 0);
        const uint32_t s = fuzz_original_at(0x4195bc, type, flags, 0, 0, "sound_allocate");
        g_snd[g_snd_n++] = s;
        if (g_snd_n <= 2 && r.chance(80)) {        // (files in slots 3-4; 5 is a target's)
            char name[16];
            sprintf(name, "s%d.rss", g_snd_n);
            rss_serve(r, c, 2 + g_snd_n, name);
            fuzz_original_at(0x41986d, s, (uint32_t)db_text(c, name), 0, 0, "sound_load");
            if (r.chance(50)) fuzz_original_at(0x419d88, s, 0, 0, 0, "sound_play");
        }
    }
    fuzz_ds_set_fail_rate(r.chance(70) ? 0 : (uint32_t)r.range(5, 60));
}
static uint32_t snd_pick(Rng& r) { return g_snd_n && r.chance(90) ? g_snd[r.range(0, g_snd_n - 1)] : 0; }
static uint32_t snd_loaded(Rng& r, FuzzCase& c, bool streamed) {
    for (int k = 0; k < g_snd_n; k++) {
        const uint32_t s = g_snd[r.range(0, g_snd_n - 1)];
        if (G(uint32_t, s + 0x24) && (!streamed || (G(uint32_t, s + 0x44) & 2)) && r.chance(80)) return s;
    }
    const uint32_t s = fuzz_original_at(0x4195bc, streamed ? 2u : (uint32_t)(r.chance(50) ? 1 : 2), (uint32_t)(r.chance(50) ? 8 : 0), 0, 0, "sound_allocate");
    rss_serve(r, c, 5, "own.rss");
    fuzz_original_at(0x41986d, s, (uint32_t)db_text(c, "own.rss"), 0, 0, "sound_load");
    if (r.chance(70)) fuzz_original_at(0x419d88, s, 0, 0, 0, "sound_play");
    return s;
}

// a sound's callback (watcall: eax = its data, edx = the event): each call logged (the data, the event)
static uint32_t g_snd_cb[1 + 16 * 2];
static void __cdecl snd_cb_note(uint32_t data, uint32_t ev) {
    if (g_snd_cb[0] >= 16) return;
    uint32_t* e = g_snd_cb + 1 + 2 * g_snd_cb[0]++;
    e[0] = data; e[1] = ev;
}
static __declspec(naked) void snd_cb_stub() {
    __asm push ecx
    __asm push edx
    __asm push ebx
    __asm push edx
    __asm push eax
    __asm call snd_cb_note
    __asm add esp, 8
    __asm pop ebx
    __asm pop edx
    __asm pop ecx
    __asm ret
}
// the setup, then (on the sounds made) callbacks, loops, some fades and pauses, all by the originals
static void sound_world(Rng& r, FuzzCase& c, bool init = true) {
    sound_setup(r, c, init);
    memset(g_snd_cb, 0, sizeof g_snd_cb);
    c.regions.push_back({g_snd_cb, sizeof g_snd_cb});
    c.region_names.push_back("the sound callbacks");
    const uint32_t rate = G(uint32_t, 0x45c4d0);           // (keep the DirectSound failures for the target)
    (void)rate;
    for (int k = 0; k < g_snd_n; k++) {
        const uint32_t s = g_snd[k];
        if (r.chance(50)) fuzz_original_at(0x41a84d, s, (uint32_t)snd_cb_stub, 0x100 + k, 0, "sound_set_callback");
        if (r.chance(20)) fuzz_original_at(0x41a3c9, s, (uint32_t)r.range(0, 3), 0, 0, "sound_set_looping");
        if (G(uint32_t, s + 0x24) && r.chance(50)) fuzz_original_at(0x41a50d, s, (uint32_t)r.range(0, 0x4000), 0, 0, "sound_set_volume");   // (so a fade can go up)
        if (G(uint32_t, s + 0x24) && r.chance(30)) fuzz_original_at(0x41b7dd, s, (uint32_t)(r.chance(40) ? (r.chance(50) ? 25 : 50) : r.range(1, 40)), (uint32_t)(r.chance(50) ? 0 : r.range(1, 0x7fff)), 0, "sound_fade");
        if (G(uint32_t, s + 0x24) && r.chance(15)) fuzz_original_at(0x41a9ce, s, 0, 0, 0, "sound_pause");
        if (r.chance(10)) fuzz_ds_set_status(G(uint32_t, s + 0x24), 0);    // (the buffer ran out)
        if (r.chance(8)) G(uint8_t, s + 0x40) = (uint8_t)(r.chance(50) ? 3 : r.chance(50) ? 0xa : 0);  // (odd statuses: done+playing...)
    }
}
static void make_snd(Rng& r, FuzzCase& c) {               // most: (sound, a number, a number, a number)
    sound_world(r, c, r.chance(90));
    static const uint32_t nums[] = {0, 1, 2, 3, 4, 8, 0x10, 0x20, 0x7fff, 0x8000, 0xffff, 0xffffffff, 100, 1000};
    auto num = [&]() { return r.chance(70) ? nums[r.range(0, 13)] : r.next() % 0x20000; };
    c.args = {r.chance(4) ? 0 : r.chance(3) ? num() : G(int32_t, 0x4617b8) ? snd_loaded(r, c, r.chance(30)) : snd_pick(r), num(), num(), num(), c.stack};
    for (int k = 0; k < 4; k++) c.stack[k] = r.chance(50) ? 0 : 0x418957;  // (file-I/O procs: none, or close)
}
static void make_snd_master(Rng& r, FuzzCase& c) {        // set_master_volume (v)
    make_snd(r, c);
    static const int32_t v[] = {0, 1, 0x7ffe, 0x7fff, 0x8000, -1, 0x4000};
    c.args.eax = (uint32_t)(r.chance(60) ? v[r.range(0, 6)] : r.range(0, 0x7fff));
}
static void make_snd_alloc(Rng& r, FuzzCase& c) {         // allocate (type, flags)
    sound_world(r, c);
    static const uint32_t types[] = {1, 2, 4, 5, 6, 0x10, 0x11, 0x12, 0x20, 0x22, 0x32, 0};
    c.args = {types[r.range(0, 11)], (uint32_t)r.range(0, 0x7f), r.next(), r.next(), c.stack};
}
static void make_snd_link(Rng& r, FuzzCase& c) {          // link (a record not on the list)
    sound_world(r, c);
    uint8_t* s = (uint8_t*)fuzz_original_at(0x4184d0, 0x94, (uint32_t)db_text(c, "fuzz"), 1, 0, "mem_malloc");
    if (s) memset(s, 0, 0x94);
    c.args = {(uint32_t)s, r.next(), r.next(), r.next(), c.stack};
}
static void make_snd_init(Rng& r, FuzzCase& c) {          // soundInit (_, num_buffers, _, data_size; rate)
    sound_world(r, c, false);
    fuzz_ds_set_fail_rate(r.chance(60) ? 0 : (uint32_t)r.range(5, 80));
    c.stack[0] = r.chance(70) ? 22050 : r.chance(50) ? 11025 : 44100;
    c.args = {r.next(), (uint32_t)r.range(0, 8), r.next(), r.chance(80) ? 0x1000u : (uint32_t)r.range(0, 8) * 0x400, c.stack};
}
static void make_snd_load(Rng& r, FuzzCase& c) {          // load (a new sound, a file)
    sound_world(r, c);
    const uint32_t s = fuzz_original_at(0x4195bc, (uint32_t)(r.chance(50) ? 1 : 2) | (r.chance(30) ? 0x10 : 0) | (r.chance(20) ? 4 : 0),
                                        (uint32_t)(r.chance(50) ? 8 : 0), 0, 0, "sound_allocate");
    rss_serve(r, c, 5, "load.rss");                         // (slot 5: the setup's third sound is never loaded then)
    c.args = {s, (uint32_t)db_text(c, r.chance(95) ? "load.rss" : "none.rss"), r.next(), r.next(), c.stack};
}
static void make_snd_data(Rng& r, FuzzCase& c) {          // set_data / buffer_fill (sound, bytes, size)
    sound_world(r, c);
    const uint32_t n = (uint32_t)r.range(0, 6000);
    uint8_t* d = c.buffer(n + 4, "the bytes", false);
    for (uint32_t k = 0; k < n; k++) d[k] = (uint8_t)r.next();
    uint32_t s = snd_pick(r);
    if (!s || r.chance(30)) s = fuzz_original_at(0x4195bc, (uint32_t)(r.chance(50) ? 1 : 2), 8, 0, 0, "sound_allocate");
    c.args = {s, (uint32_t)d, n, r.next(), c.stack};
}
static void make_snd_fill(Rng& r, FuzzCase& c) {         // buffer_fill (sound with a buffer, bytes, size: within it)
    make_snd_data(r, c);
    const uint32_t s = snd_loaded(r, c, false);
    c.args.eax = s;
    const uint32_t cap = G(uint32_t, s + 0x30);
    if (cap && c.args.ebx > cap) c.args.ebx = (uint32_t)r.range(0, (int)cap);
}
static void make_snd_file(Rng& r, FuzzCase& c) {          // the default file procs: open (name, mode); the rest on an fd
    sound_world(r, c, false);
    rss_serve(r, c, 3, "f.rss");
    const uint32_t fd = fuzz_original_at(0x4188f6, (uint32_t)db_text(c, "f.rss"), 0x200, 0, 0, "sound_default_open");
    uint8_t* buf = c.buffer(4096, "the read buffer");
    static const uint32_t modes[] = {0x200, 0x201, 0x202, 0x302, 0};
    c.args = {r.chance(95) ? fd : (uint32_t)r.range(0, 22), r.chance(50) ? (uint32_t)buf : (uint32_t)r.range(0, 5000),
              (uint32_t)(r.chance(50) ? r.range(0, 4096) : r.range(0, 2)), r.next(), c.stack};
    if (r.chance(40)) c.args = {(uint32_t)db_text(c, r.chance(80) ? "f.rss" : "none.rss"), modes[r.range(0, 4)], 0, 0, c.stack};
}
static void make_snd_open(Rng& r, FuzzCase& c) {         // open (name, mode)
    make_snd_file(r, c);
    static const uint32_t modes[] = {0x200, 0x201, 0x202, 0x302, 0};
    c.args = {(uint32_t)db_text(c, r.chance(80) ? "f.rss" : "none.rss"), modes[r.range(0, 4)], 0, 0, c.stack};
}
static void make_snd_mem(Rng& r, FuzzCase& c) {           // default malloc (n); realloc (p, n); free (p)
    sound_world(r, c, false);
    const uint32_t p = fuzz_original("malloc", (uint32_t)r.range(1, 500));
    const uint32_t n = (uint32_t)(r.chance(90) ? r.range(0, 3000) : r.range(0, 0x100000));
    c.args = {r.chance(50) ? p : n, n, r.next(), r.next(), c.stack};
    if (r.chance(50)) c.args.eax = p;
}
static void make_snd_timer(Rng& r, FuzzCase& c) {         // timer_callback (id, msg, user, dw1, dw2: stdcall); start (delay, user, &id); stop (&id)
    sound_world(r, c);
    uint32_t* id = (uint32_t*)c.buffer(4, "the timer id");
    *id = r.chance(50) ? 0xffffffff : (uint32_t)r.range(0, 3);
    c.stack[0] = 1; c.stack[1] = 0; c.stack[2] = r.chance(70) ? 0x41b4ca : 0; c.stack[3] = 0; c.stack[4] = 0;
    c.args = {r.chance(50) ? (uint32_t)id : (uint32_t)r.range(1, 100), r.chance(70) ? 0x41b4cau : 0, (uint32_t)id, r.next(), c.stack};
}
static void make_snd_tstop(Rng& r, FuzzCase& c) { make_snd_timer(r, c); c.args.eax = c.args.ebx; }   // stop (&id)
static void make_snd_fade(Rng& r, FuzzCase& c) {          // internal_fade (sound, ms, target, pause); fade/_and_pause; remove_fade(_entry)
    sound_world(r, c);
    const uint32_t s = snd_pick(r);
    c.args = {s, (uint32_t)(r.chance(95) ? r.range(1, 3000) : r.range(-3, 0)), (uint32_t)(r.chance(40) ? 0 : r.range(0, 0x7fff)),
              (uint32_t)r.range(0, 1), c.stack};
    if (r.chance(30) && G(uint32_t, 0x45bd70)) c.args.eax = G(uint32_t, 0x45bd70);   // (remove_fade_entry: a fade record)
}
static void make_snd_x87(Rng& r, FuzzCase& c) {           // volume_to_directsound (v); get_volume (sound): their x87 sums
    x87_setup(r, c, 0);
    X87Io x = c.x87;
    sound_world(r, c);
    c.x87 = x;
    c.x87.eax = r.chance(50) ? snd_pick(r) : (uint32_t)(r.chance(70) ? r.range(0, 0x7fff) : r.range(0x7fff, 0x9000));
}
static void make_snd_getvol(Rng& r, FuzzCase& c) {        // get_volume (a sound): x87
    make_snd_x87(r, c);
    X87Io x = c.x87;
    c.x87.eax = r.chance(95) ? snd_loaded(r, c, false) : 0;
    x.eax = c.x87.eax;
    c.x87 = x;
}

// ---- 2.4b: tunes.c on the sound library (music, effects, the cache, preload) -----------------------------------
// The sound library initialised on the fake DirectSound, SOUNDLST.RES loaded by the original, every sound file
// the game asks for served from the install's DATA\SOUND (any name: its base name as an .RSS), the cache made
// as tunes_init makes it (its size and budget from VALUELST) with a few sounds already in it
static const uint8_t* tunes_file(const char* name, uint32_t* size) {
    const char* base = name;
    for (const char* p = name; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') base = p + 1;
    std::string b(base);
    const size_t dot = b.find('.');
    if (dot != std::string::npos) b.resize(dot);
    const std::vector<uint8_t>* d = fuzz_real_file((std::string("DATA") + (char)92 + "SOUND" + (char)92 + b + ".RSS").c_str());
    if (!d) return nullptr;
    *size = (uint32_t)d->size();
    return d->data();
}
static int32_t tunes_some_id(Rng& r) {                    // a sound number in the list (with a name, mostly)
    const int32_t n = G(int32_t, 0x463080);
    const uint32_t* files = (const uint32_t*)G(uint32_t, 0x463094);
    if (n <= 0 || !files) return r.range(-2, 10);
    for (int k = 0; k < 40; k++) {
        static const int series[] = {200, 400, 700, 1200, 1400, 2300, 2700, 3000, 1100, 1120};
        const int32_t i = r.chance(60) ? series[r.range(0, 9)] + r.range(0, 30) : r.range(0, n - 1);
        if (i < n && files[i] && r.chance(90)) return i;
    }
    return r.chance(50) ? r.range(-2, n + 2) : 0;
}
static uint32_t tunes_path(Rng& r, FuzzCase& c, uint32_t max_size = 0) {   // a sound file's path as the game makes it, or a missing one
    int32_t i = tunes_some_id(r);
    for (int k = 0; max_size && k < 30; k++) {              // (small enough: a setup's load must not run out of memory)
        const uint32_t* fl = (const uint32_t*)G(uint32_t, 0x463094);
        uint32_t size = 0;
        if (fl && i >= 0 && i < G(int32_t, 0x463080) && fl[i] && tunes_file((const char*)fl[i], &size) && size < max_size) break;
        i = tunes_some_id(r);
    }
    const uint32_t* files = (const uint32_t*)G(uint32_t, 0x463094);
    const int32_t n = G(int32_t, 0x463080);
    const char* name = files && i >= 0 && i < n && files[i] && r.chance(95) ? (const char*)files[i] : "nosound.snd";
    return fuzz_original_at(0x411d17, (uint32_t)db_text(c, name), 0, 0, 0, "misc_data_path");
}
static void tunes2_setup(Rng& r, FuzzCase& c, uint32_t slots = 512) {
    sound_setup(r, c, r.chance(90), 0, slots);
    values_load(r, c);
    for (uint32_t a = 0x463060; a <= 0x463098; a += 4) G(uint32_t, a) = 0;
    memset((void*)0x462250, 0, 100 * 0x20);               // the staging records and the cache's history
    memset((void*)0x462ed0, 0, 100 * 4);
    G(uint32_t, 0x460260) = 0;
    tunes_list_serve(r, c, 0);
    fuzz_original_at(0x42814b, 0, 0, 0, 0, "tunes_load_list");
    fuzz_fs_fallback(tunes_file);
    text_serve(r, c, 3, "cfg.ini", "CFG.INI", 20);          // (cfg_get_info: "soundonoff"; none is fatal)
    for (int s : {0, 1, 2, 4, 5}) fuzz_fs_drop(s);           // (the list and the values are read: five slots for sounds)
    int32_t n = (int32_t)fuzz_original_at(0x412135, 5, 0, 0, 0, "value_get");
    n = n < 10 ? 10 : n > 200 ? 200 : n;
    if (r.chance(20)) n = r.range(1, 4);                    // (a small cache: evictions)
    G(int32_t, 0x463070) = n;
    int32_t budget = (int32_t)fuzz_original_at(0x412135, 6, 0, 0, 0, "value_get");
    budget = budget < 500000 ? 500000 : budget > 20000000 ? 20000000 : budget;
    if (r.chance(20)) budget = r.range(1000, 60000);
    G(int32_t, 0x463068) = budget;
    G(uint32_t, 0x46306c) = fuzz_original_at(0x418511, 0x70, (uint32_t)n, 0x45a43c, 0x350, "mem_calloc");
    G(uint32_t, 0x463098) = G(uint32_t, 0x4617b8) ? (uint32_t)r.chance(90) : 0;   // sound on (when the library is up)
    G(int32_t, 0x464994) = r.range(0, 5000);               // the frame number, the level, the field
    G(int32_t, 0x464998) = r.chance(80) ? r.range(0, 10) : -1;
    G(int32_t, 0x46499c) = r.range(0, 10);
    G(int32_t, 0x460058) = r.chance(80) ? 0 : 2;           // net1_get_mode
    for (int k = r.range(0, 5); k > 0; k--) {               // sounds in the cache already
        const uint32_t p = tunes_path(r, c, 100000);
        if (r.chance(80)) fuzz_original_at(0x4276bc, p, 0, 0, 0, "tunes_cache_load");
    }
    if (r.chance(30) && G(uint32_t, 0x463098)) fuzz_original_at(0x42741e, (uint32_t)tunes_some_id(r), 0, 0, 0, "tunes_play_music");
    G(int32_t, 0x46307c) = r.chance(70) ? 0 : r.range(0, 12);    // effects playing
    // state a long game leaves: the hit history and where it's at, play counts, stamps that tie, a full budget,
    // staged music records
    if (r.chance(50)) {
        for (int k = 0; k < 100; k++) G(int32_t, 0x462ed0 + 4 * k) = r.range(0, 1);
        G(int32_t, 0x46308c) = r.chance(30) ? 99 : r.range(0, 99);
    }
    if (const uint32_t pc = G(uint32_t, 0x463088))
        if (r.chance(50)) for (int k = 0; k < G(int32_t, 0x463080); k++) ((int32_t*)pc)[k] = r.chance(60) ? 0 : r.range(0, 3);
    if (const uint32_t cache = G(uint32_t, 0x46306c))
        if (r.chance(40)) for (int k = 0; k < G(int32_t, 0x463070); k++) {
            int32_t* stamp = (int32_t*)(cache + 0x70 * k + 0x6c);
            if (*(const char*)(cache + 0x70 * k)) *stamp = r.range(0, 3);
            if (G(int32_t, 0x463074) < 4) G(int32_t, 0x463074) = 4;   // (the clock past them: else nothing can be evicted
        }                                                              // and a full cache loops for ever, as in the game)
    if (r.chance(20) && G(int32_t, 0x463078) > 0) G(int32_t, 0x463068) = G(int32_t, 0x463078) + r.range(-1, 0);   // (the budget: used up)
    if (r.chance(50)) {
        G(int32_t, 0x463060) = r.range(0, 1);
        const uint32_t* fl = (const uint32_t*)G(uint32_t, 0x463094);
        for (int k = r.range(0, 6); k > 0; k--) {
            uint8_t* rec = (uint8_t*)(0x462250 + 0x20 * r.range(0, 9));
            *(int32_t*)rec = 1;
            const int32_t i = tunes_some_id(r);
            const char* nm = fl && i >= 0 && i < G(int32_t, 0x463080) && fl[i] ? (const char*)fl[i] : "x";
            strncpy((char*)rec + 4, nm, 0x13);
            *(int32_t*)(rec + 0x18) = r.range(0, 4);
            *(int32_t*)(rec + 0x1c) = r.range(0, 300000);
        }
    }
    fuzz_ds_set_fail_rate(r.chance(80) ? 0 : (uint32_t)r.range(5, 40));
}
static void make_tunes2(Rng& r, FuzzCase& c) {            // the ones taking a sound number (or nothing)
    tunes2_setup(r, c);
    c.args = {(uint32_t)tunes_some_id(r), r.next(), r.next(), r.next(), c.stack};
}
static void make_tunes2_path(Rng& r, FuzzCase& c) {       // cache_load, play_file, start_music, start_stream (a path)
    tunes2_setup(r, c);
    c.args = {tunes_path(r, c), r.next(), r.next(), r.next(), c.stack};
}
static void make_tunes2_name(Rng& r, FuzzCase& c) {       // sound_stageup (a sound's file name)
    tunes2_setup(r, c);
    const int32_t i = tunes_some_id(r);
    const uint32_t* fl = (const uint32_t*)G(uint32_t, 0x463094);
    const bool ok = fl && i >= 0 && i < G(int32_t, 0x463080) && fl[i];
    c.args = {ok && r.chance(90) ? fl[i] : (uint32_t)db_text(c, r.chance(50) ? "nosound.snd" : "x"), r.next(), r.next(), r.next(), c.stack};
}
static void make_tunes2_small(Rng& r, FuzzCase& c) {      // stat_add (v); sfx_done_callback (data, event); evict (n)
    tunes2_setup(r, c);
    c.args = {(uint32_t)(r.chance(80) ? r.range(0, 3) : r.range(0, 100)), (uint32_t)(r.chance(70) ? 1 : r.range(0, 0x400)), r.next(), r.next(), c.stack};
}
static void make_tunes2_big(Rng& r, FuzzCase& c) {        // preload_all, preload_common, init, sound_init: a 16 MB arena
    tunes2_setup(r, c, 1024);
    tunes_list_serve(r, c, 0);                              // (tunes_init loads the list itself)
    c.args = {(uint32_t)r.range(0, 1), r.next(), r.next(), r.next(), c.stack};
}

// ---- 2.4c: the joysticks (winmm, made up: fuzz_joy.cpp) --------------------------------------------------------
// The state the game keeps (JoyState[10] at 0x46309c, 0x38 each; JOYCAPSA[10] at 0x4632cc, 0x194 each; the count
// 0x464294, the raw device count 0x464298) set as polling would leave it, or oddly: ranges empty or upside down,
// positions outside them, joysticks unplugged since
static void joy_setup(Rng& r, FuzzCase& c) {
    game_setup(r, c);
    fuzz_joy_reset(r, c);
    G(int32_t, 0x464294) = r.chance(80) ? r.range(0, 2) : r.range(0, 10);
    G(int32_t, 0x464298) = r.chance(90) ? G(int32_t, 0x464294) : r.range(0, 20);
    for (int i = 0; i < 10; i++) {
        int32_t* s = (int32_t*)(0x46309c + 0x38 * i);
        uint8_t* caps = (uint8_t*)(0x4632cc + 0x194 * i);
        memset(caps, 0, 0x194);
        const int32_t lo = r.chance(80) ? 0 : r.range(-100, 1000), hi = r.chance(80) ? 0xffff : r.range(-100, 70000);
        *(int32_t*)(caps + 0x24) = lo; *(int32_t*)(caps + 0x28) = hi;
        *(int32_t*)(caps + 0x2c) = r.chance(80) ? 0 : r.range(-100, 1000); *(int32_t*)(caps + 0x30) = r.chance(80) ? 0xffff : r.range(-100, 70000);
        strcpy((char*)caps + 4, r.chance(50) ? "Pad" : "");
        s[0] = r.chance(70) ? 1 : 0;                       // enabled, connected
        s[1] = r.chance(70) ? 1 : 0;
        s[2] = *(int32_t*)(caps + 0x24); s[3] = *(int32_t*)(caps + 0x28);
        s[4] = *(int32_t*)(caps + 0x2c); s[5] = *(int32_t*)(caps + 0x30);
        if (r.chance(15)) std::swap(s[2], s[3]);           // (an empty or upside-down range: not scaled)
        if (r.chance(10)) s[3] = s[2];
        for (int k = 6; k < 14; k++) s[k] = r.chance(70) ? r.range(0, 100) : r.range(-70000, 70000);
    }
}
static void make_joy(Rng& r, FuzzCase& c) {               // get / get_prev / get_raw (n, &x, &y, &b); is_connected, caps, get_name (n)
    joy_setup(r, c);
    auto out = [&](const char* n) { return r.chance(80) ? (uint32_t)c.buffer(4, n) : 0; };
    c.args = {(uint32_t)(r.chance(90) ? r.range(0, 9) : r.range(10, 12)), out("x"), out("y"), out("buttons"), c.stack};
    if (c.args.eax > 9) c.args.eax = (uint32_t)r.range(0, 9);   // (no range checks: an index past 9 reads other globals)
}
// menu_get_key for the test screen: no key twice, then Escape
static uint32_t g_joy_keys;
static uint32_t __cdecl joy_key_next() { return ++g_joy_keys >= 3 ? 0x1b : 0; }
static __declspec(naked) void joy_key_stub() {
    __asm push ecx
    __asm push edx
    __asm call joy_key_next
    __asm pop edx
    __asm pop ecx
    __asm ret
}
static void make_joy_test(Rng& r, FuzzCase& c) {           // test_screen: polls until Escape
    joy_setup(r, c);
    g_joy_keys = (uint32_t)r.range(0, 2);
    c.regions.push_back({&g_joy_keys, 4});
    c.region_names.push_back("the keys read");
    fuzz_patch_jmp(0x4102b7, (const void*)joy_key_stub);    // menu_get_key
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}

// ---- 2.4c: graf.c (the game's drawing) -------------------------------------------------------------------------
// GNW's windows (win_setup's), one of them graf's main window (its size the screen's), the game's globals, an
// .ANI file loaded by the original (its frames), then what graf_init makes: the draw target (the window's
// buffer or a buffer of its own), the background and the field bitmap (or none), the queue (some requests in
// it), the ten remap tables, the palettes, a clip rectangle inside the screen
static int32_t g_graf_w, g_graf_h;
static uint32_t graf_mem(uint32_t n) { return fuzz_original_at(0x4184d0, n, 0x459178, 1, 0, "mem_malloc"); }
static void graf_setup(Rng& r, FuzzCase& c, bool frames = true) {
    g_vm_slots_next = 512;
    g_io_plain = true;                                      // (the C library's files free: the .ANI load opens its own)
    win_setup(r, c);
    uint32_t font[10];                                      // (win_setup's fonts: game_globals' defaults would replace them)
    for (int k = 0; k < 8; k++) font[k] = G(uint32_t, 0x45c378 + 4 * k);
    font[8] = G(uint32_t, 0x49da90);
    font[9] = G(uint32_t, 0x49d814);
    const uint32_t gnw_up = G(uint32_t, 0x45c468);           // (game_globals says no window system: here there is one)
    game_globals(r);
    G(uint32_t, 0x45c468) = gnw_up;
    for (int k = 0; k < 8; k++) G(uint32_t, 0x45c378 + 4 * k) = font[k];
    G(uint32_t, 0x49da90) = font[8];
    G(uint32_t, 0x49d814) = font[9];
    // the main window: one with pixels, or (none) a made-up size
    const int n = G(int32_t, 0x4a3994);
    const uint32_t* w = n > 1 ? (const uint32_t*)G(uint32_t, 0x4a38c8 + 4 * r.range(1, n - 1)) : 0;
    if (!w && G(int32_t, 0x45c468)) {                       // (none: one made by the original, as graf_init does)
        const uint32_t st[2] = {0, 0};
        const int32_t id = (int32_t)fuzz_original_stack(0x43c734, 2, st, 0, 0, (uint32_t)r.range(40, 160), (uint32_t)r.range(30, 120), "gnw_window_create");
        if (id != -1) w = (const uint32_t*)fuzz_original_at(0x43dd7c, (uint32_t)id, 0, 0, 0, "gnw_window_get_window");
    }
    G(int32_t, 0x464ae4) = w ? (int32_t)w[0] : -1;
    g_graf_w = w ? (int32_t)w[6] : r.range(16, 120);
    g_graf_h = w ? (int32_t)w[7] : r.range(16, 90);
    G(int32_t, 0x464a70) = g_graf_w;
    G(int32_t, 0x464a6c) = g_graf_h;
    G(int32_t, 0x460bc8) = g_graf_w;                       // pitch, height
    G(int32_t, 0x460ba8) = g_graf_h;
    const uint32_t wh = (uint32_t)(g_graf_w * g_graf_h);
    auto image = [&]() { uint8_t* p = (uint8_t*)graf_mem(wh); for (uint32_t k = 0; p && k < wh; k++) p[k] = (uint8_t)(r.chance(30) ? 0 : r.next()); return (uint32_t)p; };
    G(uint32_t, 0x460bcc) = r.chance(80) ? image() : 0;    // background, field bitmap
    G(uint32_t, 0x460bc0) = r.chance(60) ? image() : 0;
    G(uint32_t, 0x460bc4) = w && r.chance(50) ? G(uint32_t, (uint32_t)w + 0x2c) : r.chance(50) && G(uint32_t, 0x460bcc) ? G(uint32_t, 0x460bcc) : image();
    if (!G(uint32_t, 0x460bc4)) G(uint32_t, 0x460bc4) = image();
    int32_t* clip = (int32_t*)0x46058c;                    // a clip inside the screen (mostly all of it)
    if (r.chance(60)) { clip[0] = 0; clip[1] = 0; clip[2] = g_graf_w; clip[3] = g_graf_h; }
    else { clip[0] = r.range(0, g_graf_w - 1); clip[1] = r.range(0, g_graf_h - 1); clip[2] = r.range(clip[0] + 1, g_graf_w); clip[3] = r.range(clip[1] + 1, g_graf_h); }
    for (int k = 0; k < 10; k++) {                          // the remap tables
        uint8_t* t = (uint8_t*)graf_mem(0x100);
        for (int i = 0; t && i < 256; i++) t[i] = (uint8_t)(r.chance(50) ? i : r.next());
        G(uint32_t, 0x460564 + 4 * k) = (uint32_t)t;
        G(uint8_t, 0x460bd0 + k) = (uint8_t)r.range(0, 100);
        G(uint8_t, 0x460bda + k) = (uint8_t)r.range(0, 100);
        G(uint8_t, 0x460be4 + k) = (uint8_t)r.range(0, 100);
    }
    for (int k = 0; k < 0x300; k++) { G(uint8_t, 0x46059c + k) = (uint8_t)r.next(); G(uint8_t, 0x46089c + k) = (uint8_t)r.next(); }
    values_load(r, c, 2);                                   // (slot 2: win_setup's fonts are in 3-5)
    G(uint32_t, 0x460bac) = 0;                              // the dialog picture: none
    G(uint32_t, 0x460b9c) = 0xffffffff;                     // the remap window: closed
    G(uint32_t, 0x460ba4) = 0;
    G(int32_t, 0x460ba0) = r.range(0, 9);
    // the frames: an .ANI file loaded by the original (ani.c's tables reset first)
    g_ani_slot = 3;
    g_ani_keys.clear();
    g_ani_any.clear();
    for (uint32_t a = 0x461b54; a <= 0x461b70; a += 4) G(uint32_t, a) = 0;
    memset((void*)0x461ac4, 0, 0x90);
    if (frames) {
        const std::string f = ani_pick(r);
        if (ani_serve(r, c, f, ani_path(c, ani_base(f) + ".ani"), false))
            fuzz_original_at(0x41d3b5, (uint32_t)db_text(c, ani_base(f)), 0, 0, 0, "ani_load_file");
        if (G(int32_t, 0x461b58) > 1)
            fuzz_original_at(0x452231, G(uint32_t, 0x461b5c), G(uint32_t, 0x461b58), 0x3c, 0x41d669, "qsort");
    }
    // the queue: some requests already in it
    G(uint32_t, 0x460bb0) = graf_mem(0x2580);
    G(int32_t, 0x460bbc) = 0;
    const int32_t nf = G(int32_t, 0x461b68);
    for (int k = r.chance(50) && nf ? r.range(1, 12) : 0; k > 0; k--) {
        uint32_t* q = (uint32_t*)(G(uint32_t, 0x460bb0) + 0x18 * G(int32_t, 0x460bbc)++);
        q[0] = (uint32_t)r.range(0, 3);
        q[1] = (uint32_t)r.range(-20, g_graf_w + 5);
        q[2] = (uint32_t)r.range(-20, g_graf_h + 5);
        q[3] = (uint32_t)r.range(0, nf - 1);
        q[4] = (uint32_t)r.range(0, 12);
        q[5] = G(uint32_t, 0x460564 + 4 * r.range(0, 9));
    }
}
static int32_t graf_frame(Rng& r) { const int32_t nf = G(int32_t, 0x461b68); return nf > 0 ? r.range(0, nf - 1) : 0; }
static void make_graf(Rng& r, FuzzCase& c) {              // (x, y, frame, colour/table/player): draw_frame*, queue_frame*, draw_frame_player
    graf_setup(r, c);
    c.args = {(uint32_t)r.range(-40, g_graf_w + 20), (uint32_t)r.range(-40, g_graf_h + 20), (uint32_t)graf_frame(r),
              r.chance(40) ? G(uint32_t, 0x460564 + 4 * r.range(0, 9)) : (uint32_t)r.range(-2, 12), c.stack};
    if (r.chance(10)) G(int32_t, 0x460bbc) = r.range(395, 400);   // (the queue nearly full)
    if (r.chance(40) && G(int32_t, 0x461b68)) {             // (on a clip edge exactly: the frame's size from the original)
        uint32_t* wh = (uint32_t*)c.buffer(16, "the frame's size");
        const uint32_t st[1] = {(uint32_t)(wh + 3)};
        fuzz_original_stack(0x41c5e0, 1, st, c.args.ebx, (uint32_t)wh, (uint32_t)(wh + 1), (uint32_t)(wh + 2), "ani_frame_info");
        const int32_t* clip = (const int32_t*)0x46058c;
        const int32_t fw = (int32_t)wh[0], fh = (int32_t)wh[1], hx = (int32_t)wh[2], hy = (int32_t)wh[3];
        if (r.chance(50)) c.args.eax = (uint32_t)(r.chance(50) ? clip[0] - fw + hx : clip[2] + hx);
        else c.args.edx = (uint32_t)(r.chance(50) ? clip[1] - fh + hy : clip[3] + hy);
    }
}
static void make_graf_plain(Rng& r, FuzzCase& c) {        // no arguments, or one: targets, clears, restores, present, flush, palettes, reset_clip...
    graf_setup(r, c);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_graf_rect(Rng& r, FuzzCase& c) {         // restore_background_rect (x, y, w, h); fill_rect (x, y, w, h; colour); blit(_trans) (src, x, y, w; h, src pitch)
    graf_setup(r, c, false);
    const int32_t x = r.range(0, g_graf_w - 1), y = r.range(0, g_graf_h - 1);
    const int32_t w = r.range(0, g_graf_w - x), h = r.range(0, g_graf_h - y);
    c.stack[0] = (uint32_t)r.range(0, 255);
    c.args = {(uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h, c.stack};
}
static void make_graf_blit(Rng& r, FuzzCase& c) {         // blit / blit_trans (src, x, y, w; h, src pitch)
    graf_setup(r, c, false);
    const int32_t x = r.range(0, g_graf_w - 1), y = r.range(0, g_graf_h - 1);
    const int32_t w = r.range(0, g_graf_w - x), h = r.range(0, g_graf_h - y);
    const int32_t sp = w + r.range(0, 8);
    uint8_t* src = c.buffer((size_t)(sp * (h + 1) + 1), "the source", false);
    for (int k = 0; k < sp * (h + 1); k++) src[k] = (uint8_t)(r.chance(30) ? 0 : r.next());
    c.stack[0] = (uint32_t)h;
    c.stack[1] = (uint32_t)sp;
    c.args = {(uint32_t)src, (uint32_t)x, (uint32_t)y, (uint32_t)w, c.stack};
}
static void make_graf_clip(Rng& r, FuzzCase& c) {         // set_clip (rect)
    graf_setup(r, c, false);
    int32_t* rc = (int32_t*)c.buffer(16, "the rect");
    for (int k = 0; k < 4; k++) rc[k] = r.range(-20, (k & 1 ? g_graf_h : g_graf_w) + 20);
    c.args = {(uint32_t)rc, r.next(), r.next(), r.next(), c.stack};
}
static void make_graf_pic(Rng& r, FuzzCase& c) {          // load_picture(_raw) (name, &w, &h); load_to_target, load_background, load_field_bitmap, show_picture (name)
    graf_setup(r, c, false);
    if (r.chance(70)) {                                     // (a 640x480 screen, as the game's: its pictures fit)
        G(int32_t, 0x464a70) = 640; G(int32_t, 0x464a6c) = r.chance(80) ? 480 : 479; G(int32_t, 0x460bc8) = 640; G(int32_t, 0x460ba8) = 480;
        G(uint32_t, 0x460bc4) = graf_mem(640 * 480);
        G(uint32_t, 0x460bcc) = r.chance(80) ? graf_mem(640 * 480) : 0;
    }
    img_file(r, c, "pic.pcx");
    img_db(c);
    G(uint32_t, 0x45be38) = 0x41bb56;                       // datafile's name mangler and loader: the defaults
    G(uint32_t, 0x45be34) = 0;
    c.args = {(uint32_t)db_text(c, r.chance(90) ? "pic.pcx" : "none.pcx"), (uint32_t)c.buffer(4, "w"), (uint32_t)c.buffer(4, "h"), r.next(), c.stack};
}
static void make_graf_seq(Rng& r, FuzzCase& c) {          // draw_sequence_by_name (x, y, name): a loaded sequence
    graf_setup(r, c);
    const int32_t n = G(int32_t, 0x461b58);
    const std::string name = n >= 1 ? (const char*)(G(uint32_t, 0x461b5c) + 0x3c * (uint32_t)r.range(0, n - 1)) : "";   // (one only: fatal; none: a fault)
    c.args = {(uint32_t)r.range(-20, g_graf_w), (uint32_t)r.range(-20, g_graf_h), (uint32_t)db_text(c, name), r.next(), c.stack};
}

static void make_graf_remap(Rng& r, FuzzCase& c) {        // make_remap (n, r%, g%, b%; no cache): "<n>.rmp" there or not
    graf_setup(r, c, false);
    fuzz_fs_drop(5);                                        // (a slot for the .rmp)
    const int32_t n = r.chance(95) ? r.range(0, 9) : r.range(10, 11);
    if (r.chance(50)) {
        char name[16];
        sprintf(name, "%d.rmp", n);
        const uint32_t sz = r.chance(80) ? 0x103 : (uint32_t)r.range(0, 0x110);
        uint8_t* d = c.buffer(sz + 1, "an .rmp", false);
        for (uint32_t k = 0; k < sz; k++) d[k] = (uint8_t)(r.chance(20) ? 0 : r.next());
        fuzz_fs_put_ro(5, name, d, sz);
    }
    if (r.chance(60)) {                                     // (a system palette with channels that tie)
        uint8_t* pal = c.buffer(0x300, "a palette", false);
        for (int k = 0; k < 0x300; k += 3) {
            pal[k] = (uint8_t)r.range(0, 63);
            pal[k + 1] = r.chance(40) ? pal[k] : (uint8_t)r.range(0, 63);
            pal[k + 2] = r.chance(30) ? pal[k + 1] : (uint8_t)r.range(0, 63);
        }
        fuzz_original_at(0x42c534, (uint32_t)pal, 0, 0, 0, "gnw_set_system_palette");
    }
    c.stack[0] = (uint32_t)(r.chance(60) ? 0 : 1);
    auto pct = [&]() { return (uint32_t)(r.chance(80) ? r.range(0, 100) : r.range(-10, 300)); };
    c.args = {(uint32_t)n, pct(), pct(), pct(), c.stack};
}
static void make_graf_player(Rng& r, FuzzCase& c) {       // player_color / player_text_color (p)
    graf_setup(r, c, false);
    G(int32_t, 0x464964) = 0;                               // (team play off: the teams are another module's)
    c.args = {(uint32_t)(r.chance(90) ? r.range(0, 9) : r.range(-3, 40)), r.next(), r.next(), r.next(), c.stack};
}
static void make_graf_rwin(Rng& r, FuzzCase& c) {         // the remap window: open/close/toggle, debug_draw, the arrows, players, reset, rebuild; print_value (v, x, y, colour)
    graf_setup(r, c, false);
    fuzz_fs_drop(5);
    if (r.chance(50)) fuzz_original_at(0x4162f0, 0, 0, 0, 0, "graf_remap_window_open");
    for (int k = 0; k < 10; k++) {                          // (the percentages: around the arrows' edges)
        static const uint8_t v[] = {0, 1, 4, 5, 6, 95, 96, 99, 100, 101, 104, 250};
        if (r.chance(50)) { G(uint8_t, 0x460bd0 + k) = v[r.range(0, 11)]; G(uint8_t, 0x460bda + k) = v[r.range(0, 11)]; G(uint8_t, 0x460be4 + k) = v[r.range(0, 11)]; }
    }
    c.args = {(uint32_t)r.range(0, 300), (uint32_t)r.range(0, 60), (uint32_t)r.range(0, 60), (uint32_t)r.range(0, 255), c.stack};
}
// (a box that fits the window, as the game's always does: past it, print's fatal exit tears GNW down -- in this
// made-up world through wild writes that a skipped case doesn't undo)
static void make_graf_text(Rng& r, FuzzCase& c) {         // print (win, str, max w, x; y, colour, outline); print_boxed (win, str, w, x; y, colour, bg); print_centered_v (win, str, cx, y; colour, outline)
    graf_setup(r, c, false);
    static const char* const s[] = {"Hi", "Player 1 wins!", "", "A longer line of text", "9"};
    const char* str = s[r.range(0, 4)];
    const uint32_t text = (uint32_t)db_text(c, str);
    const int32_t tw = (int32_t)fuzz_original_at(G(uint32_t, 0x45c380), text, 0, 0, 0, "text width");
    const int32_t th = (int32_t)fuzz_original_at(G(uint32_t, 0x45c37c), 0, 0, 0, 0, "text height");
    const int32_t bw = tw + 2, bh = th + 2;
    if (G(int32_t, 0x464ae4) == -1 || bw + 2 > g_graf_w || bh + 2 > g_graf_h) {   // (doesn't fit: an empty string)
        c.args = {(uint32_t)G(int32_t, 0x464ae4), (uint32_t)db_text(c, ""), 2, 0, c.stack};
        c.stack[0] = 0; c.stack[1] = 1; c.stack[2] = 2;
        return;
    }
    const int32_t x = r.range(0, g_graf_w - bw - 1), y = r.range(0, g_graf_h - bh - 1);
    c.stack[0] = (uint32_t)y;
    c.stack[1] = (uint32_t)r.range(0, 255);
    c.stack[2] = (uint32_t)r.range(0, 255);
    c.args = {(uint32_t)G(int32_t, 0x464ae4), text, (uint32_t)(r.chance(70) ? bw + r.range(0, g_graf_w - bw - x - 1) : r.range(1, bw)), (uint32_t)x, c.stack};
}
static void make_graf_centered(Rng& r, FuzzCase& c) {     // print_centered_v (win, str, cx, y; colour, outline): cx the box's middle
    make_graf_text(r, c);
    const int32_t x = (int32_t)c.args.ecx, w = (int32_t)c.args.ebx;
    c.args.ebx = (uint32_t)(x + (w + 1) / 2);
    c.args.ecx = c.stack[0];
    c.stack[0] = c.stack[1];
    c.stack[1] = c.stack[2];
}
static void make_graf_nine(Rng& r, FuzzCase& c) {         // blit_nine_slice (src, sw, sh, dst; dw, dh); window_fill_frame (the dialog picture into the main window)
    graf_setup(r, c, false);
    const int32_t sw = r.range(3, 24), sh = r.range(3, 24);
    uint8_t* src = c.buffer((size_t)(sw * sh), "the picture", false);
    for (int k = 0; k < sw * sh; k++) src[k] = (uint8_t)r.next();
    const int32_t dw = r.range(sw, 80), dh = r.range(sh, 60);
    c.stack[0] = (uint32_t)dw;
    c.stack[1] = (uint32_t)dh;
    c.args = {(uint32_t)src, (uint32_t)sw, (uint32_t)sh, (uint32_t)c.buffer((size_t)(dw * dh), "the box"), c.stack};
    G(uint32_t, 0x460bac) = (uint32_t)src;                  // (window_fill_frame's dialog picture)
    G(int32_t, 0x460bb4) = sw;
    G(int32_t, 0x460bb8) = sh;
}
static void make_graf_fill(Rng& r, FuzzCase& c) {         // window_fill_frame (window): the dialog picture tiled over it
    make_graf_nine(r, c);
    c.args.eax = r.chance(90) ? (uint32_t)G(int32_t, 0x464ae4) : some_win_id(r);
}

// ---- 2.5: the game mid-game (session snapshots) ----------------------------------------------------------------
// The fuzz's own world for the things a snapshot can't carry (the made-up files and OS memory, the fake joysticks,
// GNW's platform layer stubbed), then a snapshot over it: the static data and the heap as the game had them at
// some frame of a recorded session. Sound off (its DirectSound objects were the game's), the timer never fires.
static int g_snap_k = -1;
static void snap_setup(Rng& r, FuzzCase& c) {
    game_setup(r, c, 64);
    gnw_stub_platform();
    fuzz_joy_reset(r, c);
    const int n = fuzz_snapshot_count();
    g_snap_k = n ? r.range(0, n - 1) : -1;
    const uint32_t thread_data = G(uint32_t, 0x4a5e28);    // (the C runtime's thread data: rand's state is in it)
    const char* path = n ? fuzz_snapshot_load(g_snap_k, c) : nullptr;
    G(uint32_t, 0x4a5e28) = thread_data;                    // (the snapshot's points into the recording process)
    G(uint32_t, thread_data + 0xc) = r.next();              // rand's state: a different sequence each case
    if (!path) { c.describe += " (no snapshot)"; return; }
    const char* base = path;
    for (const char* p = path; *p; p++) if (*p == '\\') base = p + 1;
    c.describe += std::string(" snapshot ") + base;
    G(uint32_t, 0x4617b8) = 0;                              // the sound library not initialised, tunes' sound off
    G(uint32_t, 0x463098) = 0;
    G(uint32_t, 0x45bd5c) = 0;                              // memory.c: no print callback (it prints: an import)
    G(uint32_t, 0x4617bc) = 0;                              // no sounds (theirs hold the recording's DirectSound buffers),
    G(uint32_t, 0x45bd70) = 0;                              // no fades, nobody playing, no DirectSound
    G(int32_t, 0x46179c) = 0;
    G(uint32_t, 0x4617ac) = 0;
    G(uint32_t, 0x4617c0) = 0;
    G(uint32_t, 0x45c514) = 0;                              // no DirectInput, mouse or keyboard device (theirs too)
    G(uint32_t, 0x45c518) = 0;
    G(uint32_t, 0x45c51c) = 0;
    G(uint32_t, 0x4a3c08) = (uint32_t)blit_plain;           // GNW's screen blits: the fuzz's (the snapshot's were DirectDraw's)
    G(uint32_t, 0x49d7fc) = (uint32_t)blit_plain;
}
static void make_snap(Rng& r, FuzzCase& c) {              // anything: in a snapshot, arguments a number each
    snap_setup(r, c);
    c.args = {(uint32_t)r.range(0, 20), (uint32_t)r.range(0, 20), (uint32_t)r.range(0, 20), (uint32_t)r.range(0, 20), c.stack};
}

// ---- 2.5a: the world (map, flames, power-ups, the clock, effects, extras) in a snapshot ------------------------
// A snapshot mid-game, then mutations of what the world functions read: cells planted (blank, solid, brick, odd
// values), flame / power-up / extra / sparkle records set to every state (ages and types at their edges), the clock
// running or not with limits either side of "infinite"; arguments a cell (on, at the edge of, or off the grid) or a
// pixel. Alone (net mode 0) unless the generator says a client (mode 1: no sends, the host's clock).
static int32_t world_w() { return G(int32_t, 0x4648ac); }
static int32_t world_h() { return G(int32_t, 0x4648b4); }
static void world_mutate(Rng& r) {
    const int32_t w = world_w(), h = world_h();
    int32_t* cells = (int32_t*)G(uint32_t, 0x46222c);
    if (cells && w > 0 && h > 0 && w * h <= 400)
        for (int k = r.chance(50) ? r.range(1, 12) : 0; k > 0; k--) {
            static const int32_t v[] = {0, 1, 2, 3, -1, 7};
            cells[r.range(0, w * h - 1)] = v[r.chance(85) ? r.range(0, 2) : r.range(3, 5)];
        }
    const int32_t ms = G(int32_t, 0x46494c) > 0 ? G(int32_t, 0x46494c) : 1;
    uint8_t* flames = (uint8_t*)G(uint32_t, 0x46224c);
    const int32_t nf = G(int32_t, 0x462248);
    if (flames && nf > 0 && nf <= 400)
        for (int k = r.chance(50) ? r.range(1, 8) : 0; k > 0; k--) {
            uint8_t* f = flames + 0x98 * r.range(0, nf - 1);
            *(int32_t*)f = r.range(-1, 1);
            *(int32_t*)(f + 4) = r.range(0, 9);
            const int32_t edge = r.range(0, 40) * ms;
            *(int16_t*)(f + 0x44) = (int16_t)(r.chance(60) ? edge + r.range(-2, 2) : r.chance(50) ? r.range(0, 30) : r.range(0x7ff0, 0x8010));
            *(uint16_t*)(f + 0x30) = (uint16_t)r.range(0, 9);
            *(int16_t*)(f + 0x32) = (int16_t)r.range(-40, 40);
        }
    uint8_t* powers = (uint8_t*)G(uint32_t, 0x462214);
    const int32_t np = G(int32_t, 0x462218);
    if (powers && np > 0 && np <= 400)
        for (int k = r.chance(50) ? r.range(1, 8) : 0; k > 0; k--) {
            uint8_t* p = powers + 0x98 * r.range(0, np - 1);
            *(int32_t*)p = r.range(-1, 2);
            *(int32_t*)(p + 4) = r.range(0, 13);
            *(int32_t*)(p + 8) = r.chance(70) ? 0 : 1;
            *(int16_t*)(p + 0x44) = (int16_t)(r.chance(30) ? r.range(3, 4) : r.range(0, 10));
        }
    uint8_t* extras = (uint8_t*)G(uint32_t, 0x45e0a8);
    if (extras && w > 0 && h > 0)
        for (int k = r.chance(30) ? r.range(1, 4) : 0; k > 0; k--) {
            uint8_t* e = extras + 0x98 * r.range(0, 99);
            *(int32_t*)e = r.chance(80) ? 1 : r.chance(50) ? -1 : 0;
            *(int32_t*)(e + 4) = r.chance(90) ? r.range(0, 3) : r.chance(50) ? 4 : -1;
            *(int32_t*)(e + 0x1c) = r.range(0, w - 1);
            *(int32_t*)(e + 0x20) = r.range(0, h - 1);
            *(int16_t*)(e + 0x2c) = (int16_t)r.range(0, 3);
            *(uint16_t*)(e + 0x30) = (uint16_t)r.range(0, 12);
            *(uint16_t*)(e + 0x34) = (uint16_t)(r.chance(30) ? 0 : 1);
            *(uint8_t*)(e + 0x92) = (uint8_t)(r.chance(30) ? 0 : 1);
        }
    uint8_t* sparkles = (uint8_t*)G(uint32_t, 0x4621cc);
    if (sparkles)
        for (int k = r.chance(40) ? r.range(1, 6) : 0; k > 0; k--) {
            int32_t* s = (int32_t*)(sparkles + 0x10 * r.range(0, 99));
            s[0] = r.chance(80) ? 1 : 0;
            s[1] = r.range(0, 639);
            s[2] = r.range(0, 479);
            s[3] = r.range(0, 12);
        }
    if (r.chance(20)) G(int32_t, 0x4621ec) = 0;             // (the goldman state count looked up again)
    if (r.chance(30)) {                                     // the clock
        int32_t* clk = (int32_t*)0x4601a0;
        clk[1] = r.range(-2, 300);
        clk[2] = r.chance(20) ? 1001 : r.range(0, 600);
        if (r.chance(70)) clk[3] = clk[2] * 1000;
        clk[4] = r.chance(70) ? r.range(-5, 300) : r.range(-200, 0);
        clk[5] = r.range(0, 1);
        clk[6] = r.chance(50) ? r.range(0, 2000) : clk[3] + r.range(-1000, 1000);
    }
    if (r.chance(20)) G(int32_t, 0x4621f0) = G(int32_t, 0x464994);   // (the sparkles' frame: this one, or not)
}
static void world_setup(Rng& r, FuzzCase& c, int mode = 0) {
    snap_setup(r, c);
    G(int32_t, 0x460058) = mode;
    world_mutate(r);
}
static int32_t world_col(Rng& r) { const int32_t w = world_w(); return r.chance(85) ? r.range(0, w > 0 ? w - 1 : 0) : r.chance(50) ? r.range(-2, -1) : w + r.range(0, 2); }
static int32_t world_row(Rng& r) { const int32_t h = world_h(); return r.chance(85) ? r.range(0, h > 0 ? h - 1 : 0) : r.chance(50) ? r.range(-2, -1) : h + r.range(0, 2); }
static void make_world(Rng& r, FuzzCase& c) {             // (col, row, a type/value, a number; a stack number)
    world_setup(r, c);
    static const uint32_t v[] = {0, 1, 2, 3, 4, 5, 8, 9, 12, 0xffffffff};
    c.stack[0] = (uint32_t)r.range(0, 9);
    c.args = {(uint32_t)world_col(r), (uint32_t)world_row(r), v[r.range(0, 9)], (uint32_t)r.range(0, 9), c.stack};
}
static void make_world_client(Rng& r, FuzzCase& c) {      // no arguments, a network client (mode 1)
    world_setup(r, c, r.chance(50) ? 1 : 0);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_world_px(Rng& r, FuzzCase& c) {          // pixel conversions (x or y in pixels; or a cell)
    world_setup(r, c);
    const uint32_t a = r.chance(30) ? (uint32_t)world_col(r) : (uint32_t)r.range(-60, 700);
    c.args = {a, r.next(), r.next(), r.next(), c.stack};
}
static void make_world_seq(Rng& r, FuzzCase& c) {         // ani_seqno_to_frameno (seq, state); stateno_get_offsets (seq, state, &x, &y)
    world_setup(r, c);
    const int32_t n = G(int32_t, 0x461b58);
    c.args = {(uint32_t)(n > 0 ? r.range(0, n - 1) : 0), (uint32_t)r.range(0, 12),
              r.chance(80) ? (uint32_t)c.buffer(4, "x") : 0u, r.chance(80) ? (uint32_t)c.buffer(4, "y") : 0u, c.stack};
}
static void make_world_name(Rng& r, FuzzCase& c) {        // power_type_name (type) and the like: a power-up type
    world_setup(r, c);
    const uint32_t t = (uint32_t)r.range(0, 13);
    c.args = {t, t, r.next(), r.next(), c.stack};
}
static void make_world_num(Rng& r, FuzzCase& c) {         // clock_set_limit / clock_set_remaining (seconds)
    world_setup(r, c);
    c.args = {(uint32_t)(r.chance(20) ? 1001 : r.range(-3, 600)), r.next(), r.next(), r.next(), c.stack};
}
static void make_world_power_rec(Rng& r, FuzzCase& c) {   // power_mark_taken / power_remove (a record)
    world_setup(r, c);
    const int32_t np = G(int32_t, 0x462218);
    const uint32_t g = G(uint32_t, 0x462214);
    G(int32_t, 0x45be98) = r.chance(70) ? 0 : 1;            // (power_net_notify: the remove sent or not)
    c.args = {g + 0x98 * (uint32_t)(np > 0 ? r.range(0, np - 1) : 0), r.next(), r.next(), r.next(), c.stack};
}
static void make_world_flame_rec(Rng& r, FuzzCase& c) {   // flame_remove (a record)
    world_setup(r, c);
    const int32_t nf = G(int32_t, 0x462248);
    const uint32_t g = G(uint32_t, 0x46224c);
    c.args = {g + 0x98 * (uint32_t)(nf > 0 ? r.range(0, nf - 1) : 0), r.next(), r.next(), r.next(), c.stack};
}
static void make_world_flame_edge(Rng& r, FuzzCase& c) {  // flame_update_draw: flames whose age lands on their life
    world_setup(r, c);
    const int32_t ms = G(int32_t, 0x46494c), fm = G(int32_t, 0x464958);
    const int32_t life_flame = (int32_t)fuzz_original_at(0x412135, 0x0a, 0, 0, 0, "value_get");
    const int32_t life_brick = (int32_t)fuzz_original_at(0x412135, 0x14, 0, 0, 0, "value_get");
    uint8_t* flames = (uint8_t*)G(uint32_t, 0x46224c);
    const int32_t nf = G(int32_t, 0x462248);
    if (flames && nf > 0 && nf <= 400)
        for (int k = r.range(1, 6); k > 0; k--) {
            uint8_t* f = flames + 0x98 * r.range(0, nf - 1);
            const int32_t type = r.chance(50) ? 9 : r.range(0, 8);
            *(int32_t*)f = 1;
            *(int32_t*)(f + 4) = type;
            *(int16_t*)(f + 0x44) = (int16_t)((type == 9 ? life_brick : life_flame) * ms - fm + r.range(-1, 1));
        }
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_world_warp(Rng& r, FuzzCase& c) {        // extra_update_draw: a warp's first update, among bricks
    world_setup(r, c);
    const int32_t w = world_w(), h = world_h();
    int32_t* cells = (int32_t*)G(uint32_t, 0x46222c);
    uint8_t* extras = (uint8_t*)G(uint32_t, 0x45e0a8);
    if (extras && cells && w > 1 && h > 1)
        for (int k = r.range(1, 3); k > 0; k--) {
            uint8_t* e = extras + 0x98 * r.range(0, 99);
            const int32_t x = r.chance(70) ? r.range(0, w - 1) : (r.chance(50) ? 0 : w - 1);
            const int32_t y = r.chance(70) ? r.range(0, h - 1) : (r.chance(50) ? 0 : h - 1);
            *(int32_t*)e = 1;
            *(int32_t*)(e + 4) = 1;
            *(int32_t*)(e + 0x1c) = x;
            *(int32_t*)(e + 0x20) = y;
            *(uint16_t*)(e + 0x34) = (uint16_t)(r.chance(50) ? 0 : 1);
            *(uint8_t*)(e + 0x92) = 0;
            static const int dx[] = {0, 1, 0, -1, 0}, dy[] = {0, 0, 1, 0, -1};
            for (int d = 0; d < 5; d++)
                if (x + dx[d] >= 0 && x + dx[d] < w && y + dy[d] >= 0 && y + dy[d] < h)
                    cells[(y + dy[d]) * w + x + dx[d]] = r.chance(80) ? 2 : 1;
        }
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_world_generate(Rng& r, FuzzCase& c) {    // map_generate: the brick density 0..100
    world_setup(r, c);
    G(int32_t, 0x4647a0) = r.chance(20) ? (r.chance(50) ? 0 : 100) : r.range(0, 100);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}

// ---- 2.5b: bombs in a snapshot ---------------------------------------------------------------------------------
// The world's mutations, then bombs planted in every state / type / motion (owners shared, ids repeated, positions
// on and off cell centres and off the grid, ages around the fuse), the explode queue's length at its edges, the
// pending net explodes around their age limit; a made-up player (a compared buffer) for holders. The dud clock is
// set to "never" unless a generator rolls duds (bomb_place reads the wall clock).
static uint8_t* g_bomb_player;
static void bomb_mutate(Rng& r, FuzzCase& c) {
    g_bomb_player = c.buffer(0x98, "a player");
    for (int i = 0; i < 0x98; i++) g_bomb_player[i] = (uint8_t)r.next();
    *(int32_t*)(g_bomb_player + 0x1c) = r.range(0, 639);
    *(int32_t*)(g_bomb_player + 0x20) = r.range(0, 479);
    *(int16_t*)(g_bomb_player + 0x2c) = (int16_t)r.range(0, 3);
    *(int16_t*)(g_bomb_player + 0x3e) = (int16_t)r.range(0, 7);
    *(int16_t*)(g_bomb_player + 0x50) = (int16_t)r.range(-1, 5);
    *(uint32_t*)(g_bomb_player + 0x94) = 0;
    const int32_t w = world_w(), h = world_h();
    const int32_t cw = G(int32_t, 0x4648a4), ch = G(int32_t, 0x4648a0);
    uint8_t* bombs = (uint8_t*)G(uint32_t, 0x46220c);
    const int32_t mspf = G(int32_t, 0x46494c) > 0 ? G(int32_t, 0x46494c) : 1;
    if (bombs && w > 0 && h > 0)
        for (int k = r.chance(70) ? r.range(1, 10) : 0; k > 0; k--) {
            uint8_t* b = bombs + 0x98 * r.range(0, 99);
            *(int32_t*)b = r.chance(80) ? 1 : r.chance(50) ? 2 : r.chance(50) ? 0 : 7;
            *(int32_t*)(b + 4) = r.range(0, 2);
            *(int32_t*)(b + 0xc) = r.chance(50) ? 0 : r.range(0, 199);
            *(uint8_t*)(b + 0x10) = r.chance(80) ? 9 : 4;
            const int32_t col = world_col(r), row = world_row(r);
            *(int32_t*)(b + 0x1c) = G(int32_t, 0x464898) + cw / 2 + col * cw + (r.chance(70) ? 0 : r.range(-8, 8));
            *(int32_t*)(b + 0x20) = G(int32_t, 0x4648a8) + ch - 1 + row * ch + (r.chance(70) ? 0 : r.range(-8, 8));
            *(int32_t*)(b + 0x14) = r.range(0, 639);
            *(int32_t*)(b + 0x18) = r.range(0, 479);
            *(int16_t*)(b + 0x2c) = (int16_t)r.range(0, 3);
            *(int16_t*)(b + 0x2e) = (int16_t)(r.chance(95) ? r.range(0, 3) : 4);
            *(uint8_t*)(b + 0x38) = (uint8_t)r.range(0, 4);
            *(uint8_t*)(b + 0x39) = (uint8_t)r.range(0, 1);
            *(int16_t*)(b + 0x3e) = (int16_t)r.range(-1, 7);
            *(int32_t*)(b + 0x40) = G(int32_t, 0x464994) + r.range(-30, 2);
            *(int16_t*)(b + 0x4a) = (int16_t)(r.range(1, 60) * mspf);
            *(int16_t*)(b + 0x44) = (int16_t)(*(int16_t*)(b + 0x4a) + r.range(-3, 3) * mspf);
            *(uint8_t*)(b + 0x4c) = (uint8_t)r.range(1, 10);
            *(uint32_t*)(b + 0x94) = r.chance(20) ? (uint32_t)g_bomb_player : 0;
            if (*(uint32_t*)(b + 0x94)) *(uint32_t*)(g_bomb_player + 0x94) = (uint32_t)b;
        }
    if (r.chance(30)) G(int32_t, 0x462200) = r.chance(50) ? r.range(0, 3) : r.range(97, 100);
    uint8_t* pend = (uint8_t*)G(uint32_t, 0x462208);
    if (pend)
        for (int k = r.chance(30) ? r.range(1, 4) : 0; k > 0; k--) {
            int32_t* p = (int32_t*)(pend + 0x18 * r.range(0, 9));
            p[0] = r.range(0, 2);
            p[1] = r.chance(50) ? 0 : r.range(0, 199);
            p[2] = r.range(0, 639);
            p[3] = r.range(0, 479);
            p[4] = r.range(0, 4);
            p[5] = r.chance(80) ? 2 * mspf + r.range(-2, 2) : (r.chance(50) ? 0 : 0x80000000u + r.range(0, 5));
        }
    G(uint32_t, 0x464af4) = 0xffffffff;                      // (no duds: bomb_place reads the wall clock)
}
static void bomb_setup(Rng& r, FuzzCase& c, int mode = 0) {
    world_setup(r, c, mode);
    bomb_mutate(r, c);
}
static uint32_t bomb_pick(Rng& r) {                           // a bomb record (any, live or not)
    return G(uint32_t, 0x46220c) + 0x98 * (uint32_t)r.range(0, 99);
}
static uint32_t bomb_px_x(Rng& r) { return (uint32_t)(G(int32_t, 0x464898) + G(int32_t, 0x4648a4) / 2 + world_col(r) * G(int32_t, 0x4648a4) + (r.chance(70) ? 0 : r.range(-8, 8))); }
static uint32_t bomb_px_y(Rng& r) { return (uint32_t)(G(int32_t, 0x4648a8) + G(int32_t, 0x4648a0) - 1 + world_row(r) * G(int32_t, 0x4648a0) + (r.chance(70) ? 0 : r.range(-8, 8))); }
static uint32_t bomb_player(Rng& r) { return 0x461bc4 + 0x98 * (uint32_t)r.range(0, 9); }   // the players [10]
static uint32_t bomb_owner(Rng& r) { return (uint32_t)(r.chance(90) ? r.range(-1, 7) : 0xffff); }
static void make_bomb(Rng& r, FuzzCase& c) {               // (col, row, a type / value, a number)
    bomb_setup(r, c);
    c.args = {(uint32_t)world_col(r), (uint32_t)world_row(r), (uint32_t)r.range(0, 3), (uint32_t)r.range(0, 9), c.stack};
    const uint8_t* b = (const uint8_t*)bomb_pick(r);           // half the time a bomb's own cell (bomb_at's hits)
    if (r.chance(50) && G(int32_t, 0x4648a4) > 0 && G(int32_t, 0x4648a0) > 0) {
        c.args.eax = (uint32_t)((*(const int32_t*)(b + 0x1c) - G(int32_t, 0x464898)) / G(int32_t, 0x4648a4));
        c.args.edx = (uint32_t)((*(const int32_t*)(b + 0x20) - G(int32_t, 0x4648a8)) / G(int32_t, 0x4648a0));
    }
}
static void make_bomb_rec(Rng& r, FuzzCase& c) {           // (a bomb record, a direction)
    bomb_setup(r, c);
    c.args = {bomb_pick(r), (uint32_t)(r.chance(95) ? r.range(0, 3) : 4), r.next(), r.next(), c.stack};
}
static void make_bomb_owner(Rng& r, FuzzCase& c) {         // (an owner)
    bomb_setup(r, c);
    c.args = {bomb_owner(r), r.next(), r.next(), r.next(), c.stack};
}
static void make_bomb_id(Rng& r, FuzzCase& c) {            // (an id, x px, y px, a direction / motion)
    bomb_setup(r, c);
    const uint32_t id = r.chance(60) ? *(uint32_t*)(bomb_pick(r) + 0xc) : (uint32_t)r.range(0, 199);
    c.args = {id, bomb_px_x(r), bomb_px_y(r), (uint32_t)r.range(0, 4), c.stack};
}
static void make_bomb_place(Rng& r, FuzzCase& c) {         // (col, row, type, colour; owner, range, fuse, delay, id, net)
    bomb_setup(r, c, r.chance(70) ? 0 : 1);
    if (r.chance(20)) G(uint32_t, 0x464af4) = 0;             // (a dud may be rolled: the wall clock is read)
    const bool net = r.chance(40);
    c.stack[0] = bomb_owner(r);
    c.stack[1] = (uint32_t)r.range(1, 10);
    c.stack[2] = (uint32_t)(r.chance(90) ? r.range(1, 120) : r.range(0x400, 0x8000));
    c.stack[3] = (uint32_t)r.range(0, 60);
    c.stack[4] = net ? (r.chance(50) ? *(uint32_t*)(bomb_pick(r) + 0xc) : (uint32_t)r.range(0, 199)) : 0;
    c.stack[5] = net ? 1 : 0;
    if (net && r.chance(30)) {                                // the first record already has the id
        uint8_t* b0 = (uint8_t*)G(uint32_t, 0x46220c);
        if (b0) { *(int32_t*)b0 = r.chance(80) ? 1 : 2; *(uint32_t*)(b0 + 0xc) = c.stack[4]; }
    }
    if (net && r.chance(40)) {                               // a pending explode waiting for it
        uint8_t* pend = (uint8_t*)G(uint32_t, 0x462208);
        if (pend) { int32_t* p = (int32_t*)(pend + 0x18 * r.range(0, 9)); p[0] = r.range(1, 2); p[1] = (int32_t)c.stack[4]; }
    }
    c.args = {(uint32_t)world_col(r), (uint32_t)world_row(r), (uint32_t)(r.chance(60) ? 0 : r.range(1, 2)), (uint32_t)r.range(0, 7), c.stack};
}
static void make_bomb_player(Rng& r, FuzzCase& c) {        // (a player record; player_grab_bomb: a bomb, a player)
    bomb_setup(r, c);
    const uint32_t p = bomb_player(r);
    *(int16_t*)(p + 0x2c) = (int16_t)(r.chance(95) ? r.range(0, 3) : 4);
    c.args = {p, p, r.next(), r.next(), c.stack};
}
static void make_bomb_grab(Rng& r, FuzzCase& c) {
    bomb_setup(r, c);
    c.args = {bomb_pick(r), bomb_player(r), r.next(), r.next(), c.stack};
}
static void make_bomb_influence(Rng& r, FuzzCase& c) {     // (col, row, a value)
    bomb_setup(r, c);
    const int32_t col = world_col(r), row = world_row(r);
    int32_t* inf = (int32_t*)G(uint32_t, 0x4621f4);
    int32_t v = r.chance(30) ? 1000 : r.range(-5, 2000);
    if (inf && col >= 0 && row >= 0 && col < world_w() && row < world_h() && r.chance(30)) inf[col + row * world_w()] = v + r.range(-1, 1);
    c.args = {(uint32_t)col, (uint32_t)row, (uint32_t)v, r.next(), c.stack};
}
static void make_bomb_pending(Rng& r, FuzzCase& c) {       // the pending table: a record of it, or an id
    bomb_setup(r, c);
    const uint32_t pend = G(uint32_t, 0x462208);
    if (r.chance(10)) G(uint32_t, 0x462208) = 0;
    c.args = {pend ? pend + 0x18 * (uint32_t)r.range(0, 9) : 0u, r.next(), r.next(), r.next(), c.stack};
}
static void make_bomb_pending_id(Rng& r, FuzzCase& c) {    // bombs_pending_find (an id)
    make_bomb_pending(r, c);
    const uint32_t pend = G(uint32_t, 0x462208);
    c.args.eax = r.chance(60) && pend ? *(uint32_t*)(pend + 0x18 * r.range(0, 9) + 4) : (uint32_t)r.range(0, 199);
}
static void make_bomb_update(Rng& r, FuzzCase& c) {        // bomb_update (0 early / 1 late), bombs_update_*
    bomb_setup(r, c);
    if (r.chance(50)) G(int32_t, 0x462210) = G(int32_t, 0x464994);   // (the once-per-frame part done or not)
    c.args = {(uint32_t)r.range(0, 1), r.next(), r.next(), r.next(), c.stack};
}
static void make_bomb_update_x87(Rng& r, FuzzCase& c) {    // bomb_update itself (NASM): through the x87 shim
    make_bomb_update(r, c);
    static const uint32_t pcs[] = {0, 2, 3, 3};
    c.x87.cw = 0x40 | 0x3f | pcs[r.range(0, 3)] << 8;           // exceptions masked, as the game runs (any precision)
    c.x87.nst = 0;
    uint32_t* regs = &c.x87.eax;
    for (int i = 0; i < 7; i++) regs[i] = r.next();
    c.x87.eax = c.args.eax;
}

// ---- 2.5c: the players in a snapshot -----------------------------------------------------------------------------
// The bomb worlds, then the players (players[10], static) mutated: in play or not, dying, every control type, on
// and off cell centres, facing / wanting each way, buttons and their previous frame, stun, actions (the valid
// ones), teams 0/1 (sometimes 2/3), power counts and diseases, invulnerability, travel; keys held on the keyboard
// sets; the round's freeze and index display. Joysticks are the fuzz's own (snap_setup). Alone (net mode 0).
static uint32_t you_p(int i) { return 0x461bc4 + 0x98 * (uint32_t)i; }
static int32_t you_death_type(Rng& r) {                    // as you_kill rolls it: 1..value 0x69 ("die green %d"
    const int32_t n = (int32_t)fuzz_original_at(0x412135, 0x69, 0, 0, 0, "value_get");   //  exists only for those:
    return r.range(1, n > 1 ? n : 1);                       //  a missing name never ends the binary search)
}
static void you_mutate(Rng& r) {
    const int32_t cw = G(int32_t, 0x4648a4), ch = G(int32_t, 0x4648a0);
    for (int k = r.chance(80) ? r.range(1, 4) : 0; k > 0; k--) {
        uint8_t* p = (uint8_t*)you_p(r.range(0, 9));
        if (r.chance(30)) *(int32_t*)p = r.range(0, 1);
        if (r.chance(15)) { *(int32_t*)(p + 8) = 1; *(uint16_t*)(p + 0x30) = (uint16_t)r.range(0, 30); *(int32_t*)(p + 4) = you_death_type(r); }
        else if (r.chance(50)) *(int32_t*)(p + 8) = 0;
        if (r.chance(20)) *(uint8_t*)(p + 0x10) = (uint8_t)r.range(0, 3);
        if (r.chance(50)) {
            const int32_t col = world_col(r), row = world_row(r);
            *(int32_t*)(p + 0x1c) = G(int32_t, 0x464898) + cw / 2 + col * cw + (r.chance(60) ? 0 : r.range(-6, 6));
            *(int32_t*)(p + 0x20) = G(int32_t, 0x4648a8) + ch - 1 + row * ch + (r.chance(60) ? 0 : r.range(-6, 6));
        }
        *(int16_t*)(p + 0x2c) = (int16_t)r.range(0, 3);
        *(int16_t*)(p + 0x2e) = (int16_t)r.range(-1, 3);
        if (r.chance(30)) *(int16_t*)(p + 0x32) = (int16_t)r.range(-40, 40);
        for (int b = 0x36; b <= 0x39; b++) *(uint8_t*)(p + b) = (uint8_t)(r.chance(30) ? 1 : 0);
        *(int16_t*)(p + 0x3a) = (int16_t)(r.chance(85) ? 0 : r.range(1, 16));
        if (r.chance(30)) {
            static const int16_t acts[] = {0, 1, 2, 3, 4, 5, 6, 7, 0x14, 0x20};
            *(int16_t*)(p + 0x4e) = acts[r.range(0, 9)];
            *(int16_t*)(p + 0x50) = (int16_t)r.range(0, 20);
            *(int16_t*)(p + 0x52) = (int16_t)r.range(-40, 40);
        }
        if (r.chance(20)) *(uint8_t*)(p + 0x54) = (uint8_t)(r.chance(90) ? r.range(0, 1) : r.range(2, 3));
        if (r.chance(40)) for (int t = 0; t < 15; t++) *(uint8_t*)(p + 0x56 + t) = (uint8_t)(r.chance(60) ? r.range(0, 2) : r.range(3, 12));
        *(uint8_t*)(p + 0x56 + 4) = (uint8_t)r.range(0, 2);   // skates and clogs as a game allows: more clogs than
        *(uint8_t*)(p + 0x56 + 13) = (uint8_t)r.range(0, 2);  // that make the speed negative, and its unsigned divide
                                                               // walks billions of pixel steps (the original too)
        if (r.chance(20)) *(uint8_t*)(p + 0x65) = (uint8_t)r.range(0, 52);
        *(int16_t*)(p + 0x66) = (int16_t)(r.chance(85) ? 0 : r.range(1, 2000));
        if (r.chance(20)) *(uint8_t*)(p + 0x68) = (uint8_t)r.range(0, 2);
        if (r.chance(30)) *(int32_t*)(p + 0x74) = r.range(-50, 400);
        if (r.chance(25)) {
            *(int32_t*)(p + 0x78) = r.chance(30) ? 0 : r.range(1, 20000);
            *(int32_t*)(p + 0x7c) = r.range(1, 20000);
            *(int32_t*)(p + 0x80) = r.range(0, 3);
            for (int d = 0; d < 14; d++) *(uint8_t*)(p + 0x84 + d) = (uint8_t)(r.chance(15) ? 1 : 0);
        }
        if (r.chance(10)) *(uint8_t*)(p + 0x92) = 0;
    }
    uint8_t* keys = (uint8_t*)0x4a2ba0;                        // keys held: the keyboard sets' scancodes
    const int32_t* defs = (const int32_t*)0x4645bc;
    for (int k = 0; k < 20; k++) if (defs[k] > 0 && defs[k] < 256) keys[defs[k]] = (uint8_t)(r.chance(20) ? 0x80 : 0);
    for (int j = 0; j < 2; j++) {                              // the joysticks' scaled positions at the thresholds
        static const int32_t v[] = {0x1d, 0x1e, 0x1f, 50, 0x45, 0x46, 0x47, 0, 100};
        int32_t* s = (int32_t*)(0x46309c + 0x38 * j);
        s[8] = v[r.range(0, 8)];
        s[9] = v[r.range(0, 8)];
        s[10] = r.chance(70) ? r.range(0, 3) : (r.chance(50) ? 0x4a : 0x8a);
    }
    if (r.chance(20)) G(int32_t, 0x4621e0) = r.chance(50) ? 0 : r.range(1, 500);
    if (r.chance(20)) G(int32_t, 0x4621e8) = r.chance(50) ? 0 : r.range(1, 500);
    if (G(int32_t, 0x46498c) == 0) G(int32_t, 0x46498c) = 1;
    if (r.chance(30)) G(int32_t, 0x464964) = r.range(0, 1);                 // team play
    if (r.chance(30)) G(int32_t, 0x464928) = r.range(0, 1);                 // lost net players revert to AI
    if (r.chance(30)) G(int32_t, 0x464980) = r.range(0, 1);                 // pickups may cure
    if (r.chance(20)) {                                                      // start positions at the edges
        int32_t* sx = (int32_t*)0x46460c; int32_t* sy = (int32_t*)0x46465c;
        const int k = r.range(0, 9);
        sx[k] = r.chance(50) ? world_w() + r.range(-1, 1) : r.range(-2, 0);
        sy[k] = r.chance(50) ? world_h() + r.range(-1, 1) : r.range(-2, 0);
    }
}
static uint32_t you_target_at(Rng& r, int i) {             // the player under test, mutated hard
    uint8_t* p = (uint8_t*)you_p(i);
    *(int32_t*)p = r.chance(85) ? 1 : 0;
    *(uint8_t*)(p + 0x10) = (uint8_t)(r.chance(70) ? r.range(2, 3) : r.range(0, 4));
    *(uint8_t*)(p + 0x11) = (uint8_t)r.range(0, 1);
    if (r.chance(25)) {                                      // dying, the animation around "still counted alive"
        *(int32_t*)(p + 8) = 1;
        *(int32_t*)(p + 4) = you_death_type(r);
        *(uint16_t*)(p + 0x30) = (uint16_t)(fuzz_original_at(0x412135, 0x19, 0, 0, 0, "value_get") + r.range(-1, 1));
    } else *(int32_t*)(p + 8) = 0;
    for (int b = 0x36; b <= 0x39; b++) *(uint8_t*)(p + b) = (uint8_t)(r.chance(40) ? 1 : 0);
    if (r.chance(50)) *(uint8_t*)(p + 0x56 + 3) = (uint8_t)r.range(0, 1);   // kicker
    if (r.chance(50)) *(uint8_t*)(p + 0x56 + 5) = (uint8_t)r.range(0, 1);   // punch
    if (r.chance(30)) {                                      // a neighbour on the same cell (disease spread)
        uint8_t* q = (uint8_t*)you_p(r.range(0, 9));
        if (q != p) {
            memcpy(q + 0x1c, p + 0x1c, 8);
            *(int32_t*)q = 1; *(int32_t*)(q + 8) = r.range(0, 1); *(int32_t*)(q + 0x78) = 0;
            *(int32_t*)(p + 0x78) = r.range(1, 5000); *(int32_t*)(p + 0x7c) = 20000; *(int32_t*)(p + 0x80) = 0;
            *(uint8_t*)(p + 0x84 + r.range(0, 8)) = 1;
        }
    }
    if (r.chance(40)) {                                      // a rolling bomb of theirs (the kicker's stop)
        uint8_t* b = (uint8_t*)bomb_pick(r);
        *(int32_t*)b = 1; *(int32_t*)(b + 4) = r.range(0, 2); *(int16_t*)(b + 0x2e) = 1; *(uint8_t*)(b + 0x39) = 0;
        *(int16_t*)(b + 0x3e) = *(int16_t*)(p + 0x3e);
        *(uint8_t*)(p + 0x39) = 1; *(uint8_t*)(p + 0x37) = 0;
    }
    return (uint32_t)p;
}
static uint32_t you_target(Rng& r) { return you_target_at(r, r.range(0, 9)); }
static void you_setup(Rng& r, FuzzCase& c) {
    bomb_setup(r, c);
    if (G(int32_t, 0x464958) <= 0) G(int32_t, 0x464958) = r.range(16, 18);   // (before a match: no frame time yet --
                                                            //  a flying-off death's ms loop would never end)
    you_mutate(r);
}
static void make_you_p(Rng& r, FuzzCase& c) {               // (a player, a small number: killer / type / flag)
    you_setup(r, c);
    c.args = {you_target(r), (uint32_t)r.range(-1, 14), r.next(), r.next(), c.stack};
}
static void make_you_catch(Rng& r, FuzzCase& c) {          // you_catch_disease: alone, or a client (it re-rolls the swap; no sends)
    make_you_p(r, c);
    c.args.edx = (uint32_t)r.range(0, 1);
    if (r.chance(50)) G(int32_t, 0x460058) = 1;
}
static void make_you_pickup(Rng& r, FuzzCase& c) {          // you_pickup_powerup (a player, a power-up record)
    you_setup(r, c);
    const uint32_t g = G(uint32_t, 0x462214);
    const int32_t np = G(int32_t, 0x462218);
    uint32_t pw = g && np > 0 ? g + 0x98 * (uint32_t)r.range(0, np - 1) : 0;
    if (pw) { *(int32_t*)pw = 1; *(int32_t*)(pw + 4) = r.chance(95) ? r.range(0, 12) : r.range(13, 14); }
    if (r.chance(30)) G(int32_t, 0x464980) = r.range(0, 1);
    c.args = {you_target(r), pw, r.next(), r.next(), c.stack};
}
static void make_you_drop(Rng& r, FuzzCase& c) {            // you_drop_bomb (a player, col, row, delay)
    you_setup(r, c);
    c.args = {you_target(r), (uint32_t)world_col(r), (uint32_t)world_row(r), (uint32_t)r.range(0, 9), c.stack};
}
static void make_you_none(Rng& r, FuzzCase& c) {            // no arguments (a number each, unused)
    you_setup(r, c);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_you_i(Rng& r, FuzzCase& c) {               // (an index, in range or just out; a small value)
    you_setup(r, c);
    c.args = {(uint32_t)(r.chance(90) ? r.range(0, 9) : r.chance(50) ? -1 : 10), (uint32_t)r.range(0, 3), (uint32_t)r.range(0, 3), r.next(), c.stack};
}
static void make_you_i9(Rng& r, FuzzCase& c) {              // (an index 0..9: the unchecked ones)
    you_setup(r, c);
    const int i = r.range(0, 9);
    if (r.chance(50)) *(uint8_t*)(you_p(i) + 0x10) = 4;      // a network player
    c.args = {(uint32_t)i, (uint32_t)r.range(0, 3), r.next(), r.next(), c.stack};
}
static void make_you_ptrs(Rng& r, FuzzCase& c) {            // you_get_control (i, &type, &num); find_winner (buf)
    you_setup(r, c);
    c.args = {(uint32_t)(r.chance(90) ? r.range(0, 9) : 10), r.chance(80) ? (uint32_t)c.buffer(4, "type") : 0u, r.chance(80) ? (uint32_t)c.buffer(4, "num") : 0u, r.next(), c.stack};
}
static void make_you_winner(Rng& r, FuzzCase& c) {         // you_find_winner (a text buffer, or none)
    you_setup(r, c);
    if (r.chance(30)) G(int32_t, 0x464964) = r.range(0, 1);
    c.args = {r.chance(80) ? (uint32_t)c.buffer(0x100, "buf") : 0u, r.next(), r.next(), r.next(), c.stack};
}
static void make_you_src(Rng& r, FuzzCase& c) {             // player_set_name (i, src) / player_set_net_info (i, ms, len, src)
    you_setup(r, c);
    uint8_t* s = c.buffer(16, "src", false);
    for (int i = 0; i < 16; i++) s[i] = (uint8_t)r.range(0, 3);
    c.args = {(uint32_t)(r.chance(90) ? r.range(0, 9) : 10), (uint32_t)s, (uint32_t)r.range(0, 20000), (uint32_t)s, c.stack};
}
static void make_you_set_net(Rng& r, FuzzCase& c) {
    make_you_src(r, c);
    c.args.edx = (uint32_t)r.range(0, 20000);
}
static void make_you_cell(Rng& r, FuzzCase& c) {            // (col, row, a distance)
    you_setup(r, c);
    c.args = {(uint32_t)world_col(r), (uint32_t)world_row(r), (uint32_t)r.range(0, 3), r.next(), c.stack};
    if (r.chance(60) && G(int32_t, 0x4648a4) > 0 && G(int32_t, 0x4648a0) > 0) {   // a player's own cell
        const uint8_t* q = (const uint8_t*)you_target(r);
        c.args.eax = (uint32_t)((*(const int32_t*)(q + 0x1c) - G(int32_t, 0x464898)) / G(int32_t, 0x4648a4));
        c.args.edx = (uint32_t)((*(const int32_t*)(q + 0x20) - G(int32_t, 0x4648a8)) / G(int32_t, 0x4648a0));
    }
}

// ---- 2.5d: the computer players and the aliens in a snapshot -----------------------------------------------------
// The player worlds, then one player made an AI (control 1) whose record is ai_current, with its record's tasks,
// timers and targets mutated (personality 0: anything else is fatal); the influence grid sometimes zeroed or
// raised round the AI; aliens planted (rovers and ghosts, dying or not, on and off cell centres, players and
// flames on their way). ai_shuffle_dir_offset stores the wall clock's second: both sides' copies are zeroed.
static int g_ai_k;
static void ai_normalize() { G(uint32_t, 0x45ed78) = 0; }
static uint32_t ai_player() { return you_p(g_ai_k); }
static void ai_plant_alien(Rng& r, uint8_t* a) {           // a live rover or ghost, on (or near) a cell centre
    const int32_t w = world_w(), h = world_h();
    const int32_t cw = G(int32_t, 0x4648a4), ch = G(int32_t, 0x4648a0);
    if (w <= 0 || h <= 0) return;
    memset(a, 0, 0x98);
    *(int32_t*)a = 1;
    *(int32_t*)(a + 4) = r.chance(95) ? r.range(1, 2) : r.range(0, 3);
    *(int32_t*)(a + 8) = r.chance(15) ? 1 : 0;
    const int32_t col = r.range(0, w - 1), row = r.range(0, h - 1);
    *(int32_t*)(a + 0x1c) = G(int32_t, 0x464898) + cw / 2 + col * cw + (r.chance(60) ? 0 : r.range(-3, 3));
    *(int32_t*)(a + 0x20) = G(int32_t, 0x4648a8) + ch - 1 + row * ch + (r.chance(60) ? 0 : r.range(-3, 3));
    *(int32_t*)(a + 0x14) = *(int32_t*)(a + 0x1c);
    *(int32_t*)(a + 0x18) = *(int32_t*)(a + 0x20);
    *(int16_t*)(a + 0x2c) = (int16_t)r.range(0, 3);
    *(int32_t*)(a + 0x70) = r.range(50, 300);
    *(int32_t*)(a + 0x74) = r.range(-50, 300);
    *(uint8_t*)(a + 0x92) = (uint8_t)r.range(0, 1);
    uint8_t* fl = (uint8_t*)G(uint32_t, 0x46224c);
    if (fl && r.chance(40)) {                                // a flame here or ahead (the points, the death)
        static const int dx[] = {0, 1, 0, -1}, dy[] = {-1, 0, 1, 0};
        const int d = *(int16_t*)(a + 0x2c), k = r.range(0, 1);
        const int fc = col + k * dx[d], fr = row + k * dy[d];
        if (fc >= 0 && fc < w && fr >= 0 && fr < h) {
            uint8_t* f = fl + 0x98 * (fc + fr * w);
            *(int32_t*)f = 1; *(int32_t*)(f + 4) = r.range(0, 8); *(int16_t*)(f + 0x3e) = (int16_t)r.range(-1, 9);
        }
    }
    if (r.chance(40)) {                                // a player on its cell
        uint8_t* q = (uint8_t*)you_p(r.range(0, 9));
        memcpy(q + 0x1c, a + 0x1c, 8);
        *(int32_t*)q = 1; *(int32_t*)(q + 8) = 0;
    }
}
static void ai_setup(Rng& r, FuzzCase& c) {
    you_setup(r, c);
    c.normalize = ai_normalize;
    G(uint32_t, 0x45ed78) = r.chance(90) ? 0 : 0xffffffffu;
    g_ai_k = r.range(0, 9);
    uint8_t* p = (uint8_t*)you_target_at(r, g_ai_k);
    *(uint8_t*)(p + 0x10) = 1;
    if (r.chance(85) && world_w() > 0 && world_h() > 0) {     // on the grid (off it is ai_think's fatal)
        const int32_t cw = G(int32_t, 0x4648a4), ch = G(int32_t, 0x4648a0);
        *(int32_t*)(p + 0x1c) = G(int32_t, 0x464898) + cw / 2 + r.range(0, world_w() - 1) * cw + (r.chance(70) ? 0 : r.range(-6, 6));
        *(int32_t*)(p + 0x20) = G(int32_t, 0x4648a8) + ch - 1 + r.range(0, world_h() - 1) * ch + (r.chance(70) ? 0 : r.range(-6, 6));
    }
    uint8_t* recs = (uint8_t*)G(uint32_t, 0x45ed6c);
    if (recs) {
        uint8_t* a = recs + 0x44 * g_ai_k;
        G(uint32_t, 0x45ed70) = (uint32_t)a;
        const int32_t cw = G(int32_t, 0x4648a4), ch = G(int32_t, 0x4648a0);
        if (cw > 0 && ch > 0) {
            *(int16_t*)(a + 0x30) = (int16_t)((*(int32_t*)(p + 0x1c) - G(int32_t, 0x464898)) / cw);
            *(int16_t*)(a + 0x32) = (int16_t)((*(int32_t*)(p + 0x20) - G(int32_t, 0x4648a8)) / ch);
        }
        *(int16_t*)a = 0;
        if (r.chance(40)) {
            *(int16_t*)(a + 2) = (int16_t)r.range(0, 1);
            *(int16_t*)(a + 4) = (int16_t)world_col(r);
            *(int16_t*)(a + 6) = (int16_t)world_row(r);
            *(int16_t*)(a + 8) = (int16_t)(r.chance(50) ? 0 : r.range(1, 2000));
        }
        const uint32_t mspf = (uint32_t)G(int32_t, 0x46494c);
        if (r.chance(40)) {
            *(int16_t*)(a + 0xa) = (int16_t)r.range(0, 1);
            *(uint32_t*)(a + 0xc) = r.chance(50) ? 10 * mspf + r.range(-20, 20) : (uint32_t)r.range(0, 2000);
            *(uint32_t*)(a + 0x10) = r.chance(70) ? you_p(r.range(0, 9)) : 0;
        }
        if (r.chance(40)) {
            *(int16_t*)(a + 0x18) = (int16_t)r.range(0, 1);
            *(uint32_t*)(a + 0x1c) = r.chance(50) ? 10 * mspf + r.range(-20, 20) : (uint32_t)r.range(0, 2000);
            const uint32_t g = G(uint32_t, 0x462214);
            const int32_t np = G(int32_t, 0x462218);
            *(uint32_t*)(a + 0x20) = g && np > 0 && r.chance(70) ? g + 0x98 * (uint32_t)r.range(0, np - 1) : 0;
        }
        if (r.chance(40)) *(int16_t*)(a + 0x34) = (int16_t)r.range(0, 12);
        if (r.chance(30)) *(int16_t*)(a + 0x3a) = (int16_t)r.range(-1, 4);
        if (r.chance(30)) { *(int16_t*)(a + 0x3c) = (int16_t)world_col(r); *(int16_t*)(a + 0x3e) = (int16_t)world_row(r); }
        if (r.chance(30)) *(int16_t*)(a + 0x40) = (int16_t)r.range(0, 7);
    }
    int32_t* inf = (int32_t*)G(uint32_t, 0x4621f4);           // danger round the AI: none, or some
    const int32_t w = world_w(), h = world_h();
    if (inf && w > 0 && h > 0 && w * h <= 400 && r.chance(50)) {
        const int mode = r.range(0, 4);                       // 0 none, 1 one level everywhere, else scattered
        const int32_t level = r.range(1, 1000);
        for (int i = 0; i < w * h; i++) inf[i] = mode == 0 ? 0 : mode == 1 ? level : (r.chance(30) ? r.range(1, 1000) : 0);
    }
    if (r.chance(30)) G(int32_t, 0x45ed74) = G(int32_t, 0x464994);   // (the obstacle grid built this frame or not)
    uint8_t* al = (uint8_t*)G(uint32_t, 0x45e020);
    const int32_t cw = G(int32_t, 0x4648a4), ch = G(int32_t, 0x4648a0);
    if (al && w > 0 && h > 0)
        for (int k = r.chance(50) ? r.range(1, 4) : 0; k > 0; k--) {
            ai_plant_alien(r, al + 0x98 * r.range(0, 99));
        }
}
static void make_ai_p(Rng& r, FuzzCase& c) {                // (the AI's player; a direction / number)
    ai_setup(r, c);
    c.args = {ai_player(), (uint32_t)r.range(0, 3), r.next(), r.next(), c.stack};
}
static void make_ai_think(Rng& r, FuzzCase& c) {            // ai_think (index, player)
    ai_setup(r, c);
    c.args = {(uint32_t)g_ai_k, ai_player(), r.next(), r.next(), c.stack};
}
static void make_ai_cell(Rng& r, FuzzCase& c) {             // (col, row, a value)
    ai_setup(r, c);
    c.args = {(uint32_t)world_col(r), (uint32_t)world_row(r), (uint32_t)r.range(0, 1), r.next(), c.stack};
}
static void make_ai_search(Rng& r, FuzzCase& c) {           // the three searches: (sx, sy, a / max_rounds, ...; stack)
    ai_setup(r, c);
    const uint8_t* p = (const uint8_t*)ai_player();
    const int32_t cw = G(int32_t, 0x4648a4), ch = G(int32_t, 0x4648a0);
    int32_t sx = world_col(r), sy = world_row(r);
    if (r.chance(60) && cw > 0 && ch > 0) {
        sx = (*(const int32_t*)(p + 0x1c) - G(int32_t, 0x464898)) / cw;
        sy = (*(const int32_t*)(p + 0x20) - G(int32_t, 0x4648a8)) / ch;
    }
    const int32_t rounds = r.chance(80) ? r.range(0, 8) : r.range(9, 20);
    for (int i = 0; i < 4; i++) c.stack[i] = r.chance(85) ? (uint32_t)c.buffer(4, "out") : 0u;
    c.args = {(uint32_t)sx, (uint32_t)sy, (uint32_t)(r.chance(80) ? world_col(r) : sx), r.chance(80) ? (uint32_t)world_row(r) : (uint32_t)sy, c.stack};
    c.args.ebx = (uint32_t)(r.chance(80) ? world_col(r) : sx);
    c.args.ecx = (uint32_t)(r.chance(80) ? world_row(r) : sy);
    c.stack[0] = (uint32_t)rounds;
}
static void make_ai_search_safe(Rng& r, FuzzCase& c) {      // find_safe_cell / find_powerup: (sx, sy, rounds, &dir; ...)
    make_ai_search(r, c);
    c.args.ebx = c.stack[0];
    c.args.ecx = r.chance(85) ? (uint32_t)c.buffer(4, "dir") : 0u;
    c.stack[0] = r.chance(85) ? (uint32_t)c.buffer(4, "out0") : 0u;
}
static void make_ai_none(Rng& r, FuzzCase& c) {             // no arguments
    ai_setup(r, c);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_ai_alien(Rng& r, FuzzCase& c) {            // aliens_update_one (an alien), aliens_cell_passable
    ai_setup(r, c);
    const uint32_t al = G(uint32_t, 0x45e020);
    uint32_t a = al ? al + 0x98 * (uint32_t)r.range(0, 99) : 0;
    if (a && r.chance(90)) ai_plant_alien(r, (uint8_t*)a);  // planted (else whatever the record holds)
    if (a) G(int32_t, 0x45e01c) = *(int32_t*)(a + 4);
    c.args = {a, r.next(), r.next(), r.next(), c.stack};
}
static void make_ai_alien_cell(Rng& r, FuzzCase& c) {       // aliens_cell_passable (col, row)
    ai_setup(r, c);
    G(int32_t, 0x45e01c) = r.range(1, 2);
    c.args = {(uint32_t)world_col(r), (uint32_t)world_row(r), r.next(), r.next(), c.stack};
}
static void make_ai_spawn(Rng& r, FuzzCase& c) {            // aliens_spawn_rovers / _ghosts (count, speed)
    ai_setup(r, c);
    c.args = {(uint32_t)r.range(0, 6), (uint32_t)r.range(50, 300), r.next(), r.next(), c.stack};
}

// ---- 2.5e: the frame and the flow in a snapshot ------------------------------------------------------------------
// The AI worlds, then a campaign sometimes in progress (a made-up stage table: rovers, ghosts, AIs), the stage's
// clear timer around its limit with or without aliens, the closing-in walls part-way (ring, corner, direction, the
// last close a few periods behind "now"), the regrowth clock due or not, the roulette's result, pause, the session
// statistics. The modal ones (arena_play, match_start, roulette_run, the campaign pickers, ...) are left to the
// sessions.
static void flow_setup(Rng& r, FuzzCase& c) {
    ai_setup(r, c);
    if (r.chance(50)) {                                       // a campaign in progress
        const int n = r.range(1, 4);
        uint8_t* t = c.buffer(0x70 * n, "the stage table");
        for (int i = 0; i < n; i++) {
            uint8_t* s = t + 0x70 * i;
            *(int32_t*)(s + 0x34) = r.range(-1, 3);
            *(int32_t*)(s + 0x58) = r.range(0, 3); *(int32_t*)(s + 0x5c) = r.range(100, 500);
            *(int32_t*)(s + 0x60) = r.range(0, 3); *(int32_t*)(s + 0x64) = r.range(100, 500);
            *(int32_t*)(s + 0x68) = r.chance(80) ? r.range(0, 3) : r.range(4, 12);
        }
        G(uint32_t, 0x45e010) = (uint32_t)t;
        G(int32_t, 0x45e014) = n;
        G(int32_t, 0x4648b0) = r.range(0, n - 1);             // (past the table it reads garbage counts)
        G(int32_t, 0x46489c) = 1;
    } else if (r.chance(50)) G(int32_t, 0x46489c) = 0;
    const int32_t mspf = G(int32_t, 0x46494c);
    const int32_t v19 = (int32_t)fuzz_original_at(0x412135, 0x19, 0, 0, 0, "value_get");
    if (r.chance(50)) {
        const int32_t lim = 2 * v19 * mspf;
        G(int32_t, 0x4646c0) = r.chance(80) ? lim - G(int32_t, 0x464958) + r.range(-2, 2) : (int32_t)(0x80000000u + r.range(0, 3));
    }
    if (r.chance(50)) G(int32_t, 0x464820) = r.range(0, 2);
    const uint32_t now0 = fuzz_original_at(0x43acf8, 0, 0, 0, 0, "gnw_get_time");
    // the fake clock steps on each read (test/fuzz.cpp): the target's first read, or its second
    const uint32_t now1 = now0 + 1 + (now0 * 2654435761u >> 27), now2 = now1 + 1 + (now1 * 2654435761u >> 27);
    const uint32_t now = r.chance(50) ? now1 : now2;
    const int32_t w = world_w(), h = world_h();
    if (r.chance(60) && w > 2 && h > 2) {                     // the walls part-way
        const int32_t depth = G(int32_t, 0x464974) > 0 ? G(int32_t, 0x464974) : 1;
        int32_t* e = (int32_t*)0x462230;
        e[4] = r.range(0, 2 * depth);
        static const int corner[] = {0, 1, 2, 3};
        e[2] = r.chance(90) ? corner[r.range(0, 3)] : r.range(4, 5);
        e[0] = r.chance(50) ? r.range(0, w - 1) : (r.chance(50) ? e[4] : w - 1 - e[4]);
        e[1] = r.chance(50) ? r.range(0, h - 1) : (r.chance(50) ? e[4] : h - 1 - e[4]);
        e[3] = (int32_t)(now - 250 * r.range(-1, 5) - (r.chance(40) ? 0 : r.range(1, 30)));
        e[5] = r.range(0, 2);
        G(int32_t, 0x45be9c) = r.range(0, 1);
        G(int32_t, 0x464940) = r.range(0, 1);
        if (r.chance(50)) {                                   // the clock inside the closing window
            int32_t* clk = (int32_t*)0x4601a0;
            const int32_t v65 = (int32_t)fuzz_original_at(0x412135, 0x65, 0, 0, 0, "value_get");
            clk[2] = 600; clk[3] = 600000; clk[1] = v65 - r.range(-2, 8);
            clk[6] = (600 - clk[1]) * 1000; clk[5] = 0;
        }
        if (r.chance(50)) {                                   // something on the next cell
            const int32_t cx = e[0], cy = e[1];
            if (cx >= 0 && cx < w && cy >= 0 && cy < h) {
                uint8_t* p = (uint8_t*)you_p(r.range(0, 9));
                *(int32_t*)(p + 0x1c) = G(int32_t, 0x464898) + G(int32_t, 0x4648a4) / 2 + cx * G(int32_t, 0x4648a4);
                *(int32_t*)(p + 0x20) = G(int32_t, 0x4648a8) + G(int32_t, 0x4648a0) - 1 + cy * G(int32_t, 0x4648a0);
                *(int32_t*)p = 1; *(int32_t*)(p + 8) = 0;
                if (r.chance(50)) *(int16_t*)(p + 0x66) = (int16_t)r.range(1, 500);
                if (r.chance(30)) *(uint8_t*)(p + 0x10) = 4;           // a network player (never killed here)
                if (r.chance(50)) {                                    // and a bomb
                    uint8_t* b = (uint8_t*)bomb_pick(r);
                    *(int32_t*)b = 1; *(int16_t*)(b + 0x2e) = 0;
                    memcpy(b + 0x1c, p + 0x1c, 8);
                }
            }
        }
    }
    if (r.chance(50)) {                                       // the regrowth clock: due or not, or exactly at it
        const uint32_t secs = fuzz_original_at(0x412135, 0x154 + G(int32_t, 0x46499c), 0, 0, 0, "value_get");
        G(uint32_t, 0x464978) = r.chance(40) ? now - secs * 1000 + (uint32_t)r.range(-1, 1) : now - (uint32_t)r.range(0, 40000);
    }
    if (r.chance(20)) ((int32_t*)0x4601a0)[1] = r.range(0, 2);   // the clock's last seconds
    if (r.chance(30)) G(int32_t, 0x45e02c) = r.range(-1, 14);
    if (r.chance(30)) G(int32_t, 0x4646ac) = r.range(0, 1);
    if (r.chance(30)) for (int i = 0; i < 100; i++) ((int32_t*)0x46429c)[i] = r.chance(70) ? r.range(0, 50) : (int32_t)r.next();
}
static void make_flow(Rng& r, FuzzCase& c) {                // (a value, unused for most)
    flow_setup(r, c);
    c.args = {(uint32_t)r.range(0, 1), r.next(), r.next(), r.next(), c.stack};
}
static void make_flow_hex(Rng& r, FuzzCase& c) {            // debug_hex_dump (data, len)
    flow_setup(r, c);
    G(uint32_t, 0x45c5a4) = 0;                                // (no print hook: the text stays in its buffer)
    static const int lens[] = {0, 1, 15, 16, 17, 33, 64};
    const int n = lens[r.range(0, 6)];
    uint8_t* d = c.buffer(n + 1, "data", false);
    for (int i = 0; i < n; i++) d[i] = (uint8_t)(r.chance(20) ? (r.chance(50) ? 0x0a : 0x0d) : r.next());
    c.args = {(uint32_t)d, (uint32_t)n, r.next(), r.next(), c.stack};
}
static void make_flow_slot(Rng& r, FuzzCase& c) {           // roulette_slot_x / _y (pos): x87, the game's control word
    flow_setup(r, c);
    static const uint32_t pcs[] = {0, 2, 3, 3};
    c.x87.cw = 0x40 | 0x3f | pcs[r.range(0, 3)] << 8;
    c.x87.nst = 0;
    uint32_t* regs = &c.x87.eax;
    for (int i = 0; i < 7; i++) regs[i] = r.next();
    c.x87.eax = (uint32_t)(r.chance(90) ? r.range(0, 120) : r.range(-20, 1000));
}

// ---- 2.6: the menus' pieces a snapshot can reach ------------------------------------------------------------------
// The modal screens (menus, option screens, dialogs, the editor's loops) are the sessions'; here the helpers they
// draw and compute with, in the flow worlds: the key queue, data paths, the progress window, the debug set-up,
// the blinking cursor, the watermark, the field preview, the play-time ladder, the saved settings, the cfg.ini
// lines (planted: loaded), the editor's grid and tiles.
static void menu_setup(Rng& r, FuzzCase& c) {
    flow_setup(r, c);
    if (r.chance(50)) G(int32_t, 0x46019c) = r.chance(90) ? r.range(0, 10) : r.range(-1, 12);
    if (r.chance(50)) G(int32_t, 0x4604e8) = r.range(0, 4);
    if (r.chance(50)) G(int32_t, 0x45bcc0) = -1;              // (no progress window: it makes one)
    G(uint32_t, 0x46055d) = r.chance(50) ? 0xffffffffu : 0;    // the cursor's next blink (0: now, which reads time)
    if (r.chance(50)) G(int32_t, 0x460559) = r.range(0, 6);
    G(int32_t, 0x45b7b8) = 0;                                 // the editor's field (-1 never ends a lookup)
    if (r.chance(50)) G(int32_t, 0x45e0b8) = r.range(-1, 9);
    int32_t* clk = (int32_t*)0x4601a0;
    if (r.chance(50)) { static const int32_t pt[] = {60, 90, 120, 150, 180, 240, 300, 600, 1001, 45, 0, -30}; clk[2] = pt[r.range(0, 11)]; }
    // cfg.ini as read: a few lines (keys with '=' values), loaded
    G(int32_t, 0x460c04) = 1;
    const int n = r.range(0, 6);
    static const char* const lines[] = {"hdhome=c:\\bm\\", "cdhome=d:\\", "debug=2", "net=1", "modem=COM2", "sound=on",
                                        "hdhomex=no", "deb=1"};
    char (*cl)[0x64] = (char(*)[0x64])0x460cd4;
    for (int i = 0; i < n; i++) strcpy(cl[i], lines[r.range(0, 7)]);
    G(int32_t, 0x460c08) = n;
    G(char, 0x460c70) = (char)(r.chance(50) ? 0 : '~');
    G(char, 0x460c0c) = (char)(r.chance(50) ? ' ' : '_');
    if (r.chance(30)) {                                       // the watermark text (empty in retail)
        G(int32_t, 0x464af8) = r.range(0, 1);
        G(char, 0x45bf06) = (char)(r.chance(50) ? 0 : 'z');
        G(char, 0x45bf07) = 0;
    }
    if (r.chance(50)) G(int32_t, 0x464994) = r.range(0, 0x100);
}
static void make_menu(Rng& r, FuzzCase& c) {                // (a small number)
    menu_setup(r, c);
    c.args = {(uint32_t)r.range(-5, 120), (uint32_t)r.range(0, 639), (uint32_t)r.range(0, 479), r.next(), c.stack};
}
static void make_menu_key(Rng& r, FuzzCase& c) {            // menu_queue_key (a key)
    menu_setup(r, c);
    c.args = {(uint32_t)(r.chance(80) ? r.range(0, 0x150) : -1), r.next(), r.next(), r.next(), c.stack};
}
static void make_menu_path(Rng& r, FuzzCase& c) {           // misc_data_path (a file name)
    menu_setup(r, c);
    static const char* const names[] = {"field3.plt", "glue2.pcx", "bwalk.ani", "xx.ali", "kick.but", "tunes.res",
                                        "crouton.cam", "4corners.sch", "readme", "a.b.ani", "long.abcdefghij",
                                        "sub\\file.ani", "*.SCH", "music.hds", "music.cds", "UPPER.ANI", ""};
    char* s = (char*)c.buffer(64, "name", false);
    strcpy(s, names[r.range(0, 16)]);
    c.args = {(uint32_t)s, r.next(), r.next(), r.next(), c.stack};
}
static void make_menu_title(Rng& r, FuzzCase& c) {          // misc_progress_title (a title)
    menu_setup(r, c);
    char* s = (char*)c.buffer(0x70, "title", false);
    const int n = r.chance(90) ? r.range(0, 40) : r.range(90, 99);
    for (int i = 0; i < n; i++) s[i] = (char)r.range('a', 'z');
    s[n] = 0;
    c.args = {(uint32_t)s, r.next(), r.next(), r.next(), c.stack};
}
static void make_menu_debug(Rng& r, FuzzCase& c) {          // misc_debug_init: the cfg "debug" setting
    menu_setup(r, c);
    static const char* const s[] = {"0", "1", "2", "9", "", "2x"};
    strcpy((char*)0x464a04, s[r.range(0, 5)]);
    G(int32_t, 0x45bcd4) = r.range(0, 1);
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_menu_cfg(Rng& r, FuzzCase& c) {            // cfg_get_info (key, out)
    menu_setup(r, c);
    static const char* const keys[] = {"hdhome", "cdhome", "debug", "net", "modem", "missing", "hd", ""};
    char* k = (char*)c.buffer(16, "key", false);
    strcpy(k, keys[r.range(0, 7)]);
    c.args = {r.chance(90) ? (uint32_t)k : 0u, r.chance(85) ? (uint32_t)c.buffer(0x64, "out") : 0u, r.next(), r.next(), c.stack};
}
static void make_menu_tile(Rng& r, FuzzCase& c) {           // editor_tile_frame (a type 0..2)
    menu_setup(r, c);
    c.args = {(uint32_t)r.range(0, 2), r.next(), r.next(), r.next(), c.stack};
}

// ---- 2.8a: GNW's platform layer -- the pieces that run without Windows -------------------------------------------
// The key table, the mask shift, the 16-bit palette paths, and the show-rects against a fake DirectDraw surface /
// palette: COM objects whose methods log their calls (a compared log) and answer from the case's script -- Lock
// fills the descriptor with a canvas and its pitch, or says the surface is lost (a bounded number of times),
// Restore succeeds or fails, GetEntries fills the entries or fails. The rest of the layer (window, devices,
// message pump) is checked by the sessions.
static uint32_t g_dd_log[64];                                  // {method, arg, arg} per call
static struct DdScript {
    int lost, restore_fail, lock_err, get_fail;                // Lock: `lost` times SURFACELOST, then lock_err (0 ok)
    uint32_t canvas; int32_t pitch;
    uint8_t ent[1024];                                        // GetEntries' answer
    int n_log;
} g_dd;
static void dd_note(uint32_t m, uint32_t a, uint32_t b) {
    if (g_dd.n_log < 21) { g_dd_log[g_dd.n_log * 3] = m; g_dd_log[g_dd.n_log * 3 + 1] = a; g_dd_log[g_dd.n_log * 3 + 2] = b; }
    g_dd.n_log++;
}
static HRESULT __stdcall dd_release(void*) { dd_note(1, 0, 0); return 0; }
static HRESULT __stdcall dd_lock(void*, RECT* rc, uint8_t* desc, uint32_t flags, HANDLE ev) {
    dd_note(2, (uint32_t)rc, flags | ((uint32_t)ev << 8));
    if (g_dd.lost > 0) { g_dd.lost--; return (HRESULT)0x887601c2; }
    if (g_dd.lock_err) return (HRESULT)g_dd.lock_err;
    *(uint32_t*)(desc + 0x24) = g_dd.canvas;
    *(int32_t*)(desc + 0x10) = g_dd.pitch;
    return 0;
}
static HRESULT __stdcall dd_unlock(void*, void* p) { dd_note(3, (uint32_t)p, 0); return 0; }
static HRESULT __stdcall dd_restore(void*) { dd_note(4, 0, 0); return g_dd.restore_fail ? (HRESULT)0x88760096 : 0; }
static HRESULT __stdcall dd_get_entries(void*, uint32_t flags, uint32_t start, uint32_t n, uint8_t* ent) {
    dd_note(5, flags, start | (n << 16));
    if (g_dd.get_fail) return (HRESULT)0x88760096;
    if (ent && n <= 256) memcpy(ent, g_dd.ent, n * 4);
    return 0;
}
static HRESULT __stdcall dd_set_entries(void*, uint32_t flags, uint32_t start, uint32_t n, uint8_t* ent) {
    uint32_t sum = 0;
    for (uint32_t k = 0; ent && k < n * 4 && k < 1024; k++) sum = sum * 31 + ent[k];
    dd_note(6, flags, start | (n << 16));
    dd_note(7, sum, 0);
    return 0;
}
static void* g_dd_surface_vt[0x90 / 4], *g_dd_palette_vt[0x20 / 4];
static void* g_dd_surface_obj[1] = {g_dd_surface_vt}, *g_dd_palette_obj[1] = {g_dd_palette_vt};
static void dd_fakes(Rng& r, FuzzCase& c) {
    g_dd_surface_vt[0x08 / 4] = (void*)dd_release;
    g_dd_surface_vt[0x64 / 4] = (void*)dd_lock;
    g_dd_surface_vt[0x6c / 4] = (void*)dd_restore;
    g_dd_surface_vt[0x80 / 4] = (void*)dd_unlock;
    g_dd_palette_vt[0x08 / 4] = (void*)dd_release;
    g_dd_palette_vt[0x10 / 4] = (void*)dd_get_entries;
    g_dd_palette_vt[0x18 / 4] = (void*)dd_set_entries;
    memset(g_dd_log, 0, sizeof g_dd_log);
    memset(&g_dd, 0, sizeof g_dd);
    g_dd.lost = r.chance(80) ? 0 : r.range(1, 3);
    g_dd.restore_fail = r.chance(10);
    g_dd.lock_err = r.chance(90) ? 0 : (r.chance(50) ? 0x88760096 : 1);   // an error, or S_FALSE-like 1
    g_dd.get_fail = r.chance(10);
    for (int k = 0; k < 1024; k++) g_dd.ent[k] = (uint8_t)r.next();
    c.regions.push_back({g_dd_log, sizeof g_dd_log});
    c.region_names.push_back("the DirectDraw calls");
    c.regions.push_back({&g_dd, sizeof g_dd});
    c.region_names.push_back("the DirectDraw script");
    G(uint32_t, 0x45c4b4) = (uint32_t)g_dd_surface_obj;       // gnw_dd_surface, _surface2
    G(uint32_t, 0x45c4b8) = (uint32_t)g_dd_surface_obj;
    // the three originals gnw_stub_platform turns into `ret` (other setups): their first byte back (push ebx)
    *(uint8_t*)0x443608 = 0x53; *(uint8_t*)0x44372c = 0x53; *(uint8_t*)0x44495c = 0x53;
}
static void make_plat_keys(Rng& r, FuzzCase& c) {              // gnw_build_normalized_keys: any layout, old table
    G(uint32_t, 0x4a2ca4) = r.chance(80) ? (uint32_t)r.range(-1, 7) : r.next();
    for (int k = 0; k < 256; k++) G(uint8_t, 0x4a2cb0 + k) = (uint8_t)r.next();
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}
static void make_plat_mask(Rng& r, FuzzCase& c) {              // a bit mask: none, one bit, runs, all, random
    uint32_t m;
    switch (r.range(0, 4)) {
    case 0: m = 0; break;
    case 1: m = 1u << r.range(0, 31); break;
    case 2: { const int lo = r.range(0, 31), n = r.range(1, 32 - lo); m = (uint32_t)(((1ull << n) - 1) << lo); break; }
    case 3: m = r.chance(50) ? 0xffffffffu : 0x80000000u; break;
    default: m = r.next();
    }
    c.args = {m, r.next(), r.next(), r.next(), c.stack};
}
static void make_plat_any(Rng& r, FuzzCase& c) { c.args = {r.next(), r.next(), r.next(), r.next(), c.stack}; }
static void plat_masks(Rng& r) {                               // 16-bit masks and shifts, some wild
    static const uint32_t masks[3][2] = {{0x7c00, 0xf800}, {0x3e0, 0x7e0}, {0x1f, 0x1f}};
    const int fmt = r.range(0, 1);
    G(uint32_t, 0x4a3bf8) = r.chance(90) ? masks[0][fmt] : r.next();   // red, green, blue masks
    G(uint32_t, 0x4a3bf4) = r.chance(90) ? masks[1][fmt] : r.next();
    G(uint32_t, 0x4a3bf0) = r.chance(90) ? masks[2][fmt] : r.next();
    for (uint32_t a : {0x4a3bfcu, 0x4a3c00u, 0x4a3c04u}) G(int32_t, a) = r.chance(80) ? r.range(-8, 8) : r.range(-40, 40);
    for (int k = 0; k < 256; k++) G(uint16_t, 0x4a39e0 + 2 * k) = (uint16_t)r.next();
}
static void make_plat_palette(Rng& r, FuzzCase& c) {           // gnw_dd_set / get_palette: 16-bit, or a fake palette
    win_setup(r, c);                                           // (16-bit set_palette refreshes every window)
    dd_fakes(r, c);
    plat_masks(r);
    G(uint32_t, 0x45c4bc) = r.chance(50) ? 0 : (uint32_t)g_dd_palette_obj;   // gnw_dd_palette
    G(uint32_t, 0x45c4c4) = 0;                                 // the update callback (its setter is dead)
    uint8_t* pal = c.buffer(768, "palette");
    for (int k = 0; k < 768; k++) pal[k] = (uint8_t)(r.chance(90) ? r.range(0, 63) : r.next());
    c.args = {(uint32_t)pal, r.next(), r.next(), r.next(), c.stack};
}
static void make_plat_rect(Rng& r, FuzzCase& c) {              // the show-rects: (src, pitch, -, sx, sy, w, h, dx, dy[, key])
    dd_fakes(r, c);
    plat_masks(r);
    G(int32_t, 0x45c4e0) = r.chance(90) ? 1 : 0;               // gnw_program_active
    const int sw = r.range(1, 48), sh = r.range(1, 40), sp = sw + (r.chance(50) ? 0 : r.range(1, 8));
    uint8_t* src = c.buffer((uint32_t)(sp * sh), "source");
    for (int k = 0; k < sp * sh; k++) src[k] = (uint8_t)(r.chance(60) ? r.range(0, 3) : r.next());
    const int sx = r.range(0, sw - 1), sy = r.range(0, sh - 1);
    const int w = r.chance(5) ? 0 : r.range(1, sw - sx), h = r.chance(5) ? 0 : r.range(1, sh - sy);
    const int cw = 64, chh = 48, bpp = 2;                      // the canvas: room for either depth
    g_dd.pitch = cw * bpp + (r.chance(50) ? 0 : 2 * r.range(1, 8));
    uint8_t* canvas = c.buffer((uint32_t)(g_dd.pitch * chh), "the surface");
    for (int k = 0; k < g_dd.pitch * chh; k++) canvas[k] = (uint8_t)r.next();
    g_dd.canvas = (uint32_t)canvas;
    const int dx = r.range(0, cw - w), dy = r.range(0, chh - h);
    const uint32_t a[10] = {(uint32_t)src, (uint32_t)sp, r.next(), (uint32_t)sx, (uint32_t)sy, (uint32_t)w, (uint32_t)h,
                            (uint32_t)dx, (uint32_t)dy, r.chance(70) ? (uint32_t)r.range(0, 3) : r.next()};
    for (int k = 0; k < 10; k++) c.stack[k] = a[k];
    // (h counts down in its own argument slot: the original's is a copy on the real stack, the rewrite's the
    // case's array -- not compared here; the shadow footprint covers it in the game)
    c.args = {r.next(), r.next(), r.next(), r.next(), c.stack};
}

// ---- 2.8a: the installer (dead code: nothing calls install_main) ---------------------------------------------------
// A GNW window, not a console: it draws through GNW (run for real on win_setup's windows) and reaches the outside
// world through a few calls, stubbed here. Each stub writes a line to a compared log -- the call, its arguments (the
// strings, not their stack addresses) -- and answers from the case's script: the files cfg.ini opens as (by mode),
// the keys, the directory typed, yes or no, the picture's size. exit() and running out of keys end the case as a
// finish (fuzz_end_case), so every path compares to its end.
static char g_inst_log[0x3000];
static struct InstScript {
    int open_rt, open_ab, open_wt;                             // fopen(cfg.ini, mode) succeeds?
    uint32_t keys[12]; int n_keys, next_key;
    char dir[0x40]; int get_str_ret;
    int yes_no[4], next_yes_no;
    int pic_w, pic_h; uint32_t pic;
    int log_len;                                               // (restored with it between the sides)
} g_inst;
#define g_inst_len g_inst.log_len
static void inst_note(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int room = (int)sizeof g_inst_log - g_inst_len - 1;
    if (room > 0) {
        const int n = _vsnprintf(g_inst_log + g_inst_len, (size_t)room, fmt, ap);
        g_inst_len += n < 0 ? room : n;
    }
    va_end(ap);
}
static const char* inst_str(uint32_t p) {                   // a string argument, safely
    static char s[4][0x110];
    static int k;
    char* o = s[k++ & 3];
    if (!p) return "(null)";
    __try { strncpy(o, (const char*)p, 0x100); o[0x100] = 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { strcpy(o, "(bad)"); }
    return o;
}
enum { IS_SYSTEM, IS_CHDIR, IS_EXIT, IS_FOPEN, IS_FCLOSE, IS_FFLUSH, IS_PRINTF, IS_FPRINTF, IS_KEY, IS_GET_STR, IS_YES_NO,
       IS_VIEWER, IS_DELAY, IS_PIC, IS_WIN_INIT, IS_WIN_EXIT, IS_CFG_INFO };
static const uint32_t k_inst_file = 0x0f11e000;             // (the FILE pointers handed out: tokens, never used)
// r = {eax, edx, ebx, ecx}; s = the caller's stack arguments (s[0] the first)
static uint32_t __cdecl inst_call(int id, uint32_t* r, uint32_t* s) {
    char out[0x200];
    switch (id) {
    case IS_SYSTEM: inst_note("system(%s)\n", inst_str(r[0])); return 0;
    case IS_CHDIR: inst_note("chdir(%s)\n", inst_str(r[0])); return 0;
    case IS_EXIT: inst_note("exit(%d)\n", (int)r[0]); fuzz_end_case();
    case IS_FOPEN: {
        const char* mode = inst_str(r[1]);
        const int ok = mode[0] == 'r' ? g_inst.open_rt : mode[0] == 'a' ? g_inst.open_ab : g_inst.open_wt;
        inst_note("fopen(%s, %s) -> %d\n", inst_str(r[0]), mode, ok);
        return ok ? k_inst_file + (uint32_t)mode[0] : 0;
    }
    case IS_FCLOSE: inst_note("fclose(%x)\n", r[0]); return 0;
    case IS_FFLUSH: inst_note("fflush(%x)\n", r[0]); return 0;
    case IS_PRINTF:
        _vsnprintf(out, sizeof out - 1, inst_str(s[0]), (va_list)(s + 1)); out[sizeof out - 1] = 0;
        inst_note("printf[%s]\n", out); return 0;
    case IS_FPRINTF:
        _vsnprintf(out, sizeof out - 1, inst_str(s[1]), (va_list)(s + 2)); out[sizeof out - 1] = 0;
        inst_note("fprintf(%x)[%s]\n", s[0], out); return 0;
    case IS_KEY:
        if (g_inst.next_key >= g_inst.n_keys) { inst_note("(no more keys)\n"); fuzz_end_case(); }
        inst_note("key %x\n", g_inst.keys[g_inst.next_key]);
        return g_inst.keys[g_inst.next_key++];
    case IS_GET_STR:                                        // (buf, max, x, y; colour)
        inst_note("get_str(%s, %d, %d, %d; %x) -> %d\n", inst_str(r[0]), (int)r[1], (int)r[2], (int)r[3], s[0], g_inst.get_str_ret);
        if (g_inst.get_str_ret == 0 && r[0] && (int)r[1] > 0) {
            strncpy((char*)r[0], g_inst.dir, (size_t)r[1] - 1);
            ((char*)r[0])[r[1] - 1] = 0;
        }
        return (uint32_t)g_inst.get_str_ret;
    case IS_YES_NO: {
        const int a = g_inst.yes_no[g_inst.next_yes_no++ & 3];
        inst_note("yes_no(%s, %d, %d, %d) -> %d\n", inst_str(r[0]), (int)r[1], (int)r[2], (int)r[3], a);
        return (uint32_t)a;
    }
    case IS_VIEWER: inst_note("text_viewer(%s)\n", inst_str(r[0])); return 0;
    case IS_DELAY: inst_note("delay(%d)\n", (int)r[0]); return r[0];
    case IS_PIC:
        inst_note("datafile_read(%s)\n", inst_str(r[0]));
        if (r[1]) *(int32_t*)r[1] = g_inst.pic_w;
        if (r[2]) *(int32_t*)r[2] = g_inst.pic_h;
        return g_inst.pic;
    case IS_WIN_INIT: inst_note("win_init(%x, %x, %x)\n", r[0], r[1], r[2]); return 0;
    case IS_WIN_EXIT: inst_note("win_exit(%x)\n", r[0]); return 0;
    case IS_CFG_INFO: inst_note("cfg_get_info(%x, %x)\n", r[0], r[1]); return 0;
    }
    return 0;
}
// A Watcom-convention stub: every register kept but EAX (the answer); `pops` bytes of stack arguments popped
#define INST_STUB(fn, id, pops)                                                                                 \
    static __declspec(naked) void fn() {                                                                     \
        __asm push ecx __asm push ebx __asm push edx __asm push eax                                          \
        __asm mov eax, esp __asm lea edx, [esp + 20]                                                          \
        __asm push edx __asm push eax __asm push id __asm call inst_call __asm add esp, 12                   \
        __asm add esp, 4 __asm pop edx __asm pop ebx __asm pop ecx                                           \
        __asm ret pops                                                                                        \
    }
INST_STUB(inst_system, IS_SYSTEM, 0)
INST_STUB(inst_chdir, IS_CHDIR, 0)
INST_STUB(inst_exit, IS_EXIT, 0)
INST_STUB(inst_fopen, IS_FOPEN, 0)
INST_STUB(inst_fclose, IS_FCLOSE, 0)
INST_STUB(inst_fflush, IS_FFLUSH, 0)
INST_STUB(inst_printf, IS_PRINTF, 0)
INST_STUB(inst_fprintf, IS_FPRINTF, 0)
INST_STUB(inst_key, IS_KEY, 0)
INST_STUB(inst_get_str, IS_GET_STR, 4)
INST_STUB(inst_yes_no, IS_YES_NO, 0)
INST_STUB(inst_viewer, IS_VIEWER, 0)
INST_STUB(inst_delay, IS_DELAY, 0)
INST_STUB(inst_pic, IS_PIC, 0)
INST_STUB(inst_win_init, IS_WIN_INIT, 0)
INST_STUB(inst_win_exit, IS_WIN_EXIT, 0)
INST_STUB(inst_cfg_info, IS_CFG_INFO, 0)
static void inst_setup(Rng& r, FuzzCase& c) {
    win_setup(r, c);
    memset(g_inst_log, 0, sizeof g_inst_log);
    memset(&g_inst, 0, sizeof g_inst);
    c.regions.push_back({g_inst_log, sizeof g_inst_log});
    c.region_names.push_back("the outside calls");
    G(int32_t, 0x460bf0) = g_n_wins ? g_win_ids[r.range(0, g_n_wins - 1)] : 1;   // install_win: a live window
}
static uint32_t inst_text(Rng& r, FuzzCase& c, const char* name, int max) {   // text with \n \r \t, some empty
    char* s = (char*)c.buffer((uint32_t)max + 1, name);
    const int n = r.chance(10) ? 0 : r.range(1, max);
    static const char pick[] = "abcXYZ 019.:\\\n\n\r\t";
    for (int k = 0; k < n; k++) s[k] = pick[r.range(0, (int)sizeof pick - 2)];
    s[n] = 0;
    return (uint32_t)s;
}
static void make_install_set(Rng& r, FuzzCase& c) {           // the cursor / colour / window setters and getters
    inst_setup(r, c);
    c.regions.push_back({&g_inst, sizeof g_inst});
    c.region_names.push_back("the log length");
    G(int32_t, 0x45bd46) = r.range(-10, 300);                 // home x, y
    G(int32_t, 0x45bd4a) = r.range(-10, 200);
    G(int32_t, 0x460bf4) = r.range(0, 255);                    // colour
    G(int32_t, 0x460bf8) = r.range(-10, 300);                  // cursor x, y
    G(int32_t, 0x460bfc) = r.range(-10, 200);
    c.args = {(uint32_t)r.range(-10, 700), (uint32_t)r.range(-10, 500), r.next(), r.next(), c.stack};
}
static void make_install_printf(Rng& r, FuzzCase& c) {        // install_printf(fmt, ...): text into the window
    make_install_set(r, c);
    char* f = (char*)inst_text(r, c, "format", 60);
    const int len = (int)strlen(f);
    int words = 1;
    if (r.chance(60) && len < 50) {                            // a %d and a %s in it
        strcat(f, r.chance(50) ? "%d" : "%s|%d");
        c.stack[words++] = inst_text(r, c, "arg", 40);
        c.stack[words++] = (uint32_t)r.range(-99999, 99999);
        if (strstr(f, "%d") && !strstr(f, "%s")) c.stack[1] = (uint32_t)r.range(-5, 5);
    }
    c.stack[0] = (uint32_t)f;
}
static void make_install_main(Rng& r, FuzzCase& c) {          // install_main(path): every path, scripted
    inst_setup(r, c);
    int32_t* scr = (int32_t*)0x4a3be0;                         // a 640x480 screen: its window and picture fit
    scr[0] = 0; scr[1] = 0; scr[2] = 639; scr[3] = 479;
    G(uint32_t, 0x45c484) = 0;                                 // (no background image of the old screen's size)
    G(uint32_t, 0x4a399c) = 0;
    g_inst.open_rt = r.chance(85);
    g_inst.open_ab = r.chance(30);
    g_inst.open_wt = r.chance(85);
    static const uint32_t keys[] = {0x2711, 0x2713, 0x0d, 0x2714, 0x13b, 0x2715, 0x1b, 'a', 0x148, 0};
    g_inst.n_keys = r.range(0, 12);
    for (int k = 0; k < g_inst.n_keys; k++) g_inst.keys[k] = keys[r.range(0, (int)(sizeof keys / 4) - 1)];
    static const char* const dirs[] = {"C:\\BOMBER", "D:\\GAMES\\AB\\", "", "\\", "E:", "C:\\A\\B\\C\\D\\E\\F"};
    strcpy(g_inst.dir, dirs[r.range(0, 5)]);
    g_inst.get_str_ret = r.chance(70) ? 0 : -1;
    for (int k = 0; k < 4; k++) g_inst.yes_no[k] = r.range(-1, 1);
    g_inst.pic_w = r.range(1, 40);
    g_inst.pic_h = r.range(1, 40);
    uint8_t* pic = c.buffer((uint32_t)(g_inst.pic_w * g_inst.pic_h), "picture");
    for (int k = 0; k < g_inst.pic_w * g_inst.pic_h; k++) pic[k] = (uint8_t)r.next();
    g_inst.pic = (uint32_t)pic;
    c.regions.push_back({&g_inst, sizeof g_inst});
    c.region_names.push_back("the script used");
    // the two path buffers (0x460c0c, 0x460c70): empty or a path
    G(uint8_t, 0x460c0c) = 0;
    if (r.chance(40)) strcpy((char*)0x460c0c, "C:\\BOMBER");
    fuzz_patch_jmp(0x452953, (const void*)inst_system);
    fuzz_patch_jmp(0x4529b3, (const void*)inst_chdir);
    fuzz_patch_jmp(0x44c98b, (const void*)inst_exit);
    fuzz_patch_jmp(0x4514fc, (const void*)inst_fopen);
    fuzz_patch_jmp(0x45172e, (const void*)inst_fclose);
    fuzz_patch_jmp(0x452943, (const void*)inst_fflush);
    fuzz_patch_jmp(0x4528a6, (const void*)inst_printf);
    fuzz_patch_jmp(0x451b3e, (const void*)inst_fprintf);
    fuzz_patch_jmp(0x4102b7, (const void*)inst_key);
    fuzz_patch_jmp(0x42e938, (const void*)inst_get_str);
    fuzz_patch_jmp(0x42ede0, (const void*)inst_yes_no);
    fuzz_patch_jmp(0x41302d, (const void*)inst_viewer);
    fuzz_patch_jmp(0x413cb0, (const void*)inst_delay);
    fuzz_patch_jmp(0x41be63, (const void*)inst_pic);
    fuzz_patch_jmp(0x43c150, (const void*)inst_win_init);
    fuzz_patch_jmp(0x43c668, (const void*)inst_win_exit);
    fuzz_patch_jmp(0x41739c, (const void*)inst_cfg_info);
    c.args = {inst_text(r, c, "path", 20), r.next(), r.next(), r.next(), c.stack};
    if (r.chance(50)) strcpy((char*)c.args.eax, r.chance(50) ? "D:\\" : "E:\\SETUP");
}

// ---- 2.7: the network code in a snapshot ---------------------------------------------------------------------------
// The menu worlds, then a network game's state: the mode (alone / client / host), our node and the host's, the
// joined clients and the games seen, the reliability node table, a little already in the packet being built; the
// snapshots' driver is the null one (local games), so a flush goes nowhere. A handler gets an incoming record
// (sender, session, a payload of small values); a builder small arguments. The five messages the game only partly
// fills (advert, join request, node list, powers, disease) carry its stack in the rest: those bytes of the message
// a builder appended are cleared on both sides before the comparison (net_lib.h's per-message masks).
static int32_t g_net_before;                                   // net1_out_len before the case
static void net_normalize() {
    if (const uint32_t tab = G(uint32_t, 0x460014))            // the resend copies (heap) of the reliable two:
        for (uint32_t k = 0; k < 500; k++) {                   // {0 x 6, len, seq, type, payload}
            uint8_t* copy = *(uint8_t**)(tab + 0x1c * k);
            if (!copy) continue;
            const int type = *(int16_t*)(copy + 0xa), n = *(int16_t*)(copy + 6);
            if (type == 0x33 && n > 0x11) copy[0xc + 0x11] = 0;
            if (type == 0x34 && n > 0x15) { copy[0xc + 0x14] = 0; copy[0xc + 0x15] = 0; }
        }
    uint8_t* out = (uint8_t*)0x45eff4;
    const int32_t len = G(int32_t, 0x460010);
    if (g_net_before < 0 || g_net_before >= len || len > 0x24e) return;
    uint8_t* m = out + 10 + g_net_before;                     // the message appended: {size, type, seq} + payload
    const int size = *(int16_t*)m, type = *(int16_t*)(m + 2);
    uint8_t* p = m + 6;
    const int n = size - 6;
    if (n <= 0 || 10 + g_net_before + size > 0x258) return;
    auto clear = [&](int from) { for (int k = from; k < n; k++) p[k] = 0; };
    if (type == 0x00 || type == 0x03) {                        // [0,2) and the name with its NUL
        int k = 2;
        while (k < n && p[k]) k++;
        clear(k + 1);
    } else if (type == 0x0e) {                                 // [0, 2 + 2n)
        const int cnt = *(int16_t*)p;
        clear(cnt >= 0 && 2 + 2 * cnt < n ? 2 + 2 * cnt : n);
    } else if (type == 0x33) {
        if (n > 0x11) p[0x11] = 0;
    } else if (type == 0x34) {
        if (n > 0x15) { p[0x14] = 0; p[0x15] = 0; }
    }
}
static uint32_t net_buf(Rng& r, FuzzCase& c, const char* name);
static void net_setup(Rng& r, FuzzCase& c) {
    menu_setup(r, c);
    G(int32_t, 0x460058) = r.range(0, 2);                      // the mode
    const int16_t me = (int16_t)r.range(1, 0x7fff);
    G(int16_t, 0x46013e) = me;
    const int32_t host = r.chance(70) ? (r.chance(50) ? me : r.range(1, 0x7fff)) : 0;
    G(int32_t, 0x4600d4) = host;
    int16_t* nodes = (int16_t*)0x460130;
    const int nc = r.range(1, 5);
    for (int i = 0; i < 5; i++) nodes[i] = (int16_t)(i < nc ? (i == 0 ? host : r.range(1, 0x7fff)) : 0);
    G(int16_t, 0x46013c) = (int16_t)(r.chance(60) ? 1 : nc);  // (1: nothing reliable, no heap copies)
    int16_t* clients = (int16_t*)0x45ffa4;
    for (int i = 0; i < 4; i++) clients[i] = (int16_t)(r.chance(50) ? 0 : nodes[r.range(0, 4)]);
    int16_t* games = (int16_t*)0x4600d8;
    for (int i = 0; i < 10; i++) games[i] = (int16_t)(r.chance(60) ? 0 : r.range(1, 0x7fff));
    G(int32_t, 0x460010) = g_net_before = r.chance(70) ? 0 : r.range(0, 0x80);
    G(int32_t, 0x46000c) = r.range(0, 4);
    G(int32_t, 0x460028) = 0;
    G(int32_t, 0x460020) = 0;
    if (r.chance(30)) G(int16_t, 0x46013a) = (int16_t)(r.chance(50) ? r.range(1995, 2000) : r.range(0x7ffd, 0x7fff));
    fuzz_original_at(0x43b99c, 0, 0x4600f0, 0, 0, "netdrv_select");   // the null driver in the handle (as a
                                                                       // local game opens it): flushes go nowhere
    // The resend table as a game leaves it: a few reliable messages still waiting (sent by the original net1_send,
    // so their heap copies are real), partly acked and retried; freed records keep their old size / acks / time.
    if (const uint32_t tab = G(uint32_t, 0x460014)) {
        if (G(int16_t, 0x46013c) > 1 && G(int32_t, 0x460058) != 0) {
            const uint32_t seed = net_buf(r, c, "sent");
            for (int k = 0, n = r.range(0, 6); k < n; k++)
                fuzz_original_at(0x40ce27, (uint32_t)r.range(0x20, 0x3c), seed + (uint32_t)r.range(0, 0x100),
                                 (uint32_t)r.range(0, 0x20), 0, "net1_send");
        }
        const int nodes_now = G(int16_t, 0x46013c);
        for (uint32_t k = 0; k < 500; k++) {
            uint8_t* rec = (uint8_t*)(tab + 0x1c * k);
            if (*(uint32_t*)rec == 0) {
                if (r.chance(k < 8 ? 60 : 10)) for (int b = 4; b < 0x1c; b++) rec[b] = (uint8_t)r.next();
                continue;
            }
            int acks = 0;
            for (int s = 0; s < 5; s++) { rec[8 + s] = (uint8_t)(r.chance(40) ? 1 : 0); acks += rec[8 + s]; }
            *(int32_t*)(rec + 0x10) = r.chance(70) ? acks : r.range(0, nodes_now > 1 ? nodes_now - 1 : 1);
            *(int32_t*)(rec + 0x14) = r.range(0, 30);
        }
    }
    G(int32_t, 0x460010) = g_net_before = G(int32_t, 0x460010);   // (the sends appended to the packet)
    c.normalize = net_normalize;
}
static uint32_t net_buf(Rng& r, FuzzCase& c, const char* name) {   // a buffer of small values
    uint8_t* b = c.buffer(0x200, name);
    for (int k = 0; k < 0x200; k++) b[k] = (uint8_t)(r.chance(70) ? r.range(0, 9) : r.next());
    return (uint32_t)b;
}
static void make_net_p_edx(Rng& r, FuzzCase& c) {          // (type / index, data, length, n)
    net_setup(r, c);
    c.args = {(uint32_t)(r.chance(30) ? r.range(0x1e, 0x21) : r.range(0, 0x3c)), net_buf(r, c, "data"),
              (uint32_t)r.range(0, 0x40), (uint32_t)r.range(0, 9), c.stack};
}
static void make_net_p_eax(Rng& r, FuzzCase& c) {          // (data, length)
    net_setup(r, c);
    char* b = (char*)net_buf(r, c, "data");
    b[r.range(0, 0x3f)] = 0;
    c.args = {(uint32_t)b, (uint32_t)r.range(0, 0x40), r.next(), r.next(), c.stack};
}
static void make_net_p_ecx(Rng& r, FuzzCase& c) {          // (i, ms, length, data)
    net_setup(r, c);
    c.args = {(uint32_t)r.range(-1, 9), (uint32_t)r.range(0, 20000), (uint32_t)r.range(0, 20000), net_buf(r, c, "data"), c.stack};
}
static void make_net_ps(Rng& r, FuzzCase& c) {             // net_get_player_state (i, &state, &x, &y; &dir, &anim)
    net_setup(r, c);
    auto out = [&](const char* n) { return r.chance(85) ? (uint32_t)c.buffer(4, n) : 0u; };
    c.stack[0] = out("dir"); c.stack[1] = out("anim");
    c.args = {(uint32_t)(r.chance(90) ? r.range(0, 9) : r.range(10, 12)), out("state"), out("x"), out("y"), c.stack};
}
static void make_net_resend(Rng& r, FuzzCase& c) {         // net1_free_resend (a record of the resend table)
    net_setup(r, c);
    const uint32_t tab = G(uint32_t, 0x460014);
    c.args = {tab ? tab + 0x1c * (uint32_t)r.range(0, 499) : 0u, r.next(), r.next(), r.next(), c.stack};
}
static void make_net_rec(Rng& r, FuzzCase& c);
static void make_net_values(Rng& r, FuzzCase& c) {         // net1_on_values: a pair count that stays in the record
    make_net_rec(r, c);
    *(int16_t*)(c.args.eax + 0xc) = (int16_t)r.range(-1, 20);
}
static void make_net(Rng& r, FuzzCase& c) {                 // (small numbers; stack small numbers)
    net_setup(r, c);
    for (int i = 0; i < 8; i++) c.stack[i] = (uint32_t)r.range(-1, 9);
    c.args = {(uint32_t)r.range(-1, 9), (uint32_t)r.range(-1, 9), (uint32_t)r.range(0, 9), (uint32_t)r.range(0, 9), c.stack};
}
static void make_net_rec(Rng& r, FuzzCase& c) {             // a handler (an incoming record)
    net_setup(r, c);
    uint8_t* rec = c.buffer(0x258, "record");
    const int16_t* nodes = (const int16_t*)0x460130;
    *(int16_t*)(rec + 2) = (int16_t)(r.chance(70) ? nodes[r.range(0, 4)] : r.range(1, 0x7fff));   // sender
    *(int32_t*)(rec + 4) = r.chance(80) ? G(int32_t, 0x4600d4) : r.range(0, 0x7fff);              // session
    for (int k = 0xc; k < 0x258; k += 4) *(int32_t*)(rec + k) = r.chance(70) ? r.range(-1, 9) : (int32_t)r.next();
    if (r.chance(50)) *(int16_t*)(rec + 0xc) = G(int16_t, 0x46013e);                              // d0 = our node
    if (const uint32_t tab = G(uint32_t, 0x460014); tab && r.chance(50)) {   // an ack of a waiting message
        for (int tries = 0; tries < 40; tries++) {
            const uint8_t* copy = *(const uint8_t**)(tab + 0x1c * (uint32_t)r.range(0, 7));
            if (!copy) continue;
            *(int16_t*)(rec + 0xc) = G(int16_t, 0x46013e);
            *(int16_t*)(rec + 0xe) = *(const int16_t*)(copy + 8);
            break;
        }
    }
    const int size = r.range(0, 0x40);
    c.args = {(uint32_t)rec, (uint32_t)(r.range(0, 0x31) * 4), (uint32_t)size, r.next(), c.stack};
}
static void make_net_drv(Rng& r, FuzzCase& c) {             // the driver layer: the handle, a row, an error number
    net_setup(r, c);
    c.args = {(uint32_t)(r.chance(50) ? r.range(0, 3) : r.range(0, 0x12)), 0x4600f0u, r.next(), r.next(), c.stack};
    if (r.chance(30)) c.args.eax = 0x4600f0u;
    if (r.chance(15)) c.args.eax = r.chance(50) ? 0xffffffffu : (r.next() | 0x80000000u);   // error_string: negative
}

static const FuzzTarget k_targets[] = {
    {"gnw_kb_map_ascii_english_us", 0, make_kb},
    {"gnw_kb_map_ascii_french", 0, make_kb},
    {"gnw_kb_map_ascii_german", 0, make_kb},
    {"gnw_kb_map_ascii_italian", 0, make_kb},
    {"gnw_kb_map_ascii_spanish", 0, make_kb},
    {"gnw_kb_init", 0, make_kb},
    {"gnw_kb_close", 0, make_kb},
    {"gnw_kb_clear", 0, make_kb},
    {"gnw_kb_getch", 0, make_kb},
    {"gnw_kb_is_disabled", 0, make_kb},
    {"gnw_kb_set_layout", 0, make_kb},
    {"gnw_kb_get_layout", 0, make_kb},
    {"gnw_kb_simulate_key", 0, make_kb},
    {"gnw_kb_init_lock_status", 0, make_kb},
    {"gnw_clear_time_stamps", 0, make_kb},
    {"gnw_kb_next_ascii", 0, make_kb},
    {"gnw_kb_next_ascii_english_us", 0, make_kb},
    {"gnw_kb_next_ascii_french", 0, make_kb},
    {"gnw_kb_next_ascii_german", 0, make_kb},
    {"gnw_kb_next_ascii_italian", 0, make_kb},
    {"gnw_kb_next_ascii_spanish", 0, make_kb},
    {"gnw_text_init", 0, make_text}, {"gnw_text_exit", 0, make_text}, {"gnw_text_load_font", 0, make_text},
    {"gnw_text_add_manager", 0, make_text_add_manager}, {"gnw_text_font_set_builtin", 0, make_text},
    {"gnw_text_font", 0, make_text}, {"gnw_text_find_manager", 0, make_text}, {"gnw_text_to_buf", 0, make_text_to_buf},
    {"gnw_text_width", 0, make_text_string}, {"gnw_text_char_width", 0, make_text_char},
    {"gnw_text_mono_width", 0, make_text_string}, {"gnw_text_max", 0, make_text}, {"gnw_text_height", 0, make_text},
    {"gnw_text_spacing", 0, make_text}, {"gnw_text_size", 0, make_text_string},
    {"gnw_mouse_init", 0, make_mouse}, {"gnw_mouse_exit", 0, make_mouse}, {"gnw_mouse_colorize", 0, make_mouse},
    {"gnw_mouse_set_shape", 0, make_mouse_shape}, {"gnw_mouse_anim", 0, make_mouse_anim}, {"gnw_mouse_show", 0, make_mouse},
    {"gnw_mouse_hide", 0, make_mouse}, {"gnw_mouse_info", 0, make_mouse_info},
    {"gnw_mouse_simulate_input", 0, make_mouse_input}, {"gnw_mouse_in", 0, make_mouse_rect},
    {"gnw_mouse_click_in", 0, make_mouse_rect}, {"gnw_mouse_get_rect", 0, make_mouse_out},
    {"gnw_mouse_get_position", 0, make_mouse_out}, {"gnw_mouse_set_position", 0, make_mouse},
    {"gnw_mouse_clip", 0, make_mouse}, {"gnw_mouse_get_buttons", 0, make_mouse}, {"gnw_mouse_hidden", 0, make_mouse},
    {"gnw_color_malloc_default", 0, make_gnw_mem}, {"gnw_color_realloc_default", 0, make_raw_realloc},
    {"gnw_mem_realloc", 0, make_gnw_mem_block},
    {"gnw_get_time", 0, make_input}, {"gnw_ticks_since", 0, make_input}, {"gnw_add_input_buffer", 0, make_input},
    {"gnw_get_input_buffer", 0, make_input}, {"gnw_flush_input_buffer", 0, make_input}, {"gnw_process_bk", 0, make_input},
    {"gnw_add_ticker", 0, make_input}, {"gnw_remove_ticker", 0, make_input}, {"gnw_run_tickers", 0, make_input},
    {"gnw_register_pause", 0, make_input}, {"gnw_dump_screen", 300, make_input},
    {"gnw_buf_blit_to_dump", 0, make_blit_to_dump}, {"gnw_default_screendump", 0, make_screendump},
    {"gnw_vcr_stop", 0, make_vcr}, {"gnw_vcr_update", 0, make_vcr}, {"gnw_vcr_clear", 0, make_vcr},
    {"gnw_vcr_dump", 0, make_vcr}, {"gnw_vcr_load", 0, make_vcr},
    {"gnw_vcr_write_entry", 0, make_vcr_entry}, {"gnw_vcr_read_entry", 0, make_vcr_entry},
    {"gnw_intr_init", 0, make_tm}, {"gnw_intr_exit", 0, make_tm}, {"gnw_tm_watch_msgs", 0, make_tm},
    {"gnw_tm_kill_msg", 0, make_tm}, {"gnw_tm_kill_out_of_order", 0, make_tm}, {"gnw_tm_click_response", 0, make_tm},
    {"gnw_tm_index_active", 0, make_tm},
    {"gnw_debug_init", 0, make_debug}, {"gnw_debug_register_mono", 0, make_debug}, {"gnw_debug_register_log", 0, make_debug_log},
    {"gnw_debug_register_func", 0, make_debug}, {"gnw_debug_print", 0, make_debug_print}, {"gnw_debug_clear", 0, make_debug},
    {"gnw_debug_scroll", 0, make_debug}, {"gnw_debug_putc", 0, make_debug}, {"gnw_debug_mono", 0, make_debug_str},
    {"gnw_debug_screen", 0, make_debug_str}, {"gnw_debug_log", 0, make_debug_str}, {"gnw_debug_exit", 0, make_debug},
    {"gnw_window_get_window", 0, make_win}, {"gnw_window_get_buffer", 0, make_win}, {"gnw_window_get_width", 0, make_win},
    {"gnw_window_get_height", 0, make_win}, {"gnw_window_get_rect", 0, make_win_out}, {"gnw_window_create", 0, make_win_create},
    {"gnw_window_free", 0, make_win}, {"gnw_window_destroy", 0, make_win}, {"gnw_window_draw_border", 0, make_win_border},
    {"gnw_window_draw_text", 0, make_win_text_one}, {"gnw_win_text", 0, make_win_text_many}, {"gnw_window_draw_rect", 0, make_win_rect_draw},
    {"gnw_window_fill", 0, make_win}, {"gnw_window_show", 0, make_win}, {"gnw_window_move", 0, make_win_move},
    {"gnw_window_refresh", 0, make_win}, {"gnw_window_refresh_rect", 0, make_win_rr}, {"gnw_win_refresh", 0, make_win_ptr},
    {"gnw_window_refresh_all", 0, make_win_rects}, {"gnw_win_clip", 0, make_win_clip}, {"gnw_win_drag", 0, make_win_drag},
    {"gnw_win_get_mouse_buf", 0, make_win_get_mouse_buf}, {"gnw_refresh_all", 0, make_win_rects},
    {"gnw_win_check_all_buttons", 0, make_win_key}, {"gnw_button_get_button", 0, make_win_out}, {"gnw_check_menu_bars", 0, make_win_key},
    {"gnw_default_pause_window", 0, make_win},
    {"gnw_button_create", 0, make_btn_create}, {"gnw_button_create_text", 0, make_btn_create_text},
    {"gnw_button_set_mouse_callbacks", 0, make_btn_id}, {"gnw_button_create_internal", 0, make_btn_create_internal},
    {"gnw_check_buttons", 0, make_check_buttons}, {"gnw_button_under_mouse", 0, make_btn_ptr},
    {"gnw_button_get_window_id", 0, make_btn_id}, {"gnw_button_destroy", 0, make_btn_id}, {"gnw_button_free", 0, make_btn_group},
    {"gnw_button_check_group", 0, make_btn_group}, {"gnw_button_draw", 0, make_btn_draw}, {"gnw_button_refresh", 0, make_btn_refresh},
    {"gnw_win_width_needed", 0, make_dlg_width}, {"gnw_find_first_letter", 0, make_dlg_letter},
    {"gnw_create_pull_down", 0, make_dlg_create_pull_down}, {"gnw_process_pull_down", 0, make_dlg_pull_down},
    {"gnw_process_menu", 0, make_dlg_process_menu}, {"gnw_win_list_select", 0, make_dlg_list_select},
    {"gnw_win_list_select_at", 0, make_dlg_list_select}, {"gnw_win_get_str", 0, make_dlg_get_str},
    {"gnw_win_yes_no", 0, make_dlg_yes_no}, {"gnw_win_msg", 0, make_dlg_yes_no}, {"gnw_win_debug", 0, make_dlg_debug},
    {"gnw_win_debug_close", 0, make_dlg_debug_close}, {"gnw_win_input_str", 0, make_dlg_input_str},
    {"pcx_read_word", 0, make_pcx_stream}, {"pcx_read_header", 0, make_pcx_header}, {"pcx_read_palette", 0, make_pcx_palette},
    {"pcx_decode_line", 0, make_pcx_line}, {"pcx_load", 0, make_img_load},
    {"datafile_default_name_mangler", 0, make_img_misc}, {"datafile_set_name_mangler", 0, make_img_misc},
    {"datafile_set_loader", 0, make_img_misc}, {"datafile_get_palette", 0, make_img_misc},
    {"datafile_convert_palette", 0, make_img_convert}, {"datafile_convert_palette_vga", 0, make_img_convert_vga},
    {"datafile_read_raw", 0, make_img_load}, {"datafile_read", 0, make_img_load}, {"datafile_load_palette", 0, make_img_load},
    {"datafile_trim", 0, make_img_trim}, {"datafile_load_block", 0, make_img_load},
    {"ani_rle_decode16", 0, make_ani_rle}, {"ani_frame_alloc", 0, make_ani_state}, {"ani_seq_alloc", 0, make_ani_state},
    {"ani_free_all", 0, make_ani_state}, {"ani_sequence_state_count", 0, make_ani_state},
    {"ani_frame_alloc_bitmap", 0, make_ani_frame}, {"ani_frame_crop", 0, make_ani_frame},
    {"ani_chunk_alloc", 0, make_ani_file}, {"ani_close_file", 0, make_ani_file}, {"ani_open_file", 0, make_ani_open},
    {"ani_load_frame", 0, make_ani_load_frame}, {"ani_load_sequence", 0, make_ani_load_seq},
    {"ani_load_file", 0, make_ani_load_file}, {"ani_load_all", 0, make_ani_load_all},
    {"ani_list_sequences", 0, make_ani_list}, {"ani_find_sequence", 0, make_ani_find},
    {"ani_sequence_state_count_by_name", 0, make_ani_find}, {"ani_seq_compare", 0, make_ani_compare},
    {"options_save_ini", 0, make_options_save}, {"options_first_run", 0, make_options_first_run},
    {"options_default_keys", 0, make_options}, {"options_load_ini", 0, make_options}, {"options_init", 0, make_options},
    {"tunes_mem_alloc", 0, make_tunes_alloc}, {"tunes_mem_realloc", 0, make_tunes_mem}, {"tunes_mem_free", 0, make_tunes_mem},
    {"tunes_read_sound_ini", 0, make_tunes_read_ini}, {"tunes_free_list", 0, make_tunes_loaded},
    {"tunes_cull_series", 0, make_tunes_cull}, {"tunes_load_list", 0, make_tunes_load},
    {"tunes_reload_list", 0, make_tunes_loaded}, {"tunes_reload_list_2", 0, make_tunes_loaded}, {"tunes_reload_list_3", 0, make_tunes_loaded},
    {"value_get", 0, make_value_get}, {"value_set", 0, make_value_get}, {"misc_load_valuelst", 0, make_load_valuelst},
    {"misc_get_message", 0, make_get_message}, {"misc_load_messages", 0, make_load_messages},
    {"misc_free_values_messages", 0, make_misc_loaded}, {"misc_init", 0, make_misc_loaded}, {"misc_call_deinits", 0, make_misc_loaded},
    {"clue", 0, make_clue}, {"iclue", 0, make_clue},
    {"misc_strlwr", 0, make_misc_string}, {"misc_strupr", 0, make_misc_string}, {"misc_normalize_path", 0, make_misc_string},
    {"misc_split_words", 0, make_split_words}, {"misc_strlist_grow", 0, make_strlist}, {"misc_strlist_free", 0, make_strlist},
    {"misc_strptr_cmp", 0, make_strptr_cmp}, {"misc_strptr_cmp2", 0, make_strptr_cmp},
    {"misc_set_path_case", 0, make_misc_small}, {"misc_point_in_rect", 0, make_point_in_rect}, {"misc_dir_name", 0, make_misc_small},
    {"misc_get_kwd", 0, make_misc_small}, {"misc_set_kwd", 0, make_misc_small},
    {"misc_list_files", 0, make_list_files}, {"misc_free_list", 0, make_free_list}, {"misc_register_deinit", 0, make_register_deinit},
    {"extra_shutdown", 0, make_extra}, {"extra_init", 0, make_extra}, {"extra_clear_all", 0, make_extra},
    {"extra_parse_dir", 0, make_extra_parse_dir}, {"extra_alloc", 0, make_extra}, {"extra_load_res", 0, make_extra_load},
    {"extra_setup_level", 0, make_extra_load}, {"extra_at_cell", 0, make_extra}, {"extra_warp_target", 0, make_extra_warp},
    {"extra_set", 0, make_extra_set}, {"extra_clear_loaded", 0, make_extra}, {"extra_remove_warps_trampolines", 0, make_extra},
    {"campaign_free_list", 0, make_campaign}, {"campaign_shutdown", 0, make_campaign}, {"campaign_init", 0, make_campaign},
    {"campaign_load", 0, make_campaign_load},
    {"scheme_shutdown", 0, make_scheme}, {"scheme_init", 0, make_scheme}, {"scheme_save", 0, make_scheme_save},
    {"scheme_load", 0, make_scheme_load}, {"scheme_load_current", 0, make_scheme}, {"scheme_get_cell", 0, make_scheme_cell},
    {"scheme_set_cell", 0, make_scheme_cell}, {"scheme_fix_filename", 0, make_scheme}, {"scheme_set_default", 0, make_scheme},
    {"scheme_set_all_clear", 0, make_scheme}, {"scheme_read_title", 0, make_scheme_load},
    {"sound_set_memory_procs", 0, make_snd},
    {"sound_get_default_file_io", 0, make_snd},
    {"sound_default_name_mangler", 0, make_snd},
    {"sound_error_string", 0, make_snd},
    {"sound_refresh_buffers", 0, make_snd},
    {"sound_exit", 0, make_snd},
    {"sound_set_stream_buffers", 0, make_snd},
    {"sound_rewind", 0, make_snd},
    {"sound_play", 0, make_snd},
    {"sound_stop", 0, make_snd},
    {"sound_delete", 0, make_snd},
    {"sound_num_playing", 0, make_snd},
    {"soundContinue", 0, make_snd},
    {"sound_is_playing", 0, make_snd},
    {"sound_done", 0, make_snd},
    {"sound_is_fading", 0, make_snd},
    {"sound_is_paused", 0, make_snd},
    {"sound_flags", 0, make_snd},
    {"sound_type", 0, make_snd},
    {"sound_set_user_data", 0, make_snd},
    {"sound_get_user_data", 0, make_snd},
    {"sound_set_name_mangler", 0, make_snd},
    {"sound_set_looping", 0, make_snd},
    {"sound_set_volume", 0, make_snd},
    {"sound_set_pan", 0, make_snd},
    {"sound_stub_41a81d", 0, make_snd},
    {"sound_set_callback", 0, make_snd},
    {"sound_set_channels", 0, make_snd},
    {"sound_set_global_45bd7c", 0, make_snd},
    {"sound_set_read_limit", 0, make_snd},
    {"sound_pause", 0, make_snd},
    {"sound_resume", 0, make_snd},
    {"sound_set_file_io", 0, make_snd},
    {"sound_delete_internal", 0, make_snd},
    {"sound_stub_41ad9c", 0, make_snd},
    {"sound_stub_41adcd", 0, make_snd},
    {"sound_stub_41adfc", 0, make_snd},
    {"sound_stub_41ae28", 0, make_snd},
    {"sound_stub_41ae54", 0, make_snd},
    {"sound_stub_41ae83", 0, make_snd},
    {"sound_stub_41aea4", 0, make_snd},
    {"sound_set_loop_points", 0, make_snd},
    {"sound_set_master_volume", 0, make_snd_master},
    {"sound_get_position", 0, make_snd},
    {"sound_set_position", 0, make_snd},
    {"sound_set_min_read_buffer", 0, make_snd},
    {"sound_fade_tick", 0, make_snd},
    {"sound_delete_all", 0, make_snd},
    {"sound_delete_all_stop_timer", 0, make_snd},
    {"sound_continue_all", 0, make_snd},
    {"sound_update", 0, make_snd},
    {"sound_set_default_file_io", 0, make_snd},
    {"soundPauseAll", 0, make_snd},
    {"soundPauseFadeAll", 0, make_snd},
    {"sound_resume_all", 0, make_snd},
    {"sound_allocate", 0, make_snd_alloc},
    {"sound_link", 0, make_snd_link},
    {"soundInit", 0, make_snd_init},
    {"sound_load", 0, make_snd_load},
    {"sound_set_data", 0, make_snd_data},
    {"sound_buffer_fill", 0, make_snd_fill},
    {"sound_default_filesize", 0, make_snd_file},
    {"sound_default_tell", 0, make_snd_file},
    {"sound_default_write", 0, make_snd_file},
    {"sound_default_read", 0, make_snd_file},
    {"sound_default_open", 0, make_snd_open},
    {"sound_default_seek", 0, make_snd_file},
    {"sound_default_close", 0, make_snd_file},
    {"sound_default_malloc", 0, make_snd_mem},
    {"sound_default_realloc", 0, make_snd_mem},
    {"sound_default_free", 0, make_snd_mem},
    {"sound_timer_callback", 0, make_snd_timer},
    {"sound_timer_start", 0, make_snd_timer},
    {"sound_timer_stop", 0, make_snd_tstop},
    {"sound_internal_fade", 0, make_snd_fade},
    {"sound_fade", 0, make_snd_fade},
    {"sound_fade_and_pause", 0, make_snd_fade},
    {"sound_remove_fade", 0, make_snd_fade},
    {"sound_remove_fade_entry", 0, make_snd_fade},
    {"sound_volume_to_directsound", 0, make_snd_x87},
    {"sound_get_volume", 0, make_snd_getvol},
    {"tunes_cache_hits", 0, make_tunes2},
    {"tunes_stop_music", 0, make_tunes2},
    {"tunes_play_music", 0, make_tunes2},
    {"tunes_play_music_hds", 0, make_tunes2},
    {"tunes_play_music_random", 0, make_tunes2},
    {"tunes_play_exact", 0, make_tunes2},
    {"tunes_play", 0, make_tunes2},
    {"tunes_play_throttled", 0, make_tunes2},
    {"tunes_play_stream", 0, make_tunes2},
    {"tunes_play_stream_random", 0, make_tunes2},
    {"tunes_cache_flush", 0, make_tunes2},
    {"tunes_shutdown", 0, make_tunes2},
    {"tunes_preload_series", 0, make_tunes2},
    {"tunes_cache_bytes", 0, make_tunes2},
    {"tunes_stage_alloc", 0, make_tunes2},
    {"tunes_stage_oldest", 0, make_tunes2},
    {"tunes_sound_stageup", 0, make_tunes2_name},
    {"tunes_play_wave_tune", 0, make_tunes2},
    {"tunes_cache_load", 0, make_tunes2_path},
    {"tunes_play_file", 0, make_tunes2_path},
    {"tunes_start_music", 0, make_tunes2_path},
    {"tunes_start_stream", 0, make_tunes2_path},
    {"tunes_cache_stat_add", 0, make_tunes2_small},
    {"tunes_sfx_done_callback", 0, make_tunes2_small},
    {"tunes_cache_evict", 0, make_tunes2_small},
    {"tunes_preload_common", 0, make_tunes2_big},
    {"tunes_preload_all", 0, make_tunes2_big},
    {"tunes_init", 0, make_tunes2_big},
    {"tunes_sound_init", 0, make_tunes2_big},
    {"joy_get", 0, make_joy},
    {"joy_get_prev", 0, make_joy},
    {"joy_get_raw", 0, make_joy},
    {"joy_is_connected", 0, make_joy},
    {"joy_caps", 0, make_joy},
    {"joy_caps_all", 0, make_joy},
    {"joy_initonce", 0, make_joy},
    {"joy_poll", 0, make_joy},
    {"joy_get_name", 0, make_joy},
    {"joy_test_screen", 0, make_joy_test},
    {"graf_draw_frame", 0, make_graf},
    {"graf_draw_frame_solid", 0, make_graf},
    {"graf_draw_frame_remap", 0, make_graf},
    {"graf_queue_frame", 0, make_graf},
    {"graf_queue_frame_solid", 0, make_graf},
    {"graf_queue_frame_remap", 0, make_graf},
    {"graf_queue_frame_player", 0, make_graf},
    {"graf_draw_frame_player", 0, make_graf},
    {"graf_exit", 0, make_graf_plain},
    {"graf_target_window", 0, make_graf_plain},
    {"graf_target_background", 0, make_graf_plain},
    {"graf_get_field_bitmap", 0, make_graf_plain},
    {"graf_clear_target", 0, make_graf_plain},
    {"graf_restore_background", 0, make_graf_plain},
    {"graf_save_screen", 0, make_graf_plain},
    {"graf_reset_clip", 0, make_graf_plain},
    {"graf_stub_4175c6", 0, make_graf_plain},
    {"graf_flush_queue", 0, make_graf_plain},
    {"graf_present", 0, make_graf_plain},
    {"graf_restore_palette", 0, make_graf_plain},
    {"graf_apply_palette", 0, make_graf_plain},
    {"graf_black_palette", 0, make_graf_plain},
    {"graf_get_loaded_palette", 0, make_graf_plain},
    {"graf_init", 0, make_graf_plain},
    {"graf_restore_background_rect", 0, make_graf_rect},
    {"graf_fill_rect", 0, make_graf_rect},
    {"graf_blit", 0, make_graf_blit},
    {"graf_blit_trans", 0, make_graf_blit},
    {"graf_set_clip", 0, make_graf_clip},
    {"graf_load_picture", 0, make_graf_pic},
    {"graf_load_picture_raw", 0, make_graf_pic},
    {"graf_load_to_target", 0, make_graf_pic},
    {"graf_load_background", 0, make_graf_pic},
    {"graf_load_field_bitmap", 0, make_graf_pic},
    {"graf_show_picture", 0, make_graf_pic},
    {"graf_draw_sequence_by_name", 0, make_graf_seq},
    {"graf_make_remap", 0, make_graf_remap},
    {"graf_player_color", 0, make_graf_player},
    {"graf_player_text_color", 0, make_graf_player},
    {"graf_remap_print_value", 0, make_graf_rwin},
    {"graf_remap_debug_draw", 0, make_graf_rwin},
    {"graf_remap_rebuild", 0, make_graf_rwin},
    {"graf_remap_red_down", 0, make_graf_rwin},
    {"graf_remap_red_up", 0, make_graf_rwin},
    {"graf_remap_green_down", 0, make_graf_rwin},
    {"graf_remap_green_up", 0, make_graf_rwin},
    {"graf_remap_blue_down", 0, make_graf_rwin},
    {"graf_remap_blue_up", 0, make_graf_rwin},
    {"graf_remap_prev_player", 0, make_graf_rwin},
    {"graf_remap_next_player", 0, make_graf_rwin},
    {"graf_remap_reset", 0, make_graf_rwin},
    {"graf_remap_window_open", 0, make_graf_rwin},
    {"graf_remap_window_close", 0, make_graf_rwin},
    {"graf_remap_window_toggle", 0, make_graf_rwin},
    {"graf_print", 0, make_graf_text},
    {"graf_print_boxed", 0, make_graf_text},
    {"graf_print_centered_v", 0, make_graf_centered},
    {"graf_blit_nine_slice", 0, make_graf_nine},
    {"graf_window_fill_frame", 0, make_graf_fill},
    {"graf_flush_queue@snap", 0, make_snap}, {"graf_present@snap", 0, make_snap}, {"graf_restore_background@snap", 0, make_snap}, {"misc_get_message@snap", 0, make_snap},
    {"gnw_kb_buffer_peek", 0, make_kb_peek}, {"gnw_keyboard_event", 0, make_kb_event},
    {"gnw_db_fgetc", 0, make_db_stream}, {"gnw_db_ftell", 0, make_db_stream}, {"gnw_db_rewind", 0, make_db_stream},
    {"gnw_db_fclose", 0, make_db_stream}, {"gnw_db_filelength", 0, make_db_stream}, {"gnw_db_preload_buffer", 0, make_db_stream},
    {"gnw_db_fputc", 0, make_db_fputc}, {"gnw_db_fread", 0, make_db_fread}, {"gnw_db_fread@disk", 0, make_db_fread_disk}, {"gnw_db_read", 0, make_db_read},
    {"gnw_db_fgets", 0, make_db_fgets}, {"gnw_db_fseek", 0, make_db_fseek}, {"gnw_db_fseek@blocks", 300, make_db_fseek_blocks},
    {"gnw_db_fread_short", 0, make_db_typed_read}, {"gnw_db_fread_int", 0, make_db_typed_read},
    {"gnw_db_fwrite_byte", 0, make_db_typed}, {"gnw_db_fwrite_short", 0, make_db_typed}, {"gnw_db_fwrite_long", 0, make_db_typed},
    {"gnw_db_fopen", 0, make_db_open}, {"gnw_db_fopen_flags", 0, make_db_open_flags},
    {"gnw_db_close", 0, make_db_lifecycle}, {"gnw_db_close_database", 0, make_db_lifecycle},
    {"gnw_db_init_patches", 0, make_db_lifecycle}, {"gnw_db_close_patches", 0, make_db_lifecycle},
    {"gnw_db_create_hash_table", 0, make_db_lifecycle}, {"gnw_db_reset_hash_table", 0, make_db_lifecycle},
    {"gnw_db_total", 0, make_db_lifecycle}, {"gnw_db_init", 0, make_db_init}, {"gnw_db_init_database", 0, make_db_init_database},
    {"gnw_db_create_database", 0, make_db_create_database},
    {"gnw_db_add_hash_entry_to_database", 0, make_db_hash}, {"gnw_db_search_hash_table", 0, make_db_hash},
    {"gnw_db_hash_string_to_index", 0, make_db_hash_index}, {"gnw_db_hash_set_bit", 0, make_db_set_bit},
    {"gnw_db_build_hash_table", 0, make_db_build_hash}, {"gnw_db_find_dir_entry", 0, make_db_find_dir_entry},
    {"gnw_db_add_fp_rec", 0, make_db_add_fp_rec}, {"gnw_db_find_empty_position", 0, make_db_find_empty},
    {"gnw_db_fread_long_raw", 0, make_db_raw}, {"gnw_db_fread_short_raw", 0, make_db_raw},
    {"gnw_db_fwrite_long_raw", 0, make_db_raw_value}, {"gnw_db_assoc_load_dir_entry", 0, make_db_raw},
    {"gnw_db_assoc_save_dir_entry", 0, make_db_raw},
    {"gnw_db_malloc", 0, make_db_thunk}, {"gnw_db_default_malloc", 0, make_db_thunk},
    {"gnw_db_free", 0, make_db_free_thunk}, {"gnw_db_default_free", 0, make_db_free_thunk},
    {"gnw_db_default_strdup", 0, make_db_strdup}, {"gnw_lzss_decode_to_buf", 0, make_lzss},
    {"gnw_mem_malloc", 0, make_gnw_mem}, {"gnw_my_malloc", 0, make_gnw_mem}, {"gnw_internal_free", 0, make_gnw_mem_block},
    {"memchk_realloc", 0, make_gnw_mem_block}, {"memchk_free", 0, make_gnw_mem_block},
    {"memchk_validate_block", 0, make_validate_block}, {"memchk_prep_block", 0, make_prep_block},
    {"gnw_assoc_default_malloc", 0, make_gnw_mem}, {"gnw_assoc_default_realloc", 0, make_raw_realloc},
    {"gnw_assoc_default_free", 0, make_free_default},
    {"gnw_assoc_init", 0, make_assoc_init}, {"gnw_assoc_free", 0, make_assoc_ops}, {"gnw_assoc_search", 0, make_assoc_ops},
    {"gnw_assoc_find_index_for_key", 0, make_assoc_ops}, {"gnw_assoc_find_prefix", 0, make_assoc_prefix},
    {"gnw_assoc_read_int32", 0, make_assoc_int}, {"gnw_assoc_read_header", 0, make_assoc_file},
    {"gnw_assoc_load", 0, make_assoc_file},
    {"gnw_rect_intersection", 0, make_rect_pair}, {"gnw_rect_clip", 0, make_rect_pair},
    {"gnw_rect_clip_list", 0, make_rect_clip_list}, {"gnw_rect_malloc", 0, make_rect_regs},
    {"gnw_rect_free", 0, make_rect_regs}, {"gnw_rect_exit", 0, make_rect_regs},
    {"gnw_mmx_set_enabled", 0, make_mmx_set_enabled},
    {"gnw_color_init_io", 0, make_colour_regs}, {"gnw_color_set_memory_procs", 0, make_colour_regs},
    {"gnw_color_free_default", 0, make_free_default}, {"gnw_calculate_color", 0, make_calculate_color},
    {"gnw_color_to_rgb", 0, make_colour_regs}, {"gnw_set_system_palette", 0, make_set_system_palette},
    {"gnw_get_system_palette", 0, make_colour_regs}, {"gnw_set_intensity_table_color", 0, make_colour_regs},
    {"gnw_set_intensity_tables", 300, make_colour_regs}, {"gnw_color_palette_load", 300, make_palette_load},
    {"gnw_build_blend_table", 500, make_build_blend_table}, {"gnw_rebuild_color_blend_tables", 300, make_colour_regs},
    {"gnw_free_color_blend_table", 0, make_free_blend}, {"gnw_colors_close", 0, make_colour_regs},
    {"gnw_color_build_inverse_table", 60, make_build_inverse_table}, {"gnw_init_colors", 200, make_init_colors},
    {"gnw_color_inv_red_loop", 2000, make_inv_red}, {"gnw_color_inv_green_loop", 0, make_inv_green},
    {"gnw_color_inv_blue_loop", 0, make_inv_blue},
    {"gnw_draw_line", 0, make_draw_line}, {"gnw_draw_box", 0, make_draw_line}, {"gnw_draw_shaded_box", 0, make_draw_line},
    {"gnw_buf_fill", 0, make_buf_rows}, {"gnw_lighten_buf", 0, make_buf_rows}, {"gnw_swap_color_buf", 0, make_buf_rows},
    {"gnw_buf_texture", 0, make_buf_texture}, {"gnw_buf_to_buf", 0, make_buf_to_buf},
    {"gnw_trans_buf_to_buf", 0, make_buf_to_buf}, {"gnw_mmx_blit", 0, make_mmx_blit},
    {"gnw_mmx_blit_trans", 0, make_mmx_blit}, {"gnw_mmx_is_supported", 0, make_mmx_probe},
    {"gnw_set_mix_table_color", 0, make_set_mix_table_color}, {"gnw_color_set_brightness", 0, make_color_set_brightness},
    {"_FtoS", 0, make_ftos}, {"__cnvs2d", 0, make_cnvs2d}, {"strtod", 0, make_strtod},
    {"__fp_floor_log10", 0, make_fp_double_arg}, {"__fp_scale_round", 0, make_fp_scale_round},
    {"__fp_scale10", 0, make_fp_scale10}, {"__CvtDbl", 0, make_cvtdbl}, {"modf", 0, make_modf},
    {"__digits_to_double", 0, make_digits_to_double}, {"__normalize_mantissa", 0, make_normalize_mantissa},
    {"__fp_round_store", 0, make_fp_double_out}, {"__pow10_index", 0, make_pow10_index},
    {"__double_to_u64", 0, make_double_to_u64}, {"__u64_to_digits", 0, make_u64_to_digits},
    {"__fp_binexp", 0, make_fp_double_out},
    {"_EFG_Format", 0, make_efg_format}, {"__efg_trim_zeros", 0, make_efg_trim_zeros},
    {"__fmt_exponent", 0, make_fmt_exponent}, {"__fmt_digits", 0, make_fmt_digits},
    {"__right_justify", 0, make_right_justify}, {"__fmt_inf_nan", 0, make_fmt_inf_nan},
    {"__setEFGfmt", 0, make_regs},
    {"x87_cos", 0, make_x87_arg}, {"x87_sin", 0, make_x87_arg}, {"x87_tan", 0, make_x87_arg},
    {"x87_round", 0, make_x87_st}, {"log", 0, make_x87_arg}, {"x87_log10", 0, make_x87_arg},
    {"x87_log2", 0, make_x87_arg}, {"__pow_x87", 0, make_x87_st2}, {"pow", 0, make_x87_pow},
    {"exp", 0, make_x87_arg}, {"__adj_fdiv_m64", 0, make_x87_fdiv_m64}, {"__FDFS", 0, make_x87_fdfs},
    {"x87_fcos_reduce", 0, make_x87_st}, {"x87_fsin_reduce", 0, make_x87_st}, {"x87_tan_st0", 0, make_x87_st},
    {"__log_x87", 0, make_x87_st}, {"__log_x87_chk", 0, make_x87_log_chk}, {"x87_log2_st0", 0, make_x87_st},
    {"__log_x87_chk_thunk", 0, make_x87_st}, {"__pow_int_x87", 0, make_x87_pow_int},
    {"x87_exp_nochk", 0, make_x87_st}, {"__exp_x87_entry", 0, make_x87_st}, {"__exp_x87", 0, make_x87_exp_chk},
    {"x87_fptan_chk", 0, make_x87_st}, {"x87_fdiv_chk_operands", 0, make_x87_fdiv_operands},
    {"x87_fdiv_dispatch", 0, make_x87_st8}, {"x87_fdivp_sti_st", 0, make_x87_st2},
    {"x87_fdivrp_sti_st", 0, make_x87_st2}, {"__adj_fdiv_m32", 0, make_x87_fdiv_m32},
    {"__adj_fdivr_m32", 0, make_x87_fdiv_m32}, {"__adj_fdivr_m64", 0, make_x87_fdiv_m64},
    {"atexit", 0, make_exit_regs}, {"__run_atexit", 0, make_exit_regs}, {"__FiniRtns", 0, make_exit_regs},
    {"__sig_need_ctrl_handler", 0, make_exit_regs}, {"__install_ctrl_handler", 0, make_exit_regs},
    {"__remove_ctrl_handler", 0, make_exit_regs}, {"raise", 0, make_exit_regs}, {"__sigfpe_handler", 0, make_exit_regs},
    {"signal", 0, make_exit_regs}, {"_control87", 0, make_control87}, {"__EnterWVIDEO", 0, make_exit_regs},
    {"__DoneExceptionFilter", 0, make_exit_regs},
    {"time", 0, make_time}, {"__getlocaltime_tm", 0, make_time}, {"tzset", 0, make_time},
    {"__GetNTTimeZoneInfo", 0, make_time}, {"__set_tz_cache", 0, make_time}, {"mktime", 0, make_mktime},
    {"__isindst", 0, make_mktime}, {"__dst_rule_yday", 0, make_rule}, {"__dst_rules_inverted", 0, make_rule},
    {"__time_less", 0, make_time_less}, {"__brktime", 0, make_brktime}, {"_gmtime", 0, make_gmtime},
    {"gmtime", 0, make_gmtime}, {"__leapyear", 0, make_leapyear}, {"__tz_parse_num", 0, make_tz_parse},
    {"__tz_parse_name_offset", 0, make_tz_parse}, {"__tz_parse_rule", 0, make_tz_parse},
    {"opendir", 0, make_opendir}, {"__opendir", 0, make_opendir}, {"__opendir_is_dir_path", 0, make_opendir},
    {"readdir", 0, make_dir_record}, {"closedir", 0, make_dir_record},
    {"__opendir_find_first", 0, make_find_first}, {"_dos_findfirst", 0, make_find_first},
    {"_dos_findnext", 0, make_find_t}, {"_dos_findclose", 0, make_find_t},
    {"__GetNTDirInfo", 0, make_dir_info}, {"__NTFindNextFileWithAttr", 0, make_find_next_attr},
    {"__MakeDOSDT", 0, make_dos_dt}, {"__FromDOSDT", 0, make_from_dos_dt},
    {"utoa", 0, make_utoa}, {"utoa_451060", 0, make_utoa}, {"itoa_4510aa", 0, make_utoa},
    {"strupr_450d0e", 0, make_one_string}, {"__stpcpy", 0, make_stpcpy}, {"strdup", 0, make_strdup},
    {"strncat", 0, make_strncat}, {"getenv", 0, make_env}, {"__setenvp", 0, make_env}, {"_bprintf", 0, make_bprintf},
    {"__get_rand_state", 0, make_regs}, {"__RegisterThreadDataSize", 0, make_regs}, {"thunk_matherr", 0, make_regs},
    {"__GetThreadPtr_single", 0, make_regs}, {"__init_amblksiz", 0, make_regs},
    {"__allocPOSIXHandle_thunk", 0, make_posix_thunk}, {"__freePOSIXHandle_thunk", 0, make_posix_thunk},
    {"__STOSB", 0, make_stos}, {"__STOSD", 0, make_stos}, {"qsort_med3", 0, make_med3},
    {"__scnf", 0, make_scnf}, {"__scnf_cget", 0, make_scnf_record_only}, {"__scnf_uncget", 0, make_scnf_uncget},
    {"__scnf_get_opt", 0, make_scnf_get_opt}, {"__scnf_scan_white", 0, make_scnf_record_only},
    {"__scnf_scan_char", 0, make_scnf_helper}, {"__scnf_scan_string", 0, make_scnf_helper},
    {"__scnf_report_scan", 0, make_scnf_report}, {"__scnf_makelist", 0, make_scnf_makelist},
    {"__scnf_scan_arb", 0, make_scnf_arb}, {"__scnf_scan_float", 0, make_scnf_helper},
    {"__scnf_scan_int", 0, make_scnf_helper}, {"__scnf_radix_value", 0, make_scnf_radix},
    {"__scnf_chktrunc", 0, make_scnf_record_only}, {"__sscanf_cget_string", 0, make_scnf_record_only},
    {"__MemAllocator", 0, make_mem_allocator}, {"__MemFree", 0, make_mem_free_internal},
    {"__LinkUpNewMHeap", 0, make_link_up}, {"__ExpandDGROUP", 0, make_heap_amount},
    {"__heap_grow", 0, make_heap_amount}, {"__AdjustAmount", 0, make_adjust_amount},
    {"__HeapManager_expand", 0, make_hm_expand}, {"__ReleaseMiniHeap", 0, make_heap_pick_heap},
    {"__UnlinkMiniHeap", 0, make_heap_pick_heap},
    {"__allocfp", 0, make_st_none}, {"__freefp", 0, make_st_fp}, {"__purgefp", 0, make_st_none},
    {"__open_flags", 0, make_open_flags}, {"__doopen", 0, make_doopen}, {"_fsopen", 0, make_st_open},
    {"fopen", 0, make_st_open}, {"freopen", 0, make_freopen}, {"__freopen_reclaim_fp", 0, make_st_fp},
    {"fclose", 0, make_st_fp}, {"__shutdown_stream", 0, make_st_fp}, {"__doclose", 0, make_st_fp},
    {"__hexdigit", 0, make_st_none}, {"__MkTmpFile", 0, make_mktmp}, {"__ioalloc", 0, make_st_fp},
    {"__chktty", 0, make_st_fp}, {"__get_std_stream", 0, make_st_none}, {"__fill_buffer", 0, make_st_fp},
    {"__filbuf", 0, make_st_fp}, {"fgetc", 0, make_fgetc}, {"fgets", 0, make_fgets}, {"fread", 0, make_fread},
    {"ungetc", 0, make_ungetc}, {"__flush", 0, make_st_fp}, {"fputc", 0, make_fputc}, {"fputs", 0, make_fputs},
    {"fwrite", 0, make_fwrite}, {"__flushall", 0, make_st_none}, {"flushall", 0, make_st_none},
    {"fflush", 0, make_st_fp}, {"__fseek_in_buffer", 0, make_fseek_in_buffer}, {"fseek", 0, make_fseek},
    {"ftell", 0, make_st_fp}, {"rewind", 0, make_st_fp}, {"__prtf", 0, make_prtf},
    {"__sprintf_putc", 0, make_putc_cb}, {"__vsprintf_putc", 0, make_putc_cb}, {"__bprintf_putc", 0, make_putc_cb},
    {"__fprtf_putc", 0, make_fprtf_putc}, {"vfprintf", 0, make_vfprintf}, {"vfprintf_thunk", 0, make_vfprintf},
    {"fprintf", 0, make_vfprintf}, {"printf", 0, make_printf}, {"_vbprintf", 0, make_vbprintf},
    {"sopen", 0, make_sopen}, {"open", 0, make_open},
    {"close", 0, make_io_fd}, {"__close", 0, make_io_fd}, {"tell", 0, make_io_fd}, {"filelength", 0, make_io_fd},
    {"isatty", 0, make_io_fd}, {"__GetIOMode", 0, make_io_fd}, {"__CloseFileSemaphore", 0, make_io_fd},
    {"read", 0, make_io_read}, {"__qread", 0, make_io_read}, {"write", 0, make_io_write}, {"__qwrite", 0, make_io_write},
    {"lseek", 0, make_lseek}, {"remove", 0, make_io_name}, {"remove_44c971", 0, make_io_name},
    {"access", 0, make_io_name}, {"chdir", 0, make_io_name},
    {"__set_errno", 0, make_io_regs}, {"__set_doserrno", 0, make_io_regs}, {"__set_errno_dos", 0, make_io_regs},
    {"__set_errno_nt", 0, make_io_regs}, {"__set_EDOM", 0, make_io_regs}, {"__set_ERANGE", 0, make_io_regs},
    {"getpid", 0, make_io_regs}, {"__next_file_id", 0, make_io_regs}, {"__POSIXHandles_full", 0, make_io_regs},
    {"__allocPOSIXHandle", 0, make_io_regs}, {"__setOSHandle", 0, make_io_regs}, {"__freePOSIXHandle", 0, make_io_regs},
    {"__initPOSIXHandles", 0, make_io_regs}, {"__SetIOMode", 0, make_set_io_mode},
    {"__GetNTAccessAttr", 0, make_nt_attr}, {"__GetNTShareAttr", 0, make_nt_attr},
    {"mem_malloc", 0, make_mem_malloc}, {"mem_internal_malloc", 0, make_mem_internal_malloc},
    {"mem_calloc", 0, make_mem_calloc}, {"mem_realloc", 0, make_mem_realloc}, {"mem_free", 0, make_mem_free},
    {"mem_strdup", 0, make_mem_strdup}, {"mem_check_total", 0, make_mem_check_total},
    {"mem_get_total", 0, make_mem_any}, {"mem_set_procs", 0, make_mem_any},
    {"mem_set_print_error_func", 0, make_mem_any}, {"mem_stub_41848b", 0, make_mem_any},
    {"mem_stub_4184a6", 0, make_mem_any}, {"mem_stub_4184bb", 0, make_mem_any},
    {"mem_stub_418735", 0, make_mem_any}, {"mem_stub_418756", 0, make_mem_any},
    {"mem_default_malloc", 0, make_mem_default_malloc}, {"mem_default_realloc", 0, make_mem_default_realloc},
    {"mem_default_free", 0, make_mem_default_free}, {"mem_print_error", 0, make_mem_print_error},
    {"malloc", 0, make_malloc}, {"free", 0, make_free}, {"realloc", 0, make_realloc},
    {"calloc", 0, make_calloc}, {"_msize", 0, make_msize}, {"_expand", 0, make_expand},
    {"_heapshrink", 0, make_heapshrink}, {"_heapenable", 0, make_heapenable},
    {"sscanf", 0, make_sscanf}, {"vsscanf", 0, make_vsscanf},
    {"sprintf", 0, make_sprintf}, {"vsprintf", 0, make_vsprintf},
    {"abs", 0, make_int}, {"atoi", 0, make_atoi}, {"itoa", 0, make_itoa},
    {"memcmp", 0, make_memcmp},
    {"memcpy", 0, [](Rng& r, FuzzCase& c) { mem3(r, c, true); }},
    {"memmove", 0, [](Rng& r, FuzzCase& c) { mem3(r, c, true); }},
    {"memset", 0, make_memset},
    {"strcat", 0, make_strcat}, {"strchr", 0, make_strchr}, {"strrchr", 0, make_strchr},
    {"strcmp", 0, str2}, {"stricmp", 0, str2}, {"strncmp", 0, str2}, {"strnicmp", 0, str2},
    {"strcpy", 0, make_strcpy}, {"strncpy", 0, make_strncpy}, {"strlen", 0, [](Rng& r, FuzzCase& c) { str1(r, c); }},
    {"strstr", 0, make_strstr}, {"strupr", 0, [](Rng& r, FuzzCase& c) { str1(r, c); }},
    {"tolower", 0, make_char}, {"toupper", 0, make_char},
    {"rand", 0, make_rand}, {"srand", 0, make_rand},
    {"qsort", 200000, make_qsort},
    {"map_cell", 0, make_map_cell},
    {"power_reveal", 0, make_world},
    {"power_place", 0, make_world},
    {"power_at", 0, make_world},
    {"power_net_take", 0, make_world},
    {"power_net_set", 0, make_world},
    {"power_move_hidden", 0, make_world},
    {"power_scatter_cross", 0, make_world},
    {"power_draw_icon", 0, make_world},
    {"flame_add", 0, make_world},
    {"flame_at", 0, make_world},
    {"map_walkable", 0, make_world},
    {"map_draw_tile", 0, make_world},
    {"map_set_cell_raw", 0, make_world},
    {"map_set_cell_redraw", 0, make_world},
    {"map_draw_tile_as", 0, make_world},
    {"map_set_cell", 0, make_world},
    {"map_set_cross", 0, make_world},
    {"map_set_cross_redraw", 0, make_world},
    {"map_cell@world", 0, make_world},
    {"power_free", 0, make_world},
    {"power_clear", 0, make_world},
    {"power_update_draw", 0, make_world},
    {"power_init", 0, make_world},
    {"power_distribute", 0, make_world},
    {"flame_free", 0, make_world},
    {"flame_clear", 0, make_world},
    {"flame_update_draw", 0, make_world},
    {"flame_init", 0, make_world},
    {"map_draw_all", 0, make_world},
    {"map_blit_dirty", 0, make_world},
    {"map_free", 0, make_world},
    {"map_init", 0, make_world},
    {"map_generate", 0, make_world},
    {"clock_init", 0, make_world},
    {"clock_reset", 0, make_world},
    {"clock_start", 0, make_world},
    {"clock_stop", 0, make_world},
    {"clock_get_remaining", 0, make_world},
    {"clock_get_elapsed", 0, make_world},
    {"effect_anim_update", 0, make_world},
    {"clock_update_draw", 0, make_world_client},
    {"clock_expired", 0, make_world_client},
    {"extra_update_draw", 0, make_world_client},
    {"map_col_to_px", 0, make_world_px},
    {"map_row_to_px", 0, make_world_px},
    {"map_px_offset_x", 0, make_world_px},
    {"map_px_offset_y", 0, make_world_px},
    {"map_px_to_col", 0, make_world_px},
    {"map_px_to_row", 0, make_world_px},
    {"ani_seqno_to_frameno", 0, make_world_seq},
    {"ani_seqno_stateno_get_offsets", 0, make_world_seq},
    {"power_type_name", 0, make_world_name},
    {"power_is_exclusive", 0, make_world_name},
    {"power_spawn_random", 0, make_world_name},
    {"power_drop", 0, make_world_name},
    {"clock_set_limit", 0, make_world_num},
    {"clock_set_remaining", 0, make_world_num},
    {"power_mark_taken", 0, make_world_power_rec},
    {"power_remove", 0, make_world_power_rec},
    {"flame_remove", 0, make_world_flame_rec},
    {"flame_update_draw@edge", 0, make_world_flame_edge}, {"extra_update_draw@warp", 0, make_world_warp}, {"map_generate@density", 0, make_world_generate},
    {"bomb_at", 0, make_bomb},
    {"bomb_can_enter_cell", 0, make_bomb},
    {"bomb_cell_free", 0, make_bomb},
    {"bombs_alloc", 0, make_bomb},
    {"bombs_reset", 0, make_bomb},
    {"bombs_free", 0, make_bomb},
    {"bombs_schedule_next_dud", 0, make_bomb},
    {"bombs_init", 0, make_bomb},
    {"bomb_start_kick", 0, make_bomb_rec},
    {"bomb_kick", 0, make_bomb_rec},
    {"bomb_free", 0, make_bomb_rec},
    {"bomb_start_punch", 0, make_bomb_rec},
    {"bomb_punch", 0, make_bomb_rec},
    {"bombs_queue_explode", 0, make_bomb_rec},
    {"bombs_count_owned", 0, make_bomb_owner},
    {"bombs_stop_rolling_owned", 0, make_bomb_owner},
    {"player_detonate_trigger_bomb", 0, make_bomb_owner},
    {"player_untrigger_bombs", 0, make_bomb_owner},
    {"bomb_type_name", 0, make_bomb_owner},
    {"bomb_net_kick", 0, make_bomb_id},
    {"bomb_net_remove", 0, make_bomb_id},
    {"bomb_net_punch", 0, make_bomb_id},
    {"bomb_net_set_pos", 0, make_bomb_id},
    {"bomb_net_explode", 0, make_bomb_id},
    {"bomb_place", 0, make_bomb_place},
    {"player_punch_bomb", 0, make_bomb_player},
    {"player_grab_bomb", 0, make_bomb_grab},
    {"bombs_influence_get", 0, make_bomb_influence},
    {"bombs_influence_set", 0, make_bomb_influence},
    {"bombs_pending_alloc", 0, make_bomb_pending},
    {"bombs_pending_free", 0, make_bomb_pending},
    {"bombs_pending_age", 0, make_bomb_pending},
    {"bombs_pending_find", 0, make_bomb_pending_id},
    {"bomb_update", 0, make_bomb_update_x87},
    {"bombs_update_early", 0, make_bomb_update},
    {"bombs_update_late", 0, make_bomb_update},
    {"you_enforce_powerup_limits", 0, make_you_p},
    {"you_cure_diseases", 0, make_you_p},
    {"you_getinput", 0, make_you_p},
    {"player_step", 0, make_you_p},
    {"you_spawn_sparkle", 0, make_you_p},
    {"you_bomb_on_head", 0, make_you_p},
    {"player_update", 0, make_you_p},
    {"you_die", 0, make_you_p},
    {"you_kill", 0, make_you_p},
    {"you_catch_disease", 0, make_you_catch},
    {"you_enforce_powerup_limit", 0, make_you_p},
    {"player_pick_random_target", 0, make_you_p},
    {"you_pickup_powerup", 0, make_you_pickup},
    {"you_drop_bomb", 0, make_you_drop},
    {"you_update_all", 0, make_you_none},
    {"you_clear_controls", 0, make_you_none},
    {"you_clear_network_controls", 0, make_you_none},
    {"you_assign_default_controls", 0, make_you_none},
    {"you_init", 0, make_you_none},
    {"you_free", 0, make_you_none},
    {"you_reset_round", 0, make_you_none},
    {"you_shuffle_start_positions", 0, make_you_none},
    {"you_count_active", 0, make_you_none},
    {"you_get_alive_humans", 0, make_you_none},
    {"you_get_alive_count", 0, make_you_none},
    {"you_count_control_conflicts", 0, make_you_none},
    {"you_resolve_control_conflicts", 0, make_you_none},
    {"you_no_humans", 0, make_you_none},
    {"players_save_controls", 0, make_you_none},
    {"players_restore_controls", 0, make_you_none},
    {"player_reserve_ai_slot", 0, make_you_none},
    {"you_count_sides", 0, make_you_none},
    {"you_award_winner", 0, make_you_none},
    {"you_die_remote", 0, make_you_i},
    {"you_get_points", 0, make_you_i},
    {"you_get_kills", 0, make_you_i},
    {"you_add_points", 0, make_you_i},
    {"you_get_team", 0, make_you_i},
    {"you_set_team", 0, make_you_i},
    {"you_set_control", 0, make_you_i},
    {"you_cycle_control", 0, make_you_i},
    {"player_set_field_6a", 0, make_you_i},
    {"player_set_field_6c", 0, make_you_i},
    {"player_set_watched", 0, make_you_i},
    {"player_is_active_alive", 0, make_you_i},
    {"you_drop_network_player", 0, make_you_i9},
    {"player_release_ai_slot", 0, make_you_i9},
    {"you_get_control", 0, make_you_ptrs},
    {"you_find_winner", 0, make_you_winner},
    {"player_set_name", 0, make_you_src},
    {"player_set_net_info", 0, make_you_set_net},
    {"you_player_at_cell", 0, make_you_cell},
    {"you_local_player_at_cell", 0, make_you_cell},
    {"you_cell_clear_of_players", 0, make_you_cell},
    {"ai_behave_bomb_player", 0, make_ai_p},
    {"ai_behave_bomb_bricks", 0, make_ai_p},
    {"ai_behave_escape_danger", 0, make_ai_p},
    {"ai_behave_dodge_bombs", 0, make_ai_p},
    {"ai_behave_chase_player", 0, make_ai_p},
    {"ai_behave_seek_powerup", 0, make_ai_p},
    {"ai_behave_trigger", 0, make_ai_p},
    {"ai_behave_punch_bomb", 0, make_ai_p},
    {"ai_behave_random_step", 0, make_ai_p},
    {"ai_avoid_flame", 0, make_ai_p},
    {"ai_behave_wander", 0, make_ai_p},
    {"ai_behave_patrol", 0, make_ai_p},
    {"ai_think", 0, make_ai_think},
    {"ai_find_bomb_in_line", 0, make_ai_cell},
    {"ai_most_open_dir", 0, make_ai_cell},
    {"ai_cell_open", 0, make_ai_cell},
    {"ai_cell_safe", 0, make_ai_cell},
    {"search_set_cell", 0, make_ai_cell},
    {"search_get_cell", 0, make_ai_cell},
    {"search_path_to", 0, make_ai_search},
    {"search_find_safe_cell", 0, make_ai_search_safe},
    {"search_find_powerup", 0, make_ai_search_safe},
    {"ai_danger_map", 0, make_ai_none},
    {"search_reset_grid", 0, make_ai_none},
    {"search_alloc_walker", 0, make_ai_none},
    {"search_shutdown", 0, make_ai_none},
    {"search_init", 0, make_ai_none},
    {"ai_shutdown", 0, make_ai_none},
    {"ai_init", 0, make_ai_none},
    {"ai_reset", 0, make_ai_none},
    {"ai_shuffle_dir_offset", 0, make_ai_none},
    {"aliens_shutdown", 0, make_ai_none},
    {"aliens_init", 0, make_ai_none},
    {"aliens_clear_all", 0, make_ai_none},
    {"aliens_alloc", 0, make_ai_none},
    {"aliens_stop", 0, make_ai_none},
    {"aliens_reset", 0, make_ai_none},
    {"aliens_spawn_random", 0, make_ai_none},
    {"aliens_update_all", 0, make_ai_none},
    {"aliens_update_one", 0, make_ai_alien},
    {"aliens_cell_passable", 0, make_ai_alien_cell},
    {"aliens_spawn_rovers", 0, make_ai_spawn},
    {"aliens_spawn_ghosts", 0, make_ai_spawn},
    {"campaign_end", 0, make_flow},
    {"campaign_start_stage", 0, make_flow},
    {"campaign_check_stage_end", 0, make_flow},
    {"campaign_reset_clear_timer", 0, make_flow},
    {"stats_save", 0, make_flow},
    {"stats_init", 0, make_flow},
    {"roulette_get_result", 0, make_flow},
    {"roulette_shutdown", 0, make_flow},
    {"roulette_init", 0, make_flow},
    {"arena_set_paused", 0, make_flow},
    {"arena_regrow_bricks", 0, make_flow},
    {"arena_enclose", 0, make_flow},
    {"arena_frame", 0, make_flow},
    {"match_net_abort", 0, make_flow},
    {"debug_hex_dump", 0, make_flow_hex},
    {"roulette_slot_x", 0, make_flow_slot},
    {"roulette_slot_y", 0, make_flow_slot},
    {"menu_flush_input", 0, make_menu},
    {"misc_progress", 0, make_menu},
    {"misc_debug_reset", 0, make_menu},
    {"misc_draw_cursor", 0, make_menu},
    {"misc_delay", 0, make_menu},
    {"misc_draw_help_hint", 0, make_menu},
    {"misc_team_color", 0, make_menu},
    {"misc_load_glue_background", 0, make_menu},
    {"misc_draw_watermark", 0, make_menu},
    {"misc_draw_watermark_now", 0, make_menu},
    {"misc_noop", 0, make_menu},
    {"options_draw_field_preview", 0, make_menu},
    {"options_cycle_playtime", 0, make_menu},
    {"options_playtime_text", 0, make_menu},
    {"game_settings_save", 0, make_menu},
    {"game_settings_restore", 0, make_menu},
    {"editor_shutdown", 0, make_menu},
    {"editor_init", 0, make_menu},
    {"editor_enter", 0, make_menu},
    {"editor_leave", 0, make_menu},
    {"editor_draw_grid", 0, make_menu},
    {"editor_draw_title", 0, make_menu},
    {"menu_queue_key", 0, make_menu_key},
    {"misc_data_path", 0, make_menu_path},
    {"misc_progress_title", 0, make_menu_title},
    {"misc_debug_init", 0, make_menu_debug},
    {"cfg_get_info", 0, make_menu_cfg},
    {"editor_tile_frame", 0, make_menu_tile},
    {"gnw_build_normalized_keys", 0, make_plat_keys},
    {"gnw_get_shift_for_bit_mask", 0, make_plat_mask},
    {"gnw_set_focus_func", 0, make_plat_any},
    {"gnw_get_start_mode", 0, make_plat_any},
    {"gnw_dd_set_palette", 0, make_plat_palette},
    {"gnw_dd_get_palette", 0, make_plat_palette},
    {"gnw_show_rect_8", 0, make_plat_rect},
    {"gnw_show_rect_8to16", 0, make_plat_rect},
    {"gnw_show_rect_8to16_stack", 0, make_plat_rect},
    {"gnw_show_rect_8to16_key", 0, make_plat_rect},
    {"install_set_cursor", 0, make_install_set},
    {"install_cursor_home", 0, make_install_set},
    {"install_set_home", 0, make_install_set},
    {"install_set_color", 0, make_install_set},
    {"install_set_window", 0, make_install_set},
    {"install_set_cursor_x", 0, make_install_set},
    {"install_set_cursor_y", 0, make_install_set},
    {"install_get_cursor_x", 0, make_install_set},
    {"install_get_cursor_y", 0, make_install_set},
    {"install_printf", 0, make_install_printf},
    {"install_main", 0, make_install_main},
    {"net1_stats_tick", 0, make_net},
    {"net1_set_mode", 0, make_net},
    {"net1_get_mode", 0, make_net},
    {"net1_next_seq", 0, make_net},
    {"net1_alloc_resend", 0, make_net},
    {"net1_free_resend", 0, make_net_resend},
    {"net1_reset_queues", 0, make_net},
    {"net1_drop_resends_of_type", 0, make_net},
    {"net1_remove_node", 0, make_net},
    {"net1_is_our_session", 0, make_net_rec},
    {"net1_reset_counters", 0, make_net},
    {"net1_local_address", 0, make_net},
    {"net1_clear_out_packet", 0, make_net},
    {"net1_flush", 0, make_net},
    {"net1_append_message", 0, make_net_p_edx},
    {"net1_send", 0, make_net_p_edx},
    {"net1_recv_nop", 0, make_net_rec},
    {"net1_recv_invalid", 0, make_net_rec},
    {"net1_set_handler", 0, make_net},
    {"net1_init_handlers", 0, make_net},
    {"net1_get_game_node", 0, make_net},
    {"net1_get_game_name", 0, make_net},
    {"net1_get_game_players", 0, make_net},
    {"net1_get_client_node", 0, make_net},
    {"net1_get_client_name", 0, make_net},
    {"net1_clear_game_list", 0, make_net},
    {"net1_clear_clients", 0, make_net},
    {"net1_is_available", 0, make_net},
    {"net1_get_info_buf", 0, make_net},
    {"net1_set_joined", 0, make_net},
    {"net1_get_joined", 0, make_net},
    {"net1_set_host_node", 0, make_net},
    {"net1_get_host_node", 0, make_net},
    {"net1_clear_start_flag", 0, make_net},
    {"net1_get_start_flag", 0, make_net},
    {"net_get_player_state", 0, make_net_ps},
    {"net1_set_player_state", 0, make_net},
    {"net1_clear_ready", 0, make_net},
    {"net1_all_clients_ready", 0, make_net},
    {"net1_clear_go", 0, make_net},
    {"net1_get_go", 0, make_net},
    {"net1_set_scheme_choice", 0, make_net},
    {"net1_get_scheme_choice", 0, make_net},
    {"net1_set_win_count", 0, make_net},
    {"net1_get_win_count", 0, make_net},
    {"net1_get_my_node", 0, make_net},
    {"net1_get_game_id", 0, make_net},
    {"net1_draw_status", 0, make_net},
    {"net1_get_player_name", 0, make_net},
    {"net1_set_player_name", 0, make_net_p_eax},
    {"net1_count_clients", 0, make_net},
    {"net1_on_game_advert", 0, make_net_rec},
    {"net1_on_host_gone", 0, make_net_rec},
    {"net1_on_host_gone_msg", 0, make_net_rec},
    {"net1_on_join_accepted", 0, make_net_rec},
    {"net1_on_join_request", 0, make_net_rec},
    {"net1_on_node_list", 0, make_net_rec},
    {"net1_on_client_leave", 0, make_net_rec},
    {"net1_player_intype", 0, make_net_rec},
    {"net1_on_player_team", 0, make_net_rec},
    {"net1_on_menu_key", 0, make_net_rec},
    {"net1_on_client_notice", 0, make_net_rec},
    {"net1_on_player_state", 0, make_net_rec},
    {"net1_on_cell_raw", 0, make_net_rec},
    {"net1_on_map_row_request", 0, make_net_rec},
    {"net1_on_bomb_create", 0, make_net_rec},
    {"net1_on_bomb_update", 0, make_net_rec},
    {"net1_on_client_ready", 0, make_net_rec},
    {"net1_on_powerup_set", 0, make_net_rec},
    {"net1_on_powerup_row_request", 0, make_net_rec},
    {"net1_on_extra", 0, make_net_rec},
    {"net1_on_extra_block", 0, make_net_rec},
    {"net1_on_extra_request", 0, make_net_rec},
    {"net1_on_extra_end", 0, make_net_rec},
    {"net1_on_bomb_position", 0, make_net_rec},
    {"net1_on_host_alive", 0, make_net_rec},
    {"net1_on_lobby_level", 0, make_net_rec},
    {"net1_on_lobby_wins", 0, make_net_rec},
    {"net1_on_game_state", 0, make_net_rec},
    {"net1_on_match_decided", 0, make_net_rec},
    {"net1_on_map_row", 0, make_net_rec},
    {"net1_on_powerup_row", 0, make_net_rec},
    {"net1_on_ack", 0, make_net_rec},
    {"net1_on_set_clock", 0, make_net_rec},
    {"net1_on_node_quit", 0, make_net_rec},
    {"net1_on_powerup_destroy", 0, make_net_rec},
    {"net1_on_set_cell", 0, make_net_rec},
    {"net1_on_options", 0, make_net_rec},
    {"net1_on_player_score", 0, make_net_rec},
    {"net1_on_player_powers", 0, make_net_rec},
    {"net1_on_player_disease", 0, make_net_rec},
    {"net1_on_start_positions", 0, make_net_rec},
    {"net1_on_bomb_punch", 0, make_net_rec},
    {"net1_on_field", 0, make_net_rec},
    {"net1_on_kface_player", 0, make_net_rec},
    {"net1_on_values", 0, make_net_values},
    {"net1_on_bomb_remove", 0, make_net_rec},
    {"net1_send_game_advert", 0, make_net},
    {"net1_send_game_closed", 0, make_net},
    {"net1_send_game_closed2", 0, make_net},
    {"net1_send_join_request", 0, make_net},
    {"net1_send_join_accept", 0, make_net},
    {"net1_send_node_list", 0, make_net},
    {"net1_send_player_intype", 0, make_net},
    {"net1_send_player_team", 0, make_net},
    {"net1_send_player_state", 0, make_net},
    {"net1_send_key", 0, make_net},
    {"net1_send_bomb_drop", 0, make_net},
    {"net1_send_bomb_update", 0, make_net},
    {"net1_send_map_column", 0, make_net},
    {"net1_send_map_cell", 0, make_net},
    {"net1_send_map_request", 0, make_net},
    {"net1_send_power_column", 0, make_net},
    {"net1_send_power_place", 0, make_net},
    {"net1_send_power_request", 0, make_net},
    {"net1_send_extra", 0, make_net},
    {"net1_send_extras_block", 0, make_net_p_eax},
    {"net1_send_extras_request", 0, make_net},
    {"net1_send_extras_count", 0, make_net},
    {"net1_send_ready", 0, make_net},
    {"net1_send_bomb_move", 0, make_net},
    {"net1_send_player_killed", 0, make_net},
    {"net1_send_go", 0, make_net},
    {"net1_send_round_abort", 0, make_net},
    {"net1_send_ack", 0, make_net},
    {"net1_send_clock", 0, make_net},
    {"net1_send_power_remove", 0, make_net},
    {"net1_send_bomb_release", 0, make_net},
    {"net1_send_map_set", 0, make_net},
    {"net1_send_game_settings", 0, make_net},
    {"net1_send_player_score", 0, make_net},
    {"net1_send_player_powers", 0, make_net_p_edx},
    {"net1_send_player_disease", 0, make_net_p_ecx},
    {"net1_send_start_locations", 0, make_net},
    {"net1_send_bomb_kick", 0, make_net},
    {"net1_send_bomb_push", 0, make_net},
    {"net1_send_level", 0, make_net},
    {"net1_send_selected_player", 0, make_net},
    {"net1_send_values", 0, make_net_p_eax},
    {"netdrv_open", 0, make_net_drv},
    {"netdrv_close", 0, make_net_drv},
    {"netdrv_select", 0, make_net_drv},
    {"netdrv_error_string", 0, make_net_drv},
    {"netdrv_set_print_hook", 0, make_net_drv},
    {"netdrv_null_init", 0, make_net_drv},
    {"netdrv_null_unsupported", 0, make_net_drv},
    {"netdrv_null_entry_1", 0, make_net_drv},
    {"netdrv_null_entry_2", 0, make_net_drv},
    {"netdrv_null_entry_3", 0, make_net_drv},
    {"netdrv_null_entry_4", 0, make_net_drv},
    {"netdrv_null_entry_5", 0, make_net_drv},
    {"netdrv_null_entry_6", 0, make_net_drv},
    {"netdrv_stub_zero", 0, make_net_drv},
    {"netdrv_print_hook_set", 0, make_net_drv},
    {"ipx_close", 0, make_net_drv},
    {"ipx_send", 0, make_net_drv},
    {"ipx_receive", 0, make_net_drv},
    {"ipx_get_address", 0, make_net_drv},
    {"ipx_get_local_address", 0, make_net_p_eax},
    {"ipx_poll", 0, make_net_drv},
    {"ipx_last_error", 0, make_net_drv},
    {"ipx_setsockopt", 0, make_net_drv},
    {"extra_send_block", 0, make_net},
    {"extra_net_end", 0, make_net},
    {"misc_net_start_delay", 0, make_net},
    {"menu_request_player_resend", 0, make_net},
    {"ani_frame_info", 0, make_ani_frame_info},
    {0},
};
const FuzzTarget* fuzz_targets() { return k_targets; }
