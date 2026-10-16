// bmport -- rewrites of the campaign stage flow (campaign.c's second half), the session stats file, the roulette's
// small entry points and arena_set_paused (see flow_lib.h): campaign_end, campaign_next_stage,
// campaign_start_stage, campaign_choose, campaign_check_stage_end, campaign_reset_clear_timer, stats_save,
// stats_init, roulette_shutdown, roulette_init, roulette_get_result, arena_set_paused.
//
// Every call goes through the original address. Registers the original leaves untouched on the way into a callee
// are passed through; EAX at each return is what the original leaves there. The roulette's x87 helpers
// (roulette_slot_x / _y) and roulette_run are not here.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "flow_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline uint32_t msg_(uint32_t n) { return watcall(game::misc_get_message_addr, n); }
// misc_message_box(line1, line2, colour, colour): the EDX message is fetched FIRST (the caller passes it in).
inline uint32_t message_box_(uint32_t m1, uint32_t line2, uint32_t col_b, uint32_t col_c) {
    const uint32_t line1 = msg_(m1);
    return watcall(game::misc_message_box_addr, line1, line2, col_b, col_c);
}
inline uint32_t col_(uint8_t c) { return (uint32_t)c; }   // the rgb555_to_index bytes, zero-extended

// ---- campaign_end 0x401312 -----------------------------------------------------------------------------------
// campaign_active -> aliens_stop() (an empty function: EAX left as it came), campaign_stage_index = -1. Not
// active: nothing. EAX = the entry EAX either way.
uint32_t campaign_end_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (flow_campaign_active != 0) {
        eax = watcall(game::aliens_stop_addr, eax, edx, ebx, ecx);
        flow_campaign_stage_index = -1;
    }
    return eax;
}

// ---- campaign_next_stage 0x40133f ----------------------------------------------------------------------------
// Not active: return (entry EAX). misc_load_valuelst; ++index; index >= count (SIGNED) -> box (0x4c4 / 0x4c9, red,
// white), game_state = 10, EAX = the box's. Else s = stages + index * 0x70: strcpy(scheme filename, s->scheme),
// opt_levelno = s->levelno, scheme_load_current (EAX = levelno), sprintf(text, msg 0x4d3, s) (s = its name),
// box (0x4ce, text, white, black). opt_random_start: 200 x { a = rand % 10; b = rand % 10; a != b -> xor-swap
// start_x[a]/[b] then start_y[a]/[b] } (EAX 199); else EAX = the box's. Modal (boxes): NO_SHADOW.
// text [ebp-0x74]: 0x64 bytes before the locals; an overflow up to 0x74 only hits dead locals in the original
// (the buffer here is larger: a longer string crashes the original at the saved EBP anyway).
uint32_t campaign_next_stage_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (flow_campaign_active == 0) return eax;
    watcall(game::misc_load_valuelst_addr, eax, edx, ebx, ecx);
    flow_campaign_stage_index = flow_campaign_stage_index + 1;
    if (flow_campaign_stage_index >= flow_campaign_stage_count) {
        const uint32_t line2 = msg_(FLOW_MSG_CAMPAIGN_DONE_2);
        const uint32_t r = message_box_(FLOW_MSG_CAMPAIGN_DONE_1, line2, col_(flow_col_red), col_(flow_col_white));
        flow_game_state = FLOW_STATE_CAMPAIGN_DONE;
        return r;
    }
    const uint32_t s = u(flow_campaign_stages) + (uint32_t)flow_campaign_stage_index * FLOW_CAMPAIGN_STAGE_SIZE;
    watcall(game::strcpy_addr, u(flow_scheme_filename), s + 0x38);
    flow_opt_levelno = G(int32_t, s + 0x34);
    watcall(game::scheme_load_current_addr, (uint32_t)flow_opt_levelno);
    char text[0x100];
    {
        const uint32_t fmt = msg_(FLOW_MSG_STAGE_FMT);
        const uint32_t args[3] = {u(text), fmt, s};
        cdecl_call(game::sprintf_addr, 3, args);
    }
    const uint32_t r = message_box_(FLOW_MSG_STAGE_1, u(text), col_(flow_col_white), col_(flow_col_black));
    if (flow_opt_random_start == 0) return r;
    int32_t i;
    for (i = 0; i < (int32_t)FLOW_START_SHUFFLES; i++) {
        const int32_t a = (int32_t)watcall(game::rand_addr) % 10;
        const int32_t b = (int32_t)watcall(game::rand_addr) % 10;
        if (a != b) {
            you_start_x[a] ^= you_start_x[b];
            you_start_x[b] ^= you_start_x[a];
            you_start_x[a] ^= you_start_x[b];
            you_start_y[a] ^= you_start_y[b];
            you_start_y[b] ^= you_start_y[a];
            you_start_y[a] ^= you_start_y[b];
        }
    }
    return (uint32_t)(i - 1);   // the counter's last value before the increment: 199
}

// ---- campaign_start_stage 0x40151b ---------------------------------------------------------------------------
// Not active: return (entry EAX). s = stages + index * 0x70 (UNCHECKED); campaign_stage_result = 0; for i < 10:
// player_release_ai_slot(i); for i < s->ais (signed, re-read): player_reserve_ai_slot() (EAX i, EDX s);
// aliens_reset() (EAX = the final i, EDX s); aliens_spawn_ghosts(s->ghosts, s->ghost_speed);
// aliens_spawn_rovers(s->rovers, s->rover_speed). EAX = aliens_spawn_rovers'.
uint32_t campaign_start_stage_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    if (flow_campaign_active == 0) return eax;
    const uint32_t s = u(flow_campaign_stages) + (uint32_t)flow_campaign_stage_index * FLOW_CAMPAIGN_STAGE_SIZE;
    campaign_stage_result = FLOW_STAGE_RUNNING;
    for (int32_t i = 0; i < 10; i++) watcall(game::player_release_ai_slot_addr, (uint32_t)i, s, ebx, ecx);
    int32_t i = 0;
    for (; i < G(int32_t, s + 0x68); i++) watcall(game::player_reserve_ai_slot_addr, (uint32_t)i, s, ebx, ecx);
    watcall(game::aliens_reset_addr, (uint32_t)i, s, ebx, ecx);
    watcall(game::aliens_spawn_ghosts_addr, G(uint32_t, s + 0x60), G(uint32_t, s + 0x64), ebx, ecx);
    return watcall(game::aliens_spawn_rovers_addr, G(uint32_t, s + 0x58), G(uint32_t, s + 0x5c), ebx, ecx);
}

// ---- campaign_choose 0x4015c6 --------------------------------------------------------------------------------
// list = misc_list_files(misc_data_path("*.cam") (EDX = &count passed through), &count). No list: box (0x61 /
// 0x4bf, red, white), EAX = its. Else pick = misc_list_select(msg 0x4e2, list, count, 0; 0x64, 0x64, white |
// 0x10000). 0 <= pick < count (signed) -> campaign_load(misc_data_path(list[pick])) (result ignored), box (0x5f /
// 0x4ba, white, black), campaign_active = 1 (even if the load failed), for i < 10: player_release_ai_slot(i).
// misc_free_list(list, count). EAX = misc_free_list's. Modal (list box, boxes): NO_SHADOW.
// count [ebp-4] is uninitialised in the original; misc_list_files writes it (read only when it returns a list).
// Left over: misc_list_files / misc_list_select don't save EDX / EBX / ECX; the callees given the leftovers
// (misc_data_path, campaign_load, player_release_ai_slot) don't read them, so 0 stands in for them here.
uint32_t campaign_choose_(uint32_t ecx) {
    int32_t count = 0;   // uninitialised in the original (see above)
    const uint32_t path = watcall(game::misc_data_path_addr, 0x45805f, u(&count));   // "*.cam"
    const uint32_t list = watcall(game::misc_list_files_addr, path, u(&count), 0, ecx);
    if (list == 0) {
        const uint32_t line2 = msg_(FLOW_MSG_NO_CAMPAIGNS);
        return message_box_(FLOW_MSG_NO_CAMPAIGNS_TITLE, line2, col_(flow_col_red), col_(flow_col_white));
    }
    const uint32_t title = msg_(FLOW_MSG_CHOOSE_CAMPAIGN);
    const uint32_t sargs[3] = {0x64, 0x64, col_(flow_col_white) | 0x10000};
    const int32_t pick = (int32_t)watcall_stack(game::misc_list_select_addr, 3, sargs, title, list, (uint32_t)count, 0);
    uint32_t ebx = 0, ecx2 = 0;   // misc_free_list's EBX / ECX (not read by it)
    if (pick >= 0 && pick < count) {
        const uint32_t name = G(uint32_t, list + (uint32_t)pick * 4);
        const uint32_t p = watcall(game::misc_data_path_addr, name, list);
        watcall(game::campaign_load_addr, p, list);
        const uint32_t line2 = msg_(FLOW_MSG_CAMPAIGN_LOADED);
        message_box_(FLOW_MSG_BOX_TITLE, line2, col_(flow_col_white), col_(flow_col_black));
        flow_campaign_active = 1;
        for (int32_t i = 0; i < 10; i++) watcall(game::player_release_ai_slot_addr, (uint32_t)i);
    }
    return watcall(game::misc_free_list_addr, list, (uint32_t)count, ebx, ecx2);
}

// ---- campaign_check_stage_end 0x4016da -----------------------------------------------------------------------
// Per frame (campaign only). aliens_update_all(); clock_get_remaining() <= 1 (signed) -> result = 2.
// aliens_alive == 0 -> clear_timer += frame_ms; 2 * value_get(0x19) * mspf (low 32 bits) < clear_timer
// (UNSIGNED) -> result = 1. Else clear_timer = 0. For i < 10: you_get_control(i, &ctl, 0); ctl 0 / 1 -> next;
// player_is_active_alive(i) (EDX = the control you_get_control left, EBX 0) != 0 -> return its EAX. No live human:
// --campaign_stage_index; result = 2; EAX 9 (the loop counter). NO_SHADOW (aliens_update_all -> you_kill sounds).
uint32_t campaign_check_stage_end_(uint32_t eax, uint32_t edx, uint32_t ebx, uint32_t ecx) {
    watcall(game::aliens_update_all_addr, eax, edx, ebx, ecx);
    if ((int32_t)watcall(game::clock_get_remaining_addr) <= 1) campaign_stage_result = FLOW_STAGE_FAILED;
    if (aliens_alive == 0) {
        campaign_clear_timer = (int32_t)((uint32_t)campaign_clear_timer + (uint32_t)world_frame_ms);
        uint32_t lim = watcall(game::value_get_addr, 0x19) * (uint32_t)world_ms_per_frame;
        lim += lim;
        if (lim < (uint32_t)campaign_clear_timer) campaign_stage_result = FLOW_STAGE_CLEARED;
    } else {
        campaign_clear_timer = 0;
    }
    int32_t i;
    for (i = 0; i < 10; i++) {
        int32_t ctl = 0;   // always written by you_get_control (i in range)
        watcall(game::you_get_control_addr, (uint32_t)i, u(&ctl), 0, ecx);
        if (ctl == 1 || ctl == 0) continue;
        const uint32_t r = watcall(game::player_is_active_alive_addr, (uint32_t)i, (uint32_t)ctl, 0, ecx);
        if (r != 0) return r;
    }
    flow_campaign_stage_index = flow_campaign_stage_index - 1;
    campaign_stage_result = FLOW_STAGE_FAILED;
    return (uint32_t)(i - 1);   // 9
}

// ---- campaign_reset_clear_timer 0x40179f ---------------------------------------------------------------------
// clear_timer = 0. EAX = the entry EAX.
uint32_t campaign_reset_clear_timer_(uint32_t eax) {
    campaign_clear_timer = 0;
    return eax;
}

// ---- stats_save 0x40200c -------------------------------------------------------------------------------------
// The exit handler: totals[i] += session[i] (100); bmstats.dat "wb": fwrite(totals, 0x190, 1, f), fclose.
// bmstats.txt "wt": not opened -> EAX 0 (fopen's). fprintf "%s\n\n" msg 0x384, msg 0x389; for i < 19:
// sprintf(label, "%s:", msg 0x38e + i); fprintf("%-30s %13u %13u\n", label, totals[i], session[i]); fclose:
// EAX = its. NOT idempotent (adds the session every call). label [ebp-0x6c]: 0x64 bytes (bigger here).
uint32_t stats_save_() {
    for (int32_t i = 0; i < (int32_t)FLOW_STATS_COUNT; i++)
        flow_stats_totals[i] = (int32_t)((uint32_t)flow_stats_totals[i] + (uint32_t)flow_stats_session[i]);
    uint32_t f = watcall(game::fopen_addr, u(flow_stats_dat_name), 0x45809c);   // "wb"
    if (f != 0) {
        watcall(game::fwrite_addr, u(flow_stats_totals), 0x190, 1, f);
        watcall(game::fclose_addr, f);
    }
    f = watcall(game::fopen_addr, u(flow_stats_txt_name), 0x45809f);            // "wt"
    if (f == 0) return f;
    const uint32_t heads[2] = {FLOW_MSG_STATS_1, FLOW_MSG_STATS_2};
    for (int32_t k = 0; k < 2; k++) {
        const uint32_t s = msg_(heads[k]);
        const uint32_t args[3] = {f, 0x4580a2, s};                              // "%s\n\n"
        cdecl_call(game::fprintf_addr, 3, args);
    }
    char label[0x100];
    for (int32_t i = 0; i < (int32_t)FLOW_STATS_PRINTED; i++) {
        const uint32_t s = msg_(FLOW_MSG_STATS_LABELS + (uint32_t)i);
        const uint32_t sa[3] = {u(label), 0x4580a7, s};                         // "%s:"
        cdecl_call(game::sprintf_addr, 3, sa);
        const uint32_t fa[5] = {f, 0x4580ab, u(label), (uint32_t)flow_stats_totals[i],   // "%-30s %13u %13u\n"
                                (uint32_t)flow_stats_session[i]};
        cdecl_call(game::fprintf_addr, 5, fa);
    }
    return watcall(game::fclose_addr, f);
}

// ---- stats_init 0x402150 -------------------------------------------------------------------------------------
// bmstats.dat "rb": fread(totals, 0x190, 1, f), fclose (a short file leaves the rest). misc_register_deinit
// (stats_save): EAX = its. NO_SHADOW (registers an exit handler).
uint32_t stats_init_() {
    const uint32_t f = watcall(game::fopen_addr, u(flow_stats_dat_name), 0x4580bc);   // "rb"
    if (f != 0) {
        watcall(game::fread_addr, u(flow_stats_totals), 0x190, 1, f);
        watcall(game::fclose_addr, f);
    }
    return watcall(game::misc_register_deinit_addr, game::stats_save_addr);
}

// ---- roulette_shutdown 0x40334e: nothing; EAX = the entry EAX. -------------------------------------------------
// ---- roulette_init 0x403363: misc_register_deinit(roulette_shutdown); EAX = its. NO_SHADOW (registers). --------
uint32_t roulette_init_() { return watcall(game::misc_register_deinit_addr, game::roulette_shutdown_addr); }

// ---- roulette_get_result 0x403a9c: EAX = roulette_result. ------------------------------------------------------
// ---- arena_set_paused 0x42a16f: arena_paused = v; EAX = v. -----------------------------------------------------

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(campaign_end) { return campaign_end_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(campaign_next_stage) { return campaign_next_stage_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(campaign_start_stage) { return campaign_start_stage_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(campaign_choose) { return campaign_choose_(a.ecx); }
ADAPTER(campaign_check_stage_end) { return campaign_check_stage_end_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(campaign_reset_clear_timer) { return campaign_reset_clear_timer_(a.eax); }
ADAPTER(stats_save) { (void)a; return stats_save_(); }
ADAPTER(stats_init) { (void)a; return stats_init_(); }
ADAPTER(roulette_shutdown) { return a.eax; }
ADAPTER(roulette_init) { (void)a; return roulette_init_(); }
ADAPTER(roulette_get_result) { (void)a; return (uint32_t)flow_roulette_result; }
ADAPTER(arena_set_paused) { flow_arena_paused = (int32_t)a.eax; return a.eax; }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// NO_SHADOW: campaign_next_stage / campaign_choose (modal message / list boxes), campaign_check_stage_end
// (aliens_update_all -> you_kill sounds), stats_init / roulette_init (register exit handlers). stats_save's file
// I/O goes through the game's C library and is replayed in shadow checks (as options_save_ini).
PORT_FN(campaign_end, campaign_end_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(campaign_next_stage, campaign_next_stage_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(campaign_start_stage, campaign_start_stage_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(campaign_choose, campaign_choose_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(campaign_check_stage_end, campaign_check_stage_end_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(campaign_reset_clear_timer, campaign_reset_clear_timer_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(stats_save, stats_save_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(stats_init, stats_init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(roulette_shutdown, roulette_shutdown_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(roulette_init, roulette_init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(roulette_get_result, roulette_get_result_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(arena_set_paused, arena_set_paused_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
