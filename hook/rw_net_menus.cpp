// bmport -- rewrites of the network screens and sync helpers (stage 2.7d, see net_lib.h): the host and client
// lobbies (menu_net_server / menu_net_client), the modem and protocol option screens, the scheme value sync at the
// start of every net match, the extras block a host sends on request and its client-side end marker, the start delay
// and the player-setup resend flag.
//
// Every call to another game function goes through its original address (menu_get_key is hooked in input.cpp:
// called through game::menu_get_key_addr like the rest). The modal screens keep their stack frames as the original
// laid them out (the *Frame structs) wherever a sprintf / strcpy of message or user text can run past a buffer into
// the locals above it. EAX at each return is what the original leaves there.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "net_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
inline int32_t add_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }

// string literals / data
const uint32_t k_pct_u = 0x458b06;       // "%u" (options_modem_setup)
const uint32_t k_scheme_c = 0x458130;    // "scheme.c" (scheme_net_sync's mem_* file)
const uint32_t k_baud_list = 0x405dcf;   // 5 pointers "9600" .. "115200" (data in the code section)

uint32_t vget(uint32_t n) { return watcall(game::value_get_addr, n); }
uint32_t msg(uint32_t n) { return watcall(game::misc_get_message_addr, n); }
uint32_t sprintf2(uint32_t dst, uint32_t fmt) {
    const uint32_t args[2] = {dst, fmt};
    return cdecl_call(game::sprintf_addr, 2, args);
}
uint32_t sprintf3(uint32_t dst, uint32_t fmt, uint32_t a) {
    const uint32_t args[3] = {dst, fmt, a};
    return cdecl_call(game::sprintf_addr, 3, args);
}
uint32_t sprintf4(uint32_t dst, uint32_t fmt, uint32_t a, uint32_t b) {
    const uint32_t args[4] = {dst, fmt, a, b};
    return cdecl_call(game::sprintf_addr, 4, args);
}
uint32_t sprintf5(uint32_t dst, uint32_t fmt, uint32_t a, uint32_t b, uint32_t c) {
    const uint32_t args[5] = {dst, fmt, a, b, c};
    return cdecl_call(game::sprintf_addr, 5, args);
}
uint32_t strcpy_(uint32_t dst, uint32_t src) { return watcall(game::strcpy_addr, dst, src); }
uint32_t atoi_(uint32_t s) { return watcall(game::atoi_addr, s); }
uint32_t net_mode() { return watcall(game::net1_get_mode_addr); }
uint32_t net_service() { return watcall(game::net1_service_addr); }
uint32_t get_time() { return watcall(game::gnw_get_time_addr); }
uint32_t get_key() { return watcall(game::menu_get_key_addr); }
uint32_t tunes_play_(uint32_t n) { return watcall(game::tunes_play_addr, n); }
uint32_t mouse_show() { return watcall(game::gnw_mouse_show_addr); }
uint32_t mouse_hide() { return watcall(game::gnw_mouse_hide_addr); }
uint32_t misc_delay_(uint32_t ms) { return watcall(game::misc_delay_addr, ms); }
uint32_t col_white() { return flow_col_white; }
uint32_t col_black() { return flow_col_black; }
uint32_t col_red() { return flow_col_red; }
uint32_t col_7fea() { return flow_col_7fea; }
uint32_t col_2bff() { return G(uint8_t, 0x497f8f); }   // rgb555_to_index[0x2bff]: the lobby titles
// graf_print(win, str, max_w, x; y, colour, outline)
uint32_t print_(uint32_t win, uint32_t s, uint32_t w, uint32_t x, uint32_t y, uint32_t col, uint32_t outline) {
    const uint32_t args[3] = {y, col, outline};
    return watcall_stack(game::graf_print_addr, 3, args, win, s, w, x);
}
// misc_message_box(msg l1, msg l2, red, 0x7fea): line 2's message is fetched first
uint32_t box_(uint32_t l1, uint32_t l2) {
    const uint32_t m2 = msg(l2);
    const uint32_t m1 = msg(l1);
    return watcall(game::misc_message_box_addr, m1, m2, col_red(), col_7fea());
}
// gnw_win_get_str(buf, max, title, 0x19; 0xb4)
int32_t get_str_(uint32_t buf, uint32_t max, uint32_t title_msg) {
    const uint32_t t = msg(title_msg);
    const uint32_t args[1] = {0xb4};
    return (int32_t)watcall_stack(game::gnw_win_get_str_addr, 1, args, buf, max, t, 0x19);
}

// ---- menu_net_server 0x42b0ce --------------------------------------------------------------------------------
// THE HOST LOBBY (modal). net1_connect(2); then: name + the 4 client slots, an advert every 1000 ms (SIGNED test),
// the start delay restarting whenever the SUM of the client node ids changes; Enter / Space after
// misc_net_start_delay() s (UNSIGNED) with >= 1 client -> 5 node lists, the settings, arena_play (one match). ESC
// leaves without a match. Both end with game closed, settings / controls restored, disconnect, valuelst.
struct ServerFrame {
    char line[0x64];         // -0xf4 a client slot line
    uint32_t name;           // -0x90 net1_get_client_name(i)
    char text[0x64];         // -0x8c the title line (runs into i, key, ... when long)
    int32_t i;               // -0x28
    int32_t key;             // -0x24
    int32_t done;            // -0x20
    uint32_t now;            // -0x1c the advert test's time
    uint32_t t_advert;       // -0x18
    int32_t node;            // -0x14
    uint32_t t0;             // -0x10 start delay base
    uint32_t now2;           // -0xc  the Enter test's time
    int32_t sum;             // -8
    int32_t last_sum;        // -4
};
static_assert(sizeof(ServerFrame) == 0xf4, "server frame");

uint32_t menu_net_server_() {
    ServerFrame f;
    {
        const uint32_t r = watcall(game::net1_connect_addr, 2);
        if (r != 0) return r;
    }
    watcall(game::misc_load_valuelst_addr);
    flow_match_bailed_shown = 0;
    watcall(game::menu_request_player_resend_addr);
    watcall(game::players_save_controls_addr);
    watcall(game::game_settings_save_addr);
    bomb_opt_diseases_destroyable = 1;
    watcall(game::tunes_play_music_addr, NET_MUSIC_LOBBY);
    watcall(game::misc_load_glue_background_addr);
    f.t_advert = get_time();
    flow_goldman_winner = -1;
    watcall(game::net1_clear_clients_addr);
    f.done = 0;
    f.t0 = get_time();
    f.sum = 0;
    f.last_sum = 0;
    do {
        watcall(game::graf_restore_background_addr);
        net_service();
        net_service();
        watcall(game::net1_draw_status_addr);
        f.now = get_time();
        if (!(add_((int32_t)f.t_advert, 1000) > (int32_t)f.now)) {   // SIGNED
            f.t_advert = f.now;
            watcall(game::net1_send_game_advert_addr);
            net_service();
        }
        {
            const uint32_t name = watcall(game::net1_get_player_name_addr);
            sprintf3(u(f.text), msg(NET_MSG_TXT_SV_TITLE), name);
        }
        {
            const uint32_t y = vget(NET_VAL_SV_TITLE_Y);
            const uint32_t x = vget(NET_VAL_SV_TITLE_X);
            const uint32_t w = vget(NET_VAL_SV_TITLE_W);
            print_((uint32_t)flow_main_window, u(f.text), w, x, y, col_2bff(), col_black());
        }
        {
            const uint32_t y = vget(NET_VAL_SV_HEAD_Y);
            const uint32_t x = vget(NET_VAL_SV_HEAD_X);
            const uint32_t w = vget(NET_VAL_SV_HEAD_W);
            const uint32_t m = msg(NET_MSG_TXT_SV_HEAD);
            print_((uint32_t)flow_main_window, m, w, x, y, col_white(), col_black());
        }
        f.sum = 0;
        for (f.i = 0; f.i < 4; f.i++) {
            f.node = (int32_t)watcall(game::net1_get_client_node_addr, (uint32_t)f.i);
            if (f.node != 0) {
                f.name = watcall(game::net1_get_client_name_addr, (uint32_t)f.i);
                const uint32_t node = (uint32_t)f.node;
                const uint32_t name = f.name;
                sprintf4(u(f.line), msg(NET_MSG_TXT_CLIENT_LINE), name, node);
                f.sum = add_(f.sum, f.node);
            } else {
                sprintf2(u(f.line), msg(NET_MSG_TXT_CLIENT_NONE));
            }
            const int32_t dy = mul_(f.i, (int32_t)vget(NET_VAL_SV_LIST_DY));
            const uint32_t y = (uint32_t)add_((int32_t)vget(NET_VAL_SV_LIST_Y), dy);
            const uint32_t x = vget(NET_VAL_SV_LIST_X);
            const uint32_t w = vget(NET_VAL_SV_LIST_W);
            print_((uint32_t)flow_main_window, u(f.line), w, x, y, col_white(), col_black());
        }
        if (f.sum != f.last_sum) {
            f.t0 = get_time();
            f.last_sum = f.sum;
        }
        watcall(game::graf_present_addr);
        f.key = (int32_t)get_key();
        if (f.key != -1 && f.key != -2) tunes_play_(FLOW_SND_CLICK);
        const uint32_t k = (uint32_t)f.key;   // UNSIGNED chain
        bool start = false;
        if (k < 0x1b) {
            if (k == 0x0d) start = true;
        } else if (k == 0x1b) {
            f.done = 1;
            goto leave;                        // no match
        } else if (k == 0x20) {
            start = true;
        }
        if (start) {
            f.now2 = get_time();
            if (f.now2 < f.t0) f.t0 = f.now2;
            const uint32_t d = watcall(game::misc_net_start_delay_addr);
            if (d * 1000u + f.t0 >= f.now2) {
                // still inside the start delay: nothing
            } else if (watcall(game::net1_count_clients_addr) == 0) {
                box_(NET_MSG_TXT_BOX_TITLE, NET_MSG_TXT_NO_CLIENTS);
                f.t0 = get_time();
            } else {
                flow_stats_session[9]++;
                tunes_play_(FLOW_SND_ADVANCE);
                for (f.i = 0; f.i < 5; f.i++) {
                    watcall(game::net1_send_node_list_addr);
                    net_service();
                    misc_delay_(100);
                }
                watcall(game::net1_send_game_settings_addr);
                net_service();
                f.done = 1;
            }
        }
    } while (f.done == 0);
    watcall(game::arena_play_addr);
leave:
    watcall(game::net1_send_game_closed_addr);
    net_service();
    watcall(game::game_settings_restore_addr);
    watcall(game::players_restore_controls_addr);
    watcall(game::net1_disconnect_addr);
    return watcall(game::misc_load_valuelst_addr);
}

// ---- menu_net_client 0x42b47d --------------------------------------------------------------------------------
// THE CLIENT LOBBY (modal). net1_connect(1); lobby music ONCE; OUTER: games list cleared, sel 0. LOOP: the 10 games
// from adverts with a cursor (Up / Down wrap); Enter / Space: empty slot -> box; 4+ players -> box; else join
// requests every ~1000 ms until accepted or 3000 ms (UNSIGNED) -> none: box, OUTER. WAIT: spinner until our node
// list arrives (joined) -> arena_play (one match) -> leave; the game vanishing -> box, OUTER; ESC leaves.
struct ClientFrame {
    char wait[0x64];         // -0x14c the spinner line
    uint32_t t0;             // -0xe8 join window start
    uint32_t now;            // -0xe4
    char line[0x64];         // -0xe0 a game line (an unterminated heap name can run long)
    uint32_t name;           // -0x7c net1_get_game_name(i)
    char text[0x64];         // -0x78 the title line
    int32_t i;               // -0x14
    int32_t key;             // -0x10
    int32_t done;            // -0xc
    int32_t sel;             // -8
    int32_t node;            // -4
};
static_assert(sizeof(ClientFrame) == 0x14c, "client frame");

uint32_t menu_net_client_() {
    ClientFrame f;
    {
        const uint32_t r = watcall(game::net1_connect_addr, 1);
        if (r != 0) return r;
    }
    watcall(game::misc_load_valuelst_addr);
    flow_match_bailed_shown = 0;
    watcall(game::menu_request_player_resend_addr);
    watcall(game::players_save_controls_addr);
    watcall(game::game_settings_save_addr);
    watcall(game::tunes_play_music_addr, NET_MUSIC_LOBBY);
outer:
    flow_goldman_winner = -1;
    watcall(game::misc_load_glue_background_addr);
    watcall(game::net1_clear_game_list_addr);
    f.sel = 0;
    f.done = 0;
    do {
        watcall(game::graf_restore_background_addr);
        net_service();
        watcall(game::net1_draw_status_addr);
        {
            const uint32_t name = watcall(game::net1_get_player_name_addr);
            sprintf3(u(f.text), msg(NET_MSG_TXT_CL_TITLE), name);
        }
        {
            const uint32_t y = vget(NET_VAL_CL_TITLE_Y);
            const uint32_t x = vget(NET_VAL_CL_TITLE_X);
            const uint32_t w = vget(NET_VAL_CL_TITLE_W);
            print_((uint32_t)flow_main_window, u(f.text), w, x, y, col_2bff(), col_black());
        }
        {
            const uint32_t y = vget(NET_VAL_CL_HEAD_Y);
            const uint32_t x = vget(NET_VAL_CL_HEAD_X);
            const uint32_t w = vget(NET_VAL_CL_HEAD_W);
            const uint32_t m = msg(NET_MSG_TXT_CL_HEAD);
            print_((uint32_t)flow_main_window, m, w, x, y, col_white(), col_black());
        }
        for (f.i = 0; f.i < 10; f.i++) {
            f.node = (int32_t)watcall(game::net1_get_game_node_addr, (uint32_t)f.i);
            if (f.node != 0) {
                f.name = watcall(game::net1_get_game_name_addr, (uint32_t)f.i);
                const uint32_t node = (uint32_t)f.node;
                const uint32_t players = watcall(game::net1_get_game_players_addr, (uint32_t)f.i);
                const uint32_t name = f.name;
                sprintf5(u(f.line), msg(NET_MSG_TXT_GAME_LINE), name, players, node);
            } else {
                sprintf2(u(f.line), msg(NET_MSG_TXT_GAME_NONE));
            }
            const int32_t dy = mul_(f.i, (int32_t)vget(NET_VAL_CL_LIST_DY));
            const uint32_t y = (uint32_t)add_((int32_t)vget(NET_VAL_CL_LIST_Y), dy);
            const uint32_t x = vget(NET_VAL_CL_LIST_X);
            const uint32_t w = vget(NET_VAL_CL_LIST_W);
            print_((uint32_t)flow_main_window, u(f.line), w, x, y, col_white(), col_black());
        }
        {
            const int32_t dy = mul_(f.sel, (int32_t)vget(NET_VAL_CL_LIST_DY));
            const int32_t y = add_(dy, add_((int32_t)vget(NET_VAL_CL_LIST_Y), 0x10));
            const int32_t x = add_((int32_t)vget(NET_VAL_CL_LIST_X), -0x14);
            watcall(game::misc_draw_cursor_addr, (uint32_t)x, (uint32_t)y);
        }
        watcall(game::graf_present_addr);
        f.key = (int32_t)get_key();
        if (f.key != -1 && f.key != -2) tunes_play_(FLOW_SND_CLICK);
        const uint32_t k = (uint32_t)f.key;   // UNSIGNED chain
        bool join = false;
        if (k < 0x20) {
            if (k < 0x0d) {
            } else if (k == 0x0d) {
                join = true;
            } else if (k == 0x1b) {
                f.done = 1;
                goto leave;
            }
        } else if (k == 0x20) {
            join = true;
        } else if (k < 0x148) {
        } else if (k == 0x148) {
            f.sel--;
            if (f.sel < 0) f.sel = 9;
        } else if (k == 0x150) {
            f.sel++;
            if (f.sel >= 10) f.sel = 0;
        }
        if (join) {
            tunes_play_(FLOW_SND_ADVANCE);
            f.node = (int32_t)watcall(game::net1_get_game_node_addr, (uint32_t)f.sel);
            if (f.node == 0) {
                mouse_show();
                box_(NET_MSG_TXT_BOX_TITLE, NET_MSG_TXT_NO_GAME);
                mouse_hide();
            } else if ((int32_t)watcall(game::net1_get_game_players_addr, (uint32_t)f.sel) >= 4) {
                box_(NET_MSG_TXT_PROBLEM, NET_MSG_TXT_GAME_FULL);   // (no mouse calls)
            } else {
                watcall(game::graf_restore_background_addr);
                watcall(game::graf_present_addr);
                watcall(game::net1_set_host_node_addr, 0);
                f.t0 = get_time();
                for (;;) {
                    watcall(game::net1_send_join_request_addr, (uint32_t)f.sel);
                    net_service();
                    misc_delay_(NET_JOIN_RETRY_DELAY);
                    f.now = get_time();
                    if (watcall(game::net1_get_host_node_addr) != 0) break;
                    if (!(f.t0 + NET_JOIN_WINDOW_MS > f.now)) break;   // UNSIGNED
                }
                if (watcall(game::net1_get_host_node_addr) == 0) {
                    mouse_show();
                    box_(NET_MSG_TXT_BOX_TITLE, NET_MSG_TXT_JOIN_FAILED);
                    mouse_hide();
                    goto outer;
                }
                watcall(game::net1_set_joined_addr, 0);
                f.done = 0;
                for (;;) {
                    watcall(game::graf_restore_background_addr);
                    sprintf3(u(f.wait), msg(NET_MSG_TXT_WAITING), (uint32_t)net1_spinner[net1_spinner_pos & 3]);
                    net1_spinner_pos++;
                    print_((uint32_t)flow_main_window, u(f.wait), 0x190, 0x96, 0xc8, col_white(), col_black());
                    net_service();
                    watcall(game::graf_present_addr);
                    net_service();
                    if (watcall(game::net1_get_joined_addr) != 0) f.done = 1;
                    if (watcall(game::net1_get_game_node_addr, (uint32_t)f.sel) == 0) {
                        mouse_show();
                        box_(NET_MSG_TXT_BOX_TITLE, NET_MSG_TXT_GAME_GONE);
                        mouse_hide();
                        goto outer;
                    }
                    f.key = (int32_t)get_key();      // (no click here)
                    if (f.key == 0x1b) goto leave;
                    if (f.done != 0) break;
                }
                f.done = 0;
                flow_stats_session[10]++;
                watcall(game::arena_play_addr);
                f.done = 1;
            }
        }
    } while (f.done == 0);
leave:
    watcall(game::net1_send_leave_addr);
    net_service();
    watcall(game::game_settings_restore_addr);
    watcall(game::players_restore_controls_addr);
    watcall(game::net1_disconnect_addr);
    return watcall(game::misc_load_valuelst_addr);
}

// ---- options_modem_setup 0x40798b ----------------------------------------------------------------------------
// Port, IRQ (gnw_win_get_str "%u", atoi), baud (list of 5), dial string (a dial string > 0x63 chars overruns buf
// into r). EAX = the last gnw_win_get_str's (-1) or strcpy's.
struct ModemFrame {
    uint32_t list[5];        // -0x7c the baud strings
    char buf[0x64];          // -0x68
    int32_t r;               // -4
};
static_assert(sizeof(ModemFrame) == 0x7c, "modem frame");

uint32_t options_modem_setup_() {
    ModemFrame f;
    sprintf3(u(f.buf), k_pct_u, (uint32_t)menu_opt_modemport);
    f.r = get_str_(u(f.buf), 0x14, NET_MSG_TXT_MODEM_PORT);
    if (f.r != -1) menu_opt_modemport = (int32_t)atoi_(u(f.buf));
    sprintf3(u(f.buf), k_pct_u, (uint32_t)menu_opt_modemirq);
    f.r = get_str_(u(f.buf), 0x14, NET_MSG_TXT_MODEM_IRQ);
    if (f.r != -1) menu_opt_modemirq = (int32_t)atoi_(u(f.buf));
    for (int k = 0; k < 5; k++) f.list[k] = ((const uint32_t*)k_baud_list)[k];
    {
        const uint32_t args[3] = {0x64, 0x64, col_white()};
        const uint32_t m = msg(NET_MSG_TXT_MODEM_BAUD);
        f.r = (int32_t)watcall_stack(game::misc_list_select_addr, 3, args, m, u(f.list), 5, 0);
    }
    if (f.r >= 0) menu_opt_modembaud = (int32_t)atoi_(f.list[f.r]);   // index unchecked (list has 5)
    strcpy_(u(f.buf), u(menu_opt_modemdial));
    f.r = get_str_(u(f.buf), 0x1e, NET_MSG_TXT_MODEM_DIAL);
    uint32_t eax = (uint32_t)f.r;
    if (f.r != -1) eax = strcpy_(u(menu_opt_modemdial), u(f.buf));
    return eax;
}

// ---- options_choose_protocol 0x407f4f ------------------------------------------------------------------------
// The protocol list ("ask" + 4 names) with value_get(0x456) entries (a count > 5 reads r -- the loop counter, 5 --
// as list[5]); 0 <= r <= 3 -> menu_opt_netprotocol = r. EAX = r.
struct ProtocolFrame {
    uint32_t list[5];        // -0x18
    int32_t r;               // -4 (the loop counter first)
};
static_assert(sizeof(ProtocolFrame) == 0x18, "protocol frame");

uint32_t options_choose_protocol_() {
    ProtocolFrame f;
    for (f.r = 0; f.r < 5; f.r++) f.list[f.r] = msg(NET_MSG_TXT_PROTO_NAMES + (uint32_t)f.r);
    f.list[0] = msg(NET_MSG_TXT_PROTO_ASK);
    {
        const uint32_t args[3] = {0x96, 0x96, col_white()};
        const uint32_t count = vget(NET_VAL_PROTOCOLS);
        const uint32_t m = msg(NET_MSG_TXT_PROTO_TITLE);
        f.r = (int32_t)watcall_stack(game::misc_list_select_addr, 3, args, m, u(f.list), count, 0);
    }
    if (f.r >= 0 && f.r <= 3) menu_opt_netprotocol = f.r;
    return (uint32_t)f.r;
}

// ---- scheme_net_sync 0x4046cc --------------------------------------------------------------------------------
// Client: progress box until the host's values arrive (ESC -> quit the match). Otherwise scheme_load; the host then
// sends the 79 (id, value) pairs (heap buffer, fully written) and services 5 x {service; misc_delay(100)}.
// EAX: misc_progress's (void) / net1_get_mode's / 4.
uint32_t scheme_net_sync_() {
    if (net_mode() == 1) {
        watcall(game::misc_progress_title_addr, msg(NET_MSG_TXT_SCHEME_WAIT));
        watcall(game::misc_progress_addr, 0);
        for (;;) {
            net_service();
            const int32_t key = (int32_t)get_key();
            if (key == 0x1b) {
                flow_goldman_winner = -1;
                flow_game_state = 2;
                watcall(game::net1_send_match_state_addr, (uint32_t)flow_game_state);
                net_service();
                break;
            }
            if (net1_values_received != 0) break;
        }
        const uint32_t eax = watcall(game::misc_progress_addr, 100);
        net1_values_received = 0;
        return eax;
    }
    watcall(game::scheme_load_addr, u(flow_scheme_filename));
    const uint32_t mode = net_mode();
    if (mode != 2) return mode;
    const int32_t len = NET_LEN_VALUES;
    uint8_t* buf = (uint8_t*)watcall(game::mem_malloc_addr, (uint32_t)len, k_scheme_c, 0x160);
    *(uint16_t*)buf = NET_VALUES_COUNT;
    for (uint32_t i = 0; i < NET_VALUES_COUNT; i++) {
        *(uint16_t*)(buf + i * 4 + 2) = (uint16_t)net1_values_list[i];
        const uint32_t v = vget((uint32_t)net1_values_list[i]);
        *(uint16_t*)(buf + i * 4 + 4) = (uint16_t)v;
    }
    watcall(game::net1_send_values_addr, u(buf), (uint32_t)len);
    watcall(game::mem_free_addr, u(buf), k_scheme_c, 0x16a);
    int32_t i;
    for (i = 0; i < 5; i++) {
        net_service();
        misc_delay_(100);
    }
    return (uint32_t)(i - 1);   // the loop's last `mov eax, i` (4)
}

// ---- extra_send_block 0x405bba -------------------------------------------------------------------------------
// HOST, on a client's request (type 0xd): nothing until the extras are loaded; the count (type 0x11); then start
// clamped to 90 (start outside 0..99 -> return) and 10 consecutive extras as {index, x, y, active, type, dir, link,
// warp_type} words (type 0x10, flushes). EAX: the entry start / send_extras_count's / send_extras_block's.
uint32_t extra_send_block_(int32_t start) {
    if (net_extras_loaded == 0) return (uint32_t)start;
    {
        const uint32_t r = watcall(game::net1_send_extras_count_addr, (uint32_t)net_extras_count);
        if (start < 0 || start >= 100) return r;
    }
    if (start >= NET_EXTRAS_LAST_START) start = NET_EXTRAS_LAST_START;
    uint8_t* e = (uint8_t*)world_extras + (uint32_t)mul_(start, (int32_t)sizeof(world_extra));
    uint16_t buf[0x50];   // [ebp-0xac], 0xa0 bytes, fully written
    uint16_t* p = buf;
    for (int32_t i = 0; i < NET_EXTRAS_PER_BLOCK; i++) {
        *p++ = (uint16_t)(start + i);
        *p++ = *(uint16_t*)(e + 0x1c);   // x
        *p++ = *(uint16_t*)(e + 0x20);   // y
        *p++ = *(uint16_t*)(e + 0x00);   // active
        *p++ = *(uint16_t*)(e + 0x04);   // type
        *p++ = *(uint16_t*)(e + 0x2c);   // dir
        *p++ = *(uint16_t*)(e + 0x2e);   // link
        *p++ = *(uint16_t*)(e + 0x34);   // warp_type
        e += sizeof(world_extra);
    }
    return watcall(game::net1_send_extras_block_addr, u(buf));
}

// ---- extra_net_end 0x405d7e ----------------------------------------------------------------------------------
// CLIENT: the host has n extras -> world_extras[n..99].active = 0 (n UNCHECKED: negative writes below the table).
// EAX: net mode (not a client) / n (n >= 100) / 99.
uint32_t extra_net_end_(int32_t n) {
    const uint32_t mode = net_mode();
    if (mode != 1) return mode;
    int32_t i = n;
    uint32_t eax = (uint32_t)n;
    for (; i < 100; i++) {
        *(int32_t*)((uint8_t*)world_extras + (uint32_t)mul_(i, (int32_t)sizeof(world_extra))) = 0;
        eax = (uint32_t)i;
    }
    return eax;
}

// ---- misc_net_start_delay 0x4148ac ---------------------------------------------------------------------------
// Seconds Enter is ignored on the setup screens: 1 offline, else value_get(0xd).
uint32_t misc_net_start_delay_() {
    if (net_mode() == 0) return 1;
    return vget(NET_VAL_START_DELAY);
}

// ---- menu_request_player_resend 0x411cf8 ---------------------------------------------------------------------
// menu_player_resend = 1. EAX = entry EAX.
uint32_t menu_request_player_resend_(uint32_t eax) {
    menu_player_resend = 1;
    return eax;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(net_server) { (void)a; return menu_net_server_(); }
ADAPTER(net_client) { (void)a; return menu_net_client_(); }
ADAPTER(modem_setup) { (void)a; return options_modem_setup_(); }
ADAPTER(choose_protocol) { (void)a; return options_choose_protocol_(); }
ADAPTER(net_sync) { (void)a; return scheme_net_sync_(); }
ADAPTER(send_block) { return extra_send_block_((int32_t)a.eax); }
ADAPTER(net_end) { return extra_net_end_((int32_t)a.eax); }
ADAPTER(start_delay) { (void)a; return misc_net_start_delay_(); }
ADAPTER(player_resend) { return menu_request_player_resend_(a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// The lobbies / option screens / client sync are modal with sounds -> NO_SHADOW. extra_send_block is a pure sender
// (net1_send of types 0x11 / 0x10, one flush through the driver's send -> the Winsock thunks the shadow check
// replays); extra_net_end writes the heap extras table; the start delay / resend flag are trivial.
PORT_FN(menu_net_server, net_server_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(menu_net_client, net_client_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_modem_setup, modem_setup_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(options_choose_protocol, choose_protocol_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(scheme_net_sync, net_sync_in, 0, fp_heap, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(extra_send_block, send_block_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(extra_net_end, net_end_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_net_start_delay, start_delay_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(menu_request_player_resend, player_resend_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
