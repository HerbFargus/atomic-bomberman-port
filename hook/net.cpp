// bmport -- networking: the game's IPX, carried over UDP -- the hook DLL's side.
//
// The IPX emulation itself (IPX sockets answered with UDP ones, random nodes, the wire header and its version,
// LAN discovery by broadcast, playing through a host with [net] host=) is the platform API's: plat_net.cpp, which
// plat_install_wsock32() puts behind all 12 of the game's WSOCK32 imports (by ordinal) first, and which runs the
// same on Windows (Winsock underneath) and Linux (BSD sockets). What stays here is what only the hook DLL does:
//  - the settings: [net] host= and port= from bmport.ini (the environment variables BMPORT_NET_HOST /
//    BMPORT_NET_PORT win), handed to plat::net_configure;
//  - the session layer, on top of the shims (below);
//  - one copy per PC, lifted: the game's named mutexes renamed per process (on top of the kernel32 shim);
//  - osreplay.cpp's shadow replay of the socket calls, installed on top of the session layer.
//
// Sessions (session.cpp): a recording keeps what these calls hand the game -- the socket, bind's result, its
// address (the node is random), each bytes-waiting answer, each datagram read (with its sender and error) -- and
// for each send its result and a fingerprint of where it went and what it said. A replay answers from that and
// touches no network: its socket is a stand-in, and a send whose fingerprint differs ends the replay there. So
// each copy of a network game replays on its own, its sends checked.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "osreplay.h"
#include "plat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <set>
#include <string>
#include <vector>

typedef plat::SOCKET Sk;

#pragma pack(push, 1)
struct IpxAddr {                     // sockaddr_ipx (wsipx.h)
    short family;                    // AF_IPX = 6
    uint8_t net[4];
    uint8_t node[6];
    uint16_t socket;                 // network order
};
#pragma pack(pop)
static const int AF_IPX_ = plat::PLAT_AF_IPX;

// ---- sessions: what the game is handed, recorded or answered from a recording -----------------------
// A replay's sockets are stand-ins: the values recorded, with no socket behind them in the platform layer.
static std::set<Sk> g_stand_ins;
static bool stand_in(Sk s) { return g_stand_ins.count(s) != 0; }
static bool ours(Sk s) { return stand_in(s) || plat::net_is_ipx(s); }   // an IPX socket (else: straight through)

static bool replaying_net() { return session_replaying(); }
static uint32_t fingerprint(const void* a, int an, const void* b, int bn) {   // FNV-1a over both
    uint32_t h = 2166136261u;
    for (int i = 0; i < an; i++) { h ^= ((const uint8_t*)a)[i]; h *= 16777619u; }
    for (int i = 0; i < bn; i++) { h ^= ((const uint8_t*)b)[i]; h *= 16777619u; }
    return h;
}

static Sk WINAPI s_socket(int af, int type, int proto) {
    if (af != AF_IPX_) return plat::socket(af, type, proto);
    uint32_t v = 0;
    if (replaying_net()) {
        if (!session_io(SK_NET_SOCKET, &v, sizeof v)) { plat::WSASetLastError(plat::PLAT_WSAENETDOWN); return plat::PLAT_INVALID_SOCKET; }
        if (v != plat::PLAT_INVALID_SOCKET) {
            g_stand_ins.insert(v);
            session_net_opened();
        }
        return v;
    }
    Sk r = plat::socket(af, type, proto);
    if (r != plat::PLAT_INVALID_SOCKET) session_net_opened();
    v = r;
    session_io(SK_NET_SOCKET, &v, sizeof v);
    return r;
}
static int WINAPI s_bind(Sk so, const void* a, int len) {
    if (!ours(so)) return plat::bind(so, a, len);
    int32_t rc[2] = {0, 0};
    if (replaying_net()) {
        session_io(SK_NET_BIND, rc, sizeof rc);
        plat::WSASetLastError(rc[1]);
        return rc[0];
    }
    rc[0] = plat::bind(so, a, len);
    rc[1] = rc[0] ? plat::WSAGetLastError() : 0;
    session_io(SK_NET_BIND, rc, sizeof rc);
    return rc[0];
}
#pragma pack(push, 1)
struct AddrRec { int32_t rc, err, len; IpxAddr a; };
struct WaitRec { int32_t rc, err; uint32_t n; };
struct SendRec { int32_t rc, err; uint32_t print; };
struct RecvRec { int32_t rc, err, n, fromlen; IpxAddr from; };
#pragma pack(pop)
static int WINAPI s_getsockname(Sk so, void* a, int* len) {
    if (!ours(so)) return plat::getsockname(so, a, len);
    AddrRec r = {};
    if (replaying_net()) {
        session_io(SK_NET_ADDR, &r, sizeof r);
    } else {
        r.len = *len;
        r.rc = plat::getsockname(so, &r.a, &r.len);
        r.err = r.rc ? plat::WSAGetLastError() : 0;
        session_io(SK_NET_ADDR, &r, sizeof r);
    }
    if (r.rc == 0) { memcpy(a, &r.a, sizeof r.a); *len = r.len; }
    plat::WSASetLastError(r.err);
    return r.rc;
}
static int WINAPI s_setsockopt(Sk so, int level, int opt, const char* v, int len) {
    if (stand_in(so)) return 0;                        // (what the live socket says: already as needed)
    return plat::setsockopt(so, level, opt, v, len);
}
static int WINAPI s_ioctlsocket(Sk so, long cmd, plat::DWORD* arg) {
    const bool si = stand_in(so);
    if (!(si || plat::net_is_ipx(so)) || (uint32_t)cmd != plat::PLAT_FIONREAD)
        return si ? ((uint32_t)cmd == plat::PLAT_FIONBIO ? 0 : plat::PLAT_SOCKET_ERROR) : plat::ioctlsocket(so, cmd, arg);
    WaitRec r = {};
    if (replaying_net()) {
        session_io(SK_NET_WAITING, &r, sizeof r);
    } else {
        r.rc = plat::ioctlsocket(so, cmd, arg);
        r.err = r.rc ? plat::WSAGetLastError() : 0;
        r.n = r.rc ? 0 : (uint32_t)*arg;
        session_io(SK_NET_WAITING, &r, sizeof r);
    }
    if (r.rc == 0) *arg = r.n;
    plat::WSASetLastError(r.err);
    return r.rc;
}
// A send: its result and fingerprint, then (recordings since 2.7a) the bytes. The game sends fixed-size messages
// it has only partly filled -- the rest is whatever its stack held (pointers, return addresses into Windows'
// DLLs, which move every run) -- so a replay's bytes can't all match: a different length parts the replay; for
// the bytes, a difference counts only where the recorded packet defines the byte (net_lib.h's per-message masks;
// the 6-byte ipx_wire_header first): those are counted and the first few sends' offsets logged (net_report at exit).
static uint64_t g_sends_checked, g_sends_differing, g_bytes_differing;
static int WINAPI s_sendto(Sk so, const char* buf, int len, int flags, const void* to, int tolen) {
    if (!ours(so)) return plat::sendto(so, buf, len, flags, to, tolen);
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
        plat::WSASetLastError(r.err);
        return r.rc;
    }
    r.rc = plat::sendto(so, buf, len, flags, to, tolen);
    r.err = r.rc < 0 ? plat::WSAGetLastError() : 0;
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
static int WINAPI s_recvfrom(Sk so, char* buf, int len, int flags, void* from, int* fromlen) {
    if (!ours(so)) return plat::recvfrom(so, buf, len, flags, from, fromlen);
    RecvRec r = {};
    if (replaying_net()) {
        if (!session_io(SK_NET_RECV, &r, sizeof r)) { plat::WSASetLastError(plat::PLAT_WSAEWOULDBLOCK); return plat::PLAT_SOCKET_ERROR; }
        if (r.n > 0 && r.n <= len) session_io(SK_NET_RECV, buf, (uint32_t)r.n);
    } else {
        r.fromlen = fromlen ? *fromlen : 0;
        r.rc = plat::recvfrom(so, buf, len, flags, from ? &r.from : 0, fromlen ? &r.fromlen : 0);
        r.err = r.rc < 0 ? plat::WSAGetLastError() : 0;
        r.n = r.rc > 0 ? r.rc : (r.err == plat::PLAT_WSAEMSGSIZE ? len : 0);
        session_io(SK_NET_RECV, &r, sizeof r);
        if (r.n > 0) session_io(SK_NET_RECV, buf, (uint32_t)r.n);
    }
    if (from && fromlen && r.fromlen > 0 && r.fromlen <= *fromlen) { memcpy(from, &r.from, r.fromlen); *fromlen = r.fromlen; }
    plat::WSASetLastError(r.err);
    return r.rc;
}
static int WINAPI s_closesocket(Sk so) {
    if (stand_in(so)) {
        g_stand_ins.erase(so);
        return 0;
    }
    return plat::closesocket(so);
}

void net_pump() { plat::net_pump(); }

// ---- one copy per PC, lifted --------------------------------------------------------------------
// GNW refuses to start while GNW95MUTEX exists, and a second named mutex (0x43e5cc) flags another copy
// too. Every named mutex the game makes gets this process's id in its name, so two copies can run on one
// PC (a network game over loopback, the second one with [net] host=127.0.0.1). (The kernel32 shim underneath,
// plat::CreateMutexA, already keeps names to this process; the renaming stays for the log and as a belt.)
typedef HANDLE(WINAPI* CreateMutexA_t)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
static CreateMutexA_t real_CreateMutexA;
static HANDLE WINAPI my_CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL own, LPCSTR name) {
    if (!name) return real_CreateMutexA(sa, own, name);
    char unique[MAX_PATH + 32];
    _snprintf(unique, sizeof unique, "%s-%lu", name, GetCurrentProcessId());
    unique[sizeof unique - 1] = 0;
    for (char* c = unique; *c; c++) if (*c == '\\') *c = '_';
    logf("net: the game's mutex '%s' is '%s' here", name, unique);
    plat::SetLastError(0);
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

// (after plat_install_wsock32: the shims are what the session layer wraps)
void net_init() {
    std::string port = setting("BMPORT_NET_PORT", "port");
    const int p = port.empty() ? 0 : atoi(port.c_str());
    std::string host = setting("BMPORT_NET_HOST", "host");
    plat::net_configure(p > 0 ? (uint16_t)p : 0, host.c_str());

    struct { int ord; void* fn; } hooks[] = {
        {23, (void*)s_socket}, {2, (void*)s_bind}, {6, (void*)s_getsockname}, {21, (void*)s_setsockopt},
        {12, (void*)s_ioctlsocket}, {20, (void*)s_sendto}, {17, (void*)s_recvfrom}, {3, (void*)s_closesocket},
    };
    int ok = 0;
    for (auto& h : hooks) ok += iat_patch_ordinal("wsock32.dll", h.ord, h.fn) != 0;
    real_CreateMutexA = (CreateMutexA_t)iat_patch("kernel32.dll", "CreateMutexA", (void*)my_CreateMutexA);
    logf("net: %d of 8 Winsock calls under the session recorder (IPX over UDP %u, plat_net.cpp)%s", ok,
         plat::net_port(), real_CreateMutexA ? "; more than one copy may run" : "");
    os_replay_install_net();                           // (a shadow check replays them to the rewrite)
}
