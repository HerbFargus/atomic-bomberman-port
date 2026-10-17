// bmport -- rewrites from net1.c (see net_lib.h): the message handlers (net1_on_* and net1_player_intype, each
// handed the received record R in EAX by net1_receive) and the message builders (net1_send_*: each fills its
// payload on its own stack, or in a mem_malloc'd buffer, and hands it to net1_send).
//
// Every call to another game function goes through its original address. Registers the original doesn't set
// before a call are passed on as they came in (every function here saves the registers it doesn't take).
// Handlers: their result is ignored (PORT_VOID). Builders: EAX = net1_send's / the guard's leftover, as noted.
//
// UNDEFINED PAYLOAD BYTES. Five builders send bytes they never write (advert 0x00, join request 0x03, node list
// 0x0e, player powers 0x33 byte 0x11, player disease 0x34 bytes 0x14..0x15): the original's stack garbage goes on
// the wire. Here each of them keeps its locals in a packed struct laid out as the original's frame ([ebp - N] at
// the same offsets from the frame's base) and NOT initialised, so the undefined bytes are whatever this frame
// holds -- same length, same defined bytes, garbage that differs from the original's. Checks mask them with
// net_msg_byte_defined / net_packet_byte_defined.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "net_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
// int16 payload word n of R (d = R + 0xc; `movsx [d + 2n]` or `mov [d + 2n - 2]; sar 16`), sign-extended
inline int32_t dw(uint32_t R, int n) { return *(const int16_t*)(R + 0xc + 2 * n); }
inline uint32_t dwu(uint32_t R, int n) { return (uint32_t)dw(R, n); }
inline uint32_t dptr(uint32_t R) { return R + 0xc; }
// the sender node: dword [R] >> 16 (sign-extended) / word [R + 2] for 16-bit compares
inline int32_t sender_(uint32_t R) { return *(const int16_t*)(R + 2); }
inline uint16_t sender16_(uint32_t R) { return *(const uint16_t*)(R + 2); }
inline uint16_t d16_(uint32_t R, int n) { return *(const uint16_t*)(R + 0xc + 2 * n); }

inline bool our_session_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    return watcall(game::net1_is_our_session_addr, R, edx, ebx, ecx) != 0;
}
inline uint32_t send_(uint32_t type, const void* data, uint32_t len, uint32_t ecx) {
    return watcall(game::net1_send_addr, type, u(data), len, ecx);
}
inline uint32_t drop_(uint32_t type, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    return watcall(game::net1_drop_resends_of_type_addr, type, edx, ebx, ecx);
}
void debug_print_(int n, const uint32_t* args) { cdecl_call(game::gnw_debug_print_addr, n, args); }

const uint32_t NET1_FILE = 0x458c2f;   // "net1.c" (mem_malloc / mem_free tag)

// ================================================================================================================
// THE HANDLERS (R = net1_recv_record; d = R + 0xc; dN = int16 payload word N)
// ================================================================================================================

// net1_on_game_advert 0x40cf93 (type 0): client only, NO session test. A slot already holding the sender's node ->
// its player count = d0; else the first empty slot (node 0) takes node, count and strncpy(name, d + 2, 0x29)
// (may stay unterminated). List full -> nothing.
void on_game_advert_(uint32_t R, uint32_t ecx) {
    if (world_net_mode != 1) return;
    for (int32_t i = 0; i < 10; i++) {
        if ((uint16_t)net1_game_nodes[i] == sender16_(R)) {
            net1_game_players[i] = dw(R, 0);
            return;
        }
    }
    for (int32_t i = 0; i < 10; i++) {
        if (net1_game_nodes[i] == 0) {
            net1_game_nodes[i] = (int16_t)sender16_(R);
            net1_game_players[i] = dw(R, 0);
            watcall(game::strncpy_addr, u(net1_game_names[i]), dptr(R) + 2, 0x29, ecx);
            return;
        }
    }
}

// net1_on_host_gone 0x40d073 (type 1): our session && client: every game slot of the sender cleared (node 0,
// name[0] = 0); the sender is the host (int32 compare with net1_host_node) -> net1_host_node = 0 (HOST LOST).
void on_host_gone_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 1) return;
    for (int32_t i = 0; i < 10; i++) {
        if ((uint16_t)net1_game_nodes[i] == sender16_(R)) {
            net1_game_nodes[i] = 0;
            net1_game_names[i][0] = 0;
        }
    }
    if (sender_(R) == net1_host_node) net1_host_node = 0;
}

// net1_on_host_gone_msg 0x40d10b (type 2, net1_shutdown's): net1_on_host_gone(R) (registers passed on).
void on_host_gone_msg_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    watcall(game::net1_on_host_gone_addr, R, edx, ebx, ecx);
}

// net1_on_join_accepted 0x40d12d (type 0x12): client && d0 == my node (16-bit) -> net1_host_node = sender
// (sign-extended). No session test.
void on_join_accepted_(uint32_t R) {
    if (world_net_mode != 1) return;
    if (d16_(R, 0) != (uint16_t)net1_my_node) return;
    net1_host_node = sender_(R);
}

// net1_on_join_request 0x40d175 (type 3): host && d0 == my node (16-bit): the sender already in client slot i ->
// net1_send_join_accept(i); else the first empty slot: node = sender, strncpy(client_names[i], d + 2, 0x29),
// net1_send_join_accept(i). Full -> nothing. No session test.
void on_join_request_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (world_net_mode != 2) return;
    if (d16_(R, 0) != (uint16_t)net1_my_node) return;
    for (int32_t i = 0; i < 4; i++) {
        if ((uint16_t)net1_client_nodes[i] == sender16_(R)) {
            watcall(game::net1_send_join_accept_addr, (uint32_t)i, edx, ebx, ecx);
            return;
        }
    }
    for (int32_t i = 0; i < 4; i++) {
        if (net1_client_nodes[i] == 0) {
            net1_client_nodes[i] = (int16_t)sender16_(R);
            watcall(game::strncpy_addr, u(net1_client_names[i]), dptr(R) + 2, 0x29, ecx);
            watcall(game::net1_send_join_accept_addr, (uint32_t)i, dptr(R) + 2, 0x29, ecx);
            return;
        }
    }
}

// net1_on_node_list 0x40d251 (type 0xe): our session -> net1_joined = 1; net1_node_count = d0; memcpy(net1_nodes,
// d + 2, 10) -- ALWAYS 10 bytes (slots past d0 get the host's undefined bytes: kept). Not our session -> every game
// slot of the sender cleared (that game went to another session).
void on_node_list_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) {
        for (int32_t i = 0; i < 10; i++) {
            if ((uint16_t)net1_game_nodes[i] == sender16_(R)) {
                net1_game_nodes[i] = 0;
                net1_game_names[i][0] = 0;
            }
        }
        return;
    }
    net1_joined = 1;
    net1_node_count = (int16_t)d16_(R, 0);
    watcall(game::memcpy_addr, u(net1_nodes), dptr(R) + 2, 10, ecx);
}

// net1_on_client_leave 0x40d2f8 (type 0x27): our session && host -> every client slot of the sender cleared (node 0,
// name[0] = 0). The node stays in net1_nodes (its resend records retry until given up).
void on_client_leave_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 2) return;
    for (int32_t i = 0; i < 4; i++) {
        if ((uint16_t)net1_client_nodes[i] == sender16_(R)) {
            net1_client_nodes[i] = 0;
            net1_client_names[i][0] = 0;
        }
    }
}

// net1_player_intype 0x40d372 (type 0x28): our session -> print "net1_player_intype(): "; i = d0 (not 0..9 ->
// return); print "Player %u - "; d1 == 0 -> print "OFF\n", you_set_control(i, 0, 0); else print "NET\n",
// you_set_control(i, 4, 0) (every non-zero type becomes a NETWORK player; d2 is read but unused).
void player_intype_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    uint32_t a1[1] = {0x458d5f};
    debug_print_(1, a1);
    const int32_t i = dw(R, 0);
    const int32_t type = dw(R, 1);
    if (i < 0 || i >= 10) return;
    uint32_t a2[2] = {0x458d76, (uint32_t)i};
    debug_print_(2, a2);
    if (type == 0) {
        uint32_t a3[1] = {0x458d83};
        debug_print_(1, a3);
        watcall(game::you_set_control_addr, (uint32_t)i, 0, 0, ecx);
    } else {
        uint32_t a3[1] = {0x458d88};
        debug_print_(1, a3);
        watcall(game::you_set_control_addr, (uint32_t)i, 4, 0, ecx);
    }
}

// net1_on_player_team 0x40d432 (type 0x3a): our session, 0 <= d0 < 10 -> you_set_team(d0, d1).
void on_player_team_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    const int32_t i = dw(R, 0);
    const int32_t t = dw(R, 1);
    if (i < 0 || i >= 10) return;
    watcall(game::you_set_team_addr, (uint32_t)i, (uint32_t)t, ebx, ecx);
}

// net1_on_menu_key 0x40d48e (type 0x20): our session -> menu_queue_key(d0) (from any node).
void on_menu_key_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    watcall(game::menu_queue_key_addr, dwu(R, 0), edx, ebx, ecx);
}

// net1_on_client_notice 0x40d4c8 (type 0x29): our session && client && d0 == my node (16-bit) -> net1_start_flag = 1.
void on_client_notice_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 1) return;
    if (d16_(R, 0) != (uint16_t)net1_my_node) return;
    net1_start_flag = 1;
}

// net1_on_player_state 0x40d519 (type 4): our session: client && sender == host (int32) -> net1_go = 1 (ANY host
// state message counts as GO: kept); 0 <= d0 < 10 -> the five tables [d0] = d1..d5.
void on_player_state_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode == 1 && sender_(R) == net1_host_node) net1_go = 1;
    const int32_t i = dw(R, 0);
    if (i < 0 || i >= 10) return;
    net_ps_state[i] = dw(R, 1);
    net_ps_x[i] = dw(R, 2);
    net_ps_y[i] = dw(R, 3);
    net_ps_dir[i] = dw(R, 4);
    net_ps_anim[i] = dw(R, 5);
}

// net1_on_cell_raw 0x40d5ee (type 5): our session && client -> map_set_cell_raw(d0, d1, d2).
void on_cell_raw_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 1) return;
    watcall(game::map_set_cell_raw_addr, dwu(R, 0), dwu(R, 1), dwu(R, 2), ecx);
}

// net1_on_map_row_request 0x40d642 (type 6): our session && host -> net1_send_map_column(d1) (the request is (x, y):
// the ROW y, `mov [d]; sar 16`; then flushes).
void on_map_row_request_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 2) return;
    watcall(game::net1_send_map_column_addr, dwu(R, 1), edx, ebx, ecx);
}

// net1_on_bomb_create 0x40d687 (type 0x21): our session (any mode) -> bomb_place(d0, d1, d2, d3; d4, d5, d6, d7, d8,
// 1); map_set_cell(d0, d1, 0).
void on_bomb_create_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    const uint32_t s[6] = {dwu(R, 4), dwu(R, 5), dwu(R, 6), dwu(R, 7), dwu(R, 8), 1};
    watcall_stack(game::bomb_place_addr, 6, s, dwu(R, 0), dwu(R, 1), dwu(R, 2), dwu(R, 3));
    watcall(game::map_set_cell_addr, dwu(R, 0), dwu(R, 1), 0, dwu(R, 3));
}

// net1_on_bomb_update 0x40d724 (type 0x22): our session -> bomb_net_explode(d0, d1, d2, d3).
void on_bomb_update_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    watcall(game::bomb_net_explode_addr, dwu(R, 0), dwu(R, 1), dwu(R, 2), dwu(R, 3));
}

// net1_on_client_ready 0x40d778 (type 0x2a): host (tested FIRST) && our session -> the first client slot holding
// the sender (16-bit) -> net1_ready[i] = 1.
void on_client_ready_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (world_net_mode != 2) return;
    if (!our_session_(R, edx, ebx, ecx)) return;
    for (int32_t i = 0; i < 4; i++) {
        if (sender16_(R) == (uint16_t)net1_client_nodes[i]) {
            net1_ready[i] = 1;
            return;
        }
    }
}

// net1_on_powerup_set 0x40d7e7 (type 0x23): our session && !you_player_at_cell(d0, d1) -> power_net_set(d0, d1, d2,
// d3).
void on_powerup_set_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (watcall(game::you_player_at_cell_addr, dwu(R, 0), dwu(R, 1), ebx, ecx) != 0) return;
    watcall(game::power_net_set_addr, dwu(R, 0), dwu(R, 1), dwu(R, 2), dwu(R, 3));
}

// net1_on_powerup_row_request 0x40d852 (type 7): our session && host -> net1_send_power_column(d1) (the ROW y of the
// (x, y) request; flushes).
void on_powerup_row_request_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 2) return;
    watcall(game::net1_send_power_column_addr, dwu(R, 1), edx, ebx, ecx);
}

// extra_set(e0, e1, e2, e3; e4, e5, e6, e7) for the 8 int16 words at p (ret 0x10)
void extra_set_8_(uint32_t p) {
    auto w = [p](int n) { return (uint32_t)(int32_t) * (const int16_t*)(p + 2 * n); };
    const uint32_t s[4] = {w(4), w(5), w(6), w(7)};
    watcall_stack(game::extra_set_addr, 4, s, w(0), w(1), w(2), w(3));
}

// net1_on_extra 0x40d897 (type 0xf, DEAD sender): our session -> extra_set(d0, d1, d2, d3; d4, d5, d6, d7).
void on_extra_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    extra_set_8_(dptr(R));
}

// net1_on_extra_block 0x40d913 (type 0x10): our session -> 10 x extra_set of consecutive 16-byte records.
void on_extra_block_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    uint32_t p = dptr(R);
    for (int32_t i = 0; i < 10; i++) {
        extra_set_8_(p);
        p += 0x10;
    }
}

// net1_on_extra_request 0x40d9b0 (type 0xd): our session && host -> extra_send_block(d0) (sends; flushes).
void on_extra_request_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 2) return;
    watcall(game::extra_send_block_addr, dwu(R, 0), edx, ebx, ecx);
}

// net1_on_extra_end 0x40d9f3 (type 0x11): our session && client -> extra_net_end(d0).
void on_extra_end_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 1) return;
    watcall(game::extra_net_end_addr, dwu(R, 0), edx, ebx, ecx);
}

// net1_on_bomb_position 0x40da36 (type 8): our session -> bomb_net_set_pos(d0, d1, d2, d3).
void on_bomb_position_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    watcall(game::bomb_net_set_pos_addr, dwu(R, 0), dwu(R, 1), dwu(R, 2), dwu(R, 3));
}

// net1_on_player_setup 0x40da8a (type 0x24; MISNAMED: a remote player was KILLED): our session ->
// you_die_remote(d0, d1, d2) (player, death type, killer).
void on_player_setup_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    watcall(game::you_die_remote_addr, dwu(R, 0), dwu(R, 1), dwu(R, 2), ecx);
}

// net1_on_host_alive 0x40dad5 (type 9 = GO): client && sender == host (int32) -> net1_go = 1. No session test.
void on_host_alive_(uint32_t R) {
    if (world_net_mode != 1) return;
    if (sender_(R) == net1_host_node) net1_go = 1;
}

// net1_on_lobby_level 0x40db12 (0x2b) / _lobby_wins 0x40db4f (0x2c) / _game_state 0x40db8c (0x25) /
// _match_decided 0x40dbc9 (0x26): our session && client -> the global = d0.
void on_set_global_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx, uint32_t addr) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 1) return;
    G(int32_t, addr) = dw(R, 0);
}

// net1_on_map_row 0x40dc06 (type 0xa): our session && client -> for x < map_arena_w (OUR width): map_set_cell_raw(
// x, d0, d[1 + x]).
void on_map_row_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 1) return;
    for (int32_t x = 0; x < map_arena_w; x++)
        watcall(game::map_set_cell_raw_addr, (uint32_t)x, dwu(R, 0), dwu(R, 1 + x), ecx);
}

// net1_on_powerup_row 0x40dc77 (type 0xb): our session && client -> for x < map_arena_w: power_net_set(x, d0,
// d[1 + 2x], d[2 + 2x]).
void on_powerup_row_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 1) return;
    for (int32_t x = 0; x < map_arena_w; x++)
        watcall(game::power_net_set_addr, (uint32_t)x, dwu(R, 0), dwu(R, 1 + 2 * x), dwu(R, 2 + 2 * x));
}

// net1_on_ack 0x40dcfc (type 0xc): our session && d0 == my node (16-bit) -> the FIRST live resend record whose
// stored seq (u16 copy + 8) == d1 is the only one looked at: the sender's slot s in net1_nodes (first 16-bit match)
// with acked[s] == 0 -> acked[s] = 1, ++acks, acks >= node_count - 1 -> net1_free_resend(rec). No slot / already
// acked -> nothing.
void on_ack_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (d16_(R, 0) != (uint16_t)net1_my_node) return;
    net1_resend* rec = net1_resends;
    for (int32_t k = 0; k < NET_RESENDS; k++, rec++) {
        const uint8_t* copy = rec->copy;
        if (!copy) continue;
        if (*(const uint16_t*)(copy + 8) != d16_(R, 1)) continue;
        for (int32_t s = 0; s < 5; s++) {
            if ((uint16_t)net1_nodes[s] != sender16_(R)) continue;
            if (rec->acked[s] == 0) {
                rec->acked[s] = 1;
                rec->acks = (int32_t)((uint32_t)rec->acks + 1);
                const int32_t need = (int32_t)net1_node_count - 1;
                if (!(need > rec->acks)) watcall(game::net1_free_resend_addr, u(rec), (uint32_t)need, ebx, ecx);
            }
            return;
        }
        return;
    }
}

// net1_on_set_clock 0x40de02 (type 0x2d): our session && client -> clock_set_remaining(d0).
void on_set_clock_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 1) return;
    watcall(game::clock_set_remaining_addr, dwu(R, 0), edx, ebx, ecx);
}

// net1_on_node_quit 0x40de45 (type 0x2e): our session (any mode) -> for i < 10: d[i] != 0 ->
// you_drop_network_player(i); every client slot of the sender cleared; net1_remove_node(sender) (prints).
void on_node_quit_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    for (int32_t i = 0; i < 10; i++)
        if (d16_(R, i) != 0) watcall(game::you_drop_network_player_addr, (uint32_t)i, edx, ebx, ecx);
    for (int32_t i = 0; i < 4; i++) {
        if ((uint16_t)net1_client_nodes[i] == sender16_(R)) {
            net1_client_nodes[i] = 0;
            net1_client_names[i][0] = 0;
        }
    }
    watcall(game::net1_remove_node_addr, (uint32_t)sender_(R), edx, ebx, ecx);
}

// net1_on_powerup_destroy 0x40deff (type 0x2f): our session (any mode) -> power_net_take(d0, d1).
void on_powerup_destroy_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    watcall(game::power_net_take_addr, dwu(R, 0), dwu(R, 1), ebx, ecx);
}

// net1_on_set_cell 0x40df41 (type 0x30): our session && client -> map_set_cell(d0, d1, d2).
void on_set_cell_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 1) return;
    watcall(game::map_set_cell_addr, dwu(R, 0), dwu(R, 1), dwu(R, 2), ecx);
}

// net1_on_options 0x40df95 (type 0x31): our session && client -> the 8 options = d0..d7 (sign-extended), in
// net1_send_game_settings' order.
void on_options_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 1) return;
    you_opt_win_by_kills = dw(R, 0);
    flow_opt_stomped_detonate = dw(R, 1);
    bomb_opt_conveyor_speed = dw(R, 2);
    you_opt_team_play = dw(R, 3);
    flow_opt_enclosement_depth = dw(R, 4);
    world_opt_playtime = dw(R, 5);
    bomb_opt_diseases_destroyable = dw(R, 6);
    you_opt_lost_net_revert_ai = dw(R, 7);
}

// net1_on_player_score 0x40e03d (type 0x32): our session -> you_get_control(d0, &type, &num); type != 0 && != 4 (a
// LOCAL player here) -> player_set_field_6a(d0, d1) (points), player_set_field_6c(d0, d2) (kills).
// type / num: written by you_get_control only for d0 in 0..9; out of range the original reads its uninitialised
// stack -- zeroed here (type 0 -> nothing).
void on_player_score_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    int32_t num = 0, type = 0;   // [ebp-4], [ebp-8]: uninitialised in the original (see above)
    watcall(game::you_get_control_addr, dwu(R, 0), u(&type), u(&num), ecx);
    if (type == 0 || type == 4) return;
    watcall(game::player_set_field_6a_addr, dwu(R, 0), dwu(R, 1), u(&num), ecx);
    watcall(game::player_set_field_6c_addr, dwu(R, 0), dwu(R, 2), u(&num), ecx);
}

// net1_on_player_powers 0x40e0b2 (type 0x33): our session -> player_set_name(d0, d + 2) (= set the 15 power bytes;
// byte 15 of them is the sender's undefined byte 0x11).
void on_player_powers_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    watcall(game::player_set_name_addr, dwu(R, 0), dptr(R) + 2, ebx, ecx);
}

// net1_on_player_disease 0x40e0f2 (type 0x34): our session -> player_set_net_info(d0, d1, d2, d + 6).
void on_player_disease_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    watcall(game::player_set_net_info_addr, dwu(R, 0), dwu(R, 1), dwu(R, 2), dptr(R) + 6);
}

// net1_on_start_positions 0x40e143 (type 0x35): our session && client -> print "Player startlocs:\n"; for i < 10:
// print("\t%u:  (%3d,%3d)\n", i, d[2i], d[2i + 1]); you_start_x[i] = d[2i], you_start_y[i] = d[2i + 1]; print "\n".
void on_start_positions_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    if (world_net_mode != 1) return;
    uint32_t a1[1] = {0x458d8d};
    debug_print_(1, a1);
    for (int32_t i = 0; i < 10; i++) {
        uint32_t a[4] = {0x458da0, (uint32_t)i, dwu(R, 2 * i), dwu(R, 2 * i + 1)};
        debug_print_(4, a);
        you_start_x[i] = dw(R, 2 * i);
        you_start_y[i] = dw(R, 2 * i + 1);
    }
    uint32_t a2[1] = {0x458d19};
    debug_print_(1, a2);
}

// net1_on_bomb_punch 0x40e21a (type 0x36, sent by the punch code): our session -> bomb_net_punch(d0, d1).
void on_bomb_punch_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    watcall(game::bomb_net_punch_addr, dwu(R, 0), dwu(R, 1), ebx, ecx);
}

// net1_on_bomb_kick 0x40e25c (type 0x37, sent by the kick code): our session -> bomb_net_kick(d0, d1).
void on_bomb_kick_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    watcall(game::bomb_net_kick_addr, dwu(R, 0), dwu(R, 1), ebx, ecx);
}

// net1_on_field 0x40e29e (type 0x38): our session (any mode) -> world_current_field = d0 (sign-extended).
void on_field_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    world_current_field = dwu(R, 0);
}

// net1_on_kface_player 0x40e2d8 (type 0x39): our session -> player_set_watched(d0).
void on_kface_player_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    watcall(game::player_set_watched_addr, dwu(R, 0), edx, ebx, ecx);
}

// net1_on_values 0x40e312 (type 0x3b): our session -> net1_values_received = 1; for i < d0 (signed, re-read every
// pass, UNCHECKED: a count past the payload reads R's stale bytes, past R the stack): value_set(d[1 + 2i],
// d[2 + 2i]).
void on_values_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    net1_values_received = 1;
    for (int32_t i = 0; dw(R, 0) > i; i++)
        watcall(game::value_set_addr, dwu(R, 1 + 2 * i), dwu(R, 2 + 2 * i), ebx, ecx);
}

// net1_on_bomb_remove 0x40e38d (type 0x3c): our session -> bomb_net_remove(d0).
void on_bomb_remove_(uint32_t R, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (!our_session_(R, edx, ebx, ecx)) return;
    watcall(game::bomb_net_remove_addr, dwu(R, 0), edx, ebx, ecx);
}

// ================================================================================================================
// THE BUILDERS
// ================================================================================================================

// ---- the five partly-undefined frames (packed, [ebp - N] at offset frame_size - N; never initialised) ----
#pragma pack(push, 1)
struct advert_frame {          // net1_send_game_advert, sub esp 0x58
    int16_t count;             // [ebp-0x58] payload +0
    char name[0x52];           // [ebp-0x56] payload +2.. (strcpy); payload ends at [ebp-6]
    int32_t i;                 // [ebp-4]
};
struct join_frame {            // net1_send_join_request, sub esp 0x6c
    uint8_t buf[0x64];         // [ebp-0x6c] payload: +0 game node, +2 name (0x2b bytes sent)
    int32_t sel;               // [ebp-8]
    uint32_t p;                // [ebp-4] = &buf
};
struct node_list_frame {       // net1_send_node_list, sub esp 0x14
    int16_t count;             // [ebp-0x14] payload +0
    uint8_t nodes[10];         // [ebp-0x12] payload +2 (memcpy count * 2 bytes)
    int32_t j;                 // [ebp-8]
    int32_t k;                 // [ebp-4]
};
struct powers_frame {          // net1_send_player_powers, sub esp 0x1c
    int16_t i;                 // [ebp-0x1c] payload +0
    uint8_t powers[15];        // [ebp-0x1a] payload +2 (memcpy 15)
    uint8_t undef11;           // [ebp-0xb]  payload +0x11: NEVER WRITTEN
    uint8_t pad[2];            // [ebp-0xa]
    int32_t a_i;               // [ebp-8]
    uint32_t a_p;              // [ebp-4]
};
struct disease_frame {         // net1_send_player_disease, sub esp 0x28
    int16_t i, ms, len;        // [ebp-0x28] payload +0, +2, +4
    uint8_t d[14];             // [ebp-0x22] payload +6 (memcpy 14)
    uint8_t undef14[2];        // [ebp-0x14] payload +0x14, +0x15: NEVER WRITTEN
    uint8_t pad[2];            // [ebp-0x12]
    int32_t a_ms;              // [ebp-0x10]
    int32_t a_i;               // [ebp-0xc]
    uint32_t a_p;              // [ebp-8]
    int32_t a_len;             // [ebp-4]
};
#pragma pack(pop)
static_assert(sizeof(advert_frame) == 0x58 && offsetof(advert_frame, i) == 0x54, "advert frame");
static_assert(sizeof(join_frame) == 0x6c && offsetof(join_frame, sel) == 0x64, "join frame");
static_assert(sizeof(node_list_frame) == 0x14 && offsetof(node_list_frame, j) == 0xc, "node list frame");
static_assert(sizeof(powers_frame) == 0x1c && offsetof(powers_frame, undef11) == 0x11, "powers frame");
static_assert(sizeof(disease_frame) == 0x28 && offsetof(disease_frame, undef14) == 0x14, "disease frame");

// net1_send_game_advert 0x40ebc1 (type 0, 0x52 bytes): count = client slots with node > 0 (SIGNED int16: negative
// node ids are not counted; 16-bit counter); strcpy(name, net1_node_name); send. Bytes past the name's NUL are
// UNDEFINED (frame garbage).
uint32_t send_game_advert_(uint32_t ebx, uint32_t ecx) {
    advert_frame f;   // deliberately not initialised (see the file header)
    f.count = 0;
    for (f.i = 0; f.i < 4; f.i++)
        if (net1_client_nodes[f.i] > 0) f.count = (int16_t)(f.count + 1);
    watcall(game::strcpy_addr, u(f.name), u(net1_node_name), ebx, ecx);
    return send_(NET_MSG_GAME_ADVERT, &f, NET_LEN_GAME_ADVERT, ecx);
}

// net1_send_game_closed 0x40ec29 (type 1) / _closed2 0x40ec4c (type 2): send, no payload.
uint32_t send_empty_(uint32_t type, uint32_t ecx) { return send_(type, 0, 0, ecx); }

// net1_send_join_request 0x40ec6f (type 3, 0x2b bytes): word 0 = net1_game_nodes[sel] (sel UNCHECKED); strcpy(+2,
// net1_node_name); send. Bytes past the name's NUL are UNDEFINED.
uint32_t send_join_request_(int32_t sel, uint32_t ebx, uint32_t ecx) {
    join_frame f;     // deliberately not initialised
    f.sel = sel;
    f.p = u(f.buf);
    *(int16_t*)f.p = *(const int16_t*)(0x4600d8 + (uint32_t)sel * 2);
    watcall(game::strcpy_addr, f.p + 2, u(net1_node_name), ebx, ecx);
    return send_(NET_MSG_JOIN_REQUEST, f.buf, NET_LEN_JOIN_REQUEST, ecx);
}

// net1_send_join_accept 0x40ecc3 (type 0x12, 2 bytes): v = net1_client_nodes[slot] (a dword local whose high half is
// (slot * 2)'s; only the low word is sent); net1_drop_resends_of_type(0x12) (unreliable: a no-op walk); send.
uint32_t send_join_accept_(int32_t slot, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    const uint32_t t = (uint32_t)slot * 2;
    uint32_t v = (t & 0xffff0000u) | *(const uint16_t*)(0x45ffa4 + t);
    drop_(NET_MSG_JOIN_ACCEPT, edx, ebx, ecx);
    return send_(NET_MSG_JOIN_ACCEPT, &v, 2, ecx);
}

// net1_send_node_list 0x40ed08 (type 0xe, 0xc bytes; host only, else EAX = entry): net1_nodes[0] = my node, then
// each non-zero client node (slots past them are NOT cleared); net1_node_count = k; payload: count, then
// memcpy(count * 2) of net1_nodes. The 10 - 2 * count trailing bytes are UNDEFINED.
uint32_t send_node_list_(uint32_t eax, uint32_t ecx) {
    if (world_net_mode != 2) return eax;
    node_list_frame f;   // deliberately not initialised
    f.k = 0;
    net1_nodes[f.k++] = net1_my_node;
    for (f.j = 0; f.j < 4; f.j++)
        if (net1_client_nodes[f.j] != 0) net1_nodes[f.k++] = net1_client_nodes[f.j];
    net1_node_count = (int16_t)f.k;
    f.count = net1_node_count;
    const int32_t n = net1_node_count;
    watcall(game::memcpy_addr, u(f.nodes), u(net1_nodes), (uint32_t)(n + n), ecx);
    return send_(NET_MSG_NODE_LIST, &f, NET_LEN_NODE_LIST, ecx);
}

// net1_send_leave 0x40edc9 (type 0x27, no payload): send; 10 x {net1_service; misc_delay(100)}. EAX = 9 (the loop
// counter's last load).
uint32_t send_leave_(uint32_t ecx) {
    uint32_t eax = send_(NET_MSG_LEAVE, 0, 0, ecx);
    for (int32_t i = 0; i < 10; i++) {
        watcall(game::net1_service_addr, eax, 0, 0, ecx);
        watcall(game::misc_delay_addr, 100, 0, 0, ecx);
        eax = (uint32_t)i;
    }
    return eax;
}

// net1_send_player_intype 0x40ee16 (type 0x28): {i, type, num} words.
uint32_t send_player_intype_(uint32_t i, uint32_t type, uint32_t num, uint32_t ecx) {
    const int16_t p[3] = {(int16_t)i, (int16_t)type, (int16_t)num};
    return send_(NET_MSG_PLAYER_INTYPE, p, NET_LEN_PLAYER_INTYPE, ecx);
}

// net1_send_player_team 0x40ee59 (type 0x3a): {i, team}.
uint32_t send_player_team_(uint32_t i, uint32_t team, uint32_t ecx) {
    const int16_t p[2] = {(int16_t)i, (int16_t)team};
    return send_(NET_MSG_PLAYER_TEAM, p, NET_LEN_PLAYER_TEAM, ecx);
}

// net1_send_start_to_clients 0x40ee94 (type 0x29; host only, else EAX = entry): misc_progress_title(msg 0x55); for
// i < 4: misc_progress(i * 10); client node -> send (that node), 10 x {net1_service; misc_delay(100)}.
// misc_progress(100) (EAX its).
uint32_t send_start_to_clients_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (world_net_mode != 2) return eax;
    eax = watcall(game::misc_get_message_addr, 0x55, edx, ebx, ecx);
    watcall(game::misc_progress_title_addr, eax, edx, ebx, ecx);
    for (int32_t i = 0; i < 4; i++) {
        watcall(game::misc_progress_addr, (uint32_t)(i * 10), edx, ebx, ecx);
        if (net1_client_nodes[i] == 0) continue;
        uint32_t node = (((uint32_t)i * 2) & 0xffff0000u) | (uint16_t)net1_client_nodes[i];
        eax = send_(NET_MSG_START_NOTICE, &node, 2, ecx);
        for (int32_t j = 0; j < 10; j++) {
            watcall(game::net1_service_addr, eax, 0, 0, ecx);
            watcall(game::misc_delay_addr, 100, 0, 0, ecx);
            eax = (uint32_t)j;
        }
    }
    return watcall(game::misc_progress_addr, 100, edx, ebx, ecx);
}

// net1_send_player_state 0x40ef4e (type 4, ret 8): i not 0..9 -> EAX i. state, x, y, dir, anim all equal to the
// tables -> no send, EAX = net_ps_anim[i]. Else the tables = the args (they are the "last sent" cache) and send.
uint32_t send_player_state_(int32_t i, int32_t state, int32_t x, int32_t y, int32_t dir, int32_t anim) {
    if (i < 0 || i >= 10) return (uint32_t)i;
    if (net_ps_state[i] == state && net_ps_x[i] == x && net_ps_y[i] == y && net_ps_dir[i] == dir &&
        net_ps_anim[i] == anim)
        return (uint32_t)net_ps_anim[i];
    net_ps_state[i] = state;
    net_ps_x[i] = x;
    net_ps_y[i] = y;
    net_ps_dir[i] = dir;
    net_ps_anim[i] = anim;
    const int16_t p[6] = {(int16_t)i, (int16_t)state, (int16_t)x, (int16_t)y, (int16_t)dir, (int16_t)anim};
    return send_(NET_MSG_PLAYER_STATE, p, NET_LEN_PLAYER_STATE, (uint32_t)y);
}

// One-word messages: v (a dword local) = the argument; send its low word.
uint32_t send_word_(uint32_t type, uint32_t v, uint32_t ecx) { return send_(type, &v, 2, ecx); }
// ... the same after net1_drop_resends_of_type(type) (only the latest copy is retransmitted)
uint32_t send_word_drop_(uint32_t type, uint32_t v, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    drop_(type, edx, ebx, ecx);
    return send_(type, &v, 2, ecx);
}
// Two-word messages {a, b}.
uint32_t send_pair_(uint32_t type, uint32_t a, uint32_t b, uint32_t ecx) {
    const int16_t p[2] = {(int16_t)a, (int16_t)b};
    return send_(type, p, 4, ecx);
}
// Three-word messages {a, b, c}.
uint32_t send_triple_(uint32_t type, uint32_t a, uint32_t b, uint32_t c, uint32_t ecx) {
    const int16_t p[3] = {(int16_t)a, (int16_t)b, (int16_t)c};
    return send_(type, p, 6, ecx);
}
// Four-word messages {a, b, c, d} (ECX = d at the send).
uint32_t send_quad_(uint32_t type, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    const int16_t p[4] = {(int16_t)a, (int16_t)b, (int16_t)c, (int16_t)d};
    return send_(type, p, 8, d);
}

// net1_send_bomb_drop 0x40f096 (type 0x21, ret 0x14): mode 0 -> EAX = col. Else the 9 words (col, row, type,
// colour, owner, range, fuse, delay, id).
uint32_t send_bomb_drop_(const WatcomArgs& a) {
    if (world_net_mode == 0) return a.eax;
    const int16_t p[9] = {(int16_t)a.eax, (int16_t)a.edx, (int16_t)a.ebx, (int16_t)a.ecx, (int16_t)a.stack[0],
                          (int16_t)a.stack[1], (int16_t)a.stack[2], (int16_t)a.stack[3], (int16_t)a.stack[4]};
    return send_(NET_MSG_BOMB_DROP, p, NET_LEN_BOMB_DROP, a.ecx);
}

// net1_send_bomb_update 0x40f10f (type 0x22 = the bomb EXPLODES): mode 0 -> EAX = id. Else {id, x, y, dir}.
uint32_t send_bomb_update_(uint32_t id, uint32_t x, uint32_t y, uint32_t dir) {
    if (world_net_mode == 0) return id;
    return send_quad_(NET_MSG_BOMB_EXPLODE, id, x, y, dir);
}

// net1_send_map_column 0x40f504 (type 0xa; MISNAMED: sends a ROW): size = (map_arena_w + 1) * 2; buf =
// mem_malloc(size, "net1.c", 0x8e0) (unchecked); buf[0] = row; buf[1 + x] = map_cell(x, row) for x < w; send;
// mem_free(buf, .., 0x8e6); net1_flush (EAX its).
uint32_t send_map_column_(int32_t row, uint32_t ecx) {
    const int32_t size = (int32_t)(((uint32_t)map_arena_w + 1) * 2);
    const uint32_t buf = watcall(game::mem_malloc_addr, (uint32_t)size, NET1_FILE, 0x8e0, ecx);
    *(int16_t*)buf = (int16_t)row;
    for (int32_t x = 0; x < map_arena_w; x++) {
        const uint32_t v = watcall(game::map_cell_addr, (uint32_t)x, (uint32_t)row, 0x8e0, ecx);
        *(int16_t*)(buf + (uint32_t)x * 2 + 2) = (int16_t)v;
    }
    send_(NET_MSG_MAP_ROW, (const void*)buf, (uint32_t)size, ecx);
    const uint32_t r = watcall(game::mem_free_addr, buf, NET1_FILE, 0x8e6, ecx);
    return watcall(game::net1_flush_addr, r, NET1_FILE, 0x8e6, ecx);
}

// net1_send_power_column 0x40f623 (type 0xb; a ROW): size = map_arena_w * 4 + 2; buf = mem_malloc(size, .., 0x90c);
// buf[0] = row; per x < w: rec = power_at(x, row) -> (rec word +0, word +4), else (0, 0); send; mem_free(.., 0x919);
// net1_flush (EAX its).
uint32_t send_power_column_(int32_t row, uint32_t ecx) {
    const int32_t size = (int32_t)((uint32_t)map_arena_w * 4 + 2);
    const uint32_t buf = watcall(game::mem_malloc_addr, (uint32_t)size, NET1_FILE, 0x90c, ecx);
    *(int16_t*)buf = (int16_t)row;
    for (int32_t x = 0; x < map_arena_w; x++) {
        const uint32_t rec = watcall(game::power_at_addr, (uint32_t)x, (uint32_t)row, 0x90c, ecx);
        int16_t* p = (int16_t*)(buf + (uint32_t)x * 4);
        if (rec) {
            p[1] = *(const int16_t*)rec;
            p[2] = *(const int16_t*)(rec + 4);
        } else {
            p[1] = 0;
            p[2] = 0;
        }
    }
    send_(NET_MSG_POWER_ROW, (const void*)buf, (uint32_t)size, ecx);
    const uint32_t r = watcall(game::mem_free_addr, buf, NET1_FILE, 0x919, ecx);
    return watcall(game::net1_flush_addr, r, NET1_FILE, 0x919, ecx);
}

// net1_send_extra 0x40f796 (type 0xf, DEAD, ret 0x10): the 8 words.
uint32_t send_extra_(const WatcomArgs& a) {
    const int16_t p[8] = {(int16_t)a.eax, (int16_t)a.edx, (int16_t)a.ebx, (int16_t)a.ecx,
                          (int16_t)a.stack[0], (int16_t)a.stack[1], (int16_t)a.stack[2], (int16_t)a.stack[3]};
    return send_(NET_MSG_EXTRA, p, NET_LEN_EXTRA, a.ecx);
}

// net1_send_extras_block 0x40f7ff (type 0x10): send the caller's 0xa0 bytes; net1_flush (EAX its).
uint32_t send_extras_block_(uint32_t buf, uint32_t ecx) {
    const uint32_t r = send_(NET_MSG_EXTRAS_BLOCK, (const void*)buf, NET_LEN_EXTRAS_BLOCK, ecx);
    return watcall(game::net1_flush_addr, r, buf, NET_LEN_EXTRAS_BLOCK, ecx);
}

// net1_send_quit 0x40fce6 (type 0x2e, 0x14 bytes): net1_quit_sent -> EAX entry. = 1; for i < 10:
// you_get_control(i, &type, 0); word i = (type == 4) ? 0 : 1; drop 0x2e; send; net1_service (EAX its). Runs in ANY
// mode (mode 0: the you_get_control calls and the service only).
uint32_t send_quit_(uint32_t eax, uint32_t ecx) {
    if (net1_quit_sent != 0) return eax;
    net1_quit_sent = 1;
    int16_t p[10];
    int32_t type = 0;   // [ebp-4]: you_get_control writes it for every i in 0..9
    for (int32_t i = 0; i < 10; i++) {
        watcall(game::you_get_control_addr, (uint32_t)i, u(&type), 0, ecx);
        p[i] = (type == 4) ? 0 : 1;
    }
    drop_(NET_MSG_QUIT, u(&type), 0, ecx);
    const uint32_t r = send_(NET_MSG_QUIT, p, NET_LEN_QUIT, ecx);
    return watcall(game::net1_service_addr, r, 0, 0, ecx);
}

// net1_send_match_state 0x40fb44 (type 0x25): host -> drop 0x25, send {st}. Else net1_send_quit() (EAX = st in).
uint32_t send_match_state_(uint32_t st, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (world_net_mode != 2) return watcall(game::net1_send_quit_addr, st, edx, ebx, ecx);
    uint32_t v = st;
    drop_(NET_MSG_MATCH_STATE, edx, ebx, ecx);
    return send_(NET_MSG_MATCH_STATE, &v, 2, ecx);
}

// net1_send_game_settings 0x40fe88 (type 0x31, 0x10 bytes; host only, else EAX entry): the low words of the 8
// options; drop 0x31; send.
uint32_t send_game_settings_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (world_net_mode != 2) return eax;
    const int16_t p[8] = {(int16_t)you_opt_win_by_kills, (int16_t)flow_opt_stomped_detonate,
                          (int16_t)bomb_opt_conveyor_speed, (int16_t)you_opt_team_play,
                          (int16_t)flow_opt_enclosement_depth, (int16_t)world_opt_playtime,
                          (int16_t)bomb_opt_diseases_destroyable, (int16_t)you_opt_lost_net_revert_ai};
    drop_(NET_MSG_OPTIONS, edx, ebx, ecx);
    return send_(NET_MSG_OPTIONS, p, NET_LEN_OPTIONS, ecx);
}

// net1_send_player_powers 0x410021 (type 0x33, 0x12 bytes): word i, memcpy 15 bytes of the caller's powers; payload
// byte 0x11 is UNDEFINED.
uint32_t send_player_powers_(uint32_t i, uint32_t powers, uint32_t ecx) {
    powers_frame f;   // deliberately not initialised
    f.a_i = (int32_t)i;
    f.a_p = powers;
    f.i = (int16_t)i;
    watcall(game::memcpy_addr, u(f.powers), powers, 15, ecx);
    return send_(NET_MSG_PLAYER_POWERS, &f, NET_LEN_PLAYER_POWERS, ecx);
}

// net1_send_player_disease 0x410065 (type 0x34, 0x16 bytes): words i, ms, len, memcpy 14 bytes of the caller's
// table; payload bytes 0x14, 0x15 are UNDEFINED.
uint32_t send_player_disease_(uint32_t i, uint32_t ms, uint32_t len, uint32_t table) {
    disease_frame f;  // deliberately not initialised
    f.a_i = (int32_t)i;
    f.a_ms = (int32_t)ms;
    f.a_len = (int32_t)len;
    f.a_p = table;
    f.i = (int16_t)i;
    f.ms = (int16_t)ms;
    f.len = (int16_t)len;
    watcall(game::memcpy_addr, u(f.d), table, 14, table);
    return send_(NET_MSG_PLAYER_DISEASE, &f, NET_LEN_PLAYER_DISEASE, table);
}

// net1_send_start_locations 0x4100b9 (type 0x35, 0x28 bytes; host only, else EAX entry): 10 x (low words of
// you_start_x[i], you_start_y[i]); drop 0x35; send.
uint32_t send_start_locations_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (world_net_mode != 2) return eax;
    int16_t p[20];
    for (int32_t i = 0; i < 10; i++) {
        p[2 * i] = (int16_t)you_start_x[i];
        p[2 * i + 1] = (int16_t)you_start_y[i];
    }
    drop_(NET_MSG_START_LOCATIONS, edx, ebx, ecx);
    return send_(NET_MSG_START_LOCATIONS, p, NET_LEN_START_LOCATIONS, ecx);
}

// net1_send_level 0x4101b5 (type 0x38): v = entry EAX's high half | world_current_field's low word (mov ax, [..]);
// drop 0x38; send.
uint32_t send_level_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    const uint32_t v = (eax & 0xffff0000u) | (uint16_t)world_current_field;
    return send_word_drop_(NET_MSG_FIELD, v, edx, ebx, ecx);
}

// net1_send_values 0x41022d (type 0x3b): drop 0x3b; send the caller's buffer (scheme_net_sync: 0x13e bytes).
uint32_t send_values_(uint32_t buf, uint32_t len, uint32_t ebx, uint32_t ecx) {
    drop_(NET_MSG_VALUES, len, ebx, ecx);
    return send_(NET_MSG_VALUES, (const void*)buf, len, ecx);
}

}  // namespace

// ---- adapters ----
#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
#define HANDLER(f) ADAPTER(f) { f##_(a.eax, a.edx, a.ebx, a.ecx); return 0; }
ADAPTER(on_game_advert) { on_game_advert_(a.eax, a.ecx); return 0; }
HANDLER(on_host_gone)
HANDLER(on_host_gone_msg)
ADAPTER(on_join_accepted) { on_join_accepted_(a.eax); return 0; }
HANDLER(on_join_request)
HANDLER(on_node_list)
HANDLER(on_client_leave)
HANDLER(player_intype)
HANDLER(on_player_team)
HANDLER(on_menu_key)
HANDLER(on_client_notice)
HANDLER(on_player_state)
HANDLER(on_cell_raw)
HANDLER(on_map_row_request)
HANDLER(on_bomb_create)
HANDLER(on_bomb_update)
HANDLER(on_client_ready)
HANDLER(on_powerup_set)
HANDLER(on_powerup_row_request)
HANDLER(on_extra)
HANDLER(on_extra_block)
HANDLER(on_extra_request)
HANDLER(on_extra_end)
HANDLER(on_bomb_position)
HANDLER(on_player_setup)
ADAPTER(on_host_alive) { on_host_alive_(a.eax); return 0; }
ADAPTER(on_lobby_level) { on_set_global_(a.eax, a.edx, a.ebx, a.ecx, 0x460038); return 0; }   // net1_scheme_choice
ADAPTER(on_lobby_wins) { on_set_global_(a.eax, a.edx, a.ebx, a.ecx, 0x460044); return 0; }    // net1_win_count
ADAPTER(on_game_state) { on_set_global_(a.eax, a.edx, a.ebx, a.ecx, 0x464a68); return 0; }    // flow_game_state
ADAPTER(on_match_decided) { on_set_global_(a.eax, a.edx, a.ebx, a.ecx, 0x464aec); return 0; } // flow_round_aborted
HANDLER(on_map_row)
HANDLER(on_powerup_row)
HANDLER(on_ack)
HANDLER(on_set_clock)
HANDLER(on_node_quit)
HANDLER(on_powerup_destroy)
HANDLER(on_set_cell)
HANDLER(on_options)
HANDLER(on_player_score)
HANDLER(on_player_powers)
HANDLER(on_player_disease)
HANDLER(on_start_positions)
HANDLER(on_bomb_punch)
HANDLER(on_bomb_kick)
HANDLER(on_field)
HANDLER(on_kface_player)
HANDLER(on_values)
HANDLER(on_bomb_remove)

ADAPTER(send_game_advert) { return send_game_advert_(a.ebx, a.ecx); }
ADAPTER(send_game_closed) { return send_empty_(NET_MSG_GAME_CLOSED, a.ecx); }
ADAPTER(send_game_closed2) { return send_empty_(NET_MSG_GAME_CLOSED2, a.ecx); }
ADAPTER(send_join_request) { return send_join_request_((int32_t)a.eax, a.ebx, a.ecx); }
ADAPTER(send_join_accept) { return send_join_accept_((int32_t)a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_node_list) { return send_node_list_(a.eax, a.ecx); }
ADAPTER(send_leave) { return send_leave_(a.ecx); }
ADAPTER(send_player_intype) { return send_player_intype_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_player_team) { return send_player_team_(a.eax, a.edx, a.ecx); }
ADAPTER(send_start_to_clients) { return send_start_to_clients_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_player_state) {
    return send_player_state_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx, (int32_t)a.stack[0],
                              (int32_t)a.stack[1]);
}
ADAPTER(send_key) { return send_word_(NET_MSG_KEY, a.eax, a.ecx); }
ADAPTER(send_bomb_drop) { return send_bomb_drop_(a); }
ADAPTER(send_bomb_update) { return send_bomb_update_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_map_column) { return send_map_column_((int32_t)a.eax, a.ecx); }
ADAPTER(send_map_cell) { return send_triple_(NET_MSG_MAP_CELL, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_map_request) { return send_pair_(NET_MSG_MAP_ROW_REQUEST, a.eax, a.edx, a.ecx); }
ADAPTER(send_power_column) { return send_power_column_((int32_t)a.eax, a.ecx); }
ADAPTER(send_power_place) { return send_quad_(NET_MSG_POWER_PLACE, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_power_request) { return send_pair_(NET_MSG_POWER_ROW_REQUEST, a.eax, a.edx, a.ecx); }
ADAPTER(send_extra) { return send_extra_(a); }
ADAPTER(send_extras_block) { return send_extras_block_(a.eax, a.ecx); }
ADAPTER(send_extras_request) { return send_word_(NET_MSG_EXTRAS_REQUEST, a.eax, a.ecx); }
ADAPTER(send_extras_count) { return send_word_(NET_MSG_EXTRAS_COUNT, a.eax, a.ecx); }
ADAPTER(send_ready) { drop_(NET_MSG_READY, a.edx, a.ebx, a.ecx); return send_empty_(NET_MSG_READY, a.ecx); }
ADAPTER(send_bomb_move) { return send_quad_(NET_MSG_BOMB_MOVE, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_player_killed) { return send_triple_(NET_MSG_PLAYER_KILLED, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_go) { return send_empty_(NET_MSG_GO, a.ecx); }
ADAPTER(send_match_state) { return send_match_state_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_round_abort) { return send_word_(NET_MSG_ROUND_ABORT, a.eax, a.ecx); }
ADAPTER(send_ack) { return send_pair_(NET_MSG_ACK, a.eax, a.edx, a.ecx); }
ADAPTER(send_clock) {
    if (world_net_mode != 2) return a.eax;
    return send_word_drop_(NET_MSG_CLOCK, a.eax, a.edx, a.ebx, a.ecx);
}
ADAPTER(send_quit) { return send_quit_(a.eax, a.ecx); }
ADAPTER(send_power_remove) { return send_pair_(NET_MSG_POWER_REMOVE, a.eax, a.edx, a.ecx); }
ADAPTER(send_bomb_release) { return send_word_(NET_MSG_BOMB_RELEASE, a.eax, a.ecx); }
ADAPTER(send_map_set) {
    if (world_net_mode != 2) return a.eax;
    return send_triple_(NET_MSG_MAP_SET, a.eax, a.edx, a.ebx, a.ecx);
}
ADAPTER(send_game_settings) { return send_game_settings_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_player_score) { return send_triple_(NET_MSG_PLAYER_SCORE, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_player_powers) { return send_player_powers_(a.eax, a.edx, a.ecx); }
ADAPTER(send_player_disease) { return send_player_disease_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_start_locations) { return send_start_locations_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_bomb_kick) { return send_pair_(NET_MSG_BOMB_PUNCH, a.eax, a.edx, a.ecx); }
ADAPTER(send_bomb_push) { return send_pair_(NET_MSG_BOMB_KICK, a.eax, a.edx, a.ecx); }
ADAPTER(send_level) { return send_level_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_selected_player) { return send_word_drop_(NET_MSG_SELECTED_PLAYER, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(send_values) { return send_values_(a.eax, a.edx, a.ebx, a.ecx); }

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// handlers (PORT_VOID: net1_receive ignores the result)
PORT_FN(net1_on_game_advert, on_game_advert_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_host_gone, on_host_gone_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_host_gone_msg, on_host_gone_msg_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_join_accepted, on_join_accepted_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_join_request, on_join_request_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_node_list, on_node_list_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_client_leave, on_client_leave_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_player_intype, player_intype_in, 0, 0, PORT_VOID | PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_player_team, on_player_team_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_menu_key, on_menu_key_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_client_notice, on_client_notice_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_player_state, on_player_state_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_cell_raw, on_cell_raw_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_map_row_request, on_map_row_request_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_bomb_create, on_bomb_create_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_bomb_update, on_bomb_update_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_client_ready, on_client_ready_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_powerup_set, on_powerup_set_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_powerup_row_request, on_powerup_row_request_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_extra, on_extra_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_extra_block, on_extra_block_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_extra_request, on_extra_request_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_extra_end, on_extra_end_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_bomb_position, on_bomb_position_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_player_setup, on_player_setup_in, 0, fp_heap, PORT_VOID | PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_host_alive, on_host_alive_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_lobby_level, on_lobby_level_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_lobby_wins, on_lobby_wins_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_game_state, on_game_state_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_match_decided, on_match_decided_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_map_row, on_map_row_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_powerup_row, on_powerup_row_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_ack, on_ack_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_set_clock, on_set_clock_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_node_quit, on_node_quit_in, 0, fp_heap, PORT_VOID | PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_powerup_destroy, on_powerup_destroy_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_set_cell, on_set_cell_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_options, on_options_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_player_score, on_player_score_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_player_powers, on_player_powers_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_player_disease, on_player_disease_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_start_positions, on_start_positions_in, 0, 0, PORT_VOID | PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_bomb_punch, on_bomb_punch_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_bomb_kick, on_bomb_kick_in, 0, fp_heap, PORT_VOID | PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_field, on_field_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_kface_player, on_kface_player_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_values, on_values_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_on_bomb_remove, on_bomb_remove_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)

// builders (net1_send may mem_malloc a resend copy; drop_resends may free: heap)
PORT_FN(net1_send_game_advert, send_game_advert_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_game_closed, send_game_closed_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_game_closed2, send_game_closed2_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_join_request, send_join_request_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_join_accept, send_join_accept_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_node_list, send_node_list_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_leave, send_leave_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_player_intype, send_player_intype_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(net1_send_player_team, send_player_team_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(net1_send_start_to_clients, send_start_to_clients_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_player_state, send_player_state_in, 8, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(net1_send_key, send_key_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_bomb_drop, send_bomb_drop_in, 0x14, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(net1_send_bomb_update, send_bomb_update_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(net1_send_map_column, send_map_column_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_map_cell, send_map_cell_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(net1_send_map_request, send_map_request_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(net1_send_power_column, send_power_column_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_power_place, send_power_place_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(net1_send_power_request, send_power_request_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(net1_send_extra, send_extra_in, 0x10, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(net1_send_extras_block, send_extras_block_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_extras_request, send_extras_request_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_extras_count, send_extras_count_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_ready, send_ready_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_bomb_move, send_bomb_move_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(net1_send_player_killed, send_player_killed_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(net1_send_go, send_go_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_match_state, send_match_state_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_round_abort, send_round_abort_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_ack, send_ack_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(net1_send_clock, send_clock_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_quit, send_quit_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_power_remove, send_power_remove_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(net1_send_bomb_release, send_bomb_release_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_map_set, send_map_set_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(net1_send_game_settings, send_game_settings_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_player_score, send_player_score_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(net1_send_player_powers, send_player_powers_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(net1_send_player_disease, send_player_disease_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(net1_send_start_locations, send_start_locations_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_bomb_kick, send_bomb_kick_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(net1_send_bomb_push, send_bomb_push_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(net1_send_level, send_level_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_selected_player, send_selected_player_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(net1_send_values, send_values_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
