// net_lib.h -- shared description of BM95's network code (stage 2.7): the net1.c game protocol (connecting, the
// message builders and sends, the handlers, the per-frame service, the reliability layer, the player state tables),
// the transport-driver layer (the driver table, the null driver, the IPX driver over Winsock) and the network screens
// and sync helpers, so every transcription of these ~190 functions uses the same names. Builds on menu_lib.h (which
// brings flow_lib.h, ai_lib.h, you_lib.h, bomb_lib.h, world_lib.h, graf_lib.h).
//   net1.c    net1_stats_tick 0x40bee7 .. net1_count_clients 0x410262 (ends 0x4102b7), net_get_player_state 0x40f3e9.
//             NOT HERE: game_settings_save 0x40ff57 / game_settings_restore 0x40ffbc sit inside the range (menu_lib.h).
//   drivers   netdrv_open 0x43b81d, netdrv_close 0x43b86d (REAL END 0x43b8bb), netdrv_error_string 0x43b905 (NO NAME in
//             game_api.h: a hidden function after netdrv_close's jump table, ends 0x43b98d), netdrv_set_print_hook
//             0x43b98d, netdrv_select 0x43b99c, netdrv_null_init 0x43b9f6, netdrv_null_unsupported 0x43ba06,
//             netdrv_null_entry_1..6 0x43ba16..0x43ba39 (ends 0x43ba40), [data 0x43ba40..0x43ba45: ff ff ff ff ff ff, the
//             IPX broadcast node], ipx_init 0x43ba46, ipx_exit 0x43baba, ipx_open 0x43bb0e, ipx_close 0x43bb4f, ipx_send
//             0x43bb83, ipx_receive 0x43bcaf, ipx_drv_slot6 0x43bd8a, ipx_get_address 0x43bdce, ipx_get_local_address
//             0x43bdde (REAL END 0x43be28), ipx_poll 0x43bfc9, ipx_last_error 0x43c07f, ipx_setsockopt 0x43c129 (ends
//             0x43c14d); netdrv_stub_zero 0x4466a0, netdrv_print_hook_set 0x4466ad, netdrv_printf 0x4466bd (ends 0x446710).
//   SPLIT BODIES (Watcom tail merging -- disrange the pieces, not the remaining.py sizes):
//     ipx_open  = 0x43bb0e..0x43bb4f (wrapper: probe, EAX = 0x6445, then FALLS INTO the socket opener at 0x43bb1d)
//                 + 0x43be28..0x43bf8c (the opener's body, jumped to from 0x43bb42 / epilogue at 0x43bf82).
//     ipx_close = 0x43bb4f..0x43bb83 (wrapper + the closer's entry 0x43bb5e) + 0x43bf8c..0x43bfc9 (its body).
//     So "ipx_get_local_address" (491 bytes in remaining.py) is really 0x43bdde..0x43be28 (74 bytes).
//   screens   menu_net_server 0x42b0ce, menu_net_client 0x42b47d (ends 0x42b9ce); options_modem_setup 0x40798b (ends
//             0x407ad9); options_choose_protocol 0x407f4f (ends 0x407fee); menu_request_player_resend 0x411cf8 (ends
//             0x411d17); misc_net_start_delay 0x4148ac (ends 0x4148e5).
//   sync      scheme_net_sync 0x4046cc (ends 0x404833); extra_send_block 0x405bba (ends 0x405ced); extra_net_end
//             0x405d7e (ends 0x405dcf; 0x405dcf.. is DATA: options_modem_setup's 5 baud-string pointers).
//   NOT HERE  the serial / modem library (comm_*, call_*, modem_*, serial_*): stays original. In-scope code reaches it
//             ONLY through the driver table rows 2 (modem) and 3 (serial) below, via the handle's function pointers.
//
// CODE STYLE: net1.c / the screens / scheme / extra are unoptimised Watcom (ebp frames, every local in memory, the
//   callee saves every register it doesn't take an argument in). int16 fields are read as `mov eax, [p - 2]; sar eax,
//   16` (= the SIGNED word at p) -- read "dword[p] >> 16" as "int16 at p + 2". The driver code (netdrv / ipx) is the
//   optimised library: each function starts `push N; call __CHK` (0x446641: Watcom stack probe, callee pops 4, keeps
//   EAX; can only die on stack overflow -- see rw_flow_arena.cpp's debug_hex_dump for how a rewrite calls it).
//
// x87: ONLY net1_shutdown -- fild [0x46001c] 0x40c624, fild [0x460018] 0x40c62a, fdivp 0x40c630, fstp dword [ebp-0x18]
//   0x40c632, fld dword [ebp-0x18] 0x40c63b, fstp qword [esp] 0x40c641 (range 0x40c624..0x40c644; the integer store of
//   0 = 0.0f at 0x40c614 feeds it). net1_shutdown goes to the NASM path WHOLE. No other f* mnemonic in any range.
// INLINE JUMP TABLES: ONE -- netdrv_error_string: `cmp eax, 0x11; ja 0x43b987` at 0x43b90f, `jmp [eax*4 + 0x43b8bd]`;
//   18 entries 0x43b8bd..0x43b904 (data; 0x43b8bb..0x43b8bc is a `mov eax, eax` filler) -> each `mov eax, string; ret`
//   (table of NETDRV_ERR_* strings below). disrange mis-decodes 0x43b8bb..0x43b904. Every other switch is a chain.
// INDIRECT CALLS
//   1. THE DRIVER HANDLE (net1_driver = netdrv_handle at 0x4600f0): netdrv_open(protocol, 0x4600f0) -> netdrv_select
//      copies row `protocol` of the driver table 0x45c3dc (4 rows x 8 pointers, index UNCHECKED) into handle+4..+0x20.
//      Calls through it (all watcall; the IPX row reads no register at init/exit/open/close/get_address):
//        0x40c9ac net1_connect  call [0x4600f4] init()        EAX = netdrv_open's (0 / 3), EDX = 0x4600f0 (netdrv_open
//                                                             leaves it), EBX / ECX leftovers (pass them through)
//        0x40caa9 net1_connect  call [0x4600fc] open()        EAX leftover (0 / the strcpy dest / gnw_debug_print's)
//        0x40cacf net1_connect  call [0x460110] get_address() (polled: != 0 = connected) EAX leftover (misc_progress's,
//                                                             then menu_get_key's)
//        0x40cb3d / 0x40cbef     call [0x460100] close()       (net1_connect failure path / net1_disconnect)
//        0x40cb43 / 0x40cbf5     call [0x4600f8] exit()        (EAX = close's)
//        0x40cd08 net1_flush    call [0x460104] send(addr, data, &len) EAX 0 (= broadcast), EDX 0x45eff4, EBX &len,
//                                                             ECX 0
//        0x40e7a9 net1_receive  call [0x460108] receive(dst, &len) EAX 0x45ed9c, EDX &len, EBX 0
//        slot6 (handle+0x1c, 0x46010c) is NEVER called.  ipx_get_local_address is called DIRECTLY (0x40cb22), not
//        through the table, and only when protocol == 1.
//      The table (0x45c3dc, NETDRV_* rows): 0 null {netdrv_null_init, netdrv_null_unsupported, _entry_1.._6};
//        1 IPX {ipx_init, ipx_exit, ipx_open, ipx_close, ipx_send, ipx_receive, ipx_drv_slot6, ipx_get_address};
//        2 modem {modem_drv_init 0x445a93, modem_drv_exit 0x445ac6, modem_drv_open 0x445afb, comm_modem_close 0x445c4d,
//          modem_drv_send 0x445cd7, modem_drv_receive 0x445db5, modem_drv_slot6 0x445f8e, UNNAMED 0x445fe1 (its
//          get_address = "connected?")}; 3 serial {serial_drv_init 0x44612c, serial_drv_exit 0x446545, serial_drv_open
//          0x446171, comm_serial_close 0x44624d, serial_drv_send 0x44628e, serial_drv_receive 0x44636c,
//          serial_drv_slot6 0x446596, serial_drv_get_address 0x44657a}. The modem / serial drivers read their settings
//        from *(netdrv_current 0x4a37cc) + 0x24 (port, irq, baud, dial string -- net1_connect stores them there).
//   2. THE MESSAGE HANDLERS: net1_receive 0x40e9d7 `call [edx + 0x45bacc]` -- net1_handlers[type] (100 dwords; data has
//      [0] = net1_recv_invalid, the rest 0; net1_init_handlers fills 49 of them, NET_MSG_* below), EAX = the record R
//      (below), EDX = type * 4, EBX = memcpy's leftover, ECX leftover. A null entry is skipped. Result ignored.
//   3. GlobalAlloc / GlobalFree: ipx_init / ipx_exit `call cs:[0x4a729c]` / `cs:[0x4a72a0]` (IAT slots, stdcall).
//   4. netdrv_printf: `call [0x45c5a4]` (the print hook; EAX = the 0x4a48fc text buffer, EDX = its length, EBX = fmt,
//      ECX 0). Only debug_hex_dump (dead) prints through it; netdrv_set_print_hook is never called -> the hook stays 0.
//   FUNCTION POINTERS HANDED OUT: net1_init registers net1_shutdown (0x40c4db) with misc_register_deinit (exit list).
//   WINSOCK: every Winsock call goes through the game's import thunks (game_api.h: socket_addr 0x457e1a, bind 0x457e14,
//     getsockname 0x457e08, setsockopt 0x457df0, ioctlsocket 0x457e02, sendto 0x457e20, recvfrom 0x457dfc, closesocket
//     0x457e0e, WSAStartup 0x457e32, WSACleanup 0x457e2c, WSAGetLastError 0x457df6, htons 0x457e26) -- ALL __stdcall
//     (callee pops; game_api.h's "setsockopt __cdecl (the caller cleans)" is WRONG). Call them as rw_io.cpp does
//     (`((F)game::sendto_addr)(...)` with an __stdcall typedef): the thunks jmp through the IAT, which net.cpp patched
//     (IPX over UDP; session record / replay inside) and osreplay.cpp wraps during shadow checks.
//
// WHAT IT IS
//  - Net mode (world_net_mode 0x460058, read through net1_get_mode): 0 local, 1 client, 2 host. net1_send / net1_receive /
//    net1_service do NOTHING in mode 0. Set only by net1_set_mode (net1_connect / net1_disconnect).
//  - Nodes: each copy picks a random non-zero int16 node id at startup (net1_my_node 0x46013e, net1_init's rand loop).
//    The host's node is the SESSION id: net1_host_node 0x4600d4 (a host sets it to its own node in net1_set_mode(2); a
//    client gets it from the join accept). Every packet carries sender node and session; a handler acts on a message only
//    when net1_is_our_session(R) (R's session == net1_host_node) unless noted.
//  - EVERYTHING IS BROADCAST: net1_flush always sends to address 0 (ipx_send: the broadcast node ff..ff, socket 0x6445).
//    Messages addressed to one node carry its node id in their data (join accept, ack, client notice).
//  - The host keeps client slots (net1_client_nodes[4] 0x45ffa4 + names); a client keeps a games list from adverts
//    (net1_game_nodes[10] 0x4600d8 + names + player counts). The reliability layer uses a separate node table
//    (net1_nodes[5] 0x460130, net1_node_count 0x46013c): the host builds it (net1_send_node_list: itself first, then its
//    clients) and sends it to the clients (type 0xe), who copy it whole.
//  - Max 5 nodes: host + 4 clients (menu_net_client refuses a game with 4 players: net1_get_game_players >= 4).
//
// THE PACKET (what net1_flush hands the driver; the IPX driver prepends its own 6 bytes, so a datagram on the wire / in
//   net.cpp's sendto is: ipx_wire_header (u32 seq = ipx_send_seq++, u16 len) + the net1 packet)
//   net1_packet_header (10 bytes, 0x45eff4): +0 u16 magic = net1_magic (0x45bac4: 0x536c, "net1_get_game_id"); +2 u16
//     total length (10 + data); +4 u16 message count; +6 u16 sender node (net1_my_node); +8 u16 session: client ->
//     (u16)net1_host_node, host -> net1_my_node (mode 0: not written -- never flushed anyway).
//   then messages, each net1_msg_header (6 bytes): +0 u16 size = 6 + payload length; +2 u16 type; +4 u16 seq (reliable
//     sequence number, 0 = unreliable), then the payload. (net1_append_message rewrites the whole packet header at every
//     append.)
//   The out buffer (net1_out_packet 0x45eff4, 0x258 bytes) is memset 0 by net1_clear_out_packet after every flush, so
//   unwritten header / seq words are 0. A message whose append would make the data length >= 0x200 flushes first
//   (net1_append_message). Flushes: net1_service (every call), net1_send_map_column / _power_column / _extras_block.
//   Receiving (net1_receive): the datagram's payload lands in net1_in_packet 0x45ed9c (0x258 bytes; ipx_receive copies
//   the IPX header's len bytes, UNCHECKED); dropped if magic != net1_magic or sender == my node (our own broadcast echo).
//
// MESSAGES -- the sender's payload: size sent, and WHICH BYTES ARE DEFINED (the rest is the sender function's
//   uninitialised stack and goes out on the wire -- see net_msg_byte_defined below). "R" = reliable (type >= 0x20).
//   type  sender (game_api name)          len   payload (int16 words unless noted)                 handler        defined
//   0x00  net1_send_game_advert           0x52  [0] client count (slots > 0), [2..] strcpy node name  on_game_advert  [0,2)+name+NUL
//   0x01  net1_send_game_closed           0     -                                                  on_host_gone    -
//   0x02  net1_send_game_closed2          0     - (net1_shutdown, at exit)                         on_host_gone_msg -
//   0x03  net1_send_join_request(sel)     0x2b  [0] game node net1_game_nodes[sel] (unchecked), [2..] name  on_join_request [0,2)+name+NUL
//   0x04  net1_send_player_state          0x0c  i, state, x, y, dir, anim (only when changed)      on_player_state all
//   0x05  net1_send_map_cell (DEAD)       6     x, y, value                                         on_cell_raw     all
//   0x06  net1_send_map_request(x, y)     4     x, y (the handler sends row y)                      on_map_row_request all
//   0x07  net1_send_power_request(x, y)   4     x, y (the handler sends row y)                      on_powerup_row_request all
//   0x08  net1_send_bomb_move             8     id, x, y, motion                                    on_bomb_position all
//   0x09  net1_send_go                    0     -                                                  on_host_alive   -
//   0x0a  net1_send_map_column(row)       2+2w  row, then map_cell(x, row) for x < map_arena_w  (MISNAMED: a ROW; heap
//                                               buffer mem_malloc((w + 1) * 2), fully written, freed; then FLUSH)  on_map_row all
//   0x0b  net1_send_power_column(row)     2+4w  row, then per x: power_at(x, row) ? (rec +0 word, +4 word) : (0, 0)
//                                               (a ROW; heap, fully written; FLUSH)                 on_powerup_row  all
//   0x0c  net1_send_ack(node, seq)        4     node, seq                                           on_ack          all
//   0x0d  net1_send_extras_request(start) 2     start                                               on_extra_request all
//   0x0e  net1_send_node_list             0x0c  [0] n = node count, [2..2+2n) nodes             on_node_list    [0, 2+2n) ONLY
//   0x0f  net1_send_extra (DEAD)          0x10  8 words                                             on_extra        all
//   0x10  net1_send_extras_block(buf)     0xa0  caller's: 10 x {index, x, y, active, type, dir, link, warp_type}
//                                               (extra_send_block fills all 0xa0; then FLUSH)       on_extra_block  all
//   0x11  net1_send_extras_count(n)       2     n (extra_send_block)                                on_extra_end    all
//   0x12  net1_send_join_accept(slot)     2     the client's node (net1_client_nodes[slot])        on_join_accepted all
//   0x20 R net1_send_key(key)             2     key (menu key replayed on the others)               on_menu_key     all
//   0x21 R net1_send_bomb_drop            0x12  col, row, type, colour, owner, range, fuse, delay, id  on_bomb_create all
//   0x22 R net1_send_bomb_update          8     id, x, y, dir  (= bomb EXPLODES)                    on_bomb_update  all
//   0x23 R net1_send_power_place          8     x, y, state, type                                   on_powerup_set  all
//   0x24 R net1_send_player_killed        6     i, death_type, killer                               on_player_setup all
//   0x25 R net1_send_match_state(st)      2     game_state (host only; a client sends QUIT instead) on_game_state   all
//   0x26 R net1_send_round_abort(v)       2     v                                                   on_match_decided all
//   0x27 R net1_send_leave                0     - (then 10 x {service; misc_delay(100)})            on_client_leave -
//   0x28 R net1_send_player_intype        6     i, type, num                                        net1_player_intype all
//   0x29 R (net1_send_start_to_clients)   2     the client's node, one message per client slot      on_client_notice all
//   0x2a R net1_send_ready                0     -                                                  on_client_ready -
//   0x2b R net1_set_scheme_choice(v)      2     v (host only)                                       on_lobby_level  all
//   0x2c R net1_set_win_count(v)          2     v (host only)                                       on_lobby_wins   all
//   0x2d R net1_send_clock(s)             2     remaining seconds (host only)                       on_set_clock    all
//   0x2e R net1_send_quit                 0x14  10 x (you control == 4 ? 0 : 1)                     on_node_quit    all
//   0x2f R net1_send_power_remove(x, y)   4     x, y                                                on_powerup_destroy all
//   0x30 R net1_send_map_set(x, y, v)     6     x, y, v (host only)                                 on_set_cell     all
//   0x31 R net1_send_game_settings        0x10  win_by_kills, stomped_detonate, conveyor_speed, team_play, enclosement
//                                               depth, playtime, diseases_destroyable, lost_net_revert_ai (host)  on_options all
//   0x32 R net1_send_player_score         6     i, points, kills                                    on_player_score all
//   0x33 R net1_send_player_powers(i, p)  0x12  [0] i, [2..0x11) memcpy 15 bytes                    on_player_powers BYTE 0x11 UNDEFINED
//   0x34 R net1_send_player_disease       0x16  i, ms, len, [6..0x14) memcpy 14 bytes               on_player_disease BYTES 0x14, 0x15 UNDEFINED
//   0x35 R net1_send_start_locations      0x28  10 x (you_start_x[i], you_start_y[i]) (host only)   on_start_positions all
//   0x36 R net1_send_bomb_kick(id, dir)   4     id, dir (sent by bomb_PUNCH)                        on_bomb_punch   all
//   0x37 R net1_send_bomb_push(id, dir)   4     id, dir (sent by bomb_KICK)                         on_bomb_kick    all
//   0x38 R net1_send_level                2     current_field (world_current_field)                 on_field        all
//   0x39 R net1_send_selected_player(i)   2     i                                                   on_kface_player all
//   0x3a R net1_send_player_team(i, t)    4     i, team                                             on_player_team  all
//   0x3b R net1_send_values(buf, 0x13e)   0x13e caller's: [0] 0x4f, then 79 x (value id, value_get(id)) (scheme_net_sync;
//                                               heap, fully written)                                on_values       all
//   0x3c R net1_send_bomb_release(id)     2     id                                                  on_bomb_remove  all
//   0x3d   (nobody)                                                                                 net1_recv_nop
//   Types 0x13..0x1f and 0x3e..0x63: no handler (skipped). Type < 0 or >= 100: skipped, no ack.
//   Messages whose sender function is guarded: mode 0 -> net1_send returns at once; net1_send_bomb_drop /
//   _bomb_update also test mode themselves; "host only" = the sender returns unless net mode 2.
//   Senders that net1_drop_resends_of_type(own type) first (only the latest copy is retransmitted): join_accept (0x12,
//   unreliable: no-op walk), ready, scheme_choice, win_count, match_state, clock, quit, game_settings, start_locations,
//   level, selected_player, values.
//
// THE RECEIVED RECORD R (net1_receive's stack [ebp-0x27c], handed to the handler in EAX; net1_recv_record):
//   +0 u16 magic (packet +0), +2 u16 SENDER node (packet +6), +4 u16 SESSION (packet +8), +6 u16 msg size + 6 (!),
//   +8 u16 NEVER WRITTEN (uninitialised stack; no handler reads it), +0xa u16 type, +0xc payload (memcpy of size - 6
//   bytes). The same buffer serves every message of every call: bytes past this message's payload are whatever earlier
//   messages (or other stack use) left -- a handler that reads more than was sent (short / malformed message) reads
//   those. R+0xc+... sizes are never checked.
//
// RELIABILITY (types >= 0x20, only while net1_node_count > 1)
//  - net1_send: ++menu_net_sent (0x46495c); seq = net1_next_seq() (net1_seq 0x46013a: 1..2000, wraps 2000 -> 1; one
//    counter for everything); rec = net1_alloc_resend() (first free of 500 records 0x1c in the heap table net1_resends);
//    rec->copy = mem_malloc(len + 12) holding {0 x6, len, seq, type, payload}; rec->size = len + 12; rec->acked[5] = 0;
//    acks = tries = 0; sent = gnw_get_time(). All 500 busy -> the message goes out with seq 0 (unreliable).
//  - The receiver (net1_receive): finds the sender's slot in net1_nodes (int16 compare); NOT FOUND -> the message is
//    DROPPED (not delivered, NOT acked). Found: duplicate check against that slot's last 500 seqs (net1_dup_tables, heap,
//    5 x 0x3ec: {int32 next; int16 seq[500]}); new -> remembered (ring). Then net1_send_ack(sender, seq) EVEN FOR A
//    DUPLICATE (type 0xc, unreliable), and a duplicate is not delivered.
//  - net1_on_ack: for me (payload node == my node) -> the FIRST resend record whose seq matches: sender's slot s,
//    acked[s] == 0 -> acked[s] = 1, ++acks; acks >= node_count - 1 -> freed. (Only the first matching record is
//    looked at.)
//  - net1_service: every live record with value_get(0x44c + protocol) + sent < now (UNSIGNED; ms; gnw_get_time) is
//    resent: ++menu_net_resends (0x464950), ++tries, sent = now, stats; net1_resending = 1, net1_resend_seq = seq;
//    net1_send(type, copy + 0xc, len) (appends with the OLD seq, no new record); flags cleared; gnw_debug_print(
//    "RETRANSMITTED A %u TYPE (crit was %d)!\n", type, seq); ++flow_stats_session[16]; tries >= 25 -> gnw_debug_print(
//    "BLOWING IT AWAY!\n"), freed (given up). Resent bytes = the stored copy = the original's bytes (incl. undefined).
//  - net1_remove_node(node) (on_node_quit): counts as an ack from that slot for every record (may free), then clears the
//    slot and --node_count. net1_on_client_leave does NOT remove the node (its records retry 25 times).
//  - No keepalive / timeout anywhere: a host that vanishes without sending type 1 / 2 is never noticed by its clients.
//
// CONNECTION FLOW
//  HOST  menu_main sel 1 -> menu_net_server: net1_connect(2) (protocol, driver open) -> load valuelst, settings saved,
//    diseases_destroyable = 1, music 0x410, clients cleared. LOOP: service x2; status line; every 1000 ms (SIGNED compare)
//    net1_send_game_advert + service; draw name + the 4 client slots (a slot fills when a client's join request
//    arrives: net1_on_join_request -> slot + name, net1_send_join_accept). The start delay restarts whenever the SUM of
//    the client node ids changes. ESC -> leave. Enter / Space after misc_net_start_delay() s: no clients -> message box;
//    else ++flow_stats_session[9]; 5 x {net1_send_node_list; service; misc_delay(100)}; net1_send_game_settings;
//    service; arena_play (the whole match). Then (also after ESC): net1_send_game_closed; service; settings and controls
//    restored; net1_disconnect; misc_load_valuelst.
//  CLIENT  menu_main sel 2 -> menu_net_client: net1_connect(1); ... OUTER: music, games list cleared, sel 0. LOOP:
//    service; status; the 10 games (from adverts: net1_on_game_advert) with a cursor; Enter / Space: no game there ->
//    box; 4+ players -> box; else net1_set_host_node(0); repeat {net1_send_join_request(sel); service; misc_delay(1000)}
//    while no accept and < 3000 ms (UNSIGNED); none -> box, OUTER. Accepted (net1_on_join_accepted: host = sender):
//    WAIT: spinner, service, until joined (net1_on_node_list of OUR session sets net1_joined) -> ++flow_stats_session[10];
//    arena_play; leave. The game vanishing from the list (its node list for another session, or closed) -> box, OUTER.
//    Exit: net1_send_leave (+10 services), service, restore, net1_disconnect, misc_load_valuelst.
//  THE MATCH (flow_lib.h / menu_lib.h): menu_player_setup -> scheme_net_sync (host: scheme values 0x3b; client waits
//    for them), net1_reset_counters, controls (0x28 / 0x3a / 0x29 start notices), keys 0x385 / 0x386 replayed through
//    0x20, net1_send_start_locations (0x35), options_match_setup (0x2b / 0x2c lobby), then rounds: match_start (host
//    0x38 level, net1_clear_ready, the map / power / extras rows on request (0x06/0x07/0x0d -> 0x0a/0x0b/0x10/0x11),
//    host waits net1_all_clients_ready (clients net1_send_ready 0x2a), net1_send_go (0x09); clients wait net1_get_go).
//  HOST LOSS: on_host_gone (types 1 / 2) with sender == net1_host_node -> net1_host_node = 0; arena_frame /
//    menu_player_setup / options_match_setup / arena_play's waits see net1_get_host_node() == 0 in mode 1 ->
//    match_server_bailed. Nothing else detects it.
//
// PER-FRAME (arena_frame, flow_lib.h): net1_receive; ... frame ...; net1_receive; ...; net1_service (= receive again +
//   resends + ONE flush of everything appended this frame). Sent per frame: player_update's net1_send_player_state for
//   each local player whose (state, x, y, dir, anim) changed (type 4, unreliable; the tables below double as the "last
//   sent" cache), plus event messages (bombs, powers, kills, clock 0x2d from the host every second it changes, ...).
//   PLAYER STATE TABLES (int32 [10] each, indexed by player): net_ps_state 0x45fedc, net_ps_x 0x45ffac, net_ps_y
//   0x45ffd4, net_ps_dir 0x45ff7c, net_ps_anim 0x45ff2c. Written by net1_send_player_state (local players, when changed),
//   net1_on_player_state (remote ones), net1_set_player_state (you_reset_round); read by net_get_player_state
//   (you_getinput for control-4 players) and net1_send_player_state's compare.
//
// TIMERS: gnw_get_time -- net1_send (resend timestamp), net1_service (resend interval value_get(0x44c + protocol) ms,
//   unsigned), menu_net_server (advert every 1000 ms, start delay), menu_net_client (3000 ms join window). time() --
//   net1_stats_tick (per-second history; called from net1_flush, net1_receive per packet, net1_service per resend).
//   misc_delay -- leave / disconnect / start notices / node lists / scheme values / the join retry (1000).
//
// WHO CALLS WHOM (args: watcall EAX, EDX, EBX, ECX, then stack, callee pops; EAX at every return; [] = outside;
// "regs" = registers the function does NOT save -- the others are preserved).
// ---- net1.c core ----
//   net1_stats_tick() -> [time](&t); t == net1_stats_second -> return (EAX t). net1_stats_second = t; for i < 199:
//     in_bytes[i] = [i + 1], out_bytes, in_packets, out_packets (that order per i); [199] = the four accumulators;
//     flow_stats_session[11..14] += bytes in, bytes out, packets in, packets out; accumulators = 0. EAX = the old
//     packets-out accumulator. WALL CLOCK. Flags 0.
//   net1_set_mode(m) -> world_net_mode = m; m == 2 -> net1_host_node = net1_my_node (sign-extended). EAX = m, or (m == 2)
//     the sign-extended node.   net1_get_mode() -> EAX = world_net_mode.
//   net1_load_node_name() -> f = [fopen](net1_nodename_file "nodename.ini", "rt"); f -> [fgets](net1_node_name, 0x28,
//     f); p = [strchr](name, '\n') -> *p = 0; [fclose] (EAX its). Else n = [value_get](0x2f) > 1 ? value_get(0x2f) (2nd
//     call) : 1; [strcpy](net1_node_name, [misc_get_message](0x1f4 + [rand]() % n)) (EAX strcpy's). rand: 0 / 1.
//   net1_save_node_name() -> f = fopen("nodename.ini", "wt"); f -> [fputs](name, f), fclose (EAX its); else EAX 0. (No
//     newline written.)
//   net1_next_seq() -> ++net1_seq (int16) > 2000 -> 1. EAX = it (sign-extended).
//   net1_alloc_resend() -> first rec with copy == 0: [memset](rec, 0, 0x1c), EAX rec; none of 500: EAX 0.
//   net1_free_resend(rec) -> rec->copy -> [mem_free](copy, "net1.c", 0x10e), copy = 0. EAX = rec.
//   net1_reset_queues() -> net1_seq = 1; for s < 5: dup[s].seq[0..499] = 0, dup[s].next = 0; for 500 recs:
//     net1_free_resend. EAX = the last record's address (table + 499 * 0x1c).
//   net1_drop_resends_of_type(t) -> every live rec with copy->type == t: net1_free_resend. EAX = table + 499 * 0x1c.
//   net1_remove_node(node) -> s = first slot of net1_nodes == node (int16 compare). Found: [gnw_debug_print]("Deleting
//     node %u at node offset %u\n", node, s) (cdecl); every live rec with acked[s] == 0: acked[s] = 1, ++acks; acks >=
//     node_count - 1 -> free. net1_nodes[s] = 0; --net1_node_count (int16). EAX = s * 2. Not found: gnw_debug_print(
//     "unable to find node %u to delete!\n", node) (EAX its). Caller: on_node_quit.
//   net1_is_our_session(R) -> EAX = (int16 R+4 == net1_host_node) ? 1 : 0.
//   net1_shutdown() [x87 -> NASM] (exit handler) -> net1_send_game_closed2(); resend table -> free all 500, [mem_free]
//     (table, 0x17f), = 0; dup tables -> mem_free (0x183), = 0; net1_save_node_name; for i < 10: mem_free(game_names[i],
//     0x18b), = 0; for i < 4: mem_free(client_names[i], 0x192), = 0; f = fopen("critlog.txt", "at"); f -> ratio =
//     net1_service_calls ? (float)net1_outstanding_sum / net1_service_calls : 0; [fprintf](f, "%-30.30s : %3u : %6.3f :
//     (in:%3u)\n", msg 0x3e8, net1_max_outstanding, (double)ratio, net1_max_per_receive); fclose. (Unsafe if net1_init
//     never ran: game_names[i] = 0 -> mem_free(0).)
//   net1_write_netstats() (Alt-N in arena_play) -> ![misc_get_kwd]() -> EAX 0. f = fopen("netstats.txt", "at") (0 ->
//     EAX 0); fprintf(f, "Statistics for a %u-player game.\n\n", [you_count_active]()); for i < 200: fprintf(f, "sec.
//     %4u: bytein:%5u, bytout:%5u, pakout:%4u, packin:%4u\n", i, in_bytes[i], out_bytes[i], in_packets[i], out_packets[i])
//     (the "pakout" column prints packets IN and "packin" packets OUT); fprintf(f, "\n"); fclose (EAX its).
//   net1_init() (game_init_timing, once) -> do { net1_my_node = (int16)[rand]() } while == 0; net1_resends =
//     [mem_calloc](0x1c, 500, "net1.c", 0x1cb); net1_dup_tables = mem_calloc(0x3ec, 5, .., 0x1cc); net1_load_node_name;
//     for i < 10: game_names[i] = [mem_malloc](0x29, "net1.c", 0x1d4) (NOT cleared); for i < 4: client_names[i] =
//     mem_malloc(0x29, .., 0x1db); [misc_register_deinit](net1_shutdown). EAX = its. rand: 1+ (until non-zero) then
//     load_node_name's 0 / 1. Heap: allocs. NO_SHADOW (registers an exit handler).
//   net1_connect(mode) (stack: cfg buf [ebp-0x70], list [ebp-0x88] 5 ptrs, dial [ebp-0xec] 0x64, done [ebp-0xf4],
//     opened [ebp-8]) -> opened = 0; net1_host_node = 0; net1_set_mode(mode); net1_reset_queues; net1_clear_out_packet;
//     [cfg_get_info]("netonoff", buf); [atoi](buf) == 0 -> [misc_message_box](msg 0x60, msg 0x154, red, 0x7fea) (0x154
//     fetched first); set_mode(0); net1_connected = 0; EAX 1. net1_connected = 1. menu_opt_netprotocol != 0 ->
//     net1_protocol = it; else list[i] = msg(0x276 + i) for i < 5; net1_protocol = [misc_list_select](msg 0x26c, list,
//     value_get(0x456), 0; 0x96, 0x96, white) (call order: 5 messages, white, value_get, title). protocol not 1..3 ->
//     connected = 0, set_mode(0), EAX 1. opened = 1; [netdrv_open](protocol, &net1_driver); call init. protocol 2:
//     handle port / baud / irq = menu_opt_modemport / _modembaud / _modemirq; mode 2 -> gnw_debug_print("Setting modem
//     to answer...\n"), dial = 0; else [strcpy](dial, menu_opt_modemdial); r = [gnw_win_get_str](dial, 0x1e, msg 0x288,
//     0x19; 0xb4); r != -1 -> strcpy(menu_opt_modemdial, dial); gnw_debug_print("Setting modem to dial '%s'...\n",
//     modemdial); handle dial = menu_opt_modemdial. protocol 3: the same port / baud / irq. call open (result IGNORED).
//     [misc_progress_title](msg 0x39); [misc_progress](0); done = 0; do { call get_address -> != 0 -> break; key =
//     [menu_get_key](); key == 0x1b -> connected = 0, done = 1 } while !done. misc_progress(100). protocol == 1 ->
//     ipx_get_local_address(&net1_local_addr) (direct; even after ESC). connected -> net1_init_handlers(); else: opened
//     -> call close, call exit, [netdrv_close](&net1_driver); misc_message_box(msg 0x60, msg 0x123, red, 0x7fea);
//     set_mode(0). EAX = connected ? 0 : 1. MODAL (list, get_str, the connect wait, boxes) -> NO_SHADOW. A failed IPX
//     open (ipx_get_address stays 0) waits until ESC. Callers: menu_net_server (2), menu_net_client (1).
//   net1_disconnect() -> 10 x {net1_service; [misc_delay](100)}; call close; call exit; netdrv_close(&net1_driver);
//     net1_connected = 0; net1_reset_queues; net1_clear_out_packet; net1_set_mode(0); net1_host_node = 0. EAX 0.
//   net1_reset_counters() -> menu_net_sent = menu_net_resends = 0; net1_quit_sent = 0. EAX = entry EAX.
//   net1_local_address() (DEAD) -> EAX = &net1_local_addr.
//   net1_clear_out_packet() -> [memset](net1_out_packet, 0, 0x258); net1_out_count = net1_out_len = 0. EAX = memset's.
//   net1_flush() -> net1_out_len == 0 -> return (entry EAX). net1_stats_tick; out_bytes_acc += len + 10;
//     ++out_packets_acc; size = len + 10; call send(0, net1_out_packet, &size, ECX 0) (result ignored);
//     net1_clear_out_packet (EAX its).
//   net1_append_message(type, data, len) (regs: EBX, EDX) -> out_len + len >= 0x200 -> net1_flush. m = out + 10 +
//     out_len; m->size = len + 6; m->type = type; len && data -> [memcpy](m + 6, data, len); ++out_count; out_len +=
//     len + 6; header: magic, out_len + 10, out_count, my node; mode 1 -> session = host_node; mode 2 -> session = my
//     node. EAX = m. (m->seq is left as the memset left it: 0.)
//   net1_send(type, data, len) (regs: EBX, EDX) -> mode 0 -> return (EAX = type). m = append; resending &&
//     net1_resend_seq -> m->seq = resend_seq. !resending && type >= 0x20 && node_count > 1 (int16) -> the reliable path
//     above (++menu_net_sent, seq, alloc, [mem_malloc](len + 12, "net1.c", 0x2fc), memset 12, copy, [gnw_get_time]);
//     alloc failed -> m->seq = 0. EAX: m (unreliable / resend / alloc failed) or gnw_get_time's (stored). Heap writes.
//   net1_set_handler(type, fn) (regs: EDX) -> 0 <= type < 100 -> net1_handlers[type] = fn (EAX fn). Else [sprintf](buf,
//     "init error: illegal token: %u", type); [clue](buf); [misc_fatal_exit](0x69) -- FATAL (never: types are constants).
//   net1_init_handlers() -> 49 x net1_set_handler (order: 0, 1, 2, 0x12, 3, 0xe, 0x27, 0x28, 0x20, 0x29, 4, 5, 6, 0x21,
//     0x22, 0x2a, 0x23, 7, 8, 0x24, 9, 0x2b, 0x2c, 0x25, 0x26, 0xa, 0xb, 0xc, 0x2d, 0x2e, 0x2f, 0x30, ..., 0x38, 0xd, 0xf,
//     0x10, 0x11, 0x39, 0x3a, 0x3b, 0x3c, 0x3d). EAX = the last's. Caller: net1_connect (every connect).
//   net1_receive() (stack: R [ebp-0x27c], len [ebp-0xc], count [ebp-4]) -> mode 0 or net1_in_receive != 0 -> return
//     (entry EAX). ++net1_in_receive. LOOP: call receive(net1_in_packet, &len, EBX 0); ++count; magic == net1_magic
//     (movsx word vs the DWORD) && sender != my node -> net1_stats_tick; ++in_packets_acc; in_bytes_acc += header
//     length; m = in + 10; while header count != 0 { type < 0 || >= 100 -> skip; type >= 0x20 && m->seq -> the
//     duplicate / ack logic above; deliver -> fill R, handler = net1_handlers[type] -> call it (EAX R); m += m->size
//     (SIGNED, unchecked); --header count }. while len != 0. count > net1_max_per_receive -> = count.
//     --net1_in_receive. QUIRK: the driver's receive leaves the buffer untouched when nothing arrived (len 0), and the
//     loop's last pass always is that empty one -- so the PREVIOUS datagram is looked at again: if it was valid and not
//     ours, stats_tick runs and the in-stats count it AGAIN (its count word was already run down to 0, so nothing is
//     redelivered). len is NOT initialised before the driver call (ipx_receive always writes it; a driver that doesn't
//     -- the null driver -- leaves garbage: a possible endless loop). NO_SHADOW (handlers play sounds).
//   net1_service() -> mode 0 or net1_in_service != 0 -> return (entry EAX). ++net1_in_service; ++net1_service_calls;
//     net1_receive; count = 0; now = [gnw_get_time](); for 500 recs: live -> ++count, the resend test above. count >
//     net1_max_outstanding -> = count; net1_outstanding_sum += count; net1_flush; --net1_in_service. EAX = flush's.
//     NO_SHADOW. Reentrancy: guarded (a handler / misc_delay ticker reaching net1_service again returns at once).
//   net1_recv_nop(R) -> nothing (EAX = R + 0xc).   net1_recv_invalid(R) -> gnw_debug_print("*invalid packet*").
// ---- the handlers (EAX = R; result ignored by net1_receive -> PORT_VOID; d = R + 0xc, dN = int16 at d + 2N) ----
//   on_game_advert (0): mode 1: slot with game_nodes[i] == sender -> game_players[i] = d0, return; else first empty
//     slot: node = sender, players = d0, [strncpy](game_names[i], d + 2, 0x29) (may stay unterminated). No session test.
//   on_host_gone (1) / on_host_gone_msg (2, calls on_host_gone): our session && mode 1: clear every game slot whose
//     node == sender (node 0, name[0] = 0); sender == net1_host_node -> net1_host_node = 0 (HOST LOST).
//   on_join_accepted (0x12): mode 1 && d0 == my node -> net1_host_node = sender. No session test.
//   on_join_request (3): mode 2 && d0 == my node: sender already in client_nodes[i] -> net1_send_join_accept(i); else
//     first empty slot: node = sender, strncpy(client_names[i], d + 2, 0x29), net1_send_join_accept(i); full -> nothing.
//   on_node_list (0xe): our session -> net1_joined = 1; net1_node_count = d0; [memcpy](net1_nodes, d + 2, 10) (ALWAYS 10
//     bytes: slots >= d0 get the host's UNINITIALISED stack bytes). Not our session -> clear the game slots of sender.
//   on_client_leave (0x27): our session && mode 2 -> clear the client slot(s) of sender (node 0, name[0] = 0).
//   net1_player_intype (0x28): our session -> gnw_debug_print("net1_player_intype(): "); i = d0 (0..9 else return);
//     gnw_debug_print("Player %u - ", i); d1 == 0 -> print "OFF\n", [you_set_control](i, 0, 0); else print "NET\n",
//     you_set_control(i, 4, 0) (any non-zero type becomes a NETWORK player; d2 unused).
//   on_player_team (0x3a): our session, 0 <= d0 < 10 -> [you_set_team](d0, d1).
//   on_menu_key (0x20): our session -> [menu_queue_key](d0) (from ANY node: a client's ESC reaches the host too).
//   on_client_notice (0x29): our session && mode 1 && d0 == my node -> net1_start_flag = 1.
//   on_player_state (4): our session: mode 1 && sender == host -> net1_go = 1 (ANY host state message counts as GO);
//     0 <= d0 < 10 -> net_ps_state/x/y/dir/anim[d0] = d1..d5.
//   on_cell_raw (5): our session && mode 1 -> [map_set_cell_raw](d0, d1, d2).
//   on_map_row_request (6): our session && mode 2 -> net1_send_map_column(d1) (row y; NOT d0).
//   on_bomb_create (0x21): our session -> [bomb_place](d0, d1, d2, d3; d4, d5, d6, d7, d8, 1) (ret 0x18);
//     [map_set_cell](d0, d1, 0).   on_bomb_update (0x22): [bomb_net_explode](d0, d1, d2, d3).
//   on_client_ready (0x2a): mode 2 && our session -> client slot of sender -> net1_ready[i] = 1.
//   on_powerup_set (0x23): our session && ![you_player_at_cell](d0, d1) -> [power_net_set](d0, d1, d2, d3).
//   on_powerup_row_request (7): our session && mode 2 -> net1_send_power_column(d1) (row y; NOT d0).
//   on_extra (0xf): [extra_set](d0, d1, d2, d3; d4, d5, d6, d7) (ret 0x10).  on_extra_block (0x10): 10 x extra_set of
//     consecutive 16-byte records.  on_extra_request (0xd): mode 2 -> extra_send_block(d0).  on_extra_end (0x11): mode 1
//     -> extra_net_end(d0).   (all: our session)
//   on_bomb_position (8): [bomb_net_set_pos](d0, d1, d2, d3).   on_player_setup (0x24) (MISNAMED: player killed):
//     [you_die_remote](d0, d1, d2).   on_host_alive (9) (= GO): mode 1 && sender == host -> net1_go = 1 (no session
//     test).   on_lobby_level (0x2b): mode 1 -> net1_scheme_choice = d0.   on_lobby_wins (0x2c): mode 1 -> net1_win_count
//     = d0.   on_game_state (0x25): mode 1 -> flow_game_state = d0.   on_match_decided (0x26): mode 1 ->
//     flow_round_aborted = d0.   on_set_clock (0x2d): mode 1 -> [clock_set_remaining](d0).
//   on_map_row (0xa): mode 1 -> for x < map_arena_w: map_set_cell_raw(x, d0, d[1 + x]).   on_powerup_row (0xb): mode 1
//     -> for x < map_arena_w: power_net_set(x, d0, d[1 + 2x], d[2 + 2x]).   (arena_w from OUR map, not the sender's)
//   on_ack (0xc): see RELIABILITY.   on_node_quit (0x2e): for i < 10: d[i] != 0 -> [you_drop_network_player](i); clear
//     the client slot(s) of sender; net1_remove_node(sender).   on_powerup_destroy (0x2f): [power_net_take](d0, d1) (any
//     mode).   on_set_cell (0x30): mode 1 -> map_set_cell(d0, d1, d2).   on_options (0x31): mode 1 -> the 8 options of
//     net1_send_game_settings = d0..d7.   on_player_score (0x32): [you_get_control](d0, &type, &num); type != 0 && != 4
//     (a LOCAL player here) -> [player_set_field_6a](d0, d1) (points), [player_set_field_6c](d0, d2) (kills).
//   on_player_powers (0x33): [player_set_name](d0, d + 2) (= set 15 powers).   on_player_disease (0x34):
//     [player_set_net_info](d0, d1, d2, d + 6).   on_start_positions (0x35): mode 1 -> gnw_debug_print("Player
//     startlocs:\n"); for i < 10: print("\t%u:  (%3d,%3d)\n", i, x, y); you_start_x[i] = d[2i], you_start_y[i] =
//     d[2i + 1]; print("\n").   on_bomb_punch (0x36): [bomb_net_punch](d0, d1).   on_bomb_kick (0x37):
//     [bomb_net_kick](d0, d1).   on_field (0x38): world_current_field = d0 (any mode).   on_kface_player (0x39):
//     [player_set_watched](d0).   on_values (0x3b): value_set flag 0x464954 = 1; for i < d0 (signed): [value_set](
//     d[1 + 2i], d[2 + 2i]) (d0 UNCHECKED: reads past the payload into R's stale bytes).   on_bomb_remove (0x3c):
//     [bomb_net_remove](d0).   (all: our session, unless noted)
// ---- the senders (all: EAX = net1_send's or the guard's leftover) ----
//   See MESSAGES. Locals are filled word by word ([ebp-..] as in the disassembly). Pointer-taking ones:
//   net1_send_player_state(i, state, x, y; dir, anim) ret 8 (regs EBX, ECX, EDX) -> i out of 0..9 -> return; all five
//     equal to the tables -> return (no send); else tables = args; send 4.
//   net1_send_bomb_drop(col, row, type, colour; owner, range, fuse, delay, id) ret 0x14; net1_send_extra(8 args) ret
//     0x10 (DEAD); net_get_player_state(i, &state, &x, &y; &dir, &anim) ret 8 -> i in 0..9: each non-null out pointer
//     gets its table value (EAX = the last pointer / value moved); net1_set_player_state(i, state, x, y; dir, anim) ret 8
//     -> i in 0..9: tables = args.
//   net1_send_start_to_clients() (host only) -> [misc_progress_title](msg 0x55); for i < 4: misc_progress(i * 10);
//     client_nodes[i] -> send 0x29 (that node), 10 x {net1_service; misc_delay(100)}; misc_progress(100). MODAL-ish.
//   net1_send_leave() -> send 0x27; 10 x {service; misc_delay(100)}.   net1_send_quit() -> net1_quit_sent -> return;
//     = 1; payload; drop 0x2e; send; net1_service. Runs in ANY mode (mode 0: the you_get_control calls and service
//     only).   net1_send_match_state(st) -> host: drop 0x25, send; else net1_send_quit().
//   Getters / setters (EAX = the value / the argument): get_game_node(i) (int16 game_nodes[i], sign-ext), get_game_name
//     (i), get_game_players(i), get_client_node(i), get_client_name(i) (no range checks); clear_game_list (10 slots: node
//     0, name[0] = 0), clear_clients (4); is_available (DEAD) = net1_connected; get_info_buf (DEAD) = 0x46006c;
//     set/get_joined, set/get_host_node, clear/get_start_flag, clear/get_go, clear_ready (4 x 0) / all_clients_ready
//     (mode != 2 -> 1; any non-zero client slot not ready -> 0; else 1), set/get_scheme_choice, set/get_win_count,
//     get_my_node (sign-ext net1_my_node), get_game_id (net1_magic 0x536c), get_player_name (= &net1_node_name),
//     set_player_name(s) ([strncpy](name, s, 0x29); name[0x28] = 0), count_clients (non-zero client slots).
//   net1_draw_status() -> [sprintf](buf, msg 0x37, net1_magic); [graf_print](main_window, buf, 0x140, 0; 0x1ae, white,
//     black). EAX = graf_print's.
// ---- drivers ----
//   netdrv_open(index, handle) (regs: EDX) -> netdrv_opened (u16) -> EAX 3. [memset](handle, 0, 0x3c);
//     netdrv_select(index, handle); netdrv_current = handle; opened = 1; EAX 0. EDX = handle at return.
//   netdrv_close(handle) -> !opened -> EAX 0xe. memset(handle, 0, 0x3c); netdrv_select(0, handle) (the NULL driver);
//     current = 0; opened = 0; EAX 0.
//   netdrv_select(index, handle) -> handle->index = index; handle fns = netdrv_table[index] (UNCHECKED). EAX =
//     row's get_address pointer.   netdrv_error_string(code) (DEAD) -> code > 0x11 (unsigned) -> "Unknown error code"
//     else the jump table (NETDRV_ERR_*).   netdrv_set_print_hook(fn) (DEAD) -> jmp netdrv_print_hook_set(fn): hook =
//     fn, EAX fn.   netdrv_stub_zero() (DEAD) -> 0.   netdrv_printf(fmt, ...) cdecl (regs ECX, EDX) -> hook == 0 ->
//     EAX 0; n = [_vbprintf](0x4a48fc, 0x100, fmt, va); call hook (EAX buf, EDX n, EBX fmt, ECX 0); EAX = n.
//   netdrv_null_init -> 9 (NETDRV_ERR_BAD_TYPE); netdrv_null_unsupported and _entry_1.._6 (each `push 4; jmp
//     0x43ba0b` into its body) -> 0xe.
//   ipx_init() (regs: none) -> ipx_initialized -> 3. ipx_send_seq = 0; [WSAStartup](0x101, &wsadata [esp], 0x190
//     bytes) != 0 -> EAX ipx_last_error(); ipx_ring = GlobalAlloc(GMEM_ZEROINIT 0x40, 0x8180) (not the game heap) == 0 ->
//     0xc; initialized = 1; EAX 0. (The ring indices are NOT reset.)
//   ipx_exit() -> !initialized -> 0xe. GlobalFree(ipx_ring); ring = 0; [WSACleanup]() == -1 -> EAX ipx_last_error()
//     (initialized stays 1); initialized = 0; EAX 0.
//   ipx_open() -> socket opener (port 0x6445; frame: sockaddr [esp] 14 bytes, FIONBIO arg [esp+0x10] UNINITIALISED,
//     namelen [esp+0x14] = 0xe) -> !initialized -> 0xe; ipx_open_flag -> 2; ipx_socket = [socket](6 AF_IPX, 2
//     SOCK_DGRAM, 0x3e8 NSPROTO_IPX) == -1 -> last_error. memset(sa, 0, 14); family 6; socket = [htons](0x6445); [bind]
//     (sock, sa, 14) == -1 -> e = last_error, [closesocket](sock), EAX e. [getsockname](sock, sa, &namelen) == -1 -> EAX 1
//     (socket LEFT OPEN, flag 0). ipx_my_net = sa.net, ipx_my_node = sa.node, ipx_my_socket = sa.socket (network
//     order); ipx_setsockopt(sock, SO_REUSEADDR 4, 1) (result ignored); [ioctlsocket](sock, FIONBIO 0x8004667e, &[esp+0x10]
//     (UNINITIALISED value: nonzero = non-blocking)) == -1 -> e, closesocket, EAX e; ipx_setsockopt(sock, SO_BROADCAST
//     0x20, 1) == -1 -> e, closesocket, EAX e. ipx_open_flag = 1; EAX 0.
//   ipx_close() -> !initialized -> 0xe; !open -> 0xd; closesocket(sock) == -1 -> EAX last_error (flag stays);
//     open_flag = 0; EAX 0 (ipx_socket kept).
//   ipx_send(addr, data, &len) (frame 0x224: datagram [esp] = {u32 seq, u16 len, data}, sockaddr [esp+0x208]) -> len
//     > 0x200 or < 0 -> 6. addr == 0 -> broadcast: net = ipx_my_net, node ff x6, socket htons(0x6445); else net =
//     addr[0..3], node = addr[4..9], socket = htons(u16 addr[0xa]). seq = ipx_send_seq++; [sendto](sock, dgram, len + 6,
//     0, sa, 14) == -1 -> EAX last_error; else *len = sent bytes (incl. the 6), EAX 0. Every byte sent is defined
//     (header + the caller's data).
//   ipx_receive(dst, &len) (regs: EBX, EDX) -> n = 0; while ipx_poll(0x6445, sock) != 0 && ++n != 64; r =
//     ipx_ring_read; r == ipx_ring_write -> *len = 0; else [memcpy](dst, ring[r] + 6, u16 ring[r] + 4 -- the SENDER's
//     length word, unchecked); *len = it; memset(ring[r], 0, 0x206); r = (r + 1) % 64. EAX 0. ONE datagram per call.
//   ipx_poll(port, sock) (regs: EDX) -> [ioctlsocket](sock, FIONREAD 0x4004667f, &n) == -1 or n == 0 -> EAX 0;
//     recvfrom(sock, ring + w * 0x206, 0x206, 0, &from (family 6, socket = port NOT htons'd), &fromlen 0xe) == -1 ->
//     EAX last_error() (NON-ZERO: ipx_receive keeps polling); else w = (w + 1) % 64, EAX 1. No overflow test: 64 queued
//     datagrams make w catch up with r and the ring reads as EMPTY (up to 64 lost).
//   ipx_drv_slot6() (NEVER CALLED) -> !open -> 0xd; memset(&ipx_ring, 0, 0x206) -- clears the POINTER 0x45c45c and
//     0x202 bytes of statics after it (the print hook 0x45c5a4, the __STK thread hook 0x45c630 -> the next __CHK dies);
//     ring indices = 0; EAX 0. Never run it.
//   ipx_get_address() -> EAX = ipx_open_flag (net1_connect's "connected?").   ipx_get_local_address(out) -> out[0..3] =
//     net, out[4..9] = node, u16 out[0xa] = htons(ipx_my_socket) (back to 0x6445); EAX 0.
//   ipx_last_error() -> [WSAGetLastError](): 10022 -> 8, 10024 -> 4, 10038 -> 6, 10043 / 10044 -> 0x10, 10048 -> 4,
//     10091 / 10092 -> 0xb, 10093 -> 0xe, anything else (10035 WOULDBLOCK too) -> 0x11 (unsigned compare chain).
//   ipx_setsockopt(sock, opt, value) (regs: EDX) -> [setsockopt](sock, SOL_SOCKET 0xffff, opt, &value (its own saved-
//     EBX stack slot), 4). EAX = setsockopt's. (game_api.h's wrapper drops EBX = value.)
// ---- screens and sync ----
//   menu_net_server() (stack: t_advert [ebp-0x18], t0 [ebp-0x10], sum [ebp-8], last_sum [ebp-4], done [ebp-0x20], now
//     [ebp-0x1c] / [ebp-0xc], key [ebp-0x24], i [ebp-0x28], node [ebp-0x14], name [ebp-0x90], text [ebp-0x8c] 0x64, line
//     [ebp-0xf4] 0x64) -> net1_connect(2) != 0 -> return (EAX 1). [misc_load_valuelst]; flow_match_bailed_shown = 0;
//     menu_request_player_resend; [players_save_controls]; [game_settings_save]; bomb_opt_diseases_destroyable = 1;
//     [tunes_play_music](0x410); [misc_load_glue_background]; t_advert = [gnw_get_time](); goldman_winner = -1;
//     net1_clear_clients; done = 0; t0 = gnw_get_time(); sum = last_sum = 0.
//     LOOP: [graf_restore_background]; net1_service x2; net1_draw_status; now = gnw_get_time(); t_advert + 1000 <= now
//       (SIGNED) -> t_advert = now, net1_send_game_advert, service. sprintf(text, msg 0x49, net1_get_player_name());
//       graf_print(main, text, v(0x300), v(0x2fd); v(0x2fe), 0x2bff, black) (order 0x2fe, 0x2fd, 0x300).
//       graf_print(main, msg 0x46, v(0x305), v(0x302); v(0x303), white, black) (order 0x303, 0x302, 0x305, msg).
//       sum = 0; for i < 4: node = get_client_node(i); node -> sprintf(line, msg 0x47, get_client_name(i), node) (name
//       fetched first), sum += node; else sprintf(line, msg 0x48); graf_print(main, line, v(0x30a), v(0x307); v(0x308) +
//       i * v(0x309), white, black) (order 0x309, 0x308, 0x307, 0x30a). sum != last_sum -> t0 = gnw_get_time(),
//       last_sum = sum. [graf_present]; key = [menu_get_key](); click (0x14) unless -1 / -2. UNSIGNED: 0x1b -> done ->
//       EXIT (no match). 0x0d / 0x20: now = gnw_get_time(); now < t0 -> t0 = now; [misc_net_start_delay]() * 1000 + t0 >=
//       now (unsigned) -> nothing; net1_count_clients() == 0 -> misc_message_box(msg 0x5f, msg 0x69, red, 0x7fea), t0 =
//       gnw_get_time(); else ++flow_stats_session[9]; tunes_play(0xa); 5 x {net1_send_node_list; service; misc_delay
//       (100)}; net1_send_game_settings; service; done. until done -> [arena_play]().
//     EXIT: net1_send_game_closed; service; [game_settings_restore]; [players_restore_controls]; net1_disconnect;
//     misc_load_valuelst (EAX its). MODAL, sounds -> NO_SHADOW. Caller: menu_main.
//   menu_net_client() (stack: sel [ebp-8], done [ebp-0xc], node [ebp-4], key [ebp-0x10], i [ebp-0x14], name [ebp-0x7c],
//     text [ebp-0x78] 0x64, line [ebp-0xe0] 0x64, t0 [ebp-0xe8], now [ebp-0xe4], wait text [ebp-0x14c] 0x64) ->
//     net1_connect(1) != 0 -> return (EAX 1). misc_load_valuelst; bailed_shown = 0; menu_request_player_resend;
//     players_save_controls; game_settings_save.
//     OUTER: tunes_play_music(0x410); goldman_winner = -1; misc_load_glue_background; net1_clear_game_list; sel = 0;
//       done = 0.
//     LOOP: graf_restore_background; service; net1_draw_status; sprintf(text, msg 0x42, get_player_name()); graf_print(
//       main, text, v(0x2f1), v(0x2ee); v(0x2ef), 0x2bff, black) (order 0x2ef, 0x2ee, 0x2f1); graf_print(main, msg 0x3c,
//       v(0x2f6), v(0x2f3); v(0x2f4), white, black) (order 0x2f4, 0x2f3, 0x2f6, msg). for i < 10: node =
//       get_game_node(i); node -> sprintf(line, msg 0x3e, get_game_name(i), get_game_players(i), node) (call order name,
//       players, message); else sprintf(line, msg 0x3f); graf_print(main, line, v(0x2fb), v(0x2f8); v(0x2f9) + i *
//       v(0x2fa), white, black) (order 0x2fa, 0x2f9, 0x2f8, 0x2fb). [misc_draw_cursor](v(0x2f8) - 0x14, v(0x2f9) + 0x10 +
//       sel * v(0x2fa)) (order 0x2fa, 0x2f9, 0x2f8). graf_present; key = menu_get_key(); click unless -1 / -2.
//       UNSIGNED: 0x1b -> EXIT. 0x148 -> --sel < 0 -> 9. 0x150 -> ++sel >= 10 -> 0. 0x0d / 0x20 -> JOIN.
//     JOIN: tunes_play(0xa); get_game_node(sel) == 0 -> [gnw_mouse_show]; misc_message_box(msg 0x5f, msg 0x41, red,
//       0x7fea); [gnw_mouse_hide]; -> LOOP. get_game_players(sel) >= 4 -> misc_message_box(msg 0x60, msg 7, red, 0x7fea)
//       (no mouse calls) -> LOOP. graf_restore_background; graf_present; net1_set_host_node(0); t0 = gnw_get_time(); do {
//       net1_send_join_request(sel); service; misc_delay(1000); now = gnw_get_time() } while (!get_host_node() && t0 +
//       3000 > now (UNSIGNED)). !get_host_node() -> mouse_show; box(msg 0x5f, msg 0x64, ..); mouse_hide; -> OUTER.
//       net1_set_joined(0); done = 0.
//     WAIT: graf_restore_background; sprintf(text, msg 0x50, net1_spinner[net1_spinner_pos & 3]) ('/', '-', '\\', '|');
//       ++net1_spinner_pos; graf_print(main, text, 0x190, 0x96; 0xc8, white, black); service; graf_present; service;
//       get_joined() -> done = 1. get_game_node(sel) == 0 (the game left the list) -> mouse_show; box(msg 0x5f, msg 0x6e);
//       mouse_hide; -> OUTER. key = menu_get_key() (NO click); 0x1b -> EXIT. !done -> WAIT. ++flow_stats_session[10];
//       [arena_play](); -> EXIT (one match per connection, like the server).
//     EXIT: net1_send_leave (with its 10 services); service; game_settings_restore; players_restore_controls;
//     net1_disconnect; misc_load_valuelst (EAX its). MODAL -> NO_SHADOW. Caller: menu_main.
//   options_modem_setup() (stack: buf [ebp-0x68] 0x64, r [ebp-4], baud list [ebp-0x7c] 5 ptrs) -> sprintf(buf, "%u",
//     menu_opt_modemport); r = gnw_win_get_str(buf, 0x14, msg 0x285, 0x19; 0xb4); r != -1 -> modemport = atoi(buf).
//     The same for modemirq (msg 0x286). list = the 5 pointers at 0x405dcf ("9600" .. "115200"); r = misc_list_select(
//     msg 0x287, list, 5, 0; 0x64, 0x64, white); r >= 0 -> modembaud = atoi(list[r]). strcpy(buf, menu_opt_modemdial)
//     (a dial string > 0x63 chars overruns buf); r = gnw_win_get_str(buf, 0x1e, msg 0x288, 0x19; 0xb4); r != -1 ->
//     strcpy(modemdial, buf). MODAL -> NO_SHADOW. Caller: options_menu (item 14).
//   options_choose_protocol() (stack: list [ebp-0x18] 5 ptrs, r [ebp-4]) -> list[i] = msg(0x276 + i), i < 5; list[0] =
//     msg 0x275 ("ask"); r = misc_list_select(msg 0x26c, list, value_get(0x456), 0; 0x96, 0x96, white) (order: the 6
//     messages, white, value_get, title); 0 <= r <= 3 -> menu_opt_netprotocol = r. MODAL. Caller: options_menu (16).
//   scheme_net_sync() (menu_player_setup, every match) -> mode 1: misc_progress_title(msg 0x12e); misc_progress(0);
//     loop { service; key = menu_get_key(); 0x1b -> goldman_winner = -1, game_state = 2, net1_send_match_state(2)
//     (= quit), service, break; net1_values_received -> break }; misc_progress(100); values_received = 0. Else
//     [scheme_load](flow_scheme_filename); mode 2: buf = mem_malloc(0x13e, "scheme.c" 0x458130, 0x160);
//     buf[0] = 0x4f; for i < 0x4f: (id = net1_values_list[i], [value_get](id)) as words; net1_send_values(buf, 0x13e);
//     mem_free(buf, .., 0x16a); 5 x {service; misc_delay(100)}. EAX: misc_progress's / net1_get_mode's / 4. MODAL
//     (client) -> NO_SHADOW.
//   extra_send_block(start) (host, on request) -> !extras_loaded (0x45e0ac) -> return. net1_send_extras_count(
//     extras_count 0x45e0b0); start not 0..99 -> return; start >= 90 -> 90; e = &world_extras[start]; for i < 10: words
//     (start + i, e->x, e->y, e->active, e->type, e->dir, e->link, e->warp_type), e++; net1_send_extras_block(buf).
//   extra_net_end(n) (client) -> mode 1: for i = n .. 99: world_extras[i].active = 0.
//   misc_net_start_delay() -> net mode 0 ? 1 : value_get(0xd) (seconds Enter is ignored on the setup screens).
//   menu_request_player_resend() -> menu_player_resend = 1 (menu_player_setup clears the controls once). EAX = entry EAX.
//
// RANDOMNESS: net1_init (rand until non-zero: the node id) and net1_load_node_name (1 roll when nodename.ini is missing)
//   only; handlers roll through their callees (you_die_remote, bomb_place ...).
// SOUNDS (-> NO_SHADOW): the screens (clicks 0x14, advance 0xa, music 0x410); net1_receive / net1_service / anything
//   calling them (handlers: you_die_remote, bomb_net_kick, bomb_net_punch, ...); net1_connect / scheme_net_sync /
//   send_leave / send_quit / send_start_to_clients / disconnect (service + modal waits).
// FILES: nodename.ini (load / save), critlog.txt (net1_shutdown), netstats.txt (Alt-N with KWD).
//
// QUIRKS TO KEEP (bit-for-bit)
//  - The five messages with undefined payload bytes (advert, join request, node list, powers, disease) -- see the
//    MESSAGES table and net_msg_byte_defined. A rewrite must still SEND the same length (zero-filling is the brief's
//    rule; the bytes differ from the original's stack garbage).
//  - net1_on_node_list copies 10 bytes whatever the count: a client's net1_nodes[n..4] hold the host's stack garbage.
//  - net1_receive re-counts the previous datagram on its final empty pass; R+8 is never written; handlers see stale R
//    bytes past a short payload; m->size and the payload length are trusted (negative / huge sizes run off the buffer).
//  - Any player-state message from the host sets GO; on_player_score ignores remote / empty players; player_intype maps
//    every non-zero type to 4; on_values trusts its count; on_field / on_powerup_destroy / on_bomb_* act in any mode.
//  - Resend: duplicates are acked again; unknown senders' reliable messages are dropped un-acked; give-up after 25
//    tries; only the first record with a matching seq takes an ack.
//  - menu_net_server restarts the start delay on a change of the SUM of the client node ids; the advert test is SIGNED,
//    the start-delay and join-window tests UNSIGNED; one match per connection on both sides.
//  - ipx_open's FIONBIO argument is uninitialised stack (osreplay compares it: INOUT_U32); ipx_receive trusts the
//    sender's length word; the ring silently loses everything when 64 datagrams queue up; ipx_drv_slot6 zeroes statics.
//  - net1_write_netstats' pakout / packin columns are swapped.
//
// FOR THE FUZZ AUTHOR
//  - Pure / static-only (no socket needed): every getter / setter (0x40f163..0x40f3c7, scheme / win count, go, ready,
//    start flag, joined, host node, my node, game id, player name, count_clients, all_clients_ready), net_get_player_state /
//    net1_set_player_state (i in / out of 0..9, null out pointers), net1_set_mode / get_mode, net1_next_seq (1999, 2000,
//    2001, negative), net1_is_our_session, net1_reset_counters, net1_clear_out_packet, net1_alloc_resend / free_resend /
//    drop_resends_of_type / reset_queues / remove_node (resend table: free, full (500), mixed types and acked flags; node
//    count 0..5; the node present / absent), netdrv_select (index 0..3), netdrv_open / close (opened 0 / 1), the null
//    driver, netdrv_error_string (0..0x12, 0xffffffff), ipx_get_address, ipx_get_local_address, ipx_last_error (needs
//    WSAGetLastError planted: WSASetLastError before the call), misc_net_start_delay, menu_request_player_resend,
//    extra_net_end (n 0..100, mode 0 / 1), net1_draw_status (draws).
//  - The SENDERS and net1_append_message / net1_send: no socket as long as nothing flushes -- plant world_net_mode 1 / 2,
//    net1_out_len small (< 0x200 - len), out count, my node / host node; for the reliable path node_count 2..5 (heap:
//    mem_malloc, gnw_get_time). A sender that FLUSHES (map / power rows, extras block, or out_len + len >= 0x200) calls
//    the driver: plant the handle's send pointer (0x460104) at ipx_send with a stand-in socket, or leave it to sessions.
//    Shadow checks of the five partly-undefined messages must MASK the undefined bytes in net1_out_packet (0x45eff4: walk
//    the packet with net_packet_byte_defined) and in any resend copy (heap). net1_send_quit runs net1_service (session).
//  - The HANDLERS take a pointer: plant an R record (net1_recv_record) in scratch memory with session == net1_host_node
//    (and sender / mode as each needs) and call them directly; most are thin wrappers over already-fuzzed callees.
//    Loops: on_map_row / on_powerup_row walk map_arena_w; on_values walks d0 (plant small); on_extra_block 10 records.
//  - Session replay only: net1_receive, net1_service (the driver's receive; handlers' sounds), net1_flush (driver send),
//    net1_connect / disconnect (driver open/close, modal), net1_init / net1_shutdown (x87, exit handler) /
//    load / save_node_name / write_netstats (files), net1_send_leave / start_to_clients / quit (service + delays), the
//    screens, options_modem_setup / choose_protocol (modal), scheme_net_sync, ipx_init / exit / open / close / send /
//    receive / poll / setsockopt (Winsock through net.cpp; a session replays them with a stand-in socket).
//  - Divide faults: none (ipx ring % 64, load_node_name % max(value 0x2f, 1)). FATAL: net1_set_handler with a bad type
//    (constants: never). Endless loops: net1_receive with a driver that leaves len untouched (the null driver), the
//    connect wait when the driver never reports connected (until ESC), net1_init's rand loop (rand never 0 forever:
//    terminates). Crashes: malformed packets (sizes), on_values' count, ipx_drv_slot6.
//  - value_get numbers: 0xd, 0x2f, 0x44c + protocol (0x44d IPX, 0x44e modem, 0x44f serial), 0x456, 0x2ee..0x2f1,
//    0x2f3, 0x2f4, 0x2f6, 0x2f8..0x2fb, 0x2fd, 0x2fe, 0x300, 0x302, 0x303, 0x305, 0x307..0x30a, and the 79 ids of
//    net1_values_list (0x45b7d4) sent by scheme_net_sync.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "menu_lib.h"

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

// ---- message types (net1_handlers index) ----
enum : int32_t {
    NET_MSG_GAME_ADVERT = 0x00, NET_MSG_GAME_CLOSED = 0x01, NET_MSG_GAME_CLOSED2 = 0x02, NET_MSG_JOIN_REQUEST = 0x03,
    NET_MSG_PLAYER_STATE = 0x04, NET_MSG_MAP_CELL = 0x05, NET_MSG_MAP_ROW_REQUEST = 0x06,
    NET_MSG_POWER_ROW_REQUEST = 0x07, NET_MSG_BOMB_MOVE = 0x08, NET_MSG_GO = 0x09, NET_MSG_MAP_ROW = 0x0a,
    NET_MSG_POWER_ROW = 0x0b, NET_MSG_ACK = 0x0c, NET_MSG_EXTRAS_REQUEST = 0x0d, NET_MSG_NODE_LIST = 0x0e,
    NET_MSG_EXTRA = 0x0f, NET_MSG_EXTRAS_BLOCK = 0x10, NET_MSG_EXTRAS_COUNT = 0x11, NET_MSG_JOIN_ACCEPT = 0x12,
    NET_MSG_RELIABLE_FIRST = 0x20,   // types >= this get a seq and a resend record (while node_count > 1)
    NET_MSG_KEY = 0x20, NET_MSG_BOMB_DROP = 0x21, NET_MSG_BOMB_EXPLODE = 0x22, NET_MSG_POWER_PLACE = 0x23,
    NET_MSG_PLAYER_KILLED = 0x24, NET_MSG_MATCH_STATE = 0x25, NET_MSG_ROUND_ABORT = 0x26, NET_MSG_LEAVE = 0x27,
    NET_MSG_PLAYER_INTYPE = 0x28, NET_MSG_START_NOTICE = 0x29, NET_MSG_READY = 0x2a, NET_MSG_SCHEME_CHOICE = 0x2b,
    NET_MSG_WIN_COUNT = 0x2c, NET_MSG_CLOCK = 0x2d, NET_MSG_QUIT = 0x2e, NET_MSG_POWER_REMOVE = 0x2f,
    NET_MSG_MAP_SET = 0x30, NET_MSG_OPTIONS = 0x31, NET_MSG_PLAYER_SCORE = 0x32, NET_MSG_PLAYER_POWERS = 0x33,
    NET_MSG_PLAYER_DISEASE = 0x34, NET_MSG_START_LOCATIONS = 0x35, NET_MSG_BOMB_PUNCH = 0x36, NET_MSG_BOMB_KICK = 0x37,
    NET_MSG_FIELD = 0x38, NET_MSG_SELECTED_PLAYER = 0x39, NET_MSG_PLAYER_TEAM = 0x3a, NET_MSG_VALUES = 0x3b,
    NET_MSG_BOMB_RELEASE = 0x3c, NET_MSG_NOP = 0x3d,
    NET_MSG_TYPES = 100,             // net1_handlers[100]; receive skips type < 0 or >= 100
};

// ---- payload lengths sent (net1_send's len) ----
enum : int32_t {
    NET_LEN_GAME_ADVERT = 0x52, NET_LEN_JOIN_REQUEST = 0x2b, NET_LEN_PLAYER_STATE = 0x0c, NET_LEN_MAP_CELL = 6,
    NET_LEN_REQUEST = 4, NET_LEN_BOMB_MOVE = 8, NET_LEN_ACK = 4, NET_LEN_WORD = 2, NET_LEN_NODE_LIST = 0x0c,
    NET_LEN_EXTRA = 0x10, NET_LEN_EXTRAS_BLOCK = 0xa0, NET_LEN_BOMB_DROP = 0x12, NET_LEN_BOMB_EXPLODE = 8,
    NET_LEN_POWER_PLACE = 8, NET_LEN_PLAYER_KILLED = 6, NET_LEN_PLAYER_INTYPE = 6, NET_LEN_QUIT = 0x14,
    NET_LEN_POWER_REMOVE = 4, NET_LEN_MAP_SET = 6, NET_LEN_OPTIONS = 0x10, NET_LEN_PLAYER_SCORE = 6,
    NET_LEN_PLAYER_POWERS = 0x12, NET_LEN_PLAYER_DISEASE = 0x16, NET_LEN_START_LOCATIONS = 0x28, NET_LEN_BOMB_DIR = 4,
    NET_LEN_PLAYER_TEAM = 4, NET_LEN_VALUES = 0x13e,
};

// ---- driver table rows (net1_protocol / menu_opt_netprotocol) and error codes ----
enum : int32_t { NETDRV_NULL = 0, NETDRV_IPX = 1, NETDRV_MODEM = 2, NETDRV_SERIAL = 3, NETDRV_ROWS = 4 };
enum : uint32_t {
    NETDRV_OK = 0, NETDRV_ERR_NO_ADDRESS = 1, NETDRV_ERR_CONNECTED = 2, NETDRV_ERR_INITIALIZED = 3,
    NETDRV_ERR_OPEN = 4, NETDRV_ERR_COMM_OPEN = 5, NETDRV_ERR_RANGE = 6, NETDRV_ERR_HANDSHAKE = 7, NETDRV_ERR_ARG = 8,
    NETDRV_ERR_BAD_TYPE = 9, NETDRV_ERR_NO_DEVICE = 0xa, NETDRV_ERR_NO_DRIVER = 0xb, NETDRV_ERR_MEMORY = 0xc,
    NETDRV_ERR_NOT_CONNECTED = 0xd, NETDRV_ERR_NOT_INITIALIZED = 0xe, NETDRV_ERR_SEND = 0xf, NETDRV_ERR_TRANSPORT = 0x10,
    NETDRV_ERR_UNKNOWN = 0x11,
};

enum : uint32_t {
    NET_MAGIC = 0x536c,              // net1_magic's value (packet +0; net1_get_game_id)
    NET_PACKET_HEADER = 10, NET_MSG_HEADER = 6,
    NET_OUT_BUFFER = 0x258,          // net1_out_packet / net1_in_packet sizes
    NET_OUT_FLUSH_AT = 0x200,        // append flushes first when out_len + len >= this
    NET_SEQ_MAX = 2000,              // net1_next_seq wraps 2000 -> 1
    NET_RESENDS = 500, NET_RESEND_REC = 0x1c, NET_RESEND_COPY_HEADER = 0xc, NET_RESEND_MAX_TRIES = 25,
    NET_NODES = 5, NET_DUP_SEQS = 500, NET_DUP_TABLE = 0x3ec,
    NET_GAMES = 10, NET_CLIENTS = 4, NET_NAME_LEN = 0x29, NET_NODE_NAME_FGETS = 0x28,
    NET_PLAYERS = 10, NET_STATS_SECONDS = 200,
    NET_FULL_GAME_PLAYERS = 4,       // menu_net_client refuses a game with this many
    NET_ADVERT_MS = 1000, NET_JOIN_WINDOW_MS = 3000, NET_JOIN_RETRY_DELAY = 1000,
    NET_SERVICE_PASSES = 10,         // net1_send_leave / net1_disconnect / start notices: {service; misc_delay(100)}
    NET_NODE_LIST_SENDS = 5, NET_VALUES_PASSES = 5,
    NET_VALUES_COUNT = 0x4f,         // scheme_net_sync: 79 (id, value) pairs
    NET_EXTRAS_PER_BLOCK = 10, NET_EXTRAS_LAST_START = 90,
    IPX_SOCKET = 0x6445, IPX_RING_SLOTS = 64, IPX_RING_SLOT = 0x206, IPX_RING_BYTES = 0x8180,
    IPX_MAX_DATA = 0x200, IPX_WIRE_HEADER = 6, IPX_POLLS = 64,
};

// ---- sounds / music ----
enum : uint32_t { NET_MUSIC_LOBBY = 0x410 };   // menu_net_server / _client; clicks FLOW_SND_CLICK, FLOW_SND_ADVANCE

// ---- value_get numbers ----
enum : uint32_t {
    NET_VAL_START_DELAY = 0x0d,      // misc_net_start_delay (seconds) in net modes 1 / 2
    NET_VAL_NODE_NAMES = 0x2f,       // random default node name: msg 0x1f4 + rand % max(this, 1)
    NET_VAL_RESEND_MS = 0x44c,       // + protocol: resend interval
    NET_VAL_PROTOCOLS = 0x456,       // protocol list length
    NET_VAL_CL_TITLE_X = 0x2ee, NET_VAL_CL_TITLE_Y = 0x2ef, NET_VAL_CL_TITLE_W = 0x2f1,
    NET_VAL_CL_HEAD_X = 0x2f3, NET_VAL_CL_HEAD_Y = 0x2f4, NET_VAL_CL_HEAD_W = 0x2f6,
    NET_VAL_CL_LIST_X = 0x2f8, NET_VAL_CL_LIST_Y = 0x2f9, NET_VAL_CL_LIST_DY = 0x2fa, NET_VAL_CL_LIST_W = 0x2fb,
    NET_VAL_SV_TITLE_X = 0x2fd, NET_VAL_SV_TITLE_Y = 0x2fe, NET_VAL_SV_TITLE_W = 0x300,
    NET_VAL_SV_HEAD_X = 0x302, NET_VAL_SV_HEAD_Y = 0x303, NET_VAL_SV_HEAD_W = 0x305,
    NET_VAL_SV_LIST_X = 0x307, NET_VAL_SV_LIST_Y = 0x308, NET_VAL_SV_LIST_DY = 0x309, NET_VAL_SV_LIST_W = 0x30a,
};

// ---- misc_get_message numbers ----
enum : uint32_t {
    NET_MSG_TXT_GAME_FULL = 7, NET_MSG_TXT_STATUS = 0x37, NET_MSG_TXT_CONNECTING = 0x39, NET_MSG_TXT_CL_HEAD = 0x3c,
    NET_MSG_TXT_GAME_LINE = 0x3e, NET_MSG_TXT_GAME_NONE = 0x3f, NET_MSG_TXT_NO_GAME = 0x41, NET_MSG_TXT_CL_TITLE = 0x42,
    NET_MSG_TXT_SV_HEAD = 0x46, NET_MSG_TXT_CLIENT_LINE = 0x47, NET_MSG_TXT_CLIENT_NONE = 0x48,
    NET_MSG_TXT_SV_TITLE = 0x49, NET_MSG_TXT_WAITING = 0x50, NET_MSG_TXT_STARTING = 0x55, NET_MSG_TXT_BOX_TITLE = 0x5f,
    NET_MSG_TXT_PROBLEM = 0x60, NET_MSG_TXT_JOIN_FAILED = 0x64, NET_MSG_TXT_NO_CLIENTS = 0x69,
    NET_MSG_TXT_GAME_GONE = 0x6e, NET_MSG_TXT_CONNECT_FAILED = 0x123, NET_MSG_TXT_SCHEME_WAIT = 0x12e,
    NET_MSG_TXT_NET_OFF = 0x154, NET_MSG_TXT_PROTO_TITLE = 0x26c, NET_MSG_TXT_PROTO_ASK = 0x275,
    NET_MSG_TXT_PROTO_NAMES = 0x276, // + i (5)
    NET_MSG_TXT_MODEM_PORT = 0x285, NET_MSG_TXT_MODEM_IRQ = 0x286, NET_MSG_TXT_MODEM_BAUD = 0x287,
    NET_MSG_TXT_MODEM_DIAL = 0x288, NET_MSG_TXT_CRITLOG = 0x3e8,
    NET_MSG_TXT_NODE_NAMES = 0x1f4,  // + rand % max(value 0x2f, 1)
};

// String literals (addresses only): 0x45bac8 -> 0x458c1c "nodename.ini", 0x458c29 "rt", 0x458c2c "wt", 0x458c2f
// "net1.c" (mem_* file), 0x458c36 "Deleting node %u at node offset %u\n", 0x458c5a "unable to find node %u to
// delete!\n", 0x458c7d "at", 0x458c80 "critlog.txt", 0x458c8c "%-30.30s : %3u : %6.3f : (in:%3u)\n", 0x458caf
// "netstats.txt", 0x458cbc "Statistics for a %u-player game.\n\n", 0x458cdf "sec. %4u: bytein:%5u, bytout:%5u,
// pakout:%4u, packin:%4u\n", 0x458d19 "\n", 0x458d1b "netonoff", 0x458d24 "Setting modem to answer...\n", 0x458d40
// "Setting modem to dial '%s'...\n", 0x458d5f "net1_player_intype(): ", 0x458d76 "Player %u - ", 0x458d83 "OFF\n",
// 0x458d88 "NET\n", 0x458d8d "Player startlocs:\n", 0x458da0 "\t%u:  (%3d,%3d)\n", 0x458db1 "*invalid packet*",
// 0x458dc2 "init error: illegal token: %u", 0x458de0 "RETRANSMITTED A %u TYPE (crit was %d)!\n", 0x458e08 "BLOWING IT
// AWAY!\n", 0x458b06 "%u" (options_modem_setup), 0x458130 (scheme_net_sync's mem_* file), 0x458660 "9600", 0x458665
// "19200", 0x45866b "38400", 0x458671 "57600", 0x458677 "115200"; netdrv_error_string: 0x45ab48 "Completed
// successfully" .. 0x45ad2b "Unknown error" (18 entries in NETDRV_ERR_* order), 0x45ad39 "Unknown error code".

#pragma pack(push, 1)

// The net1 packet header (net1_out_packet +0 / net1_in_packet +0).
struct net1_packet_header {
    uint16_t magic;          // +0 NET_MAGIC (receive: movsx'd and compared with the DWORD net1_magic)
    uint16_t length;         // +2 10 + data length (rewritten at every append)
    uint16_t count;          // +4 messages (receive runs it down to 0 in the buffer)
    uint16_t node;           // +6 sender: net1_my_node
    uint16_t session;        // +8 client: (u16)net1_host_node; host: net1_my_node
};
static_assert(sizeof(net1_packet_header) == NET_PACKET_HEADER, "packet header");

// A message inside a packet.
struct net1_msg_header {
    int16_t size;            // +0 6 + payload length (receive advances by it, SIGNED, unchecked)
    int16_t type;            // +2 NET_MSG_*
    uint16_t seq;            // +4 reliable seq (1..2000), 0 = unreliable
};
static_assert(sizeof(net1_msg_header) == NET_MSG_HEADER, "msg header");

// The record a handler gets (net1_receive's stack [ebp-0x27c]); payload at +0xc.
struct net1_recv_record {
    uint16_t magic;          // +0x0 packet +0
    int16_t sender;          // +0x2 packet +6 (handlers read it as dword[R] >> 16)
    int16_t session;         // +0x4 packet +8 (net1_is_our_session)
    uint16_t size6;          // +0x6 msg size + 6 (unused)
    uint16_t unset8;         // +0x8 NEVER WRITTEN (uninitialised stack)
    int16_t type;            // +0xa
    uint8_t data[0x24c];     // +0xc payload (memcpy of size - 6) -- up to [ebp-0x24]
};
static_assert(offsetof(net1_recv_record, data) == 0xc, "recv record data");
static_assert(sizeof(net1_recv_record) == 0x258, "recv record");

// A resend record (net1_resends: 500 x 0x1c, mem_calloc'd by net1_init).
struct net1_resend {
    uint8_t* copy;           // +0x00 mem_malloc(len + 12): net1_resend_copy; 0 = free record
    int32_t size;            // +0x04 len + 12 (added to the bytes-out stat per resend)
    uint8_t acked[5];        // +0x08 per net1_nodes slot
    uint8_t pad0d[3];        // +0x0d (0 from alloc's memset)
    int32_t acks;            // +0x10 freed when acks >= node_count - 1
    int32_t tries;           // +0x14 resends; >= 25 -> given up
    uint32_t sent;           // +0x18 gnw_get_time of the last (re)send
};
static_assert(sizeof(net1_resend) == NET_RESEND_REC, "resend rec");

// The stored copy a resend record points at.
struct net1_resend_copy {
    uint8_t zero[6];         // +0x0 memset 0, unused
    int16_t len;             // +0x6 payload length
    uint16_t seq;            // +0x8
    int16_t type;            // +0xa
    // +0xc payload (len bytes, exactly the bytes first sent -- undefined ones included)
};
static_assert(sizeof(net1_resend_copy) == NET_RESEND_COPY_HEADER, "resend copy");

// A duplicate table (net1_dup_tables: 5 x 0x3ec, mem_calloc'd), one per net1_nodes slot.
struct net1_dup_table {
    int32_t next;            // +0x0 ring index 0..499
    uint16_t seq[NET_DUP_SEQS]; // +0x4
};
static_assert(sizeof(net1_dup_table) == NET_DUP_TABLE, "dup table");

// A driver row (netdrv_table, 4 x 0x20 at 0x45c3dc). All watcall.
struct netdrv_driver {
    uint32_t init;           // +0x00 () -> err
    uint32_t exit;           // +0x04 () -> err
    uint32_t open;           // +0x08 () -> err
    uint32_t close;          // +0x0c () -> err
    uint32_t send;           // +0x10 (addr or 0 = broadcast, data, int32* len) -> err
    uint32_t receive;        // +0x14 (dst, int32* len) -> err; *len = 0 when nothing
    uint32_t slot6;          // +0x18 (never called)
    uint32_t get_address;    // +0x1c () -> non-zero = connected / open
};
static_assert(sizeof(netdrv_driver) == 0x20, "driver row");

// The driver handle (net1_driver at 0x4600f0, 0x3c bytes; netdrv_open / _close memset it).
struct netdrv_handle {
    int32_t index;           // +0x00 0x4600f0 row
    netdrv_driver fn;        // +0x04 0x4600f4 .. 0x460110 (copied row)
    int32_t port;            // +0x24 0x460114 modem / serial (net1_connect)
    int32_t unk28;           // +0x28 0x460118
    int32_t irq;             // +0x2c 0x46011c
    int32_t baud;            // +0x30 0x460120
    const char* dial;        // +0x34 0x460124 modem: menu_opt_modemdial, 0 = answer (host)
    int32_t unk38;           // +0x38 0x460128
};
static_assert(sizeof(netdrv_handle) == 0x3c, "driver handle");
static_assert(offsetof(netdrv_handle, port) == 0x24, "handle port");

// An IPX address as the driver hands it out (ipx_get_local_address -> net1_local_addr 0x46005c).
struct ipx_addr {
    uint8_t net[4];          // +0x0
    uint8_t node[6];         // +0x4
    uint16_t socket;         // +0xa HOST order (0x6445)
};
static_assert(sizeof(ipx_addr) == 12, "ipx addr");

// The IPX driver's datagram header (what precedes every net1 packet on the wire / in the ring).
struct ipx_wire_header {
    uint32_t seq;            // +0 ipx_send_seq++ (never checked by a receiver)
    uint16_t len;            // +4 data length (ipx_receive copies this many, unchecked)
};
static_assert(sizeof(ipx_wire_header) == IPX_WIRE_HEADER, "ipx wire header");

#pragma pack(pop)

// ---- net1.c globals ----
#define net1_mode                 world_net_mode             // 0x460058 (world_lib.h): 0 local, 1 client, 2 host
#define net1_magic                G(int32_t, 0x45bac4)       // 0x536c (DATA): packet magic / "game id"
#define net1_nodename_file        G(const char*, 0x45bac8)   // -> "nodename.ini"
#define net1_handlers             ((uint32_t*)0x45bacc)      // [100] handler addresses ([0] = recv_invalid in data)
#define net1_in_packet            ((uint8_t*)0x45ed9c)       // [0x258] receive buffer (driver receive's dst)
#define net1_out_packet           ((uint8_t*)0x45eff4)       // [0x258] the packet being built
#define net1_out_count            G(int32_t, 0x46000c)       // messages in it
#define net1_out_len              G(int32_t, 0x460010)       // data bytes after the 10-byte header
#define net1_resends              G(net1_resend*, 0x460014)  // [500] heap
#define net1_service_calls        G(int32_t, 0x460018)       // ++ per net1_service (critlog ratio)
#define net1_outstanding_sum      G(int32_t, 0x46001c)       // += live records per service (critlog ratio)
#define net1_resend_seq           G(int32_t, 0x460020)       // seq forced on a resend's append (0 = none)
#define net1_dup_tables           G(net1_dup_table*, 0x460024) // [5] heap
#define net1_resending            G(int32_t, 0x460028)       // 1 while net1_service re-sends (no new record)
#define net1_max_per_receive      G(int32_t, 0x46002c)       // most driver receives in one net1_receive (critlog)
#define net1_max_outstanding      G(int32_t, 0x460030)       // most live records seen by a service (critlog)
#define net1_in_bytes_acc         G(int32_t, 0x460034)       // this second's bytes in (packet header length)
#define net1_scheme_choice        G(int32_t, 0x460038)       // lobby field (net1_set/_get_scheme_choice, msg 0x2b)
#define net1_out_bytes_acc        G(int32_t, 0x46003c)
#define net1_go                   G(int32_t, 0x460040)       // client: GO from the host (msg 9 or any host state msg)
#define net1_win_count            G(int32_t, 0x460044)       // lobby wins (msg 0x2c)
#define net1_in_packets_acc       G(int32_t, 0x460048)
#define net1_out_packets_acc      G(int32_t, 0x46004c)
#define net1_stats_second         G(int32_t, 0x460050)       // time() of the last stats shift
#define net1_quit_sent            G(int32_t, 0x460054)       // net1_send_quit once (net1_reset_counters clears)
#define net1_local_addr           G(ipx_addr, 0x46005c)      // ipx_get_local_address (IPX only)
#define net1_joined               G(int32_t, 0x460068)       // client: our session's node list arrived
#define net1_info_buf             ((uint8_t*)0x46006c)       // [100] (net1_get_info_buf, DEAD)
#define net1_connected            G(int32_t, 0x4600d0)       // net1_connect succeeded (net1_is_available)
#define net1_host_node            G(int32_t, 0x4600d4)       // session = the host's node; 0 = none / HOST LOST
#define net1_game_nodes           ((int16_t*)0x4600d8)       // [10] client: games seen (adverts)
#define net1_start_flag           G(int32_t, 0x4600ec)       // client: the host's start notice (msg 0x29) for us
#define net1_driver               G(netdrv_handle, 0x4600f0) // the open driver
#define net1_protocol             G(int32_t, 0x46012c)       // NETDRV_* row in use
#define net1_nodes                ((int16_t*)0x460130)       // [5] reliability node table (host first)
#define net1_seq                  G(int16_t, 0x46013a)       // last reliable seq (1..2000)
#define net1_node_count           G(int16_t, 0x46013c)       // nodes in net1_nodes (reliable only when > 1)
#define net1_my_node              G(int16_t, 0x46013e)       // random non-zero (net1_init)
#define net1_node_name            ((char*)0x460140)          // [0x29] player / game name (nodename.ini)
#define net1_in_receive           G(int32_t, 0x460169)       // UNALIGNED: net1_receive reentrancy guard
#define net1_in_service           G(int32_t, 0x46016d)       // UNALIGNED: net1_service reentrancy guard
#define net1_ready                ((int32_t*)0x45fecc)       // [4] host: client slot i sent READY
#define net1_game_names           ((char**)0x45ff04)         // [10] heap 0x29 each (NOT cleared at alloc)
#define net1_game_players         ((int32_t*)0x45ff54)       // [10] from adverts
#define net1_client_nodes         ((int16_t*)0x45ffa4)       // [4] host: joined clients
#define net1_client_names         ((char**)0x45fffc)         // [4] heap 0x29 each
#define net1_spinner_pos          G(int32_t, 0x464afc)       // menu_net_client's wait spinner
#define net1_spinner              ((const int32_t*)0x45bfb4) // [4] '/', '-', '\\', '|' (pushed for %c)
#define net1_values_received      G(int32_t, 0x464954)       // on_values sets, scheme_net_sync waits / clears
#define net1_values_list          ((const int32_t*)0x45b7d4) // [79] value ids sent by scheme_net_sync

// ---- the player state tables (int32 [10] each) ----
#define net_ps_state                 ((int32_t*)0x45fedc)
#define net_ps_x                     ((int32_t*)0x45ffac)
#define net_ps_y                     ((int32_t*)0x45ffd4)
#define net_ps_dir                   ((int32_t*)0x45ff7c)
#define net_ps_anim                  ((int32_t*)0x45ff2c)

// ---- per-second history (int32 [200] each; net1_stats_tick shifts left, [199] = the last second) ----
#define net1_hist_out_packets     ((int32_t*)0x45f24c)
#define net1_hist_in_packets      ((int32_t*)0x45f56c)
#define net1_hist_out_bytes       ((int32_t*)0x45f88c)
#define net1_hist_in_bytes        ((int32_t*)0x45fbac)
// flow_stats_session indices: 9 games hosted (0x4642c0), 10 games joined (0x4642c4), 11 bytes in, 12 bytes out, 13
// packets in, 14 packets out (0x4642c8..0x4642d4), 16 resends (0x4642dc).

// ---- the options net1_send_game_settings sends (in this order) / net1_on_options sets ----
// you_opt_win_by_kills 0x46497c, flow_opt_stomped_detonate 0x464940, bomb_opt_conveyor_speed 0x464930,
// you_opt_team_play 0x464964, flow_opt_enclosement_depth 0x464974, world_opt_playtime 0x464948,
// bomb_opt_diseases_destroyable 0x464990, you_opt_lost_net_revert_ai 0x464928 (= game_settings_save's 8).

// ---- extras (extra.c) ----
#define net_extras_loaded         G(int32_t, 0x45e0ac)       // extra_send_block does nothing while 0
#define net_extras_count          G(int32_t, 0x45e0b0)       // sent first (msg 0x11)

// ---- drivers ----
#define netdrv_table              ((const netdrv_driver*)0x45c3dc) // [4]
#define netdrv_current            G(netdrv_handle*, 0x4a37cc)  // the open handle (modem / serial read +0x24..)
#define netdrv_opened             G(uint16_t, 0x4a37d0)
#define netdrv_print_hook         G(uint32_t, 0x45c5a4)       // netdrv_printf's sink (0: nothing)
#define netdrv_print_buf          ((char*)0x4a48fc)           // [0x100]
#define ipx_ring                  G(uint8_t*, 0x45c45c)       // GlobalAlloc'd 64 x 0x206 (NOT the game heap)
#define ipx_initialized           G(int32_t, 0x4a37d4)
#define ipx_ring_read             G(int32_t, 0x4a37d8)
#define ipx_send_seq              G(uint32_t, 0x4a37dc)       // datagram counter (ipx_init zeroes)
#define ipx_open_flag             G(int32_t, 0x4a37e0)       // ipx_get_address
#define ipx_ring_write            G(int32_t, 0x4a37e4)
#define ipx_my_net                ((uint8_t*)0x4a37e8)        // [4] getsockname
#define ipx_my_node               ((uint8_t*)0x4a37ec)        // [6]
#define ipx_my_socket             G(uint16_t, 0x4a37f2)       // network order
#define ipx_socket                G(uint32_t, 0x4a37f4)       // SOCKET
#define ipx_broadcast_node        ((const uint8_t*)0x43ba40)  // [6] ff (in the code section)
#define iat_GlobalAlloc           G(uint32_t, 0x4a729c)       // ipx_init: call cs:[this]
#define iat_GlobalFree            G(uint32_t, 0x4a72a0)

// Reused from the other headers: world_net_mode, world_current_field, map_arena_w, world_extras / world_extra,
// you_start_x / _y, flow_game_state, flow_goldman_winner, flow_round_aborted, flow_match_bailed_shown,
// flow_scheme_filename, flow_stats_session, flow_main_window, flow_col_*, menu_net_sent, menu_net_resends,
// menu_player_resend, menu_opt_netprotocol, menu_opt_modemport / _modembaud / _modemirq / _modemdial,
// menu_saved_settings, the option globals listed above.

// ---- payload bytes that are defined (the per-message mask) ----
// payload = the message's data (after its 6-byte header), len = header size - 6, off = offset into the payload.
// Returns 0 for a byte the sender never wrote (its uninitialised stack). Resent copies carry the same bytes.
inline bool net_msg_byte_defined(int type, const uint8_t* payload, int len, int off) {
    if (off < 0 || off >= len) return false;
    switch (type) {
    case NET_MSG_GAME_ADVERT:        // [0,2) count, then the strcpy'd name and its NUL
    case NET_MSG_JOIN_REQUEST: {     // [0,2) game node, then the name and its NUL
        if (off < 2) return true;
        for (int k = 2; k < len; k++) {
            if (k == off) return true;
            if (payload[k] == 0) return false;   // past the NUL
        }
        return false;
    }
    case NET_MSG_NODE_LIST: {        // [0,2) count n, then n nodes; the rest of the 12 bytes undefined
        int n = (int16_t)(payload[0] | (payload[1] << 8));
        return off < 2 || (n > 0 && off < 2 + 2 * n);
    }
    case NET_MSG_PLAYER_POWERS: return off != 0x11;     // 2 + 15 bytes of 0x12
    case NET_MSG_PLAYER_DISEASE: return off < 0x14;     // 6 + 14 bytes of 0x16
    default: return true;
    }
}

// The same over a whole net1 packet (pkt = the 10-byte header first; for a datagram, skip the 6-byte ipx_wire_header).
// Header and message headers are always defined.
inline bool net_packet_byte_defined(const uint8_t* pkt, int len, int off) {
    if (off < 0 || off >= len) return false;
    if (off < (int)NET_PACKET_HEADER) return true;
    int count = pkt[4] | (pkt[5] << 8);
    int p = NET_PACKET_HEADER;
    for (int m = 0; m < count && p + (int)NET_MSG_HEADER <= len; m++) {
        int size = (int16_t)(pkt[p] | (pkt[p + 1] << 8));
        int type = (int16_t)(pkt[p + 2] | (pkt[p + 3] << 8));
        if (size < (int)NET_MSG_HEADER) return true;          // malformed: don't mask
        if (off < p + size) {
            if (off < p + (int)NET_MSG_HEADER) return true;
            int plen = size - NET_MSG_HEADER;
            if (p + size > len) plen = len - p - NET_MSG_HEADER;
            return net_msg_byte_defined(type, pkt + p + NET_MSG_HEADER, plen, off - p - NET_MSG_HEADER);
        }
        p += size;
    }
    return true;
}

// Function signatures (watcall; results in eax; [s] = stack args, callee pops):
//   net1_stats_tick()  net1_set_mode(m) -> m  net1_get_mode() -> mode  net1_load_node_name()  net1_save_node_name()
//   net1_next_seq() -> seq  net1_alloc_resend() -> rec / 0  net1_free_resend(rec) -> rec  net1_reset_queues()
//   net1_drop_resends_of_type(type)  net1_remove_node(node)  net1_is_our_session(R) -> 0 / 1  net1_shutdown() (x87)
//   net1_write_netstats()  net1_init()  net1_connect(mode) -> 0 ok / 1 failed  net1_disconnect() -> 0
//   net1_reset_counters()  net1_local_address() -> &addr  net1_clear_out_packet()  net1_flush()
//   net1_append_message(type, data, len) -> msg  net1_send(type, data, len)  net1_on_*(R) / net1_player_intype(R) /
//   net1_recv_nop(R) / net1_recv_invalid(R)  net1_set_handler(type, fn)  net1_init_handlers()  net1_receive()
//   net1_service()  net1_send_game_advert()  net1_send_game_closed()  net1_send_game_closed2()
//   net1_send_join_request(sel)  net1_send_join_accept(slot)  net1_send_node_list()  net1_send_leave()
//   net1_send_player_intype(i, type, num)  net1_send_player_team(i, team)  net1_send_start_to_clients()
//   net1_send_player_state(i, state, x, y; [dir, anim]) ret 8  net1_send_key(key)
//   net1_send_bomb_drop(col, row, type, colour; [owner, range, fuse, delay, id]) ret 0x14
//   net1_send_bomb_update(id, x, y, dir)  net1_get_game_node(i) / _name(i) / _players(i)  net1_get_client_node(i) /
//   _name(i)  net1_clear_game_list()  net1_clear_clients()  net1_is_available()  net1_get_info_buf()
//   net1_set_joined(v) / net1_get_joined()  net1_set_host_node(n) / net1_get_host_node()  net1_clear_start_flag() /
//   net1_get_start_flag()  net_get_player_state(i, &state, &x, &y; [&dir, &anim]) ret 8
//   net1_set_player_state(i, state, x, y; [dir, anim]) ret 8  net1_send_map_column(row)  net1_send_map_cell(x, y, v)
//   net1_send_map_request(a, b)  net1_send_power_column(row)  net1_send_power_place(x, y, state, type)
//   net1_send_power_request(a, b)  net1_send_extra(a, b, c, d; [e, f, g, h]) ret 0x10  net1_send_extras_block(buf)
//   net1_send_extras_request(start)  net1_send_extras_count(n)  net1_clear_ready()  net1_all_clients_ready() -> 0 / 1
//   net1_send_ready()  net1_send_bomb_move(id, x, y, motion)  net1_send_player_killed(i, death_type, killer)
//   net1_clear_go() / net1_get_go()  net1_send_go()  net1_set_scheme_choice(v) / _get  net1_set_win_count(v) / _get
//   net1_send_match_state(state)  net1_send_round_abort(v)  net1_send_ack(node, seq)  net1_get_my_node()
//   net1_get_game_id()  net1_draw_status()  net1_send_clock(s)  net1_send_quit()  net1_send_power_remove(x, y)
//   net1_send_bomb_release(id)  net1_send_map_set(x, y, v)  net1_get_player_name() -> name  net1_set_player_name(s)
//   net1_send_game_settings()  net1_send_player_score(i, points, kills)  net1_send_player_powers(i, powers)
//   net1_send_player_disease(i, ms, len, diseases)  net1_send_start_locations()  net1_send_bomb_kick(id, dir)
//   net1_send_bomb_push(id, dir)  net1_send_level()  net1_send_selected_player(i)  net1_send_values(buf, len)
//   net1_count_clients() -> n
//   netdrv_open(index, handle) -> 0 / 3  netdrv_close(handle)  netdrv_error_string(code) -> text (0x43b905)
//   netdrv_set_print_hook(fn)  netdrv_select(index, handle)  netdrv_null_*()  netdrv_stub_zero()
//   netdrv_print_hook_set(fn)  netdrv_printf(fmt, ...) cdecl
//   ipx_init()  ipx_exit()  ipx_open()  ipx_close()  ipx_send(addr, data, &len)  ipx_receive(dst, &len)
//   ipx_drv_slot6()  ipx_get_address()  ipx_get_local_address(out)  ipx_poll(port, sock)  ipx_last_error()
//   ipx_setsockopt(sock, opt, value)
//   menu_net_server()  menu_net_client()  options_modem_setup()  options_choose_protocol()  scheme_net_sync()
//   extra_send_block(start)  extra_net_end(n)  misc_net_start_delay() -> s  menu_request_player_resend()
// game_api.h arg counts that are WRONG: ipx_open / ipx_close take nothing (not 4); ipx_send takes 3 (EAX, EDX, EBX);
// ipx_receive 2; ipx_last_error none; ipx_setsockopt takes 3 (the wrapper drops EBX = the option VALUE);
// netdrv_set_print_hook takes EAX (the wrapper has none); net1_service / net1_shutdown / net1_write_netstats /
// net1_init / scheme_net_sync / misc_net_start_delay take none (harmless extra EAX).
// Outside callees (addresses in game_api.h): rand, time, fopen, fgets, fputs, fclose, fprintf, sprintf, strcpy,
// strncpy, strchr, atoi, memset, memcpy, mem_malloc, mem_calloc, mem_free, value_get, value_set, misc_get_message,
// misc_message_box, misc_list_select, misc_progress_title, misc_progress, misc_delay, misc_get_kwd,
// misc_register_deinit, misc_load_valuelst, misc_load_glue_background, misc_draw_cursor, misc_fatal_exit, clue,
// cfg_get_info, gnw_win_get_str, gnw_debug_print (cdecl), gnw_get_time, gnw_mouse_show / _hide, menu_get_key,
// menu_queue_key, graf_print, graf_present, graf_restore_background, tunes_play, tunes_play_music, arena_play,
// game_settings_save / _restore, players_save_controls / _restore_controls, scheme_load, map_cell, map_set_cell,
// map_set_cell_raw, power_at, power_net_set, power_net_take, bomb_place, bomb_net_explode, bomb_net_set_pos,
// bomb_net_kick, bomb_net_punch, bomb_net_remove, extra_set, clock_set_remaining, you_get_control, you_set_control,
// you_set_team, you_count_active, you_player_at_cell, you_drop_network_player, you_die_remote, player_set_field_6a /
// _6c, player_set_name, player_set_net_info, player_set_watched, _vbprintf, __CHK, the Winsock thunks, GlobalAlloc /
// GlobalFree (IAT).
