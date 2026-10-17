// bmport -- networking: the game's IPX, carried over UDP.
//
// BM95's only network play that still exists is IPX through Winsock (the others are serial and modem):
// one socket(AF_IPX, SOCK_DGRAM, NSPROTO_IPX) bound to IPX socket 0x6445; getsockname for its own
// network/node; SO_REUSEADDR, FIONBIO and SO_BROADCAST; sendto with a 6-byte header of its own (sequence,
// length) and up to 512 bytes, to a node or to the broadcast node ff:ff:ff:ff:ff:ff (finding games is a
// broadcast); FIONREAD then recvfrom to read. Each machine runs its own player and sends where it is,
// so it copes with internet latency. Windows dropped IPX long ago.
//
// Here those Winsock calls (imported by ordinal from WSOCK32) are answered for IPX sockets with a UDP
// socket, port 25669 (= 0x6445). Each copy of the game gets a random IPX node. Every datagram carries a
// small header (below) with the IPX source and destination, and a table of node -> UDP address is
// learned from what arrives.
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
// Anything that isn't an IPX socket goes to the real Winsock.
//
// Sessions (session.cpp): a recording keeps what these calls hand the game -- the socket, bind's result, its
// address (the node is random), each bytes-waiting answer, each datagram read (with its sender and error) -- and
// for each send its result and a fingerprint of where it went and what it said. A replay answers from that and
// touches no network: its socket is a stand-in, and a send whose fingerprint differs ends the replay there. So
// each copy of a network game replays on its own, its sends checked.
#define _CRT_SECURE_NO_WARNINGS
#include <winsock2.h>
#include <ws2tcpip.h>
#include "bmport.h"
#include "osreplay.h"
#include <stdio.h>
#include <string.h>
#include <deque>
#include <map>
#include <string>
#include <vector>

#pragma pack(push, 1)
struct IpxAddr {                     // sockaddr_ipx (wsipx.h)
    short family;                    // AF_IPX = 6
    uint8_t net[4];
    uint8_t node[6];
    uint16_t socket;                 // network order
};
struct Wire {                        // what goes in each UDP datagram, then the payload
    uint32_t magic;                  // 'BMIP'
    uint8_t version, flags;
    uint8_t src_node[6];
    uint16_t src_socket;             // network order, as IPX has it
    uint8_t dst_node[6];
    uint16_t dst_socket;
};
#pragma pack(pop)
static const uint32_t k_magic = 0x50494d42;            // "BMIP"
static const uint8_t k_version = 2;
static const uint8_t F_VIA_RELAY = 1;                  // a client of a host: the host passes it on
static const uint8_t F_HELLO = 2;                      // a client telling its host it's there (not for the game)
static const uint8_t F_LAN_BCAST = 4;                  // a real LAN broadcast (the direct copies are the same)
static const uint8_t k_broadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
static const int AF_IPX_ = 6, NSPROTO_IPX_ = 1000;

static uint16_t g_port = 25669;
static uint8_t g_node[6];
static sockaddr_in g_relay;                            // the host, for a client ([net] host=)
static bool g_client;

struct Packet { uint8_t src_node[6]; uint16_t src_socket; std::vector<uint8_t> data; };
struct Sock {
    SOCKET udp = INVALID_SOCKET;
    uint16_t ipx_socket = 0;                           // network order
    std::deque<Packet> inbox;                          // for the game
    bool stand_in = false;                             // a session replay's: no UDP socket behind it
};
static std::map<SOCKET, Sock*> g_socks;
// traffic, logged every 5 s while a socket is open: game packets sent (broadcast / direct), delivered
// to the game, and passed on for clients
static int g_sent_b, g_sent_d, g_got, g_forwarded, g_echoed, g_lan_bcasts;
static size_t g_sent_bytes, g_got_bytes;
static ULONGLONG g_lan_bcast_at;
struct Peer { sockaddr_in addr; bool via_relay; ULONGLONG seen, direct_seen; };
static std::map<std::string, Peer> g_peers;            // node -> where it was last heard from
static CRITICAL_SECTION g_cs;

static std::string key(const uint8_t* node) { return std::string((const char*)node, 6); }
static std::string addr_str(const sockaddr_in& a) {
    char s[64]; inet_ntop(AF_INET, &a.sin_addr, s, sizeof s);
    return std::string(s) + ":" + std::to_string(ntohs(a.sin_port));
}
static std::string node_str(const uint8_t* n) {
    char s[32]; sprintf(s, "%02x:%02x:%02x:%02x:%02x:%02x", n[0], n[1], n[2], n[3], n[4], n[5]);
    return s;
}

static void send_raw(Sock* s, const Wire& w, const uint8_t* data, int len, const sockaddr_in& to) {
    uint8_t buf[sizeof(Wire) + 1024];
    if (len > 1024) return;
    memcpy(buf, &w, sizeof w);
    if (len) memcpy(buf + sizeof w, data, len);
    sendto(s->udp, (const char*)buf, (int)sizeof w + len, 0, (const sockaddr*)&to, sizeof to);
}

static void lan_broadcast(Sock* s, const Wire& w, const uint8_t* data, int len) {
    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(g_port);
    to.sin_addr.s_addr = INADDR_BROADCAST;
    send_raw(s, w, data, len, to);
}

// Read every waiting datagram: keep what is for the game, pass on what a host should.
static void pump(Sock* s) {
    if (s->stand_in) return;
    for (;;) {
        uint8_t buf[sizeof(Wire) + 1024];
        sockaddr_in from; int fl = sizeof from;
        int n = recvfrom(s->udp, (char*)buf, sizeof buf, 0, (sockaddr*)&from, &fl);
        if (n < 0) {
            int e = WSAGetLastError();
            if (e == WSAECONNRESET) continue;            // an ICMP "unreachable" from an earlier send
            break;
        }
        if (n < (int)sizeof(Wire)) continue;
        Wire w; memcpy(&w, buf, sizeof w);
        if (w.magic != k_magic) continue;
        if (w.version != k_version) {
            static bool told;
            if (!told) { told = true; logf("net: %s runs a different port build (wire version %u, ours %u): "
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
        if (it == g_peers.end()) logf("net: met node %s at %s%s", node_str(w.src_node).c_str(), addr_str(from).c_str(),
                                      via ? " (a client of ours)" : "");
        // a host passing a client's packet on must not overwrite where that client really is
        ULONGLONG now = GetTickCount64();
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

void net_pump() {
    if (g_socks.empty()) return;
    EnterCriticalSection(&g_cs);
    ULONGLONG now = GetTickCount64();
    static ULONGLONG hello_at;
    for (auto& s : g_socks) {
        if (s.second->stand_in) continue;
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
    static ULONGLONG stats_at;
    if (!stats_at) stats_at = now;
    if (now - stats_at >= 5000) {
        if (g_sent_b || g_sent_d || g_got || g_forwarded)
            logf("net: last 5 s: sent %d broadcast (%d as LAN broadcasts) + %d direct (%zu bytes), "
                 "%d own broadcasts heard back, received %d (%zu bytes), passed on %d; %zu nodes known",
                 g_sent_b, g_lan_bcasts, g_sent_d, g_sent_bytes, g_echoed, g_got, g_got_bytes, g_forwarded, g_peers.size());
        g_sent_b = g_sent_d = g_got = g_forwarded = g_echoed = g_lan_bcasts = 0; g_sent_bytes = g_got_bytes = 0;
        stats_at = now;
    }
    // (taken again: the pump above stamped peers after the first reading of the clock, and an unsigned
    // `now - seen` with seen later than now wraps to "silent for ages")
    now = GetTickCount64();
    for (auto it = g_peers.begin(); it != g_peers.end();)
        if (now > it->second.seen && now - it->second.seen > 30000) {
            logf("net: node %s went quiet, forgotten", node_str((const uint8_t*)it->first.data()).c_str());
            it = g_peers.erase(it);
        } else {
            ++it;
        }
    LeaveCriticalSection(&g_cs);
}

static Sock* find(SOCKET s) {
    auto it = g_socks.find(s);
    return it == g_socks.end() ? 0 : it->second;
}

// ---- the Winsock calls -----------------------------------------------------------------------------
static SOCKET WINAPI my_socket(int af, int type, int proto) {
    if (af != AF_IPX_) return socket(af, type, proto);
    if (type != SOCK_DGRAM) { WSASetLastError(WSAESOCKTNOSUPPORT); return INVALID_SOCKET; }
    SOCKET u = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (u == INVALID_SOCKET) return u;
    u_long nb = 1; ioctlsocket(u, FIONBIO, &nb);
    BOOL on = TRUE; setsockopt(u, SOL_SOCKET, SO_BROADCAST, (const char*)&on, sizeof on);
    // no WSAECONNRESET storms from ICMP port-unreachable replies
    DWORD off = FALSE, ret = 0;
    WSAIoctl(u, _WSAIOW(IOC_VENDOR, 12) /*SIO_UDP_CONNRESET*/, &off, sizeof off, 0, 0, &ret, 0, 0);
    EnterCriticalSection(&g_cs);
    Sock* s = new Sock; s->udp = u;
    g_socks[u] = s;
    LeaveCriticalSection(&g_cs);
    logf("net: the game opened an IPX socket (UDP underneath)");
    session_net_opened();
    return u;
}

static int WINAPI my_bind(SOCKET so, const sockaddr* a, int len) {
    Sock* s = find(so);
    if (!s) return bind(so, a, len);
    const IpxAddr* ia = (const IpxAddr*)a;
    s->ipx_socket = ia->socket;
    sockaddr_in me = {};
    me.sin_family = AF_INET;
    me.sin_port = htons(g_port);
    // a client of a host can be on any port (the host learns it); everyone else takes the known one,
    // or -- a second copy of the game on this PC -- any free port, as a client it then has to be
    if (g_client || bind(s->udp, (const sockaddr*)&me, sizeof me) != 0) {
        me.sin_port = 0;
        if (bind(s->udp, (const sockaddr*)&me, sizeof me) != 0) return SOCKET_ERROR;
        if (!g_client) logf("net: UDP %u is taken (another copy of the game?): on a spare port, LAN games "
                            "won't find this one -- give it [net] host= instead", g_port);
    }
    sockaddr_in got; int gl = sizeof got;
    getsockname(s->udp, (sockaddr*)&got, &gl);
    logf("net: IPX socket %04x is UDP port %u, node %s%s", ntohs(s->ipx_socket), ntohs(got.sin_port),
         node_str(g_node).c_str(), g_client ? (", through the host at " + addr_str(g_relay)).c_str() : "");
    return 0;
}

static int WINAPI my_getsockname(SOCKET so, sockaddr* a, int* len) {
    Sock* s = find(so);
    if (!s) return getsockname(so, a, len);
    if (*len < (int)sizeof(IpxAddr)) { WSASetLastError(WSAEFAULT); return SOCKET_ERROR; }
    IpxAddr* ia = (IpxAddr*)a;
    memset(ia, 0, sizeof *ia);
    ia->family = AF_IPX_;
    memcpy(ia->node, g_node, 6);
    ia->socket = s->ipx_socket;
    *len = sizeof *ia;
    return 0;
}

static int WINAPI my_setsockopt(SOCKET so, int level, int opt, const char* v, int len) {
    if (!find(so)) return setsockopt(so, level, opt, v, len);
    return 0;                                         // SO_REUSEADDR, SO_BROADCAST: already as needed
}

static int WINAPI my_ioctlsocket(SOCKET so, long cmd, u_long* arg) {
    Sock* s = find(so);
    if (!s) return ioctlsocket(so, cmd, arg);
    if (cmd == FIONBIO) return 0;                     // always non-blocking underneath
    if (cmd == FIONREAD) {
        EnterCriticalSection(&g_cs);
        pump(s);
        *arg = s->inbox.empty() ? 0 : (u_long)s->inbox.front().data.size();
        LeaveCriticalSection(&g_cs);
        return 0;
    }
    WSASetLastError(WSAEINVAL);
    return SOCKET_ERROR;
}

static int WINAPI my_sendto(SOCKET so, const char* buf, int len, int flags, const sockaddr* to, int tolen) {
    Sock* s = find(so);
    if (!s) return sendto(so, buf, len, flags, to, tolen);
    const IpxAddr* ia = (const IpxAddr*)to;
    Wire w = {};
    w.magic = k_magic; w.version = k_version;
    w.flags = g_client ? F_VIA_RELAY : 0;
    memcpy(w.src_node, g_node, 6); w.src_socket = s->ipx_socket;
    memcpy(w.dst_node, ia->node, 6); w.dst_socket = ia->socket;
    bool bcast = !memcmp(ia->node, k_broadcast, 6);
    EnterCriticalSection(&g_cs);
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
        ULONGLONG now = GetTickCount64();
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
    LeaveCriticalSection(&g_cs);
    return len;
}

static int WINAPI my_recvfrom(SOCKET so, char* buf, int len, int flags, sockaddr* from, int* fromlen) {
    Sock* s = find(so);
    if (!s) return recvfrom(so, buf, len, flags, from, fromlen);
    EnterCriticalSection(&g_cs);
    pump(s);
    if (s->inbox.empty()) {
        LeaveCriticalSection(&g_cs);
        WSASetLastError(WSAEWOULDBLOCK);
        return SOCKET_ERROR;
    }
    Packet p = std::move(s->inbox.front());
    s->inbox.pop_front();
    LeaveCriticalSection(&g_cs);
    int n = (int)p.data.size() < len ? (int)p.data.size() : len;
    memcpy(buf, p.data.data(), n);
    if (from && fromlen && *fromlen >= (int)sizeof(IpxAddr)) {
        IpxAddr* ia = (IpxAddr*)from;
        memset(ia, 0, sizeof *ia);
        ia->family = AF_IPX_;
        memcpy(ia->node, p.src_node, 6);
        ia->socket = p.src_socket;
        *fromlen = sizeof *ia;
    }
    if (n < (int)p.data.size()) { WSASetLastError(WSAEMSGSIZE); return SOCKET_ERROR; }
    return n;
}

static int WINAPI my_closesocket(SOCKET so) {
    EnterCriticalSection(&g_cs);
    auto it = g_socks.find(so);
    if (it != g_socks.end()) {
        delete it->second;
        g_socks.erase(it);
        logf("net: the game closed its IPX socket");
    }
    LeaveCriticalSection(&g_cs);
    return closesocket(so);
}


// ---- sessions: what the game is handed, recorded or answered from a recording -----------------------
static bool replaying_net() { return session_replaying(); }
static uint32_t fingerprint(const void* a, int an, const void* b, int bn) {   // FNV-1a over both
    uint32_t h = 2166136261u;
    for (int i = 0; i < an; i++) { h ^= ((const uint8_t*)a)[i]; h *= 16777619u; }
    for (int i = 0; i < bn; i++) { h ^= ((const uint8_t*)b)[i]; h *= 16777619u; }
    return h;
}

static SOCKET WINAPI s_socket(int af, int type, int proto) {
    if (af != AF_IPX_) return socket(af, type, proto);
    uint32_t v = 0;
    if (replaying_net()) {
        if (!session_io(SK_NET_SOCKET, &v, sizeof v)) { WSASetLastError(WSAENETDOWN); return INVALID_SOCKET; }
        if (v != (uint32_t)INVALID_SOCKET) {
            EnterCriticalSection(&g_cs);
            Sock* s = new Sock; s->udp = (SOCKET)v; s->stand_in = true;
            g_socks[(SOCKET)v] = s;
            LeaveCriticalSection(&g_cs);
            session_net_opened();
        }
        return (SOCKET)v;
    }
    SOCKET r = my_socket(af, type, proto);
    v = (uint32_t)r;
    session_io(SK_NET_SOCKET, &v, sizeof v);
    return r;
}
static int WINAPI s_bind(SOCKET so, const sockaddr* a, int len) {
    Sock* s = find(so);
    if (!s) return bind(so, a, len);
    int32_t rc[2] = {0, 0};
    if (replaying_net()) {
        s->ipx_socket = ((const IpxAddr*)a)->socket;
        session_io(SK_NET_BIND, rc, sizeof rc);
        WSASetLastError(rc[1]);
        return rc[0];
    }
    rc[0] = my_bind(so, a, len);
    rc[1] = rc[0] ? WSAGetLastError() : 0;
    session_io(SK_NET_BIND, rc, sizeof rc);
    return rc[0];
}
#pragma pack(push, 1)
struct AddrRec { int32_t rc, err, len; IpxAddr a; };
struct WaitRec { int32_t rc, err; uint32_t n; };
struct SendRec { int32_t rc, err; uint32_t print; };
struct RecvRec { int32_t rc, err, n, fromlen; IpxAddr from; };
#pragma pack(pop)
static int WINAPI s_getsockname(SOCKET so, sockaddr* a, int* len) {
    Sock* s = find(so);
    if (!s) return getsockname(so, a, len);
    AddrRec r = {};
    if (replaying_net()) {
        session_io(SK_NET_ADDR, &r, sizeof r);
    } else {
        r.len = *len;
        r.rc = my_getsockname(so, (sockaddr*)&r.a, &r.len);
        r.err = r.rc ? WSAGetLastError() : 0;
        session_io(SK_NET_ADDR, &r, sizeof r);
    }
    if (r.rc == 0) { memcpy(a, &r.a, sizeof r.a); *len = r.len; }
    WSASetLastError(r.err);
    return r.rc;
}
static int WINAPI s_ioctlsocket(SOCKET so, long cmd, u_long* arg) {
    Sock* s = find(so);
    if (!s || cmd != FIONREAD) return s && s->stand_in ? (cmd == FIONBIO ? 0 : SOCKET_ERROR) : my_ioctlsocket(so, cmd, arg);
    WaitRec r = {};
    if (replaying_net()) {
        session_io(SK_NET_WAITING, &r, sizeof r);
    } else {
        r.rc = my_ioctlsocket(so, cmd, arg);
        r.err = r.rc ? WSAGetLastError() : 0;
        r.n = r.rc ? 0 : (uint32_t)*arg;
        session_io(SK_NET_WAITING, &r, sizeof r);
    }
    if (r.rc == 0) *arg = r.n;
    WSASetLastError(r.err);
    return r.rc;
}
// A send: its result and fingerprint, then (recordings since 2.7a) the bytes. The game sends fixed-size messages
// it has only partly filled -- the rest is whatever its stack held (pointers, return addresses into Windows'
// DLLs, which move every run) -- so a replay's bytes can't all match: a different length parts the replay; for
// the bytes, a difference counts only where the recorded packet defines the byte (net_lib.h's per-message masks;
// the 6-byte ipx_wire_header first): those are counted and the first few sends' offsets logged (net_report at exit).
static uint64_t g_sends_checked, g_sends_differing, g_bytes_differing;
static int WINAPI s_sendto(SOCKET so, const char* buf, int len, int flags, const sockaddr* to, int tolen) {
    Sock* s = find(so);
    if (!s) return sendto(so, buf, len, flags, to, tolen);
    const uint32_t print = fingerprint(to, to && tolen > 0 ? (tolen < 14 ? tolen : 14) : 0, buf, len > 0 ? len : 0);
    SendRec r = {};
    if (replaying_net()) {
        if (session_io(SK_NET_SEND, &r, sizeof r)) {
            g_sends_checked++;
            if (session_peek_kind() == SK_NET_SEND) {          // the bytes (a different length parts it)
                std::vector<uint8_t> rec(len > 0 ? len : 0);
                if (session_io(SK_NET_SEND, rec.data(), (uint32_t)rec.size()) && r.print != print) {
                    auto differs = [&](int k) {
                        return rec[k] != (uint8_t)buf[k] && (k < 6 ||
                               net_packet_defined(rec.data() + 6, len - 6, k - 6));
                    };
                    int n = 0;
                    for (int k = 0; k < len; k++) if (differs(k)) n++;
                    if (n) {
                        g_sends_differing++; g_bytes_differing += n;
                        if (g_sends_differing <= 8) {
                            std::string offs;
                            for (int k = 0, m = 0; k < len && m < 12; k++)
                                if (differs(k)) { offs += " +" + std::to_string(k); m++; }
                            logf("net: a %d-byte send differs from the recording in %d byte(s):%s", len, n, offs.c_str());
                        }
                    }
                }
            } else if (r.print != print) {                     // (a recording from before the bytes were kept)
                g_sends_differing++;
            }
        }
        WSASetLastError(r.err);
        return r.rc;
    }
    r.rc = my_sendto(so, buf, len, flags, to, tolen);
    r.err = r.rc < 0 ? WSAGetLastError() : 0;
    r.print = print;
    session_io(SK_NET_SEND, &r, sizeof r);             // (both or neither: the same conditions)
    session_io(SK_NET_SEND, (void*)buf, len > 0 ? (uint32_t)len : 0);
    return r.rc;
}
void net_report() {
    if (g_sends_checked)
        logf("net: %llu sends checked against the recording, %llu with differing bytes (%llu bytes; the game's "
             "uninitialised stack in partly filled messages masked)",
             g_sends_checked, g_sends_differing, g_bytes_differing);
}
static int WINAPI s_recvfrom(SOCKET so, char* buf, int len, int flags, sockaddr* from, int* fromlen) {
    Sock* s = find(so);
    if (!s) return recvfrom(so, buf, len, flags, from, fromlen);
    RecvRec r = {};
    if (replaying_net()) {
        if (!session_io(SK_NET_RECV, &r, sizeof r)) { WSASetLastError(WSAEWOULDBLOCK); return SOCKET_ERROR; }
        if (r.n > 0 && r.n <= len) session_io(SK_NET_RECV, buf, (uint32_t)r.n);
    } else {
        r.fromlen = fromlen ? *fromlen : 0;
        r.rc = my_recvfrom(so, buf, len, flags, from ? (sockaddr*)&r.from : 0, fromlen ? &r.fromlen : 0);
        r.err = r.rc < 0 ? WSAGetLastError() : 0;
        r.n = r.rc > 0 ? r.rc : (r.err == WSAEMSGSIZE ? len : 0);
        session_io(SK_NET_RECV, &r, sizeof r);
        if (r.n > 0) session_io(SK_NET_RECV, buf, (uint32_t)r.n);
    }
    if (from && fromlen && r.fromlen > 0 && r.fromlen <= *fromlen) { memcpy(from, &r.from, r.fromlen); *fromlen = r.fromlen; }
    WSASetLastError(r.err);
    return r.rc;
}
static int WINAPI s_closesocket(SOCKET so) {
    Sock* s = find(so);
    if (s && s->stand_in) {
        EnterCriticalSection(&g_cs);
        g_socks.erase(so);
        delete s;
        LeaveCriticalSection(&g_cs);
        return 0;
    }
    return my_closesocket(so);
}

// ---- one copy per PC, lifted --------------------------------------------------------------------
// GNW refuses to start while GNW95MUTEX exists, and a second named mutex (0x43e5cc) flags another copy
// too. Every named mutex the game makes gets this process's id in its name, so two copies can run on one
// PC (a network game over loopback, the second one with [net] host=127.0.0.1).
typedef HANDLE(WINAPI* CreateMutexA_t)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
static CreateMutexA_t real_CreateMutexA;
static HANDLE WINAPI my_CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL own, LPCSTR name) {
    if (!name) return real_CreateMutexA(sa, own, name);
    char unique[MAX_PATH + 32];
    _snprintf(unique, sizeof unique, "%s-%lu", name, GetCurrentProcessId());
    unique[sizeof unique - 1] = 0;
    for (char* c = unique; *c; c++) if (*c == '\\') *c = '_';
    logf("net: the game's mutex '%s' is '%s' here", name, unique);
    SetLastError(0);
    return real_CreateMutexA(sa, own, unique);
}

// ---- setup ----------------------------------------------------------------------------------------
// [net] host= and port= from bmport.ini; the environment variables BMPORT_NET_HOST / BMPORT_NET_PORT
// win (two copies of the game in one folder share the ini).
static std::string setting(const char* env, const char* key) {
    char v[256] = "";
    if (GetEnvironmentVariableA(env, v, sizeof v)) return v;
    ini_str("net", key, "", v, sizeof v);
    return v;
}

void net_init() {
    InitializeCriticalSection(&g_cs);
    // a random node: what the game knows this copy by
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    uint64_t r = t.QuadPart ^ ((uint64_t)GetCurrentProcessId() << 32) ^ GetTickCount64() * 0x9e3779b97f4a7c15ull;
    for (int i = 0; i < 6; i++) { r = r * 6364136223846793005ull + 1442695040888963407ull; g_node[i] = (uint8_t)(r >> 56); }
    g_node[0] &= 0xfe;                                 // never the broadcast node

    std::string port = setting("BMPORT_NET_PORT", "port");
    if (!port.empty() && atoi(port.c_str()) > 0) g_port = (uint16_t)atoi(port.c_str());
    std::string host = setting("BMPORT_NET_HOST", "host");
    if (!host.empty()) {
        std::string h = host, p = std::to_string(g_port);
        size_t colon = host.rfind(':');
        if (colon != std::string::npos) { h = host.substr(0, colon); p = host.substr(colon + 1); }
        WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
        addrinfo hints = {}, *res = 0;
        hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
        if (getaddrinfo(h.c_str(), p.c_str(), &hints, &res) == 0 && res) {
            memcpy(&g_relay, res->ai_addr, sizeof g_relay);
            freeaddrinfo(res);
            g_client = true;
            logf("net: playing through the host at %s", addr_str(g_relay).c_str());
        } else {
            logf("net: can't resolve the host '%s': LAN only", host.c_str());
        }
    }

    struct { int ord; void* fn; } hooks[] = {
        {23, (void*)s_socket}, {2, (void*)s_bind}, {6, (void*)s_getsockname}, {21, (void*)my_setsockopt},
        {12, (void*)s_ioctlsocket}, {20, (void*)s_sendto}, {17, (void*)s_recvfrom}, {3, (void*)s_closesocket},
    };
    int ok = 0;
    for (auto& h : hooks) ok += iat_patch_ordinal("wsock32.dll", h.ord, h.fn) != 0;
    real_CreateMutexA = (CreateMutexA_t)iat_patch("kernel32.dll", "CreateMutexA", (void*)my_CreateMutexA);
    logf("net: %d of 8 Winsock calls redirected (IPX over UDP %u)%s", ok, g_port,
         real_CreateMutexA ? "; more than one copy may run" : "");
    os_replay_install_net();                           // (a shadow check replays them to the rewrite)
}
