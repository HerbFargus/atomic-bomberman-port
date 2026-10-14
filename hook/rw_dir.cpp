// bmport -- stage 2.1f: the runtime's directory reading: opendir/readdir/closedir and _dos_findfirst/
// next/close, over FindFirstFileA/FindNextFileA.
//
// A DIR (malloc'd, 0x121 bytes) and a find_t share their layout:
//
//   +0x00 the find handle   +0x04 the attribute mask   +0x15 the entry's attributes   +0x16 DOS time
//   +0x18 DOS date   +0x1a size   +0x1e name (0xff, NUL at +0x11d)   +0x120 DIR's state: 1 an entry is
//   waiting (the one opendir found), 0 read on, 2 closed
//
// A find result whose attributes miss the mask is skipped (no attributes count as 0x80, normal). opendir
// on a directory (a path ending in \ / or ., or one the first find says is a directory) finds "path\*.*"
// instead -- unless the path holds a * or ?.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
typedef uint32_t(__stdcall* FindFirstFileA_f)(const char*, void*);
typedef int(__stdcall* FindNextFileA_f)(uint32_t, void*);
typedef int(__stdcall* FindClose_f)(uint32_t);
typedef int(__stdcall* FileTime2_f)(const void*, void*);
typedef int(__stdcall* FileTimeToDosDateTime_f)(const void*, uint16_t*, uint16_t*);
typedef int(__stdcall* DosDateTimeToFileTime_f)(uint32_t, uint32_t, void*);
typedef uint32_t(__stdcall* GetLastError_f)();
#define WIN(name, type) ((type)game::name##_addr)

inline uint32_t set_errno_nt() { return watcall(game::__set_errno_nt_addr); }
inline uint32_t set_errno_dos(uint32_t e) { return watcall(game::__set_errno_dos_addr, e); }
inline uint32_t find_next_with_attr(uint32_t h, uint32_t mask, uint8_t* fd) {
    return watcall(game::__NTFindNextFileWithAttr_addr, h, mask, u(fd));
}
inline void get_nt_dir_info(uint8_t* dir, const uint8_t* fd) { watcall(game::__GetNTDirInfo_addr, u(dir), u(fd)); }

uint32_t is_dir_path_(const char* p) {
    if (!*p) return 0;
    while (p[1]) p++;
    return *p == '\\' || *p == '/' || *p == '.';
}
// the first entry matching the mask into dir (0 and errno when there's none)
uint8_t* find_first_(const char* path, uint32_t mask, uint8_t* dir) {
    uint8_t fd[0x140];
    uint32_t h = WIN(FindFirstFileA, FindFirstFileA_f)(path, fd);
    if (h == 0xffffffff) { set_errno_nt(); return 0; }
    if (!find_next_with_attr(h, mask, fd)) { set_errno_dos(2); return 0; }   // (the handle stays open)
    *(uint32_t*)dir = h;
    *(uint32_t*)(dir + 4) = mask;
    get_nt_dir_info(dir, fd);
    dir[0x120] = 1;
    return dir;
}
uint8_t* opendir_mask_(const char* path, uint32_t mask) {
    uint8_t* dir = (uint8_t*)watcall(game::malloc_addr, 0x121);
    *(uint32_t*)dir = 0;
    dir[0x15] = 0x10;
    if (!watcall(game::__opendir_is_dir_path_addr, u(path))) {
        if (!watcall(game::__opendir_find_first_addr, u(path), mask, u(dir))) {
            watcall(game::free_addr, u(dir));
            return 0;
        }
    } else dir[0x15] = 0x10;
    if (!(dir[0x15] & 0x10)) return dir;
    char buf[0x10c];
    for (int32_t i = 0; i < 0x104; i++) {
        char c = path[i];
        buf[i] = c;
        if (!c) {
            if (i && buf[i - 1] != '\\' && buf[i - 1] != '/') buf[i++] = '\\';
            memcpy(buf + i, (const void*)0x45af24, 4);   // "*.*"
            if (*(uint32_t*)dir) WIN(FindClose, FindClose_f)(*(uint32_t*)dir);
            if (!watcall(game::__opendir_find_first_addr, u(buf), mask, u(dir))) {
                watcall(game::free_addr, u(dir));
                return 0;
            }
            return dir;
        }
        if (c == '*' || c == '?') return dir;
    }
    return dir;
}
uint8_t* readdir_(uint8_t* dir) {
    if (!dir) return 0;
    if (dir[0x120]) { dir[0x120] = 0; return dir; }
    uint8_t fd[0x140];
    if (!WIN(FindNextFileA, FindNextFileA_f)(*(uint32_t*)dir, fd)) {
        uint32_t e = WIN(GetLastError, GetLastError_f)();
        if (e != 0x12) set_errno_dos(e);
        return 0;
    }
    if (!find_next_with_attr(*(uint32_t*)dir, *(uint32_t*)(dir + 4), fd)) { set_errno_dos(0x12); return 0; }
    get_nt_dir_info(dir, fd);
    return dir;
}
uint32_t closedir_(uint8_t* dir) {
    if (!dir || dir[0x120] > 1) return set_errno_dos(6);
    if (!WIN(FindClose, FindClose_f)(*(uint32_t*)dir)) return set_errno_nt();
    dir[0x120] = 2;
    watcall(game::free_addr, u(dir));
    return 0;
}
// a find result into the record: DOS date and time (local), attributes, size, name
uint32_t get_nt_dir_info_(uint8_t* dir, const uint8_t* fd) {   // (EAX left as strncpy's: the name)
    watcall(game::__MakeDOSDT_addr, u(fd + 0x14), u(dir + 0x18), u(dir + 0x16));
    dir[0x15] = fd[0];
    *(uint32_t*)(dir + 0x1a) = *(const uint32_t*)(fd + 0x20);
    uint32_t r = watcall(game::strncpy_addr, u(dir + 0x1e), u(fd + 0x2c), 0xff);
    dir[0x11d] = 0;
    return r;
}
uint32_t nt_find_next_with_attr_(uint32_t h, uint32_t mask, uint32_t* fd) {
    for (;;) {
        if (!*fd) *fd = 0x80;
        if (*fd & mask) return 1;
        if (!WIN(FindNextFileA, FindNextFileA_f)(h, fd)) return 0;
    }
}
uint32_t make_dos_dt_(const void* ft, uint16_t* date, uint16_t* time) {
    uint8_t local[8];
    WIN(FileTimeToLocalFileTime, FileTime2_f)(ft, local);
    return (uint32_t)WIN(FileTimeToDosDateTime, FileTimeToDosDateTime_f)(local, date, time);
}
// (an invalid date leaves the local time unset, and the original converts whatever its stack held)
uint32_t from_dos_dt_(uint32_t date, uint32_t time, void* ft) {
    uint8_t local[8];
    WIN(DosDateTimeToFileTime, DosDateTimeToFileTime_f)(date & 0xffff, time & 0xffff, local);
    return (uint32_t)WIN(LocalFileTimeToFileTime, FileTime2_f)(local, ft);
}
uint32_t dos_findfirst_(const char* path, uint32_t attr, uint8_t* find) {
    uint8_t fd[0x140];
    uint32_t h = WIN(FindFirstFileA, FindFirstFileA_f)(path, fd);
    if (h == 0xffffffff) {
        *(uint32_t*)find = h;
        return set_errno_nt();
    }
    if (!attr) attr = 0xffffffe7;
    if (!find_next_with_attr(h, attr, fd)) {
        *(uint32_t*)find = 0xffffffff;
        WIN(FindClose, FindClose_f)(h);
        return set_errno_dos(2);
    }
    *(uint32_t*)find = h;
    *(uint32_t*)(find + 4) = attr;
    get_nt_dir_info(find, fd);
    return 0;
}
uint32_t dos_findnext_(uint8_t* find) {
    uint8_t fd[0x140];
    if (!WIN(FindNextFileA, FindNextFileA_f)(*(uint32_t*)find, fd)) return set_errno_nt();
    if (!find_next_with_attr(*(uint32_t*)find, *(uint32_t*)(find + 4), fd)) return set_errno_nt();
    get_nt_dir_info(find, fd);
    return 0;
}
uint32_t dos_findclose_(uint8_t* find) {
    uint32_t h = *(uint32_t*)find;
    if (h != 0xffffffff && !WIN(FindClose, FindClose_f)(h)) return set_errno_nt();
    return 0;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(is_dir_path) { return is_dir_path_((const char*)a.eax); }
ADAPTER(find_first) { return u(find_first_((const char*)a.eax, a.edx, (uint8_t*)a.ebx)); }
ADAPTER(opendir_mask) { return u(opendir_mask_((const char*)a.eax, a.edx)); }
ADAPTER(opendir) { return watcall(game::__opendir_addr, a.eax, 0xfffffff7); }
ADAPTER(readdir) { return u(readdir_((uint8_t*)a.eax)); }
ADAPTER(closedir) { return closedir_((uint8_t*)a.eax); }
ADAPTER(dir_info) { return get_nt_dir_info_((uint8_t*)a.eax, (const uint8_t*)a.edx); }
ADAPTER(find_next_attr) { return nt_find_next_with_attr_(a.eax, a.edx, (uint32_t*)a.ebx); }
ADAPTER(make_dos_dt) { return make_dos_dt_((const void*)a.eax, (uint16_t*)a.edx, (uint16_t*)a.ebx); }
ADAPTER(from_dos_dt) { return from_dos_dt_(a.eax, a.edx, (void*)a.ebx); }
ADAPTER(dos_findfirst) { return dos_findfirst_((const char*)a.eax, a.edx, (uint8_t*)a.ebx); }
ADAPTER(dos_findnext) { return dos_findnext_((uint8_t*)a.eax); }
ADAPTER(dos_findclose) { return dos_findclose_((uint8_t*)a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_record_ebx(const WatcomArgs& a, PortRegion* r, int max) {
    r[0] = {(void*)a.ebx, 0x121};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_record_eax(const WatcomArgs& a, PortRegion* r, int max) {
    if (!a.eax) return heap_footprint(a, r, max);
    r[0] = {(void*)a.eax, 0x121};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_find_t(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, 0x11e}; return 1; }
static int fp_find_t_ebx(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.ebx, 0x11e}; return 1; }
static int fp_fd(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.ebx, 0x140}; return 1; }
static int fp_dos_dt(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, 2}; r[1] = {(void*)a.ebx, 2}; return 2; }
static int fp_ft(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.ebx, 8}; return 1; }

PORT_FN(__opendir_is_dir_path, is_dir_path_in, 0, 0, 0, 0x80, 0x38, 0x00, 0x74, 0x25)
PORT_FN(__opendir_find_first, find_first_in, 0, fp_record_ebx, 0, 0x51, 0x56, 0x57, 0x81, 0xec)
PORT_FN(__opendir, opendir_mask_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(opendir, opendir_in, 0, fp_heap, 0, 0x52, 0xba, 0xf7, 0xff, 0xff)
PORT_FN(readdir, readdir_in, 0, fp_record_eax, 0, 0x53, 0x51, 0x52, 0x56, 0x81)
PORT_FN(closedir, closedir_in, 0, fp_record_eax, 0, 0x53, 0x51, 0x52, 0x89, 0xc3)
PORT_FN(__GetNTDirInfo, dir_info_in, 0, fp_find_t, 0, 0x53, 0x51, 0x56, 0x89, 0xc1)
PORT_FN(__NTFindNextFileWithAttr, find_next_attr_in, 0, fp_fd, 0, 0x51, 0x56, 0x57, 0x89, 0xc6)
PORT_FN(__MakeDOSDT, make_dos_dt_in, 0, fp_dos_dt, 0, 0x51, 0x56, 0x83, 0xec, 0x08)
PORT_FN(__FromDOSDT, from_dos_dt_in, 0, fp_ft, 0, 0x51, 0x83, 0xec, 0x08, 0x89)
PORT_FN(_dos_findfirst, dos_findfirst_in, 0, fp_find_t_ebx, 0, 0x51, 0x56, 0x57, 0x81, 0xec)
PORT_FN(_dos_findnext, dos_findnext_in, 0, fp_find_t, 0, 0x53, 0x51, 0x52, 0x56, 0x81)
PORT_FN(_dos_findclose, dos_findclose_in, 0, 0, 0, 0x51, 0x52, 0x8b, 0x10, 0x83)
