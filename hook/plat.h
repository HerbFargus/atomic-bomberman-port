// bmport -- the platform API (stage 2.8b): the OS calls the rewrites make, written portably.
//
// Each shim is the Win32 function itself -- same signature, __stdcall, Win32 types and values, results,
// last-error codes and handle behaviour as far as the game can tell -- so BM95.EXE's import table can point
// straight at it, the rewrites stay exactly as checked, and the Linux build compiles the same code.
//
// Two layers:
//   plat::os    the OS primitives (#ifdef _WIN32 / POSIX in plat_kernel32.cpp and plat_winmm.cpp): raw fd
//               files, stat, directory listing, the cwd, memory reserve/commit, the clock and the local time
//               offset, sleep, exit; the fine timer resolution, the timer thread's priority, SDL's presence.
//               Nothing Win32-shaped happens here.
//   plat::      the shims (shared code, the same on both OSes): handle tables, last error, CreateFileA's flags
//               and sharing, find handles and the DOS wildcards, path resolution, FILETIME / DOS date maths,
//               the time-zone struct, VirtualAlloc's regions, the mutex names; winmm's clock and periods, the
//               multimedia timer (std::thread), the joysticks over SDL2's game controllers.
//
// 2.8b1 is kernel32 (30 imports, see plat_kernel32.cpp). plat_install_kernel32() points BM95.EXE's kernel32
// imports at the shims; it must run before any other iat_patch of kernel32 (session.cpp, net.cpp and
// osreplay.cpp then wrap the shims as "the real" function).
// 2.8b2 is winmm (all 9 of the EXE's winmm imports, see plat_winmm.cpp); plat_install_winmm() likewise runs
// before session.cpp (timeGetTime), input.cpp (the joysticks) and port.cpp (timeSetEvent) wrap them.
// 2.8b3 is wsock32 (all 12 of the EXE's wsock32 imports, by ordinal, see plat_net.cpp): the game's IPX socket,
// carried over UDP. plat_install_wsock32() runs before net.cpp's session recorder and osreplay.cpp's shadow
// replay wrap them.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string>
#include <vector>

#if defined(_MSC_VER)
#define PLAT_API __stdcall
#elif defined(__i386__)
#define PLAT_API __attribute__((stdcall))
#else
#define PLAT_API
#endif

void plat_install_kernel32();      // (Windows hook DLL only) BM95.EXE's kernel32 imports -> plat::
void plat_install_winmm();         // (Windows hook DLL only) BM95.EXE's winmm imports -> plat::
void plat_install_wsock32();       // (Windows hook DLL only) BM95.EXE's wsock32 imports (by ordinal) -> plat::

#ifdef htons                       // (glibc may define it as a macro; plat:: has a function of that name)
#undef htons
#endif

struct _SDL_GameController;        // (SDL2's SDL_GameController)

namespace plat {

// ---- Win32 types, as the game sees them -------------------------------------------------------------
typedef uint32_t DWORD;
typedef int32_t BOOL;
typedef int32_t LONG;
typedef uint16_t WORD;
typedef uint32_t UINT;
typedef uint32_t SIZE_T;            // (i386: the game is 32-bit)
typedef void* HANDLE;
typedef void* HGLOBAL;
typedef const char* LPCSTR;

struct FILETIME { DWORD dwLowDateTime, dwHighDateTime; };
struct SYSTEMTIME { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; };
struct WIN32_FIND_DATAA {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow, dwReserved0, dwReserved1;
    char cFileName[260];
    char cAlternateFileName[14];
};
struct TIME_ZONE_INFORMATION {
    LONG Bias;
    uint16_t StandardName[32];      // (WCHAR: 16-bit on Windows; wchar_t is 32-bit on Linux)
    SYSTEMTIME StandardDate;
    LONG StandardBias;
    uint16_t DaylightName[32];
    SYSTEMTIME DaylightDate;
    LONG DaylightBias;
};
static_assert(sizeof(WIN32_FIND_DATAA) == 320, "WIN32_FIND_DATAA");
static_assert(sizeof(TIME_ZONE_INFORMATION) == 172, "TIME_ZONE_INFORMATION");
static_assert(sizeof(SYSTEMTIME) == 16, "SYSTEMTIME");

// ---- Win32 values (prefixed: windows.h defines the plain names as macros) -------------------------------
enum : DWORD {
    PLAT_ERROR_SUCCESS = 0, PLAT_ERROR_INVALID_FUNCTION = 1, PLAT_ERROR_FILE_NOT_FOUND = 2,
    PLAT_ERROR_PATH_NOT_FOUND = 3, PLAT_ERROR_ACCESS_DENIED = 5, PLAT_ERROR_INVALID_HANDLE = 6,
    PLAT_ERROR_NOT_ENOUGH_MEMORY = 8, PLAT_ERROR_NO_MORE_FILES = 18, PLAT_ERROR_SHARING_VIOLATION = 32,
    PLAT_ERROR_HANDLE_EOF = 38, PLAT_ERROR_FILE_EXISTS = 80, PLAT_ERROR_INVALID_PARAMETER = 87,
    PLAT_ERROR_DISK_FULL = 112, PLAT_ERROR_INVALID_NAME = 123, PLAT_ERROR_NEGATIVE_SEEK = 131,
    PLAT_ERROR_ALREADY_EXISTS = 183, PLAT_ERROR_DIRECTORY = 267, PLAT_ERROR_INVALID_ADDRESS = 487,
};
const uint32_t PLAT_INVALID_HANDLE = 0xffffffffu;   // INVALID_HANDLE_VALUE, INVALID_FILE_ATTRIBUTES,
                                                    // INVALID_SET_FILE_POINTER
enum : DWORD {
    PLAT_GENERIC_READ = 0x80000000u, PLAT_GENERIC_WRITE = 0x40000000u, PLAT_GENERIC_ALL = 0x10000000u,
    PLAT_FILE_SHARE_READ = 1, PLAT_FILE_SHARE_WRITE = 2, PLAT_FILE_SHARE_DELETE = 4,
    PLAT_CREATE_NEW = 1, PLAT_CREATE_ALWAYS = 2, PLAT_OPEN_EXISTING = 3, PLAT_OPEN_ALWAYS = 4,
    PLAT_TRUNCATE_EXISTING = 5,
    PLAT_FILE_ATTRIBUTE_READONLY = 1, PLAT_FILE_ATTRIBUTE_DIRECTORY = 0x10, PLAT_FILE_ATTRIBUTE_ARCHIVE = 0x20,
    PLAT_FILE_ATTRIBUTE_NORMAL = 0x80,
    PLAT_FILE_TYPE_UNKNOWN = 0, PLAT_FILE_TYPE_DISK = 1, PLAT_FILE_TYPE_CHAR = 2, PLAT_FILE_TYPE_PIPE = 3,
    PLAT_STD_INPUT_HANDLE = (DWORD)-10, PLAT_STD_OUTPUT_HANDLE = (DWORD)-11, PLAT_STD_ERROR_HANDLE = (DWORD)-12,
    PLAT_MEM_COMMIT = 0x1000, PLAT_MEM_RESERVE = 0x2000, PLAT_MEM_DECOMMIT = 0x4000, PLAT_MEM_RELEASE = 0x8000,
    PLAT_MEM_TOP_DOWN = 0x100000,
    PLAT_PAGE_NOACCESS = 1, PLAT_PAGE_READONLY = 2, PLAT_PAGE_READWRITE = 4, PLAT_PAGE_EXECUTE = 0x10,
    PLAT_PAGE_EXECUTE_READ = 0x20, PLAT_PAGE_EXECUTE_READWRITE = 0x40,
    PLAT_GMEM_MOVEABLE = 2, PLAT_GMEM_ZEROINIT = 0x40,
    PLAT_TIME_ZONE_ID_UNKNOWN = 0, PLAT_TIME_ZONE_ID_STANDARD = 1, PLAT_TIME_ZONE_ID_DAYLIGHT = 2,
};

// ---- the shims (kernel32) -----------------------------------------------------------------------------
// files
HANDLE PLAT_API CreateFileA(LPCSTR name, DWORD access, DWORD share, void* security, DWORD disposition,
                            DWORD flags_attrs, HANDLE template_file);
BOOL PLAT_API ReadFile(HANDLE h, void* buf, DWORD n, DWORD* got, void* overlapped);
BOOL PLAT_API WriteFile(HANDLE h, const void* buf, DWORD n, DWORD* put, void* overlapped);
DWORD PLAT_API SetFilePointer(HANDLE h, LONG distance, LONG* distance_high, DWORD method);
BOOL PLAT_API CloseHandle(HANDLE h);
DWORD PLAT_API GetFileType(HANDLE h);
BOOL PLAT_API DeleteFileA(LPCSTR name);
DWORD PLAT_API GetFileAttributesA(LPCSTR name);
BOOL PLAT_API SetCurrentDirectoryA(LPCSTR name);
// directories
HANDLE PLAT_API FindFirstFileA(LPCSTR pattern, WIN32_FIND_DATAA* fd);
BOOL PLAT_API FindNextFileA(HANDLE h, WIN32_FIND_DATAA* fd);
BOOL PLAT_API FindClose(HANDLE h);
// the console and the process
HANDLE PLAT_API GetStdHandle(DWORD which);
BOOL PLAT_API SetStdHandle(DWORD which, HANDLE h);
BOOL PLAT_API SetConsoleCtrlHandler(void* routine, BOOL add);
DWORD PLAT_API GetCurrentProcessId();
void PLAT_API Sleep(DWORD ms);
[[noreturn]] void PLAT_API ExitProcess(UINT code);
HANDLE PLAT_API CreateMutexA(void* security, BOOL initial_owner, LPCSTR name);
DWORD PLAT_API GetLastError();
void PLAT_API SetLastError(DWORD e);           // (not imported by the game; the shims' own, and the tests')
// time
void PLAT_API GetLocalTime(SYSTEMTIME* st);
DWORD PLAT_API GetTimeZoneInformation(TIME_ZONE_INFORMATION* tzi);
BOOL PLAT_API FileTimeToLocalFileTime(const FILETIME* utc, FILETIME* local);
BOOL PLAT_API LocalFileTimeToFileTime(const FILETIME* local, FILETIME* utc);
BOOL PLAT_API FileTimeToDosDateTime(const FILETIME* ft, WORD* date, WORD* time);
BOOL PLAT_API DosDateTimeToFileTime(WORD date, WORD time, FILETIME* ft);
// memory
void* PLAT_API VirtualAlloc(void* at, SIZE_T size, DWORD type, DWORD protect);
BOOL PLAT_API VirtualFree(void* at, SIZE_T size, DWORD type);
HGLOBAL PLAT_API GlobalAlloc(UINT flags, SIZE_T size);
HGLOBAL PLAT_API GlobalFree(HGLOBAL mem);

// ---- the shims (winmm) --------------------------------------------------------------------------------
typedef UINT MMRESULT;
typedef uintptr_t DWORD_PTR;
struct TIMECAPS { UINT wPeriodMin, wPeriodMax; };
typedef void(PLAT_API* TIMECALLBACK)(UINT id, UINT msg, DWORD_PTR user, DWORD_PTR dw1, DWORD_PTR dw2);
struct JOYCAPSA {
    WORD wMid, wPid;
    char szPname[32];
    UINT wXmin, wXmax, wYmin, wYmax, wZmin, wZmax;
    UINT wNumButtons, wPeriodMin, wPeriodMax;
    UINT wRmin, wRmax, wUmin, wUmax, wVmin, wVmax;
    UINT wCaps, wMaxAxes, wNumAxes, wMaxButtons;
    char szRegKey[32];
    char szOEMVxD[260];
};
struct JOYINFOEX {
    DWORD dwSize, dwFlags, dwXpos, dwYpos, dwZpos, dwRpos, dwUpos, dwVpos, dwButtons, dwButtonNumber, dwPOV,
        dwReserved1, dwReserved2;
};
static_assert(sizeof(TIMECAPS) == 8, "TIMECAPS");
static_assert(sizeof(JOYCAPSA) == 0x194, "JOYCAPSA");
static_assert(sizeof(JOYINFOEX) == 0x34, "JOYINFOEX");
enum : UINT {
    PLAT_TIMERR_NOERROR = 0, PLAT_TIMERR_NOCANDO = 97,
    PLAT_TIME_ONESHOT = 0, PLAT_TIME_PERIODIC = 1, PLAT_TIME_CALLBACK_EVENT_SET = 0x10,
    PLAT_TIME_CALLBACK_EVENT_PULSE = 0x20, PLAT_TIME_KILL_SYNCHRONOUS = 0x100,
    PLAT_JOYERR_NOERROR = 0, PLAT_JOYERR_PARMS = 165, PLAT_JOYERR_UNPLUGGED = 167, PLAT_MMSYSERR_NODRIVER = 6,
    PLAT_JOY_RETURNX = 1, PLAT_JOY_RETURNY = 2, PLAT_JOY_RETURNBUTTONS = 0x80,
};
// time
DWORD PLAT_API timeGetTime();
MMRESULT PLAT_API timeBeginPeriod(UINT period);
MMRESULT PLAT_API timeEndPeriod(UINT period);
MMRESULT PLAT_API timeGetDevCaps(TIMECAPS* caps, UINT size);
// the multimedia timer
MMRESULT PLAT_API timeSetEvent(UINT delay, UINT resolution, TIMECALLBACK proc, DWORD_PTR user, UINT flags);
MMRESULT PLAT_API timeKillEvent(UINT id);
// the joysticks
UINT PLAT_API joyGetNumDevs();
MMRESULT PLAT_API joyGetDevCapsA(UINT id, JOYCAPSA* caps, UINT size);
MMRESULT PLAT_API joyGetPosEx(UINT id, JOYINFOEX* info);

// ---- the shims (wsock32) -------------------------------------------------------------------------------
// The game's IPX socket (socket(AF_IPX, SOCK_DGRAM, NSPROTO_IPX)), answered with a UDP socket: see plat_net.cpp.
typedef uint32_t SOCKET;            // the game's socket values: the shims' own (0x100 + 4n), not the OS's
struct WSADATA {                    // (i386 layout)
    WORD wVersion, wHighVersion;
    char szDescription[257];
    char szSystemStatus[129];
    uint16_t iMaxSockets, iMaxUdpDg;
    uint32_t lpVendorInfo;          // (char*: 32-bit in the game)
};
static_assert(sizeof(WSADATA) == 400, "WSADATA");
const SOCKET PLAT_INVALID_SOCKET = 0xffffffffu;
const int PLAT_SOCKET_ERROR = -1;
enum : int {
    PLAT_AF_INET = 2, PLAT_AF_IPX = 6, PLAT_SOCK_STREAM = 1, PLAT_SOCK_DGRAM = 2, PLAT_NSPROTO_IPX = 1000,
    PLAT_SOL_SOCKET = 0xffff, PLAT_SO_REUSEADDR = 4, PLAT_SO_BROADCAST = 0x20,
};
const uint32_t PLAT_FIONBIO = 0x8004667eu, PLAT_FIONREAD = 0x4004667fu;
enum : int {                        // Winsock's error codes (what WSAGetLastError gives, Windows and Linux alike)
    PLAT_WSAEINTR = 10004, PLAT_WSAEBADF = 10009, PLAT_WSAEACCES = 10013, PLAT_WSAEFAULT = 10014,
    PLAT_WSAEINVAL = 10022, PLAT_WSAEMFILE = 10024, PLAT_WSAEWOULDBLOCK = 10035, PLAT_WSAEINPROGRESS = 10036,
    PLAT_WSAEALREADY = 10037, PLAT_WSAENOTSOCK = 10038, PLAT_WSAEDESTADDRREQ = 10039, PLAT_WSAEMSGSIZE = 10040,
    PLAT_WSAEPROTOTYPE = 10041, PLAT_WSAENOPROTOOPT = 10042, PLAT_WSAEPROTONOSUPPORT = 10043,
    PLAT_WSAESOCKTNOSUPPORT = 10044, PLAT_WSAEOPNOTSUPP = 10045, PLAT_WSAEPFNOSUPPORT = 10046,
    PLAT_WSAEAFNOSUPPORT = 10047, PLAT_WSAEADDRINUSE = 10048, PLAT_WSAEADDRNOTAVAIL = 10049,
    PLAT_WSAENETDOWN = 10050, PLAT_WSAENETUNREACH = 10051, PLAT_WSAENETRESET = 10052,
    PLAT_WSAECONNABORTED = 10053, PLAT_WSAECONNRESET = 10054, PLAT_WSAENOBUFS = 10055, PLAT_WSAEISCONN = 10056,
    PLAT_WSAENOTCONN = 10057, PLAT_WSAESHUTDOWN = 10058, PLAT_WSAETIMEDOUT = 10060, PLAT_WSAECONNREFUSED = 10061,
    PLAT_WSAEHOSTDOWN = 10064, PLAT_WSAEHOSTUNREACH = 10065, PLAT_WSASYSNOTREADY = 10091,
    PLAT_WSAVERNOTSUPPORTED = 10092, PLAT_WSANOTINITIALISED = 10093,
};
int PLAT_API WSAStartup(WORD version, WSADATA* data);
int PLAT_API WSACleanup();
int PLAT_API WSAGetLastError();                // the thread's last error: the same one as GetLastError's
void PLAT_API WSASetLastError(int e);          // (not imported by the game; the session layer's and the tests')
uint16_t PLAT_API htons(uint16_t v);
SOCKET PLAT_API socket(int af, int type, int protocol);
int PLAT_API bind(SOCKET s, const void* addr, int len);
int PLAT_API getsockname(SOCKET s, void* addr, int* len);
int PLAT_API setsockopt(SOCKET s, int level, int opt, const char* value, int len);
int PLAT_API ioctlsocket(SOCKET s, LONG cmd, DWORD* arg);
int PLAT_API sendto(SOCKET s, const char* buf, int len, int flags, const void* to, int tolen);
int PLAT_API recvfrom(SOCKET s, char* buf, int len, int flags, void* from, int* fromlen);
int PLAT_API closesocket(SOCKET s);
// The IPX emulation's settings (the host reads them: bmport.ini [net], the environment): the UDP port (0: the
// default, 25669) and the host to play through ("" or 0: LAN). Before the game opens its socket. True: playing
// as a client of that host.
bool net_configure(uint16_t port, const char* host);
uint16_t net_port();
void net_pump();                            // read and pass on waiting datagrams (the host calls it once a frame)
bool net_is_ipx(SOCKET s);                  // one of the emulation's open IPX sockets
void net_node(uint8_t node[6]);             // this copy's random IPX node

// The gamepads behind the joystick shims: SDL game controllers, hot-plugged into the first free of 10 slots
// (the game reads at most 10 joysticks). input.cpp's menu keys read the same pads.
const int PAD_SLOTS = 10;
void pads_update();                         // SDL's controllers up on first use; plug / unplug events taken
                                            // (at most once per host frame)
_SDL_GameController* pad(int slot);         // the controller in a slot, or 0
// What the platform layer asks of its host (the hook DLL: the game frame, whether its window is in front,
// its log). Unset: frame 0 (pump every call), always in front, no log.
struct Host {
    uint64_t (*frame)();
    bool (*in_front)();
    void (*log)(const char* fmt, ...);
};
void set_host(const Host& h);
const Host& host();

// test hook: resolve every path component by listing its directory (the Linux path on a case-insensitive
// filesystem), instead of trying the name as given first
void path_force_scan(bool on);
// the path a game name resolves to (for tests and logs): separators '/', on-disk letter case
std::string path_resolve(const char* name);

// ---- the OS primitives ---------------------------------------------------------------------------------
namespace os {
// files: raw descriptors. open's flags:
enum { OPEN_RD = 1, OPEN_WR = 2, OPEN_CREATE = 4, OPEN_EXCL = 8, OPEN_TRUNC = 16 };
int open(const char* path, int flags, bool readonly_new, int* err);   // fd, or -1 and the errno in *err
int read(int fd, void* buf, uint32_t n);                              // bytes, or -1
int write(int fd, const void* buf, uint32_t n);
int64_t seek(int fd, int64_t off, int whence);                        // the new position, or -1
int close(int fd);
enum FdKind { FD_NONE, FD_DISK, FD_CHAR, FD_PIPE };
FdKind fd_kind(int fd);                                               // FD_NONE: not open
struct Stat {
    bool is_dir, readonly;
    uint64_t size;
    int64_t write_time, access_time, create_time;                     // FILETIME ticks (100 ns since 1601)
};
bool stat(const char* path, Stat* st);                                // false: nothing there
bool list_dir(const char* path, std::vector<std::string>* names);     // without "." and ".."
int unlink(const char* path);                                         // 0, or the errno
int set_readonly(const char* path, bool ro);
int chdir(const char* path);                                          // 0, or the errno
std::string getcwd();
std::string drive_root(char letter);                                  // "C:/" on Windows, "/" on Linux
// memory (Win32 PAGE_* protections; sizes and addresses already rounded by the caller)
void* mem_reserve(void* at, uint32_t size, uint32_t protect);      // at: 64 KB aligned, or 0 for anywhere
                                                                      // (protect: Windows' allocation protection)
bool mem_commit(void* at, uint32_t size, uint32_t protect);           // zeroed if it wasn't committed
bool mem_decommit(void* at, uint32_t size);
bool mem_release(void* at, uint32_t size);
// time
int64_t utc_now();                                                    // FILETIME ticks
int32_t local_offset(int64_t unix_seconds, bool* dst);                // seconds east of UTC at that moment
void tz_names(std::string* standard, std::string* daylight);          // as the OS gives them
// the process
void sleep_ms(uint32_t ms);
uint32_t process_id();
[[noreturn]] void exit_process(uint32_t code);
// (plat_winmm.cpp) the timer and SDL
void timer_resolution(bool fine);                                     // Windows: the real timeBeginPeriod(1) /
                                                                      // timeEndPeriod(1), so waits keep to 1 ms;
                                                                      // Linux: nothing (waits are already fine)
void timer_thread_setup();                                            // on the timer thread: its priority
bool sdl_available();                                                 // SDL2 can be called (Windows: the
                                                                      // delay-loaded SDL2.dll is there)
// (plat_net.cpp) IPv4 UDP sockets: Winsock on Windows, BSD sockets on Linux. Addresses and ports are in network
// byte order. Each returns -1 on failure with a Winsock error code (WSAE*) in *err.
typedef intptr_t sock_t;                                              // SOCKET / fd; -1: none
struct Addr4 { uint32_t ip; uint16_t port; };
bool net_startup(int* err);                                           // Windows: WSAStartup(2.2), once, never
                                                                      // cleaned up; Linux: nothing
sock_t udp_open(int* err);                                            // non-blocking, SO_BROADCAST on (Windows:
                                                                      // no WSAECONNRESET from ICMP replies)
int udp_bind(sock_t s, const Addr4& at, int* err);
int udp_local(sock_t s, Addr4* at, int* err);                         // getsockname
int udp_sendto(sock_t s, const void* buf, int len, const Addr4& to, int* err);   // bytes sent
int udp_recvfrom(sock_t s, void* buf, int len, Addr4* from, int* err);  // bytes; nothing waiting: WSAEWOULDBLOCK;
                                                                      // cut short: WSAEMSGSIZE on both OSes (the
                                                                      // start copied, the rest of it gone)
int udp_pending(sock_t s, uint32_t* n, int* err);                     // FIONREAD (Windows: every queued byte;
                                                                      // Linux: the first datagram's)
int udp_nonblocking(sock_t s, bool on, int* err);                     // FIONBIO / O_NONBLOCK
enum { OPT_BROADCAST, OPT_REUSEADDR };
int udp_option(sock_t s, int which, bool on, int* err);               // SO_BROADCAST / SO_REUSEADDR (whose rules
                                                                      // differ: Linux needs it on both sockets)
int udp_close(sock_t s, int* err);
bool resolve_ipv4(const char* host, const char* port, Addr4* out);    // a name or dotted address: its first IPv4
int wsa_from_errno(int e);                                            // errno -> WSAE* (the POSIX side's mapping)
}  // namespace os

}  // namespace plat
