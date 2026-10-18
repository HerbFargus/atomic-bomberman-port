// plat_test -- the platform API's kernel32 shims (hook/plat_kernel32.cpp) against real kernel32, and its winmm
// shims (hook/plat_winmm.cpp) against real winmm (the clock, the periods, the multimedia timer, the joysticks
// with no gamepad attached; timing compared within tolerances).
//
// Every check makes the same calls through the real function and through the shim and compares what comes
// back: results, the last error (set to a sentinel before each call, so "left alone" is checked too), the
// buffers filled, the files and directories left behind. File calls run in two scratch directories under
// %TEMP% (real\ and shim\, built identically), with paths in random letter case, separators and forms
// (absolute, relative, drive-relative), from two working directories. Each random run is repeated with the
// shims' path resolver forced to list every directory (the Linux path).
//
//   test\build\plat_test.exe [-seed n] [-steps n] [-runs n] [-v] [-winmm]   (-winmm: only the winmm part)
//
// Exit code: the number of mismatches (0: all identical). Documented, intentional differences are counted
// apart and not failures: handle VALUES, cAlternateFileName (8.3 aliases), creation / access times.
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include "../hook/plat.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <string>
#include <vector>
#include <random>
#include <algorithm>
#include <atomic>

// ---- the two kernel32s ----------------------------------------------------------------------------------
struct Api {
    const char* name;
    HANDLE(WINAPI* CreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
    BOOL(WINAPI* ReadFile)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
    BOOL(WINAPI* WriteFile)(HANDLE, LPCVOID, DWORD, LPDWORD, LPOVERLAPPED);
    DWORD(WINAPI* SetFilePointer)(HANDLE, LONG, PLONG, DWORD);
    BOOL(WINAPI* CloseHandle)(HANDLE);
    DWORD(WINAPI* GetFileType)(HANDLE);
    BOOL(WINAPI* DeleteFileA)(LPCSTR);
    DWORD(WINAPI* GetFileAttributesA)(LPCSTR);
    BOOL(WINAPI* SetCurrentDirectoryA)(LPCSTR);
    HANDLE(WINAPI* FindFirstFileA)(LPCSTR, LPWIN32_FIND_DATAA);
    BOOL(WINAPI* FindNextFileA)(HANDLE, LPWIN32_FIND_DATAA);
    BOOL(WINAPI* FindClose)(HANDLE);
    HANDLE(WINAPI* GetStdHandle)(DWORD);
    BOOL(WINAPI* SetStdHandle)(DWORD, HANDLE);
    BOOL(WINAPI* SetConsoleCtrlHandler)(PHANDLER_ROUTINE, BOOL);
    DWORD(WINAPI* GetCurrentProcessId)();
    void(WINAPI* Sleep)(DWORD);
    void(WINAPI* ExitProcess)(UINT);
    HANDLE(WINAPI* CreateMutexA)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
    DWORD(WINAPI* GetLastError)();
    void(WINAPI* SetLastError)(DWORD);
    void(WINAPI* GetLocalTime)(LPSYSTEMTIME);
    DWORD(WINAPI* GetTimeZoneInformation)(LPTIME_ZONE_INFORMATION);
    BOOL(WINAPI* FileTimeToLocalFileTime)(const FILETIME*, LPFILETIME);
    BOOL(WINAPI* LocalFileTimeToFileTime)(const FILETIME*, LPFILETIME);
    BOOL(WINAPI* FileTimeToDosDateTime)(const FILETIME*, LPWORD, LPWORD);
    BOOL(WINAPI* DosDateTimeToFileTime)(WORD, WORD, LPFILETIME);
    LPVOID(WINAPI* VirtualAlloc)(LPVOID, SIZE_T, DWORD, DWORD);
    BOOL(WINAPI* VirtualFree)(LPVOID, SIZE_T, DWORD);
    HGLOBAL(WINAPI* GlobalAlloc)(UINT, SIZE_T);
    HGLOBAL(WINAPI* GlobalFree)(HGLOBAL);
};
#define R(f) ::f
static const Api k_real = {"real", R(CreateFileA), R(ReadFile), R(WriteFile), R(SetFilePointer), R(CloseHandle),
    R(GetFileType), R(DeleteFileA), R(GetFileAttributesA), R(SetCurrentDirectoryA), R(FindFirstFileA),
    R(FindNextFileA), R(FindClose), R(GetStdHandle), R(SetStdHandle), R(SetConsoleCtrlHandler),
    R(GetCurrentProcessId), R(Sleep), R(ExitProcess), R(CreateMutexA), R(GetLastError), R(SetLastError),
    R(GetLocalTime), R(GetTimeZoneInformation), R(FileTimeToLocalFileTime), R(LocalFileTimeToFileTime),
    R(FileTimeToDosDateTime), R(DosDateTimeToFileTime), R(VirtualAlloc), R(VirtualFree), R(GlobalAlloc),
    R(GlobalFree)};
#define S(f) reinterpret_cast<decltype(Api::f)>(&plat::f)
static const Api k_shim = {"shim", S(CreateFileA), S(ReadFile), S(WriteFile), S(SetFilePointer), S(CloseHandle),
    S(GetFileType), S(DeleteFileA), S(GetFileAttributesA), S(SetCurrentDirectoryA), S(FindFirstFileA),
    S(FindNextFileA), S(FindClose), S(GetStdHandle), S(SetStdHandle), S(SetConsoleCtrlHandler),
    S(GetCurrentProcessId), S(Sleep), S(ExitProcess), S(CreateMutexA), S(GetLastError), S(SetLastError),
    S(GetLocalTime), S(GetTimeZoneInformation), S(FileTimeToLocalFileTime), S(LocalFileTimeToFileTime),
    S(FileTimeToDosDateTime), S(DosDateTimeToFileTime), S(VirtualAlloc), S(VirtualFree), S(GlobalAlloc),
    S(GlobalFree)};

// ---- reporting -------------------------------------------------------------------------------------------
static int g_bad, g_checks, g_noted;
static bool g_verbose;
static std::string fmt(const char* f, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, f);
    vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}
static void compare(const std::string& what, const std::string& real, const std::string& shim) {
    g_checks++;
    if (real == shim) {
        if (g_verbose) printf("  ok   %s: %s\n", what.c_str(), real.c_str());
        return;
    }
    g_bad++;
    if (g_bad <= 400) printf("MISMATCH %s\n   real: %s\n   shim: %s\n", what.c_str(), real.c_str(), shim.c_str());
}
static const DWORD k_sentinel = 0xbeef;
static void arm(const Api& k) { k.SetLastError(k_sentinel); }
static std::string err(const Api& k) {
    DWORD e = k.GetLastError();
    return e == k_sentinel ? std::string("err=-") : fmt("err=%lu", e);
}
static std::string hstr(HANDLE h) {
    return h == INVALID_HANDLE_VALUE ? "INVALID" : h == 0 ? "NULL" : "H";
}

// ---- scratch directories ------------------------------------------------------------------------------
static std::string g_root, g_dirs[2];   // [0] real, [1] shim

static void rm_tree(const std::string& dir) {
    WIN32_FIND_DATAA d;
    HANDLE h = ::FindFirstFileA((dir + "\\*").c_str(), &d);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(d.cFileName, ".") || !strcmp(d.cFileName, "..")) continue;
            std::string p = dir + "\\" + d.cFileName;
            ::SetFileAttributesA(p.c_str(), FILE_ATTRIBUTE_NORMAL);
            if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) rm_tree(p);
            else ::DeleteFileA(p.c_str());
        } while (::FindNextFileA(h, &d));
        ::FindClose(h);
    }
    ::RemoveDirectoryA(dir.c_str());
}
static void put_file(const std::string& path, const char* text) {
    HANDLE h = ::CreateFileA(path.c_str(), GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    DWORD n;
    ::WriteFile(h, text, (DWORD)strlen(text), &n, 0);
    ::CloseHandle(h);
}
static void build_tree(const std::string& d) {
    rm_tree(d);
    ::CreateDirectoryA(d.c_str(), 0);
    ::CreateDirectoryA((d + "\\Sub1").c_str(), 0);
    ::CreateDirectoryA((d + "\\sub2").c_str(), 0);
    ::CreateDirectoryA((d + "\\Sub1\\Deep").c_str(), 0);
    put_file(d + "\\alpha.txt", "the alpha file\r\nline two\r\n");
    put_file(d + "\\Beta.DAT", "BETA");
    put_file(d + "\\GAMMA.sch", "gamma scheme data, a little longer than the others to read past");
    put_file(d + "\\delta", "");
    put_file(d + "\\Eps.Sc", "e");
    put_file(d + "\\zeta.SCH", "zeta");
    put_file(d + "\\a.b", "ab");
    put_file(d + "\\x_y.t", "xy");
    put_file(d + "\\Sub1\\inner.Txt", "inner");
    put_file(d + "\\Sub1\\ZZ.sch", "zz");
    put_file(d + "\\Sub1\\Deep\\low.sch", "low");
    put_file(d + "\\sub2\\Two.dat", "two");
}
// the whole tree, as real kernel32 sees it: names (exact case), attributes, sizes, contents
static std::string dump_tree(const std::string& dir, const std::string& rel = "") {
    std::vector<std::string> lines;
    WIN32_FIND_DATAA d;
    HANDLE h = ::FindFirstFileA((dir + "\\*").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return "<none>";
    do {
        if (!strcmp(d.cFileName, ".") || !strcmp(d.cFileName, "..")) continue;
        std::string p = dir + "\\" + d.cFileName, r = rel + d.cFileName;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            lines.push_back(fmt("%s/ %lx", r.c_str(), d.dwFileAttributes) + "{" + dump_tree(p, r + "/") + "}");
            continue;
        }
        std::string data;
        HANDLE f = ::CreateFileA(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
        if (f != INVALID_HANDLE_VALUE) {
            char buf[4096];
            DWORD n;
            while (::ReadFile(f, buf, sizeof buf, &n, 0) && n) data.append(buf, n);
            ::CloseHandle(f);
        } else data = "<unreadable>";
        std::string hex;
        for (unsigned char c : data) hex += fmt("%02x", c);
        lines.push_back(fmt("%s %lx %lu ", r.c_str(), d.dwFileAttributes, d.nFileSizeLow) + hex);
    } while (::FindNextFileA(h, &d));
    ::FindClose(h);
    std::string out;
    for (auto& l : lines) out += l + "; ";
    return out;
}

// ---- the random file sequence ------------------------------------------------------------------------
static std::mt19937 g_rng;
static uint32_t rnd(uint32_t n) { return n ? g_rng() % n : 0; }
static bool chance(int pct) { return (int)rnd(100) < pct; }

static const char* k_files[] = {"alpha.txt", "Beta.DAT", "GAMMA.sch", "delta", "Eps.Sc", "zeta.SCH", "a.b", "x_y.t",
    "Sub1\\inner.Txt", "Sub1\\ZZ.sch", "Sub1\\Deep\\low.sch", "sub2\\Two.dat", "new1.tmp", "New2.SCH", "sub2\\NeW3.dat",
    "Sub1\\Deep\\n4.txt"};
static const char* k_dirs[] = {"Sub1", "sub2", "Sub1\\Deep"};
static const char* k_odd[] = {"nodir\\x.txt", "alpha.txt\\x", "Sub1\\", "alpha.txt\\", "bad*name.txt", "q?.txt",
    "Sub1\\..\\alpha.txt", "Sub1\\.\\inner.Txt", "nodir\\deeper\\y", "Sub1\\\\inner.Txt", "alpha.txt.", "alpha.txt ",
    "bad|name", "nodir\\", "Sub1\\Deep\\..\\..\\Beta.DAT"};
static const char* k_cwds[] = {"", "Sub1", "Sub1\\Deep", "sub2"};

static std::string flip(const std::string& s) {
    std::string r = s;
    for (char& c : r)
        if (isalpha((unsigned char)c) && chance(50)) c = (char)(isupper((unsigned char)c) ? tolower(c) : toupper(c));
    return r;
}
// a path to `target` (relative to the scratch root) in one of the forms, for the side whose root is `base`
struct PathSpec {
    std::string target;     // root-relative, already case-flipped
    int form;               // 0 absolute, 1 relative to the cwd, 2 ".\" relative, 3 drive-relative
    bool flip_base, slashes;
};
static PathSpec make_spec(const std::string& target) {
    PathSpec p;
    p.target = flip(target);
    p.form = rnd(4);
    p.flip_base = chance(30);
    p.slashes = chance(20);
    return p;
}
static std::string up_from(const std::string& cwd) {
    if (cwd.empty()) return "";
    std::string r = "..\\";
    for (char c : cwd) if (c == '\\') r += "..\\";
    return r;
}
static std::string compose(const PathSpec& p, const std::string& base, const std::string& cwd) {
    std::string s;
    std::string rel = up_from(cwd) + p.target;
    switch (p.form) {
    case 0: {
        std::string b = base;
        if (p.flip_base) for (char& c : b) c = (char)(isupper((unsigned char)c) ? tolower(c) : toupper(c));
        s = b + "\\" + p.target;
        break;
    }
    case 1: s = rel; break;
    case 2: s = ".\\" + rel; break;
    default: s = base.substr(0, 2) + rel; break;           // "C:..."
    }
    if (p.slashes) for (char& c : s) if (c == '\\') c = '/';
    return s;
}

struct Side {
    const Api* k;
    std::string base;
    std::vector<HANDLE> open;          // parallel between the sides
};

static void enter(Side& s, const std::string& cwd) {
    std::string d = s.base + (cwd.empty() ? "" : "\\" + cwd);
    if (!s.k->SetCurrentDirectoryA(d.c_str())) printf("FATAL: %s can't enter %s\n", s.k->name, d.c_str());
}

// (sizes: NTFS updates a directory entry's size and times when a file's handles close, so they are compared
// only when nothing is open)
static std::string find_all(const Api& k, const std::string& pattern, bool times, int* alt_names, bool sizes = true) {
    WIN32_FIND_DATAA d;
    memset(&d, 0xcd, sizeof d);
    arm(k);
    HANDLE h = k.FindFirstFileA(pattern.c_str(), &d);
    std::string out = hstr(h) + " " + err(k);
    if (h == INVALID_HANDLE_VALUE) return out;
    for (int guard = 0; guard < 1000; guard++) {
        out += fmt(" [%s %lx", d.cFileName, d.dwFileAttributes);
        if (sizes) out += fmt(" %lu:%lu", d.nFileSizeHigh, d.nFileSizeLow);
        if (times && sizes) out += fmt(" w%08lx%08lx", d.ftLastWriteTime.dwHighDateTime, d.ftLastWriteTime.dwLowDateTime);
        out += "]";
        if (d.cAlternateFileName[0] && alt_names) ++*alt_names;
        memset(&d, 0xcd, sizeof d);
        arm(k);
        BOOL ok = k.FindNextFileA(h, &d);
        if (!ok) { out += " end " + err(k); break; }
    }
    arm(k);
    BOOL c = k.FindClose(h);
    out += fmt(" close=%d ", c) + err(k);
    return out;
}

static void close_all(Side* s) {
    for (int i = 0; i < 2; i++) {
        for (HANDLE h : s[i].open) s[i].k->CloseHandle(h);
        s[i].open.clear();
    }
}

static void random_files(uint32_t seed, int steps, bool force_scan) {
    g_rng.seed(seed);
    plat::path_force_scan(force_scan);
    build_tree(g_dirs[0]);
    build_tree(g_dirs[1]);
    Side side[2] = {{&k_real, g_dirs[0], {}}, {&k_shim, g_dirs[1], {}}};
    std::string cwd = "";
    int alt_names = 0;
    char tag[64];
    for (int step = 0; step < steps; step++) {
        sprintf(tag, "[seed %u%s step %d]", seed, force_scan ? " scan" : "", step);
        const int op = rnd(100);
        std::string res[2], what;
        // a path for this step
        std::string target;
        const int pick = rnd(100);
        if (pick < 70) target = k_files[rnd(sizeof k_files / sizeof *k_files)];
        else if (pick < 85) target = k_dirs[rnd(sizeof k_dirs / sizeof *k_dirs)];
        else target = k_odd[rnd(sizeof k_odd / sizeof *k_odd)];
        PathSpec ps = make_spec(target);
        if (op < 22) {                                                 // CreateFileA
            static const DWORD acc[] = {GENERIC_READ, GENERIC_WRITE, GENERIC_READ | GENERIC_WRITE, 0, GENERIC_READ | GENERIC_WRITE};
            DWORD a = acc[rnd(5)], sh = rnd(4), disp = chance(3) ? (chance(50) ? 0 : 6) : 1 + rnd(5);
            DWORD at = chance(4) ? FILE_ATTRIBUTE_READONLY : chance(10) ? 0 : FILE_ATTRIBUTE_NORMAL;
            HANDLE hs[2];
            for (int i = 0; i < 2; i++) {
                enter(side[i], cwd);
                std::string p = compose(ps, side[i].base, cwd);
                if (!i) what = fmt("CreateFileA(%s, %lx, %lu, %lu, %lx)", p.c_str(), a, sh, disp, at);
                arm(*side[i].k);
                hs[i] = side[i].k->CreateFileA(p.c_str(), a, sh, 0, disp, at, 0);
                res[i] = hstr(hs[i]) + " " + err(*side[i].k);
            }
            compare(std::string(tag) + " " + what, res[0], res[1]);
            const bool ok0 = hs[0] != INVALID_HANDLE_VALUE, ok1 = hs[1] != INVALID_HANDLE_VALUE;
            if (ok0 && ok1) { side[0].open.push_back(hs[0]); side[1].open.push_back(hs[1]); }
            else { if (ok0) ::CloseHandle(hs[0]); if (ok1) plat::CloseHandle(hs[1]); }
        } else if (op < 36 && !side[0].open.empty()) {                 // ReadFile
            const size_t j = rnd((uint32_t)side[0].open.size());
            DWORD n = chance(10) ? 0 : rnd(80);
            for (int i = 0; i < 2; i++) {
                char buf[128];
                memset(buf, 0xcd, sizeof buf);
                DWORD got = 0xdeadbeef;
                arm(*side[i].k);
                BOOL ok = side[i].k->ReadFile(side[i].open[j], buf, n, &got, 0);
                std::string hex;
                for (DWORD b = 0; b < n + 2 && b < sizeof buf; b++) hex += fmt("%02x", (unsigned char)buf[b]);
                res[i] = fmt("ok=%d got=%lu ", ok, got) + err(*side[i].k) + " " + hex;
            }
            compare(fmt("%s ReadFile(#%u, %lu)", tag, (unsigned)j, n), res[0], res[1]);
        } else if (op < 48 && !side[0].open.empty()) {                 // WriteFile
            const size_t j = rnd((uint32_t)side[0].open.size());
            char buf[80];
            DWORD n = chance(10) ? 0 : rnd(80);
            for (DWORD b = 0; b < n; b++) buf[b] = (char)('a' + rnd(26));
            for (int i = 0; i < 2; i++) {
                DWORD put = 0xdeadbeef;
                arm(*side[i].k);
                BOOL ok = side[i].k->WriteFile(side[i].open[j], buf, n, &put, 0);
                res[i] = fmt("ok=%d put=%lu ", ok, put) + err(*side[i].k);
            }
            compare(fmt("%s WriteFile(#%u, %lu)", tag, (unsigned)j, n), res[0], res[1]);
        } else if (op < 58 && !side[0].open.empty()) {                 // SetFilePointer
            const size_t j = rnd((uint32_t)side[0].open.size());
            DWORD method = chance(4) ? 3 + rnd(3) : rnd(3);
            LONG dist = chance(5) ? -100000 : (LONG)rnd(240) - 100;
            const bool big = chance(3);
            if (big) dist = 0x7fff0000;
            const bool with_high = chance(30);
            for (int i = 0; i < 2; i++) {
                LONG high = dist < 0 ? -1 : 0;
                arm(*side[i].k);
                DWORD r = side[i].k->SetFilePointer(side[i].open[j], dist, with_high ? &high : 0, method);
                res[i] = fmt("r=%lx high=%ld ", r, with_high ? high : 12345) + err(*side[i].k);
                if (big) side[i].k->SetFilePointer(side[i].open[j], 0, 0, FILE_BEGIN);
            }
            compare(fmt("%s SetFilePointer(#%u, %ld, %s, %lu)", tag, (unsigned)j, dist, with_high ? "&high" : "0", method),
                    res[0], res[1]);
        } else if (op < 66 && !side[0].open.empty()) {                 // CloseHandle (and the stale handle)
            const size_t j = rnd((uint32_t)side[0].open.size());
            const bool stale = chance(40);
            for (int i = 0; i < 2; i++) {
                HANDLE h = side[i].open[j];
                arm(*side[i].k);
                BOOL ok = side[i].k->CloseHandle(h);
                res[i] = fmt("ok=%d ", ok) + err(*side[i].k);
                if (stale) {
                    DWORD got = 7;
                    char b[4];
                    arm(*side[i].k);
                    BOOL r2 = side[i].k->ReadFile(h, b, 4, &got, 0);
                    res[i] += fmt(" read=%d got=%lu ", r2, got) + err(*side[i].k);
                    arm(*side[i].k);
                    BOOL c2 = side[i].k->CloseHandle(h);
                    res[i] += fmt(" close=%d ", c2) + err(*side[i].k);
                }
                side[i].open.erase(side[i].open.begin() + j);
            }
            compare(fmt("%s CloseHandle(#%u)%s", tag, (unsigned)j, stale ? " +stale" : ""), res[0], res[1]);
        } else if (op < 72) {                                          // DeleteFileA
            for (int i = 0; i < 2; i++) {
                enter(side[i], cwd);
                std::string p = compose(ps, side[i].base, cwd);
                if (!i) what = fmt("DeleteFileA(%s)", p.c_str());
                arm(*side[i].k);
                BOOL ok = side[i].k->DeleteFileA(p.c_str());
                res[i] = fmt("ok=%d ", ok) + err(*side[i].k);
            }
            compare(std::string(tag) + " " + what, res[0], res[1]);
        } else if (op < 80) {                                          // GetFileAttributesA
            for (int i = 0; i < 2; i++) {
                enter(side[i], cwd);
                std::string p = compose(ps, side[i].base, cwd);
                if (!i) what = fmt("GetFileAttributesA(%s)", p.c_str());
                arm(*side[i].k);
                DWORD a = side[i].k->GetFileAttributesA(p.c_str());
                res[i] = fmt("a=%lx ", a) + err(*side[i].k);
            }
            compare(std::string(tag) + " " + what, res[0], res[1]);
        } else if (op < 90) {                                          // a find, start to end
            static const char* dirs[] = {"", "Sub1\\", "sub2\\", "Sub1\\Deep\\", "nodir\\", "alpha.txt\\"};
            static const char* pats[] = {"*.*", "*", "*.SCH", "*.sch", "*.t?t", "?????.*", "a*", "*a*", "*.", "*.?",
                "??", "*.d*", "alpha.txt", "ALPHA.TXT", "Sub1", "b*.dat", "*.*.*", "z*", "*e*.s*", "?.b", ">.b",
                "<.sch", "delta.", "*.txt.", "", "Deep", "?", "*?", "?*.?", "*.??", "????", "*.???", "x?y.t", "x_y.?",
                "*.s", "*s", ".", ".."};
            std::string pat;
            if (chance(25)) {                                          // a made-up one
                static const char al[] = "*?.aAbBeEtTsShH";
                for (int n = 1 + rnd(5); n--;) pat += al[rnd(sizeof al - 1)];
            } else pat = pats[rnd(sizeof pats / sizeof *pats)];
            PathSpec fs = make_spec(std::string(dirs[rnd(sizeof dirs / sizeof *dirs)]) + pat);
            std::string pb[2];
            for (int i = 0; i < 2; i++) {
                enter(side[i], cwd);
                pb[i] = compose(fs, side[i].base, cwd);
                res[i] = find_all(*side[i].k, pb[i], false, 0, side[0].open.empty());
            }
            compare(fmt("%s find %s", tag, pb[0].c_str()), res[0], res[1]);
            // the shim on the shim's own folder against real kernel32 on it: every field the game reads
            enter(side[1], cwd);
            const bool quiet = side[0].open.empty() && side[1].open.empty();
            std::string a = find_all(k_real, pb[1], true, &alt_names, quiet), b = find_all(k_shim, pb[1], true, 0, quiet);
            compare(fmt("%s find (same folder, times) %s", tag, pb[1].c_str()), a, b);
        } else if (op < 94) {                                          // SetCurrentDirectoryA
            std::string to;
            const int k = rnd(10);
            if (k < 6) to = k_cwds[rnd(4)];
            else if (k < 8) to = "nodir";
            else to = chance(50) ? "alpha.txt" : "nodir\\deeper";
            PathSpec cs = make_spec(to);
            BOOL ok[2];
            for (int i = 0; i < 2; i++) {
                enter(side[i], cwd);
                std::string p = compose(cs, side[i].base, cwd);
                if (cs.target.empty() && cs.form == 0) p = side[i].base;
                if (!i) what = fmt("SetCurrentDirectoryA(%s)", p.c_str());
                arm(*side[i].k);
                ok[i] = side[i].k->SetCurrentDirectoryA(p.c_str());
                res[i] = fmt("ok=%d ", ok[i]) + err(*side[i].k);
            }
            compare(std::string(tag) + " " + what, res[0], res[1]);
            if (ok[0] && ok[1]) {
                // where it went (the model: one of the known folders, as written on disk)
                char now[MAX_PATH];
                ::GetCurrentDirectoryA(MAX_PATH, now);
                std::string rel = std::string(now).size() > side[1].base.size() ? std::string(now).substr(side[1].base.size() + 1) : "";
                cwd = rel;
            }
        } else if (op < 97 && !side[0].open.empty()) {                 // GetFileType
            const size_t j = rnd((uint32_t)side[0].open.size());
            for (int i = 0; i < 2; i++) {
                arm(*side[i].k);
                DWORD t = side[i].k->GetFileType(side[i].open[j]);
                res[i] = fmt("t=%lu ", t) + err(*side[i].k);
            }
            compare(fmt("%s GetFileType(#%u)", tag, (unsigned)j), res[0], res[1]);
        } else {                                                       // everything closed: the trees
            close_all(side);
            enter(side[0], "");
            enter(side[1], "");
            compare(fmt("%s the trees", tag), dump_tree(g_dirs[0]), dump_tree(g_dirs[1]));
            if (chance(30)) {                                          // read-only files made writable again
                for (const char* f : k_files)
                    for (int i = 0; i < 2; i++) ::SetFileAttributesA((g_dirs[i] + "\\" + f).c_str(), FILE_ATTRIBUTE_NORMAL);
                // (the attribute set this way leaves no archive bit; the shims report one: give it back)
                for (const char* f : k_files)
                    for (int i = 0; i < 2; i++) ::SetFileAttributesA((g_dirs[i] + "\\" + f).c_str(), FILE_ATTRIBUTE_ARCHIVE);
            }
        }
    }
    close_all(side);
    enter(side[0], "");
    enter(side[1], "");
    compare(fmt("[seed %u%s] the trees at the end", seed, force_scan ? " scan" : ""), dump_tree(g_dirs[0]), dump_tree(g_dirs[1]));
    if (alt_names) { g_noted++; printf("note: %d find entries had an 8.3 alias real kernel32 fills in (shim: none)\n", alt_names); }
    plat::path_force_scan(false);
}

// ---- long names, case, and the cwd ------------------------------------------------------------------------
static void long_names() {
    for (int i = 0; i < 2; i++) {
        put_file(g_dirs[i] + "\\MixedCaseLongName.txt", "long");
        put_file(g_dirs[i] + "\\Sub1\\Another Long Name.dat", "spaces");
    }
    const char* pats[] = {"*", "*.*", "*.txt", "mixed*", "MIXEDCASELONGNAME.TXT", "Sub1\\another long name.DAT",
                          "Sub1\\*long*", "sub1\\*.dat"};
    for (const char* p : pats) {
        std::string a = find_all(k_real, g_dirs[0] + "\\" + p, false, 0), b = find_all(k_shim, g_dirs[1] + "\\" + p, false, 0);
        compare(fmt("long names: find %s", p), a, b);
    }
    for (const char* p : {"mixedcaselongname.TXT", "SUB1\\ANOTHER LONG NAME.DAT", "sub1/another long name.dat"}) {
        for (int i = 0; i < 2; i++) {}
        arm(k_real);
        DWORD a = k_real.GetFileAttributesA((g_dirs[0] + "\\" + p).c_str());
        std::string ra = fmt("%lx ", a) + err(k_real);
        arm(k_shim);
        DWORD b = k_shim.GetFileAttributesA((g_dirs[1] + "\\" + p).c_str());
        std::string rb = fmt("%lx ", b) + err(k_shim);
        compare(fmt("long names: attributes of %s", p), ra, rb);
    }
    printf("resolved: %s\n", plat::path_resolve((g_dirs[1] + "\\sub1\\ANOTHER LONG NAME.DAT").c_str()).c_str());
}

// ---- std handles ----------------------------------------------------------------------------------------
static std::string std_side(const Api& k) {
    std::string out;
    for (DWORD w : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE, (DWORD)-13, (DWORD)0}) {
        arm(k);
        HANDLE h = k.GetStdHandle(w);
        out += fmt("get(%ld)=%s ", (LONG)w, hstr(h).c_str()) + err(k);
        if (h != INVALID_HANDLE_VALUE) {
            arm(k);
            DWORD t = k.GetFileType(h);
            out += fmt(" type=%lu ", t) + err(k);
        }
        out += "; ";
    }
    HANDLE o = k.GetStdHandle(STD_OUTPUT_HANDLE);
    if (o && o != INVALID_HANDLE_VALUE) {
        DWORD n = 99;
        arm(k);
        BOOL ok = k.WriteFile(o, "", 0, &n, 0);
        out += fmt("write0=%d n=%lu ", ok, n) + err(k);
        char msg[64];
        sprintf(msg, "(%s writes to stdout)\r\n", k.name);
        arm(k);
        ok = k.WriteFile(o, msg, (DWORD)strlen(msg) - 6 + 6, &n, 0);
        out += fmt(" write=%d n=%lu ", ok, n) + err(k);
    }
    // SetStdHandle: anything goes in, and comes back out
    arm(k);
    BOOL s1 = k.SetStdHandle((DWORD)-13, o);
    out += fmt(" set(-13)=%d ", s1) + err(k);
    HANDLE fake = (HANDLE)(uintptr_t)0x12344;
    arm(k);
    BOOL s2 = k.SetStdHandle(STD_ERROR_HANDLE, fake);
    HANDLE back = k.GetStdHandle(STD_ERROR_HANDLE);
    out += fmt(" set(err)=%d back=%d ", s2, back == fake) + err(k);
    k.SetStdHandle(STD_ERROR_HANDLE, ::GetStdHandle(STD_ERROR_HANDLE) == fake ? 0 : ::GetStdHandle(STD_ERROR_HANDLE));
    return out;
}
static void std_handles() {
    HANDLE keep = ::GetStdHandle(STD_ERROR_HANDLE);
    std::string a = std_side(k_real);
    ::SetStdHandle(STD_ERROR_HANDLE, keep);
    std::string b = std_side(k_shim);
    compare("std handles", a, b);
}

// ---- dates ------------------------------------------------------------------------------------------------
static void dates() {
    std::mt19937_64 r(12345);
    const int64_t y1975 = 0x01A9F1D1D4B60000LL / 1, y2115 = 0x02FD2E54B8800000LL;  // (roughly)
    for (int i = 0; i < 40000; i++) {
        FILETIME ft;
        uint64_t v = i % 4 == 0 ? r() : i % 4 == 1 ? (r() >> 1) : (uint64_t)(y1975 + (int64_t)(r() % (uint64_t)(y2115 - y1975)));
        static const uint64_t fixed[8] = {0, 1, 0x7fffffffffffffffULL, 0x8000000000000000ULL, 0xffffffffffffffffULL,
                                          0x01A8E79FE1D58000ULL /*1980*/, 0x01A8E79FE1D57FFFULL, 0x02D4B2D3B0C2E000ULL};
        if (i < 8) v = fixed[i];
        ft.dwLowDateTime = (DWORD)v;
        ft.dwHighDateTime = (DWORD)(v >> 32);
        std::string res[2];
        for (int s = 0; s < 2; s++) {
            const Api& k = s ? k_shim : k_real;
            WORD d = 0xcccc, t = 0xcccc;
            arm(k);
            BOOL ok = k.FileTimeToDosDateTime(&ft, &d, &t);
            res[s] = fmt("ok=%d d=%04x t=%04x ", ok, d, t) + err(k);
        }
        compare(fmt("FileTimeToDosDateTime(%016llx)", v), res[0], res[1]);
    }
    for (int i = 0; i < 40000; i++) {
        WORD d = (WORD)r(), t = (WORD)r();
        if (i % 2) {                                    // a plausible one
            d = (WORD)(((r() % 128) << 9) | ((r() % 13) << 5) | (r() % 32));
            t = (WORD)(((r() % 25) << 11) | ((r() % 61) << 5) | (r() % 32));
        }
        std::string res[2];
        for (int s = 0; s < 2; s++) {
            const Api& k = s ? k_shim : k_real;
            FILETIME ft;
            memset(&ft, 0xcc, sizeof ft);
            arm(k);
            BOOL ok = k.DosDateTimeToFileTime(d, t, &ft);
            res[s] = fmt("ok=%d ft=%08lx%08lx ", ok, ft.dwHighDateTime, ft.dwLowDateTime) + err(k);
        }
        compare(fmt("DosDateTimeToFileTime(%04x, %04x)", d, t), res[0], res[1]);
    }
    for (int i = 0; i < 20000; i++) {
        uint64_t v = i % 3 == 0 ? r() : (uint64_t)(y1975 + (int64_t)(r() % (uint64_t)(y2115 - y1975)));
        static const uint64_t fixed[4] = {0, 1000, 0xffffffffffffffffULL, 0x7fffffffffffffffULL};
        if (i < 4) v = fixed[i];
        FILETIME in;
        in.dwLowDateTime = (DWORD)v;
        in.dwHighDateTime = (DWORD)(v >> 32);
        std::string res[2];
        for (int s = 0; s < 2; s++) {
            const Api& k = s ? k_shim : k_real;
            FILETIME a, b;
            memset(&a, 0xcc, sizeof a);
            memset(&b, 0xcc, sizeof b);
            arm(k);
            BOOL ok1 = k.FileTimeToLocalFileTime(&in, &a);
            std::string e1 = err(k);
            arm(k);
            BOOL ok2 = k.LocalFileTimeToFileTime(&in, &b);
            res[s] = fmt("to-local ok=%d %08lx%08lx ", ok1, a.dwHighDateTime, a.dwLowDateTime) + e1 +
                     fmt(" to-utc ok=%d %08lx%08lx ", ok2, b.dwHighDateTime, b.dwLowDateTime) + err(k);
        }
        compare(fmt("FileTime<->LocalFileTime(%016llx)", v), res[0], res[1]);
    }
}

static int64_t st_ms(const SYSTEMTIME& s) {
    FILETIME f;
    ::SystemTimeToFileTime(&s, &f);
    return (int64_t)((((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / 10000);
}
static void times() {
    int worst = 0, bad_dow = 0;
    for (int i = 0; i < 200; i++) {
        SYSTEMTIME a, b, c;
        ::GetLocalTime(&a);
        memset(&b, 0xcc, sizeof b);
        arm(k_shim);
        plat::GetLocalTime((plat::SYSTEMTIME*)&b);
        ::GetLocalTime(&c);
        if (k_shim.GetLastError() != k_sentinel) compare("GetLocalTime leaves the last error", "err=-", err(k_shim));
        const int64_t ma = st_ms(a), mb = st_ms(b), mc = st_ms(c);
        const int64_t off = mb < ma ? ma - mb : mb > mc ? mb - mc : 0;
        worst = std::max(worst, (int)off);
        if (b.wDayOfWeek != a.wDayOfWeek && b.wDayOfWeek != c.wDayOfWeek) bad_dow++;
        if (i % 50 == 0) Sleep(7);
    }
    compare("GetLocalTime within 5 ms of real (worst / bad weekdays)", "ok 0", fmt("%s %d", worst <= 5 ? "ok" : fmt("off by %d ms", worst).c_str(), bad_dow));
    TIME_ZONE_INFORMATION t[2];
    DWORD id[2];
    std::string res[2];
    for (int s = 0; s < 2; s++) {
        const Api& k = s ? k_shim : k_real;
        memset(&t[s], 0xcc, sizeof t[s]);
        arm(k);
        id[s] = k.GetTimeZoneInformation(&t[s]);
        const uint8_t* p = (const uint8_t*)&t[s];
        res[s] = fmt("id=%lu ", id[s]) + err(k) + " ";
        for (size_t i = 0; i < sizeof t[s]; i++) res[s] += fmt("%02x", p[i]);
    }
    compare("GetTimeZoneInformation (all 172 bytes)", res[0], res[1]);
    printf("time zone: bias %ld, standard %u/%u week %u %02u:%02u, daylight %u/%u week %u %02u:%02u, daylight bias %ld, id %lu\n",
           t[1].Bias, t[1].StandardDate.wMonth, t[1].StandardDate.wDayOfWeek, t[1].StandardDate.wDay,
           t[1].StandardDate.wHour, t[1].StandardDate.wMinute, t[1].DaylightDate.wMonth, t[1].DaylightDate.wDayOfWeek,
           t[1].DaylightDate.wDay, t[1].DaylightDate.wHour, t[1].DaylightDate.wMinute, t[1].DaylightBias, id[1]);
}

// ---- memory -----------------------------------------------------------------------------------------------
static std::string q(void* p, void* base) {
    MEMORY_BASIC_INFORMATION m;
    if (!::VirtualQuery(p, &m, sizeof m)) return "query failed";
    return fmt("{+%lx size %lx state %lx protect %lx alloc_protect %lx}", (unsigned long)((uintptr_t)m.BaseAddress - (uintptr_t)base),
               (unsigned long)m.RegionSize, m.State, m.State == MEM_COMMIT ? m.Protect : 0, m.AllocationProtect);
}
static bool zero(const void* p, size_t n) {
    for (size_t i = 0; i < n; i++) if (((const uint8_t*)p)[i]) return false;
    return true;
}
static std::string memory(const Api& k) {
    std::string out;
    auto va = [&](void* at, SIZE_T n, DWORD type, DWORD prot) {
        arm(k);
        void* p = k.VirtualAlloc(at, n, type, prot);
        out += fmt("VA(%lx,%lx,%lx)=%s ", (unsigned long)n, type, prot, p ? "P" : "0") + err(k) + "; ";
        return (uint8_t*)p;
    };
    auto vf = [&](void* at, SIZE_T n, DWORD type, const char* what) {
        arm(k);
        BOOL ok = k.VirtualFree(at, n, type);
        out += fmt("VF(%s,%lx,%lx)=%d ", what, (unsigned long)n, type, ok) + err(k) + "; ";
        return ok;
    };
    // the heap's pattern: commit anywhere, use, release
    uint8_t* p = va(0, 0x31234, MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (p) {
        out += fmt("align64k=%d zero=%d ", ((uintptr_t)p & 0xffff) == 0, zero(p, 0x31234)) + q(p, p) + q(p + 0x32000, p) + "; ";
        memset(p, 0x5a, 0x31234);
        vf(p + 0x1000, 0, MEM_RELEASE, "p+0x1000");
        vf(p, 0x1000, MEM_RELEASE, "p size");
        vf(p, 0, MEM_RELEASE, "p");
        vf(p, 0, MEM_RELEASE, "p again");
    }
    // reserve, then commit pieces
    uint8_t* r = va(0, 0x100000, MEM_RESERVE, PAGE_NOACCESS);
    if (r) {
        out += q(r, r) + "; ";
        uint8_t* c = va(r + 0x2345, 0x1000, MEM_COMMIT, PAGE_READWRITE);
        out += fmt("commit at +%lx ", (unsigned long)(c ? c - r : -1)) + q(r + 0x2000, r) + q(r + 0x4000, r) + "; ";
        if (c) {
            out += fmt("zero=%d ", zero(c, 0x2000));
            memset(c, 0x77, 0x2000);
            va(r + 0x2000, 0x10, MEM_COMMIT, PAGE_READWRITE);          // again: kept
            out += fmt("kept=%d ", c[0x1fff] == 0x77);
            vf(r + 0x2000, 0x1000, MEM_DECOMMIT, "r+0x2000");
            out += q(r + 0x2000, r) + q(r + 0x3000, r) + "; ";
            va(r + 0x2000, 0x2000, MEM_COMMIT, PAGE_READONLY);
            out += fmt("rezero=%d kept2=%d ", zero(r + 0x2000, 0x1000), r[0x3000] == 0x77) + q(r + 0x2000, r) + "; ";
        }
        va(r + 0xff000, 0x2000, MEM_COMMIT, PAGE_READWRITE);              // past the end
        va(r + 0x1000, 0x1000, MEM_RESERVE, PAGE_READWRITE);              // inside a reservation
        vf(r + 0x1000, 0, MEM_DECOMMIT, "r+0x1000 whole");
        vf(r + 0xff000, 0x2000, MEM_DECOMMIT, "past end");
        vf(r, 0, MEM_DECOMMIT, "r whole");
        out += q(r, r) + "; ";
        vf(r, 0, MEM_DECOMMIT | MEM_RELEASE, "r both");
        vf(r, 0, 0, "r none");
        vf(r, 0, MEM_RELEASE, "r");
        va(r, 0x1000, MEM_COMMIT, PAGE_READWRITE);                        // freed: not reserved
    }
    // bad arguments
    va(0, 0, MEM_COMMIT, PAGE_READWRITE);
    va(0, 0x100, 0, PAGE_READWRITE);
    va(0, 0x100, MEM_COMMIT, 0);
    va(0, 0x100, MEM_COMMIT, 0x3);
    va(0, 0x100, MEM_COMMIT | 0x40000, PAGE_READWRITE);
    uint8_t* td = va(0, 0x100, MEM_COMMIT | MEM_TOP_DOWN, PAGE_READWRITE);
    if (td) vf(td, 0, MEM_RELEASE, "top-down");
    vf(0, 0, MEM_RELEASE, "null");
    // a fixed address: one just given back, reserved again at an unaligned address inside it
    uint8_t* f = (uint8_t*)::VirtualAlloc(0, 0x40000, MEM_RESERVE, PAGE_NOACCESS);
    ::VirtualFree(f, 0, MEM_RELEASE);
    uint8_t* g = va(f + 0x1234, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    out += fmt("at=%d ", g == f) + (g ? q(g, g) : std::string()) + "; ";
    va(f + 0x8000, 0x1000, MEM_RESERVE, PAGE_READWRITE);              // taken now
    if (g) vf(g, 0, MEM_RELEASE, "g");
    // GlobalAlloc / GlobalFree as the IPX ring uses them, and around
    for (UINT flags : {0x40u, 0u}) {
        for (SIZE_T n : {(SIZE_T)0x8180, (SIZE_T)1, (SIZE_T)0}) {
            arm(k);
            HGLOBAL m = k.GlobalAlloc(flags, n);
            out += fmt("GA(%x,%lx)=%s align8=%d zero=%d ", flags, (unsigned long)n, m ? "P" : "0", ((uintptr_t)m & 7) == 0,
                       flags & 0x40 ? zero(m, n) : 1) + err(k);
            arm(k);
            HGLOBAL back = k.GlobalFree(m);
            out += fmt(" GF=%s ", back ? "P" : "0") + err(k) + "; ";
        }
    }
    arm(k);
    HGLOBAL z = k.GlobalFree(0);
    out += fmt("GF(0)=%s ", z ? "P" : "0") + err(k);
    return out;
}

// ---- the mutex, the Ctrl handler, the process -------------------------------------------------------------
static BOOL WINAPI ctrl_a(DWORD) { return FALSE; }
static BOOL WINAPI ctrl_b(DWORD) { return FALSE; }
static std::string misc(const Api& k, const char* tag) {
    std::string out;
    char name[96];
    sprintf(name, "plat_test-%lu-%s-%u", ::GetCurrentProcessId(), tag, (unsigned)::GetTickCount());
    HANDLE m[4];
    for (int i = 0; i < 2; i++) {
        arm(k);
        m[i] = k.CreateMutexA(0, i == 0, name);
        out += fmt("mutex%d=%s ", i, hstr(m[i]).c_str()) + err(k) + "; ";
    }
    arm(k);
    { const auto v_ = k.CloseHandle(m[0]); out += fmt("close0=%d ", v_) + err(k) + "; "; }
    arm(k);
    m[2] = k.CreateMutexA(0, 0, name);
    out += fmt("mutex2=%s ", hstr(m[2]).c_str()) + err(k) + "; ";
    k.CloseHandle(m[1]);
    k.CloseHandle(m[2]);
    arm(k);
    m[3] = k.CreateMutexA(0, 1, name);
    out += fmt("mutex3=%s ", hstr(m[3]).c_str()) + err(k) + "; ";
    k.CloseHandle(m[3]);
    std::string lower = name;
    for (char& c : lower) c = (char)toupper(c);
    arm(k);
    HANDLE u = k.CreateMutexA(0, 1, 0);
    out += fmt("unnamed=%s ", hstr(u).c_str()) + err(k) + "; ";
    arm(k);
    HANDLE e = k.CreateMutexA(0, 1, "");
    out += fmt("empty=%s ", hstr(e).c_str()) + err(k) + "; ";
    arm(k);
    HANDLE l = k.CreateMutexA(0, 1, (std::string("Local\\") + name).c_str());
    arm(k);
    HANDLE l2 = k.CreateMutexA(0, 1, name);
    out += fmt("local-prefix then plain=%s ", hstr(l2).c_str()) + err(k) + "; ";
    k.CloseHandle(u); k.CloseHandle(e); k.CloseHandle(l); k.CloseHandle(l2);
    // the Ctrl handler list
    auto ctl = [&](PHANDLER_ROUTINE r, BOOL add, const char* what) {
        arm(k);
        BOOL ok = k.SetConsoleCtrlHandler(r, add);
        out += fmt("ctrl %s=%d ", what, ok) + err(k) + "; ";
    };
    ctl(ctrl_a, 1, "add a");
    ctl(ctrl_a, 1, "add a again");
    ctl(ctrl_a, 0, "remove a");
    ctl(ctrl_a, 0, "remove a 2");
    ctl(ctrl_a, 0, "remove a 3");
    ctl(ctrl_b, 0, "remove b");
    ctl(0, 1, "ignore");
    ctl(0, 0, "unignore");
    // the process id, sleep
    arm(k);
    { const auto v_ = k.GetCurrentProcessId() == ::GetCurrentProcessId(); out += fmt("pid ok=%d ", v_) + err(k) + "; "; }
    const DWORD t0 = ::GetTickCount();
    arm(k);
    k.Sleep(30);
    const DWORD dt = ::GetTickCount() - t0;
    out += fmt("sleep30 ok=%d ", dt >= 15 && dt < 200) + err(k);
    arm(k);
    k.Sleep(0);
    out += " sleep0 " + err(k);
    // a few error paths of the file calls that need no files
    arm(k);
    { const auto v_ = k.CloseHandle(0); out += fmt("; close(0)=%d ", v_) + err(k); }
    arm(k);
    { const auto v_ = k.GetFileType(0); out += fmt("; type(0)=%lu ", v_) + err(k); }
    WIN32_FIND_DATAA fd0;
    arm(k);
    { const auto v_ = k.FindNextFileA(INVALID_HANDLE_VALUE, &fd0); out += fmt("; findnext(-1)=%d ", v_) + err(k); }
    arm(k);
    { const auto v_ = k.FindClose(INVALID_HANDLE_VALUE); out += fmt("; findclose(-1)=%d ", v_) + err(k); }
    arm(k);
    { const auto v_ = k.SetFilePointer(0, 0, 0, 0); out += fmt("; seek(0)=%lx ", v_) + err(k); }
    arm(k);
    { const std::string v_ = hstr(k.CreateFileA("", GENERIC_READ, 0, 0, OPEN_EXISTING, 0, 0)); out += fmt("; create(\"\")=%s ", v_.c_str()) + err(k); }
    arm(k);
    { const auto v_ = k.GetFileAttributesA(""); out += fmt("; attrs(\"\")=%lx ", v_) + err(k); }
    arm(k);
    { const auto v_ = k.DeleteFileA(""); out += fmt("; delete(\"\")=%d ", v_) + err(k); }
    arm(k);
    { const auto v_ = k.SetCurrentDirectoryA(""); out += fmt("; chdir(\"\")=%d ", v_) + err(k); }
    arm(k);
    WIN32_FIND_DATAA d;
    HANDLE fh = k.FindFirstFileA("", &d);
    out += fmt("; find(\"\")=%s ", hstr(fh).c_str()) + err(k);
    return out;
}

// ---- the edges: every call on files, folders, missing names and bad parents, with trailing separators / dots ----
static std::string edge_side(const Api& k, const std::string& base) {
    std::string out;
    static const char* targets[] = {"alpha.txt", "Sub1", "missing.txt", "nodir\\x.txt", "alpha.txt\\x", "alpha.txt\\x\\y",
                                    "Sub1\\missing\\x", "Beta.DAT", "sub2", "Sub1\\Deep", "zeta.SCH", "delta"};
    static const char* suffix[] = {"", "\\", ".", " ", "\\.", "\\..", "..", "/", ". .", "\\\\"};
    int t = 0;
    for (const char* tg : targets) {
        for (const char* sf : suffix) {
            const std::string p = base + "\\" + tg + sf;
            out += fmt("\n%s%s:", tg, sf);
            for (DWORD acc : {GENERIC_READ, GENERIC_READ | GENERIC_WRITE}) {
                for (DWORD disp = 1; disp <= 5; disp++) {
                    if ((t++ % 3) && disp != 3 && disp != 4) continue;   // (a third of the creating ones: they make files)
                    arm(k);
                    HANDLE h = k.CreateFileA(p.c_str(), acc, 3, 0, disp, FILE_ATTRIBUTE_NORMAL, 0);
                    out += fmt(" c%lu%s=%s ", disp, acc & GENERIC_WRITE ? "w" : "r", hstr(h).c_str()) + err(k);
                    if (h != INVALID_HANDLE_VALUE) k.CloseHandle(h);
                }
            }
            arm(k);
            DWORD a = k.GetFileAttributesA(p.c_str());
            out += fmt(" attr=%lx ", a) + err(k);
            arm(k);
            BOOL ok = k.SetCurrentDirectoryA(p.c_str());
            out += fmt(" cd=%d ", ok) + err(k);
            k.SetCurrentDirectoryA(base.c_str());
            for (const char* fs : {"", "\\*", "\\*.*", "*", "\\...", "\\. ."}) {
                std::string fp = p + fs;
                out += fmt(" find'%s'=", fs) + find_all(k, fp, false, 0);
            }
        }
    }
    // FILE_ATTRIBUTE_READONLY given to each disposition, on a new and on an existing file
    for (DWORD disp = 1; disp <= 5; disp++) {
        for (int existing = 0; existing < 2; existing++) {
            const std::string p = base + fmt("\\ro%lu%d.txt", disp, existing);
            if (existing) put_file(p, "existing");
            arm(k);
            HANDLE h = k.CreateFileA(p.c_str(), GENERIC_READ | GENERIC_WRITE, 0, 0, disp, FILE_ATTRIBUTE_READONLY, 0);
            out += fmt("\nreadonly disp %lu %s: %s ", disp, existing ? "existing" : "new", hstr(h).c_str()) + err(k);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD n = 0;
                arm(k);
                BOOL w = k.WriteFile(h, "xy", 2, &n, 0);
                out += fmt(" write=%d n=%lu ", w, n) + err(k);
                k.CloseHandle(h);
            }
            arm(k);
            DWORD a = k.GetFileAttributesA(p.c_str());
            out += fmt(" attr=%lx ", a) + err(k);
            arm(k);
            HANDLE h2 = k.CreateFileA(p.c_str(), GENERIC_WRITE, 3, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
            out += fmt(" reopen-w=%s ", hstr(h2).c_str()) + err(k);
            if (h2 != INVALID_HANDLE_VALUE) k.CloseHandle(h2);
            ::SetFileAttributesA(p.c_str(), FILE_ATTRIBUTE_NORMAL);
            ::DeleteFileA(p.c_str());
        }
    }
    // access 0 against other opens, and truncating ones
    {
        const std::string p = base + "\\share0.txt";
        put_file(p, "share zero");
        for (DWORD first_acc : {0ul, (DWORD)GENERIC_READ})
            for (DWORD first_share : {0ul, 1ul, 3ul})
                for (DWORD acc : {0ul, (DWORD)GENERIC_READ, (DWORD)GENERIC_WRITE})
                    for (DWORD disp : {2ul, 3ul, 4ul, 5ul}) {
                        HANDLE a = k.CreateFileA(p.c_str(), first_acc, first_share, 0, OPEN_EXISTING, 0, 0);
                        arm(k);
                        HANDLE b = k.CreateFileA(p.c_str(), acc, 0, 0, disp, 0, 0);
                        out += fmt("\nshare first %lx/%lu then %lx/0 disp %lu: %s ", first_acc, first_share, acc, disp,
                                   hstr(a).c_str()) + hstr(b) + " " + err(k);
                        if (b != INVALID_HANDLE_VALUE) {
                            arm(k);
                            HANDLE c = k.CreateFileA(p.c_str(), GENERIC_READ, 3, 0, OPEN_EXISTING, 0, 0);
                            out += " third-r=" + hstr(c) + " " + err(k);
                            if (c != INVALID_HANDLE_VALUE) k.CloseHandle(c);
                            k.CloseHandle(b);
                        }
                        if (a != INVALID_HANDLE_VALUE) k.CloseHandle(a);
                    }
        ::DeleteFileA(p.c_str());
    }
    // names that don't exist, with a separator after them: every disposition (each made name removed again)
    for (const char* tg : {"never1.txt\\", "never2/", "never3\\\\", "never4.\\", "Sub1\\never5\\", "never6. \\"}) {
        const std::string p = base + "\\" + tg;
        out += fmt("\n%s:", tg);
        for (DWORD acc : {GENERIC_READ, GENERIC_READ | GENERIC_WRITE})
            for (DWORD disp = 1; disp <= 5; disp++) {
                arm(k);
                HANDLE h = k.CreateFileA(p.c_str(), acc, 3, 0, disp, FILE_ATTRIBUTE_NORMAL, 0);
                out += fmt(" c%lu%s=%s ", disp, acc & GENERIC_WRITE ? "w" : "r", hstr(h).c_str()) + err(k);
                if (h != INVALID_HANDLE_VALUE) {
                    k.CloseHandle(h);
                    ::DeleteFileA(p.substr(0, p.size() - 1).c_str());
                }
            }
        arm(k);
        DWORD a = k.GetFileAttributesA(p.c_str());
        out += fmt(" attr=%lx ", a) + err(k);
        arm(k);
        BOOL d = k.DeleteFileA(p.c_str());
        out += fmt(" delete=%d ", d) + err(k);
        arm(k);
        BOOL ok = k.SetCurrentDirectoryA(p.c_str());
        out += fmt(" cd=%d ", ok) + err(k);
        k.SetCurrentDirectoryA(base.c_str());
        out += " find=" + find_all(k, p, false, 0);
    }
    for (const char* tg : {"zeta.SCH\\", "zeta.SCH.", "delta ", "Sub1", "nodir\\x", "Eps.Sc", "alpha.txt\\x"}) {
        arm(k);
        BOOL ok = k.DeleteFileA((base + "\\" + tg).c_str());
        out += fmt("\ndelete %s=%d ", tg, ok) + err(k);
    }
    return out;
}
static void edges() {
    build_tree(g_dirs[0]);
    build_tree(g_dirs[1]);
    std::string a = edge_side(k_real, g_dirs[0]), b = edge_side(k_shim, g_dirs[1]);
    // line by line
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        size_t ie = a.find('\n', i), je = b.find('\n', j);
        if (ie == std::string::npos) ie = a.size();
        if (je == std::string::npos) je = b.size();
        std::string la = a.substr(i, ie - i), lb = b.substr(j, je - j);
        compare("edges: " + la.substr(0, la.find(':')), la, lb);
        i = ie + 1;
        j = je + 1;
    }
    compare("edges: the trees after", dump_tree(g_dirs[0]), dump_tree(g_dirs[1]));
}

// ======================================================================================================
// winmm (stage 2.8b2)
// ======================================================================================================
struct WApi {
    const char* name;
    DWORD(WINAPI* timeGetTime)();
    MMRESULT(WINAPI* timeBeginPeriod)(UINT);
    MMRESULT(WINAPI* timeEndPeriod)(UINT);
    MMRESULT(WINAPI* timeGetDevCaps)(LPTIMECAPS, UINT);
    MMRESULT(WINAPI* timeSetEvent)(UINT, UINT, LPTIMECALLBACK, DWORD_PTR, UINT);
    MMRESULT(WINAPI* timeKillEvent)(UINT);
    UINT(WINAPI* joyGetNumDevs)();
    MMRESULT(WINAPI* joyGetDevCapsA)(UINT_PTR, LPJOYCAPSA, UINT);
    MMRESULT(WINAPI* joyGetPosEx)(UINT, LPJOYINFOEX);
};
static const WApi k_wreal = {"real", R(timeGetTime), R(timeBeginPeriod), R(timeEndPeriod), R(timeGetDevCaps),
    R(timeSetEvent), R(timeKillEvent), R(joyGetNumDevs), R(joyGetDevCapsA), R(joyGetPosEx)};
#define WS(f) reinterpret_cast<decltype(WApi::f)>(&plat::f)
static const WApi k_wshim = {"shim", WS(timeGetTime), WS(timeBeginPeriod), WS(timeEndPeriod), WS(timeGetDevCaps),
    WS(timeSetEvent), WS(timeKillEvent), WS(joyGetNumDevs), WS(joyGetDevCapsA), WS(joyGetPosEx)};
static const WApi* const k_wapis[2] = {&k_wreal, &k_wshim};

static std::string hex(const void* p, size_t n) {
    std::string r;
    for (size_t i = 0; i < n; i++) r += fmt("%02x", ((const uint8_t*)p)[i]);
    return r;
}
// counts within a tolerance: equal when |real - shim| <= tol
static void compare_near(const std::string& what, long real, long shim, long tol) {
    if (labs(real - shim) <= tol) {
        compare(what, "~", "~");
        if (g_verbose) printf("       (%s: real %ld, shim %ld)\n", what.c_str(), real, shim);
    } else compare(what + fmt(" (tolerance %ld)", tol), fmt("%ld", real), fmt("%ld", shim));
}

static void wm_clock() {
    // the rate over ~1 s: both clocks read side by side
    DWORD r0 = ::timeGetTime(), s0 = plat::timeGetTime();
    ::Sleep(1000);
    DWORD r1 = ::timeGetTime(), s1 = plat::timeGetTime();
    compare_near("timeGetTime: ms over ~1 s", (long)(r1 - r0), (long)(s1 - s0), 2);
    // the epoch: both count from boot (a few ms apart)
    const long off = (long)(int32_t)(s1 - r1);
    compare_near("timeGetTime: counts from boot (shim - real, ms)", 0, off, 100);
    printf("  timeGetTime: shim - real = %ld ms (real %lu)\n", off, r1);
    // never goes back, no jumps, read fast
    DWORD last = plat::timeGetTime(), back = 0, big = 0;
    for (int i = 0; i < 2000000; i++) {
        DWORD t = plat::timeGetTime();
        if ((int32_t)(t - last) < 0) back++;
        if (t - last > 20) big++;
        last = t;
    }
    compare("timeGetTime: never back, no jumps over 2M reads", "0 0", fmt("%lu %lu", back, big));
}

static std::string wm_caps(const WApi& k) {
    std::string r;
    const UINT sizes[] = {0, 1, 4, 7, 8, 9, 16, 32};
    for (UINT n : sizes) {
        uint8_t buf[32];
        memset(buf, 0xcc, sizeof buf);
        MMRESULT m = k.timeGetDevCaps((LPTIMECAPS)buf, n);
        r += fmt("[%u]=%u:%s ", n, m, hex(buf, 16).c_str());
    }
    r += fmt("null=%u null0=%u", k.timeGetDevCaps(0, 8), k.timeGetDevCaps(0, 0));
    return r;
}

static std::string wm_periods(const WApi& k) {
    std::string r;
    const struct { char op; UINT p; } seq[] = {
        {'b', 0}, {'b', 1}, {'b', 5}, {'b', 1000000}, {'b', 1000001}, {'b', 0xffffffffu}, {'e', 0}, {'e', 1},
        {'e', 5}, {'e', 1000000}, {'e', 1000001}, {'e', 0xffffffffu}, {'e', 7}, {'e', 1}, {'e', 1},
        {'b', 3}, {'b', 3}, {'e', 3}, {'e', 3}, {'e', 3}, {'b', 2}, {'e', 2}, {'e', 2}, {'e', 0xffffffffu},
    };
    for (const auto& c : seq)
        r += fmt("%c%u=%u ", c.op, c.p, c.op == 'b' ? k.timeBeginPeriod(c.p) : k.timeEndPeriod(c.p));
    return r;
}

// ---- the multimedia timer ----------------------------------------------------------------------------------
struct TCtx {
    const WApi* api = 0;
    std::atomic<long> n{0};
    std::atomic<int> inside{0}, overlap{0};
    UINT kill_at = 0;                   // timeKillEvent(id) from inside on this tick
    MMRESULT kill_result = 0xdead;
    UINT sleep_at = 0, sleep_ms = 0;    // a slow tick
    UINT set_at = 0;                    // timeSetEvent from inside on this tick
    MMRESULT set_result = 0xdead;
    TCtx* nested = 0;
    DWORD main_tid = 0, tid = 0;
    bool bad_args = false, other_tid = false, many_tids = false;
    UINT id = 0;                        // what timeSetEvent returned (when it can't fire first)
    std::atomic<bool> running{false};
    DWORD stamps[256] = {};
};
static void CALLBACK tick(UINT id, UINT msg, DWORD_PTR user, DWORD_PTR d1, DWORD_PTR d2) {
    TCtx* c = (TCtx*)user;
    c->running = true;
    if (c->inside.fetch_add(1)) c->overlap = 1;
    const long n = ++c->n;
    if (msg != 0 || d1 != 0 || d2 != 0 || (c->id && id != c->id)) c->bad_args = true;
    const DWORD tid = ::GetCurrentThreadId();
    if (tid == c->main_tid) c->other_tid = true;
    if (c->tid && c->tid != tid) c->many_tids = true;
    c->tid = tid;
    if (n <= 256) c->stamps[n - 1] = ::timeGetTime();
    if (c->kill_at && (UINT)n == c->kill_at) c->kill_result = c->api->timeKillEvent(id);
    if (c->set_at && (UINT)n == c->set_at) c->set_result = c->api->timeSetEvent(5, 1, tick, (DWORD_PTR)c->nested, TIME_ONESHOT);
    if (c->sleep_at && (UINT)n == c->sleep_at) ::Sleep(c->sleep_ms);
    c->inside--;
    c->running = false;
}
static UINT tset(TCtx& c, UINT delay, UINT flags, UINT res = 1) {
    c.main_tid = ::GetCurrentThreadId();
    UINT id = c.api->timeSetEvent(delay, res, tick, (DWORD_PTR)&c, flags);
    if (delay >= 5) c.id = id;
    return id;
}
static std::string rstr(MMRESULT r) { return r == 0xdead ? std::string("-") : fmt("%u", r); }
static std::string idstr(UINT id) { return id ? "id" : "0"; }

// one side's answers (counts exact where timing can't change them), compared as strings
static std::string wm_timer_side(const WApi& k) {
    std::string r;
    TCtx dummy;
    dummy.api = &k;
    // the arguments refused / accepted (the accepted ones killed at once)
    const struct { UINT delay, res, flags; } args[] = {
        {0, 10, 0}, {1000001, 10, 0}, {0xffffffffu, 10, 0}, {1000000, 10, 0}, {50, 0, 0}, {50, 2000000, 0},
        {50, 1, 2}, {50, 1, 4}, {50, 1, 8}, {50, 1, 0x40}, {50, 1, 0x80}, {50, 1, 0x101}, {50, 1, 0x200},
        {50, 1, 0x1000}, {50, 1, 0x80000000u},
    };
    for (const auto& a : args) {
        UINT id = k.timeSetEvent(a.delay, a.res, tick, (DWORD_PTR)&dummy, a.flags);
        r += fmt("set(%u,%u,%x)=%s ", a.delay, a.res, a.flags, idstr(id).c_str());
        if (id) r += fmt("kill=%u ", k.timeKillEvent(id));
    }
    // ids: never 0 / -1, all different while alive
    UINT ids[8];
    for (UINT& id : ids) id = tset(dummy, 100000, TIME_PERIODIC);
    bool distinct = true, sane = true;
    for (int i = 0; i < 8; i++) {
        if (ids[i] == 0 || ids[i] == 0xffffffffu) sane = false;
        for (int j = 0; j < i; j++) if (ids[i] == ids[j]) distinct = false;
    }
    for (UINT id : ids) k.timeKillEvent(id);
    r += fmt("| ids sane %d distinct %d, fired %ld ", sane, distinct, dummy.n.load());
    // a null callback: runs, calls nothing
    UINT nid = k.timeSetEvent(10, 1, 0, 0, TIME_ONESHOT);
    ::Sleep(60);
    r += fmt("| null cb %s, then kill=%u ", idstr(nid).c_str(), k.timeKillEvent(nid));
    // unknown ids
    r += fmt("| kill 0=%u 12345=%u -1=%u ", k.timeKillEvent(0), k.timeKillEvent(12345), k.timeKillEvent(0xffffffffu));
    // a one-shot fires once, on another thread, (id, 0, user, 0, 0); gone after: kill -> NOCANDO
    {
        TCtx c; c.api = &k;
        UINT id = tset(c, 20, TIME_ONESHOT);
        ::Sleep(150);
        r += fmt("| oneshot %s n=%ld args_ok=%d other_thread=%d kill_after=%u ", idstr(id).c_str(), c.n.load(),
                 !c.bad_args, !c.other_tid, k.timeKillEvent(id));
    }
    // a one-shot killing itself from its callback
    {
        TCtx c; c.api = &k; c.kill_at = 1;
        UINT id = tset(c, 10, TIME_ONESHOT);
        ::Sleep(100);
        r += fmt("| oneshot self-kill=%s n=%ld kill_after=%u ", rstr(c.kill_result).c_str(), c.n.load(), k.timeKillEvent(id));
    }
    // a one-shot killed before it fires
    {
        TCtx c; c.api = &k;
        UINT id = tset(c, 50, TIME_ONESHOT);
        ::Sleep(10);
        MMRESULT kr = k.timeKillEvent(id);
        ::Sleep(100);
        r += fmt("| oneshot killed early=%u n=%ld ", kr, c.n.load());
    }
    // a periodic one killing itself on its 3rd tick
    {
        TCtx c; c.api = &k; c.kill_at = 3;
        UINT id = tset(c, 10, TIME_PERIODIC);
        ::Sleep(200);
        r += fmt("| periodic self-kill=%s n=%ld kill_again=%u ", rstr(c.kill_result).c_str(), c.n.load(), k.timeKillEvent(id));
    }
    // kill stops a periodic one: nothing after timeKillEvent returns
    {
        TCtx c; c.api = &k;
        UINT id = tset(c, 10, TIME_PERIODIC);
        ::Sleep(105);
        MMRESULT kr = k.timeKillEvent(id);
        while (c.running) ::Sleep(0);
        long at_kill = c.n.load();
        ::Sleep(100);
        r += fmt("| kill=%u ticks after kill=%ld one thread=%d args_ok=%d ", kr, c.n.load() - at_kill, !c.many_tids, !c.bad_args);
    }
    // TIME_KILL_SYNCHRONOUS while the callback sleeps: the kill waits for it
    {
        TCtx c; c.api = &k; c.sleep_at = 1; c.sleep_ms = 60;
        UINT id = tset(c, 10, TIME_PERIODIC | TIME_KILL_SYNCHRONOUS);
        while (!c.running) ::Sleep(0);
        MMRESULT kr = k.timeKillEvent(id);
        r += fmt("| sync kill=%u running after=%d ", kr, (int)c.running.load());
        ::Sleep(80);
    }
    // a timer set from inside a callback fires
    {
        TCtx c, inner; c.api = inner.api = &k; c.set_at = 1; c.nested = &inner;
        UINT id = tset(c, 10, TIME_PERIODIC);
        ::Sleep(100);
        k.timeKillEvent(id);
        ::Sleep(20);
        r += fmt("| nested set=%s inner n=%ld ", c.set_result == 0xdead ? "-" : idstr(c.set_result).c_str(), inner.n.load());
    }
    // two timers: one thread, callbacks never overlap
    {
        TCtx a, b; a.api = b.api = &k;
        a.sleep_at = 2; a.sleep_ms = 20;
        UINT ia = tset(a, 1, TIME_PERIODIC), ib = tset(b, 1, TIME_PERIODIC);
        ::Sleep(200);
        k.timeKillEvent(ia);
        k.timeKillEvent(ib);
        ::Sleep(30);
        r += fmt("| two timers same thread=%d overlap=%d ", a.tid == b.tid, a.overlap.load() | b.overlap.load());
    }
    return r;
}

// the rates: real and shim side by side for ~2 s at 1 / 10 / 16 ms; and a slow tick's catch-up
static void wm_timer_rates() {
    const UINT periods[] = {1, 10, 16};
    for (UINT p : periods) {
        TCtx c[2];
        UINT id[2];
        for (int i = 0; i < 2; i++) { c[i].api = k_wapis[i]; id[i] = tset(c[i], p, TIME_PERIODIC); }
        ::Sleep(2000);
        for (int i = 0; i < 2; i++) k_wapis[i]->timeKillEvent(id[i]);
        const long expect = 2000 / (long)p, tol = 2 + expect / 50;
        compare_near(fmt("periodic %u ms: ticks in 2 s", p), c[0].n.load(), c[1].n.load(), tol);
        printf("  periodic %u ms: real %ld, shim %ld ticks (nominal %ld)\n", p, c[0].n.load(), c[1].n.load(), expect);
        ::Sleep(30);
    }
    // a 10 ms timer whose 3rd tick takes 55 ms: the missed ticks come at once after it, then on time
    TCtx c[2];
    UINT id[2];
    for (int i = 0; i < 2; i++) { c[i].api = k_wapis[i]; c[i].sleep_at = 3; c[i].sleep_ms = 55; id[i] = tset(c[i], 10, TIME_PERIODIC); }
    ::Sleep(205);
    for (int i = 0; i < 2; i++) k_wapis[i]->timeKillEvent(id[i]);
    ::Sleep(60);
    long burst[2];
    for (int i = 0; i < 2; i++) {
        burst[i] = 0;
        for (long t = 3; t < c[i].n && t < 256; t++)
            if (c[i].stamps[t] - c[i].stamps[3] <= 4) burst[i]++;
    }
    compare_near("slow tick: ticks in ~200 ms", c[0].n.load(), c[1].n.load(), 2);
    compare("slow tick: missed ticks caught up in a burst (>= 3 within 4 ms)", fmt("%d", burst[0] >= 3), fmt("%d", burst[1] >= 3));
    printf("  slow tick: real %ld ticks (burst %ld), shim %ld (burst %ld)\n", c[0].n.load(), burst[0], c[1].n.load(), burst[1]);
}

// ---- the joysticks (no gamepad attached) -------------------------------------------------------------------
static std::string wm_joy(const WApi& k) {
    std::string r = fmt("num=%u ", k.joyGetNumDevs());
    const UINT ids[] = {0, 1, 9, 10, 15, 16, 100};
    for (UINT id : ids) {
        JOYCAPSA caps;
        memset(&caps, 0xcc, sizeof caps);
        MMRESULT m = k.joyGetDevCapsA(id, &caps, sizeof caps);
        uint8_t ref[sizeof caps];
        memset(ref, 0xcc, sizeof ref);
        r += fmt("caps(%u)=%u%s ", id, m, memcmp(ref, &caps, sizeof caps) ? "(written)" : "");
        JOYINFOEX info;
        memset(&info, 0xcc, sizeof info);
        info.dwSize = sizeof info;
        info.dwFlags = 0x83;
        m = k.joyGetPosEx(id, &info);
        r += fmt("pos(%u)=%u size=%lu flags=%lx x=%lx ", id, m, info.dwSize, info.dwFlags, info.dwXpos);
    }
    JOYCAPSA caps;
    memset(&caps, 0xcc, sizeof caps);
    r += fmt("caps size 4=%u size 0=%u size 8=%u ", k.joyGetDevCapsA(0, &caps, 4), k.joyGetDevCapsA(0, &caps, 0),
             k.joyGetDevCapsA(0, &caps, 8));
    r += fmt("caps(-1)=%u ", k.joyGetDevCapsA((UINT_PTR)-1, &caps, sizeof caps));
    r += fmt("untouched=%d ", caps.wMid == 0xcccc && caps.szOEMVxD[259] == (char)0xcc);
    return r;
}

static void tlog(const char* f, ...) {
    va_list ap;
    va_start(ap, f);
    printf("  [plat] ");
    vprintf(f, ap);
    printf("\n");
    va_end(ap);
}

static void winmm() {
    printf("- winmm: the clock\n");
    wm_clock();
    printf("- winmm: caps, periods\n");
    compare("timeGetDevCaps", wm_caps(k_wreal), wm_caps(k_wshim));
    compare("timeBeginPeriod / timeEndPeriod", wm_periods(k_wreal), wm_periods(k_wshim));
    printf("- winmm: the multimedia timer\n");
    compare("timeSetEvent / timeKillEvent", wm_timer_side(k_wreal), wm_timer_side(k_wshim));
    wm_timer_rates();
    printf("- winmm: the joysticks\n");
    plat::Host h = {0, 0, &tlog};
    plat::set_host(h);
    plat::pads_update();
    int pads = 0;
    for (int i = 0; i < plat::PAD_SLOTS; i++) if (plat::pad(i)) pads++;
    if (pads) {
        g_noted++;
        printf("note: %d gamepad(s) attached: the no-gamepad comparison is skipped\n", pads);
    } else {
        compare("joysticks, nothing attached", wm_joy(k_wreal), wm_joy(k_wshim));
    }
    g_noted++;
    printf("note: TIME_CALLBACK_EVENT_SET / _PULSE (the callback a Win32 event) is not supported by the shim (0)\n");
    HANDLE ev = ::CreateEventA(0, FALSE, FALSE, 0);
    UINT ri = ::timeSetEvent(10, 1, (LPTIMECALLBACK)ev, 0, TIME_ONESHOT | TIME_CALLBACK_EVENT_SET);
    UINT si = plat::timeSetEvent(10, 1, (plat::TIMECALLBACK)ev, 0, TIME_ONESHOT | TIME_CALLBACK_EVENT_SET);
    printf("      (real: %s, shim: %s)\n", idstr(ri).c_str(), idstr(si).c_str());
    ::WaitForSingleObject(ev, 100);
    ::CloseHandle(ev);
}

// ---- child processes: ExitProcess, std handles redirected ----------------------------------------------
static DWORD run_child(const char* args, HANDLE out_handle, bool detached) {
    char exe[MAX_PATH], cmd[MAX_PATH + 64];
    ::GetModuleFileNameA(0, exe, MAX_PATH);
    sprintf(cmd, "\"%s\" %s", exe, args);
    STARTUPINFOA si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (out_handle) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = out_handle;
        si.hStdError = out_handle;
    }
    if (!::CreateProcessA(exe, cmd, 0, 0, out_handle != 0, detached ? DETACHED_PROCESS : 0, 0, 0, &si, &pi)) return 0xfffffff0;
    ::WaitForSingleObject(pi.hProcess, 60000);
    DWORD code = 0xfffffff1;
    ::GetExitCodeProcess(pi.hProcess, &code);
    ::CloseHandle(pi.hProcess);
    ::CloseHandle(pi.hThread);
    return code;
}
// ---- the program (2.8c): GetModuleFileNameA, its path set to this program's (as the hook sets BM95.EXE's), and
// GetVersionExA (this test, like BM95.EXE and bmport.exe, has no manifest naming Windows 10: NT 6.2.9200)
#pragma warning(disable : 4996)   // (GetVersionExA: deprecated)
static std::string program_side(const Api& k, bool shim) {
    std::string out;
    char me[MAX_PATH];
    const DWORD len = ::GetModuleFileNameA(0, me, MAX_PATH);
    const DWORD sizes[] = {0, 1, 5, len - 1, len, len + 1, len + 2, 0x104};
    for (DWORD n : sizes) {
        char buf[0x200];
        memset(buf, 'x', sizeof buf);
        arm(k);
        const DWORD r = shim ? plat::GetModuleFileNameA(0, buf, n) : ::GetModuleFileNameA(0, buf, n);
        out += fmt("[size %lu: %lu %s '%.*s' then %02x] ", n, r, err(k).c_str(), (int)(n < sizeof buf ? n : 0), buf,
                   (uint8_t)buf[n < sizeof buf ? n : 0]);
    }
    arm(k);
    char buf[64];
    const DWORD r = shim ? plat::GetModuleFileNameA((plat::HANDLE)(uintptr_t)0x12340000, buf, sizeof buf)
                         : ::GetModuleFileNameA((HMODULE)(uintptr_t)0x12340000, buf, sizeof buf);
    out += fmt("[another module: %lu %s] ", r, err(k).c_str());
    for (DWORD size : {0x94u, 0x9cu, 0x90u}) {
        uint8_t vi[0x100];
        memset(vi, 0xab, sizeof vi);
        *(DWORD*)vi = size;
        arm(k);
        const BOOL ok = shim ? plat::GetVersionExA((plat::OSVERSIONINFOA*)vi) : ::GetVersionExA((OSVERSIONINFOA*)vi);
        const DWORD* d = (const DWORD*)vi;
        out += fmt("[version %lx: %d %s %lu.%lu.%lu platform %lu csd '%s'", size, ok, err(k).c_str(), d[1], d[2], d[3], d[4],
                   ok ? (const char*)vi + 20 : "");
        if (ok && size == 0x9c) out += fmt(" sp %u.%u type %u", *(WORD*)(vi + 0x94), *(WORD*)(vi + 0x96), vi[0x9a]);
        out += "] ";
    }
    return out;
}
static void program() {
    char me[MAX_PATH];
    ::GetModuleFileNameA(0, me, MAX_PATH);
    plat::set_program_path(me);
    compare("the program's path and the version", program_side(k_real, false), program_side(k_shim, true));
}

static void children() {
    compare("ExitProcess(37) in a child", "37", fmt("%lu", run_child("--exit 37", 0, false)));
    SECURITY_ATTRIBUTES sa = {sizeof sa, 0, TRUE};
    // stdout to a file, to a pipe, to NUL, and no console at all: the child compares GetStdHandle/GetFileType
    std::string f = g_root + "\\stdout.txt";
    HANDLE fh = ::CreateFileA(f.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, 0);
    compare("std handles, stdout a file (child's mismatches)", "0", fmt("%lu", run_child("--std", fh, false)));
    ::CloseHandle(fh);
    HANDLE rd, wr;
    ::CreatePipe(&rd, &wr, &sa, 1 << 16);
    compare("std handles, stdout a pipe (child's mismatches)", "0", fmt("%lu", run_child("--std", wr, false)));
    ::CloseHandle(wr);
    ::CloseHandle(rd);
    HANDLE nul = ::CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, 0);
    compare("std handles, stdout NUL (child's mismatches)", "0", fmt("%lu", run_child("--std", nul, false)));
    ::CloseHandle(nul);
    compare("std handles, no console (child's mismatches)", "0", fmt("%lu", run_child("--std", 0, true)));
}

int main(int argc, char** argv) {
    setvbuf(stdout, 0, _IONBF, 0);
    uint32_t seed = 1;
    int steps = 3000, runs = 3;
    bool winmm_only = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--exit") && i + 1 < argc) plat::ExitProcess((UINT)atoi(argv[i + 1]));
        if (!strcmp(argv[i], "--std")) { std_handles(); return g_bad; }
        if (!strcmp(argv[i], "-seed") && i + 1 < argc) seed = (uint32_t)strtoul(argv[++i], 0, 0);
        else if (!strcmp(argv[i], "-steps") && i + 1 < argc) steps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-runs") && i + 1 < argc) runs = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-v")) g_verbose = true;
        else if (!strcmp(argv[i], "-winmm")) winmm_only = true;
    }
    char tmp[MAX_PATH];
    ::GetTempPathA(MAX_PATH, tmp);
    g_root = fmt("%splat_test_%lu", tmp, ::GetCurrentProcessId());
    if (!g_root.empty() && g_root.back() == '\\') g_root.pop_back();
    ::CreateDirectoryA(g_root.c_str(), 0);
    // (both end in "work": a path that climbs out of one names it the same as the other)
    ::CreateDirectoryA((g_root + "\\real").c_str(), 0);
    ::CreateDirectoryA((g_root + "\\shim").c_str(), 0);
    ::CreateDirectoryA((g_root + "\\real\\same").c_str(), 0);
    ::CreateDirectoryA((g_root + "\\shim\\same").c_str(), 0);
    g_dirs[0] = g_root + "\\real\\same\\work";
    g_dirs[1] = g_root + "\\shim\\same\\work";
    printf("plat_test: scratch %s, seed %u, %d runs x %d steps (each also with the resolver listing every folder)\n",
           g_root.c_str(), seed, runs, steps);

    if (winmm_only) {
        winmm();
        ::SetCurrentDirectoryA(tmp);
        rm_tree(g_root);
        printf("plat_test: %d checks, %d mismatches%s\n", g_checks, g_bad, g_noted ? " (plus the notes above: documented differences)" : "");
        return g_bad;
    }
    std_handles();
    printf("- dates\n");
    dates();
    printf("- times\n");
    times();
    printf("- memory, misc, children\n");
    compare("memory", memory(k_real), memory(k_shim));
    compare("mutex, Ctrl handler, process", misc(k_real, "r"), misc(k_shim, "s"));
    program();
    children();
    printf("- edges\n");
    edges();
    for (int r = 0; r < runs; r++) {
        printf("- random files, seed %u\n", seed + r);
        random_files(seed + r, steps, false);
        random_files(seed + r, steps, true);
    }
    build_tree(g_dirs[0]);
    build_tree(g_dirs[1]);
    long_names();
    winmm();

    ::SetCurrentDirectoryA(tmp);
    rm_tree(g_root);
    printf("plat_test: %d checks, %d mismatches%s\n", g_checks, g_bad, g_noted ? " (plus the notes above: documented differences)" : "");
    return g_bad;
}
