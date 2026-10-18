// bmport -- stage 2.8b1: the platform API's kernel32 part. See plat.h.
//
// The imports the rewrites reach (hook/rw_*.cpp through game:: import thunks or IAT slots), 30 of them:
//
//   files        CreateFileA ReadFile WriteFile SetFilePointer CloseHandle GetFileType DeleteFileA
//                GetFileAttributesA SetCurrentDirectoryA                                      (rw_io.cpp)
//   directories  FindFirstFileA FindNextFileA FindClose                                       (rw_dir.cpp)
//   time         GetLocalTime GetTimeZoneInformation (rw_time.cpp); FileTimeToLocalFileTime
//                LocalFileTimeToFileTime FileTimeToDosDateTime DosDateTimeToFileTime        (rw_dir.cpp)
//   memory       VirtualAlloc VirtualFree (rw_heap.cpp); GlobalAlloc GlobalFree (rw_net_drv.cpp)
//   the rest     GetLastError (rw_io / rw_dir / rw_gnw_dd), GetStdHandle SetStdHandle GetCurrentProcessId
//                (rw_io), WriteFile ExitProcess SetConsoleCtrlHandler (rw_exit), Sleep (rw_misc),
//                CreateMutexA (rw_gnw_dd) and CloseHandle (rw_gnw_win)
//   2.8c         GetModuleFileNameA GetVersionExA (rw_gnw_winmain: WinMain's argv and version check) -- 32 now
//
// Everything below the "OS primitives" line is the only OS-specific code. Everything above it is shared and
// runs on Windows too, so the Windows sessions exercise what Linux runs.
//
// Semantics (checked against real kernel32 by test/plat_test.cpp):
//   - Paths: '\' and '/' both separate; a relative path is made absolute against the process cwd and then
//     normalised the Win32 way (".", "..", repeated separators, trailing dots and spaces on a component).
//     Each component is then looked up as given, and if that fails, by listing its directory and matching
//     the name case-insensitively (ASCII) -- the Linux filesystem is case-sensitive, the game's names aren't.
//     Drive letters: "X:\a" is absolute on drive X (Windows) / from "/" (Linux); "X:a" is relative to the
//     cwd when X is the cwd's drive (always, on Linux), else to X's root. "\a" is the cwd's root. DOS device
//     names (CON, NUL, COM1, CONOUT$, \\.\...) are refused as not found: the serial and console paths that
//     open them are not reached by the rewrites, and Linux has no such files.
//   - Handles: one table (file, find, mutex), values 0x70000000 + 4n, never 0 or -1; a value no real API
//     accepts, so original code handing one to an unshimmed import fails cleanly. Closed values are reused
//     lowest first, as Windows does. Handle VALUES differ from real Windows (the game only stores them).
//   - Sharing: CreateFileA's share modes are enforced between the shims' own open files (the Windows rules),
//     and DeleteFileA of an open file fails with ERROR_SHARING_VIOLATION (the game never shares delete).
//   - Std handles: GetStdHandle gives a handle on the process's fd 0/1/2 if that is open, else 0 (a GUI
//     process without a console, as Windows); SetStdHandle stores any value. Closing one doesn't close the fd.
//   - Last error: per thread, the shims' own; success leaves it as Windows does (see each function).
//   - Attributes: a directory is 0x10, a file 0x20 (archive: what every file the game writes gets on
//     Windows), plus 0x01 when read-only. Find data: last-write time exact, creation / access times at whole
//     seconds (the game reads only the write time), cAlternateFileName empty (no 8.3 aliases).
//   - Directory listings come sorted as NTFS gives them (upper-cased byte order, "." and ".." first).
//   - The mutex: named mutexes live in this process only -- ERROR_ALREADY_EXISTS only when this process
//     already holds the name (a fresh process: two copies of the game may run, as net.cpp intends).
//   - The time zone: built from the OS's local-time offsets over the current year (transitions found by
//     search), so the struct is what Windows gives for the same zone; names from the OS.
#define _CRT_SECURE_NO_WARNINGS
#if !defined(_WIN32)
#define _FILE_OFFSET_BITS 64
#endif
#include "plat.h"
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <time.h>
#include <algorithm>
#include <map>
#include <mutex>
#include <set>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <direct.h>
#include <process.h>
#include <filesystem>
#else
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <dirent.h>
#include <sched.h>
#include <pthread.h>
#include <atomic>
#endif

namespace plat {

namespace {

// ---- last error, the lock ------------------------------------------------------------------------------
thread_local DWORD t_last_error;
std::recursive_mutex g_lock;
typedef std::lock_guard<std::recursive_mutex> Guard;

inline void set_err(DWORD e) { t_last_error = e; }
inline HANDLE invalid_handle() { return (HANDLE)(uintptr_t)PLAT_INVALID_HANDLE; }

DWORD err_from_errno(int e) {
    switch (e) {
    case ENOENT: return PLAT_ERROR_FILE_NOT_FOUND;
    case ENOTDIR: return PLAT_ERROR_PATH_NOT_FOUND;
    case EACCES: case EPERM: case EROFS: case EISDIR: return PLAT_ERROR_ACCESS_DENIED;
    case EEXIST: return PLAT_ERROR_FILE_EXISTS;
    case EMFILE: case ENFILE: return 4;                  // ERROR_TOO_MANY_OPEN_FILES
    case ENOSPC: return PLAT_ERROR_DISK_FULL;
    case EBADF: return PLAT_ERROR_INVALID_HANDLE;
    case EINVAL: return PLAT_ERROR_INVALID_PARAMETER;
    case EBUSY: case ETXTBSY: return PLAT_ERROR_SHARING_VIOLATION;
    default: return PLAT_ERROR_ACCESS_DENIED;
    }
}

inline char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }
inline char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
bool equal_icase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) if (upper(a[i]) != upper(b[i])) return false;
    return true;
}
std::string lowered(std::string s) { for (char& c : s) c = lower(c); return s; }
// NTFS's order: names compared upper-cased, byte by byte
bool ntfs_less(const std::string& a, const std::string& b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; i++) {
        const uint8_t x = (uint8_t)upper(a[i]), y = (uint8_t)upper(b[i]);
        if (x != y) return x < y;
    }
    return a.size() < b.size();
}

// ---- paths ---------------------------------------------------------------------------------------------
// Win32's rules, as real kernel32 applies them (test/plat_test.cpp's "edges"): "." and ".." are resolved
// before anything is looked up (even through a file: "a.txt\.." is the folder); then a component ending in
// one '.' loses it ("Sub1.\x" is "Sub1\x", "Sub1..\x" is not), and the LAST component, unless the name ends
// in a separator, loses all its trailing dots and spaces ("a.txt. ." is "a.txt"; "Sub1 \x" is not in
// "Sub1"); repeated separators count once.
bool g_force_scan;

struct Parsed {
    std::string root;                  // "C:/" / "/" / "//server/share/"
    std::vector<std::string> comps;    // normalised, below the root
    std::string pattern;               // FindFirstFileA: the last component (the pattern), when there is one
    bool trailing_sep = false;         // the name ended with a separator
    bool trailing_backslash = false;   // ... with a backslash
    bool empty = false;
    bool rel_type = false;             // the name was relative ("a", "..\a"; not "\a", "C:a", "C:\a")
    bool nothing = false;              // a pattern of dots and spaces ("..."): matches nothing
    bool relative = false;             // a plain relative name ("a", ".\a"), resolving inside the cwd
    DWORD err = 0;                     // ERROR_INVALID_NAME for a bad character
};

// the root of an absolute '/'-separated path, and where its components start; false: not absolute
bool split_root(const std::string& s, std::string* root, size_t* rest, char* drive_rel) {
    *drive_rel = 0;
    if (s.size() >= 2 && ((s[0] | 0x20) >= 'a' && (s[0] | 0x20) <= 'z') && s[1] == ':') {
        if (s.size() >= 3 && s[2] == '/') { *root = os::drive_root(s[0]); *rest = 3; return true; }
        *drive_rel = s[0];
        *rest = 2;
        return false;
    }
    if (s.size() >= 2 && s[0] == '/' && s[1] == '/') {          // UNC: //server/share/
        size_t a = s.find('/', 2);
        size_t b = a == std::string::npos ? std::string::npos : s.find('/', a + 1);
        if (b == std::string::npos) { *root = s + "/"; *rest = s.size(); }
        else { *root = s.substr(0, b + 1); *rest = b + 1; }
        return true;
    }
    *rest = 0;
    return false;
}
void push_comp(std::vector<std::string>& v, const std::string& c) {
    if (c.empty() || c == ".") return;
    if (c == "..") { if (!v.empty()) v.pop_back(); return; }
    v.push_back(c);
}
// then every component ending in a single '.' loses it ("Sub1." is "Sub1", "Sub1.." stays)
void trim_single_dots(std::vector<std::string>& v) {
    for (std::string& c : v)
        if (c.size() >= 2 && c.back() == '.' && c[c.size() - 2] != '.') c.pop_back();
}
void split_comps(const std::string& s, size_t from, std::vector<std::string>& out) {
    size_t i = from;
    while (i < s.size()) {
        size_t j = s.find('/', i);
        if (j == std::string::npos) j = s.size();
        if (j > i) push_comp(out, s.substr(i, j - i));
        i = j + 1;
    }
}
std::string strip_dots_spaces(std::string c) {
    while (!c.empty() && (c.back() == '.' || c.back() == ' ')) c.pop_back();
    return c;
}
// name -> root + components. want_pattern: FindFirstFileA's, whose last component is a pattern (wildcards
// allowed there; trailing dots and spaces dropped, but a final '.' put back: "*." means "no extension").
Parsed parse(const char* name, bool want_pattern) {
    Parsed p;
    std::string s = name ? name : "";
    if (s.empty()) { p.empty = true; return p; }
    p.trailing_backslash = s.back() == '\\';
    for (char& c : s) if (c == '\\') c = '/';
    size_t last = s.rfind('/');                                    // where the last component starts
    last = last == std::string::npos ? 0 : last + 1;
    for (size_t i = 0; i < s.size(); i++) {
        const uint8_t c = (uint8_t)s[i];
        const bool wild = c == '*' || c == '?' || c == '<' || c == '>' || c == '"';
        if (c < 32 || c == '|' || (wild && !(want_pattern && i >= last)) || (c == ':' && i != 1)) {
            p.err = PLAT_ERROR_INVALID_NAME;
            return p;
        }
    }
    std::string cwd = os::getcwd();
    for (char& c : cwd) if (c == '\\') c = '/';
    std::string cwd_root;
    size_t cwd_rest;
    char dummy;
    if (!split_root(cwd, &cwd_root, &cwd_rest, &dummy)) { cwd_root = cwd.substr(0, 1); cwd_rest = 1; }
    if (!cwd_root.empty() && cwd_root.back() != '/') cwd_root += '/';
    size_t rest;
    char drive_rel;
    std::string body;
    if (split_root(s, &p.root, &rest, &drive_rel)) {
        body = s.substr(rest);
    } else if (drive_rel) {                                        // "X:a"
        std::string r = os::drive_root(drive_rel);
        if (equal_icase(r, cwd_root)) { p.root = cwd_root; split_comps(cwd, cwd_rest, p.comps); }
        else p.root = r;
        body = s.substr(rest);
    } else if (s[0] == '/') {                                      // "\a": the cwd's drive
        p.root = cwd_root;
        body = s.substr(1);
    } else {
        p.root = cwd_root;
        split_comps(cwd, cwd_rest, p.comps);
        body = s;
        p.relative = p.rel_type = true;
    }
    const size_t ncwd = p.relative ? p.comps.size() : 0;
    p.trailing_sep = !body.empty() && body.back() == '/';
    if (want_pattern && !p.trailing_sep) {
        const size_t k = body.rfind('/');
        const std::string leaf = k == std::string::npos ? body : body.substr(k + 1);
        const std::string t = strip_dots_spaces(leaf);
        if (!t.empty()) {
            p.pattern = t + (leaf.back() == '.' ? "." : "");
            body = k == std::string::npos ? std::string() : body.substr(0, k);
        }
        else if (leaf != "." && leaf != "..") {
            p.nothing = true;
            p.pattern = leaf;
            body = k == std::string::npos ? std::string() : body.substr(0, k);
        }
        // ("." / "..": an ordinary path, whose last component is the pattern)
    }
    std::vector<std::string> cwd_comps(p.comps.begin(), p.comps.begin() + ncwd);
    split_comps(body, 0, p.comps);
    trim_single_dots(p.comps);
    if (p.relative) {                                              // still inside the cwd?
        p.relative = p.comps.size() > ncwd;
        for (size_t i = 0; p.relative && i < ncwd; i++) p.relative = equal_icase(p.comps[i], cwd_comps[i]);
    }
    if (!p.trailing_sep && p.pattern.empty() && !p.comps.empty()) {
        p.comps.back() = strip_dots_spaces(p.comps.back());
        if (p.comps.back().empty()) p.comps.pop_back();
        if (want_pattern && !p.comps.empty()) { p.pattern = p.comps.back(); p.comps.pop_back(); }
    }
    return p;
}
bool is_device(const Parsed& p, const std::string& leaf) {
    if (p.root.size() >= 4 && p.root.compare(0, 4, "//./") == 0) return true;
    if (p.root.size() >= 4 && p.root.compare(0, 4, "//?/") == 0) return true;
    std::string b = leaf.substr(0, leaf.find('.'));
    while (!b.empty() && b.back() == ' ') b.pop_back();
    for (char& c : b) c = upper(c);
    if (b == "CON" || b == "PRN" || b == "AUX" || b == "NUL" || b == "CONIN$" || b == "CONOUT$") return true;
    if (b.size() == 4 && (b.compare(0, 3, "COM") == 0 || b.compare(0, 3, "LPT") == 0) && b[3] >= '1' && b[3] <= '9')
        return true;
    return false;
}
std::string join(const std::string& dir, const std::string& name) {
    if (!dir.empty() && dir.back() == '/') return dir + name;
    return dir + "/" + name;
}
// one component of `dir`: as given, else the listing's case-insensitive match (an exact-case one first).
// (A name ending in a dot or space is only ever matched from the listing: the OS would drop the ending.)
bool find_comp(const std::string& dir, const std::string& comp, std::string* disk, os::Stat* st) {
    const bool odd_end = comp.back() == '.' || comp.back() == ' ';
    if (!g_force_scan && !odd_end && os::stat(join(dir, comp).c_str(), st)) { *disk = comp; return true; }
    std::vector<std::string> names;
    if (!os::list_dir(dir.c_str(), &names)) return false;
    const std::string* best = 0;
    for (const std::string& n : names) {
        if (n == comp) { best = &n; break; }
        if (!best && equal_icase(n, comp)) best = &n;
    }
    if (!best || !os::stat(join(dir, *best).c_str(), st)) return false;
    *disk = *best;
    return true;
}

struct Res {
    DWORD err = 0;
    bool parent_ok = false, exists = false, trailing_sep = false, trailing_backslash = false, empty = false,
         device = false;
    bool dir_is_file = false;          // !parent_ok because the folder it is in is a file
    os::Stat st{};
    std::string path, dir, leaf, key;
};
// the directories of `comps` (the first ndirs) walked from the root
Res walk(const Parsed& p, size_t ndirs) {
    Res r;
    std::string cur = p.root;
    os::Stat st{};
    if (!os::stat(cur.c_str(), &st) || !st.is_dir) { r.path = cur; return r; }
    for (size_t i = 0; i < ndirs; i++) {
        std::string disk;
        const bool found = find_comp(cur, p.comps[i], &disk, &st);
        if (!found || !st.is_dir) {
            r.dir_is_file = found && i + 1 == ndirs;
            for (size_t j = i; j < p.comps.size(); j++) cur = join(cur, p.comps[j]);
            r.path = cur;
            return r;                                              // a folder on the way is missing
        }
        cur = join(cur, disk);
    }
    r.parent_ok = true;
    r.dir = cur;
    r.st = st;
    r.path = cur;
    return r;
}
// a whole path: the directories, then the last component (it may not exist)
Res resolve(const char* name) {
    Parsed p = parse(name, false);
    Res r;
    if (p.empty) { r.empty = true; return r; }
    if (p.err) { r.err = p.err; return r; }
    if (is_device(p, p.comps.empty() ? std::string() : p.comps.back())) { r.device = true; return r; }
    if (p.comps.empty()) {                                         // the root itself
        r = walk(p, 0);
        r.exists = r.parent_ok;
    } else {
        r = walk(p, p.comps.size() - 1);
        if (r.parent_ok) {
            std::string disk;
            os::Stat st{};
            r.leaf = p.comps.back();
            if (find_comp(r.dir, r.leaf, &disk, &st)) { r.exists = true; r.st = st; r.leaf = disk; }
            r.path = join(r.dir, r.leaf);
        }
    }
    r.trailing_sep = p.trailing_sep;
    r.trailing_backslash = p.trailing_backslash;
    r.key = lowered(r.path);
    return r;
}

// ---- handles -----------------------------------------------------------------------------------------
enum Kind { K_FREE, K_FILE, K_FIND, K_MUTEX };
struct Obj {
    Kind kind = K_FREE;
    int fd = -1;
    bool rd = false, wr = false, del = false, is_std = false;
    DWORD share = 0;
    std::string key;                   // a file: its path (lower-cased); a mutex: its name
    std::vector<WIN32_FIND_DATAA> found;
    size_t next = 0;
};
const uintptr_t k_handle_base = 0x70000000u;
std::vector<Obj> g_objs;

HANDLE new_obj(Obj&& o) {
    size_t i = 0;
    while (i < g_objs.size() && g_objs[i].kind != K_FREE) i++;
    if (i == g_objs.size()) g_objs.emplace_back();
    g_objs[i] = std::move(o);
    return (HANDLE)(k_handle_base + i * 4);
}
Obj* get_obj(HANDLE h, Kind kind) {
    const uintptr_t v = (uintptr_t)h;
    if (v < k_handle_base || (v - k_handle_base) % 4) return 0;
    const size_t i = (v - k_handle_base) / 4;
    if (i >= g_objs.size() || g_objs[i].kind == K_FREE) return 0;
    if (kind != K_FREE && g_objs[i].kind != kind) return 0;
    return &g_objs[i];
}

// the Windows sharing rules between an open (or delete) and the files already open
// (opens without read, write or delete access take no part, either way)
bool share_conflict(const std::string& key, bool rd, bool wr, bool del, DWORD share) {
    if (!rd && !wr && !del) return false;
    for (const Obj& o : g_objs) {
        if (o.kind != K_FILE || o.is_std || o.key != key || (!o.rd && !o.wr && !o.del)) continue;
        if ((rd && !(o.share & PLAT_FILE_SHARE_READ)) || (wr && !(o.share & PLAT_FILE_SHARE_WRITE)) ||
            (del && !(o.share & PLAT_FILE_SHARE_DELETE)))
            return true;
        if ((o.rd && !(share & PLAT_FILE_SHARE_READ)) || (o.wr && !(share & PLAT_FILE_SHARE_WRITE)) ||
            (o.del && !(share & PLAT_FILE_SHARE_DELETE)))
            return true;
    }
    return false;
}

// the std handles: fd 0/1/2 when open (first use)
HANDLE g_std[3];
bool g_std_init;
void std_init() {
    if (g_std_init) return;
    g_std_init = true;
    for (int i = 0; i < 3; i++) {
        if (os::fd_kind(i) == os::FD_NONE) continue;
        Obj o;
        o.kind = K_FILE;
        o.fd = i;
        o.rd = o.wr = true;
        o.is_std = true;
        o.share = PLAT_FILE_SHARE_READ | PLAT_FILE_SHARE_WRITE;
        g_std[i] = new_obj(std::move(o));
    }
}

DWORD attrs_of(const os::Stat& st) {
    return (st.is_dir ? PLAT_FILE_ATTRIBUTE_DIRECTORY : PLAT_FILE_ATTRIBUTE_ARCHIVE) |
           (st.readonly ? (DWORD)PLAT_FILE_ATTRIBUTE_READONLY : 0u);
}

// ---- the DOS wildcards (FindFirstFileA) --------------------------------------------------------------
// kernel32 turns the pattern into NT's DOS wildcards before the file system matches it:
//   "*.*" -> "*";  '?' -> DOS_QM;  a '.' before a '?' or '*', or at the end -> DOS_DOT;
//   a '*' before a '.' -> DOS_STAR  ('<' '>' '"' given are those already)
enum { W_STAR = -1, W_QM = -2, W_DOS_STAR = -3, W_DOS_QM = -4, W_DOS_DOT = -5 };
std::vector<int> dos_pattern(const std::string& pat) {
    std::vector<int> v;
    if (pat == "*.*") { v.push_back(W_STAR); return v; }
    for (char c : pat) {
        if (c == '*') v.push_back(W_STAR);
        else if (c == '?') v.push_back(W_QM);
        else if (c == '<') v.push_back(W_DOS_STAR);
        else if (c == '>') v.push_back(W_DOS_QM);
        else if (c == '"') v.push_back(W_DOS_DOT);
        else v.push_back((uint8_t)c);
    }
    const size_t n = v.size();
    for (size_t i = 0; i < n; i++) {
        if (v[i] == W_QM) v[i] = W_DOS_QM;
        if ((v[i] == W_DOS_QM || v[i] == W_STAR) && i && v[i - 1] == '.') v[i - 1] = W_DOS_DOT;
        if (v[i] == '.' && i && v[i - 1] == W_STAR) v[i - 1] = W_DOS_STAR;
    }
    if (n && v[n - 1] == '.') v[n - 1] = W_DOS_DOT;
    return v;
}
// FsRtlIsNameInExpression, case-insensitive. dots: matching "." for the "." and ".." entries, which NTFS
// returns (both) when the pattern matches "." with a DOS_QM allowed to take the '.' ("?" and "<" list them,
// "a*" and '"."' don't -- test/plat_test.cpp checked it)
bool dos_match(const std::vector<int>& p, size_t pi, const std::string& s, size_t si, bool dots = false) {
    while (pi < p.size()) {
        const int c = p[pi];
        if (c == W_STAR) {
            for (size_t k = si; k <= s.size(); k++) if (dos_match(p, pi + 1, s, k, dots)) return true;
            return false;
        }
        if (c == W_DOS_STAR) {                         // any characters up to and including the name's last '.'
            const size_t last_dot = s.rfind('.');
            const size_t lim = last_dot == std::string::npos || last_dot < si ? s.size() : last_dot + 1;
            for (size_t k = si; k <= lim; k++) if (dos_match(p, pi + 1, s, k, dots)) return true;
            return false;
        }
        if (c == W_DOS_QM) {                           // one character; none at a '.' or the end
            if (si < s.size() && (s[si] != '.' || dots)) si++;
            pi++;
            continue;
        }
        if (c == W_DOS_DOT) {                          // a '.', or nothing at the end
            if (si < s.size() && s[si] == '.') { si++; pi++; continue; }
            if (si == s.size()) { pi++; continue; }
            return false;
        }
        if (si >= s.size()) return false;
        if (c == W_QM) { si++; pi++; continue; }
        if (upper((char)c) != upper(s[si])) return false;
        si++;
        pi++;
    }
    return si == s.size();
}

void fill_find(WIN32_FIND_DATAA* fd, const std::string& name, const os::Stat& st) {
    memset(fd, 0, sizeof *fd);
    fd->dwFileAttributes = attrs_of(st);
    auto ft = [](int64_t t) { FILETIME f; f.dwLowDateTime = (DWORD)t; f.dwHighDateTime = (DWORD)((uint64_t)t >> 32); return f; };
    fd->ftCreationTime = ft(st.create_time);
    fd->ftLastAccessTime = ft(st.access_time);
    fd->ftLastWriteTime = ft(st.write_time);
    fd->nFileSizeHigh = (DWORD)(st.size >> 32);
    fd->nFileSizeLow = (DWORD)st.size;
    strncpy(fd->cFileName, name.c_str(), sizeof fd->cFileName - 1);
}

// ---- dates -------------------------------------------------------------------------------------------
const int64_t k_ticks_per_sec = 10000000;
const int64_t k_ticks_per_day = 864000000000LL;
const int64_t k_unix_epoch = 116444736000000000LL;          // 1970-01-01 in FILETIME ticks

// days since 1970-01-01 (proleptic Gregorian), and back (H. Hinnant's algorithms)
int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
void civil_from_days(int64_t z, int64_t* y, unsigned* m, unsigned* d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (int64_t)yoe + era * 400 + (*m <= 2);
}
const int64_t k_days_1601 = -134774;                          // days_from_civil(1601, 1, 1)
bool leap(int64_t y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
unsigned month_days(int64_t y, unsigned m) {
    static const unsigned d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && leap(y) ? 29 : d[m - 1];
}
// FILETIME ticks -> fields (RtlTimeToTimeFields)
void ticks_to_fields(int64_t t, SYSTEMTIME* st) {
    const int64_t days = t / k_ticks_per_day;
    int64_t rem = t % k_ticks_per_day;
    int64_t y;
    unsigned m, d;
    civil_from_days(days + k_days_1601, &y, &m, &d);
    st->wYear = (WORD)y;
    st->wMonth = (WORD)m;
    st->wDay = (WORD)d;
    st->wDayOfWeek = (WORD)((days + 1) % 7);                  // 1601-01-01 was a Monday
    st->wHour = (WORD)(rem / (3600 * k_ticks_per_sec));
    rem %= 3600 * k_ticks_per_sec;
    st->wMinute = (WORD)(rem / (60 * k_ticks_per_sec));
    rem %= 60 * k_ticks_per_sec;
    st->wSecond = (WORD)(rem / k_ticks_per_sec);
    st->wMilliseconds = (WORD)(rem % k_ticks_per_sec / 10000);
}
int64_t fields_to_ticks(int64_t y, unsigned mo, unsigned d, unsigned h, unsigned mi, unsigned s) {
    return ((days_from_civil(y, mo, d) - k_days_1601) * 86400 + h * 3600 + mi * 60 + s) * k_ticks_per_sec;
}
inline int64_t ft_get(const FILETIME* f) { return (int64_t)(((uint64_t)f->dwHighDateTime << 32) | f->dwLowDateTime); }
inline void ft_set(FILETIME* f, int64_t t) { f->dwLowDateTime = (DWORD)t; f->dwHighDateTime = (DWORD)((uint64_t)t >> 32); }
// the local offset in effect now (FileTimeToLocalFileTime uses the current bias, whatever the file's date)
int64_t now_offset_ticks() {
    bool dst;
    const int64_t now = os::utc_now();
    return (int64_t)os::local_offset((now - k_unix_epoch) / k_ticks_per_sec, &dst) * k_ticks_per_sec;
}
int64_t floor_div(int64_t a, int64_t b) { return a / b - ((a % b) && ((a < 0) != (b < 0))); }

// ---- memory --------------------------------------------------------------------------------------------
std::map<uint32_t, uint32_t> g_regions;                       // VirtualAlloc's: base -> size
std::set<void*> g_globals;                                    // GlobalAlloc's
bool valid_protect(DWORD p) {
    return p == PLAT_PAGE_NOACCESS || p == PLAT_PAGE_READONLY || p == PLAT_PAGE_READWRITE || p == PLAT_PAGE_EXECUTE ||
           p == PLAT_PAGE_EXECUTE_READ || p == PLAT_PAGE_EXECUTE_READWRITE;
}
// the region holding [a, a+n), or end
std::map<uint32_t, uint32_t>::iterator region_of(uint32_t a, uint32_t n) {
    auto it = g_regions.upper_bound(a);
    if (it == g_regions.begin()) return g_regions.end();
    --it;
    if (a < it->first || (uint64_t)a + n > (uint64_t)it->first + it->second) return g_regions.end();
    return it;
}
bool overlaps(uint32_t a, uint32_t n) {
    for (auto& r : g_regions)
        if ((uint64_t)a < (uint64_t)r.first + r.second && (uint64_t)r.first < (uint64_t)a + n) return true;
    return false;
}

// the console Ctrl handlers (registered only: a GUI game has no console to send it Ctrl-C)
std::vector<void*> g_ctrl;
bool g_ctrl_ignore;
std::map<std::string, int> g_mutex_names;

}  // namespace

void path_force_scan(bool on) { g_force_scan = on; }
std::string path_resolve(const char* name) { Guard g(g_lock); return resolve(name).path; }

// ======================================================================================================
// the shims
// ======================================================================================================
DWORD PLAT_API GetLastError() { return t_last_error; }
void PLAT_API SetLastError(DWORD e) { t_last_error = e; }

// ---- files -------------------------------------------------------------------------------------------
HANDLE PLAT_API CreateFileA(LPCSTR name, DWORD access, DWORD share, void*, DWORD disp, DWORD flags_attrs, HANDLE) {
    Guard g(g_lock);
    const bool rd = (access & (PLAT_GENERIC_READ | PLAT_GENERIC_ALL | 1)) != 0;
    const bool wr = (access & (PLAT_GENERIC_WRITE | PLAT_GENERIC_ALL | 2 | 4)) != 0;
    const bool del = (access & 0x10000) != 0;                      // DELETE
    if (disp < PLAT_CREATE_NEW || disp > PLAT_TRUNCATE_EXISTING || (disp == PLAT_TRUNCATE_EXISTING && !wr)) {
        set_err(PLAT_ERROR_INVALID_PARAMETER);
        return invalid_handle();
    }
    Res r = resolve(name);
    if (r.empty) { set_err(PLAT_ERROR_PATH_NOT_FOUND); return invalid_handle(); }
    if (r.err) { set_err(r.err); return invalid_handle(); }
    if (r.device) { set_err(PLAT_ERROR_FILE_NOT_FOUND); return invalid_handle(); }
    if (!r.parent_ok) { set_err(PLAT_ERROR_PATH_NOT_FOUND); return invalid_handle(); }
    if (r.trailing_sep) {                                          // "file\": not a folder; "folder\": no such path
        if (!r.exists) {                                           // (opening: not found; making: not a folder)
            set_err(disp == PLAT_OPEN_EXISTING || disp == PLAT_TRUNCATE_EXISTING ? PLAT_ERROR_FILE_NOT_FOUND : PLAT_ERROR_DIRECTORY);
            return invalid_handle();
        }
        if (!r.st.is_dir) { set_err(PLAT_ERROR_DIRECTORY); return invalid_handle(); }
        if (r.trailing_backslash) { set_err(PLAT_ERROR_PATH_NOT_FOUND); return invalid_handle(); }
    }
    if (r.exists && r.st.is_dir) { set_err(PLAT_ERROR_ACCESS_DENIED); return invalid_handle(); }
    if (r.exists) {
        if (disp == PLAT_CREATE_NEW) { set_err(PLAT_ERROR_FILE_EXISTS); return invalid_handle(); }
        // (read-only is checked before sharing; overwriting counts as writing for the sharing check, whatever
        // access was asked for)
        if (r.st.readonly && (wr || disp == PLAT_CREATE_ALWAYS)) { set_err(PLAT_ERROR_ACCESS_DENIED); return invalid_handle(); }
        if (share_conflict(r.key, rd, wr || disp == PLAT_CREATE_ALWAYS, del, share)) {
            set_err(PLAT_ERROR_SHARING_VIOLATION);
            return invalid_handle();
        }
    } else if (disp == PLAT_OPEN_EXISTING || disp == PLAT_TRUNCATE_EXISTING) {
        set_err(PLAT_ERROR_FILE_NOT_FOUND);
        return invalid_handle();
    }
    const bool trunc = r.exists && (disp == PLAT_CREATE_ALWAYS || disp == PLAT_TRUNCATE_EXISTING);
    int flags = 0;
    if (rd || !wr) flags |= os::OPEN_RD;
    if (wr || trunc) flags |= os::OPEN_WR;
    if (!r.exists) flags |= os::OPEN_CREATE | os::OPEN_EXCL;
    if (trunc) flags |= os::OPEN_TRUNC;
    int e = 0;
    const int fd = os::open(r.path.c_str(), flags, (flags_attrs & PLAT_FILE_ATTRIBUTE_READONLY) != 0, &e);
    if (fd < 0) { set_err(err_from_errno(e)); return invalid_handle(); }
    if (r.exists && disp == PLAT_CREATE_ALWAYS && (flags_attrs & PLAT_FILE_ATTRIBUTE_READONLY))
        os::set_readonly(r.path.c_str(), true);
    Obj o;
    o.kind = K_FILE;
    o.fd = fd;
    o.rd = rd;
    o.wr = wr;
    o.del = del;
    o.share = share;
    o.key = r.key;
    HANDLE h = new_obj(std::move(o));
    set_err(r.exists && (disp == PLAT_CREATE_ALWAYS || disp == PLAT_OPEN_ALWAYS) ? (DWORD)PLAT_ERROR_ALREADY_EXISTS : 0u);
    return h;
}

BOOL PLAT_API ReadFile(HANDLE h, void* buf, DWORD n, DWORD* got, void*) {
    Guard g(g_lock);
    if (got) *got = 0;
    Obj* o = get_obj(h, K_FILE);
    if (!o) { set_err(PLAT_ERROR_INVALID_HANDLE); return 0; }
    if (!o->rd) { set_err(PLAT_ERROR_ACCESS_DENIED); return 0; }
    uint32_t total = 0;
    while (total < n) {
        const int k = os::read(o->fd, (uint8_t*)buf + total, n - total);
        if (k < 0) {
            if (o->is_std && errno == EPIPE) break;
            set_err(err_from_errno(errno));
            return 0;
        }
        if (k == 0) break;
        total += (uint32_t)k;
        if (o->is_std) break;                                      // a console / pipe: what's there
    }
    if (got) *got = total;
    return 1;
}

BOOL PLAT_API WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* put, void*) {
    Guard g(g_lock);
    if (put) *put = 0;
    Obj* o = get_obj(h, K_FILE);
    if (!o) { set_err(PLAT_ERROR_INVALID_HANDLE); return 0; }
    if (!o->wr) { set_err(PLAT_ERROR_ACCESS_DENIED); return 0; }
    uint32_t total = 0;
    while (total < n) {
        const int k = os::write(o->fd, (const uint8_t*)buf + total, n - total);
        if (k <= 0) {
            set_err(k < 0 ? (errno == EPIPE ? 232 /*ERROR_NO_DATA*/ : err_from_errno(errno)) : PLAT_ERROR_DISK_FULL);
            if (put) *put = total;
            return 0;
        }
        total += (uint32_t)k;
    }
    if (put) *put = total;
    return 1;
}

DWORD PLAT_API SetFilePointer(HANDLE h, LONG distance, LONG* high, DWORD method) {
    Guard g(g_lock);
    Obj* o = get_obj(h, K_FILE);
    if (!o) { set_err(PLAT_ERROR_INVALID_HANDLE); return PLAT_INVALID_HANDLE; }
    if (method > 2) { set_err(PLAT_ERROR_INVALID_PARAMETER); return PLAT_INVALID_HANDLE; }
    const int64_t dist = high ? (int64_t)(((uint64_t)(uint32_t)*high << 32) | (uint32_t)distance) : (int64_t)distance;
    // (a failed move leaves the position where it was: finding the end goes back)
    const int64_t cur = os::seek(o->fd, 0, 1);
    if (cur < 0) { set_err(PLAT_ERROR_INVALID_FUNCTION); return PLAT_INVALID_HANDLE; }
    int64_t from = method == 1 ? cur : 0;
    if (method == 2) { from = os::seek(o->fd, 0, 2); os::seek(o->fd, cur, 0); }
    const int64_t to = from + dist;
    if (to < 0) { set_err(PLAT_ERROR_NEGATIVE_SEEK); return PLAT_INVALID_HANDLE; }
    if (!high && to > 0xfffffffeLL) { set_err(PLAT_ERROR_INVALID_PARAMETER); return PLAT_INVALID_HANDLE; }
    if (os::seek(o->fd, to, 0) < 0) { set_err(err_from_errno(errno)); return PLAT_INVALID_HANDLE; }
    if (high) *high = (LONG)(to >> 32);
    return (DWORD)to;
}

BOOL PLAT_API CloseHandle(HANDLE h) {
    Guard g(g_lock);
    Obj* o = get_obj(h, K_FREE);
    if (!o || o->kind == K_FIND) { set_err(PLAT_ERROR_INVALID_HANDLE); return 0; }
    if (o->kind == K_FILE && !o->is_std) os::close(o->fd);
    if (o->kind == K_MUTEX && !o->key.empty()) {
        auto it = g_mutex_names.find(o->key);
        if (it != g_mutex_names.end() && --it->second <= 0) g_mutex_names.erase(it);
    }
    *o = Obj();
    return 1;
}

DWORD PLAT_API GetFileType(HANDLE h) {
    Guard g(g_lock);
    Obj* o = get_obj(h, K_FILE);
    if (!o) { set_err(PLAT_ERROR_INVALID_HANDLE); return PLAT_FILE_TYPE_UNKNOWN; }
    if (!o->is_std) return PLAT_FILE_TYPE_DISK;
    switch (os::fd_kind(o->fd)) {
    case os::FD_DISK: return PLAT_FILE_TYPE_DISK;
    case os::FD_CHAR: return PLAT_FILE_TYPE_CHAR;
    case os::FD_PIPE: return PLAT_FILE_TYPE_PIPE;
    default: set_err(PLAT_ERROR_INVALID_HANDLE); return PLAT_FILE_TYPE_UNKNOWN;
    }
}

BOOL PLAT_API DeleteFileA(LPCSTR name) {
    Guard g(g_lock);
    Res r = resolve(name);
    if (r.empty) { set_err(PLAT_ERROR_PATH_NOT_FOUND); return 0; }
    if (r.err) { set_err(r.err); return 0; }
    if (r.device) { set_err(PLAT_ERROR_FILE_NOT_FOUND); return 0; }
    if (!r.parent_ok) { set_err(PLAT_ERROR_PATH_NOT_FOUND); return 0; }
    if (!r.exists) { set_err(PLAT_ERROR_FILE_NOT_FOUND); return 0; }
    if (r.trailing_sep && !r.st.is_dir) { set_err(PLAT_ERROR_DIRECTORY); return 0; }
    if (r.st.is_dir) { set_err(PLAT_ERROR_ACCESS_DENIED); return 0; }
    if (share_conflict(r.key, false, false, true, PLAT_FILE_SHARE_READ | PLAT_FILE_SHARE_WRITE | PLAT_FILE_SHARE_DELETE)) {
        set_err(PLAT_ERROR_SHARING_VIOLATION);
        return 0;
    }
    if (r.st.readonly) { set_err(PLAT_ERROR_ACCESS_DENIED); return 0; }
    const int e = os::unlink(r.path.c_str());
    if (e) { set_err(err_from_errno(e)); return 0; }
    return 1;
}

DWORD PLAT_API GetFileAttributesA(LPCSTR name) {
    Guard g(g_lock);
    Res r = resolve(name);
    if (r.empty) { set_err(PLAT_ERROR_PATH_NOT_FOUND); return PLAT_INVALID_HANDLE; }
    if (r.err) { set_err(r.err); return PLAT_INVALID_HANDLE; }
    if (r.device) { set_err(PLAT_ERROR_FILE_NOT_FOUND); return PLAT_INVALID_HANDLE; }
    if (!r.parent_ok) { set_err(PLAT_ERROR_PATH_NOT_FOUND); return PLAT_INVALID_HANDLE; }
    if (!r.exists) { set_err(PLAT_ERROR_FILE_NOT_FOUND); return PLAT_INVALID_HANDLE; }
    if (r.trailing_sep && !r.st.is_dir) { set_err(PLAT_ERROR_DIRECTORY); return PLAT_INVALID_HANDLE; }
    return attrs_of(r.st);
}

BOOL PLAT_API SetCurrentDirectoryA(LPCSTR name) {
    Guard g(g_lock);
    Res r = resolve(name);
    if (r.empty) { set_err(PLAT_ERROR_INVALID_NAME); return 0; }
    if (r.err) { set_err(r.err); return 0; }
    if (r.device) { set_err(PLAT_ERROR_FILE_NOT_FOUND); return 0; }
    if (!r.parent_ok) { set_err(PLAT_ERROR_PATH_NOT_FOUND); return 0; }
    if (!r.exists) { set_err(PLAT_ERROR_FILE_NOT_FOUND); return 0; }
    if (!r.st.is_dir) { set_err(PLAT_ERROR_DIRECTORY); return 0; }
    const int e = os::chdir(r.path.c_str());
    if (e) { set_err(err_from_errno(e)); return 0; }
    return 1;
}

// ---- directories ---------------------------------------------------------------------------------------
HANDLE PLAT_API FindFirstFileA(LPCSTR pattern, WIN32_FIND_DATAA* fd) {
    Guard g(g_lock);
    Parsed p = parse(pattern, true);
    if (p.empty) { set_err(PLAT_ERROR_PATH_NOT_FOUND); return invalid_handle(); }
    if (p.err) { set_err(p.err); return invalid_handle(); }
    // ("dir\" relative to the cwd: kernel32 hands NT an empty name relative to the cwd's handle)
    if (p.trailing_sep && p.relative) { set_err(PLAT_ERROR_INVALID_PARAMETER); return invalid_handle(); }
    Res r = walk(p, p.comps.size());
    if (!r.parent_ok) {
        set_err(r.dir_is_file && !(p.nothing && p.rel_type) ? PLAT_ERROR_DIRECTORY : PLAT_ERROR_PATH_NOT_FOUND);
        return invalid_handle();
    }
    const std::string& leaf = p.pattern;
    if (leaf.empty() || p.nothing) { set_err(PLAT_ERROR_FILE_NOT_FOUND); return invalid_handle(); }
    std::vector<std::string> names;
    if (!os::list_dir(r.dir.c_str(), &names)) { set_err(PLAT_ERROR_PATH_NOT_FOUND); return invalid_handle(); }
    std::sort(names.begin(), names.end(), ntfs_less);
    const std::vector<int> pat = dos_pattern(leaf);
    if (!p.comps.empty() && dos_match(pat, 0, ".", 0, true)) names.insert(names.begin(), {".", ".."});
    Obj o;
    o.kind = K_FIND;
    for (const std::string& n : names) {
        if (n.size() >= 260 || (n != "." && n != ".." && !dos_match(pat, 0, n, 0))) continue;
        os::Stat st{};
        std::string full = n == "." ? r.dir : n == ".." ? r.dir + "/.." : join(r.dir, n);
        if (!os::stat(full.c_str(), &st)) continue;
        WIN32_FIND_DATAA d;
        fill_find(&d, n, st);
        o.found.push_back(d);
    }
    if (o.found.empty()) { set_err(PLAT_ERROR_FILE_NOT_FOUND); return invalid_handle(); }
    *fd = o.found[0];
    o.next = 1;
    return new_obj(std::move(o));
}

BOOL PLAT_API FindNextFileA(HANDLE h, WIN32_FIND_DATAA* fd) {
    Guard g(g_lock);
    Obj* o = get_obj(h, K_FIND);
    if (!o) { set_err(PLAT_ERROR_INVALID_HANDLE); return 0; }
    if (o->next >= o->found.size()) { set_err(PLAT_ERROR_NO_MORE_FILES); return 0; }
    *fd = o->found[o->next++];
    return 1;
}

BOOL PLAT_API FindClose(HANDLE h) {
    Guard g(g_lock);
    Obj* o = get_obj(h, K_FIND);
    if (!o) { set_err(PLAT_ERROR_INVALID_HANDLE); return 0; }
    *o = Obj();
    return 1;
}

// ---- the console and the process ---------------------------------------------------------------------
HANDLE PLAT_API GetStdHandle(DWORD which) {
    Guard g(g_lock);
    std_init();
    const DWORD i = PLAT_STD_INPUT_HANDLE - which;                 // -10 -> 0, -11 -> 1, -12 -> 2
    if (i > 2) { set_err(PLAT_ERROR_INVALID_HANDLE); return invalid_handle(); }
    return g_std[i];
}

BOOL PLAT_API SetStdHandle(DWORD which, HANDLE h) {
    Guard g(g_lock);
    std_init();
    const DWORD i = PLAT_STD_INPUT_HANDLE - which;
    if (i > 2) { set_err(PLAT_ERROR_INVALID_HANDLE); return 0; }
    g_std[i] = h;
    return 1;
}

BOOL PLAT_API SetConsoleCtrlHandler(void* routine, BOOL add) {
    Guard g(g_lock);
    if (!routine) { g_ctrl_ignore = add != 0; return 1; }
    if (add) { g_ctrl.push_back(routine); return 1; }
    for (size_t i = g_ctrl.size(); i-- > 0;)
        if (g_ctrl[i] == routine) { g_ctrl.erase(g_ctrl.begin() + i); return 1; }
    set_err(PLAT_ERROR_INVALID_PARAMETER);
    return 0;
}

DWORD PLAT_API GetCurrentProcessId() { return os::process_id(); }
void PLAT_API Sleep(DWORD ms) { os::sleep_ms(ms); }
void PLAT_API ExitProcess(UINT code) { os::exit_process(code); }

HANDLE PLAT_API CreateMutexA(void*, BOOL, LPCSTR name) {
    Guard g(g_lock);
    std::string n = name ? name : "";
    if (n.compare(0, 6, "Local\\") == 0) n = n.substr(6);
    if (n.find('\\') != std::string::npos && n.compare(0, 7, "Global\\") != 0) {
        set_err(PLAT_ERROR_PATH_NOT_FOUND);
        return 0;
    }
    Obj o;
    o.kind = K_MUTEX;
    o.key = n;
    DWORD e = 0;
    if (!n.empty() && g_mutex_names[n]++ > 0) e = PLAT_ERROR_ALREADY_EXISTS;
    HANDLE h = new_obj(std::move(o));
    set_err(e);
    return h;
}

// ---- time ----------------------------------------------------------------------------------------------
void PLAT_API GetLocalTime(SYSTEMTIME* st) {
    const int64_t now = os::utc_now();
    bool dst;
    const int64_t off = os::local_offset(floor_div(now - k_unix_epoch, k_ticks_per_sec), &dst);
    ticks_to_fields(now + off * k_ticks_per_sec, st);
}

BOOL PLAT_API FileTimeToLocalFileTime(const FILETIME* utc, FILETIME* local) {
    ft_set(local, ft_get(utc) + now_offset_ticks());
    return 1;
}
BOOL PLAT_API LocalFileTimeToFileTime(const FILETIME* local, FILETIME* utc) {
    ft_set(utc, ft_get(local) - now_offset_ticks());
    return 1;
}

BOOL PLAT_API FileTimeToDosDateTime(const FILETIME* ft, WORD* date, WORD* time) {
    int64_t t = ft_get(ft);
    SYSTEMTIME st;
    if (t < 0) { set_err(PLAT_ERROR_INVALID_PARAMETER); return 0; }
    t += 2 * k_ticks_per_sec - 1;                                  // (rounded up to the DOS 2 seconds)
    t -= t % (2 * k_ticks_per_sec);
    ticks_to_fields(t, &st);
    if (st.wYear < 1980 || st.wYear > 2107) { set_err(PLAT_ERROR_INVALID_PARAMETER); return 0; }
    *date = (WORD)(((st.wYear - 1980) << 9) | (st.wMonth << 5) | st.wDay);
    *time = (WORD)((st.wHour << 11) | (st.wMinute << 5) | (st.wSecond / 2));
    return 1;
}

BOOL PLAT_API DosDateTimeToFileTime(WORD date, WORD time, FILETIME* ft) {
    const unsigned sec = (time & 0x1f) * 2, min = (time >> 5) & 0x3f, hour = time >> 11;
    const unsigned day = date & 0x1f, mon = (date >> 5) & 0xf;
    const int64_t year = (date >> 9) + 1980;
    if (mon < 1 || mon > 12 || day < 1 || day > month_days(year, mon) || hour > 23 || min > 59 || sec > 59) {
        set_err(PLAT_ERROR_INVALID_PARAMETER);
        return 0;
    }
    ft_set(ft, fields_to_ticks(year, mon, day, hour, min, sec));
    return 1;
}

// The zone: the offsets over this year, the two transitions found to the second, and each written as
// Windows' recurring rule (month, weekday, week of the month -- 5 the last -- and the local time it
// happens at, on the clock before it).
DWORD PLAT_API GetTimeZoneInformation(TIME_ZONE_INFORMATION* tzi) {
    memset(tzi, 0, sizeof *tzi);
    const int64_t now = floor_div(os::utc_now() - k_unix_epoch, k_ticks_per_sec);
    bool dst_now;
    const int32_t off_now = os::local_offset(now, &dst_now);
    int64_t y;
    unsigned m, d;
    civil_from_days(floor_div(now + off_now, 86400), &y, &m, &d);
    const int64_t start = days_from_civil(y, 1, 1) * 86400 - 86400, end = days_from_civil(y + 1, 1, 1) * 86400 + 86400;
    struct Tr { int64_t t; int32_t from, to; bool to_dst; };
    std::vector<Tr> trs;
    bool dst_a;
    int32_t off_a = os::local_offset(start, &dst_a);
    int32_t std_off = dst_a ? INT32_MIN : off_a, dst_off = dst_a ? off_a : INT32_MIN;
    for (int64_t t = start + 21600; t <= end; t += 21600) {         // every 6 hours
        bool dst_b;
        const int32_t off_b = os::local_offset(t, &dst_b);
        if (off_b != off_a || dst_b != dst_a) {
            int64_t lo = t - 21600, hi = t;                          // last second before, first after
            while (hi - lo > 1) {
                const int64_t mid = lo + (hi - lo) / 2;
                bool dm;
                const int32_t om = os::local_offset(mid, &dm);
                if (om == off_a && dm == dst_a) lo = mid; else hi = mid;
            }
            trs.push_back({hi, off_a, off_b, dst_b});
        }
        if (dst_b) dst_off = off_b; else std_off = off_b;
        off_a = off_b;
        dst_a = dst_b;
    }
    if (std_off == INT32_MIN) std_off = off_now;
    tzi->Bias = -std_off / 60;
    std::string sn, dn;
    os::tz_names(&sn, &dn);
    for (size_t i = 0; i < 31 && i < sn.size(); i++) tzi->StandardName[i] = (uint8_t)sn[i];
    for (size_t i = 0; i < 31 && i < dn.size(); i++) tzi->DaylightName[i] = (uint8_t)dn[i];
    const Tr* to_dst = 0;
    const Tr* to_std = 0;
    for (const Tr& t : trs) { if (t.to_dst && !to_dst) to_dst = &t; if (!t.to_dst && !to_std) to_std = &t; }
    if (!to_dst || !to_std || dst_off == INT32_MIN) return PLAT_TIME_ZONE_ID_UNKNOWN;
    tzi->DaylightBias = -(dst_off - std_off) / 60;
    auto rule = [](const Tr& t, SYSTEMTIME* s) {
        ticks_to_fields((t.t + t.from) * k_ticks_per_sec + k_unix_epoch, s);
        const WORD mday = s->wDay;
        s->wDay = (unsigned)mday + 7 > month_days(s->wYear, s->wMonth) ? 5 : (WORD)((mday - 1) / 7 + 1);
        s->wYear = 0;
        s->wMilliseconds = 0;
    };
    rule(*to_std, &tzi->StandardDate);
    rule(*to_dst, &tzi->DaylightDate);
    return dst_now ? PLAT_TIME_ZONE_ID_DAYLIGHT : PLAT_TIME_ZONE_ID_STANDARD;
}

// ---- memory --------------------------------------------------------------------------------------------
void* PLAT_API VirtualAlloc(void* at, SIZE_T size, DWORD type, DWORD protect) {
    Guard g(g_lock);
    type &= ~PLAT_MEM_TOP_DOWN;
    const uint32_t a = (uint32_t)(uintptr_t)at;
    if (!size || !valid_protect(protect) || !type || (type & ~(PLAT_MEM_COMMIT | PLAT_MEM_RESERVE))) {
        set_err(PLAT_ERROR_INVALID_PARAMETER);
        return 0;
    }
    if ((type & PLAT_MEM_RESERVE) || !a) {
        const uint32_t base = a & ~0xffffu;
        const uint64_t end = ((uint64_t)a + size + 0xfff) & ~0xfffull;
        if (end > 0xffffffffull) { set_err(PLAT_ERROR_INVALID_PARAMETER); return 0; }
        const uint32_t n = (uint32_t)(end - base);
        if (a && overlaps(base, n)) { set_err(PLAT_ERROR_INVALID_ADDRESS); return 0; }
        void* p = os::mem_reserve((void*)(uintptr_t)base, n, protect);
        if (!p) { set_err(a ? PLAT_ERROR_INVALID_ADDRESS : PLAT_ERROR_NOT_ENOUGH_MEMORY); return 0; }
        if ((type & PLAT_MEM_COMMIT) && !os::mem_commit(p, n, protect)) {
            os::mem_release(p, n);
            set_err(PLAT_ERROR_NOT_ENOUGH_MEMORY);
            return 0;
        }
        g_regions[(uint32_t)(uintptr_t)p] = n;
        return p;
    }
    const uint32_t s = a & ~0xfffu;
    const uint64_t e = ((uint64_t)a + size + 0xfff) & ~0xfffull;
    if (e > 0xffffffffull || region_of(s, (uint32_t)(e - s)) == g_regions.end()) {
        set_err(PLAT_ERROR_INVALID_ADDRESS);
        return 0;
    }
    if (!os::mem_commit((void*)(uintptr_t)s, (uint32_t)(e - s), protect)) {
        set_err(PLAT_ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    return (void*)(uintptr_t)s;
}

BOOL PLAT_API VirtualFree(void* at, SIZE_T size, DWORD type) {
    Guard g(g_lock);
    const uint32_t a = (uint32_t)(uintptr_t)at;
    if (type == PLAT_MEM_RELEASE) {
        if (size) { set_err(PLAT_ERROR_INVALID_PARAMETER); return 0; }
        auto it = g_regions.find(a);
        if (it == g_regions.end()) { set_err(PLAT_ERROR_INVALID_ADDRESS); return 0; }
        os::mem_release(at, it->second);
        g_regions.erase(it);
        return 1;
    }
    if (type == PLAT_MEM_DECOMMIT) {
        auto it = region_of(a, 1);
        if (it == g_regions.end()) { set_err(PLAT_ERROR_INVALID_ADDRESS); return 0; }
        uint32_t s, n;
        if (!size) {
            if (a != it->first) { set_err(PLAT_ERROR_INVALID_ADDRESS); return 0; }
            s = it->first;
            n = it->second;
        } else {
            s = a & ~0xfffu;
            const uint64_t e = ((uint64_t)a + size + 0xfff) & ~0xfffull;
            if (e > (uint64_t)it->first + it->second) { set_err(PLAT_ERROR_INVALID_PARAMETER); return 0; }
            n = (uint32_t)(e - s);
        }
        os::mem_decommit((void*)(uintptr_t)s, n);
        return 1;
    }
    set_err(PLAT_ERROR_INVALID_PARAMETER);
    return 0;
}

HGLOBAL PLAT_API GlobalAlloc(UINT, SIZE_T size) {
    Guard g(g_lock);
    void* p = calloc(1, size ? size : 1);                          // (always zeroed: GMEM_ZEROINIT or not)
    if (!p) { set_err(PLAT_ERROR_NOT_ENOUGH_MEMORY); return 0; }
    g_globals.insert(p);
    return p;
}

HGLOBAL PLAT_API GlobalFree(HGLOBAL mem) {
    Guard g(g_lock);
    if (!mem) return 0;
    auto it = g_globals.find(mem);
    if (it == g_globals.end()) { set_err(PLAT_ERROR_INVALID_HANDLE); return mem; }
    g_globals.erase(it);
    free(mem);
    return 0;
}

// ---- the program (2.8c) ---------------------------------------------------------------------------------
// GetModuleFileNameA: the game's own module (0, or its base 0x400000) is BM95.EXE's full path, as the host set it
// (the hook DLL: the real one; the standalone exe: the BM95.EXE it mapped). Windows' rules: the path and its 0 when
// they fit (the length back, the last error 0); else size - 1 characters and a 0, size back, ERROR_INSUFFICIENT_BUFFER. Any other
// module: 0, ERROR_MOD_NOT_FOUND.
// GetVersionExA: Windows 8 (NT 6.2, build 9200), which is what Windows 8.1 and later report to a program whose
// manifest doesn't name them -- BM95.EXE, and bmport.exe. A size other than OSVERSIONINFOA's (0x94) or
// OSVERSIONINFOEXA's (0x9c): 0, ERROR_INSUFFICIENT_BUFFER.
static std::string g_program_path;
void set_program_path(const char* path) { Guard g(g_lock); g_program_path = path ? path : ""; }
DWORD version_word() { return (9200u << 16) | (2u << 8) | 6u; }

DWORD PLAT_API GetModuleFileNameA(HANDLE module, char* out, DWORD size) {
    Guard g(g_lock);
    if (module && (uintptr_t)module != 0x400000) { set_err(126); return 0; }   // ERROR_MOD_NOT_FOUND
    const DWORD n = (DWORD)g_program_path.size();
    if (n < size) {
        memcpy(out, g_program_path.c_str(), n + 1);
        set_err(PLAT_ERROR_SUCCESS);                                        // (Windows clears it)
        return n;
    }
    if (size) {
        memcpy(out, g_program_path.c_str(), size - 1);
        out[size - 1] = 0;
    }
    set_err(122);                                                           // ERROR_INSUFFICIENT_BUFFER
    return size;
}

BOOL PLAT_API GetVersionExA(OSVERSIONINFOA* vi) {
    const DWORD n = vi->dwOSVersionInfoSize;
    if (n != 0x94 && n != 0x9c) { set_err(122); return 0; }
    memset((uint8_t*)vi + 4, 0, n - 4);
    vi->dwMajorVersion = 6;
    vi->dwMinorVersion = 2;
    vi->dwBuildNumber = 9200;
    vi->dwPlatformId = 2;                                                   // VER_PLATFORM_WIN32_NT
    if (n == 0x9c) {
        ((uint16_t*)((uint8_t*)vi + 0x98))[0] = 0x100;                    // wSuiteMask: VER_SUITE_SINGLEUSERTS
        ((uint8_t*)vi)[0x9a] = 1;                                           // wProductType: VER_NT_WORKSTATION
    }
    return 1;
}

// ======================================================================================================
// the OS primitives
// ======================================================================================================
namespace os {

#if defined(_WIN32)
// ---------------------------------------------- Windows (MSVC CRT; Win32 only for memory, sleep, exit)
namespace {
struct FILETIME_ { uint32_t lo, hi; };
int64_t ft_from_unix(int64_t t) { return t * k_ticks_per_sec + k_unix_epoch; }
void __cdecl no_invalid_parameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {}
}
// A POSIX open: the OS file shared every way, delete included, so the shims' own sharing rules are the only
// ones (as on Linux, where an open file can always be unlinked). The CRT's _sopen can't share delete, so
// this one opens the handle itself and gives it a CRT descriptor.
int open(const char* path, int flags, bool readonly_new, int* err) {
    const DWORD access = ((flags & OPEN_RD) ? GENERIC_READ : 0) | ((flags & OPEN_WR) ? GENERIC_WRITE : 0);
    const DWORD disp = (flags & OPEN_CREATE) ? ((flags & OPEN_EXCL) ? CREATE_NEW : OPEN_ALWAYS)
                     : (flags & OPEN_TRUNC) ? TRUNCATE_EXISTING : OPEN_EXISTING;
    HANDLE h = ::CreateFileA(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0, disp,
                             readonly_new ? FILE_ATTRIBUTE_READONLY : FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) {
        switch (::GetLastError()) {
        case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: *err = ENOENT; break;
        case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: *err = EEXIST; break;
        case ERROR_SHARING_VIOLATION: *err = EBUSY; break;
        case ERROR_TOO_MANY_OPEN_FILES: *err = EMFILE; break;
        case ERROR_DISK_FULL: *err = ENOSPC; break;
        default: *err = EACCES; break;
        }
        return -1;
    }
    const int fd = _open_osfhandle((intptr_t)h, _O_BINARY | ((flags & OPEN_WR) ? 0 : _O_RDONLY));
    if (fd < 0) { *err = errno; ::CloseHandle(h); }
    return fd;
}
int read(int fd, void* buf, uint32_t n) { return _read(fd, buf, n > 0x7fffffffu ? 0x7fffffffu : n); }
int write(int fd, const void* buf, uint32_t n) { return _write(fd, buf, n > 0x7fffffffu ? 0x7fffffffu : n); }
int64_t seek(int fd, int64_t off, int whence) { return _lseeki64(fd, off, whence); }
int close(int fd) { return _close(fd); }
FdKind fd_kind(int fd) {
    _invalid_parameter_handler old = _set_thread_local_invalid_parameter_handler(no_invalid_parameter);
    FdKind k = FD_NONE;
    const intptr_t h = _get_osfhandle(fd);
    if (h != -1 && h != -2 && h != 0) {
        struct _stat64 s;
        if (_isatty(fd)) k = FD_CHAR;
        else if (_fstat64(fd, &s) == 0) k = (s.st_mode & _S_IFIFO) ? FD_PIPE : (s.st_mode & _S_IFCHR) ? FD_CHAR : FD_DISK;
    }
    _set_thread_local_invalid_parameter_handler(old);
    return k;
}
bool stat(const char* path, Stat* st) {
    struct _stat64 s;
    if (_stat64(path, &s) != 0) return false;
    st->is_dir = (s.st_mode & _S_IFDIR) != 0;
    st->readonly = !(s.st_mode & _S_IWRITE);
    st->size = st->is_dir ? 0 : (uint64_t)s.st_size;
    st->create_time = ft_from_unix(s.st_ctime);
    st->access_time = ft_from_unix(s.st_atime);
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(std::filesystem::path(path), ec);
    st->write_time = ec ? ft_from_unix(s.st_mtime) : (int64_t)t.time_since_epoch().count();   // (MSVC: FILETIME ticks)
    return true;
}
bool list_dir(const char* path, std::vector<std::string>* names) {
    std::string pat = path;
    if (!pat.empty() && pat.back() != '/' && pat.back() != '\\') pat += '/';
    pat += '*';
    struct __finddata64_t d;
    const intptr_t h = _findfirst64(pat.c_str(), &d);
    if (h == -1) return errno == ENOENT;                       // (an empty root)
    do {
        if (strcmp(d.name, ".") && strcmp(d.name, "..")) names->push_back(d.name);
    } while (_findnext64(h, &d) == 0);
    _findclose(h);
    return true;
}
int unlink(const char* path) { return _unlink(path) ? errno : 0; }
int set_readonly(const char* path, bool ro) { return _chmod(path, ro ? _S_IREAD : _S_IREAD | _S_IWRITE) ? errno : 0; }
int chdir(const char* path) { return _chdir(path) ? errno : 0; }
std::string getcwd() {
    char buf[4096];
    return _getcwd(buf, sizeof buf) ? std::string(buf) : std::string("C:\\");
}
std::string drive_root(char letter) { return std::string(1, upper(letter)) + ":/"; }
void* mem_reserve(void* at, uint32_t size, uint32_t protect) { return ::VirtualAlloc(at, size, MEM_RESERVE, protect); }
bool mem_commit(void* at, uint32_t size, uint32_t protect) { return ::VirtualAlloc(at, size, MEM_COMMIT, protect) != 0; }
bool mem_decommit(void* at, uint32_t size) { return ::VirtualFree(at, size, MEM_DECOMMIT) != 0; }
bool mem_release(void* at, uint32_t) { return ::VirtualFree(at, 0, MEM_RELEASE) != 0; }
int64_t utc_now() {                    // (the system clock at its tick, as GetLocalTime reads it)
    FILETIME_ ft;
    ::GetSystemTimeAsFileTime((::FILETIME*)&ft);
    return (int64_t)(((uint64_t)ft.hi << 32) | ft.lo);
}
int32_t local_offset(int64_t t, bool* dst) {
    __time64_t tt = t;
    struct tm lt;
    if (_localtime64_s(&lt, &tt)) { *dst = false; return 0; }
    *dst = lt.tm_isdst > 0;
    return (int32_t)(_mkgmtime64(&lt) - tt);
}
void tz_names(std::string* standard, std::string* daylight) {
    _tzset();
    char buf[64];
    size_t n;
    *standard = _get_tzname(&n, buf, sizeof buf, 0) == 0 ? buf : "";
    *daylight = _get_tzname(&n, buf, sizeof buf, 1) == 0 ? buf : "";
}
void sleep_ms(uint32_t ms) { ::Sleep(ms); }
uint32_t process_id() { return (uint32_t)_getpid(); }
void exit_process(uint32_t code) { ::ExitProcess(code); }

#else
// ---------------------------------------------- POSIX (Linux)
namespace {
int64_t ft_from_ts(const struct timespec& ts) { return (int64_t)ts.tv_sec * k_ticks_per_sec + ts.tv_nsec / 100 + k_unix_epoch; }
int prot_of(uint32_t p) {
    switch (p) {
    case PLAT_PAGE_READONLY: return PROT_READ;
    case PLAT_PAGE_READWRITE: return PROT_READ | PROT_WRITE;
    case PLAT_PAGE_EXECUTE: case PLAT_PAGE_EXECUTE_READ: return PROT_READ | PROT_EXEC;
    case PLAT_PAGE_EXECUTE_READWRITE: return PROT_READ | PROT_WRITE | PROT_EXEC;
    default: return PROT_NONE;
    }
}
}
int open(const char* path, int flags, bool readonly_new, int* err) {
    int f = O_CLOEXEC;
    if ((flags & OPEN_RD) && (flags & OPEN_WR)) f |= O_RDWR;
    else if (flags & OPEN_WR) f |= O_WRONLY;
    else f |= O_RDONLY;
    if (flags & OPEN_CREATE) f |= O_CREAT;
    if (flags & OPEN_EXCL) f |= O_EXCL;
    if (flags & OPEN_TRUNC) f |= O_TRUNC;
    const int fd = ::open(path, f, readonly_new ? 0444 : 0666);
    if (fd < 0) *err = errno;
    return fd;
}
int read(int fd, void* buf, uint32_t n) { return (int)::read(fd, buf, n > 0x7fffffffu ? 0x7fffffffu : n); }
int write(int fd, const void* buf, uint32_t n) { return (int)::write(fd, buf, n > 0x7fffffffu ? 0x7fffffffu : n); }
int64_t seek(int fd, int64_t off, int whence) { return (int64_t)::lseek(fd, (off_t)off, whence); }
int close(int fd) { return ::close(fd); }
FdKind fd_kind(int fd) {
    if (fcntl(fd, F_GETFD) == -1) return FD_NONE;
    if (isatty(fd)) return FD_CHAR;
    struct ::stat s;
    if (fstat(fd, &s)) return FD_NONE;
    if (S_ISFIFO(s.st_mode) || S_ISSOCK(s.st_mode)) return FD_PIPE;
    if (S_ISCHR(s.st_mode)) return FD_CHAR;
    return FD_DISK;
}
bool stat(const char* path, Stat* st) {
    struct ::stat s;
    if (::stat(path, &s) != 0) return false;
    st->is_dir = S_ISDIR(s.st_mode);
    st->readonly = !(s.st_mode & S_IWUSR);
    st->size = st->is_dir ? 0 : (uint64_t)s.st_size;
    st->write_time = ft_from_ts(s.st_mtim);
    st->access_time = ft_from_ts(s.st_atim);
    st->create_time = ft_from_ts(s.st_ctim);                  // (the change time: Linux keeps no creation time here)
    return true;
}
bool list_dir(const char* path, std::vector<std::string>* names) {
    DIR* d = opendir(path);
    if (!d) return false;
    while (struct dirent* e = readdir(d))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names->push_back(e->d_name);
    closedir(d);
    return true;
}
int unlink(const char* path) { return ::unlink(path) ? errno : 0; }
int set_readonly(const char* path, bool ro) {
    struct ::stat s;
    if (::stat(path, &s)) return errno;
    return chmod(path, ro ? s.st_mode & ~0222 : s.st_mode | 0200) ? errno : 0;
}
int chdir(const char* path) { return ::chdir(path) ? errno : 0; }
std::string getcwd() {
    char buf[4096];
    return ::getcwd(buf, sizeof buf) ? std::string(buf) : std::string("/");
}
std::string drive_root(char) { return "/"; }
// a reservation: PROT_NONE pages at a 64 KB boundary (Windows' granularity); a commit makes them accessible
// (fresh pages read zero); a decommit maps fresh PROT_NONE pages over them, so a later commit reads zero again.
// Anywhere (at 0): as Windows does it for a 32-bit program that isn't large-address-aware (BM95.EXE isn't) -- the
// lowest free 64 KB-aligned range below 2 GB, so a range released is handed out again -- from 0x10000000 up (above
// the executable and its brk heap); only when that half is full, wherever the kernel says.
void* mem_reserve(void* at, uint32_t size, uint32_t) {
    if (at) {
        void* p = mmap(at, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
        if (p == MAP_FAILED) return 0;
        if (p != at) { munmap(p, size); return 0; }
        return p;
    }
    static const uintptr_t k_low = 0x10000000, k_high = 0x80000000;
    for (uintptr_t a = k_low; size && a + size <= k_high; a += 0x10000) {
        void* p = mmap((void*)a, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
        if (p == (void*)a) return p;
        if (p != MAP_FAILED) munmap(p, size);                      // (an old kernel taking it as a hint)
    }
    const size_t over = (size_t)size + 0x10000;
    uint8_t* p = (uint8_t*)mmap(0, over, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return 0;
    uint8_t* a = (uint8_t*)(((uintptr_t)p + 0xffff) & ~(uintptr_t)0xffff);
    if (a > p) munmap(p, a - p);
    if (p + over > a + size) munmap(a + size, (p + over) - (a + size));
    return a;
}
bool mem_commit(void* at, uint32_t size, uint32_t protect) { return mprotect(at, size, prot_of(protect)) == 0; }
bool mem_decommit(void* at, uint32_t size) {
    return mmap(at, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) != MAP_FAILED;
}
bool mem_release(void* at, uint32_t size) { return munmap(at, size) == 0; }
int64_t utc_now() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return ft_from_ts(ts);
}
int32_t local_offset(int64_t t, bool* dst) {
    time_t tt = (time_t)t;
    struct tm lt;
    if (!localtime_r(&tt, &lt)) { *dst = false; return 0; }
    *dst = lt.tm_isdst > 0;
    return (int32_t)lt.tm_gmtoff;
}
// the zone's abbreviations, spaced out ("PST" -> "P S T") so the game's initials of the name give the
// abbreviation back, as they do for Windows' long names ("Pacific Standard Time" -> "PST")
void tz_names(std::string* standard, std::string* daylight) {
    tzset();
    auto spaced = [](const char* s) {
        std::string r;
        for (; s && *s; s++) { if (!r.empty()) r += ' '; r += *s; }
        return r;
    };
    *standard = spaced(tzname[0]);
    *daylight = spaced(tzname[1]);
}
void sleep_ms(uint32_t ms) {
    if (!ms) { sched_yield(); return; }
    struct timespec ts = {(time_t)(ms / 1000), (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {}
}
uint32_t process_id() { return (uint32_t)getpid(); }
// ExitProcess: the host's last words (set_exit_hook), stdio flushed, then the process ends -- no static destructors and
// no atexit handlers, as on Windows, where ExitProcess doesn't unwind the threads it kills
namespace { void (*g_exit_hook)(); }
void set_exit_hook(void (*fn)()) { g_exit_hook = fn; }
void exit_process(uint32_t code) {
    static std::atomic<int> s_exiting{0};
    if (s_exiting.fetch_add(1) == 0 && g_exit_hook) g_exit_hook();
    fflush(0);
    _exit((int)code);
}
// the stack limit (the TEB's StackLimit on Windows): a thread's own when it set one, else pthread's idea of its stack
namespace { thread_local uint32_t t_stack_limit; }
void set_stack_limit(uint32_t lo) { t_stack_limit = lo; }
uint32_t stack_limit() {
    if (!t_stack_limit) {
        pthread_attr_t at;
        void* lo = 0;
        size_t n = 0;
        if (pthread_getattr_np(pthread_self(), &at) == 0) {
            pthread_attr_getstack(&at, &lo, &n);
            pthread_attr_destroy(&at);
        }
        t_stack_limit = (uint32_t)(uintptr_t)lo;
    }
    return t_stack_limit;
}
#endif

}  // namespace os
}  // namespace plat

// ======================================================================================================
// installing: BM95.EXE's kernel32 imports -> the shims (the hook DLL; first, under every other patch)
// ======================================================================================================
#if !defined(PLAT_STANDALONE)   // (the game's builds: the hook DLL, bmport.exe, the Linux bmport)
void* iat_patch(const char* dll, const char* function, void* replacement);
void logf(const char* fmt, ...);

void plat_install_kernel32() {
    using namespace plat;
    static const struct { const char* name; void* fn; } k[] = {
        {"CloseHandle", (void*)&plat::CloseHandle},
        {"CreateFileA", (void*)&plat::CreateFileA},
        {"CreateMutexA", (void*)&plat::CreateMutexA},
        {"DeleteFileA", (void*)&plat::DeleteFileA},
        {"DosDateTimeToFileTime", (void*)&plat::DosDateTimeToFileTime},
        {"ExitProcess", (void*)&plat::ExitProcess},
        {"FileTimeToDosDateTime", (void*)&plat::FileTimeToDosDateTime},
        {"FileTimeToLocalFileTime", (void*)&plat::FileTimeToLocalFileTime},
        {"FindClose", (void*)&plat::FindClose},
        {"FindFirstFileA", (void*)&plat::FindFirstFileA},
        {"FindNextFileA", (void*)&plat::FindNextFileA},
        {"GetCurrentProcessId", (void*)&plat::GetCurrentProcessId},
        {"GetFileAttributesA", (void*)&plat::GetFileAttributesA},
        {"GetFileType", (void*)&plat::GetFileType},
        {"GetLastError", (void*)&plat::GetLastError},
        {"GetLocalTime", (void*)&plat::GetLocalTime},
        {"GetModuleFileNameA", (void*)&plat::GetModuleFileNameA},
        {"GetStdHandle", (void*)&plat::GetStdHandle},
        {"GetTimeZoneInformation", (void*)&plat::GetTimeZoneInformation},
        {"GetVersionExA", (void*)&plat::GetVersionExA},
        {"GlobalAlloc", (void*)&plat::GlobalAlloc},
        {"GlobalFree", (void*)&plat::GlobalFree},
        {"LocalFileTimeToFileTime", (void*)&plat::LocalFileTimeToFileTime},
        {"ReadFile", (void*)&plat::ReadFile},
        {"SetConsoleCtrlHandler", (void*)&plat::SetConsoleCtrlHandler},
        {"SetCurrentDirectoryA", (void*)&plat::SetCurrentDirectoryA},
        {"SetFilePointer", (void*)&plat::SetFilePointer},
        {"SetStdHandle", (void*)&plat::SetStdHandle},
        {"Sleep", (void*)&plat::Sleep},
        {"VirtualAlloc", (void*)&plat::VirtualAlloc},
        {"VirtualFree", (void*)&plat::VirtualFree},
        {"WriteFile", (void*)&plat::WriteFile},
    };
    int n = 0;
    const int total = (int)(sizeof k / sizeof k[0]);
    for (const auto& e : k)
        if (iat_patch("kernel32.dll", e.name, e.fn)) n++;
        else logf("plat: kernel32!%s not imported?", e.name);
    logf("plat: %d of %d kernel32 imports on the platform API (stage 2.8b1)", n, total);
}
#endif
