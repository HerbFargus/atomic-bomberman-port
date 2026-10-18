// bmport -- the Linux build's <windows.h> (stage 2.8d): the part of the Win32 API the port's own host code uses
// (bmport.cpp, display.cpp, input.cpp, audio.cpp, session.cpp, osreplay.cpp, net.cpp, port.cpp, standalone.cpp) and
// the types the rewrites name, so those files compile unchanged on Linux. hook/build_linux.sh puts hook/linux first
// on the include path; the Windows builds never see this directory.
//
// It is NOT a second platform API: what the game itself calls goes through plat.h's shims (its import table points at
// them), and where this header and plat.h cover the same function, this one IS plat's (`using plat::CreateFileA`), so
// the host code and the game share one file table, one last error, one VirtualAlloc. The rest (threads, events,
// locks, the ini reader, memory protection, clocks) is implemented in hook/linux/win32.cpp over POSIX and C++.
// Types are plat's where plat has them (DWORD = uint32_t, LONG = int32_t: i386 Linux's `long` is 32 bits too).
#pragma once
#if defined(_WIN32)
#error "hook/linux/windows.h is for the Linux build"
#endif
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <alloca.h>
#include <pthread.h>
#include "../plat.h"

// ---- MSVC's keywords, as GCC (i386) spells them ----------------------------------------------------------------
#define __stdcall __attribute__((stdcall))
#ifndef __cdecl
#define __cdecl __attribute__((cdecl))
#endif
#define __fastcall __attribute__((fastcall))
#define WINAPI __stdcall
#define CALLBACK __stdcall
#define APIENTRY            // OpenGL's convention (display.cpp's GL pointers): cdecl on Linux, unlike Win32's stdcall
#define NTAPI __stdcall
#define STDMETHODCALLTYPE __stdcall
#define STDAPI extern "C" HRESULT __stdcall
#define __declspec(x) BMPORT_DECLSPEC_##x
#define BMPORT_DECLSPEC_naked __attribute__((naked))
#define BMPORT_DECLSPEC_noinline __attribute__((noinline))
#define BMPORT_DECLSPEC_noreturn __attribute__((noreturn))
#define BMPORT_DECLSPEC_thread __thread
#define BMPORT_DECLSPEC_selectany __attribute__((weak))
#define BMPORT_DECLSPEC_dllexport __attribute__((visibility("default")))
#define FAR
#define NEAR
#define CONST const
#define VOID void
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define MAX_PATH 260
#define INFINITE 0xffffffffu

// ---- the MSVC runtime's names ------------------------------------------------------------------------------------
// _snprintf: as MSVC's -- -1 when the text doesn't fit (the buffer then holds as much as fits; MSVC leaves it
// unterminated, the callers here terminate it themselves)
static inline int _vsnprintf(char* b, size_t n, const char* f, va_list ap) {
    const int r = vsnprintf(b, n, f, ap);
    return r < 0 || (size_t)r >= n ? -1 : r;
}
static inline int _snprintf(char* b, size_t n, const char* f, ...) __attribute__((format(printf, 3, 4)));
static inline int _snprintf(char* b, size_t n, const char* f, ...) {
    va_list ap;
    va_start(ap, f);
    const int r = _vsnprintf(b, n, f, ap);
    va_end(ap);
    return r;
}
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define _strdup strdup
#define _alloca alloca

// ---- types ---------------------------------------------------------------------------------------------------------
using plat::DWORD;
using plat::BOOL;
using plat::LONG;
using plat::WORD;
using plat::UINT;
using plat::SIZE_T;
using plat::HANDLE;
using plat::HGLOBAL;
using plat::LPCSTR;
using plat::SHORT;
using plat::ATOM;
using plat::HWND;
using plat::HINSTANCE;
using plat::HMENU;
using plat::HCURSOR;
using plat::HICON;
using plat::HHOOK;
using plat::HGDIOBJ;
using plat::LRESULT;
using plat::WPARAM;
using plat::LPARAM;
using plat::WNDPROC;
using plat::HOOKPROC;
using plat::DWORD_PTR;
using plat::MMRESULT;
typedef uint8_t BYTE;
typedef int32_t INT;
typedef uint16_t USHORT;
typedef uint32_t ULONG;
typedef char CHAR;
typedef uint16_t WCHAR;
typedef int64_t LONGLONG;
typedef uint64_t ULONGLONG;
typedef uintptr_t ULONG_PTR, UINT_PTR;
typedef intptr_t LONG_PTR, INT_PTR;
typedef int32_t HRESULT;
typedef void* PVOID;
typedef void* LPVOID;
typedef const void* LPCVOID;
typedef char* LPSTR;
typedef char* LPCH;
typedef BYTE* LPBYTE;
typedef DWORD* LPDWORD;
typedef LONG* LPLONG;
typedef BOOL* LPBOOL;
typedef WORD* LPWORD;
typedef HINSTANCE HMODULE;
typedef void* HDC;
typedef void* HBRUSH;
typedef void* HPALETTE;
typedef void* HRGN;
typedef union _LARGE_INTEGER {
    struct { DWORD LowPart; LONG HighPart; };
    LONGLONG QuadPart;
} LARGE_INTEGER;
typedef plat::RECT RECT;
typedef RECT* LPRECT;
typedef plat::POINT POINT;
typedef POINT* LPPOINT;
typedef plat::MSG MSG;
typedef MSG* LPMSG;
typedef plat::WNDCLASSA WNDCLASSA;
typedef plat::CREATESTRUCTA CREATESTRUCTA;
typedef plat::FILETIME FILETIME;
typedef FILETIME* LPFILETIME;
typedef plat::SYSTEMTIME SYSTEMTIME;
typedef SYSTEMTIME* LPSYSTEMTIME;
typedef plat::WIN32_FIND_DATAA WIN32_FIND_DATAA;
typedef WIN32_FIND_DATAA* LPWIN32_FIND_DATAA;
typedef plat::TIME_ZONE_INFORMATION TIME_ZONE_INFORMATION;
typedef plat::OSVERSIONINFOA OSVERSIONINFOA;
typedef struct _SECURITY_ATTRIBUTES { DWORD nLength; LPVOID lpSecurityDescriptor; BOOL bInheritHandle; } SECURITY_ATTRIBUTES,
    *LPSECURITY_ATTRIBUTES;
typedef struct tagPALETTEENTRY { BYTE peRed, peGreen, peBlue, peFlags; } PALETTEENTRY, *LPPALETTEENTRY;
static_assert(sizeof(PALETTEENTRY) == 4, "PALETTEENTRY");
typedef struct _CPINFO { UINT MaxCharSize; BYTE DefaultChar[2]; BYTE LeadByte[12]; } CPINFO, *LPCPINFO;
typedef DWORD(WINAPI* LPTHREAD_START_ROUTINE)(LPVOID);

// ---- COM: GUIDs and IUnknown ----------------------------------------------------------------------------------------
typedef struct _GUID {
    uint32_t Data1;
    uint16_t Data2, Data3;
    uint8_t Data4[8];
} GUID;
typedef GUID IID, CLSID;
typedef const GUID& REFGUID;
typedef const IID& REFIID;
typedef const CLSID& REFCLSID;
typedef const GUID* LPCGUID;
typedef GUID* LPGUID;
inline bool operator==(const GUID& a, const GUID& b) { return !memcmp(&a, &b, sizeof a); }
inline bool operator!=(const GUID& a, const GUID& b) { return !(a == b); }
// (GCC's i386 C++ ABI: a class of pure virtual __stdcall methods has COM's layout -- the vtable pointer first, the
// methods in declaration order, `this` pushed as the first argument -- as MinGW's headers rely on)
struct IUnknown {
    virtual HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) = 0;
    virtual ULONG STDMETHODCALLTYPE AddRef() = 0;
    virtual ULONG STDMETHODCALLTYPE Release() = 0;
};
typedef IUnknown* LPUNKNOWN;
#define S_OK ((HRESULT)0)
#define S_FALSE ((HRESULT)1)
#define E_NOINTERFACE ((HRESULT)0x80004002)
#define E_NOTIMPL ((HRESULT)0x80004001)
#define E_FAIL ((HRESULT)0x80004005)
#define E_INVALIDARG ((HRESULT)0x80070057)
#define E_OUTOFMEMORY ((HRESULT)0x8007000E)
#define CLASS_E_NOAGGREGATION ((HRESULT)0x80040110)
#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#define FAILED(hr) (((HRESULT)(hr)) < 0)
#define MAKE_HRESULT(sev, fac, code) ((HRESULT)(((unsigned long)(sev) << 31) | ((unsigned long)(fac) << 16) | ((unsigned long)(code))))

// ---- the PE image (bmport.cpp's import patching, standalone.cpp's loader) ------------------------------------------
#define IMAGE_DOS_SIGNATURE 0x5A4D
#define IMAGE_NT_SIGNATURE 0x00004550
#define IMAGE_NUMBEROF_DIRECTORY_ENTRIES 16
#define IMAGE_DIRECTORY_ENTRY_IMPORT 1
#define IMAGE_SCN_CNT_UNINITIALIZED_DATA 0x00000080
#define IMAGE_ORDINAL_FLAG32 0x80000000u
#define IMAGE_SNAP_BY_ORDINAL(o) (((o) & IMAGE_ORDINAL_FLAG32) != 0)
#define IMAGE_ORDINAL(o) ((o) & 0xffff)
#pragma pack(push, 2)
typedef struct _IMAGE_DOS_HEADER {
    WORD e_magic, e_cblp, e_cp, e_crlc, e_cparhdr, e_minalloc, e_maxalloc, e_ss, e_sp, e_csum, e_ip, e_cs, e_lfarlc,
        e_ovno, e_res[4], e_oemid, e_oeminfo, e_res2[10];
    LONG e_lfanew;
} IMAGE_DOS_HEADER;
#pragma pack(pop)
typedef struct _IMAGE_FILE_HEADER {
    WORD Machine, NumberOfSections;
    DWORD TimeDateStamp, PointerToSymbolTable, NumberOfSymbols;
    WORD SizeOfOptionalHeader, Characteristics;
} IMAGE_FILE_HEADER;
typedef struct _IMAGE_DATA_DIRECTORY { DWORD VirtualAddress, Size; } IMAGE_DATA_DIRECTORY;
typedef struct _IMAGE_OPTIONAL_HEADER {
    WORD Magic;
    BYTE MajorLinkerVersion, MinorLinkerVersion;
    DWORD SizeOfCode, SizeOfInitializedData, SizeOfUninitializedData, AddressOfEntryPoint, BaseOfCode, BaseOfData,
        ImageBase, SectionAlignment, FileAlignment;
    WORD MajorOperatingSystemVersion, MinorOperatingSystemVersion, MajorImageVersion, MinorImageVersion,
        MajorSubsystemVersion, MinorSubsystemVersion;
    DWORD Win32VersionValue, SizeOfImage, SizeOfHeaders, CheckSum;
    WORD Subsystem, DllCharacteristics;
    DWORD SizeOfStackReserve, SizeOfStackCommit, SizeOfHeapReserve, SizeOfHeapCommit, LoaderFlags, NumberOfRvaAndSizes;
    IMAGE_DATA_DIRECTORY DataDirectory[IMAGE_NUMBEROF_DIRECTORY_ENTRIES];
} IMAGE_OPTIONAL_HEADER;
typedef struct _IMAGE_NT_HEADERS {
    DWORD Signature;
    IMAGE_FILE_HEADER FileHeader;
    IMAGE_OPTIONAL_HEADER OptionalHeader;
} IMAGE_NT_HEADERS;
typedef struct _IMAGE_SECTION_HEADER {
    BYTE Name[8];
    union { DWORD PhysicalAddress, VirtualSize; } Misc;
    DWORD VirtualAddress, SizeOfRawData, PointerToRawData, PointerToRelocations, PointerToLinenumbers;
    WORD NumberOfRelocations, NumberOfLinenumbers;
    DWORD Characteristics;
} IMAGE_SECTION_HEADER;
#define IMAGE_FIRST_SECTION(nt)                                                                                        \
    ((IMAGE_SECTION_HEADER*)((uint8_t*)&(nt)->OptionalHeader + (nt)->FileHeader.SizeOfOptionalHeader))
typedef struct _IMAGE_IMPORT_DESCRIPTOR {
    union { DWORD Characteristics, OriginalFirstThunk; };
    DWORD TimeDateStamp, ForwarderChain, Name, FirstThunk;
} IMAGE_IMPORT_DESCRIPTOR;
typedef struct _IMAGE_THUNK_DATA {
    union { DWORD ForwarderString, Function, Ordinal, AddressOfData; } u1;
} IMAGE_THUNK_DATA;
typedef struct _IMAGE_IMPORT_BY_NAME { WORD Hint; char Name[1]; } IMAGE_IMPORT_BY_NAME;
static_assert(sizeof(IMAGE_DOS_HEADER) == 64, "IMAGE_DOS_HEADER");
static_assert(sizeof(IMAGE_NT_HEADERS) == 248, "IMAGE_NT_HEADERS");
static_assert(sizeof(IMAGE_SECTION_HEADER) == 40, "IMAGE_SECTION_HEADER");

// ---- values -------------------------------------------------------------------------------------------------------
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define INVALID_SET_FILE_POINTER ((DWORD)-1)
#define FILE_ATTRIBUTE_READONLY 0x01
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define FILE_ATTRIBUTE_ARCHIVE 0x20
#define FILE_ATTRIBUTE_NORMAL 0x80
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define FILE_SHARE_DELETE 4
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define TRUNCATE_EXISTING 5
#define FILE_BEGIN 0
#define FILE_CURRENT 1
#define FILE_END 2
#define FILE_TYPE_UNKNOWN 0
#define FILE_TYPE_DISK 1
#define FILE_TYPE_CHAR 2
#define FILE_TYPE_PIPE 3
#define STD_INPUT_HANDLE ((DWORD)-10)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define STD_ERROR_HANDLE ((DWORD)-12)
#define MEM_COMMIT 0x1000
#define MEM_RESERVE 0x2000
#define MEM_DECOMMIT 0x4000
#define MEM_RELEASE 0x8000
#define MEM_FREE 0x10000
#define MEM_TOP_DOWN 0x100000
#define PAGE_NOACCESS 0x01
#define PAGE_READONLY 0x02
#define PAGE_READWRITE 0x04
#define PAGE_EXECUTE 0x10
#define PAGE_EXECUTE_READ 0x20
#define PAGE_EXECUTE_READWRITE 0x40
#define GMEM_FIXED 0
#define GMEM_MOVEABLE 2
#define GMEM_ZEROINIT 0x40
#define ERROR_SUCCESS 0
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_PATH_NOT_FOUND 3
#define ERROR_ACCESS_DENIED 5
#define ERROR_INVALID_HANDLE 6
#define ERROR_NOT_ENOUGH_MEMORY 8
#define ERROR_NO_MORE_FILES 18
#define ERROR_FILE_EXISTS 80
#define ERROR_INVALID_PARAMETER 87
#define ERROR_ALREADY_EXISTS 183
#define ERROR_ENVVAR_NOT_FOUND 203
#define ERROR_HOOK_NEEDS_HMOD 1428
#define WAIT_OBJECT_0 0
#define WAIT_TIMEOUT 258
#define WAIT_FAILED ((DWORD)0xffffffff)
#define MB_OK 0x0
#define MB_OKCANCEL 0x1
#define MB_YESNO 0x4
#define MB_ICONHAND 0x10
#define MB_ICONERROR 0x10
#define MB_ICONQUESTION 0x20
#define MB_ICONEXCLAMATION 0x30
#define MB_ICONWARNING 0x30
#define MB_ICONINFORMATION 0x40
#define MB_SETFOREGROUND 0x10000
#define MB_TOPMOST 0x40000
#define IDOK 1
#define IDCANCEL 2
#define IDYES 6
#define IDNO 7
#define SW_SHOWDEFAULT 10
#define CP_ACP 0
#define CP_OEMCP 1
#define TIMER_ALL_ACCESS 0x1F0003

// ---- files and directories: the platform API's own (one handle table, one last error with the game) -----------------
using plat::CreateFileA;
using plat::ReadFile;
using plat::WriteFile;
using plat::SetFilePointer;
using plat::GetFileType;
using plat::DeleteFileA;
using plat::GetFileAttributesA;
using plat::SetCurrentDirectoryA;
using plat::FindFirstFileA;
using plat::FindNextFileA;
using plat::FindClose;
using plat::GetStdHandle;
using plat::SetStdHandle;
using plat::GetLastError;
using plat::SetLastError;
using plat::Sleep;
using plat::ExitProcess;
using plat::GetLocalTime;
using plat::GetCurrentProcessId;
using plat::VirtualAlloc;
using plat::VirtualFree;
using plat::GlobalAlloc;
using plat::GlobalFree;
using plat::MessageBoxA;
// CloseHandle: the platform API's handles, and this header's threads and events
BOOL WINAPI CloseHandle(HANDLE h);
BOOL WINAPI CreateDirectoryA(LPCSTR name, LPSECURITY_ATTRIBUTES sa);
BOOL WINAPI CopyFileA(LPCSTR from, LPCSTR to, BOOL fail_if_exists);
DWORD WINAPI GetFullPathNameA(LPCSTR name, DWORD size, LPSTR out, LPSTR* file_part);
DWORD WINAPI GetTempPathA(DWORD size, LPSTR out);
DWORD WINAPI GetModuleFileNameA(HMODULE module, LPSTR out, DWORD size);   // this program (/proc/self/exe)

// ---- the process and its environment ------------------------------------------------------------------------------
DWORD WINAPI GetEnvironmentVariableA(LPCSTR name, LPSTR out, DWORD size);
BOOL WINAPI SetEnvironmentVariableA(LPCSTR name, LPCSTR value);
LPCH WINAPI GetEnvironmentStrings();        // a Windows-style block (NAME=value\0...\0\0) of the environment
DWORD WINAPI GetCurrentThreadId();          // the kernel's thread id
// the code page: single-byte, no lead bytes (what Windows says of an English OEM code page)
static inline BOOL GetCPInfo(UINT, LPCPINFO ci) {
    memset(ci, 0, sizeof *ci);
    ci->MaxCharSize = 1;
    ci->DefaultChar[0] = '?';
    return TRUE;
}
HANDLE WINAPI GetCurrentProcess();
// exceptions: RaiseException raises the signal the fault would (an access violation: SIGSEGV)
#define EXCEPTION_ACCESS_VIOLATION 0xC0000005u
#define EXCEPTION_BREAKPOINT 0x80000003u
#define EXCEPTION_ILLEGAL_INSTRUCTION 0xC000001Du
#define EXCEPTION_INT_DIVIDE_BY_ZERO 0xC0000094u
#define EXCEPTION_FLT_INVALID_OPERATION 0xC0000090u
void WINAPI RaiseException(DWORD code, DWORD flags, DWORD nargs, const ULONG_PTR* args);
BOOL WINAPI FlushInstructionCache(HANDLE process, LPCVOID at, SIZE_T size);   // (x86: nothing to do)

// ---- memory protection --------------------------------------------------------------------------------------------
typedef struct _MEMORY_BASIC_INFORMATION {
    PVOID BaseAddress, AllocationBase;
    DWORD AllocationProtect;
    SIZE_T RegionSize;
    DWORD State, Protect, Type;
} MEMORY_BASIC_INFORMATION;
BOOL WINAPI VirtualProtect(LPVOID at, SIZE_T size, DWORD protect, LPDWORD old);
// (from /proc/self/maps: State = MEM_COMMIT for an accessible run, MEM_RESERVE for PROT_NONE, MEM_FREE outside)
SIZE_T WINAPI VirtualQuery(LPCVOID at, MEMORY_BASIC_INFORMATION* out, SIZE_T size);

// ---- clocks -----------------------------------------------------------------------------------------------------------
DWORD WINAPI GetTickCount();                // CLOCK_MONOTONIC, ms
ULONGLONG WINAPI GetTickCount64();
BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER* t);       // CLOCK_MONOTONIC, ns
BOOL WINAPI QueryPerformanceFrequency(LARGE_INTEGER* f);     // 1e9
static inline void YieldProcessor() { __asm__ volatile("pause"); }

// ---- threads, events, locks -----------------------------------------------------------------------------------------
// Threads start with the x87 control word Windows gives a new thread (0x27f), not Linux's (0x37f).
HANDLE WINAPI CreateThread(LPSECURITY_ATTRIBUTES sa, SIZE_T stack, LPTHREAD_START_ROUTINE fn, LPVOID arg, DWORD flags,
                           LPDWORD tid);
HANDLE WINAPI CreateEventA(LPSECURITY_ATTRIBUTES sa, BOOL manual_reset, BOOL initial, LPCSTR name);
BOOL WINAPI SetEvent(HANDLE e);
BOOL WINAPI ResetEvent(HANDLE e);
DWORD WINAPI WaitForSingleObject(HANDLE h, DWORD ms);         // an event, or a thread (its end)
// A waitable timer: CreateWaitableTimerExW gives none here (bmport.cpp falls back to Sleep, as on old Windows)
static inline HANDLE CreateWaitableTimerExW(void*, const void*, DWORD, DWORD) { return 0; }
static inline BOOL SetWaitableTimer(HANDLE, const LARGE_INTEGER*, LONG, void*, void*, BOOL) { return FALSE; }

typedef struct _CRITICAL_SECTION { pthread_mutex_t m; } CRITICAL_SECTION, *LPCRITICAL_SECTION;
void WINAPI InitializeCriticalSection(CRITICAL_SECTION* cs);      // recursive, as Windows'
void WINAPI DeleteCriticalSection(CRITICAL_SECTION* cs);
void WINAPI EnterCriticalSection(CRITICAL_SECTION* cs);
void WINAPI LeaveCriticalSection(CRITICAL_SECTION* cs);
// SRW locks: exclusive and shared both take the one mutex (display.cpp's only reader is the render thread)
typedef struct _SRWLOCK { pthread_mutex_t m; } SRWLOCK;
#define SRWLOCK_INIT {PTHREAD_MUTEX_INITIALIZER}
typedef struct _CONDITION_VARIABLE { pthread_cond_t c; } CONDITION_VARIABLE;
#define CONDITION_VARIABLE_INIT {PTHREAD_COND_INITIALIZER}
static inline void AcquireSRWLockExclusive(SRWLOCK* l) { pthread_mutex_lock(&l->m); }
static inline void ReleaseSRWLockExclusive(SRWLOCK* l) { pthread_mutex_unlock(&l->m); }
static inline void AcquireSRWLockShared(SRWLOCK* l) { pthread_mutex_lock(&l->m); }
static inline void ReleaseSRWLockShared(SRWLOCK* l) { pthread_mutex_unlock(&l->m); }
BOOL WINAPI SleepConditionVariableSRW(CONDITION_VARIABLE* cv, SRWLOCK* l, DWORD ms, ULONG flags);
static inline void WakeAllConditionVariable(CONDITION_VARIABLE* cv) { pthread_cond_broadcast(&cv->c); }
static inline void WakeConditionVariable(CONDITION_VARIABLE* cv) { pthread_cond_signal(&cv->c); }

static inline LONG InterlockedIncrement(volatile LONG* p) { return __sync_add_and_fetch(p, 1); }
static inline LONG InterlockedDecrement(volatile LONG* p) { return __sync_sub_and_fetch(p, 1); }
static inline LONG InterlockedExchange(volatile LONG* p, LONG v) { return __sync_lock_test_and_set(p, v); }
static inline LONG InterlockedCompareExchange(volatile LONG* p, LONG v, LONG cmp) {
    return __sync_val_compare_and_swap(p, cmp, v);
}
static inline LONG InterlockedExchangeAdd(volatile LONG* p, LONG v) { return __sync_fetch_and_add(p, v); }

// ---- bmport.ini: GetPrivateProfileString / Int, the Win32 rules (case-insensitive sections and keys, the first match,
// values trimmed, ';' comment lines). The file is found case-insensitively, as the platform API finds the game's. -----
DWORD WINAPI GetPrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR fallback, LPSTR out, DWORD size, LPCSTR file);
UINT WINAPI GetPrivateProfileIntA(LPCSTR section, LPCSTR key, INT fallback, LPCSTR file);
BOOL WINAPI WritePrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR value, LPCSTR file);

// ---- the multimedia API's types (plat's) ------------------------------------------------------------------------------
using plat::TIMECAPS;
using plat::JOYCAPSA;
using plat::JOYINFOEX;
typedef plat::TIMECALLBACK TIMECALLBACK;
typedef TIMECALLBACK LPTIMECALLBACK;
typedef JOYCAPSA* LPJOYCAPSA;
typedef JOYINFOEX* LPJOYINFOEX;
#define TIMERR_NOERROR 0
#define TIME_ONESHOT 0
#define TIME_PERIODIC 1
#define JOYERR_NOERROR 0
#define JOYERR_PARMS 165
#define JOYERR_UNPLUGGED 167
#define JOY_RETURNX 1
#define JOY_RETURNY 2
#define JOY_RETURNBUTTONS 0x80
using plat::timeGetTime;
using plat::timeBeginPeriod;
using plat::timeEndPeriod;

// ---- WAVEFORMATEX (mmreg.h) ---------------------------------------------------------------------------------------------
#pragma pack(push, 1)
typedef struct tWAVEFORMATEX {
    WORD wFormatTag, nChannels;
    DWORD nSamplesPerSec, nAvgBytesPerSec;
    WORD nBlockAlign, wBitsPerSample, cbSize;
} WAVEFORMATEX, *LPWAVEFORMATEX;
#pragma pack(pop)
typedef const WAVEFORMATEX* LPCWAVEFORMATEX;
static_assert(sizeof(WAVEFORMATEX) == 18, "WAVEFORMATEX");
#define WAVE_FORMAT_PCM 1
