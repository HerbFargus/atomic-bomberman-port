// bmport -- stage 2.8b3: the platform API's wsock32 part -- the game's IPX, carried over UDP. See plat.h.
//
// BM95.EXE imports 12 functions from WSOCK32, all by ordinal, all __stdcall, all reached by the rewrites
// (rw_net_drv.cpp, through the import thunks at 0x457df0..0x457e32):
//
//   ordinal  2 bind         3 closesocket   6 getsockname    9 htons         12 ioctlsocket   17 recvfrom
//           20 sendto      21 setsockopt   23 socket       111 WSAGetLastError  115 WSAStartup  116 WSACleanup
//
// BM95's only network play that still exists is IPX through Winsock (the others are serial and modem): one
// socket(AF_IPX, SOCK_DGRAM, NSPROTO_IPX) bound to IPX socket 0x6445; getsockname for its own network/node;
// SO_REUSEADDR, FIONBIO and SO_BROADCAST; sendto with a 6-byte header of its own (sequence, length) and up to
// 512 bytes, to a node or to the broadcast node ff:ff:ff:ff:ff:ff (finding games is a broadcast); FIONREAD then
// recvfrom to read. Each machine runs its own player and sends where it is, so it copes with internet latency.
// Windows dropped IPX long ago.
//
// Here an IPX socket is a UDP socket, port 25669 (= 0x6445). Each copy of the game gets a random IPX node. Every
// datagram carries a small header (Wire, below: unchanged since wire version 2, so this talks to older port
// builds) with the IPX source and destination, and a table of node -> UDP address is learned from what arrives.
//  - LAN, nothing to set: the game broadcasts everything, even in a match (~60 packets a second each).
//    Real broadcasts are lossy on Wi-Fi (lowest rate, never retried), so a broadcast goes straight to
//    every node already met, and out as a LAN broadcast only while nobody is known or once a second
//    (so new players find the game); a node that's getting our packets directly drops those copies.
//    Unicasts go to the learned address (or are broadcast when it isn't known yet; others drop them).
//  - Internet: the host forwards UDP 25669 on their router; everyone else sets [net] host=<address> in
//    bmport.ini. Those clients send everything to the host, and the host passes on what isn't for it
//    (broadcasts to every other client too), so only the host has to be reachable. A joining game only
//    listens for the host's broadcasts at first, so a client says hello to its host every second (which
//    also keeps its router's mapping open); clients not heard from for 30 s are forgotten.
//
// Semantics of the shims (checked by test/net_test.cpp, against real Winsock where the two can be compared):
//   - WSAStartup / WSACleanup keep Winsock's count: WSAStartup(v) with a null WSADATA: WSAEFAULT; a zero major
//     version: WSAVERNOTSUPPORTED (both returned, as Winsock); else 0. The WSADATA is what real Winsock writes:
//     wVersion (1.0 / 1.1 as asked, 1.2 and up -> 1.1; 2.0..2.2 as asked, above -> 2.2), wHighVersion 2.2,
//     "WinSock 2.0", "Running", 1.x's limits (32767 sockets, 65467-byte datagrams; 2.x: 0); the rest of the
//     strings and lpVendorInfo untouched. Every
//     socket call before the first WSAStartup or after the last WSACleanup: SOCKET_ERROR / INVALID_SOCKET,
//     WSANOTINITIALISED; the last WSACleanup closes every socket still open (as Winsock). The OS side (Winsock
//     itself on Windows) is started once, underneath, and never cleaned up.
//   - WSAGetLastError is the thread's last error, the same one as the kernel32 shim's GetLastError (as on
//     Windows). Success leaves it alone.
//   - socket: only AF_IPX (6) is answered (anything else: WSAEAFNOSUPPORT, as Winsock without IPX); a type other
//     than SOCK_DGRAM: WSAESOCKTNOSUPPORT; the protocol isn't checked. The SOCKET values are the shims' own
//     (0x100 + 4n, lowest free first), never 0 or INVALID_SOCKET; Winsock's are other numbers (the game only
//     stores them). A value that isn't an open IPX socket: WSAENOTSOCK from every call (closesocket twice too).
//   - bind: takes the IPX socket number from the sockaddr_ipx (not checked); UDP 25669, or -- a second copy of
//     the game on this PC, or a client of a host -- any free port. Binding twice: WSAEINVAL (the OS's).
//   - getsockname: family 6, network 0, this copy's node, the bound IPX socket; a length under 14: WSAEFAULT.
//   - setsockopt: 0 (SO_REUSEADDR and SO_BROADCAST are already as needed). ioctlsocket: FIONBIO 0 (always
//     non-blocking underneath); FIONREAD: the size of the first datagram waiting for the game (0: none), as IPX's
//     datagram semantics; anything else WSAEOPNOTSUPP (Winsock's for an unknown command).
//   - sendto: always the length given (the UDP sends underneath are fire-and-forget, as IPX's); a broadcast to
//     its own socket number is also handed to the sender itself (IPX does). recvfrom: nothing waiting:
//     WSAEWOULDBLOCK; a buffer too small: the start, WSAEMSGSIZE, the rest gone (Winsock's datagram rule); the
//     sender as a sockaddr_ipx when *fromlen >= 14.
// Everything below the "OS primitives" line is the only OS-specific code; the rest runs the same on Windows and
// Linux, so the Windows sessions exercise what Linux runs. The session recorder (net.cpp) wraps these shims: a
// session replay answers from its recording and never reaches them, and osreplay.cpp's shadow replay wraps that.
#define _CRT_SECURE_NO_WARNINGS
#include "plat.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <errno.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <fcntl.h>
#include <netdb.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#endif
#ifdef htons
#undef htons
#endif

namespace plat {

namespace {

// ---- the IPX emulation's wire format (unchanged: older port builds read it) ---------------------------------
#pragma pack(push, 1)
struct IpxAddr {                     // sockaddr_ipx (wsipx.h)
    int16_t family;                  // AF_IPX = 6
    uint8_t net[4];
    uint8_t node[6];
    uint16_t socket;                 // network order
};
struct Wire {                        // what goes in each UDP datagram, then the payload
    uint32_t magic;                  // 'BMIP' (little-endian, as every i386)
    uint8_t version, flags;
    uint8_t src_node[6];
    uint16_t src_socket;             // network order, as IPX has it
    uint8_t dst_node[6];
    uint16_t dst_socket;
};
#pragma pack(pop)
static_assert(sizeof(IpxAddr) == 14, "sockaddr_ipx");
static_assert(sizeof(Wire) == 22, "the wire header");
const uint32_t k_magic = 0x50494d42;                   // "BMIP"
const uint8_t k_version = 2;
const uint8_t F_VIA_RELAY = 1;                         // a client of a host: the host passes it on
const uint8_t F_HELLO = 2;                             // a client telling its host it's there (not for the game)
const uint8_t F_LAN_BCAST = 4;                         // a real LAN broadcast (the direct copies are the same)
const uint8_t k_broadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
const int k_max_payload = 1024;
const uint16_t k_default_port = 25669;

uint16_t g_port = k_default_port;
uint8_t g_node[6];
bool g_node_made;
os::Addr4 g_relay;                                     // the host, for a client ([net] host=)
bool g_client;
int g_started;                                         // WSAStartup's count

struct Packet { uint8_t src_node[6]; uint16_t src_socket; std::vector<uint8_t> data; };
struct Sock {
    os::sock_t udp = -1;
    uint16_t ipx_socket = 0;                           // network order
    std::deque<Packet> inbox;                          // for the game
};
std::map<SOCKET, Sock*> g_socks;
// traffic, logged every 5 s while a socket is open: game packets sent (broadcast / direct), delivered
// to the game, and passed on for clients
int g_sent_b, g_sent_d, g_got, g_forwarded, g_echoed, g_lan_bcasts;
size_t g_sent_bytes, g_got_bytes;
uint64_t g_lan_bcast_at;
struct Peer { os::Addr4 addr; bool via_relay; uint64_t seen, direct_seen; };
std::map<std::string, Peer> g_peers;                   // node -> where it was last heard from

std::recursive_mutex& lock() {
    static std::recursive_mutex* m = new std::recursive_mutex;   // (never destroyed: no exit-order trouble)
    return *m;
}
typedef std::lock_guard<std::recursive_mutex> Guard;

#define NET_LOG(...) do { if (plat::host().log) plat::host().log(__VA_ARGS__); } while (0)

inline void set_err(int e) { SetLastError((DWORD)e); }
inline uint16_t be16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }   // (i386: host order is little)
uint64_t now_ms() {                                    // a monotonic millisecond clock (GetTickCount64's use)
    return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void make_node() {                                     // a random node: what the game knows this copy by
    if (g_node_made) return;
    g_node_made = true;
    uint64_t r = (uint64_t)std::chrono::high_resolution_clock::now().time_since_epoch().count() ^
                 ((uint64_t)os::process_id() << 32) ^ now_ms() * 0x9e3779b97f4a7c15ull;
    for (int i = 0; i < 6; i++) { r = r * 6364136223846793005ull + 1442695040888963407ull; g_node[i] = (uint8_t)(r >> 56); }
    g_node[0] &= 0xfe;                                 // never the broadcast node
}

std::string key(const uint8_t* node) { return std::string((const char*)node, 6); }
std::string addr_str(const os::Addr4& a) {
    const uint8_t* b = (const uint8_t*)&a.ip;
    char s[32];
    snprintf(s, sizeof s, "%u.%u.%u.%u:%u", b[0], b[1], b[2], b[3], be16(a.port));
    return s;
}
std::string node_str(const uint8_t* n) {
    char s[32]; snprintf(s, sizeof s, "%02x:%02x:%02x:%02x:%02x:%02x", n[0], n[1], n[2], n[3], n[4], n[5]);
    return s;
}

void send_raw(Sock* s, const Wire& w, const uint8_t* data, int len, const os::Addr4& to) {
    uint8_t buf[sizeof(Wire) + k_max_payload];
    if (len > k_max_payload) return;
    memcpy(buf, &w, sizeof w);
    if (len) memcpy(buf + sizeof w, data, len);
    int err;
    os::udp_sendto(s->udp, buf, (int)sizeof w + len, to, &err);
}

void lan_broadcast(Sock* s, const Wire& w, const uint8_t* data, int len) {
    os::Addr4 to;
    to.ip = 0xffffffffu;                               // INADDR_BROADCAST
    to.port = be16(g_port);
    send_raw(s, w, data, len, to);
}

// Read every waiting datagram: keep what is for the game, pass on what a host should.
void pump(Sock* s) {
    for (;;) {
        uint8_t buf[sizeof(Wire) + k_max_payload];
        os::Addr4 from;
        int err = 0;
        int n = os::udp_recvfrom(s->udp, buf, sizeof buf, &from, &err);
        if (n < 0) {
            if (err == PLAT_WSAECONNRESET) continue;     // an ICMP "unreachable" from an earlier send
            break;
        }
        if (n < (int)sizeof(Wire)) continue;
        Wire w; memcpy(&w, buf, sizeof w);
        if (w.magic != k_magic) continue;
        if (w.version != k_version) {
            static bool told;
            if (!told) { told = true; NET_LOG("net: %s runs a different port build (wire version %u, ours %u): "
                                              "ignored -- give both PCs the same dinput.dll", addr_str(from).c_str(),
                                              w.version, k_version); }
            continue;
        }
        if (!memcmp(w.src_node, g_node, 6)) continue;   // our own broadcast, back again
        const uint8_t* data = buf + sizeof w;
        int len = n - (int)sizeof w;

        std::string src = key(w.src_node);
        auto it = g_peers.find(src);
        bool via = (w.flags & F_VIA_RELAY) != 0;
        if (it == g_peers.end()) NET_LOG("net: met node %s at %s%s", node_str(w.src_node).c_str(), addr_str(from).c_str(),
                                         via ? " (a client of ours)" : "");
        // a host passing a client's packet on must not overwrite where that client really is
        uint64_t now = now_ms();
        if (it == g_peers.end()) it = g_peers.emplace(src, Peer{from, via, now, 0}).first;
        else if (!g_client) { it->second.addr = from; it->second.via_relay = via; }
        it->second.seen = now;
        if (!(w.flags & F_LAN_BCAST)) it->second.direct_seen = now;
        else if (it->second.direct_seen && now - it->second.direct_seen < 2000) continue;   // had it directly

        if (w.flags & F_HELLO) continue;                // only to be met
        bool bcast = !memcmp(w.dst_node, k_broadcast, 6);
        bool mine = !memcmp(w.dst_node, g_node, 6);
        // the host's job: pass on its clients' packets that aren't (only) for it
        if (via && !g_client) {
            Wire fw = w;
            fw.flags = 0;
            if (bcast) {
                for (auto& p : g_peers)
                    if (p.first != src) { send_raw(s, fw, data, len, p.second.addr); g_forwarded++; }
            } else if (!mine) {
                auto d = g_peers.find(key(w.dst_node));
                if (d != g_peers.end()) { send_raw(s, fw, data, len, d->second.addr); g_forwarded++; }
            }
        }
        if ((bcast || mine) && (w.dst_socket == s->ipx_socket)) {
            Packet p;
            memcpy(p.src_node, w.src_node, 6);
            p.src_socket = w.src_socket;
            p.data.assign(data, data + len);
            s->inbox.push_back(std::move(p));
            g_got++; g_got_bytes += len;
        }
    }
}

Sock* find(SOCKET s) {
    auto it = g_socks.find(s);
    return it == g_socks.end() ? 0 : it->second;
}

// The checks every socket call starts with: Winsock started, an open IPX socket.
Sock* checked(SOCKET so) {
    if (!g_started) { set_err(PLAT_WSANOTINITIALISED); return 0; }
    Sock* s = find(so);
    if (!s) set_err(PLAT_WSAENOTSOCK);
    return s;
}

void close_sock(SOCKET so, Sock* s) {
    int err;
    os::udp_close(s->udp, &err);
    delete s;
    g_socks.erase(so);
    NET_LOG("net: the game closed its IPX socket");
}
}  // namespace

// ======================================================================================================
// the shims
// ======================================================================================================

// ---- Winsock itself ---------------------------------------------------------------------------------------
int PLAT_API WSAStartup(WORD version, WSADATA* data) {
    const int major = version & 0xff, minor = version >> 8;
    if (!data) return PLAT_WSAEFAULT;
    // (as Winsock: what it offers is written even when the version is refused; only these bytes: the rest of the
    // strings and lpVendorInfo are left as they were)
    WORD given = 0x0202;                               // 2.2 for 2.x above 2.2 and anything from 3 up
    if (major == 1) given = minor > 1 ? 0x0101 : version;
    else if (major == 2 && minor <= 2) given = version;
    data->wVersion = major == 0 ? 0x0202 : given;
    data->wHighVersion = 0x0202;
    strcpy(data->szDescription, "WinSock 2.0");
    strcpy(data->szSystemStatus, "Running");
    const bool v1 = major == 1;
    data->iMaxSockets = v1 ? 32767 : 0;                // (Winsock 1.x's limits; 2.x gives 0)
    data->iMaxUdpDg = v1 ? 65467 : 0;
    if (major == 0) return PLAT_WSAVERNOTSUPPORTED;
    int err = 0;
    if (!os::net_startup(&err)) return PLAT_WSASYSNOTREADY;
    Guard g(lock());
    g_started++;
    return 0;
}

int PLAT_API WSACleanup() {
    Guard g(lock());
    if (!g_started) { set_err(PLAT_WSANOTINITIALISED); return PLAT_SOCKET_ERROR; }
    if (--g_started == 0)                              // the last one: every socket goes
        while (!g_socks.empty()) close_sock(g_socks.begin()->first, g_socks.begin()->second);
    return 0;
}

int PLAT_API WSAGetLastError() { return (int)GetLastError(); }
void PLAT_API WSASetLastError(int e) { SetLastError((DWORD)e); }
uint16_t PLAT_API htons(uint16_t v) { return be16(v); }

// ---- the IPX socket ---------------------------------------------------------------------------------------
SOCKET PLAT_API socket(int af, int type, int) {
    Guard g(lock());
    if (!g_started) { set_err(PLAT_WSANOTINITIALISED); return PLAT_INVALID_SOCKET; }
    if (af != PLAT_AF_IPX) { set_err(PLAT_WSAEAFNOSUPPORT); return PLAT_INVALID_SOCKET; }
    if (type != PLAT_SOCK_DGRAM) { set_err(PLAT_WSAESOCKTNOSUPPORT); return PLAT_INVALID_SOCKET; }
    int err = 0;
    os::sock_t u = os::udp_open(&err);
    if (u == -1) { set_err(err); return PLAT_INVALID_SOCKET; }
    make_node();
    SOCKET id = 0x100;
    while (g_socks.count(id)) id += 4;
    Sock* s = new Sock;
    s->udp = u;
    g_socks[id] = s;
    NET_LOG("net: the game opened an IPX socket (UDP underneath)");
    return id;
}

int PLAT_API bind(SOCKET so, const void* a, int) {
    Guard g(lock());
    Sock* s = checked(so);
    if (!s) return PLAT_SOCKET_ERROR;
    const IpxAddr* ia = (const IpxAddr*)a;
    s->ipx_socket = ia->socket;
    os::Addr4 me = {0, be16(g_port)};
    int err = 0;
    // a client of a host can be on any port (the host learns it); everyone else takes the known one,
    // or -- a second copy of the game on this PC -- any free port, as a client it then has to be
    if (g_client || os::udp_bind(s->udp, me, &err) != 0) {
        me.port = 0;
        if (os::udp_bind(s->udp, me, &err) != 0) { set_err(err); return PLAT_SOCKET_ERROR; }
        if (!g_client) NET_LOG("net: UDP %u is taken (another copy of the game?): on a spare port, LAN games "
                               "won't find this one -- give it [net] host= instead", g_port);
    }
    os::Addr4 got = {0, 0};
    os::udp_local(s->udp, &got, &err);
    NET_LOG("net: IPX socket %04x is UDP port %u, node %s%s", be16(s->ipx_socket), be16(got.port),
            node_str(g_node).c_str(), g_client ? (", through the host at " + addr_str(g_relay)).c_str() : "");
    return 0;
}

int PLAT_API getsockname(SOCKET so, void* a, int* len) {
    Guard g(lock());
    Sock* s = checked(so);
    if (!s) return PLAT_SOCKET_ERROR;
    if (*len < (int)sizeof(IpxAddr)) { set_err(PLAT_WSAEFAULT); return PLAT_SOCKET_ERROR; }
    IpxAddr* ia = (IpxAddr*)a;
    memset(ia, 0, sizeof *ia);
    ia->family = PLAT_AF_IPX;
    memcpy(ia->node, g_node, 6);
    ia->socket = s->ipx_socket;
    *len = sizeof *ia;
    return 0;
}

int PLAT_API setsockopt(SOCKET so, int, int, const char*, int) {
    Guard g(lock());
    if (!checked(so)) return PLAT_SOCKET_ERROR;
    return 0;                                         // SO_REUSEADDR, SO_BROADCAST: already as needed
}

int PLAT_API ioctlsocket(SOCKET so, LONG cmd, DWORD* arg) {
    Guard g(lock());
    Sock* s = checked(so);
    if (!s) return PLAT_SOCKET_ERROR;
    if ((uint32_t)cmd == PLAT_FIONBIO) return 0;      // always non-blocking underneath
    if ((uint32_t)cmd == PLAT_FIONREAD) {
        pump(s);
        *arg = s->inbox.empty() ? 0 : (DWORD)s->inbox.front().data.size();
        return 0;
    }
    set_err(PLAT_WSAEOPNOTSUPP);                      // (Winsock's for a command it doesn't know)
    return PLAT_SOCKET_ERROR;
}

int PLAT_API sendto(SOCKET so, const char* buf, int len, int, const void* to, int) {
    Guard g(lock());
    Sock* s = checked(so);
    if (!s) return PLAT_SOCKET_ERROR;
    const IpxAddr* ia = (const IpxAddr*)to;
    Wire w = {};
    w.magic = k_magic; w.version = k_version;
    w.flags = g_client ? F_VIA_RELAY : 0;
    memcpy(w.src_node, g_node, 6); w.src_socket = s->ipx_socket;
    memcpy(w.dst_node, ia->node, 6); w.dst_socket = ia->socket;
    bool bcast = !memcmp(ia->node, k_broadcast, 6);
    (bcast ? g_sent_b : g_sent_d)++;
    g_sent_bytes += len;
    if (bcast && ia->socket == s->ipx_socket) {
        // IPX hands a broadcast to every socket on the network, the sender's own included
        Packet p;
        memcpy(p.src_node, g_node, 6);
        p.src_socket = s->ipx_socket;
        p.data.assign((const uint8_t*)buf, (const uint8_t*)buf + len);
        s->inbox.push_back(std::move(p));
        g_echoed++;
    }
    if (g_client) {
        send_raw(s, w, (const uint8_t*)buf, len, g_relay);
    } else if (bcast) {
        for (auto& p : g_peers) send_raw(s, w, (const uint8_t*)buf, len, p.second.addr);
        uint64_t now = now_ms();
        if (g_peers.empty() || now - g_lan_bcast_at >= 1000) {
            Wire bw = w;
            bw.flags |= F_LAN_BCAST;
            lan_broadcast(s, bw, (const uint8_t*)buf, len);
            g_lan_bcast_at = now;
            g_lan_bcasts++;
        }
    } else {
        auto d = g_peers.find(key(ia->node));
        if (d != g_peers.end()) send_raw(s, w, (const uint8_t*)buf, len, d->second.addr);
        else lan_broadcast(s, w, (const uint8_t*)buf, len);   // not met yet: its owner picks it out
    }
    return len;
}

int PLAT_API recvfrom(SOCKET so, char* buf, int len, int, void* from, int* fromlen) {
    Packet p;
    {
        Guard g(lock());
        Sock* s = checked(so);
        if (!s) return PLAT_SOCKET_ERROR;
        pump(s);
        if (s->inbox.empty()) { set_err(PLAT_WSAEWOULDBLOCK); return PLAT_SOCKET_ERROR; }
        p = std::move(s->inbox.front());
        s->inbox.pop_front();
    }
    int n = (int)p.data.size() < len ? (int)p.data.size() : len;
    memcpy(buf, p.data.data(), n);
    if (from && fromlen && *fromlen >= (int)sizeof(IpxAddr)) {
        IpxAddr* ia = (IpxAddr*)from;
        memset(ia, 0, sizeof *ia);
        ia->family = PLAT_AF_IPX;
        memcpy(ia->node, p.src_node, 6);
        ia->socket = p.src_socket;
        *fromlen = sizeof *ia;
    }
    if (n < (int)p.data.size()) { set_err(PLAT_WSAEMSGSIZE); return PLAT_SOCKET_ERROR; }
    return n;
}

int PLAT_API closesocket(SOCKET so) {
    Guard g(lock());
    Sock* s = checked(so);
    if (!s) return PLAT_SOCKET_ERROR;
    close_sock(so, s);
    return 0;
}

// ---- the emulation's settings and pump ---------------------------------------------------------------------
bool net_configure(uint16_t port, const char* host_name) {
    Guard g(lock());
    make_node();
    g_port = port ? port : k_default_port;
    g_client = false;
    if (host_name && *host_name) {
        std::string given = host_name, h = given, p = std::to_string(g_port);
        size_t colon = given.rfind(':');
        if (colon != std::string::npos) { h = given.substr(0, colon); p = given.substr(colon + 1); }
        if (os::resolve_ipv4(h.c_str(), p.c_str(), &g_relay)) {
            g_client = true;
            NET_LOG("net: playing through the host at %s", addr_str(g_relay).c_str());
        } else {
            NET_LOG("net: can't resolve the host '%s': LAN only", given.c_str());
        }
    }
    return g_client;
}

uint16_t net_port() { return g_port; }
bool net_is_ipx(SOCKET s) { Guard g(lock()); return find(s) != 0; }
void net_node(uint8_t node[6]) { Guard g(lock()); make_node(); memcpy(node, g_node, 6); }

void net_pump() {
    Guard g(lock());
    if (g_socks.empty()) return;
    uint64_t now = now_ms();
    static uint64_t hello_at;
    for (auto& s : g_socks) {
        if (g_client && s.second->ipx_socket && now - hello_at >= 1000) {
            Wire w = {};
            w.magic = k_magic; w.version = k_version; w.flags = F_VIA_RELAY | F_HELLO;
            memcpy(w.src_node, g_node, 6); w.src_socket = s.second->ipx_socket;
            memcpy(w.dst_node, k_broadcast, 6); w.dst_socket = s.second->ipx_socket;
            send_raw(s.second, w, 0, 0, g_relay);
            hello_at = now;
        }
        pump(s.second);
    }
    static uint64_t stats_at;
    if (!stats_at) stats_at = now;
    if (now - stats_at >= 5000) {
        if (g_sent_b || g_sent_d || g_got || g_forwarded)
            NET_LOG("net: last 5 s: sent %d broadcast (%d as LAN broadcasts) + %d direct (%u bytes), "
                    "%d own broadcasts heard back, received %d (%u bytes), passed on %d; %u nodes known",
                    g_sent_b, g_lan_bcasts, g_sent_d, (unsigned)g_sent_bytes, g_echoed, g_got, (unsigned)g_got_bytes,
                    g_forwarded, (unsigned)g_peers.size());
        g_sent_b = g_sent_d = g_got = g_forwarded = g_echoed = g_lan_bcasts = 0; g_sent_bytes = g_got_bytes = 0;
        stats_at = now;
    }
    // (taken again: the pump above stamped peers after the first reading of the clock, and an unsigned
    // `now - seen` with seen later than now wraps to "silent for ages")
    now = now_ms();
    for (auto it = g_peers.begin(); it != g_peers.end();)
        if (now > it->second.seen && now - it->second.seen > 30000) {
            NET_LOG("net: node %s went quiet, forgotten", node_str((const uint8_t*)it->first.data()).c_str());
            it = g_peers.erase(it);
        } else {
            ++it;
        }
}

// ======================================================================================================
// the OS primitives
// ======================================================================================================
namespace os {

// errno -> Winsock's code (the POSIX side reports errors this way; shared so both builds compile it)
int wsa_from_errno(int e) {
    switch (e) {
    case EINTR: return PLAT_WSAEINTR;
    case EBADF: case ENOTSOCK: return PLAT_WSAENOTSOCK;
    case EACCES: case EPERM: return PLAT_WSAEACCES;
    case EFAULT: return PLAT_WSAEFAULT;
    case EINVAL: return PLAT_WSAEINVAL;
    case EMFILE: case ENFILE: return PLAT_WSAEMFILE;
    case EAGAIN: return PLAT_WSAEWOULDBLOCK;
#if EWOULDBLOCK != EAGAIN
    case EWOULDBLOCK: return PLAT_WSAEWOULDBLOCK;
#endif
    case EINPROGRESS: return PLAT_WSAEINPROGRESS;
    case EALREADY: return PLAT_WSAEALREADY;
    case EDESTADDRREQ: return PLAT_WSAEDESTADDRREQ;
    case EMSGSIZE: return PLAT_WSAEMSGSIZE;
    case EPROTOTYPE: return PLAT_WSAEPROTOTYPE;
    case ENOPROTOOPT: return PLAT_WSAENOPROTOOPT;
    case EPROTONOSUPPORT: return PLAT_WSAEPROTONOSUPPORT;
    case EOPNOTSUPP: return PLAT_WSAEOPNOTSUPP;
    case EAFNOSUPPORT: return PLAT_WSAEAFNOSUPPORT;
    case EADDRINUSE: return PLAT_WSAEADDRINUSE;
    case EADDRNOTAVAIL: return PLAT_WSAEADDRNOTAVAIL;
    case ENETDOWN: return PLAT_WSAENETDOWN;
    case ENETUNREACH: return PLAT_WSAENETUNREACH;
    case ENETRESET: return PLAT_WSAENETRESET;
    case ECONNABORTED: return PLAT_WSAECONNABORTED;
    case ECONNRESET: return PLAT_WSAECONNRESET;
    case ENOBUFS: case ENOMEM: return PLAT_WSAENOBUFS;
    case EISCONN: return PLAT_WSAEISCONN;
    case ENOTCONN: return PLAT_WSAENOTCONN;
    case ETIMEDOUT: return PLAT_WSAETIMEDOUT;
    case ECONNREFUSED: return PLAT_WSAECONNREFUSED;
    case EHOSTUNREACH: return PLAT_WSAEHOSTUNREACH;
#if defined(ESOCKTNOSUPPORT)
    case ESOCKTNOSUPPORT: return PLAT_WSAESOCKTNOSUPPORT;
#endif
#if defined(EPFNOSUPPORT)
    case EPFNOSUPPORT: return PLAT_WSAEPFNOSUPPORT;
#endif
#if defined(ESHUTDOWN)
    case ESHUTDOWN: return PLAT_WSAESHUTDOWN;
#endif
#if defined(EHOSTDOWN)
    case EHOSTDOWN: return PLAT_WSAEHOSTDOWN;
#endif
    default: return PLAT_WSAENETDOWN;                  // (anything else: "the network failed")
    }
}

namespace {
sockaddr_in to_sa(const Addr4& a) {
    sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = a.port;
    sa.sin_addr.s_addr = a.ip;
    return sa;
}
Addr4 from_sa(const sockaddr_in& sa) { return Addr4{(uint32_t)sa.sin_addr.s_addr, (uint16_t)sa.sin_port}; }
}  // namespace

bool resolve_ipv4(const char* host, const char* port, Addr4* out) {
    int err;
    if (!net_startup(&err)) return false;
    addrinfo hints, *res = 0;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (::getaddrinfo(host, port, &hints, &res) != 0 || !res) return false;
    *out = from_sa(*(const sockaddr_in*)res->ai_addr);
    ::freeaddrinfo(res);
    return true;
}

#if defined(_WIN32)
namespace {
inline int fail(int* err) { *err = ::WSAGetLastError(); return -1; }
inline ::SOCKET S(sock_t s) { return (::SOCKET)s; }
}  // namespace

bool net_startup(int* err) {
    static int rc = -1;
    if (rc < 0) { ::WSADATA wd; rc = ::WSAStartup(MAKEWORD(2, 2), &wd); }
    if (rc) *err = rc;
    return rc == 0;
}

sock_t udp_open(int* err) {
    if (!net_startup(err)) return -1;
    ::SOCKET u = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (u == INVALID_SOCKET) return fail(err);
    u_long nb = 1;
    ::ioctlsocket(u, FIONBIO, &nb);
    ::BOOL on = TRUE;
    ::setsockopt(u, SOL_SOCKET, SO_BROADCAST, (const char*)&on, sizeof on);
    // no WSAECONNRESET storms from ICMP port-unreachable replies
    ::DWORD off = FALSE, ret = 0;
    ::WSAIoctl(u, _WSAIOW(IOC_VENDOR, 12) /*SIO_UDP_CONNRESET*/, &off, sizeof off, 0, 0, &ret, 0, 0);
    return (sock_t)u;
}

int udp_bind(sock_t s, const Addr4& at, int* err) {
    sockaddr_in sa = to_sa(at);
    return ::bind(S(s), (const sockaddr*)&sa, sizeof sa) == 0 ? 0 : fail(err);
}

int udp_local(sock_t s, Addr4* at, int* err) {
    sockaddr_in sa;
    int len = sizeof sa;
    if (::getsockname(S(s), (sockaddr*)&sa, &len) != 0) return fail(err);
    *at = from_sa(sa);
    return 0;
}

int udp_sendto(sock_t s, const void* buf, int len, const Addr4& to, int* err) {
    sockaddr_in sa = to_sa(to);
    int n = ::sendto(S(s), (const char*)buf, len, 0, (const sockaddr*)&sa, sizeof sa);
    return n < 0 ? fail(err) : n;
}

int udp_recvfrom(sock_t s, void* buf, int len, Addr4* from, int* err) {
    sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    int fl = sizeof sa;
    int n = ::recvfrom(S(s), (char*)buf, len, 0, (sockaddr*)&sa, &fl);
    if (from) *from = from_sa(sa);
    return n < 0 ? fail(err) : n;
}

int udp_pending(sock_t s, uint32_t* n, int* err) {
    u_long v = 0;
    if (::ioctlsocket(S(s), FIONREAD, &v) != 0) return fail(err);
    *n = (uint32_t)v;
    return 0;
}

int udp_nonblocking(sock_t s, bool on, int* err) {
    u_long v = on ? 1 : 0;
    return ::ioctlsocket(S(s), FIONBIO, &v) == 0 ? 0 : fail(err);
}

int udp_option(sock_t s, int which, bool on, int* err) {
    ::BOOL v = on ? TRUE : FALSE;
    int opt = which == OPT_BROADCAST ? SO_BROADCAST : SO_REUSEADDR;
    return ::setsockopt(S(s), SOL_SOCKET, opt, (const char*)&v, sizeof v) == 0 ? 0 : fail(err);
}

int udp_close(sock_t s, int* err) { return ::closesocket(S(s)) == 0 ? 0 : fail(err); }

#else
namespace {
inline int fail(int* err) { *err = wsa_from_errno(errno); return -1; }
inline int fd(sock_t s) { return (int)s; }
}  // namespace

bool net_startup(int*) { return true; }

sock_t udp_open(int* err) {
    int u = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, IPPROTO_UDP);
    if (u < 0) return fail(err);
    int fl = ::fcntl(u, F_GETFL, 0);
    ::fcntl(u, F_SETFL, fl | O_NONBLOCK);
    int on = 1;
    ::setsockopt(u, SOL_SOCKET, SO_BROADCAST, &on, sizeof on);
    return (sock_t)u;                                  // (no ICMP errors on an unconnected UDP socket here)
}

int udp_bind(sock_t s, const Addr4& at, int* err) {
    sockaddr_in sa = to_sa(at);
    if (::bind(fd(s), (const sockaddr*)&sa, sizeof sa) == 0) return 0;
    return fail(err);
}

int udp_local(sock_t s, Addr4* at, int* err) {
    sockaddr_in sa;
    socklen_t len = sizeof sa;
    if (::getsockname(fd(s), (sockaddr*)&sa, &len) != 0) return fail(err);
    *at = from_sa(sa);
    return 0;
}

int udp_sendto(sock_t s, const void* buf, int len, const Addr4& to, int* err) {
    if (len < 0) { *err = PLAT_WSAEFAULT; return -1; }
    sockaddr_in sa = to_sa(to);
    ssize_t n;
    do n = ::sendto(fd(s), buf, (size_t)len, MSG_NOSIGNAL, (const sockaddr*)&sa, sizeof sa);
    while (n < 0 && errno == EINTR);
    return n < 0 ? fail(err) : (int)n;
}

int udp_recvfrom(sock_t s, void* buf, int len, Addr4* from, int* err) {
    if (len < 0) { *err = PLAT_WSAEFAULT; return -1; }
    sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    iovec iov = {buf, (size_t)len};
    msghdr m;
    memset(&m, 0, sizeof m);
    m.msg_name = &sa;
    m.msg_namelen = sizeof sa;
    m.msg_iov = &iov;
    m.msg_iovlen = 1;
    ssize_t n;
    do n = ::recvmsg(fd(s), &m, 0);
    while (n < 0 && errno == EINTR);
    if (n < 0) return fail(err);
    if (from) *from = from_sa(sa);
    if (m.msg_flags & MSG_TRUNC) { *err = PLAT_WSAEMSGSIZE; return -1; }   // (Winsock's rule for a cut datagram)
    return (int)n;
}

int udp_pending(sock_t s, uint32_t* n, int* err) {
    int v = 0;
    if (::ioctl(fd(s), FIONREAD, &v) != 0) return fail(err);
    *n = (uint32_t)v;
    return 0;
}

int udp_nonblocking(sock_t s, bool on, int* err) {
    int fl = ::fcntl(fd(s), F_GETFL, 0);
    if (fl < 0) return fail(err);
    return ::fcntl(fd(s), F_SETFL, on ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK)) == 0 ? 0 : fail(err);
}

int udp_option(sock_t s, int which, bool on, int* err) {
    int v = on ? 1 : 0;
    int opt = which == OPT_BROADCAST ? SO_BROADCAST : SO_REUSEADDR;
    return ::setsockopt(fd(s), SOL_SOCKET, opt, &v, sizeof v) == 0 ? 0 : fail(err);
}

int udp_close(sock_t s, int* err) { return ::close(fd(s)) == 0 ? 0 : fail(err); }
#endif
}  // namespace os
}  // namespace plat

// ======================================================================================================
// installing: BM95.EXE's wsock32 imports (by ordinal) -> the shims (the hook DLL; under net.cpp's session
// recorder and osreplay.cpp's shadow replay)
// ======================================================================================================
#if !defined(PLAT_STANDALONE)   // (the game's builds: the hook DLL, bmport.exe, the Linux bmport)
void* iat_patch_ordinal(const char* dll, int ordinal, void* replacement);
void logf(const char* fmt, ...);

void plat_install_wsock32() {
    static const struct { int ord; const char* name; void* fn; } k[] = {
        {2, "bind", (void*)&plat::bind},
        {3, "closesocket", (void*)&plat::closesocket},
        {6, "getsockname", (void*)&plat::getsockname},
        {9, "htons", (void*)&plat::htons},
        {12, "ioctlsocket", (void*)&plat::ioctlsocket},
        {17, "recvfrom", (void*)&plat::recvfrom},
        {20, "sendto", (void*)&plat::sendto},
        {21, "setsockopt", (void*)&plat::setsockopt},
        {23, "socket", (void*)&plat::socket},
        {111, "WSAGetLastError", (void*)&plat::WSAGetLastError},
        {115, "WSAStartup", (void*)&plat::WSAStartup},
        {116, "WSACleanup", (void*)&plat::WSACleanup},
    };
    int n = 0;
    const int total = (int)(sizeof k / sizeof k[0]);
    for (const auto& e : k)
        if (iat_patch_ordinal("wsock32.dll", e.ord, e.fn)) n++;
        else logf("plat: wsock32 #%d (%s) not imported?", e.ord, e.name);
    logf("plat: %d of %d wsock32 imports on the platform API (stage 2.8b3)", n, total);
}
#endif
