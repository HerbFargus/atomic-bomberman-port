// net_test -- the platform API's sockets (hook/plat_net.cpp, stage 2.8b3), on Windows and on Linux (i386).
//
// 1. The primitive layer (plat::os::udp_*) over 127.0.0.1 and broadcast: binding (a port in use, twice),
//    getsockname, non-blocking reads with nothing waiting, FIONREAD counts, datagrams of 1 / 540 / 1046 / 65507
//    bytes (65508: too big), a buffer too small, broadcast with and without SO_BROADCAST, SO_REUSEADDR, use after
//    close. Each step prints one transcript line. On Windows the same sequence also runs on real Winsock (called
//    directly) and the two transcripts must match line for line; the Windows transcript is saved, and the Linux
//    build compares its own with it (-expect <file>): so the BSD-sockets side gives what real Winsock gives,
//    error codes included. Lines starting with '~' depend on the OS or the network (FIONREAD with two datagrams
//    queued: Windows counts every byte, Linux the first datagram; broadcast reaching this machine): shown, not
//    compared.
// 2. The game-facing shims (plat::WSAStartup ... plat::closesocket, IPX over UDP) against what Winsock gives the
//    game: WSANOTINITIALISED before WSAStartup, WSADATA, htons, AF/type refusals, getsockname (and a short
//    length), FIONBIO / FIONREAD / a bad ioctl, nothing waiting (WSAEWOULDBLOCK), a broadcast handed back to its
//    own socket, a short buffer (WSAEMSGSIZE), closesocket then use (WSAENOTSOCK), WSACleanup closing sockets;
//    on Windows each also against real Winsock where the two can be compared (an AF_INET UDP socket).
// 3. Two processes (this program again, -child): IPX datagrams of 1 / 518 (the game's largest: its 6-byte header
//    + 512) / 1024 (the emulation's largest) bytes between two copies of the emulation, through a host
//    ([net] host=127.0.0.1:port: the relay path) and over the LAN (broadcast discovery; on a spare port, as a
//    second copy of the game on one PC is).
//
//   test\build\net_test.exe [-v] [-save <file>] [-expect <file>]
// Exit code: the number of mismatches (0: all as expected).
#define _CRT_SECURE_NO_WARNINGS
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#endif
#include "../hook/plat.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

using plat::os::Addr4;
using plat::os::sock_t;

static int g_bad, g_checks;
static bool g_verbose;

static std::string fmt(const char* f, ...) {
    char b[1024];
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof b, f, a);
    va_end(a);
    return b;
}
static void check(const std::string& what, long long got, long long want) {
    g_checks++;
    if (got != want) { g_bad++; printf("  MISMATCH %s: %lld, expected %lld\n", what.c_str(), got, want); }
    else if (g_verbose) printf("  ok %s: %lld\n", what.c_str(), got);
}
[[maybe_unused]] static void check_str(const std::string& what, const std::string& got, const std::string& want) {
    g_checks++;
    if (got != want) { g_bad++; printf("  MISMATCH %s: '%s', expected '%s'\n", what.c_str(), got.c_str(), want.c_str()); }
    else if (g_verbose) printf("  ok %s: '%s'\n", what.c_str(), got.c_str());
}
static void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static uint64_t ms_now() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
static void log_host(const char* f, ...) {
    if (!g_verbose) return;
    va_list a;
    va_start(a, f);
    printf("    [plat] ");
    vprintf(f, a);
    printf("\n");
    va_end(a);
}
static const uint32_t k_loopback = 0x0100007f, k_any = 0, k_bcast = 0xffffffffu;   // (network order)

// =============================================================================================================
// 1. the primitive layer, and real Winsock
// =============================================================================================================
struct Backend {
    const char* name;
    sock_t (*open)(int*);
    int (*bind)(sock_t, const Addr4&, int*);
    int (*local)(sock_t, Addr4*, int*);
    int (*sendto)(sock_t, const void*, int, const Addr4&, int*);
    int (*recvfrom)(sock_t, void*, int, Addr4*, int*);
    int (*pending)(sock_t, uint32_t*, int*);
    int (*nonblocking)(sock_t, bool, int*);
    int (*option)(sock_t, int, bool, int*);
    int (*close)(sock_t, int*);
};
static const Backend k_plat = {"plat", plat::os::udp_open, plat::os::udp_bind, plat::os::udp_local,
    plat::os::udp_sendto, plat::os::udp_recvfrom, plat::os::udp_pending, plat::os::udp_nonblocking,
    plat::os::udp_option, plat::os::udp_close};

#if defined(_WIN32)
// real Winsock, called directly (the same calls the game's Winsock would make for an AF_INET socket)
namespace real {
int fail(int* e) { *e = ::WSAGetLastError(); return -1; }
sockaddr_in sa(const Addr4& a) { sockaddr_in s = {}; s.sin_family = AF_INET; s.sin_port = a.port; s.sin_addr.s_addr = a.ip; return s; }
sock_t open(int* e) {
    SOCKET u = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (u == INVALID_SOCKET) return fail(e);
    u_long nb = 1; ::ioctlsocket(u, FIONBIO, &nb);
    BOOL on = TRUE; ::setsockopt(u, SOL_SOCKET, SO_BROADCAST, (const char*)&on, sizeof on);
    DWORD off = FALSE, ret = 0;
    ::WSAIoctl(u, _WSAIOW(IOC_VENDOR, 12), &off, sizeof off, 0, 0, &ret, 0, 0);
    return (sock_t)u;
}
int bind(sock_t s, const Addr4& a, int* e) { sockaddr_in x = sa(a); return ::bind((SOCKET)s, (sockaddr*)&x, sizeof x) ? fail(e) : 0; }
int local(sock_t s, Addr4* a, int* e) {
    sockaddr_in x; int l = sizeof x;
    if (::getsockname((SOCKET)s, (sockaddr*)&x, &l)) return fail(e);
    a->ip = x.sin_addr.s_addr; a->port = x.sin_port; return 0;
}
int sendto(sock_t s, const void* b, int n, const Addr4& to, int* e) {
    sockaddr_in x = sa(to);
    int r = ::sendto((SOCKET)s, (const char*)b, n, 0, (sockaddr*)&x, sizeof x);
    return r < 0 ? fail(e) : r;
}
int recvfrom(sock_t s, void* b, int n, Addr4* from, int* e) {
    sockaddr_in x = {}; int l = sizeof x;
    int r = ::recvfrom((SOCKET)s, (char*)b, n, 0, (sockaddr*)&x, &l);
    if (from) { from->ip = x.sin_addr.s_addr; from->port = x.sin_port; }
    return r < 0 ? fail(e) : r;
}
int pending(sock_t s, uint32_t* n, int* e) { u_long v = 0; if (::ioctlsocket((SOCKET)s, FIONREAD, &v)) return fail(e); *n = v; return 0; }
int nonblocking(sock_t s, bool on, int* e) { u_long v = on; return ::ioctlsocket((SOCKET)s, FIONBIO, &v) ? fail(e) : 0; }
int option(sock_t s, int which, bool on, int* e) {
    BOOL v = on;
    return ::setsockopt((SOCKET)s, SOL_SOCKET, which == plat::os::OPT_BROADCAST ? SO_BROADCAST : SO_REUSEADDR,
                        (const char*)&v, sizeof v) ? fail(e) : 0;
}
int close(sock_t s, int* e) { return ::closesocket((SOCKET)s) ? fail(e) : 0; }
}  // namespace real
static const Backend k_real = {"real Winsock", real::open, real::bind, real::local, real::sendto, real::recvfrom,
    real::pending, real::nonblocking, real::option, real::close};
#endif

// One run of the sequence: the transcript.
static std::vector<std::string> primitives(const Backend& b) {
    std::vector<std::string> t;
    auto res = [&](const char* what, int r, int e) { t.push_back(r < 0 ? fmt("%s -> -1 err %d", what, e) : fmt("%s -> %d", what, r)); };
    int e = 0;
    // (the call first, then its error: an argument list's order of evaluation is the compiler's)
#define RES(what, call) do { e = 0; const int r_ = (call); res(what, r_, e); } while (0)
    // wait (up to 1 s) for something to read; what FIONREAD says then
    auto wait_pending = [&](sock_t s, uint32_t want) -> uint32_t {
        uint32_t n = 0;
        for (uint64_t until = ms_now() + 1000; ms_now() < until; sleep_ms(1)) {
            int err = 0;
            if (b.pending(s, &n, &err) == 0 && n >= want) break;
        }
        return n;
    };
    std::vector<uint8_t> out(70000), in(70000);
    for (size_t i = 0; i < out.size(); i++) out[i] = (uint8_t)(i * 7 + 3);

    sock_t a = b.open(&e), c = b.open(&e), d = b.open(&e);
    t.push_back(fmt("open three -> %s", a != -1 && c != -1 && d != -1 ? "ok" : "FAILED"));
    Addr4 la = {k_loopback, 0}, ld = {k_any, 0};
    RES("bind a 127.0.0.1:0", b.bind(a, la, &e));
    Addr4 ga = {0, 0};
    e = 0; int r = b.local(a, &ga, &e);
    t.push_back(fmt("getsockname a -> %d, ip %08x, port %s", r, ga.ip, ga.port ? "set" : "0"));
    RES("bind a again", b.bind(a, la, &e));
    Addr4 taken = {k_loopback, ga.port};
    RES("bind c to a's port (in use)", b.bind(c, taken, &e));
    RES("bind d 0.0.0.0:0", b.bind(d, ld, &e));
    Addr4 gd = {0, 0};
    e = 0; r = b.local(d, &gd, &e);
    t.push_back(fmt("getsockname d -> %d, ip %08x, port %s", r, gd.ip, gd.port ? "set" : "0"));
    Addr4 to_d = {k_loopback, gd.port}, from = {0, 0};
    uint32_t n = 99;
    e = 0; r = b.pending(d, &n, &e);
    t.push_back(fmt("FIONREAD d, nothing sent -> %d, %u", r, n));
    RES("recvfrom d, nothing sent", b.recvfrom(d, in.data(), 2048, &from, &e));
    // sizes: 1, the game's largest on the wire (22 + 6 + 512), the emulation's (22 + 1024), UDP's largest
    const int sizes[] = {1, 540, 1046, 65507};
    for (int sz : sizes) {
        RES(fmt("sendto a->d %d bytes", sz).c_str(), b.sendto(a, out.data(), sz, to_d, &e));
        n = wait_pending(d, 1);
        t.push_back(fmt("FIONREAD d -> %u", n));
        memset(in.data(), 0, sz + 16);
        e = 0; from = {0, 0};
        r = b.recvfrom(d, in.data(), 70000, &from, &e);
        res(fmt("recvfrom d (%d sent)", sz).c_str(), r, e);
        t.push_back(fmt("  bytes %s, from a %s", r == sz && !memcmp(in.data(), out.data(), sz) ? "same" : "DIFFERENT",
                        from.ip == ga.ip && from.port == ga.port ? "yes" : "no"));
    }
    RES("sendto a->d 65508 bytes", b.sendto(a, out.data(), 65508, to_d, &e));
    // two queued, then a buffer too small for the first
    e = 0; b.sendto(a, out.data(), 540, to_d, &e);
    wait_pending(d, 1);
    e = 0; b.sendto(a, out.data() + 1, 100, to_d, &e);
    sleep_ms(50);
    n = 0; e = 0; b.pending(d, &n, &e);
    t.push_back(fmt("~FIONREAD d with 540 + 100 queued -> %u", n));
    memset(in.data(), 0, 600);
    e = 0; r = b.recvfrom(d, in.data(), 64, &from, &e);
    res("recvfrom d into 64 bytes (540 waiting)", r, e);
    t.push_back(fmt("  first 64 bytes %s, byte 64 %s", !memcmp(in.data(), out.data(), 64) ? "copied" : "NOT copied",
                    in[64] == 0 ? "untouched" : "WRITTEN"));
    e = 0; r = b.recvfrom(d, in.data(), 2048, &from, &e);
    res("recvfrom d (the rest of it gone: the next one)", r, e);
    t.push_back(fmt("  bytes %s", r == 100 && !memcmp(in.data(), out.data() + 1, 100) ? "same" : "DIFFERENT"));
    RES("recvfrom d, all read", b.recvfrom(d, in.data(), 2048, &from, &e));
    // broadcast: on, then off
    Addr4 bc = {k_bcast, gd.port};
    RES("sendto d broadcast to d's port", b.sendto(d, out.data(), 32, bc, &e));
    n = wait_pending(d, 1);
    t.push_back(fmt("~broadcast came back to d: %s", n ? "yes" : "no"));
    while (b.recvfrom(d, in.data(), 2048, 0, &e) >= 0) {}
    RES("SO_BROADCAST off on d", b.option(d, plat::os::OPT_BROADCAST, false, &e));
    RES("sendto d broadcast, SO_BROADCAST off", b.sendto(d, out.data(), 32, bc, &e));
    // FIONBIO off and on
    RES("FIONBIO off on c", b.nonblocking(c, false, &e));
    RES("FIONBIO on on c", b.nonblocking(c, true, &e));
    // SO_REUSEADDR on both: the same port twice
    sock_t r1 = b.open(&e), r2 = b.open(&e);
    RES("SO_REUSEADDR on r1", b.option(r1, plat::os::OPT_REUSEADDR, true, &e));
    RES("SO_REUSEADDR on r2", b.option(r2, plat::os::OPT_REUSEADDR, true, &e));
    RES("bind r1 127.0.0.1:0", b.bind(r1, la, &e));
    Addr4 g1 = {0, 0};
    b.local(r1, &g1, &e);
    Addr4 same = {k_loopback, g1.port};
    RES("bind r2 to r1's port (both SO_REUSEADDR)", b.bind(r2, same, &e));
    b.close(r1, &e);
    b.close(r2, &e);
    // closed: then used
    RES("close d", b.close(d, &e));
    RES("recvfrom d after close", b.recvfrom(d, in.data(), 2048, &from, &e));
    RES("sendto d after close", b.sendto(d, out.data(), 8, to_d, &e));
    RES("FIONREAD d after close", b.pending(d, &n, &e));
    RES("close d again", b.close(d, &e));
    b.close(a, &e);
    b.close(c, &e);
    return t;
}

static void compare_transcripts(const char* what, const std::vector<std::string>& got,
                                const std::vector<std::string>& want) {
    printf("- %s\n", what);
    size_t n = got.size() > want.size() ? got.size() : want.size();
    for (size_t i = 0; i < n; i++) {
        const std::string g = i < got.size() ? got[i] : "(missing)", w = i < want.size() ? want[i] : "(missing)";
        if (!g.empty() && g[0] == '~') {
            printf("  note %s%s\n", g.c_str(), g == w ? "" : fmt("   (expected: %s)", w.c_str()).c_str());
            continue;
        }
        g_checks++;
        if (g != w) { g_bad++; printf("  MISMATCH: %s\n            expected: %s\n", g.c_str(), w.c_str()); }
        else if (g_verbose) printf("  ok %s\n", g.c_str());
    }
}

// =============================================================================================================
// 2. the game-facing shims
// =============================================================================================================
#pragma pack(push, 1)
struct IpxAddr { int16_t family; uint8_t net[4]; uint8_t node[6]; uint16_t socket; };
#pragma pack(pop)
static const uint16_t k_ipx_socket = 0x4564;           // htons(0x6445), as the game binds

static void shims(uint16_t port) {
    using namespace plat;
    printf("- the shims (Winsock-shaped, IPX over UDP)\n");
#if defined(_WIN32)
    // (first: real Winsock not started yet in this process)
    {
        ::WSASetLastError(0);
        SOCKET u = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        int real_err = ::WSAGetLastError();
        plat::WSASetLastError(0);
        plat::SOCKET s = plat::socket(PLAT_AF_IPX, PLAT_SOCK_DGRAM, PLAT_NSPROTO_IPX);
        check("socket before WSAStartup", s, PLAT_INVALID_SOCKET);
        check("socket before WSAStartup: error (real Winsock's)", plat::WSAGetLastError(), real_err);
        check("real socket before WSAStartup", (long long)u, (long long)INVALID_SOCKET);
        ::WSASetLastError(0);
        int rr = ::WSACleanup();
        real_err = ::WSAGetLastError();
        plat::WSASetLastError(0);
        int sr = plat::WSACleanup();
        check("WSACleanup before WSAStartup", sr, rr);
        check("WSACleanup before WSAStartup: error", plat::WSAGetLastError(), real_err);
        // WSAStartup: versions, a null WSADATA
        const WORD versions[] = {0x0101, 0x0001, 0x0201, 0x0301, 0x0202, 0x0302, 0x0102, 0x0303, 0x0103, 0x0000,
                                  0x0100, 0x0200};
        for (WORD v : versions) {
            ::WSADATA rd; memset(&rd, 0xcc, sizeof rd);
            plat::WSADATA sd; memset(&sd, 0xcc, sizeof sd);
            int r1 = ::WSAStartup(v, &rd);
            int r2 = plat::WSAStartup(v, &sd);
            check(fmt("WSAStartup(%04x)", v), r2, r1);
            check(fmt("WSAStartup(%04x): all 400 bytes of the WSADATA", v), memcmp(&sd, &rd, sizeof sd), 0);
            if (r1 == 0 && r2 == 0) {
                check(fmt("WSAStartup(%04x) wVersion", v), sd.wVersion, rd.wVersion);
                check(fmt("WSAStartup(%04x) wHighVersion", v), sd.wHighVersion, rd.wHighVersion);
                check_str(fmt("WSAStartup(%04x) szDescription", v), sd.szDescription, rd.szDescription);
                check_str(fmt("WSAStartup(%04x) szSystemStatus", v), sd.szSystemStatus, rd.szSystemStatus);
                check(fmt("WSAStartup(%04x) iMaxSockets", v), sd.iMaxSockets, rd.iMaxSockets);
                check(fmt("WSAStartup(%04x) iMaxUdpDg", v), sd.iMaxUdpDg, rd.iMaxUdpDg);
                ::WSACleanup();
                plat::WSACleanup();
            }
        }
        int r1 = ::WSAStartup(0x0101, 0), r2 = plat::WSAStartup(0x0101, 0);
        check("WSAStartup(0101, null)", r2, r1);
        if (r1 == 0) ::WSACleanup();
        if (r2 == 0) plat::WSACleanup();
        check("htons(0x6445) (real Winsock's)", plat::htons(0x6445), ::htons(0x6445));
        check("htons(0x0001)", plat::htons(0x0001), ::htons(0x0001));
    }
#else
    plat::WSASetLastError(0);
    check("socket before WSAStartup", plat::socket(PLAT_AF_IPX, PLAT_SOCK_DGRAM, PLAT_NSPROTO_IPX), PLAT_INVALID_SOCKET);
    check("socket before WSAStartup: error", plat::WSAGetLastError(), PLAT_WSANOTINITIALISED);
    check("WSACleanup before WSAStartup", plat::WSACleanup(), -1);
    {
        plat::WSADATA d0;
        check("WSAStartup(0000)", plat::WSAStartup(0, &d0), PLAT_WSAVERNOTSUPPORTED);
        check("WSAStartup(0101, null)", plat::WSAStartup(0x0101, 0), PLAT_WSAEFAULT);
        check("WSAStartup(0201): 1.1", plat::WSAStartup(0x0201, &d0) == 0 && d0.wVersion == 0x0101, 1);
        check("  its iMaxUdpDg", d0.iMaxUdpDg, 65467);
        plat::WSACleanup();
    }
    check("htons(0x6445)", plat::htons(0x6445), 0x4564);
#endif
    plat::WSADATA wd;
    check("WSAStartup(0101)", plat::WSAStartup(0x0101, &wd), 0);
    check("  wVersion", wd.wVersion, 0x0101);
    // WSAGetLastError is GetLastError
    plat::WSASetLastError(12345);
    check("WSASetLastError -> GetLastError", plat::GetLastError(), 12345);
    plat::SetLastError(54321);
    check("SetLastError -> WSAGetLastError", plat::WSAGetLastError(), 54321);
    // refusals
    plat::WSASetLastError(0);
    check("socket(AF_INET)", plat::socket(PLAT_AF_INET, PLAT_SOCK_DGRAM, 17), PLAT_INVALID_SOCKET);
    check("socket(AF_INET): error", plat::WSAGetLastError(), PLAT_WSAEAFNOSUPPORT);
#if defined(_WIN32)
    {
        ::WSADATA rd;
        ::WSAStartup(0x0202, &rd);
        ::WSASetLastError(0);
        SOCKET u = ::socket(6, SOCK_DGRAM, 1000);                    // real AF_IPX: no IPX on this Windows
        int real_err = ::WSAGetLastError();
        if (u != INVALID_SOCKET) { ::closesocket(u); printf("  note: real Winsock has IPX here\n"); }
        else check("  (real Winsock's socket(AF_IPX) error: the same)", PLAT_WSAEAFNOSUPPORT, real_err);
    }
#endif
    check("socket(AF_IPX, SOCK_STREAM)", plat::socket(PLAT_AF_IPX, PLAT_SOCK_STREAM, PLAT_NSPROTO_IPX), PLAT_INVALID_SOCKET);
    check("socket(AF_IPX, SOCK_STREAM): error", plat::WSAGetLastError(), PLAT_WSAESOCKTNOSUPPORT);

    // the game's socket, as ipx_open makes it
    plat::SOCKET s = plat::socket(PLAT_AF_IPX, PLAT_SOCK_DGRAM, PLAT_NSPROTO_IPX);
    check("socket(AF_IPX, SOCK_DGRAM, NSPROTO_IPX)", s, 0x100);
    check("  an IPX socket", plat::net_is_ipx(s), 1);
    IpxAddr sa = {};
    sa.family = PLAT_AF_IPX;
    sa.socket = k_ipx_socket;
    plat::WSASetLastError(777);
    check("bind", plat::bind(s, &sa, 14), 0);
    check("  error left alone", plat::WSAGetLastError(), 777);
    IpxAddr me;
    int len = 13;
    check("getsockname, length 13", plat::getsockname(s, &me, &len), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSAEFAULT);
    len = 14;
    memset(&me, 0xcc, sizeof me);
    check("getsockname", plat::getsockname(s, &me, &len), 0);
    uint8_t node[6];
    plat::net_node(node);
    check("  length", len, 14);
    check("  family", me.family, 6);
    check("  network 0", me.net[0] | me.net[1] | me.net[2] | me.net[3], 0);
    check("  node", memcmp(me.node, node, 6), 0);
    check("  node not broadcast", me.node[0] & 1, 0);
    check("  socket", me.socket, k_ipx_socket);
    int on = 1;
    check("setsockopt SO_REUSEADDR", plat::setsockopt(s, PLAT_SOL_SOCKET, PLAT_SO_REUSEADDR, (const char*)&on, 4), 0);
    check("setsockopt SO_BROADCAST", plat::setsockopt(s, PLAT_SOL_SOCKET, PLAT_SO_BROADCAST, (const char*)&on, 4), 0);
    plat::DWORD arg = 1;
    check("ioctlsocket FIONBIO", plat::ioctlsocket(s, (plat::LONG)PLAT_FIONBIO, &arg), 0);
    arg = 99;
    check("ioctlsocket FIONREAD, nothing", plat::ioctlsocket(s, (plat::LONG)PLAT_FIONREAD, &arg), 0);
    check("  count", arg, 0);
    check("ioctlsocket 0x1234", plat::ioctlsocket(s, 0x1234, &arg), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSAEOPNOTSUPP);
    char buf[2048];
    IpxAddr from;
    int fl = 14;
    check("recvfrom, nothing", plat::recvfrom(s, buf, 518, 0, &from, &fl), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSAEWOULDBLOCK);
#if defined(_WIN32)
    {
        // the same on real Winsock (an AF_INET UDP socket, non-blocking): recvfrom, FIONREAD, a short getsockname,
        // a bad ioctl
        SOCKET u = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        u_long nb = 1;
        ::ioctlsocket(u, FIONBIO, &nb);
        sockaddr_in x = {}; x.sin_family = AF_INET; x.sin_addr.s_addr = k_loopback;
        ::bind(u, (sockaddr*)&x, sizeof x);
        int xl = sizeof x;
        int rr = ::recvfrom(u, buf, 518, 0, (sockaddr*)&x, &xl);
        check("  (real Winsock: recvfrom, nothing)", rr, -1);
        check("  (real Winsock: its error)", ::WSAGetLastError(), PLAT_WSAEWOULDBLOCK);
        u_long cnt = 99;
        check("  (real Winsock: FIONREAD, nothing)", ::ioctlsocket(u, FIONREAD, &cnt), 0);
        check("  (real Winsock: count)", cnt, 0);
        xl = sizeof x - 1;
        check("  (real Winsock: getsockname, short length)", ::getsockname(u, (sockaddr*)&x, &xl), -1);
        check("  (real Winsock: its error)", ::WSAGetLastError(), PLAT_WSAEFAULT);
        check("  (real Winsock: ioctlsocket 0x1234)", ::ioctlsocket(u, 0x1234, &cnt), -1);
        check("  (real Winsock: its error)", ::WSAGetLastError(), PLAT_WSAEOPNOTSUPP);
        check("  (real Winsock: closesocket)", ::closesocket(u), 0);
        check("  (real Winsock: closesocket again)", ::closesocket(u), -1);
        check("  (real Winsock: its error)", ::WSAGetLastError(), PLAT_WSAENOTSOCK);
        check("  (real Winsock: recvfrom after close)", ::recvfrom(u, buf, 518, 0, 0, 0), -1);
        check("  (real Winsock: its error)", ::WSAGetLastError(), PLAT_WSAENOTSOCK);
    }
#endif
    // a broadcast to its own socket number: IPX hands it back to the sender
    std::vector<uint8_t> msg(518);
    for (int i = 0; i < 518; i++) msg[i] = (uint8_t)(i * 13 + 1);
    IpxAddr bc = {};
    bc.family = PLAT_AF_IPX;
    memset(bc.node, 0xff, 6);
    bc.socket = k_ipx_socket;
    check("sendto broadcast 518 bytes", plat::sendto(s, (const char*)msg.data(), 518, 0, &bc, 14), 518);
    check("ioctlsocket FIONREAD (its own broadcast)", plat::ioctlsocket(s, (plat::LONG)PLAT_FIONREAD, &arg), 0);
    check("  count", arg, 518);
    memset(&from, 0, sizeof from);
    fl = 14;
    memset(buf, 0, sizeof buf);
    check("recvfrom into 100 bytes", plat::recvfrom(s, buf, 100, 0, &from, &fl), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSAEMSGSIZE);
    check("  first 100 bytes", memcmp(buf, msg.data(), 100), 0);
    check("  byte 100 untouched", buf[100], 0);
    check("  fromlen", fl, 14);
    check("  from: family", from.family, 6);
    check("  from: its own node", memcmp(from.node, node, 6), 0);
    check("  from: socket", from.socket, k_ipx_socket);
    // the LAN copy of that broadcast comes back over the network (or doesn't): dropped as our own either way
    sleep_ms(100);
    plat::net_pump();
    check("ioctlsocket FIONREAD (our broadcast back from the LAN: dropped)", plat::ioctlsocket(s, (plat::LONG)PLAT_FIONREAD, &arg), 0);
    check("  count", arg, 0);
    fl = 14;
    check("recvfrom, nothing", plat::recvfrom(s, buf, 518, 0, &from, &fl), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSAEWOULDBLOCK);
    IpxAddr other = bc;
    for (int i = 0; i < 6; i++) other.node[i] = (uint8_t)(0x20 + i);
    check("sendto a node not met (1 byte)", plat::sendto(s, (const char*)msg.data(), 1, 0, &other, 14), 1);
    check("sendto 1025 bytes (over the emulation's largest: not sent, as before)", plat::sendto(s, buf, 1025, 0, &other, 14), 1025);
    // a second socket: the known port is taken by the first, so a spare one
    plat::SOCKET s2 = plat::socket(PLAT_AF_IPX, PLAT_SOCK_DGRAM, PLAT_NSPROTO_IPX);
    check("a second socket", s2, 0x104);
    check("  bind (on a spare UDP port)", plat::bind(s2, &sa, 14), 0);
    check("  bind again", plat::bind(s2, &sa, 14), -1);
    check("  error (the OS's)", plat::WSAGetLastError(), PLAT_WSAEINVAL);
    check("closesocket", plat::closesocket(s2), 0);
    check("closesocket again", plat::closesocket(s2), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSAENOTSOCK);
    fl = 14;
    check("recvfrom after close", plat::recvfrom(s2, buf, 518, 0, &from, &fl), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSAENOTSOCK);
    check("sendto after close", plat::sendto(s2, buf, 8, 0, &bc, 14), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSAENOTSOCK);
    check("ioctlsocket after close", plat::ioctlsocket(s2, (plat::LONG)PLAT_FIONREAD, &arg), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSAENOTSOCK);
    check("getsockname after close", plat::getsockname(s2, &me, &len), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSAENOTSOCK);
    check("the lowest free value again", plat::socket(PLAT_AF_IPX, PLAT_SOCK_DGRAM, PLAT_NSPROTO_IPX), 0x104);
    // a second WSAStartup, then two WSACleanups: the last one closes every socket
    check("WSAStartup again", plat::WSAStartup(0x0101, &wd), 0);
    check("WSACleanup (1 of 2)", plat::WSACleanup(), 0);
    check("  sockets still open", plat::net_is_ipx(s) && plat::net_is_ipx(0x104), 1);
    check("WSACleanup (2 of 2)", plat::WSACleanup(), 0);
    check("  sockets closed", plat::net_is_ipx(s) || plat::net_is_ipx(0x104), 0);
    fl = 14;
    check("recvfrom after the last WSACleanup", plat::recvfrom(s, buf, 518, 0, &from, &fl), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSANOTINITIALISED);
    check("WSACleanup once more", plat::WSACleanup(), -1);
    check("  error", plat::WSAGetLastError(), PLAT_WSANOTINITIALISED);
    (void)port;
}

// =============================================================================================================
// 3. two processes
// =============================================================================================================
static const int k_sizes[] = {1, 518, 1024};
static void fill(uint8_t* p, int n, int salt) { for (int i = 0; i < n; i++) p[i] = (uint8_t)(i * 31 + salt); }

#if defined(_WIN32)
typedef HANDLE Child;
static Child spawn(const char* self, const std::string& args) {
    std::string cmd = fmt("\"%s\" %s", self, args.c_str());
    STARTUPINFOA si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (!::CreateProcessA(self, &cmd[0], 0, 0, FALSE, 0, 0, 0, &si, &pi)) return 0;
    ::CloseHandle(pi.hThread);
    return pi.hProcess;
}
static bool finished(Child c, int* code) {
    if (::WaitForSingleObject(c, 0) != WAIT_OBJECT_0) return false;
    DWORD x = 0;
    ::GetExitCodeProcess(c, &x);
    ::CloseHandle(c);
    *code = (int)x;
    return true;
}
static void kill_child(Child c) { ::TerminateProcess(c, 99); ::CloseHandle(c); }
#else
typedef pid_t Child;
static Child spawn(const char*, const std::string& args) {
    std::vector<std::string> parts;
    size_t at = 0;
    while (at < args.size()) {
        size_t sp = args.find(' ', at);
        if (sp == std::string::npos) sp = args.size();
        parts.push_back(args.substr(at, sp - at));
        at = sp + 1;
    }
    pid_t p = fork();
    if (p == 0) {
        std::vector<char*> av;
        av.push_back((char*)"net_test");
        for (auto& s : parts) av.push_back(&s[0]);
        av.push_back(0);
        execv("/proc/self/exe", av.data());
        _exit(98);
    }
    return p;
}
static bool finished(Child c, int* code) {
    int st = 0;
    if (waitpid(c, &st, WNOHANG) != c) return false;
    *code = WIFEXITED(st) ? WEXITSTATUS(st) : 97;
    return true;
}
static void kill_child(Child c) { kill(c, SIGKILL); int st; waitpid(c, &st, 0); }
#endif

// The child: pings the parent with each size (the first a broadcast: it doesn't know the parent's node yet), and
// checks each answer. Exit code: its mismatches (+100 when it never heard back).
static int child(const char* mode, uint16_t port) {
    plat::Host h = {0, 0, &log_host};
    plat::set_host(h);
    bool client = !strcmp(mode, "client");
    bool c = plat::net_configure(port, client ? fmt("127.0.0.1:%u", port).c_str() : "");
    check("child: a client of the host", c, client);
    plat::WSADATA wd;
    plat::WSAStartup(0x0101, &wd);
    plat::SOCKET s = plat::socket(plat::PLAT_AF_IPX, plat::PLAT_SOCK_DGRAM, plat::PLAT_NSPROTO_IPX);
    IpxAddr sa = {};
    sa.family = plat::PLAT_AF_IPX;
    sa.socket = k_ipx_socket;
    check("child: bind", plat::bind(s, &sa, 14), 0);
    uint8_t me[6];
    plat::net_node(me);
    IpxAddr to = sa;
    memset(to.node, 0xff, 6);                          // the first: a broadcast
    bool heard = false;
    int echoes = 0, broadcasts = 0;
    for (int k = 0; k < 3; k++) {
        const int sz = k_sizes[k];
        uint8_t out[1024], in[1100];
        fill(out, sz, k + 1);
        out[0] = (uint8_t)('a' + k);
        const bool bcast = to.node[0] == 0xff;
        check(fmt("child: sendto %d bytes", sz), plat::sendto(s, (const char*)out, sz, 0, &to, 14), sz);
        broadcasts += bcast;
        uint64_t sent_at = ms_now();
        bool got = false;
        for (uint64_t until = ms_now() + 3000; !got && ms_now() < until; sleep_ms(1)) {
            plat::DWORD n = 0;
            plat::net_pump();
            if (plat::ioctlsocket(s, (plat::LONG)plat::PLAT_FIONREAD, &n) != 0 || n == 0) {
                if (bcast && ms_now() - sent_at >= 500) {       // (a lost broadcast: again)
                    plat::sendto(s, (const char*)out, sz, 0, &to, 14);
                    broadcasts++;
                    sent_at = ms_now();
                }
                continue;
            }
            IpxAddr from = {};
            int fl = 14;
            int r = plat::recvfrom(s, (char*)in, sizeof in, 0, &from, &fl);
            if (r < 0) { check("child: recvfrom after FIONREAD", plat::WSAGetLastError(), 0); continue; }
            if (!memcmp(from.node, me, 6)) { echoes++; continue; }   // its own broadcast, handed back
            if (r > 0 && in[0] != (uint8_t)('A' + k)) continue;     // (a second answer to a resent ping)
            check(fmt("child: FIONREAD for the %d-byte answer", sz), n, sz);
            check(fmt("child: recvfrom the %d-byte answer", sz), r, sz);
            uint8_t want[1024];
            fill(want, sz, k + 101);
            want[0] = (uint8_t)('A' + k);
            check(fmt("child: the %d-byte answer's bytes", sz), memcmp(in, want, sz), 0);
            check("child: fromlen", fl, 14);
            check("child: from socket", from.socket, k_ipx_socket);
            memcpy(to.node, from.node, 6);             // the parent's node: the rest go straight to it
            got = heard = true;
        }
        if (!got) { printf("  child (%s): no answer to the %d-byte ping\n", mode, sz); g_bad++; break; }
    }
    check("child: each of its broadcasts handed back to it", echoes, broadcasts);
    if (broadcasts > 1) printf("  child (%s): the first ping was sent %d times\n", mode, broadcasts);
    plat::closesocket(s);
    plat::WSACleanup();
    return g_bad + (heard ? 0 : 100);
}

// The parent: the game on the known port; answers every ping (unicast, to the sender's node) until the child ends.
static void two_processes(const char* self, uint16_t port) {
    for (const char* mode : {"client", "lan"}) {
        printf("- two processes: the child %s\n", !strcmp(mode, "client") ? "playing through this one as its host"
                                                                        : "on the LAN (broadcast, a spare port)");
        plat::net_configure(port, "");
        plat::WSADATA wd;
        plat::WSAStartup(0x0101, &wd);
        plat::SOCKET s = plat::socket(plat::PLAT_AF_IPX, plat::PLAT_SOCK_DGRAM, plat::PLAT_NSPROTO_IPX);
        IpxAddr sa = {};
        sa.family = plat::PLAT_AF_IPX;
        sa.socket = k_ipx_socket;
        check("parent: bind", plat::bind(s, &sa, 14), 0);
        Child c = spawn(self, fmt("-child %s %u%s", mode, port, g_verbose ? " -v" : ""));
        if (!c) { printf("  can't start the child\n"); g_bad++; return; }
        int code = -1, answered = 0;
        uint64_t until = ms_now() + 20000;
        while (!finished(c, &code)) {
            if (ms_now() > until) { kill_child(c); printf("  the child hung\n"); code = 999; break; }
            plat::net_pump();
            plat::DWORD n = 0;
            if (plat::ioctlsocket(s, (plat::LONG)plat::PLAT_FIONREAD, &n) != 0 || n == 0) { sleep_ms(1); continue; }
            uint8_t in[1100];
            IpxAddr from = {};
            int fl = 14;
            int r = plat::recvfrom(s, (char*)in, sizeof in, 0, &from, &fl);
            if (r <= 0) continue;
            int k = in[0] - 'a';
            if (k < 0 || k > 2 || r != k_sizes[k]) continue;   // (our own broadcasts, or not a ping)
            check(fmt("parent: FIONREAD for the %d-byte ping", r), n, r);
            uint8_t want[1024];
            fill(want, r, k + 1);
            want[0] = in[0];
            check(fmt("parent: the %d-byte ping's bytes", r), memcmp(in, want, r), 0);
            uint8_t out[1024];
            fill(out, r, k + 101);
            out[0] = (uint8_t)('A' + k);
            IpxAddr to = from;                             // straight back to the child's node
            check(fmt("parent: sendto the %d-byte answer", r), plat::sendto(s, (const char*)out, r, 0, &to, 14), r);
            answered++;
        }
        check(fmt("the child (%s): its mismatches", mode), code, 0);
        check(fmt("parent: pings answered (%s; a resent first ping answered twice is fine)", mode), answered >= 3, 1);
        plat::closesocket(s);
        plat::WSACleanup();
    }
}

// =============================================================================================================
static std::vector<std::string> read_lines(const char* path) {
    std::vector<std::string> v;
    FILE* f = fopen(path, "r");
    if (!f) return v;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        v.push_back(line);
    }
    fclose(f);
    return v;
}

int main(int argc, char** argv) {
    setvbuf(stdout, 0, _IONBF, 0);
    const char* save = 0;
    const char* expect = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) g_verbose = true;
        else if (!strcmp(argv[i], "-save") && i + 1 < argc) save = argv[++i];
        else if (!strcmp(argv[i], "-expect") && i + 1 < argc) expect = argv[++i];
    }
    for (int i = 1; i + 2 < argc; i++)
        if (!strcmp(argv[i], "-child")) return child(argv[i + 1], (uint16_t)atoi(argv[i + 2]));
    plat::Host h = {0, 0, &log_host};
    plat::set_host(h);
    // a test port of its own (never the game's 25669: a game may be running)
    const uint16_t port = (uint16_t)(40000 + (ms_now() ^ (uint64_t)plat::os::process_id() * 7919) % 20000);
    printf("net_test: UDP port %u for the IPX tests\n", port);

    // (the shims first: they check Winsock's state before anything started it)
    plat::net_configure(port, "");
    shims(port);

    std::vector<std::string> mine = primitives(k_plat);
#if defined(_WIN32)
    compare_transcripts("the primitive layer against real Winsock (127.0.0.1, broadcast)", mine, primitives(k_real));
#endif
    if (expect) {
        std::vector<std::string> want = read_lines(expect);
        if (want.empty()) { printf("  can't read %s\n", expect); g_bad++; }
        else compare_transcripts(fmt("the primitive layer against the transcript in %s", expect).c_str(), mine, want);
    }
    if (save) {
        FILE* f = fopen(save, "w");
        if (f) { for (auto& l : mine) fprintf(f, "%s\n", l.c_str()); fclose(f); printf("- transcript saved: %s\n", save); }
    }
    if (g_verbose) for (auto& l : mine) printf("    | %s\n", l.c_str());

    two_processes(argv[0], port);

    printf("net_test: %d checks, %d mismatches\n", g_checks, g_bad);
    return g_bad;
}
