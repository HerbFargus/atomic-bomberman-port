// bmport -- stage 2.1d: the runtime's low-level I/O: POSIX handles over Win32 ones, open/read/write/
// lseek/close, errno.
//
// A file descriptor indexes the POSIX handle table (0x4a5e64, 0x4a5e60 entries; grown with realloc), which
// holds the Win32 handle, and the I/O mode table (0x45ca38 -> 0x45c9e8, __NFiles = 0x45c9e4 entries):
//
//   0x0001 read   0x0002 write   0x0040 binary   0x0080 append   0x2000 a console (tty)   0x4000 in use
//
// Every Win32 call goes through the game's import thunks (osreplay.cpp replays them in shadow checks). The
// runtime's hooks are called through their pointers: the per-handle lock pair (0x45c634/638, __NullRtn in
// the single-threaded runtime), the handle-table lock pair (0x45c664/668), the thread data (0x45c630:
// errno at +4, _doserrno at +8), and the "user handle" hooks (0x45c968.. 0x45c994, never set by the game).
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }

uint32_t& g_posix_count = G(uint32_t, 0x4a5e60);
uint32_t*& g_posix = G(uint32_t*, 0x4a5e64);
uint32_t& g_nfiles = G(uint32_t, 0x45c9e4);
uint32_t*& g_iomode = G(uint32_t*, 0x45ca38);
uint32_t& g_umask = G(uint32_t, 0x45cc7c);
uint32_t& g_fmode = G(uint32_t, 0x45cc5d);
uint32_t& g_file_id = G(uint32_t, 0x45c8b4);
const char* const k_con = (const char*)0x45b568;      // "con"

// the runtime's hooks
inline uint32_t hook(uint32_t at, uint32_t a = 0, uint32_t d = 0, uint32_t b = 0, uint32_t c = 0) {
    return watcall(G(uint32_t, at), a, d, b, c);
}
inline void lock_fd(int fd) { hook(0x45c634, fd); }
inline void unlock_fd(int fd) { hook(0x45c638, fd); }
inline void lock_table() { hook(0x45c664); }
inline void unlock_table() { hook(0x45c668); }
inline uint32_t thread_data() { return hook(0x45c630); }
uint32_t& u_isuser = G(uint32_t, 0x45c968);    // user handle? (fd)
uint32_t& u_close = G(uint32_t, 0x45c974);
uint32_t& u_read = G(uint32_t, 0x45c990);
uint32_t& u_write = G(uint32_t, 0x45c994);

// Win32, through the game's import thunks
template <class F> inline F api(uint32_t addr) { return (F)addr; }
typedef uint32_t(__stdcall* CreateFileA_f)(const char*, uint32_t, uint32_t, void*, uint32_t, uint32_t, void*);
typedef int(__stdcall* ReadFile_f)(uint32_t, void*, uint32_t, uint32_t*, void*);
typedef int(__stdcall* WriteFile_f)(uint32_t, const void*, uint32_t, uint32_t*, void*);
typedef uint32_t(__stdcall* SetFilePointer_f)(uint32_t, int32_t, int32_t*, uint32_t);
typedef int(__stdcall* Handle_f)(uint32_t);
typedef uint32_t(__stdcall* Name_f)(const char*);
typedef uint32_t(__stdcall* Void_f)();
typedef uint32_t(__stdcall* SetStdHandle_f)(int32_t, uint32_t);
#define WIN(name) api<name##_f>(game::name##_addr)
#define CloseHandle_f Handle_f
#define GetFileType_f Handle_f
#define GetStdHandle_f Handle_f
#define DeleteFileA_f Name_f
#define GetFileAttributesA_f Name_f
#define SetCurrentDirectoryA_f Name_f
#define GetLastError_f Void_f
#define GetCurrentProcessId_f Void_f

// ---- errno -------------------------------------------------------------------------------------------
uint32_t set_errno_(uint32_t e) { uint32_t td = thread_data(); *(uint32_t*)(td + 4) = e; return td; }
uint32_t set_doserrno_(uint32_t e) { uint32_t td = thread_data(); *(uint32_t*)(td + 8) = e; return td; }
// an NT error to errno (through the runtime's table at 0x45c894), -1
uint32_t set_errno_dos_(uint32_t err) {
    watcall(game::__set_doserrno_addr, err);
    uint32_t e;
    if (err == 0x7b) e = 1;
    else if (err == 0xce) e = 9;
    else if (err == 0xb7) e = 7;
    else e = (uint32_t)(int32_t)G(int8_t, 0x45c894 + (err > 0x13 ? 0x13 : err));
    watcall(game::__set_errno_addr, e);
    return 0xffffffff;
}
uint32_t set_errno_nt_() { return watcall(game::__set_errno_dos_addr, WIN(GetLastError)()); }
inline uint32_t set_errno(uint32_t e) { return watcall(game::__set_errno_addr, e); }
inline uint32_t set_errno_nt() { return watcall(game::__set_errno_nt_addr); }

// ---- the handle tables -------------------------------------------------------------------------------
uint32_t posix_handles_full_() {
    if (g_posix_count < g_nfiles) return 0;
    uint32_t* t = g_posix;
    for (uint32_t i = 0; i < g_posix_count; i++)
        if (!t[i]) { g_posix = t; return 0; }
    g_posix = t;
    return 1;
}
uint32_t alloc_posix_handle_(uint32_t h) {
    lock_table();
    for (uint32_t i = 0; i < g_posix_count; i++)
        if (!g_posix[i]) {
            g_posix[i] = h;
            unlock_table();
            return i;
        }
    g_posix = (uint32_t*)watcall(game::realloc_addr, u(g_posix), (g_posix_count + 1) * 4);
    g_posix[g_posix_count] = h;
    g_posix_count++;
    unlock_table();
    return g_posix_count - 1;
}
void set_os_handle_(uint32_t h, uint32_t fd) {
    lock_table();
    if (fd == 0) WIN(SetStdHandle)(-10, h);
    else if (fd == 1) WIN(SetStdHandle)(-11, h);
    else if (fd == 2) WIN(SetStdHandle)(-12, h);
    if ((int32_t)fd < (int32_t)g_posix_count) g_posix[fd] = h;
    else {
        g_posix = (uint32_t*)watcall(game::realloc_addr, u(g_posix), fd * 4 + 4);
        for (uint32_t i = g_posix_count; (int32_t)(i * 4) < (int32_t)(fd * 4); i++) g_posix[i] = 0;
        g_posix[fd] = h;
        g_posix_count = fd + 1;
    }
    unlock_table();
}
void free_posix_handle_(int32_t fd) {
    lock_table();
    if (fd > 0 && fd < (int32_t)g_posix_count) g_posix[fd] = 0;
    unlock_table();
}
void init_posix_handles_() {
    g_posix_count = 0;
    g_posix = 0;
    watcall(game::__allocPOSIXHandle_addr, WIN(GetStdHandle)(-10));
    watcall(game::__allocPOSIXHandle_addr, WIN(GetStdHandle)(-11));
    watcall(game::__allocPOSIXHandle_addr, WIN(GetStdHandle)(-12));
}
uint32_t get_io_mode_(uint32_t fd) {
    if (fd >= g_nfiles) return 0;
    if ((int32_t)fd <= 3) {
        uint8_t* m = (uint8_t*)&g_iomode[fd];
        if (!(m[1] & 0x40)) {                       // the standard handles: is it a console, on first use
            m[1] |= 0x40;
            if (watcall(game::isatty_addr, fd)) ((uint8_t*)&g_iomode[fd])[1] |= 0x20;
        }
    }
    return g_iomode[fd];
}
uint32_t set_io_mode_(uint32_t fd, uint32_t mode) { g_iomode[fd] = mode | 0x4000; return u(g_iomode); }
uint32_t isatty_(uint32_t fd) {
    uint32_t h = g_posix[fd];
    lock_fd(fd);
    uint32_t t = WIN(GetFileType)(h);
    unlock_fd(fd);
    return t == FILE_TYPE_CHAR;
}
uint32_t nt_access_attr_(uint32_t rw, uint32_t* access, uint32_t* attr) {
    if (rw == 2) { *access = 0xc0000000; *attr = 0x80; }
    else if (rw == 1) { *access = 0x40000000; *attr = 0x80; }
    else { *access = 0x80000000; *attr = 1; }
    return rw;
}
uint32_t nt_share_attr_(uint32_t share, uint32_t* mode) {
    *mode = share == 0 || share == 0x40 ? 3 : share == 0x20 ? 1 : share == 0x30 ? 2 : 0;
    return share;
}
uint32_t next_file_id_() { return ++g_file_id; }

// ---- open / close ------------------------------------------------------------------------------------
// sopen(name, mode, share, [perm]): O_RDONLY 0 O_WRONLY 1 O_RDWR 2 O_APPEND 0x10 O_CREAT 0x20 O_TRUNC 0x40
// O_TEXT 0x100 O_BINARY 0x200 O_EXCL 0x400
uint32_t sopen_(const char* name, uint32_t mode, uint32_t share, const uint32_t* va) {
    if (watcall(game::__POSIXHandles_full_addr)) { set_errno(0xb); return 0xffffffff; }
    uint32_t rw = mode & 7, access, attr, sharemode;
    watcall(game::__GetNTAccessAttr_addr, rw, u(&access), u(&attr));
    watcall(game::__GetNTShareAttr_addr, share, u(&sharemode));
    uint32_t attrs = 0x80, fd, iomode;
    if (G(uint32_t, 0x45c970) && watcall(game::stricmp_addr, u(name), u(k_con)) == 0) {
        // the user-handle open hook (never installed by the game): it gets a fresh id's handle
        uint32_t id = watcall(game::__next_file_id_addr);
        fd = hook(0x45c63c, id);
        uint32_t st[3] = {0, fd, 0xffffffff};      // (EAX fd, EDX 0x2000, EBX fd; the I/O mode starts from EDX)
        watcall_stack(G(uint32_t, 0x45c970), 3, st, fd, 0x2000, fd, 0);
        iomode = 0x2000;
    } else {
        uint32_t disp, retry = 0;
        if (mode & 0x20) {
            uint32_t perm = va[0] & ~g_umask;
            if ((perm & 0x100) && !(perm & 0x80)) attrs = 1;
            if (mode & 0x400) retry = 1, disp = 1;
            else if (mode & 0x40) retry = 2, disp = 5;
            else retry = 4, disp = 3;
        } else disp = mode & 0x40 ? 5 : 3;
        uint32_t h = WIN(CreateFileA)(name, access, sharemode, 0, disp, attrs, 0);
        if (h == 0xffffffff && (mode & 0x20)) h = WIN(CreateFileA)(name, access, sharemode, 0, retry, attrs, 0);
        if (h == 0xffffffff) return set_errno_nt();
        fd = hook(0x45c63c, h);
        iomode = watcall(game::isatty_addr, fd) ? 0x2000 : 0;
    }
    if (rw == 2) iomode |= 3;
    else if (rw == 0) iomode |= 1;
    else if (rw == 1) iomode |= 2;
    if (mode & 0x10) iomode |= 0x80;
    uint32_t bin = iomode | 0x40;
    if (mode & 0x300) { if (mode & 0x200) iomode = bin; }
    else if (g_fmode == 0x200) iomode = bin;
    watcall(game::__SetIOMode_addr, fd, iomode);
    return fd;
}
uint32_t close_low_(uint32_t fd) {          // __close
    uint32_t h = g_posix[fd];
    if (u_close) {
        uint32_t uh = watcall(u_isuser, fd);
        if (uh) {
            hook(0x45c96c, fd);
            watcall(u_close, uh);
            watcall(game::__SetIOMode_addr, fd, 0);
            return 0;
        }
    }
    if (!WIN(CloseHandle)(h)) { set_errno(4); return 0xffffffff; }
    watcall(game::__SetIOMode_addr, fd, 0);
    return 0;
}
uint32_t close_(int32_t fd) {
    if (fd < 0 || (uint32_t)fd > g_nfiles) { set_errno(4); return 0xffffffff; }
    lock_fd(fd);
    uint32_t r = watcall(game::__close_addr, fd);
    unlock_fd(fd);
    hook(0x45c640, fd);                         // the handle-table slot freed (__freePOSIXHandle)
    return r;
}
uint32_t close_file_semaphore_(uint32_t fd) {
    watcall(game::__CloseSemaphore_addr, 0x4a5e8c + (fd & 0xf) * 16);
    return watcall(game::__freePOSIXHandle_addr, fd);
}

// ---- read / write -------------------------------------------------------------------------------------
uint32_t qread_(uint32_t fd, uint8_t* buf, uint32_t n) {
    lock_fd(fd);
    if (u_read) {
        uint32_t uh = watcall(u_isuser, fd);
        if (uh) {
            uint32_t r = watcall(u_read, uh, u(buf), n);
            unlock_fd(fd);
            return r;
        }
    }
    uint32_t got;
    if (!WIN(ReadFile)(g_posix[fd], buf, n, &got, 0)) {
        unlock_fd(fd);
        return set_errno_nt();
    }
    unlock_fd(fd);
    return got;
}

// read: text mode drops CRs, and a ^Z ends the file (the position is left just past it)
uint32_t read_(uint32_t fd, uint8_t* buf, uint32_t n) {
    uint32_t h = g_posix[fd];
    uint32_t mode = watcall(game::__GetIOMode_addr, fd);
    if (!mode) { set_errno(4); return 0xffffffff; }
    lock_fd(fd);
    if (!(mode & 1)) { set_errno(6); unlock_fd(fd); return 0xffffffff; }
    uint32_t total = 0, got = 0;
    if (mode & 0x40) {
        uint32_t uh;
        if (u_read && (uh = watcall(u_isuser, fd)) != 0) total = watcall(u_read, uh, u(buf), n);
        else {
            int ok = WIN(ReadFile)(h, buf, n, &got, 0);
            total = got;
            if (!ok) {
                unlock_fd(fd);
                if (WIN(GetLastError)() == 0x6d) return total;   // a broken pipe: what there was
                return set_errno_nt();
            }
        }
        unlock_fd(fd);
        return total;
    }
    uint32_t left = n;
    for (;;) {
        uint32_t uh;
        if (u_read && (uh = watcall(u_isuser, fd)) != 0) got = watcall(u_read, uh, u(buf), left);
        else if (!WIN(ReadFile)(h, buf, left, &got, 0)) {
            unlock_fd(fd);
            if (WIN(GetLastError)() == 0x6d) return total;
            return set_errno_nt();
        }
        if (!got) break;
        uint32_t k = 0;
        for (uint32_t i = 0; i < got; i++) {
            uint8_t c = buf[i];
            if (c == 0x1a) {
                watcall(game::lseek_addr, fd, i - got + 1, 1);
                unlock_fd(fd);
                return total;
            }
            if (c != '\r') { buf[k++] = c; total++; }
        }
        left -= k;
        buf += k;
        if (mode & 0x2000) break;               // a console: one line at a time
        if (!left) break;
    }
    unlock_fd(fd);
    return total;
}

uint32_t qwrite_(uint32_t fd, const uint8_t* buf, uint32_t n) {
    uint32_t h = g_posix[fd];
    lock_fd(fd);
    if (watcall(game::__GetIOMode_addr, fd) & 0x80) {
        if (WIN(SetFilePointer)(h, 0, 0, FILE_END) == 0xffffffff) {
            unlock_fd(fd);
            return set_errno_nt();
        }
    }
    if (u_write) {
        uint32_t uh = watcall(u_isuser, fd);
        if (uh) {
            uint32_t r = watcall(u_write, uh, u(buf), n);
            unlock_fd(fd);
            return r;
        }
    }
    uint32_t put;
    if (!WIN(WriteFile)(h, buf, n, &put, 0)) {
        unlock_fd(fd);
        return set_errno_nt();
    }
    if (n != put) set_errno(0xc);
    unlock_fd(fd);
    return put;
}

// write: text mode turns LF into CR LF through a buffer on the stack (0x200 bytes, 0x80 when the stack
// is short); a short write returns how far it got -- counting the source up to the last full buffer
// plus what the OS took of the next
uint32_t write_(uint32_t fd, const uint8_t* buf, uint32_t n) {
    uint32_t h = g_posix[fd];
    uint32_t mode = watcall(game::__GetIOMode_addr, fd);
    if (!mode) { set_errno(4); return 0xffffffff; }
    if (!(mode & 2)) { set_errno(6); return 0xffffffff; }
    lock_fd(fd);
    if (mode & 0x80) {
        if (WIN(SetFilePointer)(h, 0, 0, FILE_END) == 0xffffffff) {
            unlock_fd(fd);
            return set_errno_nt();
        }
    }
    auto put = [&](const uint8_t* p, uint32_t len, uint32_t* wrote) -> bool {   // false: the OS failed
        uint32_t uh;
        if (u_write && (uh = watcall(u_isuser, fd)) != 0) { *wrote = watcall(u_write, uh, u(p), len); return true; }
        return WIN(WriteFile)(h, p, len, wrote, 0) != 0;
    };
    if (mode & 0x40) {
        uint32_t wrote;
        if (!put(buf, n, &wrote)) { unlock_fd(fd); return set_errno_nt(); }
        if (wrote != n) { set_errno(0xc); n = wrote; }
        unlock_fd(fd);
        return n;
    }
    uint32_t avail = watcall(game::stackavail_addr);
    if (avail < 0xb0) watcall(game::__STKOVERFLOW_addr);
    const uint32_t size = avail < 0x230 ? 0x80 : 0x200;
    uint8_t tmp[0x200];
    uint32_t i = 0, k = 0, done = 0, wrote;
    while (i < n) {
        if (buf[i] == '\n') {
            tmp[k++] = '\r';
            if (k == size) {
                if (!put(tmp, size, &wrote)) { unlock_fd(fd); return set_errno_nt(); }
                if (wrote != size) { set_errno(0xc); unlock_fd(fd); return done + wrote; }
                done = i;
                k = 0;
            }
        }
        tmp[k++] = buf[i++];
        if (k == size) {
            if (!put(tmp, size, &wrote)) { unlock_fd(fd); return set_errno_nt(); }
            if (wrote != size) { set_errno(0xc); unlock_fd(fd); return done + wrote; }
            done = i;
            k = 0;
        }
    }
    if (k) {
        if (!put(tmp, k, &wrote)) { unlock_fd(fd); return set_errno_nt(); }
        if (wrote != k) { set_errno(0xc); unlock_fd(fd); return done + wrote; }
    }
    unlock_fd(fd);
    return n;
}

// ---- positions, names --------------------------------------------------------------------------------
uint32_t lseek_(uint32_t fd, int32_t off, uint32_t whence) {
    uint32_t h = g_posix[fd];
    lock_fd(fd);
    uint32_t r = WIN(SetFilePointer)(h, off, 0, whence);
    unlock_fd(fd);
    if (r == 0xffffffff) set_errno_nt();
    return r;
}
uint32_t tell_(uint32_t fd) {
    uint32_t h = g_posix[fd];
    lock_fd(fd);
    uint32_t r = WIN(SetFilePointer)(h, 0, 0, FILE_CURRENT);
    if (r == 0xffffffff) set_errno_nt();
    unlock_fd(fd);
    return r;
}
uint32_t filelength_(uint32_t fd) {
    lock_fd(fd);
    uint32_t cur = watcall(game::lseek_addr, fd, 0, 1);
    if (cur == 0xffffffff) { unlock_fd(fd); return cur; }
    uint32_t end = watcall(game::lseek_addr, fd, 0, 2);
    unlock_fd(fd);
    watcall(game::lseek_addr, fd, cur, 0);
    return end;
}
uint32_t remove_(const char* name) { return WIN(DeleteFileA)(name) ? 0 : set_errno_nt(); }
uint32_t access_(const char* name, uint32_t mode) {
    uint32_t a = WIN(GetFileAttributesA)(name);
    if (a == 0xffffffff) return set_errno_nt();
    if ((mode & 2) && (a & 1)) return watcall(game::__set_errno_dos_addr, 5);
    return 0;
}
uint32_t chdir_(const char* name) { return WIN(SetCurrentDirectoryA)(name) ? 0 : set_errno_nt(); }

// ---- adapters ----------------------------------------------------------------------------------------
#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(set_errno) { return set_errno_(a.eax); }
ADAPTER(set_doserrno) { return set_doserrno_(a.eax); }
ADAPTER(set_errno_dos) { return set_errno_dos_(a.eax); }
ADAPTER(set_errno_nt) { return set_errno_nt_(); }
ADAPTER(set_EDOM) { (void)a; return watcall(game::__set_errno_addr, 0xd); }
ADAPTER(set_ERANGE) { (void)a; return watcall(game::__set_errno_addr, 0xe); }
ADAPTER(getpid) { (void)a; return WIN(GetCurrentProcessId)(); }
ADAPTER(next_file_id) { (void)a; return next_file_id_(); }
ADAPTER(posix_full) { (void)a; return posix_handles_full_(); }
ADAPTER(alloc_posix) { return alloc_posix_handle_(a.eax); }
ADAPTER(set_os_handle) { set_os_handle_(a.eax, a.edx); return 0; }
ADAPTER(free_posix) { free_posix_handle_((int32_t)a.eax); return 0; }
ADAPTER(init_posix) { (void)a; init_posix_handles_(); return 0; }
ADAPTER(get_io_mode) { return get_io_mode_(a.eax); }
ADAPTER(set_io_mode) { return set_io_mode_(a.eax, a.edx); }
ADAPTER(isatty) { return isatty_(a.eax); }
ADAPTER(access_attr) { return nt_access_attr_(a.eax, (uint32_t*)a.edx, (uint32_t*)a.ebx); }
ADAPTER(share_attr) { return nt_share_attr_(a.eax, (uint32_t*)a.edx); }
ADAPTER(sopen) { return sopen_((const char*)a.stack[0], a.stack[1], a.stack[2], a.stack + 3); }
ADAPTER(open) {
    uint32_t st[4] = {a.stack[0], a.stack[1], 0, a.stack[2]};
    return cdecl_call(game::sopen_addr, 4, st);
}
ADAPTER(close) { return close_((int32_t)a.eax); }
ADAPTER(close_low) { return close_low_(a.eax); }
ADAPTER(close_sem) { return close_file_semaphore_(a.eax); }
ADAPTER(qread) { return qread_(a.eax, (uint8_t*)a.edx, a.ebx); }
ADAPTER(read) { return read_(a.eax, (uint8_t*)a.edx, a.ebx); }
ADAPTER(qwrite) { return qwrite_(a.eax, (const uint8_t*)a.edx, a.ebx); }
ADAPTER(write) { return write_(a.eax, (const uint8_t*)a.edx, a.ebx); }
ADAPTER(lseek) { return lseek_(a.eax, (int32_t)a.edx, a.ebx); }
ADAPTER(tell) { return tell_(a.eax); }
ADAPTER(filelength) { return filelength_(a.eax); }
ADAPTER(remove) { return remove_((const char*)a.eax); }
ADAPTER(access) { return access_((const char*)a.eax, a.edx); }
ADAPTER(chdir) { return chdir_((const char*)a.eax); }

}  // namespace

// The handle table lives in the heap: its footprint, with what read/write hand out
int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_read(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, a.ebx}; return 1; }
static int fp_access_attr(const WatcomArgs& a, PortRegion* r, int) {
    r[0] = {(void*)a.edx, 4};
    r[1] = {(void*)a.ebx, 4};
    return 2;
}
static int fp_share_attr(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, 4}; return 1; }

PORT_FN(__set_errno, set_errno_in, 0, 0, 0, 0x52, 0x89, 0xc2, 0xff, 0x15)
PORT_FN(__set_doserrno, set_doserrno_in, 0, 0, 0, 0x52, 0x89, 0xc2, 0xff, 0x15)
PORT_FN(__set_errno_dos, set_errno_dos_in, 0, 0, 0, 0x52, 0x89, 0xc2, 0xe8, 0x7c)
PORT_FN(__set_errno_nt, set_errno_nt_in, 0, 0, 0, 0x51, 0x52, 0xe8, 0x10, 0x8f)
PORT_FN(__set_EDOM, set_EDOM_in, 0, 0, PORT_NO_SHADOW, 0xb8, 0x0d, 0x00, 0x00, 0x00)   // (falls into __set_errno)
PORT_FN(__set_ERANGE, set_ERANGE_in, 0, 0, 0, 0xb8, 0x0e, 0x00, 0x00, 0x00)
PORT_FN(getpid, getpid_in, 0, 0, 0, 0x51, 0x52, 0xe8, 0xad, 0x47)
PORT_FN(__next_file_id, next_file_id_in, 0, 0, 0, 0x52, 0x8b, 0x15, 0xb4, 0xc8)
PORT_FN(__POSIXHandles_full, posix_full_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x8b, 0x0d)
PORT_FN(__allocPOSIXHandle, alloc_posix_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x89)
PORT_FN(__setOSHandle, set_os_handle_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x89)
PORT_FN(__freePOSIXHandle, free_posix_in, 0, fp_heap, PORT_VOID, 0x52, 0x89, 0xc2, 0xff, 0x15)
PORT_FN(__initPOSIXHandles, init_posix_in, 0, fp_heap, PORT_VOID, 0x51, 0x52, 0x31, 0xd2, 0x6a)
PORT_FN(__GetIOMode, get_io_mode_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x89, 0xc2)
PORT_FN(__SetIOMode, set_io_mode_in, 0, 0, 0, 0x53, 0x80, 0xce, 0x40, 0x89)
PORT_FN(isatty, isatty_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x89, 0xc3)
PORT_FN(__GetNTAccessAttr, access_attr_in, 0, fp_access_attr, 0, 0x83, 0xf8, 0x02, 0x75, 0x0d)
PORT_FN(__GetNTShareAttr, share_attr_in, 0, fp_share_attr, 0, 0x85, 0xc0, 0x74, 0x05, 0x83)
PORT_FN(sopen, sopen_in, 0, fp_heap, PORT_CDECL, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(open, open_in, 0, fp_heap, PORT_CDECL, 0x53, 0x52, 0x8d, 0x44, 0x24)
PORT_FN(close, close_in, 0, fp_heap, 0, 0x53, 0x52, 0x89, 0xc2, 0x85)
PORT_FN(__close, close_low_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(__CloseFileSemaphore, close_sem_in, 0, fp_heap, PORT_VOID, 0x52, 0x89, 0xc2, 0x83, 0xe0)
PORT_FN(__qread, qread_in, 0, fp_read, 0, 0x51, 0x56, 0x83, 0xec, 0x04)
PORT_FN(read, read_in, 0, fp_read, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(__qwrite, qwrite_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(write, write_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(lseek, lseek_in, 0, 0, 0, 0x51, 0x56, 0x89, 0xc6, 0x89)
PORT_FN(tell, tell_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x89, 0xc3)
PORT_FN(filelength, filelength_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(remove, remove_in, 0, 0, 0, 0xe9, 0x94, 0x85, 0x00, 0x00)
PORT_FN(remove_44c971, remove_in, 0, 0, 0, 0x51, 0x52, 0x50, 0xe8, 0x05)
PORT_FN(access, access_in, 0, 0, 0, 0x53, 0x51, 0x89, 0xd3, 0x50)
PORT_FN(chdir, chdir_in, 0, 0, 0, 0x51, 0x52, 0x50, 0xe8, 0x27)
