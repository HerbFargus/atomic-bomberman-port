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
// 2.8b4 is user32 (all 23 of the EXE's user32 imports, from both of its USER32 descriptors) and gdi32's one
// (GetStockObject), see plat_user32.cpp: the window is an SDL window behind a fake HWND, its messages are
// synthesised from SDL events, and the keyboard / mouse state behind input.cpp's DirectInput devices comes from
// the same events. plat_install_user32() runs after the other three, before session.cpp (PeekMessageA,
// DispatchMessageA, GetKeyState), display.cpp (CreateWindowExA) and input.cpp (ShowCursor, SetCursor) wrap them.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string>
#include <vector>

#if defined(_MSC_VER)
#define PLAT_API __stdcall
#define PLAT_CDECL __cdecl
#elif defined(__i386__)
#define PLAT_API __attribute__((stdcall))
#define PLAT_CDECL __attribute__((cdecl))
#else
#define PLAT_API
#define PLAT_CDECL
#endif

void plat_install_kernel32();      // (Windows hook DLL only) BM95.EXE's kernel32 imports -> plat::
void plat_install_winmm();         // (Windows hook DLL only) BM95.EXE's winmm imports -> plat::
void plat_install_wsock32();       // (Windows hook DLL only) BM95.EXE's wsock32 imports (by ordinal) -> plat::
void plat_install_user32();        // (Windows hook DLL only) BM95.EXE's user32 + gdi32 imports -> plat::

#ifdef htons                       // (glibc may define it as a macro; plat:: has a function of that name)
#undef htons
#endif

struct _SDL_GameController;        // (SDL2's SDL_GameController)
struct SDL_Window;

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
// the program (2.8c: gnw_argv_build and gnw_check_windows_version, rewritten with WinMain)
struct OSVERSIONINFOA {
    DWORD dwOSVersionInfoSize, dwMajorVersion, dwMinorVersion, dwBuildNumber, dwPlatformId;
    char szCSDVersion[128];
};
static_assert(sizeof(OSVERSIONINFOA) == 0x94, "OSVERSIONINFOA");
DWORD PLAT_API GetModuleFileNameA(HANDLE module, char* out, DWORD size);   // module 0 / 0x400000: the game's path
BOOL PLAT_API GetVersionExA(OSVERSIONINFOA* vi);   // what Windows tells a program without a manifest: NT 6.2.9200
void set_program_path(const char* path);   // the game's BM95.EXE, full path (the host sets it before the game runs)
DWORD version_word();                      // GetVersion()'s value for the same version (0x23f00206)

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

// ---- the shims (user32, gdi32) -------------------------------------------------------------------------
// The window: an SDL window behind a fake HWND. See plat_user32.cpp for what each one does.
typedef int16_t SHORT;
typedef uint16_t ATOM;
typedef void* HWND;
typedef void* HINSTANCE;
typedef void* HMENU;
typedef void* HCURSOR;
typedef void* HICON;
typedef void* HHOOK;
typedef void* HGDIOBJ;
typedef intptr_t LRESULT;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef LRESULT(PLAT_API* WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef LRESULT(PLAT_API* HOOKPROC)(int, WPARAM, LPARAM);
struct POINT { LONG x, y; };
struct RECT { LONG left, top, right, bottom; };
struct MSG { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; };
struct WNDCLASSA {
    UINT style;
    WNDPROC lpfnWndProc;
    int cbClsExtra, cbWndExtra;
    HINSTANCE hInstance;
    HICON hIcon;
    HCURSOR hCursor;
    HGDIOBJ hbrBackground;
    LPCSTR lpszMenuName, lpszClassName;
};
struct CREATESTRUCTA {
    void* lpCreateParams;
    HINSTANCE hInstance;
    HMENU hMenu;
    HWND hwndParent;
    int cy, cx, y, x;
    LONG style;
    LPCSTR lpszName, lpszClass;
    DWORD dwExStyle;
};
static_assert(sizeof(void*) != 4 || sizeof(MSG) == 28, "MSG");          // (the game's: i386)
static_assert(sizeof(void*) != 4 || sizeof(WNDCLASSA) == 40, "WNDCLASSA");
static_assert(sizeof(void*) != 4 || sizeof(CREATESTRUCTA) == 48, "CREATESTRUCTA");
enum : UINT {
    PLAT_WM_NULL = 0, PLAT_WM_CREATE = 1, PLAT_WM_DESTROY = 2, PLAT_WM_MOVE = 3, PLAT_WM_SIZE = 5,
    PLAT_WM_ACTIVATE = 6, PLAT_WM_SETFOCUS = 7, PLAT_WM_KILLFOCUS = 8, PLAT_WM_PAINT = 0xf, PLAT_WM_CLOSE = 0x10,
    PLAT_WM_QUIT = 0x12, PLAT_WM_ERASEBKGND = 0x14, PLAT_WM_SHOWWINDOW = 0x18, PLAT_WM_ACTIVATEAPP = 0x1c,
    PLAT_WM_SETCURSOR = 0x20, PLAT_WM_NCCREATE = 0x81, PLAT_WM_NCDESTROY = 0x82, PLAT_WM_KEYDOWN = 0x100,
    PLAT_WM_KEYUP = 0x101, PLAT_WM_CHAR = 0x102, PLAT_WM_SYSKEYDOWN = 0x104, PLAT_WM_SYSKEYUP = 0x105,
    PLAT_WM_SYSCHAR = 0x106, PLAT_WM_SYSCOMMAND = 0x112, PLAT_WM_MOUSEMOVE = 0x200, PLAT_WM_LBUTTONDOWN = 0x201,
    PLAT_WM_LBUTTONUP = 0x202, PLAT_WM_RBUTTONDOWN = 0x204, PLAT_WM_RBUTTONUP = 0x205, PLAT_WM_MBUTTONDOWN = 0x207,
    PLAT_WM_MBUTTONUP = 0x208, PLAT_WM_MOUSEWHEEL = 0x20a, PLAT_WM_XBUTTONDOWN = 0x20b, PLAT_WM_XBUTTONUP = 0x20c,
    PLAT_PM_NOREMOVE = 0, PLAT_PM_REMOVE = 1,
    PLAT_SC_SIZE = 0xf000, PLAT_SC_MINIMIZE = 0xf020, PLAT_SC_MAXIMIZE = 0xf030, PLAT_SC_CLOSE = 0xf060,
    PLAT_SC_KEYMENU = 0xf100, PLAT_SC_RESTORE = 0xf120, PLAT_SC_SCREENSAVE = 0xf140, PLAT_SC_MONITORPOWER = 0xf170,
    PLAT_SIZE_RESTORED = 0, PLAT_SIZE_MINIMIZED = 1, PLAT_SIZE_MAXIMIZED = 2, PLAT_WA_INACTIVE = 0, PLAT_WA_ACTIVE = 1,
    PLAT_HTCLIENT = 1, PLAT_WH_KEYBOARD = 2, PLAT_HC_ACTION = 0, PLAT_HC_NOREMOVE = 3,
    PLAT_SM_CXSCREEN = 0, PLAT_SM_CYSCREEN = 1, PLAT_SM_MOUSEPRESENT = 19, PLAT_SM_SWAPBUTTON = 23,
    PLAT_SM_CMOUSEBUTTONS = 43,
    PLAT_IDC_ARROW = 32512, PLAT_IDI_APPLICATION = 32512,
    PLAT_MB_OK = 0, PLAT_MB_OKCANCEL = 1, PLAT_MB_ABORTRETRYIGNORE = 2, PLAT_MB_YESNOCANCEL = 3, PLAT_MB_YESNO = 4,
    PLAT_MB_RETRYCANCEL = 5, PLAT_MB_ICONHAND = 0x10, PLAT_MB_ICONQUESTION = 0x20, PLAT_MB_ICONEXCLAMATION = 0x30,
    PLAT_MB_ICONASTERISK = 0x40,
    PLAT_IDOK = 1, PLAT_IDCANCEL = 2, PLAT_IDABORT = 3, PLAT_IDRETRY = 4, PLAT_IDIGNORE = 5, PLAT_IDYES = 6,
    PLAT_IDNO = 7,
    PLAT_VK_LBUTTON = 1, PLAT_VK_RBUTTON = 2, PLAT_VK_MBUTTON = 4, PLAT_VK_XBUTTON1 = 5, PLAT_VK_XBUTTON2 = 6,
    PLAT_VK_BACK = 8, PLAT_VK_TAB = 9, PLAT_VK_RETURN = 0xd, PLAT_VK_SHIFT = 0x10, PLAT_VK_CONTROL = 0x11,
    PLAT_VK_MENU = 0x12, PLAT_VK_PAUSE = 0x13, PLAT_VK_CAPITAL = 0x14, PLAT_VK_ESCAPE = 0x1b, PLAT_VK_SPACE = 0x20,
    PLAT_VK_DELETE = 0x2e, PLAT_VK_F4 = 0x73, PLAT_VK_F10 = 0x79, PLAT_VK_NUMLOCK = 0x90, PLAT_VK_SCROLL = 0x91,
    PLAT_VK_LSHIFT = 0xa0, PLAT_VK_RSHIFT = 0xa1, PLAT_VK_LCONTROL = 0xa2, PLAT_VK_RCONTROL = 0xa3,
    PLAT_VK_LMENU = 0xa4, PLAT_VK_RMENU = 0xa5,
};
const int PLAT_CW_USEDEFAULT = (int)0x80000000;
enum : DWORD {
    PLAT_WS_POPUP = 0x80000000u, PLAT_WS_MINIMIZE = 0x20000000u, PLAT_WS_VISIBLE = 0x10000000u,
    PLAT_WS_MAXIMIZE = 0x01000000u, PLAT_WS_CAPTION = 0x00c00000u, PLAT_WS_SYSMENU = 0x00080000u,
    PLAT_WS_THICKFRAME = 0x00040000u, PLAT_WS_MINIMIZEBOX = 0x00020000u, PLAT_WS_MAXIMIZEBOX = 0x00010000u,
    PLAT_WS_OVERLAPPEDWINDOW = 0x00cf0000u, PLAT_WS_EX_TOPMOST = 8,
    PLAT_ERROR_INVALID_WINDOW_HANDLE = 1400, PLAT_ERROR_INVALID_HOOK_HANDLE = 1404,
    PLAT_ERROR_CANNOT_FIND_WND_CLASS = 1407, PLAT_ERROR_CLASS_ALREADY_EXISTS = 1410,
    PLAT_ERROR_INVALID_HOOK_FILTER = 1426, PLAT_ERROR_INVALID_FILTER_PROC = 1427, PLAT_ERROR_HOOK_NEEDS_HMOD = 1428,
    PLAT_ERROR_RESOURCE_NAME_NOT_FOUND = 1814,
};
// the window, its class and its messages
ATOM PLAT_API RegisterClassA(const WNDCLASSA* wc);
HWND PLAT_API CreateWindowExA(DWORD ex_style, LPCSTR cls, LPCSTR title, DWORD style, int x, int y, int w, int h,
                              HWND parent, HMENU menu, HINSTANCE inst, void* param);
LRESULT PLAT_API DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
BOOL PLAT_API PeekMessageA(MSG* m, HWND hwnd, UINT first, UINT last, UINT flags);
BOOL PLAT_API TranslateMessage(const MSG* m);
LRESULT PLAT_API DispatchMessageA(const MSG* m);
BOOL PLAT_API GetUpdateRect(HWND hwnd, RECT* r, BOOL erase);
BOOL PLAT_API UpdateWindow(HWND hwnd);
HWND PLAT_API SetFocus(HWND hwnd);
HWND PLAT_API GetActiveWindow();
BOOL PLAT_API SetWindowTextA(HWND hwnd, LPCSTR text);
int PLAT_API GetSystemMetrics(int index);
// the keyboard hook (see plat_user32.cpp: the game's global one fails as on NT)
HHOOK PLAT_API SetWindowsHookExA(int id, HOOKPROC proc, HINSTANCE mod, DWORD thread);
BOOL PLAT_API UnhookWindowsHookEx(HHOOK h);
LRESULT PLAT_API CallNextHookEx(HHOOK h, int code, WPARAM wp, LPARAM lp);
// keys, cursor, icons, boxes
SHORT PLAT_API GetAsyncKeyState(int vk);
SHORT PLAT_API GetKeyState(int vk);
HCURSOR PLAT_API SetCursor(HCURSOR c);
int PLAT_API ShowCursor(BOOL show);
HCURSOR PLAT_API LoadCursorA(HINSTANCE inst, LPCSTR name);
HICON PLAT_API LoadIconA(HINSTANCE inst, LPCSTR name);
int PLAT_API MessageBoxA(HWND hwnd, LPCSTR text, LPCSTR caption, UINT type);
int PLAT_CDECL wsprintfA(char* out, const char* fmt, ...);
HGDIOBJ PLAT_API GetStockObject(int index);                       // (gdi32)
// not imported by the game: the port's own (Win32 names and behaviour)
LRESULT PLAT_API CallWindowProcA(WNDPROC proc, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
LRESULT PLAT_API SendMessageA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
BOOL PLAT_API DestroyWindow(HWND hwnd);
// the port's hooks into the window layer
bool video_init();                          // SDL's video up (false: no SDL2, or no display); idempotent
void window_use_opengl(bool on);            // the next CreateWindowExA makes an OpenGL-capable SDL window
SDL_Window* window_sdl(HWND hwnd);          // the SDL window behind a fake HWND (0: none)
WNDPROC window_set_proc(HWND hwnd, WNDPROC proc);   // SetWindowLongPtr(GWLP_WNDPROC): returns the old one
bool window_focused(HWND hwnd);             // has the keyboard focus (hwnd 0: any of ours). Any thread.
void pump_events();                         // SDL's events -> the window messages, the keys and the mouse
                                            // (queued; no window procedure is called). Main thread.

// ---- DirectInput's keyboard and mouse, from the same SDL events (input.cpp's COM objects call these) ------
struct DIOBJECTDATA { DWORD dwOfs, dwData, dwTimeStamp, dwSequence; };   // DIDEVICEOBJECTDATA (DirectInput 3)
static_assert(sizeof(DIOBJECTDATA) == 16, "DIOBJECTDATA");
enum : uint32_t {
    PLAT_DI_OK = 0, PLAT_DI_NOEFFECT = 1, PLAT_DI_BUFFEROVERFLOW = 1, PLAT_DIGDD_PEEK = 1,
    PLAT_DIERR_OTHERAPPHASPRIO = 0x80070005u, PLAT_DIERR_NOTACQUIRED = 0x8007000cu,
    PLAT_DIERR_INPUTLOST = 0x8007001eu, PLAT_DIERR_INVALIDPARAM = 0x80070057u, PLAT_DIERR_NOTBUFFERED = 0x80040207u,
};
// The keyboard (DISCL_NONEXCLUSIVE | DISCL_FOREGROUND, buffered): results are HRESULTs.
int32_t kbd_acquire();                      // fails while none of our windows has the focus; losing the focus
int32_t kbd_unacquire();                    // unacquires it (the next read: DIERR_INPUTLOST)
int32_t kbd_set_buffer_size(DWORD n);       // DIPROP_BUFFERSIZE (0, the default: unbuffered)
int32_t kbd_get_data(DWORD stride, void* data, DWORD* n, DWORD flags);   // GetDeviceData
int32_t kbd_get_state(DWORD size, void* out);                            // GetDeviceState (256 bytes)
// The mouse: what SDL reported since the last read -- relative motion and wheel summed, and each button 0x80
// when it is down now or went down since the last read (a click between two reads isn't lost).
struct MouseState { LONG dx, dy, wheel; uint8_t buttons[4]; };
void mouse_read(MouseState* out);
bool mouse_position(HWND hwnd, int* x, int* y);   // the pointer over the window (window coordinates): false if not
// The scan codes: SDL_Scancode <-> DirectInput's DIK_* (0: none)
uint8_t dik_from_scancode(int scancode);
int scancode_from_dik(uint8_t dik);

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
#if !defined(_WIN32)
// (Linux) The calling thread's stack limit: what Windows keeps in the TEB at fs:[8] (StackLimit, the low end of the
// committed stack), which the runtime's __CHK and stackavail compare ESP with. A thread that runs on a stack of its
// own (standalone.cpp's game stack) sets it; any other thread's comes from pthread_getattr_np.
uint32_t stack_limit();
void set_stack_limit(uint32_t lo);
// (Linux) Called by exit_process before the process ends (Windows: the standalone exe's TLS callback / the DLL's
// detach do this at ExitProcess): the host's last words, once.
void set_exit_hook(void (*fn)());
#endif
// (plat_winmm.cpp) the timer and SDL
void timer_resolution(bool fine);                                     // Windows: the real timeBeginPeriod(1) /
                                                                      // timeEndPeriod(1), so waits keep to 1 ms;
                                                                      // Linux: nothing (waits are already fine)
void timer_thread_setup();                                            // on the timer thread: its priority
bool sdl_available();                                                 // SDL2 can be called (Windows: the
                                                                      // delay-loaded SDL2.dll is there)
// (plat_user32.cpp) a last-resort error box when there is no SDL to show one
void error_box(const char* title, const char* text);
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
