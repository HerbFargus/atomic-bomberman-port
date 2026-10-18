// bmport -- the Linux build's Win32 subset (hook/linux/windows.h): what the port's host code calls beyond the
// platform API -- threads, events, locks, clocks, memory protection, the ini reader, directories and copies, the
// environment. POSIX and C++ underneath; nothing here is reached by the game's own code.
#define _FILE_OFFSET_BITS 64
#include "windows.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

extern char** environ;

namespace {

// ---- this header's own handles: threads and events (the platform API's are 0x70000000 + 4n) ----------------------
struct Object {
    enum Kind { THREAD = 0x54485244, EVENT = 0x45564e54 } kind;
    std::mutex m;
    std::condition_variable cv;
    bool signaled = false, manual = false;     // event state; a thread: finished
    int refs = 1;                              // handles + (a thread) the running thread itself
    explicit Object(Kind k) : kind(k) {}
};
std::mutex g_objects_lock;
std::set<Object*> g_objects;

Object* object(HANDLE h, Object::Kind k) {
    std::lock_guard<std::mutex> g(g_objects_lock);
    auto it = g_objects.find((Object*)h);
    return it != g_objects.end() && (*it)->kind == k ? *it : 0;
}
void unref(Object* o) {
    bool last;
    {
        std::lock_guard<std::mutex> g(g_objects_lock);
        last = --o->refs == 0;
        if (last) g_objects.erase(o);
    }
    if (last) delete o;
}

struct ThreadStart { LPTHREAD_START_ROUTINE fn; LPVOID arg; Object* o; };
void* thread_main(void* p) {
    ThreadStart s = *(ThreadStart*)p;
    delete (ThreadStart*)p;
    const uint16_t cw = 0x27f;                 // a new Windows thread's x87 control word (53-bit precision)
    __asm__ volatile("fldcw %0" : : "m"(cw));
    s.fn(s.arg);
    {
        std::lock_guard<std::mutex> g(s.o->m);
        s.o->signaled = true;
    }
    s.o->cv.notify_all();
    unref(s.o);
    return 0;
}

int64_t mono_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

int prot_of(DWORD p) {
    switch (p & 0xff) {
    case PAGE_READONLY: return PROT_READ;
    case PAGE_READWRITE: return PROT_READ | PROT_WRITE;
    case PAGE_EXECUTE: case PAGE_EXECUTE_READ: return PROT_READ | PROT_EXEC;
    case PAGE_EXECUTE_READWRITE: return PROT_READ | PROT_WRITE | PROT_EXEC;
    default: return PROT_NONE;
    }
}
DWORD protect_of(const char* perms) {          // "rwxp" from /proc/self/maps
    const bool r = perms[0] == 'r', w = perms[1] == 'w', x = perms[2] == 'x';
    if (!r && !w && !x) return PAGE_NOACCESS;
    if (x) return w ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
    return w ? PAGE_READWRITE : PAGE_READONLY;
}
// what VirtualProtect last set on each page it touched (Windows hands back the old protection; Linux can't be asked
// directly, so the pages it never set are read from /proc/self/maps)
bool maps_protect(uintptr_t a, DWORD* prot, uintptr_t* lo, uintptr_t* hi) {
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return false;
    char line[512];
    bool found = false;
    while (fgets(line, sizeof line, f)) {
        unsigned long s, e;
        char perms[8];
        if (sscanf(line, "%lx-%lx %7s", &s, &e, perms) != 3) continue;
        if (a >= s && a < e) {
            *prot = protect_of(perms);
            *lo = s;
            *hi = e;
            found = true;
            break;
        }
    }
    fclose(f);
    return found;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return s.substr(a, b - a);
}
// The ini files' lines, cached: the port reads bmport.ini a few thousand times at start (two keys per rewrite), and
// finding a file case-insensitively lists its folder, which on a Windows drive under WSL (9P) costs milliseconds each
// time (and a stat a millisecond). A cached file is read again when its time or size changes, a missing one looked for
// again when its folder changes -- checked at most once a second. (Windows reads the file each time; the port writes
// none of its ini files while it runs, and one edited by hand is seen within the second.)
struct IniFile {
    std::string path;                          // resolved
    bool exists = false;
    struct timespec mtime = {}, dir_mtime = {};
    off_t size = 0;
    int64_t checked = 0;                       // when it was last checked (mono_ns)
    std::vector<std::string> lines;
};
std::mutex g_ini_lock;
std::map<std::string, IniFile> g_ini;
bool same_time(const struct timespec& a, const struct timespec& b) { return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec; }
std::string parent_of(const std::string& p) {
    const size_t s = p.find_last_of('/');
    return s == std::string::npos ? "." : s == 0 ? "/" : p.substr(0, s);
}
bool read_lines(const char* file, std::vector<std::string>* lines) {
    std::lock_guard<std::mutex> g(g_ini_lock);
    auto it = g_ini.find(file);
    if (it != g_ini.end()) {
        IniFile& c = it->second;
        const int64_t now = mono_ns();
        if (now - c.checked < 1000000000) {
            *lines = c.lines;
            return c.exists;
        }
        c.checked = now;
        struct stat st;
        if (c.exists && stat(c.path.c_str(), &st) == 0 && same_time(st.st_mtim, c.mtime) && st.st_size == c.size) {
            *lines = c.lines;
            return true;
        }
        if (!c.exists && stat(parent_of(c.path).c_str(), &st) == 0 && same_time(st.st_mtim, c.dir_mtime)) return false;
    }
    IniFile c;
    c.checked = mono_ns();
    c.path = plat::path_resolve(file);
    struct stat st;
    if (stat(parent_of(c.path).c_str(), &st) == 0) c.dir_mtime = st.st_mtim;
    FILE* f = fopen(c.path.c_str(), "rb");
    if (f) {
        if (fstat(fileno(f), &st) == 0) { c.mtime = st.st_mtim; c.size = st.st_size; }
        c.exists = true;
        std::string cur;
        int ch;
        while ((ch = fgetc(f)) != EOF) {
            if (ch == '\n') { c.lines.push_back(cur); cur.clear(); }
            else cur += (char)ch;
        }
        if (!cur.empty()) c.lines.push_back(cur);
        fclose(f);
    }
    *lines = c.lines;
    const bool exists = c.exists;
    g_ini[file] = std::move(c);
    return exists;
}
void ini_forget(const char* file) {
    std::lock_guard<std::mutex> g(g_ini_lock);
    g_ini.erase(file);
}
// a quoted value loses its quotes, as GetPrivateProfileString does
std::string unquote(std::string v) {
    if (v.size() >= 2 && (v[0] == '"' || v[0] == '\'') && v.back() == v[0]) v = v.substr(1, v.size() - 2);
    return v;
}
bool ini_lookup(LPCSTR section, LPCSTR key, LPCSTR file, std::string* value) {
    std::vector<std::string> lines;
    if (!read_lines(file, &lines)) return false;
    bool in = false;
    for (const std::string& raw : lines) {
        const std::string l = trim(raw);
        if (l.empty() || l[0] == ';') continue;
        if (l[0] == '[') {
            const size_t e = l.find(']');
            in = e != std::string::npos && !strcasecmp(trim(l.substr(1, e - 1)).c_str(), section);
            continue;
        }
        if (!in) continue;
        const size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        if (!strcasecmp(trim(l.substr(0, eq)).c_str(), key)) {
            *value = unquote(trim(l.substr(eq + 1)));
            return true;
        }
    }
    return false;
}

}  // namespace

// ---- handles -----------------------------------------------------------------------------------------------------------
BOOL WINAPI CloseHandle(HANDLE h) {
    Object* o = object(h, Object::THREAD);
    if (!o) o = object(h, Object::EVENT);
    if (o) {
        unref(o);
        return TRUE;
    }
    return plat::CloseHandle(h);
}

// ---- files and directories --------------------------------------------------------------------------------------------
BOOL WINAPI CreateDirectoryA(LPCSTR name, LPSECURITY_ATTRIBUTES) {
    const std::string p = plat::path_resolve(name);
    if (mkdir(p.c_str(), 0777) == 0) return TRUE;
    plat::SetLastError(errno == EEXIST ? ERROR_ALREADY_EXISTS : errno == ENOENT ? ERROR_PATH_NOT_FOUND : ERROR_ACCESS_DENIED);
    return FALSE;
}
BOOL WINAPI CopyFileA(LPCSTR from, LPCSTR to, BOOL fail_if_exists) {
    const std::string a = plat::path_resolve(from), b = plat::path_resolve(to);
    const int in = open(a.c_str(), O_RDONLY | O_CLOEXEC);
    if (in < 0) { plat::SetLastError(ERROR_FILE_NOT_FOUND); return FALSE; }
    struct stat st;
    fstat(in, &st);
    const int out = open(b.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | (fail_if_exists ? O_EXCL : 0), st.st_mode & 0777);
    if (out < 0) {
        plat::SetLastError(errno == EEXIST ? ERROR_FILE_EXISTS : ERROR_ACCESS_DENIED);
        close(in);
        return FALSE;
    }
    char buf[65536];
    bool ok = true;
    for (;;) {
        const ssize_t n = read(in, buf, sizeof buf);
        if (n < 0) { ok = false; break; }
        if (n == 0) break;
        if (write(out, buf, (size_t)n) != n) { ok = false; break; }
    }
    close(in);
    if (close(out) != 0) ok = false;
    if (!ok) plat::SetLastError(ERROR_ACCESS_DENIED);
    return ok;
}
DWORD WINAPI GetFullPathNameA(LPCSTR name, DWORD size, LPSTR out, LPSTR* file_part) {
    std::string p = name;
    if (p.empty() || p[0] != '/') {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof cwd)) return 0;
        p = std::string(cwd) + "/" + p;
    }
    if (p.size() + 1 > size) return (DWORD)p.size() + 1;
    memcpy(out, p.c_str(), p.size() + 1);
    if (file_part) {
        char* s = strrchr(out, '/');
        *file_part = s ? s + 1 : out;
    }
    return (DWORD)p.size();
}
DWORD WINAPI GetTempPathA(DWORD size, LPSTR out) {
    const char* t = getenv("TMPDIR");
    std::string p = t && *t ? t : "/tmp";
    if (p.back() != '/') p += '/';
    if (p.size() + 1 > size) return (DWORD)p.size() + 1;
    memcpy(out, p.c_str(), p.size() + 1);
    return (DWORD)p.size();
}
DWORD WINAPI GetModuleFileNameA(HMODULE, LPSTR out, DWORD size) {
    char p[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
    if (n <= 0 || !size) return 0;
    p[n] = 0;
    const DWORD k = (DWORD)n < size - 1 ? (DWORD)n : size - 1;
    memcpy(out, p, k);
    out[k] = 0;
    return k;
}

// ---- the process and its environment ------------------------------------------------------------------------------
DWORD WINAPI GetEnvironmentVariableA(LPCSTR name, LPSTR out, DWORD size) {
    const char* v = getenv(name);
    if (!v) { plat::SetLastError(ERROR_ENVVAR_NOT_FOUND); return 0; }
    const DWORD n = (DWORD)strlen(v);
    if (!out || n + 1 > size) return n + 1;
    memcpy(out, v, n + 1);
    return n;
}
BOOL WINAPI SetEnvironmentVariableA(LPCSTR name, LPCSTR value) {
    return (value ? setenv(name, value, 1) : unsetenv(name)) == 0;
}
LPCH WINAPI GetEnvironmentStrings() {
    std::string block;
    for (char** e = environ; e && *e; e++) { block += *e; block += '\0'; }
    block += '\0';
    char* p = (char*)malloc(block.size() + 1);
    memcpy(p, block.data(), block.size());
    p[block.size()] = 0;
    return p;
}
DWORD WINAPI GetCurrentThreadId() { return (DWORD)syscall(SYS_gettid); }
HANDLE WINAPI GetCurrentProcess() { return (HANDLE)(intptr_t)-1; }
void WINAPI RaiseException(DWORD code, DWORD, DWORD, const ULONG_PTR*) {
    raise(code == EXCEPTION_BREAKPOINT ? SIGTRAP : code == EXCEPTION_ILLEGAL_INSTRUCTION ? SIGILL
          : code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_FLT_INVALID_OPERATION ? SIGFPE : SIGSEGV);
}
BOOL WINAPI FlushInstructionCache(HANDLE, LPCVOID, SIZE_T) { return TRUE; }

// ---- memory protection --------------------------------------------------------------------------------------------
BOOL WINAPI VirtualProtect(LPVOID at, SIZE_T size, DWORD protect, LPDWORD old) {
    const uintptr_t lo = (uintptr_t)at & ~(uintptr_t)0xfff;
    const uintptr_t hi = ((uintptr_t)at + size + 0xfff) & ~(uintptr_t)0xfff;
    DWORD was = PAGE_NOACCESS;
    uintptr_t mlo, mhi;
    if (!maps_protect(lo, &was, &mlo, &mhi)) { plat::SetLastError(487); return FALSE; }   // ERROR_INVALID_ADDRESS
    if (mprotect((void*)lo, hi - lo, prot_of(protect)) != 0) { plat::SetLastError(487); return FALSE; }
    if (old) *old = was;
    return TRUE;
}
SIZE_T WINAPI VirtualQuery(LPCVOID at, MEMORY_BASIC_INFORMATION* out, SIZE_T size) {
    if (size < sizeof *out) return 0;
    const uintptr_t a = (uintptr_t)at & ~(uintptr_t)0xfff;
    memset(out, 0, sizeof *out);
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512];
    uintptr_t next = UINTPTR_MAX;
    bool found = false;
    while (fgets(line, sizeof line, f)) {
        unsigned long s, e;
        char perms[8];
        if (sscanf(line, "%lx-%lx %7s", &s, &e, perms) != 3) continue;
        if (a >= s && a < e) {
            out->BaseAddress = (PVOID)a;
            out->AllocationBase = (PVOID)s;
            out->RegionSize = (SIZE_T)(e - a);
            out->Protect = out->AllocationProtect = protect_of(perms);
            out->State = out->Protect == PAGE_NOACCESS ? MEM_RESERVE : MEM_COMMIT;
            out->Type = 0x20000;                                  // MEM_PRIVATE
            found = true;
            break;
        }
        if (s > a && s < next) next = s;
    }
    fclose(f);
    if (!found) {
        out->BaseAddress = (PVOID)a;
        out->RegionSize = (SIZE_T)((next == UINTPTR_MAX ? 0 : next) - a);
        out->State = MEM_FREE;
        out->Protect = PAGE_NOACCESS;
    }
    return sizeof *out;
}

// ---- clocks -----------------------------------------------------------------------------------------------------------
DWORD WINAPI GetTickCount() { return (DWORD)(mono_ns() / 1000000); }
ULONGLONG WINAPI GetTickCount64() { return (ULONGLONG)(mono_ns() / 1000000); }
BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER* t) { t->QuadPart = mono_ns(); return TRUE; }
BOOL WINAPI QueryPerformanceFrequency(LARGE_INTEGER* f) { f->QuadPart = 1000000000; return TRUE; }

// ---- threads and events -------------------------------------------------------------------------------------------------
HANDLE WINAPI CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T stack, LPTHREAD_START_ROUTINE fn, LPVOID arg, DWORD, LPDWORD tid) {
    Object* o = new Object(Object::THREAD);
    o->refs = 2;                                       // the handle and the thread
    {
        std::lock_guard<std::mutex> g(g_objects_lock);
        g_objects.insert(o);
    }
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (stack) pthread_attr_setstacksize(&at, stack < PTHREAD_STACK_MIN ? PTHREAD_STACK_MIN : stack);
    pthread_t t;
    const int rc = pthread_create(&t, &at, thread_main, new ThreadStart{fn, arg, o});
    pthread_attr_destroy(&at);
    if (rc != 0) {
        unref(o);
        unref(o);
        plat::SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    if (tid) *tid = 0;
    return (HANDLE)o;
}
HANDLE WINAPI CreateEventA(LPSECURITY_ATTRIBUTES, BOOL manual_reset, BOOL initial, LPCSTR) {
    Object* o = new Object(Object::EVENT);
    o->manual = manual_reset != 0;
    o->signaled = initial != 0;
    std::lock_guard<std::mutex> g(g_objects_lock);
    g_objects.insert(o);
    return (HANDLE)o;
}
BOOL WINAPI SetEvent(HANDLE h) {
    Object* o = object(h, Object::EVENT);
    if (!o) { plat::SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    {
        std::lock_guard<std::mutex> g(o->m);
        o->signaled = true;
    }
    if (o->manual) o->cv.notify_all();
    else o->cv.notify_one();
    return TRUE;
}
BOOL WINAPI ResetEvent(HANDLE h) {
    Object* o = object(h, Object::EVENT);
    if (!o) { plat::SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    std::lock_guard<std::mutex> g(o->m);
    o->signaled = false;
    return TRUE;
}
DWORD WINAPI WaitForSingleObject(HANDLE h, DWORD ms) {
    Object* o = object(h, Object::EVENT);
    if (!o) o = object(h, Object::THREAD);
    if (!o) { plat::SetLastError(ERROR_INVALID_HANDLE); return WAIT_FAILED; }
    std::unique_lock<std::mutex> l(o->m);
    auto ready = [o] { return o->signaled; };
    if (ms == INFINITE) o->cv.wait(l, ready);
    else if (!o->cv.wait_for(l, std::chrono::milliseconds(ms), ready)) return WAIT_TIMEOUT;
    if (o->kind == Object::EVENT && !o->manual) o->signaled = false;
    return WAIT_OBJECT_0;
}

// ---- locks -----------------------------------------------------------------------------------------------------------
void WINAPI InitializeCriticalSection(CRITICAL_SECTION* cs) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&cs->m, &a);
    pthread_mutexattr_destroy(&a);
}
void WINAPI DeleteCriticalSection(CRITICAL_SECTION* cs) { pthread_mutex_destroy(&cs->m); }
void WINAPI EnterCriticalSection(CRITICAL_SECTION* cs) { pthread_mutex_lock(&cs->m); }
void WINAPI LeaveCriticalSection(CRITICAL_SECTION* cs) { pthread_mutex_unlock(&cs->m); }
BOOL WINAPI SleepConditionVariableSRW(CONDITION_VARIABLE* cv, SRWLOCK* l, DWORD ms, ULONG) {
    if (ms == INFINITE) return pthread_cond_wait(&cv->c, &l->m) == 0;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
    if (pthread_cond_timedwait(&cv->c, &l->m, &ts) != 0) { plat::SetLastError(1460); return FALSE; }   // ERROR_TIMEOUT
    return TRUE;
}

// ---- the ini file -----------------------------------------------------------------------------------------------------
DWORD WINAPI GetPrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR fallback, LPSTR out, DWORD size, LPCSTR file) {
    if (!out || !size) return 0;
    std::string v;
    if (!section || !key || !ini_lookup(section, key, file, &v)) v = fallback ? trim(fallback) : "";
    const DWORD n = (DWORD)v.size() < size - 1 ? (DWORD)v.size() : size - 1;
    memcpy(out, v.data(), n);
    out[n] = 0;
    return n;
}
UINT WINAPI GetPrivateProfileIntA(LPCSTR section, LPCSTR key, INT fallback, LPCSTR file) {
    std::string v;
    if (!ini_lookup(section, key, file, &v)) return (UINT)fallback;
    // as Windows: a leading number (decimal, or 0x hex), a sign allowed; nothing numeric gives 0
    const char* s = v.c_str();
    bool neg = false;
    if (*s == '-' || *s == '+') neg = *s++ == '-';
    long long n = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) n = strtoll(s + 2, 0, 16);
    else n = strtoll(s, 0, 10);
    return (UINT)(neg ? -n : n);
}
BOOL WINAPI WritePrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR value, LPCSTR file) {
    std::vector<std::string> lines;
    read_lines(file, &lines);
    int sec_at = -1, sec_end = -1, key_at = -1;
    for (int i = 0; i < (int)lines.size(); i++) {
        const std::string l = trim(lines[i]);
        if (!l.empty() && l[0] == '[') {
            if (sec_at >= 0 && sec_end < 0) sec_end = i;
            const size_t e = l.find(']');
            if (sec_at < 0 && e != std::string::npos && !strcasecmp(trim(l.substr(1, e - 1)).c_str(), section)) sec_at = i;
            continue;
        }
        if (sec_at >= 0 && sec_end < 0 && key && key_at < 0) {
            const size_t eq = l.find('=');
            if (eq != std::string::npos && !strcasecmp(trim(l.substr(0, eq)).c_str(), key)) key_at = i;
        }
    }
    if (sec_at >= 0 && sec_end < 0) sec_end = (int)lines.size();
    const std::string entry = key && value ? std::string(key) + "=" + value : "";
    if (!key) {                                         // the whole section deleted
        if (sec_at >= 0) lines.erase(lines.begin() + sec_at, lines.begin() + sec_end);
    } else if (key_at >= 0) {
        if (value) lines[key_at] = entry;
        else lines.erase(lines.begin() + key_at);
    } else if (value) {
        if (sec_at < 0) {
            lines.push_back(std::string("[") + section + "]");
            lines.push_back(entry);
        } else {
            int at = sec_end;
            while (at > sec_at + 1 && trim(lines[at - 1]).empty()) at--;
            lines.insert(lines.begin() + at, entry);
        }
    }
    const std::string path = plat::path_resolve(file);
    ini_forget(file);
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { plat::SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    for (const std::string& l : lines) fprintf(f, "%s\r\n", l.c_str());
    return fclose(f) == 0;
}
