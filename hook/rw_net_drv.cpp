// bmport -- rewrites of the transport-driver layer (net_lib.h, stage 2.7b): the driver table / handle
// (netdrv_open / _close / _select), the null driver, the dead helpers (netdrv_error_string, the print hook,
// netdrv_printf, netdrv_stub_zero) and the IPX driver over Winsock (ipx_*).
//
// The driver library is optimised Watcom: every function starts `push N; call __CHK` (the stack probe at
// 0x446641, callee pops 4, hands EAX back), called here through its address like everything else.
// Winsock is called the way the original calls it: through the game's import thunks (game::<name>_addr,
// __stdcall; net.cpp answers them, osreplay.cpp replays socket / bind / getsockname / setsockopt / ioctlsocket /
// sendto / recvfrom / closesocket in shadow checks). GlobalAlloc / GlobalFree are called through their IAT slots
// (`call cs:[0x4a729c]`), as the original does. Registers the original leaves untouched on the way into a
// callee are passed through.
//
// NOT EXPRESSIBLE (the port thunk restores the caller's ECX / EDX and MSVC keeps EBX): leftover EBX / ECX / EDX
// of the functions that don't save them -- ipx_send (EBX = ipx_socket, ECX / EDX = sendto's or the memcpy's),
// ipx_receive (EBX = 0x206 / the poll's, EDX = the idiv remainder / memset's), ipx_poll (EDX), ipx_setsockopt
// (EDX = setsockopt's), netdrv_printf (ECX 0, EDX = the hook's EDX). netdrv_open leaves EDX = the handle, which
// is the caller's EDX anyway.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "net_lib.h"

// netdrv_error_string has no name in game_api.h (a hidden function after netdrv_close's jump table): its address
// for PORT_FN, defined here.
namespace game {
constexpr uint32_t netdrv_error_string_addr = 0x43b905;
}

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }

// The Winsock import thunks and the GlobalAlloc / GlobalFree IAT slots (all __stdcall).
typedef uint32_t(__stdcall* WSAStartup_f)(uint32_t, void*);
typedef uint32_t(__stdcall* Void_f)();
typedef uint32_t(__stdcall* socket_f)(uint32_t, uint32_t, uint32_t);
typedef uint32_t(__stdcall* bind_f)(uint32_t, const void*, uint32_t);
typedef uint32_t(__stdcall* getsockname_f)(uint32_t, void*, uint32_t*);
typedef uint32_t(__stdcall* setsockopt_f)(uint32_t, uint32_t, uint32_t, const void*, uint32_t);
typedef uint32_t(__stdcall* ioctlsocket_f)(uint32_t, uint32_t, uint32_t*);
typedef uint32_t(__stdcall* sendto_f)(uint32_t, const void*, uint32_t, uint32_t, const void*, uint32_t);
typedef uint32_t(__stdcall* recvfrom_f)(uint32_t, void*, uint32_t, uint32_t, void*, uint32_t*);
typedef uint32_t(__stdcall* closesocket_f)(uint32_t);
typedef uint32_t(__stdcall* htons_f)(uint32_t);           // u_short in AX; only AX is used
typedef uint32_t(__stdcall* GlobalAlloc_f)(uint32_t, uint32_t);
typedef uint32_t(__stdcall* GlobalFree_f)(uint32_t);

inline uint16_t htons_(uint32_t v) { return (uint16_t)((htons_f)game::htons_addr)(v); }

// The __CHK stack probe: push n; call __CHK (it pops n and hands EAX back).
inline uint32_t chk_(uint32_t n, uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    const uint32_t probe[1] = {n};
    return watcall_stack(game::__CHK_addr, 1, probe, eax, edx, ebx, ecx);
}

// A watcall that hands back all four registers (netdrv_printf passes _vbprintf's leftover EBX on to the hook
// and returns the hook's leftover EDX). r = {eax, edx, ebx, ecx} in and out.
#if defined(_MSC_VER)
static __declspec(noinline) void watcall_regs(uint32_t fn, uint32_t* r) {
    __asm {
        mov esi, r
        mov eax, [esi]
        mov edx, [esi + 4]
        mov ebx, [esi + 8]
        mov ecx, [esi + 12]
        call dword ptr [fn]
        mov esi, r
        mov [esi], eax
        mov [esi + 4], edx
        mov [esi + 8], ebx
        mov [esi + 12], ecx
    }
}
#else
static __attribute__((noinline)) void watcall_regs(uint32_t fn, uint32_t* r) {
    uint32_t a = r[0], d = r[1], b = r[2], c = r[3];
    __asm__ volatile("call *%4" : "+a"(a), "+d"(d), "+b"(b), "+c"(c) : "rm"(fn) : "memory", "cc");
    r[0] = a; r[1] = d; r[2] = b; r[3] = c;
}
#endif

inline uint8_t* ring_slot_(int32_t i) { return ipx_ring + (uint32_t)i * IPX_RING_SLOT; }

// =========================================================================================================
// The driver table / handle
// =========================================================================================================

// netdrv_select 0x43b99c (index, handle): probe 8; handle->index = index; handle +4..+0x20 = the 8 pointers of
// netdrv_table[index] (row = 0x45c3dc + (index << 5): UNCHECKED, wraps), copied in order. EAX = the row's
// get_address pointer. EDX untouched.
uint32_t netdrv_select_(const WatcomArgs& a) {
    const uint32_t index = chk_(8, a.eax, a.edx, a.ebx, a.ecx);
    uint32_t* h = (uint32_t*)a.edx;
    h[0] = index;
    const uint32_t row = index << 5;
    uint32_t v = 0;
    for (uint32_t k = 0; k < 8; k++) {
        v = G(uint32_t, 0x45c3dc + row + k * 4);
        h[1 + k] = v;
    }
    return v;
}

// netdrv_open 0x43b81d (index, handle): probe 0x10; netdrv_opened (u16) != 0 -> EAX 3. memset(handle, 0, 0x3c);
// netdrv_select(index, handle); netdrv_current = handle; netdrv_opened = 1; EAX 0 (EDX = handle at return).
uint32_t netdrv_open_(const WatcomArgs& a) {
    const uint32_t index = chk_(0x10, a.eax, a.edx, a.ebx, a.ecx);
    const uint32_t handle = a.edx;
    if (netdrv_opened != 0) return NETDRV_ERR_INITIALIZED;
    watcall(game::memset_addr, handle, 0, 0x3c, handle);
    watcall(game::netdrv_select_addr, index, handle, 0x3c, handle);
    netdrv_current = (netdrv_handle*)handle;
    netdrv_opened = 1;
    return NETDRV_OK;
}

// netdrv_close 0x43b86d (handle) (real end 0x43b8bb): probe 0x10; !netdrv_opened -> EAX 0xe. memset(handle, 0,
// 0x3c); netdrv_select(0, handle) (the null driver); netdrv_current = 0; netdrv_opened = 0; EAX 0.
uint32_t netdrv_close_(const WatcomArgs& a) {
    const uint32_t handle = chk_(0x10, a.eax, a.edx, a.ebx, a.ecx);
    if (netdrv_opened == 0) return NETDRV_ERR_NOT_INITIALIZED;
    watcall(game::memset_addr, handle, 0, 0x3c, handle);
    watcall(game::netdrv_select_addr, NETDRV_NULL, handle, 0x3c, handle);
    netdrv_current = 0;
    netdrv_opened = 0;
    return NETDRV_OK;
}

// netdrv_error_string 0x43b905 (code) (DEAD, hidden): probe 4; code > 0x11 (unsigned) -> "Unknown error code";
// else the 18-entry jump table at 0x43b8bd (entry i -> `mov eax, string i; ret`, in NETDRV_ERR_* order).
const uint32_t k_err_strings[18] = {0x45ab48, 0x45ab5f, 0x45ab7a, 0x45ab8c, 0x45aba0, 0x45abc2,
                                    0x45abdd, 0x45ac10, 0x45ac22, 0x45ac3a, 0x45ac55, 0x45ac78,
                                    0x45ac9a, 0x45acc2, 0x45ace2, 0x45ad00, 0x45ad15, 0x45ad2b};
uint32_t netdrv_error_string_(const WatcomArgs& a) {
    const uint32_t code = chk_(4, a.eax, a.edx, a.ebx, a.ecx);
    if (code > NETDRV_ERR_UNKNOWN) return 0x45ad39;   // "Unknown error code"
    return k_err_strings[code];
}

// netdrv_set_print_hook 0x43b98d (fn) (DEAD): probe 4; jmp netdrv_print_hook_set (same registers).
uint32_t netdrv_set_print_hook_(const WatcomArgs& a) {
    const uint32_t eax = chk_(4, a.eax, a.edx, a.ebx, a.ecx);
    return watcall(game::netdrv_print_hook_set_addr, eax, a.edx, a.ebx, a.ecx);
}

// netdrv_print_hook_set 0x4466ad (fn): probe 4; netdrv_print_hook = fn; EAX fn.
uint32_t netdrv_print_hook_set_(const WatcomArgs& a) {
    const uint32_t fn = chk_(4, a.eax, a.edx, a.ebx, a.ecx);
    netdrv_print_hook = fn;
    return fn;
}

// netdrv_stub_zero 0x4466a0 (DEAD): probe 4; EAX 0.
uint32_t netdrv_stub_zero_(const WatcomArgs& a) {
    chk_(4, a.eax, a.edx, a.ebx, a.ecx);
    return 0;
}

// netdrv_printf 0x4466bd (fmt, ...) cdecl: probe 0xc; hook == 0 -> EAX 0. n = _vbprintf(0x4a48fc, 0x100, fmt,
// &va) (va = the address of the first vararg, in a local); the local = 0; call hook (EAX 0x4a48fc, EDX n, EBX =
// _vbprintf's leftover EBX (not reloaded), ECX 0). EAX = the hook's leftover EDX (n if it keeps it).
uint32_t netdrv_printf_(const WatcomArgs& a) {
    chk_(0xc, a.eax, a.edx, a.ebx, a.ecx);
    if (netdrv_print_hook == 0) return 0;
    uint32_t va = u(a.stack + 1);
    uint32_t r[4] = {u(netdrv_print_buf), 0x100, a.stack[0], u(&va)};
    watcall_regs(game::_vbprintf_addr, r);
    va = 0;
    uint32_t h[4] = {u(netdrv_print_buf), r[0], r[2], 0};
    watcall_regs(netdrv_print_hook, h);
    return h[1];
}

// =========================================================================================================
// The null driver (row 0)
// =========================================================================================================

// netdrv_null_init 0x43b9f6: probe 4; EAX 9 (NETDRV_ERR_BAD_TYPE).
uint32_t netdrv_null_init_(const WatcomArgs& a) {
    chk_(4, a.eax, a.edx, a.ebx, a.ecx);
    return NETDRV_ERR_BAD_TYPE;
}

// netdrv_null_unsupported 0x43ba06 and netdrv_null_entry_1.._6 0x43ba16..0x43ba39 (each `push 4; jmp 0x43ba0b`
// into its body): probe 4; EAX 0xe.
uint32_t netdrv_null_unsupported_(const WatcomArgs& a) {
    chk_(4, a.eax, a.edx, a.ebx, a.ecx);
    return NETDRV_ERR_NOT_INITIALIZED;
}

// =========================================================================================================
// The IPX driver (row 1) over Winsock
// =========================================================================================================

// ipx_last_error 0x43c07f: probe 0xc; e = WSAGetLastError(); unsigned compare chain: 0x2726 (10022) -> 8,
// 0x2728 (10024) -> 4, 0x2738 (10040) -> 6, 0x2741 / 0x2742 (10049 / 10050) -> 0x10, 0x2747 (10055) -> 4,
// 0x276b / 0x276c (10091 / 10092) -> 0xb, 0x276d (10093) -> 0xe, anything else -> 0x11.
uint32_t ipx_last_error_(const WatcomArgs& a) {
    chk_(0xc, a.eax, a.edx, a.ebx, a.ecx);
    const uint32_t e = ((Void_f)game::WSAGetLastError_addr)();
    if (e < 0x2742) {
        if (e < 0x2728) return e == 0x2726 ? 8 : 0x11;
        if (e == 0x2728) return 4;
        if (e < 0x2738) return 0x11;
        if (e == 0x2738) return 6;
        return e == 0x2741 ? 0x10 : 0x11;
    }
    if (e == 0x2742) return 0x10;
    if (e < 0x276b) return e == 0x2747 ? 4 : 0x11;
    if (e <= 0x276c) return 0xb;
    return e == 0x276d ? 0xe : 0x11;
}
inline uint32_t last_error_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    return watcall(game::ipx_last_error_addr, eax, edx, ebx, ecx);
}

// ipx_init 0x43ba46: probe 0x1a4; ipx_initialized -> EAX 3. ipx_send_seq = 0; WSAStartup(0x101, &wsadata
// (0x190 bytes of stack)) != 0 -> EAX ipx_last_error(). ipx_ring = GlobalAlloc(0x40, 0x8180) (IAT 0x4a729c) ==
// 0 -> EAX 0xc. ipx_initialized = 1; EAX 0. (Ring indices not reset.)
uint32_t ipx_init_(const WatcomArgs& a) {
    chk_(0x1a4, a.eax, a.edx, a.ebx, a.ecx);
    uint8_t wsadata[0x190];
    if (ipx_initialized != 0) return NETDRV_ERR_INITIALIZED;
    ipx_send_seq = 0;
    const uint32_t r = ((WSAStartup_f)game::WSAStartup_addr)(0x101, wsadata);
    if (r != 0) return last_error_(r, 0, a.ebx, a.ecx);
    ipx_ring = (uint8_t*)((GlobalAlloc_f)iat_GlobalAlloc)(0x40, IPX_RING_BYTES);
    if (ipx_ring == 0) return NETDRV_ERR_MEMORY;
    ipx_initialized = 1;
    return NETDRV_OK;
}

// ipx_exit 0x43baba: probe 0x14; !ipx_initialized -> EAX 0xe. GlobalFree(ipx_ring) (IAT 0x4a72a0); ipx_ring = 0;
// WSACleanup() == -1 -> EAX ipx_last_error() (initialized stays 1). ipx_initialized = 0; EAX 0.
uint32_t ipx_exit_(const WatcomArgs& a) {
    chk_(0x14, a.eax, a.edx, a.ebx, a.ecx);
    if (ipx_initialized == 0) return NETDRV_ERR_NOT_INITIALIZED;
    ((GlobalFree_f)iat_GlobalFree)(u(ipx_ring));
    ipx_ring = 0;
    const uint32_t r = ((Void_f)game::WSACleanup_addr)();
    if (r == 0xffffffff) return last_error_(r, 0, 0, a.ecx);
    ipx_initialized = 0;
    return NETDRV_OK;
}

// ipx_open 0x43bb0e (split: wrapper 0x43bb0e..0x43bb4f, body 0x43be28..0x43bf8c): probe 4; EAX = 0x6445 (the
// port); probe 0x40. Frame: sockaddr sa [esp] 14 bytes, FIONBIO argument [esp+0x10] UNINITIALISED, namelen
// [esp+0x14] = 0xe. !initialized -> 0xe; ipx_open_flag -> 2. ipx_socket = socket(6, 2, 0x3e8) == -1 -> EAX
// ipx_last_error(). memset(sa, 0, 14); family 6; sa.socket = htons(port); bind(sock, sa, 14) == -1 -> e =
// last_error, closesocket(sock), EAX e. getsockname(sock, sa, &namelen) == -1 -> EAX 1 (socket LEFT OPEN).
// ipx_my_net = sa +2 (4), ipx_my_node = sa +6 (6), ipx_my_socket = sa +0xc (network order); ipx_setsockopt(sock,
// 4 SO_REUSEADDR, 1) (ignored); ioctlsocket(sock, FIONBIO, &arg) == -1 -> e, closesocket, EAX e;
// ipx_setsockopt(sock, 0x20 SO_BROADCAST, 1) == -1 -> e, closesocket, EAX e. ipx_open_flag = 1; EAX 0.
// UNINITIALISED: the FIONBIO argument is the original's stack garbage (nonzero = non-blocking); 0 here (net.cpp
// answers FIONBIO with 0 whatever the value).
uint32_t ipx_open_(const WatcomArgs& a) {
    chk_(4, a.eax, a.edx, a.ebx, a.ecx);
    const uint32_t port = chk_(0x40, 0x6445, a.edx, a.ebx, a.ecx);
    struct {
        uint8_t sa[14];
        uint8_t pad[2];
        uint32_t fionbio;
        uint32_t namelen;
    } f;
    f.fionbio = 0;   // UNINITIALISED in the original
    f.namelen = 0xe;
    if (ipx_initialized == 0) return NETDRV_ERR_NOT_INITIALIZED;
    if (ipx_open_flag != 0) return NETDRV_ERR_CONNECTED;
    const uint32_t sock = ((socket_f)game::socket_addr)(6, 2, 0x3e8);
    ipx_socket = sock;
    if (sock == 0xffffffff) return last_error_(sock, 0xe, a.ebx, a.ecx);
    watcall(game::memset_addr, u(f.sa), 0, 0xe, a.ecx);
    *(uint16_t*)(f.sa + 0) = 6;
    *(uint16_t*)(f.sa + 0xc) = htons_(port & 0xffff);
    uint32_t e;
    if (((bind_f)game::bind_addr)(ipx_socket, f.sa, 0xe) == 0xffffffff) {
        e = last_error_(0xffffffff, 0, 0xe, a.ecx);
        ((closesocket_f)game::closesocket_addr)(ipx_socket);
        return e;
    }
    if (((getsockname_f)game::getsockname_addr)(ipx_socket, f.sa, &f.namelen) == 0xffffffff) return NETDRV_ERR_NO_ADDRESS;
    watcall(game::memcpy_addr, u(ipx_my_net), u(f.sa + 2), 4, a.ecx);
    watcall(game::memcpy_addr, u(ipx_my_node), u(f.sa + 6), 6, a.ecx);
    ipx_my_socket = *(const uint16_t*)(f.sa + 0xc);
    watcall(game::ipx_setsockopt_addr, ipx_socket, 4, 1, a.ecx);
    if (((ioctlsocket_f)game::ioctlsocket_addr)(ipx_socket, 0x8004667e, &f.fionbio) == 0xffffffff) {
        e = last_error_(0xffffffff, 0, 1, a.ecx);
        ((closesocket_f)game::closesocket_addr)(ipx_socket);
        return e;
    }
    if (watcall(game::ipx_setsockopt_addr, ipx_socket, 0x20, 1, a.ecx) == 0xffffffff) {
        e = last_error_(0xffffffff, 0, 1, a.ecx);
        ((closesocket_f)game::closesocket_addr)(ipx_socket);
        return e;
    }
    ipx_open_flag = 1;
    return NETDRV_OK;
}

// ipx_close 0x43bb4f (split: wrapper + entry 0x43bb4f..0x43bb83, body 0x43bf8c..0x43bfc9): probe 4; EAX 0x6445;
// probe 0x18. !initialized -> 0xe; !ipx_open_flag -> 0xd; closesocket(ipx_socket) == -1 -> EAX ipx_last_error()
// (flag stays). ipx_open_flag = 0; EAX 0 (ipx_socket kept).
uint32_t ipx_close_(const WatcomArgs& a) {
    chk_(4, a.eax, a.edx, a.ebx, a.ecx);
    chk_(0x18, 0x6445, a.edx, a.ebx, a.ecx);
    if (ipx_initialized == 0) return NETDRV_ERR_NOT_INITIALIZED;
    if (ipx_open_flag == 0) return NETDRV_ERR_NOT_CONNECTED;
    const uint32_t sock = ipx_socket;
    const uint32_t r = ((closesocket_f)game::closesocket_addr)(sock);
    if (r == 0xffffffff) return last_error_(r, a.edx, sock, a.ecx);
    ipx_open_flag = 0;
    return NETDRV_OK;
}

// ipx_send 0x43bb83 (addr, data, &len): probe 0x24c. Frame 0x224: datagram [esp] = {u32 seq, u16 len, data},
// sockaddr [esp+0x208] (14), broadcast node copy [esp+0x218]. *len > 0x200 or < 0 (signed) -> EAX 6. family 6;
// addr == 0 -> node copy = the 6 ff at 0x43ba40 (movsd / movsw); memcpy(sa +2, ipx_my_net, 4); memcpy(sa +6,
// copy, 6); port 0x6445. Else memcpy(sa +2, addr, 4); memcpy(sa +6, addr +4, 6); port = u16 addr[0xa]. sa
// +0xc = htons(port). seq = ipx_send_seq++; len word = (u16)*len; memcpy(dgram +6, data, *len); r = sendto(
// ipx_socket, dgram, *len + 6, 0, sa, 14) == -1 -> EAX ipx_last_error(); else *len = r; EAX 0. (*len re-read
// at every use, as the original.)
uint32_t ipx_send_(const WatcomArgs& a) {
    const uint32_t addr = chk_(0x24c, a.eax, a.edx, a.ebx, a.ecx);
    const uint32_t data = a.edx;
    volatile int32_t* lenp = (volatile int32_t*)a.ebx;
    struct {
        uint8_t dgram[0x208];
        uint8_t sa[14];
        uint8_t pad[2];
        uint8_t node[6];
    } f;
    const int32_t len = *lenp;
    if (len > (int32_t)IPX_MAX_DATA || len < 0) return NETDRV_ERR_RANGE;
    *(uint16_t*)(f.sa + 0) = 6;
    uint32_t port;
    if (addr == 0) {
        for (int k = 0; k < 6; k++) f.node[k] = ipx_broadcast_node[k];   // movsd / movsw (inline)
        watcall(game::memcpy_addr, u(f.sa + 2), u(ipx_my_net), 4, a.ecx);
        watcall(game::memcpy_addr, u(f.sa + 6), u(f.node), 6, a.ecx);
        port = IPX_SOCKET;
    } else {
        watcall(game::memcpy_addr, u(f.sa + 2), addr, 4, a.ecx);
        watcall(game::memcpy_addr, u(f.sa + 6), addr + 4, 6, a.ecx);
        port = *(const uint16_t*)(addr + 0xa);
    }
    *(uint16_t*)(f.sa + 0xc) = htons_(port);
    *(uint32_t*)(f.dgram + 0) = ipx_send_seq;
    ipx_send_seq = ipx_send_seq + 1;
    *(uint16_t*)(f.dgram + 4) = (uint16_t)*lenp;
    watcall(game::memcpy_addr, u(f.dgram + 6), data, (uint32_t)*lenp, a.ecx);
    const uint32_t sock = ipx_socket;
    const uint32_t r = ((sendto_f)game::sendto_addr)(sock, f.dgram, (uint32_t)*lenp + 6, 0, f.sa, 0xe);
    if (r == 0xffffffff) return last_error_(r, data, sock, a.ecx);
    *lenp = (int32_t)r;
    return NETDRV_OK;
}

// ipx_poll 0x43bfc9 (port, sock): probe 0x40. Frame: from [esp] 14 bytes (family 6, +0xc = port NOT htons'd,
// the rest uninitialised -- recvfrom's output only; 0 here), n [esp+0x10] = 0, fromlen [esp+0x14] = 0xe.
// ioctlsocket(sock, FIONREAD 0x4004667f, &n) == -1 or n == 0 -> EAX 0. recvfrom(sock, ring + ipx_ring_write *
// 0x206, 0x206, 0, &from, &fromlen) == -1 -> EAX ipx_last_error() (non-zero); else ipx_ring_write = (w + 1) % 64
// (signed idiv), EAX 1. No overflow test.
uint32_t ipx_poll_(const WatcomArgs& a) {
    const uint32_t port = chk_(0x40, a.eax, a.edx, a.ebx, a.ecx);
    const uint32_t sock = a.edx;
    struct {
        uint8_t from[14];
        uint8_t pad[2];
        uint32_t n;
        uint32_t fromlen;
    } f;
    for (int k = 0; k < 14; k++) f.from[k] = 0;   // uninitialised in the original (written by recvfrom, never read)
    f.n = 0;
    f.fromlen = 0xe;
    if (((ioctlsocket_f)game::ioctlsocket_addr)(sock, 0x4004667f, &f.n) == 0xffffffff) return 0;
    if (f.n == 0) return 0;
    *(uint16_t*)(f.from + 0) = 6;
    *(uint16_t*)(f.from + 0xc) = (uint16_t)port;
    uint8_t* slot = ring_slot_(ipx_ring_write);
    const uint32_t r = ((recvfrom_f)game::recvfrom_addr)(sock, slot, IPX_RING_SLOT, 0, f.from, &f.fromlen);
    if (r == 0xffffffff) return last_error_(r, 0, sock, a.ecx);
    ipx_ring_write = (int32_t)((uint32_t)ipx_ring_write + 1) % (int32_t)IPX_RING_SLOTS;
    return 1;
}

// ipx_receive 0x43bcaf (dst, &len): probe 0x10; n = 0; poll: while ipx_poll(0x6445, ipx_socket) != 0 && ++n !=
// 64. r = ipx_ring_read; r == ipx_ring_write -> *len = 0. Else memcpy(dst, ring[r] + 6, u16 ring[r] +4 -- the
// sender's length word, unchecked); *len = that word (re-read: ring / read index reloaded); memset(ring[read],
// 0, 0x206); ipx_ring_read = (read + 1) % 64 (signed idiv). EAX 0. One datagram per call.
uint32_t ipx_receive_(const WatcomArgs& a) {
    const uint32_t dst = chk_(0x10, a.eax, a.edx, a.ebx, a.ecx);
    uint32_t* lenp = (uint32_t*)a.edx;
    uint32_t n = 0;
    while (watcall(game::ipx_poll_addr, IPX_SOCKET, ipx_socket, a.ebx, n) != 0) {
        if (++n == IPX_POLLS) break;
    }
    if (ipx_ring_read == ipx_ring_write) {
        *lenp = 0;
        return NETDRV_OK;
    }
    const uint8_t* slot = ring_slot_(ipx_ring_read);
    const uint32_t len = *(const uint16_t*)(slot + 4);
    watcall(game::memcpy_addr, dst, u(slot + 6), len, n);
    *lenp = *(const uint16_t*)(ring_slot_(ipx_ring_read) + 4);
    watcall(game::memset_addr, u(ring_slot_(ipx_ring_read)), 0, IPX_RING_SLOT, n);
    ipx_ring_read = (int32_t)((uint32_t)ipx_ring_read + 1) % (int32_t)IPX_RING_SLOTS;
    return NETDRV_OK;
}

// ipx_drv_slot6 0x43bd8a (NEVER CALLED; NEVER RUN IT): probe 0x10; !ipx_open_flag -> EAX 0xd. memset(&ipx_ring
// 0x45c45c, 0, 0x206) -- the ring POINTER and 0x202 bytes of statics after it (the print hook 0x45c5a4, the
// __STK hook 0x45c630: the next __CHK dies); ipx_ring_write = ipx_ring_read = 0; EAX 0.
uint32_t ipx_drv_slot6_(const WatcomArgs& a) {
    chk_(0x10, a.eax, a.edx, a.ebx, a.ecx);
    if (ipx_open_flag == 0) return NETDRV_ERR_NOT_CONNECTED;
    watcall(game::memset_addr, 0x45c45c, 0, IPX_RING_SLOT, a.ecx);
    ipx_ring_write = 0;
    ipx_ring_read = 0;
    return NETDRV_OK;
}

// ipx_get_address 0x43bdce: probe 4; EAX = ipx_open_flag (net1_connect's "connected?").
uint32_t ipx_get_address_(const WatcomArgs& a) {
    chk_(4, a.eax, a.edx, a.ebx, a.ecx);
    return (uint32_t)ipx_open_flag;
}

// ipx_get_local_address 0x43bdde (out) (real end 0x43be28): probe 0x18; memcpy(out, ipx_my_net, 4); memcpy(out
// +4, ipx_my_node, 6); u16 out +0xa = htons(ipx_my_socket) (back to host order); EAX 0.
uint32_t ipx_get_local_address_(const WatcomArgs& a) {
    const uint32_t out = chk_(0x18, a.eax, a.edx, a.ebx, a.ecx);
    watcall(game::memcpy_addr, out, u(ipx_my_net), 4, a.ecx);
    watcall(game::memcpy_addr, out + 4, u(ipx_my_node), 6, a.ecx);
    *(uint16_t*)(out + 0xa) = htons_(ipx_my_socket);
    return NETDRV_OK;
}

// ipx_setsockopt 0x43c129 (sock, opt, value): probe 0x20; setsockopt(sock, SOL_SOCKET 0xffff, opt, &value (the
// original's saved-EBX stack slot), 4). EAX = setsockopt's.
uint32_t ipx_setsockopt_(const WatcomArgs& a) {
    const uint32_t sock = chk_(0x20, a.eax, a.edx, a.ebx, a.ecx);
    const uint32_t value = a.ebx;
    return ((setsockopt_f)game::setsockopt_addr)(sock, 0xffff, a.edx, &value, 4);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(netdrv_open) { return netdrv_open_(a); }
ADAPTER(netdrv_close) { return netdrv_close_(a); }
ADAPTER(netdrv_error_string) { return netdrv_error_string_(a); }
ADAPTER(netdrv_set_print_hook) { return netdrv_set_print_hook_(a); }
ADAPTER(netdrv_select) { return netdrv_select_(a); }
ADAPTER(netdrv_null_init) { return netdrv_null_init_(a); }
ADAPTER(netdrv_null_unsupported) { return netdrv_null_unsupported_(a); }
ADAPTER(netdrv_stub_zero) { return netdrv_stub_zero_(a); }
ADAPTER(netdrv_print_hook_set) { return netdrv_print_hook_set_(a); }
ADAPTER(netdrv_printf) { return netdrv_printf_(a); }
ADAPTER(ipx_init) { return ipx_init_(a); }
ADAPTER(ipx_exit) { return ipx_exit_(a); }
ADAPTER(ipx_open) { return ipx_open_(a); }
ADAPTER(ipx_close) { return ipx_close_(a); }
ADAPTER(ipx_send) { return ipx_send_(a); }
ADAPTER(ipx_receive) { return ipx_receive_(a); }
ADAPTER(ipx_drv_slot6) { return ipx_drv_slot6_(a); }
ADAPTER(ipx_get_address) { return ipx_get_address_(a); }
ADAPTER(ipx_get_local_address) { return ipx_get_local_address_(a); }
ADAPTER(ipx_poll) { return ipx_poll_(a); }
ADAPTER(ipx_last_error) { return ipx_last_error_(a); }
ADAPTER(ipx_setsockopt) { return ipx_setsockopt_(a); }

// ---- footprints ----
int fp_handle_eax(const WatcomArgs& a, PortRegion* r, int max) {        // netdrv_close: the handle
    if (max < 1) return 0;
    r[0] = {(void*)a.eax, sizeof(netdrv_handle)};
    return 1;
}
int fp_handle_edx(const WatcomArgs& a, PortRegion* r, int max) {        // netdrv_open: the handle
    if (max < 1) return 0;
    r[0] = {(void*)a.edx, sizeof(netdrv_handle)};
    return 1;
}
int fp_select(const WatcomArgs& a, PortRegion* r, int max) {            // netdrv_select: index + the row
    if (max < 1) return 0;
    r[0] = {(void*)a.edx, 0x24};
    return 1;
}
int fp_send(const WatcomArgs& a, PortRegion* r, int max) {              // ipx_send: *len
    if (max < 1) return 0;
    r[0] = {(void*)a.ebx, 4};
    return 1;
}
int fp_ring(PortRegion* r, int max) {
    if (max < 1 || ipx_ring == 0) return 0;
    r[0] = {(void*)ipx_ring, IPX_RING_BYTES};
    return 1;
}
int fp_poll(const WatcomArgs&, PortRegion* r, int max) { return fp_ring(r, max); }   // the ring (GlobalAlloc)
int fp_receive(const WatcomArgs& a, PortRegion* r, int max) {          // the ring, *len, dst (the read slot's
    int k = fp_ring(r, max);                                              // length word, else 0x200)
    if (max - k < 2) return k;
    r[k++] = {(void*)a.edx, 4};
    uint32_t n = IPX_MAX_DATA;
    if (ipx_ring && ipx_ring_read != ipx_ring_write) n = *(const uint16_t*)(ring_slot_(ipx_ring_read) + 4);
    r[k++] = {(void*)a.eax, n};
    return k;
}
int fp_local_address(const WatcomArgs& a, PortRegion* r, int max) {    // ipx_get_local_address: out[12]
    if (max < 1) return 0;
    r[0] = {(void*)a.eax, sizeof(ipx_addr)};
    return 1;
}

}  // namespace

// The driver table / handle: static data and the handle (shadowable).
PORT_FN(netdrv_open, netdrv_open_in, 0, fp_handle_edx, 0, 0x68, 0x10, 0x00, 0x00, 0x00)
PORT_FN(netdrv_close, netdrv_close_in, 0, fp_handle_eax, 0, 0x68, 0x10, 0x00, 0x00, 0x00)
PORT_FN(netdrv_select, netdrv_select_in, 0, fp_select, 0, 0x68, 0x08, 0x00, 0x00, 0x00)
// netdrv_error_string: hidden (no game_api.h / names.csv entry: the address is defined above, the bytes written
// here by hand and the line split so tools/fill_prologues.py passes it by). No relocation entry either, so port.cpp
// can't shadow it (it says so and leaves it original in shadow mode): `new` or `original`.
PORT_FN(netdrv_error_string, netdrv_error_string_in, 0, 0, 0,
        0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(netdrv_set_print_hook, netdrv_set_print_hook_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(netdrv_null_init, netdrv_null_init_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(netdrv_null_unsupported, netdrv_null_unsupported_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(netdrv_null_entry_1, netdrv_null_unsupported_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(netdrv_null_entry_2, netdrv_null_unsupported_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(netdrv_null_entry_3, netdrv_null_unsupported_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(netdrv_null_entry_4, netdrv_null_unsupported_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(netdrv_null_entry_5, netdrv_null_unsupported_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(netdrv_null_entry_6, netdrv_null_unsupported_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(netdrv_stub_zero, netdrv_stub_zero_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(netdrv_print_hook_set, netdrv_print_hook_set_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
// netdrv_printf: varargs (cdecl); writes the static 0x4a48fc buffer, then the hook (never set: 0 -> EAX 0).
PORT_FN(netdrv_printf, netdrv_printf_in, 0, 0, PORT_CDECL, 0x68, 0x0c, 0x00, 0x00, 0x00)
// ipx_init / ipx_exit: WSAStartup / WSACleanup and GlobalAlloc / GlobalFree are not replayed by osreplay (a
// second run would allocate / free again) -> NO_SHADOW.
PORT_FN(ipx_init, ipx_init_in, 0, 0, PORT_NO_SHADOW, 0x68, 0xa4, 0x01, 0x00, 0x00)
PORT_FN(ipx_exit, ipx_exit_in, 0, 0, PORT_NO_SHADOW, 0x68, 0x14, 0x00, 0x00, 0x00)
// ipx_open: its socket calls are replayed, but the FIONBIO argument is the original's uninitialised stack (0
// here) and osreplay compares it (INOUT_U32): a shadow check would report that every time -> NO_SHADOW (the
// session replay checks it; net.cpp ignores the value).
PORT_FN(ipx_open, ipx_open_in, 0, 0, PORT_NO_SHADOW, 0x68, 0x04, 0x00, 0x00, 0x00)
// ipx_close / ipx_send / ipx_receive / ipx_poll / ipx_setsockopt: closesocket, sendto, recvfrom, ioctlsocket,
// setsockopt are replayed by osreplay -> shadowable. The ring is GlobalAlloc'd (outside the static data).
PORT_FN(ipx_close, ipx_close_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(ipx_send, ipx_send_in, 0, fp_send, 0, 0x68, 0x4c, 0x02, 0x00, 0x00)
PORT_FN(ipx_receive, ipx_receive_in, 0, fp_receive, 0, 0x68, 0x10, 0x00, 0x00, 0x00)
// ipx_drv_slot6: wipes the ring pointer, the print hook and the __STK hook -> NEVER run or fuzz it.
PORT_FN(ipx_drv_slot6, ipx_drv_slot6_in, 0, 0, PORT_NO_SHADOW, 0x68, 0x10, 0x00, 0x00, 0x00)
PORT_FN(ipx_get_address, ipx_get_address_in, 0, 0, 0, 0x68, 0x04, 0x00, 0x00, 0x00)
PORT_FN(ipx_get_local_address, ipx_get_local_address_in, 0, fp_local_address, 0, 0x68, 0x18, 0x00, 0x00, 0x00)
PORT_FN(ipx_poll, ipx_poll_in, 0, fp_poll, 0, 0x68, 0x40, 0x00, 0x00, 0x00)
// ipx_last_error: WSAGetLastError only reads the thread's error (osreplay sets the recorded one) -> shadowable.
PORT_FN(ipx_last_error, ipx_last_error_in, 0, 0, 0, 0x68, 0x0c, 0x00, 0x00, 0x00)
PORT_FN(ipx_setsockopt, ipx_setsockopt_in, 0, 0, 0, 0x68, 0x20, 0x00, 0x00, 0x00)
