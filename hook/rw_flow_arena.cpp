// bmport -- rewrites from the match frame (see flow_lib.h): the closing-in walls (arena_enclose) and the brick
// regrowth (arena_regrow_bricks), the per-frame GNW ticker (arena_frame), the lost-host box
// (match_server_bailed), the GNW focus callback (match_net_abort), and two debug helpers (debug_list_anims,
// Ctrl-A with KWD; debug_hex_dump, dead netdrv library code with a __CHK stack probe).
//
// Every call goes through the original's address. EAX handed to a callee is what the original leaves there
// (the previous call's result where nothing reloads it); ECX / EDX / EBX are passed through where the original
// leaves them untouched. gnw_get_time is called through its address like everything else (the enclosure pace
// and the regrowth interval are real time).
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "flow_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }

// ---------------------------------------------------------------------------------------------------------
// arena_regrow_bricks 0x426704: net mode 1 -> EAX 1. secs = value_get(0x154 + current_field); now =
// gnw_get_time(); now - regrow_last_time <= secs * 1000 (UNSIGNED; imul low 32 bits) -> EAX = secs * 1000.
// Else regrow_last_time = now; up to 100 tries of (c = rand() % arena_w, r = rand() % arena_h) (signed idiv):
// map_cell == BLANK && !power_at && !bomb_at && you_cell_clear_of_players(c, r, value_get(0x2b7)) ->
// map_set_cell(c, r, BRICK); EAX = net1_send_map_set(c, r, 2). 100 failures: EAX 99 (the counter's old value).
uint32_t arena_regrow_bricks_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    eax = watcall(game::net1_get_mode_addr, eax, edx, ebx, ecx);
    if (eax == 1) return eax;
    const int32_t secs = (int32_t)watcall(game::value_get_addr, world_current_field + FLOW_VAL_REGROW_SECONDS,
                                          edx, ebx, ecx);
    const uint32_t now = watcall(game::gnw_get_time_addr, (uint32_t)secs, edx, ebx, ecx);
    edx = now - flow_regrow_last_time;
    const uint32_t limit = (uint32_t)secs * 1000u;
    if (edx <= limit) return limit;
    flow_regrow_last_time = now;
    eax = now;
    for (int32_t i = 0; i < (int32_t)FLOW_REGROW_TRIES; eax = (uint32_t)i, i++) {
        const int32_t c = (int32_t)watcall(game::rand_addr, eax, edx, ebx, ecx) % map_arena_w;
        const int32_t r = (int32_t)watcall(game::rand_addr, (uint32_t)c, edx, ebx, ecx) % map_arena_h;
        edx = (uint32_t)r;
        if (watcall(game::map_cell_addr, (uint32_t)c, (uint32_t)r, ebx, ecx) != MAP_CELL_BLANK) continue;
        if (watcall(game::power_at_addr, (uint32_t)c, (uint32_t)r, ebx, ecx) != 0) continue;
        if (watcall(game::bomb_at_addr, (uint32_t)c, (uint32_t)r, ebx, ecx) != 0) continue;
        ebx = watcall(game::value_get_addr, FLOW_VAL_REGROW_CLEAR, (uint32_t)r, ebx, ecx);
        ecx = (uint32_t)c;   // the original loads ECX = c on the way (a scratch register it then keeps)
        if (watcall(game::you_cell_clear_of_players_addr, (uint32_t)c, (uint32_t)r, ebx, ecx) == 0) continue;
        watcall(game::map_set_cell_addr, (uint32_t)c, (uint32_t)r, MAP_CELL_BRICK, ecx);
        return watcall(game::net1_send_map_set_addr, (uint32_t)c, (uint32_t)r, 2, ecx);
    }
    return eax;   // 99
}

// ---------------------------------------------------------------------------------------------------------
// The spiral step (world_dir_dx / _dy indexed by dir unchecked): (nx, ny) = (x, y) + d[dir]; outside the
// ring's box (tested w - ring > nx, h - ring > ny, nx >= ring, ny >= ring, signed) -> dir = (dir + 1) & 3;
// dir == 1 -> 2 * depth <= ring -> LAP END (returns false: x / y / ring untouched, dir advanced); else ++ring,
// ++x, ++y; (nx, ny) = (x, y). True with the cell to move to.
bool enclose_step_(int32_t& x, int32_t& y, int32_t& dir, int32_t& ring, int32_t& nx, int32_t& ny) {
    nx = (int32_t)((uint32_t)x + (uint32_t)world_dir_dx[dir]);
    ny = (int32_t)((uint32_t)y + (uint32_t)world_dir_dy[dir]);
    if ((int32_t)((uint32_t)map_arena_w - (uint32_t)ring) > nx && (int32_t)((uint32_t)map_arena_h - (uint32_t)ring) > ny &&
        nx >= ring && ny >= ring)
        return true;
    dir = (dir + 1) & 3;
    if (dir == 1) {
        if ((int32_t)((uint32_t)flow_opt_enclosement_depth * 2u) <= ring) return false;
        ++ring;
        ++x;
        ++y;
    }
    nx = x;
    ny = y;
    return true;
}

// arena_enclose 0x426818: the closing walls (flow_lib.h). EAX: you_get_alive_count's (<= 1); clock_get_remaining's
// (not closing time); 2 * depth (all rings done, or a lap end); next_time + 250 (caught up); 1 (4 cells done).
// gnw_get_time is read ONCE before the cell loop (the loop compares the same `now` each pass).
uint32_t arena_enclose_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    const int32_t interval = (int32_t)FLOW_ENCLOSE_STEP_MS;
    eax = watcall(game::you_get_alive_count_addr, eax, edx, ebx, ecx);
    if ((int32_t)eax <= 1) return eax;
    eax = watcall(game::net1_get_mode_addr, eax, edx, ebx, ecx);
    if (eax != 1) {
        eax = watcall(game::value_get_addr, world_current_field + FLOW_VAL_REGROW_SECONDS, edx, ebx, ecx);
        if (eax != 0) eax = watcall(game::arena_regrow_bricks_addr, eax, edx, ebx, ecx);
    }
    const int32_t v = (int32_t)watcall(game::value_get_addr, FLOW_VAL_HURRY_SECONDS, edx, ebx, ecx);
    eax = watcall(game::clock_get_remaining_addr, (uint32_t)v, (uint32_t)v, ebx, ecx);
    edx = (uint32_t)v - FLOW_ENCLOSE_WINDOW;
    if ((int32_t)eax > (int32_t)edx) {
        if (flow_enclose_active != 0) {
            flow_enclose_active = 0;
            flow_enclose.x = 0;
            flow_enclose.y = 0;
            flow_enclose.ring = 0;
            flow_enclose.dir = 1;
        }
    } else if (flow_enclose_active == 0) {
        const int32_t rnd = (int32_t)watcall(game::rand_addr, eax, edx, ebx, ecx);
        flow_enclose.sound = rnd % (int32_t)FLOW_ENCLOSE_SOUNDS;
        flow_enclose_active = 1;
        edx = (uint32_t)flow_enclose.sound;
        ebx = FLOW_ENCLOSE_SOUNDS;
        eax = watcall(game::gnw_get_time_addr, (uint32_t)rnd, edx, ebx, ecx);
        flow_enclose.next_time = eax;
        eax = watcall(game::extra_remove_warps_trampolines_addr, eax, edx, ebx, ecx);
    }
    if (flow_enclose_active == 0) return eax;
    if ((int32_t)((uint32_t)flow_opt_enclosement_depth * 2u) <= flow_enclose.ring)
        return (uint32_t)flow_opt_enclosement_depth * 2u;

    // PREVIEW: mark the AI danger along the next value 0x38e cells
    {
        int32_t px = flow_enclose.x, py = flow_enclose.y, pd = flow_enclose.dir, pr = flow_enclose.ring;
        int32_t inf = (int32_t)((uint32_t)watcall(game::value_get_addr, FLOW_VAL_ENCLOSE_PREVIEW, edx, ebx, ecx) * 10u +
                                FLOW_ENCLOSE_PREVIEW_BASE);
        for (int32_t i = 0; (int32_t)watcall(game::value_get_addr, FLOW_VAL_ENCLOSE_PREVIEW, edx, ebx, ecx) > i; i++) {
            int32_t nx, ny;
            if (!enclose_step_(px, py, pd, pr, nx, ny)) break;
            watcall(game::bombs_influence_set_addr, (uint32_t)nx, (uint32_t)ny, (uint32_t)inf, ecx);
            inf = (int32_t)((uint32_t)inf - 10u);
            px = nx;
            py = ny;
        }
    }

    // REAL: one cell per 250 ms behind `now`, at most 4 per call
    int32_t steps = (int32_t)FLOW_ENCLOSE_STEPS;
    const int32_t now = (int32_t)watcall(game::gnw_get_time_addr, eax, edx, ebx, ecx);
    for (;;) {
        const int32_t due = (int32_t)(flow_enclose.next_time + (uint32_t)interval);
        if (due >= now) return (uint32_t)due;
        const int32_t old_steps = steps--;
        if (steps <= 0) return (uint32_t)old_steps;
        flow_enclose.next_time += (uint32_t)interval;
        watcall(game::tunes_play_exact_addr, (uint32_t)flow_enclose.sound + FLOW_ENCLOSE_SOUND_BASE, edx, ebx, ecx);
        watcall(game::map_set_cell_redraw_addr, (uint32_t)flow_enclose.x, (uint32_t)flow_enclose.y, MAP_CELL_SOLID, ecx);
        // players: an invulnerable / airborne one is found again (up to 100 you_kill calls)
        int32_t k = (int32_t)FLOW_ENCLOSE_LOOKUPS;
        uint32_t p;
        do {
            p = watcall(game::you_local_player_at_cell_addr, (uint32_t)flow_enclose.x, (uint32_t)flow_enclose.y, 1, ecx);
            if (p != 0 && ((you_player*)p)->control != YOU_CTRL_NET)
                watcall(game::you_kill_addr, p, 0xffffffffu, 1, ecx);
            --k;
        } while (p != 0 && k > 0);
        // power-ups
        k = (int32_t)FLOW_ENCLOSE_LOOKUPS;
        do {
            p = watcall(game::power_at_addr, (uint32_t)flow_enclose.x, (uint32_t)flow_enclose.y, 1, ecx);
            if (p != 0) watcall(game::power_remove_addr, p, (uint32_t)flow_enclose.y, 1, ecx);
            --k;
        } while (p != 0 && k > 0);
        // bombs: detonate mode queues ONE and leaves the loop; free mode frees up to 100
        k = (int32_t)FLOW_ENCLOSE_LOOKUPS;
        do {
            p = watcall(game::bomb_at_addr, (uint32_t)flow_enclose.x, (uint32_t)flow_enclose.y, 1, ecx);
            if (p != 0) {
                if (flow_opt_stomped_detonate != 0) {
                    watcall(game::bombs_queue_explode_addr, p, 0xffffffffu, 1, ecx);
                    break;
                }
                watcall(game::bomb_free_addr, p, (uint32_t)flow_enclose.y, 1, ecx);
            }
            --k;
        } while (p != 0 && k > 0);
        // flames
        k = (int32_t)FLOW_ENCLOSE_LOOKUPS;
        do {
            p = watcall(game::flame_at_addr, (uint32_t)flow_enclose.x, (uint32_t)flow_enclose.y, 1, ecx);
            if (p != 0) watcall(game::flame_remove_addr, p, (uint32_t)flow_enclose.y, 1, ecx);
            --k;
        } while (p != 0 && k > 0);
        // step the globals (a lap end returns with dir already advanced, x / y not)
        int32_t nx, ny;
        if (!enclose_step_(flow_enclose.x, flow_enclose.y, flow_enclose.dir, flow_enclose.ring, nx, ny))
            return (uint32_t)flow_opt_enclosement_depth * 2u;
        flow_enclose.x = nx;
        flow_enclose.y = ny;
    }
}

// ---------------------------------------------------------------------------------------------------------
// match_server_bailed 0x42a015: shown -> return (entry EAX). shown = 1; arena_set_paused(1); gnw_mouse_show;
// clock_stop; misc_message_box(msg 0x5f, msg 0x6f (fetched first), red, colour 0x7fea); gnw_mouse_hide;
// arena_set_paused(0) (UNCONDITIONAL unpause). EAX 0.
uint32_t match_server_bailed_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (flow_match_bailed_shown != 0) return eax;
    flow_match_bailed_shown = 1;
    eax = watcall(game::arena_set_paused_addr, 1, edx, ebx, ecx);
    eax = watcall(game::gnw_mouse_show_addr, eax, edx, ebx, ecx);
    eax = watcall(game::clock_stop_addr, eax, edx, ebx, ecx);
    ecx = flow_col_7fea;
    ebx = flow_col_red;
    edx = watcall(game::misc_get_message_addr, FLOW_MSG_SERVER_BAILED, edx, ebx, ecx);
    const uint32_t title = watcall(game::misc_get_message_addr, FLOW_MSG_BOX_TITLE, edx, ebx, ecx);
    eax = watcall(game::misc_message_box_addr, title, edx, ebx, ecx);
    watcall(game::gnw_mouse_hide_addr, eax, edx, ebx, ecx);   // (EDX / EBX: the box's leftovers in the original)
    return watcall(game::arena_set_paused_addr, 0, edx, ebx, ecx);
}

// ---------------------------------------------------------------------------------------------------------
// arena_frame 0x42a191 (GNW ticker): the per-frame order in flow_lib.h. Paused -> EAX = the entry EAX; else
// net1_service's. frame_ms cap UNSIGNED; the hurry window signed; graf_queue_frame(w / 2, h / 2, frame) with
// ECX = h / 2 left over (signed halves).
uint32_t arena_frame_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (flow_arena_paused != 0) return eax;
    const uint32_t now = watcall(game::gnw_get_time_addr, eax, edx, ebx, ecx);
    edx = now - world_frame_last_time;
    world_frame_ms = (int32_t)edx;
    world_frame_last_time = now;
    eax = watcall(game::value_get_addr, FLOW_VAL_MAX_FRAME_MS, edx, ebx, ecx);
    if (eax < (uint32_t)world_frame_ms) {
        eax = watcall(game::value_get_addr, FLOW_VAL_MAX_FRAME_MS, edx, ebx, ecx);
        world_frame_ms = (int32_t)eax;
    }
    eax = watcall(game::net1_get_mode_addr, eax, edx, ebx, ecx);
    if (eax == 1) {
        eax = watcall(game::net1_get_host_node_addr, eax, edx, ebx, ecx);
        if (eax == 0) {
            flow_game_state = FLOW_STATE_QUIT;
            eax = watcall(game::match_server_bailed_addr, eax, edx, ebx, ecx);
        }
    }
    eax = watcall(game::net1_receive_addr, eax, edx, ebx, ecx);
    world_frame_no++;
    eax = watcall(game::clock_update_draw_addr, eax, edx, ebx, ecx);
    eax = watcall(game::graf_restore_background_addr, eax, edx, ebx, ecx);
    eax = watcall(game::map_blit_dirty_addr, eax, edx, ebx, ecx);
    eax = watcall(game::extra_update_draw_addr, eax, edx, ebx, ecx);
    eax = watcall(game::bombs_update_early_addr, eax, edx, ebx, ecx);
    eax = watcall(game::power_update_draw_addr, eax, edx, ebx, ecx);
    eax = watcall(game::sound_update_addr, eax, edx, ebx, ecx);
    eax = watcall(game::flame_update_draw_addr, eax, edx, ebx, ecx);
    eax = watcall(game::arena_enclose_addr, eax, edx, ebx, ecx);
    eax = watcall(game::you_update_all_addr, eax, edx, ebx, ecx);
    if (world_campaign_active != 0) eax = watcall(game::campaign_check_stage_end_addr, eax, edx, ebx, ecx);
    eax = watcall(game::bombs_update_late_addr, eax, edx, ebx, ecx);

    // HURRY: remaining, value_get, value_get, remaining
    const int32_t r = (int32_t)watcall(game::clock_get_remaining_addr, eax, edx, ebx, ecx);
    edx = (uint32_t)r;
    eax = watcall(game::value_get_addr, FLOW_VAL_HURRY_SECONDS, edx, ebx, ecx);
    if (r < (int32_t)eax) {
        edx = watcall(game::value_get_addr, FLOW_VAL_HURRY_SECONDS, edx, ebx, ecx);
        eax = watcall(game::clock_get_remaining_addr, edx, edx, ebx, ecx);
        edx -= FLOW_ENCLOSE_WINDOW;
        if ((int32_t)eax > (int32_t)edx) {
            if (flow_hurry_played == 0) {
                flow_hurry_played = 1;
                watcall(game::tunes_play_addr, FLOW_SND_HURRY, edx, ebx, ecx);
            }
            const uint32_t seq = watcall(game::ani_find_sequence_addr, 0x45a8d3 /* "hurry" */, edx, ebx, ecx);
            const uint32_t frame = watcall(game::ani_seqno_to_frameno_addr, seq, 0, ebx, ecx);
            eax = frame;
            edx = 0;
            if (world_frame_no & 4) {
                const int32_t hh = world_screen_h, hw = world_screen_w;
                ecx = (uint32_t)((int32_t)((uint32_t)hh - (uint32_t)(hh >> 31)) >> 1);
                ebx = frame;
                edx = ecx;
                eax = (uint32_t)((int32_t)((uint32_t)hw - (uint32_t)(hw >> 31)) >> 1);
                eax = watcall(game::graf_queue_frame_addr, eax, edx, ebx, ecx);
            }
        }
    }
    eax = watcall(game::misc_draw_watermark_addr, eax, edx, ebx, ecx);
    eax = watcall(game::graf_remap_debug_draw_addr, eax, edx, ebx, ecx);
    eax = watcall(game::net1_receive_addr, eax, edx, ebx, ecx);
    eax = watcall(game::sound_update_addr, eax, edx, ebx, ecx);
    eax = watcall(game::graf_present_addr, eax, edx, ebx, ecx);
    return watcall(game::net1_service_addr, eax, edx, ebx, ecx);
}

// ---------------------------------------------------------------------------------------------------------
// match_net_abort 0x4108e1 (GNW focus callback, EAX = focused): focused != 0 -> EAX = focused. net mode 0 ->
// EAX 0. game_state = 2; net mode (read again) 2 -> net1_send_key(ESC); net1_send_match_state(game_state);
// 10 x { net1_service; misc_delay(100) } (EAX into net1_service: the send's result, then the loop counter).
// EAX 9.
uint32_t match_net_abort_(uint32_t focused, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (focused != 0) return focused;
    uint32_t eax = watcall(game::net1_get_mode_addr, focused, edx, ebx, ecx);
    if (eax == 0) return eax;
    flow_game_state = FLOW_STATE_QUIT;
    eax = watcall(game::net1_get_mode_addr, eax, edx, ebx, ecx);
    if (eax == 2) watcall(game::net1_send_key_addr, FLOW_KEY_ESC, edx, ebx, ecx);
    eax = watcall(game::net1_send_match_state_addr, (uint32_t)flow_game_state, edx, ebx, ecx);
    int32_t i = 0;
    for (; i < (int32_t)FLOW_END_SERVICE_PASSES; eax = (uint32_t)i, i++) {
        watcall(game::net1_service_addr, eax, edx, ebx, ecx);
        watcall(game::misc_delay_addr, FLOW_HOST_WAIT_DELAY, edx, ebx, ecx);
    }
    return eax;   // 9
}

// ---------------------------------------------------------------------------------------------------------
// debug_list_anims 0x42a325 (Ctrl-A with KWD): arena_set_paused(1); ani_list_sequences(&list, 0); sprintf(text,
// msg 0x14, count) (count read before the message); misc_list_select(text, names, count, 0; 0x64, 0x64, white |
// 0x10000) (the pick is stored and unused); f = fopen("anims.lst", "wt"); f -> fprintf(f, "%s\n", names[i]) for
// i < count (signed), fclose(f). misc_strlist_free(&list); arena_set_paused(0). EAX 0.
struct anim_list { int32_t count; const uint32_t* names; };   // [ebp-0x14], [ebp-0x10]
uint32_t debug_list_anims_(uint32_t edx, uint32_t ebx, uint32_t ecx) {
    anim_list list = {0, 0};   // filled by ani_list_sequences
    char text[0x64];
    watcall(game::arena_set_paused_addr, 1, edx, ebx, ecx);
    watcall(game::ani_list_sequences_addr, u(&list), 0, ebx, ecx);
    const int32_t count = list.count;
    const uint32_t fmt = watcall(game::misc_get_message_addr, FLOW_MSG_ANIM_LIST, 0, ebx, ecx);
    {
        const uint32_t args[3] = {u(text), fmt, (uint32_t)count};
        cdecl_call(game::sprintf_addr, 3, args);
    }
    {
        const uint32_t args[3] = {0x64, 0x64, (uint32_t)flow_col_white | 0x10000u};
        const uint32_t pick = watcall_stack(game::misc_list_select_addr, 3, args, u(text), u(list.names),
                                            (uint32_t)list.count, 0);
        (void)pick;   // stored at [ebp-0xc], never read
    }
    const uint32_t f = watcall(game::fopen_addr, 0x45a8dc /* "anims.lst" */, 0x45a8d9 /* "wt" */, (uint32_t)list.count, 0);
    if (f != 0) {
        for (int32_t i = 0; i < list.count; i++) {
            const uint32_t args[3] = {f, 0x45a8e6 /* "%s\n" */, list.names[i]};
            cdecl_call(game::fprintf_addr, 3, args);
        }
        watcall(game::fclose_addr, f, 0x45a8d9, (uint32_t)list.count, 0);
    }
    watcall(game::misc_strlist_free_addr, u(&list), 0x45a8d9, (uint32_t)list.count, 0);
    return watcall(game::arena_set_paused_addr, 0, 0x45a8d9, (uint32_t)list.count, 0);
}

// ---------------------------------------------------------------------------------------------------------
// debug_hex_dump 0x446710 (data, len) -- dead netdrv code. Prologue: push 0x20; call __CHK (the Watcom stack
// probe, callee pops 4; it hands EAX back). Lines of up to 16 bytes: "%04X: ", "%02X " each, "-- ", the bytes as
// "%c" ('\n' / '\r' as "*"), "\n"; then a final "\n". netdrv_printf is cdecl (caller pops 8 / 4). len is
// compared for equality only (a "negative" len runs to 4 G). EAX = the last printf's.
// NOT EXPRESSIBLE: the original doesn't save EDX (its low byte is the last character-loop byte, or whatever
// netdrv_printf left); the port thunk restores the caller's EDX.
uint32_t debug_hex_dump_(const WatcomArgs& a) {
    const uint32_t probe[1] = {0x20};
    const uint8_t* data = (const uint8_t*)watcall_stack(game::__CHK_addr, 1, probe, a.eax, a.edx, a.ebx, a.ecx);
    uint32_t len = a.edx;
    uint32_t off = 0;
    while (len != 0) {
        {
            const uint32_t args[2] = {0x45af0c /* "%04X: " */, off};
            cdecl_call(game::netdrv_printf_addr, 2, args);
        }
        uint32_t n;
        for (n = 0; n != len && n != 16; n++) {
            const uint32_t args[2] = {0x45af13 /* "%02X " */, (uint32_t)data[n]};
            cdecl_call(game::netdrv_printf_addr, 2, args);
        }
        {
            const uint32_t args[1] = {0x45af19 /* "-- " */};
            cdecl_call(game::netdrv_printf_addr, 1, args);
        }
        for (n = 0; n != len && n != 16; n++) {
            const uint8_t c = data[n];
            if (c == '\n' || c == '\r') {
                const uint32_t args[1] = {0x45af1d /* "*" */};
                cdecl_call(game::netdrv_printf_addr, 1, args);
            } else {
                const uint32_t args[2] = {0x45af1f /* "%c" */, (uint32_t)c};
                cdecl_call(game::netdrv_printf_addr, 2, args);
            }
        }
        {
            const uint32_t args[1] = {0x45af22 /* "\n" */};
            cdecl_call(game::netdrv_printf_addr, 1, args);
        }
        data += n;
        len -= n;
        off += n;
    }
    const uint32_t args[1] = {0x45af22 /* "\n" */};
    return cdecl_call(game::netdrv_printf_addr, 1, args);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(arena_regrow_bricks) { return arena_regrow_bricks_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(arena_enclose) { return arena_enclose_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(match_server_bailed) { return match_server_bailed_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(arena_frame) { return arena_frame_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(match_net_abort) { return match_net_abort_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(debug_list_anims) { return debug_list_anims_(a.edx, a.ebx, a.ecx); }
ADAPTER(debug_hex_dump) { return debug_hex_dump_(a); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// arena_regrow_bricks: map cells (heap tiles); net1_send_map_set does nothing in a local game -> shadowable.
PORT_FN(arena_regrow_bricks, arena_regrow_bricks_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
// arena_enclose: tunes_play_exact and you_kill (sounds) -> NO_SHADOW.
PORT_FN(arena_enclose, arena_enclose_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
// match_server_bailed: a modal message box -> NO_SHADOW.
PORT_FN(match_server_bailed, match_server_bailed_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
// arena_frame: the ticker; hurry sound and every callee's sounds -> NO_SHADOW.
PORT_FN(arena_frame, arena_frame_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
// match_net_abort: network sends and misc_delay (runs the tickers) -> NO_SHADOW.
PORT_FN(match_net_abort, match_net_abort_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
// debug_list_anims: a modal list box and a file -> NO_SHADOW.
PORT_FN(debug_list_anims, debug_list_anims_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
// debug_hex_dump: output through the netdrv print hook (0x45c5a4; null -> nothing); the __CHK probe touches only
// the stack. Shadowable with the hook null.
PORT_FN(debug_hex_dump, debug_hex_dump_in, 0, 0, 0, 0x68, 0x20, 0x00, 0x00, 0x00)
