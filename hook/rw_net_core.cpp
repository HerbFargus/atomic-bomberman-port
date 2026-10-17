// bmport -- rewrites from net1.c (see net_lib.h, stage 2.7c-1): the net1 core -- the per-second stats, the mode, the
// node name file, the reliability layer (seq counter, the resend table, node removal), the netstats file, init,
// connect / disconnect, the out packet (clear, flush, append), net1_send, the handler table (set / init), the receive
// loop and the per-frame service, the leave / start-notice / quit senders, and the getters / setters / player-state
// tables / ready / go / start flags / count_clients / draw_status.
//
// NOT HERE: net1_shutdown (x87 at 0x40c624..0x40c644 -> the NASM path, whole), the net1_send_* message builders and
// the net1_on_* handlers (incl. net1_player_intype) -- other files.
//
// Every call to another game function goes through its address (watcall / watcall_stack / cdecl_call), the stored
// pointers too: the driver handle's functions (net1_driver 0x4600f0: init / exit / open / close / send / receive /
// get_address) and the message handlers (net1_handlers 0x45bacc), each with the registers the original has there.
// net1.c is unoptimised Watcom (every local in memory, every register the function doesn't take an argument in
// saved), so EAX at each return is worked out from the disassembly and leftover EDX / EBX / ECX are passed through.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "net_lib.h"

#include <stddef.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline uint32_t col_(uint32_t addr) { return G(uint8_t, addr); }   // a colour byte, zero-extended (xor; mov al)
inline uint32_t d_(uint32_t addr) { return *(uint32_t*)addr; }     // a dword in game memory
inline int32_t s16_(uint32_t addr) { return *(int16_t*)addr; }     // `mov eax, [addr - 2]; sar eax, 16` / movsx

const uint32_t COL_BLACK = 0x495390, COL_WHITE = 0x49d38f, COL_RED = 0x49a390, COL_7FEA = 0x49d37a;
const uint32_t NET1_FILE = 0x458c2f;                               // "net1.c" (mem_* file tag)

// The driver handle's function slots (net1_driver + 4 + 4 * k).
const uint32_t NDRV_INIT = 0x4600f4, NDRV_EXIT = 0x4600f8, NDRV_OPEN = 0x4600fc, NDRV_CLOSE = 0x460100,
               NDRV_SEND = 0x460104, NDRV_RECEIVE = 0x460108, NDRV_GET_ADDRESS = 0x460110;

// Registers through the long functions (as rw_menu_main.cpp): EAX = whatever the last callee / instruction left,
// EDX / EBX / ECX changed only where the original sets them; every call hands all four on. Callees are modelled as
// keeping the registers they don't take (Watcom), which is what every later read here needs.
struct Regs {
    uint32_t eax, edx, ebx, ecx;
    uint32_t call(uint32_t fn) { return eax = watcall(fn, eax, edx, ebx, ecx); }
    uint32_t call_s(uint32_t fn, int n, const uint32_t* s) { return eax = watcall_stack(fn, n, s, eax, edx, ebx, ecx); }
    uint32_t callp(uint32_t slot) { return eax = watcall(d_(slot), eax, edx, ebx, ecx); }   // call dword ptr [slot]
    uint32_t msg(uint32_t n) { eax = n; return call(game::misc_get_message_addr); }
    uint32_t cdecl_(uint32_t fn, int n, const uint32_t* args) { return eax = cdecl_call(fn, n, args); }
};

uint32_t debug_print1_(uint32_t fmt) { return cdecl_call(game::gnw_debug_print_addr, 1, &fmt); }
uint32_t debug_print2_(uint32_t fmt, uint32_t a) {
    const uint32_t args[2] = {fmt, a};
    return cdecl_call(game::gnw_debug_print_addr, 2, args);
}
uint32_t debug_print3_(uint32_t fmt, uint32_t a, uint32_t b) {
    const uint32_t args[3] = {fmt, a, b};
    return cdecl_call(game::gnw_debug_print_addr, 3, args);
}

// ---- net1_stats_tick 0x40bee7 -----------------------------------------------------------------------------------
// t = time(&t); same second as the last shift -> EAX t. Else shift the four 200-second histories left (per i: in
// bytes, out bytes, in packets, out packets), [199] = the accumulators, flow_stats_session[11..14] += them, zero them.
// EAX = the old packets-out accumulator. WALL CLOCK (time()).
uint32_t net1_stats_tick_(const WatcomArgs& a) {
    int32_t t = 0;   // written by time()
    watcall(game::time_addr, u(&t), a.edx, a.ebx, a.ecx);
    if (t == net1_stats_second) return (uint32_t)t;
    net1_stats_second = t;
    int i;
    for (i = 0; i < 199; i++) {
        net1_hist_in_bytes[i] = net1_hist_in_bytes[i + 1];
        net1_hist_out_bytes[i] = net1_hist_out_bytes[i + 1];
        net1_hist_in_packets[i] = net1_hist_in_packets[i + 1];
        net1_hist_out_packets[i] = net1_hist_out_packets[i + 1];
    }
    net1_hist_in_bytes[i] = net1_in_bytes_acc;
    net1_hist_out_bytes[i] = net1_out_bytes_acc;
    net1_hist_in_packets[i] = net1_in_packets_acc;
    net1_hist_out_packets[i] = net1_out_packets_acc;
    flow_stats_session[11] += net1_in_bytes_acc;
    flow_stats_session[12] += net1_out_bytes_acc;
    flow_stats_session[13] += net1_in_packets_acc;
    const uint32_t r = (uint32_t)net1_out_packets_acc;
    flow_stats_session[14] += net1_out_packets_acc;
    net1_in_bytes_acc = 0;
    net1_out_bytes_acc = 0;
    net1_in_packets_acc = 0;
    net1_out_packets_acc = 0;
    return r;
}

// ---- net1_set_mode 0x40c035 / net1_get_mode 0x40c06a ------------------------------------------------------------
// mode = m; m == 2 -> host node = my node (sign-extended). EAX = m, or that node.
uint32_t net1_set_mode_(int32_t m) {
    world_net_mode = m;
    if (m != 2) return (uint32_t)m;
    net1_host_node = net1_my_node;
    return (uint32_t)net1_host_node;
}
uint32_t net1_get_mode_() { return (uint32_t)world_net_mode; }

// ---- net1_load_node_name 0x40c08c -------------------------------------------------------------------------------
// fopen("nodename.ini", "rt") -> fgets(name, 0x28, f); the '\n' cut; fclose (EAX its). No file: n = value 0x2f > 1 ?
// value 0x2f (read again) : 1; strcpy(name, misc_get_message(0x1f4 + rand() % n)) (EDX = the remainder at the
// message call); EAX strcpy's. rand: 0 / 1.
uint32_t net1_load_node_name_(const WatcomArgs& a) {
    const uint32_t f = watcall(game::fopen_addr, d_(0x45bac8), 0x458c29, a.ebx, a.ecx);
    if (f) {
        watcall(game::fgets_addr, u(net1_node_name), NET_NODE_NAME_FGETS, f, a.ecx);
        const uint32_t p = watcall(game::strchr_addr, u(net1_node_name), 0xa, f, a.ecx);
        if (p) *(uint8_t*)p = 0;
        return watcall(game::fclose_addr, f, 0xa, f, a.ecx);
    }
    int32_t n;
    if ((int32_t)watcall(game::value_get_addr, NET_VAL_NODE_NAMES, 0x458c29, a.ebx, a.ecx) > 1)
        n = (int32_t)watcall(game::value_get_addr, NET_VAL_NODE_NAMES, 0x458c29, a.ebx, a.ecx);
    else
        n = 1;
    const int32_t r = (int32_t)watcall(game::rand_addr, 0, 0x458c29, a.ebx, a.ecx);
    const int32_t rem = r % n;                       // idiv: 0 faults as the original
    const uint32_t m = watcall(game::misc_get_message_addr, (uint32_t)(rem + (int32_t)NET_MSG_TXT_NODE_NAMES),
                               (uint32_t)rem, a.ebx, a.ecx);
    return watcall(game::strcpy_addr, u(net1_node_name), m, a.ebx, a.ecx);
}

// ---- net1_save_node_name 0x40c140 -------------------------------------------------------------------------------
// fopen("nodename.ini", "wt") -> fputs(name, f), fclose (EAX its); no file -> EAX 0 (fopen's). No newline.
uint32_t net1_save_node_name_(const WatcomArgs& a) {
    const uint32_t f = watcall(game::fopen_addr, d_(0x45bac8), 0x458c2c, a.ebx, a.ecx);
    if (!f) return f;
    watcall(game::fputs_addr, u(net1_node_name), f, a.ebx, a.ecx);
    return watcall(game::fclose_addr, f, f, a.ebx, a.ecx);
}

// ---- net1_next_seq 0x40c184 -------------------------------------------------------------------------------------
// ++seq (int16); > 2000 (SIGNED: 0x7fff wraps to -32768 and stays) -> 1. EAX = it, sign-extended.
uint32_t net1_next_seq_() {
    net1_seq = (int16_t)(net1_seq + 1);
    if (net1_seq > (int16_t)NET_SEQ_MAX) net1_seq = 1;
    return (uint32_t)(int32_t)net1_seq;
}

// ---- net1_alloc_resend 0x40c1c4 ---------------------------------------------------------------------------------
// The first of the 500 records with copy == 0: memset(rec, 0, 0x1c), EAX rec. None: EAX 0.
uint32_t net1_alloc_resend_(const WatcomArgs& a) {
    uint32_t rec = (uint32_t)net1_resends;
    for (int i = 0; i < (int)NET_RESENDS; i++, rec += NET_RESEND_REC) {
        if (d_(rec) == 0) {
            watcall(game::memset_addr, rec, 0, NET_RESEND_REC, a.ecx);
            return rec;
        }
    }
    return 0;
}

// ---- net1_free_resend 0x40c22f ----------------------------------------------------------------------------------
// rec->copy -> mem_free(copy, "net1.c", 0x10e), copy = 0. EAX = rec.
uint32_t net1_free_resend_(uint32_t rec, uint32_t ecx) {
    if (d_(rec) != 0) {
        watcall(game::mem_free_addr, d_(rec), NET1_FILE, 0x10e, ecx);
        *(uint32_t*)rec = 0;
    }
    return rec;
}
uint32_t free_resend_call_(uint32_t rec, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    return watcall(game::net1_free_resend_addr, rec, edx, ebx, ecx);
}

// ---- net1_reset_queues 0x40c26e ---------------------------------------------------------------------------------
// seq = 1; every dup table: the 500 seqs = 0, next = 0; net1_free_resend on all 500 records. EAX = table + 499 * 0x1c.
uint32_t net1_reset_queues_(const WatcomArgs& a) {
    net1_seq = 1;
    for (int s = 0; s < (int)NET_NODES; s++) {
        const uint32_t t = (uint32_t)net1_dup_tables + (uint32_t)s * NET_DUP_TABLE;
        for (int j = 0; j < (int)NET_DUP_SEQS; j++) *(uint16_t*)(t + 4 + 2 * j) = 0;
        *(uint32_t*)t = 0;
    }
    uint32_t rec = (uint32_t)net1_resends, last = rec;
    for (int i = 0; i < (int)NET_RESENDS; i++, rec += NET_RESEND_REC) {
        last = rec;
        free_resend_call_(rec, a.edx, a.ebx, a.ecx);
    }
    return last;
}

// ---- net1_drop_resends_of_type 0x40c326 -------------------------------------------------------------------------
// Every live record whose copy's type (int16 at copy + 0xa) == t: net1_free_resend. EAX = table + 499 * 0x1c.
uint32_t net1_drop_resends_of_type_(const WatcomArgs& a) {
    const int32_t t = (int32_t)a.eax;
    uint32_t rec = (uint32_t)net1_resends, last = rec;
    for (int i = 0; i < (int)NET_RESENDS; i++, rec += NET_RESEND_REC) {
        last = rec;
        const uint32_t copy = d_(rec);
        if (copy && s16_(copy + 0xa) == t) free_resend_call_(rec, a.edx, a.ebx, a.ecx);
    }
    return last;
}

// ---- net1_remove_node 0x40c38f ----------------------------------------------------------------------------------
// s = the first net1_nodes slot == node (int16 vs the int32 argument). Found: debug print; every live record with
// acked[s] == 0: acked[s] = 1, ++acks, acks >= node_count - 1 -> freed; nodes[s] = 0; --node_count. EAX = s * 2.
// Not found: debug print (EAX its).
uint32_t net1_remove_node_(const WatcomArgs& a) {
    const int32_t node = (int32_t)a.eax;
    int32_t s = -1;
    for (int i = 0; i < (int)NET_NODES; i++) {
        if ((int32_t)net1_nodes[i] == node) { s = i; break; }
    }
    if (s < 0) return debug_print2_(0x458c5a, (uint32_t)node);
    debug_print3_(0x458c36, (uint32_t)node, (uint32_t)s);
    uint32_t rec = (uint32_t)net1_resends;
    for (int i = 0; i < (int)NET_RESENDS; i++, rec += NET_RESEND_REC) {
        if (d_(rec) == 0) continue;
        uint8_t* acked = (uint8_t*)(rec + (uint32_t)s + 8);
        if (*acked != 0) continue;
        *acked = 1;
        int32_t* acks = (int32_t*)(rec + 0x10);
        *acks = (int32_t)((uint32_t)*acks + 1);
        if ((int32_t)net1_node_count - 1 <= *acks) free_resend_call_(rec, a.edx, a.ebx, a.ecx);
    }
    net1_nodes[s] = 0;
    net1_node_count = (int16_t)(net1_node_count - 1);
    return (uint32_t)s * 2;
}

// ---- net1_is_our_session 0x40c497 -------------------------------------------------------------------------------
// EAX = (int16 R + 4 == net1_host_node) ? 1 : 0.
uint32_t net1_is_our_session_(uint32_t r) { return s16_(r + 4) == net1_host_node ? 1 : 0; }

// ---- net1_write_netstats 0x40c678 -------------------------------------------------------------------------------
// No KWD -> EAX 0. fopen("netstats.txt", "at") (0 -> EAX 0); the header with you_count_active(); 200 lines (columns
// as the original pushes them: i, in bytes, out bytes, in packets, out packets); "\n"; fclose (EAX its).
uint32_t net1_write_netstats_(const WatcomArgs& a) {
    if (watcall(game::misc_get_kwd_addr, a.eax, a.edx, a.ebx, a.ecx) == 0) return 0;
    const uint32_t f = watcall(game::fopen_addr, 0x458caf, 0x458c7d, a.ebx, a.ecx);
    if (!f) return 0;
    const uint32_t n = watcall(game::you_count_active_addr, f, 0x458c7d, a.ebx, a.ecx);
    const uint32_t h[3] = {f, 0x458cbc, n};
    cdecl_call(game::fprintf_addr, 3, h);
    for (int i = 0; i < (int)NET_STATS_SECONDS; i++) {
        const uint32_t l[7] = {f, 0x458cdf, (uint32_t)i, (uint32_t)net1_hist_in_bytes[i], (uint32_t)net1_hist_out_bytes[i],
                               (uint32_t)net1_hist_in_packets[i], (uint32_t)net1_hist_out_packets[i]};
        cdecl_call(game::fprintf_addr, 7, l);
    }
    const uint32_t e[2] = {f, 0x458d19};
    cdecl_call(game::fprintf_addr, 2, e);
    return watcall(game::fclose_addr, f, 0x458c7d, a.ebx, a.ecx);
}

// ---- net1_init 0x40c74c -----------------------------------------------------------------------------------------
// my node = (int16)rand() until non-zero; resend table = mem_calloc(0x1c, 500, .., 0x1cb); dup tables =
// mem_calloc(0x3ec, 5, .., 0x1cc); net1_load_node_name; 10 game names and 4 client names mem_malloc(0x29) (not
// cleared); misc_register_deinit(net1_shutdown). EAX = its. rand: 1+ here, then load_node_name's 0 / 1.
uint32_t net1_init_(const WatcomArgs& a) {
    uint32_t r;
    do {
        r = watcall(game::rand_addr, a.eax, a.edx, a.ebx, a.ecx);
        net1_my_node = (int16_t)r;
    } while (net1_my_node == 0);
    net1_resends = (net1_resend*)watcall(game::mem_calloc_addr, NET_RESEND_REC, NET_RESENDS, NET1_FILE, 0x1cb);
    net1_dup_tables = (net1_dup_table*)watcall(game::mem_calloc_addr, NET_DUP_TABLE, NET_NODES, NET1_FILE, 0x1cc);
    const uint32_t eax = (uint32_t)net1_dup_tables;
    watcall(game::net1_load_node_name_addr, eax, NET_NODES, NET1_FILE, 0x1cc);
    for (int i = 0; i < (int)NET_GAMES; i++)
        net1_game_names[i] = (char*)watcall(game::mem_malloc_addr, NET_NAME_LEN, NET1_FILE, 0x1d4, 0x1cc);
    for (int i = 0; i < (int)NET_CLIENTS; i++)
        net1_client_names[i] = (char*)watcall(game::mem_malloc_addr, NET_NAME_LEN, NET1_FILE, 0x1db, 0x1cc);
    return watcall(game::misc_register_deinit_addr, game::net1_shutdown_addr, NET1_FILE, 0x1db, 0x1cc);
}

// ---- net1_connect 0x40c839 --------------------------------------------------------------------------------------
// See net_lib.h. The frame is kept at the original's offsets (from [ebp-0xfc] up), so an over-long cfg value or dial
// string lands on the same neighbours. Uninitialised in the original: cfg (if cfg_get_info leaves it unwritten, atoi
// reads garbage), dial (gnw_win_get_str edits the strcpy'd copy) -- zeroed here (FLAGGED).
struct ConnectFrame {
    int32_t res;          // [ebp-0xfc]
    int32_t key;          // [ebp-0xf8]
    int32_t done;         // [ebp-0xf4]
    int32_t r;            // [ebp-0xf0]
    char dial[0x64];      // [ebp-0xec]
    uint32_t list[5];     // [ebp-0x88]
    int32_t i;            // [ebp-0x74]
    char cfg[0x64];       // [ebp-0x70]
    int32_t mode;         // [ebp-0xc]
    int32_t opened;       // [ebp-8]
    int32_t result;       // [ebp-4]
};
static_assert(sizeof(ConnectFrame) == 0xfc, "connect frame");

uint32_t net1_connect_(const WatcomArgs& a) {
    ConnectFrame f = {};   // uninitialised stack in the original: zeroed (FLAGGED)
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    f.mode = (int32_t)a.eax;
    f.opened = 0;
    net1_host_node = 0;
    r.eax = (uint32_t)f.mode;
    r.call(game::net1_set_mode_addr);
    r.call(game::net1_reset_queues_addr);
    r.call(game::net1_clear_out_packet_addr);
    r.edx = u(f.cfg);
    r.eax = 0x458d1b;                                // "netonoff"
    r.call(game::cfg_get_info_addr);
    r.eax = u(f.cfg);
    r.call(game::atoi_addr);
    if (r.eax == 0) {
        r.ecx = col_(COL_7FEA);
        r.ebx = col_(COL_RED);
        r.msg(NET_MSG_TXT_NET_OFF);
        r.edx = r.eax;
        r.msg(NET_MSG_TXT_PROBLEM);
        r.call(game::misc_message_box_addr);
        r.eax = 0;
        r.call(game::net1_set_mode_addr);
        net1_connected = 0;
        f.result = 1;
        return r.eax = (uint32_t)f.result;
    }
    net1_connected = 1;
    if (menu_opt_netprotocol != 0) {
        r.eax = (uint32_t)menu_opt_netprotocol;
        net1_protocol = (int32_t)r.eax;
    } else {
        for (f.i = 0; f.i < 5; f.i++) {
            r.eax = (uint32_t)f.i + NET_MSG_TXT_PROTO_NAMES;
            r.call(game::misc_get_message_addr);
            r.edx = (uint32_t)f.i << 2;
            f.list[f.i] = r.eax;
        }
        r.eax = col_(COL_WHITE);
        const uint32_t s[3] = {0x96, 0x96, r.eax};
        r.ecx = 0;
        r.eax = NET_VAL_PROTOCOLS;
        r.call(game::value_get_addr);
        r.ebx = r.eax;
        r.edx = u(f.list);
        r.msg(NET_MSG_TXT_PROTO_TITLE);
        r.call_s(game::misc_list_select_addr, 3, s);
        net1_protocol = (int32_t)r.eax;
    }
    if (net1_protocol < 1 || net1_protocol > 3) {
        net1_connected = 0;
        r.eax = 0;
        r.call(game::net1_set_mode_addr);
        f.result = 1;
        return r.eax = (uint32_t)f.result;
    }
    if (net1_connected != 0) {
        f.opened = 1;
        r.edx = 0x4600f0;
        r.eax = (uint32_t)net1_protocol;
        r.call(game::netdrv_open_addr);              // leaves EDX = the handle
        r.callp(NDRV_INIT);
        if (net1_protocol == 2 || net1_protocol == 3) {
            if (net1_protocol == 2) {
                r.eax = (uint32_t)menu_opt_modemport;
                net1_driver.port = (int32_t)r.eax;
                r.eax = (uint32_t)menu_opt_modembaud;
                net1_driver.baud = (int32_t)r.eax;
                r.eax = (uint32_t)menu_opt_modemirq;
                net1_driver.irq = (int32_t)r.eax;
                if (world_net_mode == 2) {
                    const uint32_t p1[1] = {0x458d24};   // "Setting modem to answer..."
                    r.cdecl_(game::gnw_debug_print_addr, 1, p1);
                    net1_driver.dial = 0;
                } else {
                    r.edx = u(menu_opt_modemdial);
                    r.eax = u(f.dial);
                    r.call(game::strcpy_addr);
                    const uint32_t s[1] = {0xb4};
                    r.ecx = 0x19;
                    r.msg(NET_MSG_TXT_MODEM_DIAL);
                    r.ebx = r.eax;
                    r.edx = 0x1e;
                    r.eax = u(f.dial);
                    r.call_s(game::gnw_win_get_str_addr, 1, s);
                    f.r = (int32_t)r.eax;
                    if (f.r != -1) {
                        r.edx = u(f.dial);
                        r.eax = u(menu_opt_modemdial);
                        r.call(game::strcpy_addr);
                    }
                    r.eax = u(menu_opt_modemdial);
                    const uint32_t p[2] = {0x458d40, r.eax};
                    r.cdecl_(game::gnw_debug_print_addr, 2, p);
                    net1_driver.dial = menu_opt_modemdial;
                }
            } else {
                r.eax = (uint32_t)menu_opt_modemport;
                net1_driver.port = (int32_t)r.eax;
                r.eax = (uint32_t)menu_opt_modembaud;
                net1_driver.baud = (int32_t)r.eax;
                r.eax = (uint32_t)menu_opt_modemirq;
                net1_driver.irq = (int32_t)r.eax;
            }
        }
        r.callp(NDRV_OPEN);                           // result ignored
        r.msg(NET_MSG_TXT_CONNECTING);
        r.call(game::misc_progress_title_addr);
        r.eax = 0;
        r.call(game::misc_progress_addr);
        f.done = 0;
        do {
            r.callp(NDRV_GET_ADDRESS);
            if (r.eax != 0) break;
            r.call(game::menu_get_key_addr);
            f.key = (int32_t)r.eax;
            if (f.key == 0x1b) {
                net1_connected = 0;
                f.done = 1;
            }
        } while (f.done == 0);
        r.eax = 0x64;
        r.call(game::misc_progress_addr);
        if (net1_protocol == 1) {
            r.eax = u(&net1_local_addr);
            r.call(game::ipx_get_local_address_addr);
        }
    }
    if (net1_connected != 0) {
        r.call(game::net1_init_handlers_addr);
    } else {
        if (f.opened != 0) {
            r.callp(NDRV_CLOSE);
            r.callp(NDRV_EXIT);
            r.eax = 0x4600f0;
            r.call(game::netdrv_close_addr);
        }
        r.ecx = col_(COL_7FEA);
        r.ebx = col_(COL_RED);
        r.msg(NET_MSG_TXT_CONNECT_FAILED);
        r.edx = r.eax;
        r.msg(NET_MSG_TXT_PROBLEM);
        r.call(game::misc_message_box_addr);
        r.eax = 0;
        r.call(game::net1_set_mode_addr);
    }
    f.res = net1_connected == 0 ? 1 : 0;
    f.result = f.res;
    return (uint32_t)f.result;
}

// ---- net1_disconnect 0x40cbb9 -----------------------------------------------------------------------------------
// 10 x {net1_service; misc_delay(100)}; close(); exit() (EAX 9 = the loop's last index, then close's); netdrv_close(
// &net1_driver); connected = 0; reset queues; clear the out packet; set_mode(0); host node = 0. EAX 0.
uint32_t net1_disconnect_(const WatcomArgs& a) {
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    for (int i = 0; i < (int)NET_SERVICE_PASSES; i++) {
        r.call(game::net1_service_addr);
        r.eax = 0x64;
        r.call(game::misc_delay_addr);
        r.eax = (uint32_t)i;                         // mov eax, [i] before the increment
    }
    r.callp(NDRV_CLOSE);
    r.callp(NDRV_EXIT);
    r.eax = 0x4600f0;
    r.call(game::netdrv_close_addr);
    net1_connected = 0;
    r.call(game::net1_reset_queues_addr);
    r.call(game::net1_clear_out_packet_addr);
    r.eax = 0;
    r.call(game::net1_set_mode_addr);
    net1_host_node = 0;
    return r.eax;
}

// ---- net1_reset_counters 0x40cc33 / net1_local_address 0x40cc66 -------------------------------------------------
uint32_t net1_reset_counters_(uint32_t eax) {
    menu_net_sent = 0;
    menu_net_resends = 0;
    net1_quit_sent = 0;
    return eax;
}
uint32_t net1_local_address_() { return u(&net1_local_addr); }

// ---- net1_clear_out_packet 0x40cc87 -----------------------------------------------------------------------------
// memset(out packet, 0, 0x258); count = len = 0. EAX = memset's.
uint32_t net1_clear_out_packet_(uint32_t ecx) {
    const uint32_t r = watcall(game::memset_addr, u(net1_out_packet), 0, NET_OUT_BUFFER, ecx);
    net1_out_count = 0;
    net1_out_len = 0;
    return r;
}

// ---- net1_flush 0x40ccc1 ----------------------------------------------------------------------------------------
// Nothing appended -> EAX untouched. stats_tick; bytes out += len + 10; ++packets out; size = len + 10; the driver's
// send(0 = broadcast, out packet, &size, ECX 0) (result ignored); clear the out packet (EAX its).
uint32_t net1_flush_(const WatcomArgs& a) {
    if (net1_out_len == 0) return a.eax;
    watcall(game::net1_stats_tick_addr, a.eax, a.edx, a.ebx, a.ecx);
    net1_out_bytes_acc += net1_out_len + 10;
    net1_out_packets_acc++;
    int32_t size = net1_out_len + 10;
    watcall(d_(NDRV_SEND), 0, u(net1_out_packet), u(&size), 0);
    return watcall(game::net1_clear_out_packet_addr, 0, u(net1_out_packet), u(&size), 0);
}

// ---- net1_append_message 0x40cd1c -------------------------------------------------------------------------------
// out_len + len >= 0x200 (SIGNED) -> net1_flush first. m = out + 10 + out_len: size = len + 6, type; len && data ->
// memcpy(m + 6, data, len); ++count; out_len += len + 6; the packet header rewritten (magic, out_len + 10, count, my
// node; session: mode 1 host node, mode 2 my node, else untouched). m->seq stays as the clear left it. EAX = m.
uint32_t net1_append_message_(const WatcomArgs& a) {
    const uint32_t type = a.eax, data = a.edx;
    const int32_t len = (int32_t)a.ebx;
    const uint32_t out = u(net1_out_packet);
    if ((int32_t)((uint32_t)net1_out_len + (uint32_t)len) >= (int32_t)NET_OUT_FLUSH_AT)
        watcall(game::net1_flush_addr, (uint32_t)net1_out_len + (uint32_t)len, data, (uint32_t)len, a.ecx);
    const uint32_t m = (uint32_t)net1_out_len + out + 10;
    *(uint16_t*)m = (uint16_t)(len + 6);
    *(uint16_t*)(m + 2) = (uint16_t)type;
    if (len != 0 && data != 0) watcall(game::memcpy_addr, m + 6, data, (uint32_t)len, a.ecx);
    net1_out_count++;
    net1_out_len = (int32_t)((uint32_t)net1_out_len + (uint32_t)len + 6);
    *(uint16_t*)out = (uint16_t)net1_magic;
    *(uint16_t*)(out + 2) = (uint16_t)(net1_out_len + 10);
    *(uint16_t*)(out + 4) = (uint16_t)net1_out_count;
    *(uint16_t*)(out + 6) = (uint16_t)net1_my_node;
    if (world_net_mode == 1) *(uint16_t*)(out + 8) = (uint16_t)net1_host_node;
    if (world_net_mode == 2) *(uint16_t*)(out + 8) = (uint16_t)net1_my_node;
    return m;
}

// ---- net1_send 0x40ce27 -----------------------------------------------------------------------------------------
// Mode 0 -> EAX = type. m = append; resending && resend_seq -> m->seq = resend_seq. Not resending, type >= 0x20,
// node_count > 1 (int16): ++menu_net_sent; m->seq = next_seq(); rec = alloc_resend(); none -> m->seq = 0 (EAX m);
// else copy = mem_malloc(size + 6, .., 0x2fc) = {0 x 6, len, seq, type, payload}; rec size, acked[5] = 0, acks =
// tries = 0, sent = gnw_get_time() (EAX its). Otherwise EAX = m.
uint32_t net1_send_(const WatcomArgs& a) {
    const int32_t type = (int32_t)a.eax;
    if (world_net_mode == 0) return a.eax;
    const uint32_t m = watcall(game::net1_append_message_addr, a.eax, a.edx, a.ebx, a.ecx);
    if (net1_resending != 0 && net1_resend_seq != 0) *(uint16_t*)(m + 4) = (uint16_t)net1_resend_seq;
    if (net1_resending != 0 || type < (int32_t)NET_MSG_RELIABLE_FIRST || net1_node_count <= 1) return m;
    menu_net_sent++;
    const uint32_t seq = watcall(game::net1_next_seq_addr, m, a.edx, a.ebx, a.ecx);
    *(uint16_t*)(m + 4) = (uint16_t)seq;
    const uint32_t rec = watcall(game::net1_alloc_resend_addr, m, seq, a.ebx, a.ecx);
    if (rec == 0) {
        *(uint16_t*)(m + 4) = 0;
        return m;
    }
    const int32_t size = s16_(m) + 6;
    *(uint32_t*)rec = watcall(game::mem_malloc_addr, (uint32_t)size, NET1_FILE, 0x2fc, a.ecx);
    const uint32_t copy = d_(rec);
    watcall(game::memset_addr, copy, 0, NET_RESEND_COPY_HEADER, a.ecx);
    *(uint16_t*)(copy + 0xa) = *(uint16_t*)(m + 2);
    *(uint16_t*)(copy + 8) = *(uint16_t*)(m + 4);
    *(uint16_t*)(copy + 6) = (uint16_t)(*(uint16_t*)m - 6);
    watcall(game::memcpy_addr, copy + 0xc, m + 6, (uint32_t)s16_(copy + 6), a.ecx);
    *(int32_t*)(rec + 4) = size;
    watcall(game::memset_addr, rec + 8, 0, 5, a.ecx);
    *(int32_t*)(rec + 0x10) = 0;
    *(int32_t*)(rec + 0x14) = 0;
    const uint32_t now = watcall(game::gnw_get_time_addr, rec, 0, 5, a.ecx);
    *(uint32_t*)(rec + 0x18) = now;
    return now;
}

// ---- net1_recv_nop 0x40e3c7 / net1_recv_invalid 0x40e3ea --------------------------------------------------------
uint32_t net1_recv_nop_(uint32_t r) { return r + 0xc; }
uint32_t net1_recv_invalid_() { return debug_print1_(0x458db1); }   // "*invalid packet*"

// ---- net1_set_handler 0x40e412 ----------------------------------------------------------------------------------
// 0 <= type < 100 -> handlers[type] = fn (EAX fn). Else sprintf(buf, "init error: illegal token: %u", type); clue(buf);
// misc_fatal_exit(0x69) -- FATAL (types are constants: never). EAX = misc_fatal_exit's if it ever returned.
uint32_t net1_set_handler_(const WatcomArgs& a) {
    const int32_t type = (int32_t)a.eax;
    if (type >= 0 && type < (int32_t)NET_MSG_TYPES) {
        net1_handlers[type] = a.edx;
        return a.edx;
    }
    char buf[0x6c] = {};
    const uint32_t s[3] = {u(buf), 0x458dc2, (uint32_t)type};
    cdecl_call(game::sprintf_addr, 3, s);
    watcall(game::clue_addr, u(buf), a.edx, a.ebx, a.ecx);
    return watcall(game::misc_fatal_exit_addr, 0x69, a.edx, a.ebx, a.ecx);
}

// ---- net1_init_handlers 0x40e474 --------------------------------------------------------------------------------
// 49 x net1_set_handler, in the original's order. EAX = the last's (net1_recv_nop's address).
uint32_t net1_init_handlers_(const WatcomArgs& a) {
    static const uint32_t tbl[][2] = {
        {0x00, game::net1_on_game_advert_addr}, {0x01, game::net1_on_host_gone_addr},
        {0x02, game::net1_on_host_gone_msg_addr}, {0x12, game::net1_on_join_accepted_addr},
        {0x03, game::net1_on_join_request_addr}, {0x0e, game::net1_on_node_list_addr},
        {0x27, game::net1_on_client_leave_addr}, {0x28, game::net1_player_intype_addr},
        {0x20, game::net1_on_menu_key_addr}, {0x29, game::net1_on_client_notice_addr},
        {0x04, game::net1_on_player_state_addr}, {0x05, game::net1_on_cell_raw_addr},
        {0x06, game::net1_on_map_row_request_addr}, {0x21, game::net1_on_bomb_create_addr},
        {0x22, game::net1_on_bomb_update_addr}, {0x2a, game::net1_on_client_ready_addr},
        {0x23, game::net1_on_powerup_set_addr}, {0x07, game::net1_on_powerup_row_request_addr},
        {0x08, game::net1_on_bomb_position_addr}, {0x24, game::net1_on_player_setup_addr},
        {0x09, game::net1_on_host_alive_addr}, {0x2b, game::net1_on_lobby_level_addr},
        {0x2c, game::net1_on_lobby_wins_addr}, {0x25, game::net1_on_game_state_addr},
        {0x26, game::net1_on_match_decided_addr}, {0x0a, game::net1_on_map_row_addr},
        {0x0b, game::net1_on_powerup_row_addr}, {0x0c, game::net1_on_ack_addr},
        {0x2d, game::net1_on_set_clock_addr}, {0x2e, game::net1_on_node_quit_addr},
        {0x2f, game::net1_on_powerup_destroy_addr}, {0x30, game::net1_on_set_cell_addr},
        {0x31, game::net1_on_options_addr}, {0x32, game::net1_on_player_score_addr},
        {0x33, game::net1_on_player_powers_addr}, {0x34, game::net1_on_player_disease_addr},
        {0x35, game::net1_on_start_positions_addr}, {0x36, game::net1_on_bomb_punch_addr},
        {0x37, game::net1_on_bomb_kick_addr}, {0x38, game::net1_on_field_addr},
        {0x0d, game::net1_on_extra_request_addr}, {0x0f, game::net1_on_extra_addr},
        {0x10, game::net1_on_extra_block_addr}, {0x11, game::net1_on_extra_end_addr},
        {0x39, game::net1_on_kface_player_addr}, {0x3a, game::net1_on_player_team_addr},
        {0x3b, game::net1_on_values_addr}, {0x3c, game::net1_on_bomb_remove_addr},
        {0x3d, game::net1_recv_nop_addr},
    };
    static_assert(sizeof tbl / sizeof tbl[0] == 49, "49 handlers");
    uint32_t r = a.eax;
    for (const auto& e : tbl) r = watcall(game::net1_set_handler_addr, e[0], e[1], a.ebx, a.ecx);
    return r;
}

// ---- net1_receive 0x40e765 --------------------------------------------------------------------------------------
// See net_lib.h. Mode 0 or already inside -> EAX untouched. ++guard; LOOP: the driver's receive(in packet, &len, EBX
// 0); ++count; magic (movsx) == net1_magic && sender != my node (16-bit): stats_tick, ++packets in, bytes in += int16
// header length; walk the messages while the header's count word != 0 (run down in the buffer): type < 0 || >= 100
// skip; reliable (>= 0x20, seq != 0): the sender's slot (16-bit compare) -- none: dropped, NOT acked; else the dup
// check (the slot's 500 seqs), new -> remembered (ring), net1_send_ack(sender, seq) EVEN FOR A DUPLICATE, a duplicate
// is not delivered. Deliver: fill R, handler = handlers[type] -> call it (EAX R, EDX type * 4, EBX = memcpy's length,
// ECX passed through). m += m->size (SIGNED, unchecked). Until len == 0 -- the last pass re-reads the previous datagram
// (counts it again). count > max -> max = count. --guard. EAX = count.
// Uninitialised in the original (FLAGGED): len (the driver call doesn't set it first; ipx_receive always writes it, the
// null driver doesn't: an endless loop there; zeroed here, so one pass); R as a whole (stale stack bytes past a short
// payload; R + 8 never written; zeroed once per call here -- within a call, R still carries the earlier messages'
// bytes as in the original).
uint32_t net1_receive_(const WatcomArgs& a) {
    const uint32_t in = u(net1_in_packet);
    if (world_net_mode == 0) return a.eax;
    int32_t count = 0;
    if (net1_in_receive != 0) return a.eax;
    net1_in_receive++;
    int32_t len = 0;                                 // uninitialised in the original (FLAGGED)
    net1_recv_record R = {};                         // uninitialised stack in the original (FLAGGED)
    const uint32_t rp = u(&R);
    uint32_t ebx = 0;
    do {
        ebx = 0;
        watcall(d_(NDRV_RECEIVE), in, u(&len), 0, a.ecx);
        count++;
        if (s16_(in) != net1_magic) continue;
        if (*(uint16_t*)(in + 6) == (uint16_t)net1_my_node) continue;
        watcall(game::net1_stats_tick_addr, in, u(&len), ebx, a.ecx);
        net1_in_packets_acc++;
        net1_in_bytes_acc += s16_(in + 2);
        uint32_t m = in + 10;
        while (*(uint16_t*)(in + 4) != 0) {
            int deliver = 1;
            const int16_t type = *(int16_t*)(m + 2);
            if (type >= 0 && type < (int16_t)NET_MSG_TYPES) {
                if (type >= (int16_t)NET_MSG_RELIABLE_FIRST && *(uint16_t*)(m + 4) != 0) {
                    int s;
                    for (s = 0; s < (int)NET_NODES; s++)
                        if ((uint16_t)net1_nodes[s] == *(uint16_t*)(in + 6)) break;
                    if (s >= (int)NET_NODES) {
                        deliver = 0;
                    } else {
                        const uint32_t dup = (uint32_t)net1_dup_tables + (uint32_t)s * NET_DUP_TABLE;
                        for (int j = 0; j < (int)NET_DUP_SEQS; j++) {
                            if (*(uint16_t*)(dup + 2 * j + 4) == *(uint16_t*)(m + 4)) {
                                deliver = 0;
                                break;
                            }
                        }
                        if (deliver) {
                            *(uint16_t*)(d_(dup) * 2 + dup + 4) = *(uint16_t*)(m + 4);
                            *(uint32_t*)dup = d_(dup) + 1;
                            if ((int32_t)d_(dup) >= (int32_t)NET_DUP_SEQS) *(uint32_t*)dup = 0;
                        }
                        watcall(game::net1_send_ack_addr, (uint32_t)s16_(in + 6), (uint32_t)s16_(m + 4), ebx, a.ecx);
                    }
                }
                if (deliver) {
                    *(uint16_t*)rp = *(uint16_t*)in;
                    *(uint16_t*)(rp + 2) = *(uint16_t*)(in + 6);
                    *(uint16_t*)(rp + 4) = *(uint16_t*)(in + 8);
                    *(uint16_t*)(rp + 6) = (uint16_t)(*(uint16_t*)m + 6);
                    *(uint16_t*)(rp + 0xa) = *(uint16_t*)(m + 2);
                    ebx = (uint32_t)(s16_(m) - 6);
                    watcall(game::memcpy_addr, rp + 0xc, m + 6, ebx, a.ecx);
                    const uint32_t t4 = (uint32_t)s16_(rp + 0xa) << 2;
                    const uint32_t fn = d_(t4 + u(net1_handlers));
                    if (fn != 0) watcall(fn, rp, t4, ebx, a.ecx);
                }
            }
            m += (uint32_t)s16_(m);
            *(uint16_t*)(in + 4) = (uint16_t)(*(uint16_t*)(in + 4) - 1);
        }
    } while (len != 0);
    if (count > net1_max_per_receive) net1_max_per_receive = count;
    net1_in_receive--;
    return (uint32_t)count;
}

// ---- net1_service 0x40ea1e --------------------------------------------------------------------------------------
// Mode 0 or already inside -> EAX untouched. ++guard; ++service calls; net1_receive; now = gnw_get_time(); every live
// record: ++count; value_get(0x44c + protocol) + sent < now (UNSIGNED) -> ++menu_net_resends, ++tries, sent = now,
// stats_tick, bytes out += size, ++packets out, resending = 1, resend_seq = copy seq; net1_send(type, copy + 0xc, len)
// (OLD seq, no new record); flags 0; debug "RETRANSMITTED.." (type, seq); ++flow_stats_session[16]; tries >= 25 ->
// "BLOWING IT AWAY!", freed. count > max -> max; outstanding sum += count; net1_flush (EAX its); --guard.
uint32_t net1_service_(const WatcomArgs& a) {
    if (world_net_mode == 0 || net1_in_service != 0) return a.eax;
    net1_in_service++;
    net1_service_calls++;
    uint32_t eax = watcall(game::net1_receive_addr, a.eax, a.edx, a.ebx, a.ecx);
    int32_t count = 0;
    const uint32_t now = watcall(game::gnw_get_time_addr, eax, a.edx, a.ebx, a.ecx);
    uint32_t rec = (uint32_t)net1_resends;
    for (int i = 0; i < (int)NET_RESENDS; i++, rec += NET_RESEND_REC) {
        if (d_(rec) == 0) continue;
        count++;
        const uint32_t v = watcall(game::value_get_addr, (uint32_t)net1_protocol + NET_VAL_RESEND_MS, a.edx, a.ebx, a.ecx);
        if (v + d_(rec + 0x18) >= now) continue;
        menu_net_resends++;
        *(int32_t*)(rec + 0x14) = (int32_t)(d_(rec + 0x14) + 1);
        *(uint32_t*)(rec + 0x18) = now;
        watcall(game::net1_stats_tick_addr, now, rec, a.ebx, a.ecx);
        net1_out_bytes_acc = (int32_t)((uint32_t)net1_out_bytes_acc + d_(rec + 4));
        net1_out_packets_acc++;
        net1_resending = 1;
        net1_resend_seq = s16_(d_(rec) + 8);
        const uint32_t copy = d_(rec);
        watcall(game::net1_send_addr, (uint32_t)s16_(copy + 0xa), copy + 0xc, (uint32_t)s16_(copy + 6), a.ecx);
        net1_resend_seq = 0;
        net1_resending = 0;
        debug_print3_(0x458de0, (uint32_t)s16_(d_(rec) + 0xa), (uint32_t)s16_(d_(rec) + 8));
        flow_stats_session[16]++;
        if (*(int32_t*)(rec + 0x14) >= (int32_t)NET_RESEND_MAX_TRIES) {
            debug_print1_(0x458e08);
            free_resend_call_(rec, a.edx, a.ebx, a.ecx);
        }
    }
    if (count > net1_max_outstanding) net1_max_outstanding = count;
    net1_outstanding_sum += count;
    eax = watcall(game::net1_flush_addr, (uint32_t)count, a.edx, a.ebx, a.ecx);
    net1_in_service--;
    return eax;
}

// ---- the getters / setters 0x40f163 .. 0x40f3c7 (no range checks) -----------------------------------------------
uint32_t net1_get_game_node_(int32_t i) { return (uint32_t)s16_(0x4600d8 + (uint32_t)i * 2); }
uint32_t net1_get_game_name_(int32_t i) { return d_(0x45ff04 + (uint32_t)i * 4); }
uint32_t net1_get_game_players_(int32_t i) { return d_(0x45ff54 + (uint32_t)i * 4); }
uint32_t net1_get_client_node_(int32_t i) { return (uint32_t)s16_(0x45ffa4 + (uint32_t)i * 2); }
uint32_t net1_get_client_name_(int32_t i) { return d_(0x45fffc + (uint32_t)i * 4); }
// 10 game slots: node 0, name[0] = 0. EAX 9 (the loop's last index).
uint32_t net1_clear_game_list_() {
    for (int i = 0; i < (int)NET_GAMES; i++) {
        net1_game_nodes[i] = 0;
        *net1_game_names[i] = 0;
    }
    return NET_GAMES - 1;
}
// 4 client slots: node 0, name[0] = 0. EAX 3.
uint32_t net1_clear_clients_() {
    for (int i = 0; i < (int)NET_CLIENTS; i++) {
        net1_client_nodes[i] = 0;
        *net1_client_names[i] = 0;
    }
    return NET_CLIENTS - 1;
}
uint32_t net1_is_available_() { return (uint32_t)net1_connected; }
uint32_t net1_get_info_buf_() { return u(net1_info_buf); }
uint32_t net1_set_joined_(uint32_t v) { net1_joined = (int32_t)v; return v; }
uint32_t net1_get_joined_() { return (uint32_t)net1_joined; }
uint32_t net1_set_host_node_(uint32_t v) { net1_host_node = (int32_t)v; return v; }
uint32_t net1_get_host_node_() { return (uint32_t)net1_host_node; }
uint32_t net1_clear_start_flag_(uint32_t eax) { net1_start_flag = 0; return eax; }
uint32_t net1_get_start_flag_() { return (uint32_t)net1_start_flag; }

// ---- net_get_player_state 0x40f3e9 (ret 8) ----------------------------------------------------------------------
// i in 0..9: each non-null out pointer (state, x, y; dir, anim) gets its table value. EAX = the last non-null pointer,
// else i.
uint32_t net_get_player_state_(const WatcomArgs& a) {
    const int32_t i = (int32_t)a.eax;
    uint32_t eax = a.eax;
    if (i < 0 || i >= (int32_t)NET_PLAYERS) return eax;
    const uint32_t p[5] = {a.edx, a.ebx, a.ecx, a.stack[0], a.stack[1]};
    const int32_t* t[5] = {net_ps_state, net_ps_x, net_ps_y, net_ps_dir, net_ps_anim};
    for (int k = 0; k < 5; k++) {
        if (p[k] == 0) continue;
        *(int32_t*)p[k] = t[k][i];
        eax = p[k];
    }
    return eax;
}

// ---- net1_set_player_state 0x40f48c (ret 8) ---------------------------------------------------------------------
// i in 0..9: the five tables = the arguments (EAX anim); else EAX i.
uint32_t net1_set_player_state_(const WatcomArgs& a) {
    const int32_t i = (int32_t)a.eax;
    if (i < 0 || i >= (int32_t)NET_PLAYERS) return a.eax;
    net_ps_state[i] = (int32_t)a.edx;
    net_ps_x[i] = (int32_t)a.ebx;
    net_ps_y[i] = (int32_t)a.ecx;
    net_ps_dir[i] = (int32_t)a.stack[0];
    net_ps_anim[i] = (int32_t)a.stack[1];
    return a.stack[1];
}

// ---- net1_clear_ready 0x40f894 / net1_all_clients_ready 0x40f8d4 ------------------------------------------------
uint32_t net1_clear_ready_() {
    for (int i = 0; i < (int)NET_CLIENTS; i++) net1_ready[i] = 0;
    return NET_CLIENTS - 1;                          // EAX 3 (the loop's last index)
}
// Mode != 2 -> 1. Any non-zero client slot not ready -> 0. Else 1.
uint32_t net1_all_clients_ready_() {
    if (world_net_mode != 2) return 1;
    for (int i = 0; i < (int)NET_CLIENTS; i++)
        if (net1_client_nodes[i] != 0 && net1_ready[i] == 0) return 0;
    return 1;
}

// ---- go / scheme choice / win count 0x40fa02 .. 0x40fb22 --------------------------------------------------------
uint32_t net1_clear_go_(uint32_t eax) { net1_go = 0; return eax; }
uint32_t net1_get_go_() { return (uint32_t)net1_go; }
// drop_resends_of_type(t); field = v; host -> net1_send(t, &v, 2) (EAX its); else EAX v.
uint32_t lobby_set_(const WatcomArgs& a, uint32_t type, int32_t* field) {
    const uint32_t v0 = a.eax;
    watcall(game::net1_drop_resends_of_type_addr, type, a.edx, a.ebx, a.ecx);
    *field = (int32_t)v0;
    if (world_net_mode != 2) return v0;
    uint32_t v = v0;
    return watcall(game::net1_send_addr, type, u(&v), 2, a.ecx);
}
uint32_t net1_set_scheme_choice_(const WatcomArgs& a) { return lobby_set_(a, NET_MSG_SCHEME_CHOICE, &net1_scheme_choice); }
uint32_t net1_get_scheme_choice_() { return (uint32_t)net1_scheme_choice; }
uint32_t net1_set_win_count_(const WatcomArgs& a) { return lobby_set_(a, NET_MSG_WIN_COUNT, &net1_win_count); }
uint32_t net1_get_win_count_() { return (uint32_t)net1_win_count; }

// ---- net1_get_my_node 0x40fbfd / net1_get_game_id 0x40fc22 ------------------------------------------------------
uint32_t net1_get_my_node_() { return (uint32_t)(int32_t)net1_my_node; }
uint32_t net1_get_game_id_() { return (uint32_t)net1_magic; }

// ---- net1_draw_status 0x40fc44 ----------------------------------------------------------------------------------
// sprintf(buf, msg 0x37, net1_magic) (the magic read before the message call); graf_print(main window, buf, 0x140, 0;
// 0x1ae, white, black). EAX = graf_print's. (buf [ebp-0x64] 0x64 bytes.)
uint32_t net1_draw_status_(const WatcomArgs& a) {
    char buf[0x64];
    const uint32_t magic = (uint32_t)net1_magic;
    const uint32_t fmt = watcall(game::misc_get_message_addr, NET_MSG_TXT_STATUS, a.edx, a.ebx, a.ecx);
    const uint32_t s[3] = {u(buf), fmt, magic};
    cdecl_call(game::sprintf_addr, 3, s);
    const uint32_t g[3] = {0x1ae, col_(COL_WHITE), col_(COL_BLACK)};
    return watcall_stack(game::graf_print_addr, 3, g, (uint32_t)flow_main_window, u(buf), 0x140, 0);
}

// ---- net1_get_player_name 0x40fe34 / net1_set_player_name 0x40fe55 ----------------------------------------------
uint32_t net1_get_player_name_() { return u(net1_node_name); }
// strncpy(name, s, 0x29); name[0x28] = 0. EAX = strncpy's.
uint32_t net1_set_player_name_(const WatcomArgs& a) {
    const uint32_t r = watcall(game::strncpy_addr, u(net1_node_name), a.eax, NET_NAME_LEN, a.ecx);
    net1_node_name[0x28] = 0;
    return r;
}

// ---- net1_count_clients 0x410262 --------------------------------------------------------------------------------
uint32_t net1_count_clients_() {
    int32_t n = 0;
    for (int i = 0; i < (int)NET_CLIENTS; i++)
        if (net1_client_nodes[i] != 0) n++;
    return (uint32_t)n;
}

}  // namespace

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(net1_stats_tick) { return net1_stats_tick_(a); }
ADAPTER(net1_set_mode) { return net1_set_mode_((int32_t)a.eax); }
ADAPTER(net1_get_mode) { (void)a; return net1_get_mode_(); }
ADAPTER(net1_load_node_name) { return net1_load_node_name_(a); }
ADAPTER(net1_save_node_name) { return net1_save_node_name_(a); }
ADAPTER(net1_next_seq) { (void)a; return net1_next_seq_(); }
ADAPTER(net1_alloc_resend) { return net1_alloc_resend_(a); }
ADAPTER(net1_free_resend) { return net1_free_resend_(a.eax, a.ecx); }
ADAPTER(net1_reset_queues) { return net1_reset_queues_(a); }
ADAPTER(net1_drop_resends_of_type) { return net1_drop_resends_of_type_(a); }
ADAPTER(net1_remove_node) { return net1_remove_node_(a); }
ADAPTER(net1_is_our_session) { return net1_is_our_session_(a.eax); }
ADAPTER(net1_write_netstats) { return net1_write_netstats_(a); }
ADAPTER(net1_init) { return net1_init_(a); }
ADAPTER(net1_connect) { return net1_connect_(a); }
ADAPTER(net1_disconnect) { return net1_disconnect_(a); }
ADAPTER(net1_reset_counters) { return net1_reset_counters_(a.eax); }
ADAPTER(net1_local_address) { (void)a; return net1_local_address_(); }
ADAPTER(net1_clear_out_packet) { return net1_clear_out_packet_(a.ecx); }
ADAPTER(net1_flush) { return net1_flush_(a); }
ADAPTER(net1_append_message) { return net1_append_message_(a); }
ADAPTER(net1_send) { return net1_send_(a); }
ADAPTER(net1_recv_nop) { return net1_recv_nop_(a.eax); }
ADAPTER(net1_recv_invalid) { (void)a; return net1_recv_invalid_(); }
ADAPTER(net1_set_handler) { return net1_set_handler_(a); }
ADAPTER(net1_init_handlers) { return net1_init_handlers_(a); }
ADAPTER(net1_receive) { return net1_receive_(a); }
ADAPTER(net1_service) { return net1_service_(a); }
ADAPTER(net1_get_game_node) { return net1_get_game_node_((int32_t)a.eax); }
ADAPTER(net1_get_game_name) { return net1_get_game_name_((int32_t)a.eax); }
ADAPTER(net1_get_game_players) { return net1_get_game_players_((int32_t)a.eax); }
ADAPTER(net1_get_client_node) { return net1_get_client_node_((int32_t)a.eax); }
ADAPTER(net1_get_client_name) { return net1_get_client_name_((int32_t)a.eax); }
ADAPTER(net1_clear_game_list) { (void)a; return net1_clear_game_list_(); }
ADAPTER(net1_clear_clients) { (void)a; return net1_clear_clients_(); }
ADAPTER(net1_is_available) { (void)a; return net1_is_available_(); }
ADAPTER(net1_get_info_buf) { (void)a; return net1_get_info_buf_(); }
ADAPTER(net1_set_joined) { return net1_set_joined_(a.eax); }
ADAPTER(net1_get_joined) { (void)a; return net1_get_joined_(); }
ADAPTER(net1_set_host_node) { return net1_set_host_node_(a.eax); }
ADAPTER(net1_get_host_node) { (void)a; return net1_get_host_node_(); }
ADAPTER(net1_clear_start_flag) { return net1_clear_start_flag_(a.eax); }
ADAPTER(net1_get_start_flag) { (void)a; return net1_get_start_flag_(); }
ADAPTER(net_get_player_state) { return net_get_player_state_(a); }
ADAPTER(net1_set_player_state) { return net1_set_player_state_(a); }
ADAPTER(net1_clear_ready) { (void)a; return net1_clear_ready_(); }
ADAPTER(net1_all_clients_ready) { (void)a; return net1_all_clients_ready_(); }
ADAPTER(net1_clear_go) { return net1_clear_go_(a.eax); }
ADAPTER(net1_get_go) { (void)a; return net1_get_go_(); }
ADAPTER(net1_set_scheme_choice) { return net1_set_scheme_choice_(a); }
ADAPTER(net1_get_scheme_choice) { (void)a; return net1_get_scheme_choice_(); }
ADAPTER(net1_set_win_count) { return net1_set_win_count_(a); }
ADAPTER(net1_get_win_count) { (void)a; return net1_get_win_count_(); }
ADAPTER(net1_get_my_node) { (void)a; return net1_get_my_node_(); }
ADAPTER(net1_get_game_id) { (void)a; return net1_get_game_id_(); }
ADAPTER(net1_draw_status) { return net1_draw_status_(a); }
ADAPTER(net1_get_player_name) { (void)a; return net1_get_player_name_(); }
ADAPTER(net1_set_player_name) { return net1_set_player_name_(a); }
ADAPTER(net1_count_clients) { (void)a; return net1_count_clients_(); }

// ---- footprints -------------------------------------------------------------------------------------------------
int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_player_state(const WatcomArgs& a, PortRegion* r, int max) {   // the five out pointers (non-null)
    const uint32_t p[5] = {a.edx, a.ebx, a.ecx, a.stack[0], a.stack[1]};
    int n = 0;
    for (int k = 0; k < 5 && n < max; k++)
        if (p[k]) r[n++] = {(void*)p[k], 4};
    return n;
}

PORT_FN(net1_stats_tick, net1_stats_tick_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_set_mode, net1_set_mode_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_mode, net1_get_mode_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_load_node_name, net1_load_node_name_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_save_node_name, net1_save_node_name_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_next_seq, net1_next_seq_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_alloc_resend, net1_alloc_resend_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_free_resend, net1_free_resend_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_reset_queues, net1_reset_queues_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_drop_resends_of_type, net1_drop_resends_of_type_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_remove_node, net1_remove_node_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_is_our_session, net1_is_our_session_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_write_netstats, net1_write_netstats_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_init, net1_init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_connect, net1_connect_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_disconnect, net1_disconnect_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_reset_counters, net1_reset_counters_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_local_address, net1_local_address_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_clear_out_packet, net1_clear_out_packet_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_flush, net1_flush_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_append_message, net1_append_message_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(net1_send, net1_send_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(net1_recv_nop, net1_recv_nop_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_recv_invalid, net1_recv_invalid_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_set_handler, net1_set_handler_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(net1_init_handlers, net1_init_handlers_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_receive, net1_receive_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_service, net1_service_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_game_node, net1_get_game_node_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_game_name, net1_get_game_name_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_game_players, net1_get_game_players_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_client_node, net1_get_client_node_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_client_name, net1_get_client_name_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_clear_game_list, net1_clear_game_list_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_clear_clients, net1_clear_clients_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_is_available, net1_is_available_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_info_buf, net1_get_info_buf_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_set_joined, net1_set_joined_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_joined, net1_get_joined_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_set_host_node, net1_set_host_node_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_host_node, net1_get_host_node_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_clear_start_flag, net1_clear_start_flag_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_start_flag, net1_get_start_flag_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net_get_player_state, net_get_player_state_in, 8, fp_player_state, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(net1_set_player_state, net1_set_player_state_in, 8, 0, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(net1_clear_ready, net1_clear_ready_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_all_clients_ready, net1_all_clients_ready_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_clear_go, net1_clear_go_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_go, net1_get_go_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_set_scheme_choice, net1_set_scheme_choice_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_scheme_choice, net1_get_scheme_choice_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_set_win_count, net1_set_win_count_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_win_count, net1_get_win_count_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_my_node, net1_get_my_node_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_game_id, net1_get_game_id_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_draw_status, net1_draw_status_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_get_player_name, net1_get_player_name_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_set_player_name, net1_set_player_name_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_count_clients, net1_count_clients_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
