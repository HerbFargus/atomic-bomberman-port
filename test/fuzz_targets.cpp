// fuzz -- the input generators, one per rewrite. Each fills in arguments and the game state the
// function reads, from the random source, within what the game can produce.
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <string.h>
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
    switch (r.range(0, 7)) {
    case 0: return (double)r.range(-1000, 1000);
    case 1: return r.range(-100000, 100000) / 1000.0;
    case 2: return (double)(int)r.next() / (double)(r.next() | 1);
    case 3: return (r.next() / 4294967296.0) * 1e20 * (r.chance(50) ? 1 : -1);
    case 4: return (r.next() / 4294967296.0) * 1e-6;
    case 5: return r.chance(50) ? 0.0 : -0.0;
    case 6: return 0.5 + r.range(-3, 3);              // halfway cases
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
    static const char convs[] = "ssssuuuudddiioxxXXccpneEfgG%";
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

static const FuzzTarget k_targets[] = {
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
    {"rand", 0, [](Rng&, FuzzCase&) {}}, {"srand", 0, make_int},
    {"qsort", 200000, make_qsort},
    {"map_cell", 0, make_map_cell},
    {"ani_frame_info", 0, make_ani_frame_info},
    {0},
};
const FuzzTarget* fuzz_targets() { return k_targets; }
