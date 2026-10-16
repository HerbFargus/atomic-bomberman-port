// bmport -- rewrites from the match flow (see flow_lib.h): the gold-man roulette wheel (roulette_run), the game's
// one-off init (game_init_timing, misnamed), the round setup with its network waits (match_start) and the match
// loop with its results screens (arena_play).
//
// All four are modal or one-off (sounds, input waits, exit handlers, net sends): PORT_NO_SHADOW, checked by
// session replay. So they follow the disassembly register by register: `Regs` below carries EAX (whatever the
// last callee or instruction left) and EDX / EBX / ECX (kept by every Watcom callee, changed only where the
// original sets them), and every call hands all four on, so a callee that reads a leftover gets the original's.
// roulette_slot_x / roulette_slot_y are x87 (NASM path): called through their original addresses, slot_y first.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "flow_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline int32_t mul_(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }
inline uint32_t col_(uint32_t addr) { return G(uint8_t, addr); }   // a colour byte, zero-extended (xor; mov al)

struct Regs {
    uint32_t eax, edx, ebx, ecx;
    uint32_t call(uint32_t fn) { return eax = watcall(fn, eax, edx, ebx, ecx); }
    uint32_t call_s(uint32_t fn, int n, const uint32_t* s) { return eax = watcall_stack(fn, n, s, eax, edx, ebx, ecx); }
    uint32_t vget(uint32_t n) { eax = n; return call(game::value_get_addr); }
    // mov edx, eax; sar edx, 0x1f; idiv d: EAX = quotient, EDX = remainder (0 or INT_MIN / -1 faults, as idiv)
    void idiv(int32_t d) {
        const int32_t n = (int32_t)eax;
        eax = (uint32_t)(n / d);
        edx = (uint32_t)(n % d);
    }
    // sprintf (cdecl; it keeps EBX / ECX / EDX)
    uint32_t sprintf_(int n, const uint32_t* args) { return eax = cdecl_call(game::sprintf_addr, n, args); }
};

// ---- roulette_run 0x4034bc ----------------------------------------------------------------------------------------
// The winner's wheel (menu_player_setup, local games): 5 rands of setup, then a modal loop -- per pass the pointer
// and the icon ring step max(spin, 6) positions (pointer +dir, ring -dir, wrapping at N = value 0x3ec * 6; every
// v = N / 6 is a slot boundary: the pointer ticks there in ANY state, and once stopping (state 1) each boundary
// counts the spin down). Both stopped: the result (once) and its sound, state 2 (every pass). Enter / Space:
// spinning -> stopping; stopped -> leave. ESC: goldman_winner = -1, game_state 2, leave. F1: help (a client buzzes).
// Not playing (no gold man or no winner): EAX = the entry EAX. Else EAX = the last tunes_play(click)'s.
// N and v are re-read (value_get) at every use, as the original.
uint32_t roulette_run_(const WatcomArgs& a) {
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    flow_roulette_state& s = flow_roulette;
    if (you_opt_goldman == 0 || flow_goldman_winner == -1) return r.eax;
    s.result = -1;
    r.call(game::rand_addr);
    r.edx = r.eax;
    r.ebx = 2;
    r.idiv(2);
    r.edx = r.edx + r.edx - 1;                       // add edx, edx; dec edx
    s.dir = (int32_t)r.edx;
    s.state = FLOW_ROULETTE_SPINNING;
    r.vget(FLOW_VAL_WHEEL_SLOT);
    r.ebx = (uint32_t)mul_((int32_t)r.eax, 6);
    r.call(game::rand_addr);
    r.edx = r.eax;
    r.idiv((int32_t)r.ebx);
    s.icons_pos = (int32_t)r.edx;
    r.vget(FLOW_VAL_WHEEL_SLOT);
    r.ebx = (uint32_t)mul_((int32_t)r.eax, 6);
    r.call(game::rand_addr);
    r.edx = r.eax;
    r.idiv((int32_t)r.ebx);
    s.ptr_pos = (int32_t)r.edx;
    r.call(game::rand_addr);
    r.edx = r.eax;
    r.ebx = 0x14;
    r.idiv(0x14);
    r.edx += 0x14;
    s.icons_spin = (int32_t)r.edx;
    r.call(game::rand_addr);
    r.edx = r.eax;
    r.ebx = 0x14;
    r.idiv(0x14);
    r.eax = (uint32_t)s.icons_spin;
    r.edx += r.eax;
    s.ptr_spin = (int32_t)r.edx;
    r.call(game::graf_target_background_addr);
    r.eax = 0x45811c;                                // "roulette.plt"
    r.call(game::misc_data_path_addr);
    r.call(game::graf_load_to_target_addr);
    r.call(game::graf_target_window_addr);
    r.call(game::graf_restore_background_addr);
    r.call(game::graf_present_addr);
    r.call(game::menu_flush_input_addr);
    int32_t done = 0;
    do {
        r.call(game::graf_restore_background_addr);
        r.call(game::joy_poll_addr);
        // the pointer
        if (s.ptr_spin > 0) {
            const int32_t steps = s.ptr_spin > 6 ? s.ptr_spin : 6;
            for (int32_t k = 0; r.eax = (uint32_t)k, k < steps; k++) {
                r.eax = (uint32_t)s.dir;
                s.ptr_pos = (int32_t)((uint32_t)s.ptr_pos + r.eax);
                if (s.ptr_pos < 0) {
                    r.vget(FLOW_VAL_WHEEL_SLOT);
                    r.eax = (uint32_t)mul_((int32_t)r.eax, 6);
                    s.ptr_pos = (int32_t)((uint32_t)s.ptr_pos + r.eax);
                }
                r.vget(FLOW_VAL_WHEEL_SLOT);
                r.eax = (uint32_t)mul_((int32_t)r.eax, 6);
                if (!((int32_t)r.eax > s.ptr_pos)) {
                    r.vget(FLOW_VAL_WHEEL_SLOT);
                    r.eax = (uint32_t)mul_((int32_t)r.eax, 6);
                    s.ptr_pos = (int32_t)((uint32_t)s.ptr_pos - r.eax);
                }
                r.vget(FLOW_VAL_WHEEL_SLOT);
                r.edx = (uint32_t)mul_((int32_t)r.eax, 6);
                r.ebx = 6;
                r.eax = r.edx;
                r.idiv(6);
                r.ebx = r.eax;
                r.eax = (uint32_t)s.ptr_pos;
                r.idiv((int32_t)r.ebx);
                if (r.edx == 0) {
                    r.eax = FLOW_SND_ROULETTE_TICK;
                    r.call(game::tunes_play_addr);
                    if (s.state == FLOW_ROULETTE_STOPPING && --s.ptr_spin == 0) break;
                }
            }
        }
        // the icon ring (no sound)
        if (s.icons_spin > 0) {
            const int32_t steps = s.icons_spin > 6 ? s.icons_spin : 6;
            for (int32_t k = 0; r.eax = (uint32_t)k, k < steps; k++) {
                r.eax = (uint32_t)s.dir;
                s.icons_pos = (int32_t)((uint32_t)s.icons_pos - r.eax);
                if (s.icons_pos < 0) {
                    r.vget(FLOW_VAL_WHEEL_SLOT);
                    r.eax = (uint32_t)mul_((int32_t)r.eax, 6);
                    s.icons_pos = (int32_t)((uint32_t)s.icons_pos + r.eax);
                }
                r.vget(FLOW_VAL_WHEEL_SLOT);
                r.eax = (uint32_t)mul_((int32_t)r.eax, 6);
                if (!((int32_t)r.eax > s.icons_pos)) {
                    r.vget(FLOW_VAL_WHEEL_SLOT);
                    r.eax = (uint32_t)mul_((int32_t)r.eax, 6);
                    s.icons_pos = (int32_t)((uint32_t)s.icons_pos - r.eax);
                }
                r.vget(FLOW_VAL_WHEEL_SLOT);
                r.edx = (uint32_t)mul_((int32_t)r.eax, 6);
                r.ebx = 6;
                r.eax = r.edx;
                r.idiv(6);
                r.ebx = r.eax;
                r.eax = (uint32_t)s.icons_pos;
                r.idiv((int32_t)r.ebx);
                if (r.edx == 0 && s.state == FLOW_ROULETTE_STOPPING && --s.icons_spin == 0) break;
            }
        }
        // the six icons, from icons_pos one slot apart
        r.eax = (uint32_t)s.icons_pos;
        int32_t p = (int32_t)r.eax;
        for (int32_t i = 0; i < FLOW_ROULETTE_SLOTS; r.eax = (uint32_t)i, i++) {
            r.eax = (uint32_t)i << 2;
            r.ebx = (uint32_t)flow_roulette_wheel[i];
            r.eax = (uint32_t)p;
            r.call(game::roulette_slot_y_addr);
            r.edx = r.eax;
            r.eax = (uint32_t)p;
            r.call(game::roulette_slot_x_addr);
            r.call(game::power_draw_icon_addr);
            r.vget(FLOW_VAL_WHEEL_SLOT);
            r.edx = (uint32_t)mul_((int32_t)r.eax, 6);
            r.ebx = 6;
            r.eax = r.edx;
            r.idiv(6);
            p = (int32_t)((uint32_t)p + r.eax);
            r.vget(FLOW_VAL_WHEEL_SLOT);
            r.eax = (uint32_t)mul_((int32_t)r.eax, 6);
            if (!((int32_t)r.eax > p)) {
                r.vget(FLOW_VAL_WHEEL_SLOT);
                r.eax = (uint32_t)mul_((int32_t)r.eax, 6);
                p = (int32_t)((uint32_t)p - r.eax);
            }
        }
        // the pointer ("ring")
        r.eax = 0x458129;                            // "ring"
        r.call(game::ani_find_sequence_addr);
        const uint32_t seq = r.eax;
        r.edx = 0;
        r.eax = seq;
        r.call(game::ani_seqno_to_frameno_addr);
        r.ebx = r.eax;
        r.eax = (uint32_t)s.ptr_pos;
        r.call(game::roulette_slot_y_addr);
        r.edx = r.eax;
        r.eax = (uint32_t)s.ptr_pos;
        r.call(game::roulette_slot_x_addr);
        r.call(game::graf_queue_frame_addr);
        // stopped: three lines of text at the centre
        if (s.state == FLOW_ROULETTE_STOPPED) {
            for (int line = 0; line < 3; line++) {
                const uint32_t args[2] = {col_(0x49d38f), col_(0x495390)};   // white, black
                r.eax = args[1];
                r.eax = args[0];
                r.vget(FLOW_VAL_WHEEL_CY);
                r.ecx = line == 0 ? r.eax - 0x14 : line == 1 ? r.eax : r.eax + 0x14;
                r.vget(FLOW_VAL_WHEEL_CX);
                r.ebx = r.eax;
                r.eax = line == 0 ? (uint32_t)FLOW_MSG_ROULETTE_1
                      : line == 1 ? (uint32_t)s.result + FLOW_MSG_POWER_NAMES : (uint32_t)FLOW_MSG_ROULETTE_2;
                r.call(game::misc_get_message_addr);
                r.edx = r.eax;
                r.eax = (uint32_t)flow_main_window;
                r.call_s(game::graf_print_centered_v_addr, 2, args);
            }
        }
        r.call(game::misc_draw_help_hint_addr);
        r.call(game::graf_present_addr);
        if (s.icons_spin == 0 && s.ptr_spin == 0) {
            if (s.result == -1) {
                r.eax = (uint32_t)s.ptr_pos;
                int32_t d = (int32_t)r.eax;
                r.eax = (uint32_t)d;
                if (d < s.icons_pos) {
                    r.vget(FLOW_VAL_WHEEL_SLOT);
                    r.eax = (uint32_t)mul_((int32_t)r.eax, 6);
                    d = (int32_t)((uint32_t)d + r.eax);
                }
                r.vget(FLOW_VAL_WHEEL_SLOT);
                r.edx = (uint32_t)mul_((int32_t)r.eax, 6);
                r.ebx = 6;
                r.eax = r.edx;
                r.idiv(6);
                r.ebx = r.eax;
                r.edx = (uint32_t)d - (uint32_t)s.icons_pos;
                r.eax = r.edx;
                r.idiv((int32_t)r.ebx);
                r.eax <<= 2;
                r.eax = G(uint32_t, 0x45b7bc + r.eax);   // flow_roulette_wheel[], index unchecked
                s.result = (int32_t)r.eax;
                r.eax = s.result == 13 ? FLOW_SND_ROULETTE_CLOG : FLOW_SND_ROULETTE_WIN;
                r.call(game::tunes_play_addr);
            }
            s.state = FLOW_ROULETTE_STOPPED;
        }
        r.call(game::menu_get_key_addr);
        const int32_t key = (int32_t)r.eax;
        if (key != FLOW_KEY_NONE && key != FLOW_KEY_CLICK) {
            r.eax = FLOW_SND_CLICK;
            r.call(game::tunes_play_addr);
        }
        if (key == FLOW_KEY_ENTER || key == FLOW_KEY_SPACE) {
            if (s.state == FLOW_ROULETTE_SPINNING) s.state = FLOW_ROULETTE_STOPPING;
            if (s.state == FLOW_ROULETTE_STOPPED) done = 1;
        } else if (key == FLOW_KEY_ESC) {
            flow_goldman_winner = -1;
            flow_game_state = FLOW_STATE_QUIT;
            done = 1;
        } else if (key == FLOW_KEY_F1) {
            r.call(game::net1_get_mode_addr);
            if (r.eax == 1) {
                r.eax = FLOW_SND_BUZZ;
                r.call(game::tunes_play_addr);
            } else {
                r.call(game::misc_show_help_addr);
            }
        }
    } while (done == 0);
    return r.eax;
}

// ---- game_init_timing 0x41095a ------------------------------------------------------------------------------------
// MISNAMED: the game's one-off init. srand(time()) (wall clock), the window title, the focus callback
// (match_net_abort), the debug system, three cfg strings, every module's init in order, srand(time()) AGAIN (the
// seed that counts), the options from VALUELST (options_init then overrides them from options.ini), a debug line,
// ms_per_frame = 1000 / value 0x1e (0 faults, as idiv), no gold man, stats_init. EAX = stats_init's.
uint32_t game_init_timing_(const WatcomArgs& a) {
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    uint32_t t1 = 0, t2 = 0;                         // [ebp-0xc], [ebp-8]: written by time()
    r.eax = u(&t1);
    r.call(game::time_addr);
    r.eax = t1;
    r.call(game::srand_addr);
    r.eax = 0x458e34;                                // "Atomic Bomberman"
    r.call(game::gnw_win_set_minimized_title_addr);
    r.eax = game::match_net_abort_addr;
    r.call(game::gnw_set_focus_func_addr);
    r.ecx = 0;
    r.ebx = 0x458e45;                                // ""
    r.edx = 0;
    r.eax = 0;
    r.call(game::gnw_db_init_addr);
    r.edx = 0x4649a0;
    r.eax = 0x458e46;                                // "hdhome"
    r.call(game::cfg_get_info_addr);
    r.edx = 0x464a80;
    r.eax = 0x458e4d;                                // "cdhome"
    r.call(game::cfg_get_info_addr);
    r.edx = 0x464a04;
    r.eax = 0x458e54;                                // "debug"
    r.call(game::cfg_get_info_addr);
    static const uint32_t inits[] = {
        game::misc_debug_init_addr, game::misc_init_addr, game::graf_init_addr, game::options_first_run_addr,
        game::joy_initonce_addr, game::ani_load_all_addr, game::tunes_init_addr, game::you_init_addr,
        game::ai_init_addr, game::map_init_addr, game::bombs_init_addr, game::power_init_addr,
        game::extra_init_addr, game::flame_init_addr, game::scheme_init_addr, game::roulette_init_addr,
        game::clock_init_addr, game::net1_init_addr, game::editor_init_addr, game::aliens_init_addr,
        game::campaign_init_addr,
    };
    for (uint32_t fn : inits) r.call(fn);
    r.eax = u(&t2);
    r.call(game::time_addr);
    r.eax = t2;
    r.call(game::srand_addr);
    bomb_opt_diseases_destroyable = (int32_t)r.vget(FLOW_VAL_DISEASES_DESTROYABLE);
    flow_unused_v79 = (int32_t)r.vget(FLOW_VAL_UNUSED_79);
    you_cure_flag = (int32_t)r.vget(FLOW_VAL_CURE_FLAG);
    you_disease_copy = (int32_t)r.vget(FLOW_VAL_DISEASE_COPY);
    you_cure_chance = (int32_t)r.vget(FLOW_VAL_CURE_CHANCE);
    int32_t odds;                                    // [ebp-4]
    if ((int32_t)r.vget(FLOW_VAL_CURE_ODDS) > 1) odds = (int32_t)r.vget(FLOW_VAL_CURE_ODDS);
    else odds = 1;
    r.eax = (uint32_t)odds;
    you_cure_odds = odds;
    flow_opt_enclosement_depth = (int32_t)r.vget(FLOW_VAL_ENCLOSE_DEPTH);
    bomb_opt_conveyor_speed = 1;
    flow_opt_stomped_detonate = (int32_t)r.vget(FLOW_VAL_STOMPED_DETONATE);
    flow_opt_random_start = (int32_t)r.vget(FLOW_VAL_RANDOM_START);
    flow_opt_num_to_win = (int32_t)r.vget(FLOW_VAL_NUM_TO_WIN);
    you_opt_assign_keyboards = (int32_t)r.vget(FLOW_VAL_ASSIGN_KEYBOARDS);
    world_opt_playtime = (int32_t)r.vget(FLOW_VAL_PLAYTIME);
    r.call(game::options_init_addr);
    {
        // gnw_debug_print("sizeof(OBJ) = %u\n", 0x98): cdecl; it keeps EBX / EDX. ECX: kept unless the installed
        // print hook changes it (assumed kept).
        r.eax = 0x458e5a;
        const uint32_t args[2] = {0x458e5a, 0x98};
        r.eax = cdecl_call(game::gnw_debug_print_addr, 2, args);
    }
    r.vget(FLOW_VAL_NOMINAL_FPS);
    r.ebx = r.eax;
    r.eax = 1000;
    r.edx = 0;
    r.idiv((int32_t)r.ebx);
    world_ms_per_frame = (int32_t)r.eax;
    flow_goldman_winner = -1;
    return r.call(game::stats_init_addr);
}

// ---- match_start 0x410b6e -----------------------------------------------------------------------------------------
// The round setup: pause; campaign_next_stage (campaign over -> return its EAX); the field (a client waits for the
// host's -- ESC there returns with EAX 0x1b, still paused, mouse shown; else opt_levelno or up to 200 rolls over
// the allowed fields; a host then waits 1 s and sends it); the round reset (map, field bitmap, bombs, flames,
// powers, players, extras, the campaign stage); a client's ESC in there -> mouse hidden, return. The host's
// wait for all clients ready (time() progress bar) / the client's ready-go handshake (ESC sets game_state 2 and
// carries on, as the original); the music and the clock. Leaves the arena PAUSED. EAX = gnw_mouse_hide's.
uint32_t match_start_(const WatcomArgs& a) {
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    char text[0x64];                                 // [ebp-0x74]
    r.eax = 1;
    r.call(game::arena_set_paused_addr);
    r.call(game::campaign_next_stage_addr);
    if (flow_game_state == FLOW_STATE_CAMPAIGN_DONE) return r.eax;
    r.call(game::net1_get_mode_addr);
    if (r.eax == 1) {
        // a client: the host sends the field
        world_current_field = 0xffffffff;
        r.call(game::menu_flush_input_addr);
        while (world_current_field == 0xffffffff) {
            r.call(game::net1_service_addr);
            r.call(game::menu_get_key_addr);
            if ((int32_t)r.eax == FLOW_KEY_ESC) {
                flow_goldman_winner = -1;
                flow_game_state = FLOW_STATE_QUIT;
                return r.eax;
            }
        }
    } else {
        if (flow_opt_levelno >= 0) {
            r.eax = (uint32_t)flow_opt_levelno;
            world_current_field = r.eax;
        } else {
            for (int32_t i = 0;;) {
                int32_t n;                           // [ebp-0xc]
                if ((int32_t)r.vget(FLOW_VAL_FIELD_COUNT) > 1) n = (int32_t)r.vget(FLOW_VAL_FIELD_COUNT);
                else n = 1;
                r.call(game::rand_addr);
                r.edx = r.eax;
                r.idiv(n);
                world_current_field = r.edx;
                r.eax = world_current_field + FLOW_VAL_FIELD_ALLOWED;
                r.call(game::value_get_addr);
                if (r.eax != 0) break;
                r.eax = (uint32_t)i;
                i++;
                if (!(i < (int32_t)FLOW_FIELD_TRIES)) break;
            }
        }
        r.call(game::net1_get_mode_addr);
        if (r.eax == 2) {
            for (int32_t j = 0; j < 10; r.eax = (uint32_t)j, j++) {
                r.eax = FLOW_HOST_WAIT_DELAY;
                r.call(game::misc_delay_addr);
                r.call(game::net1_service_addr);
            }
            r.call(game::net1_send_level_addr);
        }
    }
    r.call(game::net1_get_mode_addr);
    if (r.eax == 0) r.call(game::tunes_reload_list_3_addr);
    flow_stats_rounds = (int32_t)((uint32_t)flow_stats_rounds + 1);
    r.call(game::net1_clear_ready_addr);
    r.call(game::graf_target_background_addr);
    r.call(game::map_generate_addr);
    {
        const uint32_t args[3] = {u(text), 0x458e6c, world_current_field};   // "field%u.plt"
        r.sprintf_(3, args);
    }
    r.eax = u(text);
    r.call(game::misc_data_path_addr);
    r.call(game::graf_load_field_bitmap_addr);
    r.call(game::map_draw_all_addr);
    r.call(game::graf_target_window_addr);
    r.call(game::graf_restore_background_addr);
    r.call(game::graf_present_addr);
    r.call(game::bombs_reset_addr);
    r.call(game::flame_clear_addr);
    r.call(game::power_clear_addr);
    r.call(game::you_reset_round_addr);
    r.call(game::power_distribute_addr);
    r.call(game::extra_setup_level_addr);
    r.call(game::campaign_start_stage_addr);
    flow_hurry_played = 0;
    if (flow_game_state != FLOW_STATE_PLAYING) return r.call(game::gnw_mouse_hide_addr);
    r.call(game::net1_get_mode_addr);
    if (r.eax == 2) {
        // the host: wait for every client's ready (progress = elapsed seconds * 8, at most 99)
        r.eax = FLOW_MSG_WAITING_CLIENTS;
        r.call(game::misc_get_message_addr);
        r.call(game::misc_progress_title_addr);
        uint32_t t0 = 0, t = 0;                      // [ebp-0x80], [ebp-0x7c]: written by time()
        r.eax = u(&t0);
        r.call(game::time_addr);
        for (;;) {
            r.eax = u(&t);
            r.call(game::time_addr);
            int32_t pct = (int32_t)((t - t0) << 3);
            if (pct > 0x63) pct = 0x63;
            r.eax = (uint32_t)pct;
            r.call(game::misc_progress_addr);
            r.call(game::net1_service_addr);
            r.eax = FLOW_HOST_WAIT_DELAY;
            r.call(game::misc_delay_addr);
            r.call(game::gnw_get_input_addr);
            const int32_t key = (int32_t)r.eax;
            if (key != FLOW_KEY_NONE && key != FLOW_KEY_CLICK) {
                r.eax = FLOW_SND_CLICK;
                r.call(game::tunes_play_addr);
            }
            if (key == FLOW_KEY_ESC) {
                flow_goldman_winner = -1;
                flow_game_state = FLOW_STATE_QUIT;
                break;
            }
            r.call(game::net1_all_clients_ready_addr);
            if (r.eax != 0) break;
        }
        r.eax = 100;
        r.call(game::misc_progress_addr);
        r.call(game::net1_send_go_addr);
        r.call(game::net1_service_addr);
        r.call(game::extra_clear_loaded_addr);
    }
    r.call(game::net1_get_mode_addr);
    if (r.eax == 1) {
        // a client: ready until the host's go
        r.call(game::net1_clear_go_addr);
        r.eax = FLOW_CLIENT_GO_DELAY;
        r.call(game::misc_delay_addr);
        for (;;) {
            r.call(game::net1_service_addr);
            r.call(game::net1_send_ready_addr);
            r.call(game::net1_service_addr);
            r.eax = FLOW_HOST_WAIT_DELAY;
            r.call(game::misc_delay_addr);
            r.call(game::gnw_get_input_addr);
            const int32_t key = (int32_t)r.eax;
            if (key != FLOW_KEY_NONE && key != FLOW_KEY_CLICK) {
                r.eax = FLOW_SND_CLICK;
                r.call(game::tunes_play_addr);
            }
            if (key == FLOW_KEY_ESC) {
                flow_goldman_winner = -1;
                flow_game_state = FLOW_STATE_QUIT;
                break;
            }
            r.call(game::net1_get_go_addr);
            if (r.eax != 0) break;
        }
    }
    // also after an ESC above: no game_state test here
    if (flow_opt_disable_music != 0) r.call(game::tunes_stop_music_addr);
    else r.call(game::tunes_play_wave_tune_addr);
    r.eax = (uint32_t)world_opt_playtime;
    r.call(game::clock_set_limit_addr);
    r.call(game::clock_reset_addr);
    r.call(game::clock_start_addr);
    return r.call(game::gnw_mouse_hide_addr);
}

// ---- arena_play's results / draw wait (inline twice in the original) ----------------------------------------------
// t0 = now; flush; loop { net1_service; key (click unless none); a client whose host is gone -> (results wait:
// match_server_bailed) ESC; no humans or Alt-W -> after 6 s (unsigned) Enter. SIGNED keys: ESC -> game_state 2,
// leave; click (-2) / Enter / Space -> a client buzzes, else after the start delay -> ADVANCE; the host's
// advance key -> ADVANCE. ADVANCE: sound, leave, a host sends the key on. }
void results_wait_(Regs& r, int32_t advance_key, bool bail) {
    r.call(game::gnw_get_time_addr);
    uint32_t t0 = r.eax;                             // [ebp-0x14]
    int32_t done = 0;                                // [ebp-0x24]
    r.call(game::menu_flush_input_addr);
    do {
        r.call(game::net1_service_addr);
        r.call(game::menu_get_key_addr);
        int32_t key = (int32_t)r.eax;                // [ebp-0x1c]
        if (key != FLOW_KEY_NONE && key != FLOW_KEY_CLICK) {
            r.eax = FLOW_SND_CLICK;
            r.call(game::tunes_play_addr);
        }
        r.call(game::net1_get_mode_addr);
        if (r.eax == 1) {
            r.call(game::net1_get_host_node_addr);
            if (r.eax == 0) {
                if (bail) r.call(game::match_server_bailed_addr);
                key = FLOW_KEY_ESC;
            }
        }
        r.call(game::you_no_humans_addr);
        if (r.eax != 0 || flow_auto_continue != 0) {
            r.call(game::gnw_get_time_addr);
            r.edx = t0 + FLOW_AUTO_CONTINUE_MS;
            if (r.eax > r.edx) key = FLOW_KEY_ENTER;
        }
        bool advance = false;
        if (key == FLOW_KEY_ESC) {
            flow_game_state = FLOW_STATE_QUIT;
            done = 1;
        } else if (key == FLOW_KEY_CLICK || key == FLOW_KEY_ENTER || key == FLOW_KEY_SPACE) {
            r.call(game::net1_get_mode_addr);
            if (r.eax == 1) {
                r.eax = FLOW_SND_BUZZ;
                r.call(game::tunes_play_addr);
            } else {
                r.call(game::gnw_get_time_addr);
                const uint32_t now = r.eax;          // [ebp-0x10]
                r.eax = now;
                if (now < t0) {
                    r.eax = now;
                    t0 = now;
                }
                r.call(game::misc_net_start_delay_addr);
                r.eax = r.eax * 1000 + t0;
                if (!(r.eax >= now)) advance = true;
            }
        } else if (key == advance_key) {
            advance = true;
        }
        if (advance) {
            r.eax = FLOW_SND_ADVANCE;
            r.call(game::tunes_play_addr);
            done = 1;
            r.call(game::net1_get_mode_addr);
            if (r.eax == 2) {
                r.eax = (uint32_t)advance_key;
                r.call(game::net1_send_key_addr);
                r.call(game::net1_service_addr);
            }
        }
    } while (done == 0);
}

// graf_print(main_window, text, ebx w, ecx x; y, colour, background) with the registers as the original sets them
uint32_t print_(Regs& r, const char* text, uint32_t y, uint32_t colour, uint32_t back) {
    const uint32_t args[3] = {y, colour, back};
    r.edx = u(text);
    r.eax = (uint32_t)flow_main_window;
    return r.call_s(game::graf_print_addr, 3, args);
}

// ---- arena_play 0x42a3f6 ------------------------------------------------------------------------------------------
// The match loop. Setup (no campaign, paused, 100 net services, music, menu_player_setup -- game_state != 0 ->
// return its EAX); first round (match_start, the arena_frame ticker, unpause, frame_last_time, no Alt-W). Per pass
// (one gnw_get_input = one arena frame): the keys (UNSIGNED; ESC / Enter quit only in demo mode, Ctrl-Q quits,
// F1 help, F10 round abort (+ stage skip with KWD), Alt-W auto-continue, debug keys); one alive -> clock_stop;
// a campaign: a stage result -> (failed: message box) match_start; else a round over (abort, <= 1 human, time
// up): demo -> EXIT2; draw splash + wait; the results screen (title + award unless aborted, one line per player /
// per team's first player, the LAST qualifying winner); the winner (gold man, sound, text) or "need N" + wait;
// victory splash -> game_state 1, or too few players -> game_state 2, or the next round. Loop while game_state
// is 0; then send the match state and 10 x { service, 100 ms }; EXIT2: remap window, clock, ticker off.
// EAX = gnw_remove_ticker's.
uint32_t arena_play_(const WatcomArgs& a) {
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    char name[0x64];                                 // [ebp-0x88]
    char text[0x64];                                 // [ebp-0xf4]
    uint32_t ctl_team = 0, ctl = 0;                  // [ebp-0xf8], [ebp-0xfc]: you_get_control writes them (i < 10)
    flow_campaign_active = 0;
    r.eax = 1;
    r.call(game::arena_set_paused_addr);
    for (int32_t i = 0; i < (int32_t)FLOW_NET_SERVICE_START; r.eax = (uint32_t)i, i++) r.call(game::net1_service_addr);
    r.eax = FLOW_MUSIC_SETUP;
    r.call(game::tunes_play_music_addr);
    r.call(game::menu_player_setup_addr);
    if (flow_game_state != FLOW_STATE_PLAYING) return r.eax;
    r.call(game::match_start_addr);
    r.eax = game::arena_frame_addr;
    r.call(game::gnw_add_ticker_addr);
    r.eax = 0;
    r.call(game::arena_set_paused_addr);
    r.call(game::gnw_get_time_addr);
    world_frame_last_time = r.eax;
    flow_auto_continue = 0;
    bool demo_exit = false;
    do {
        flow_round_aborted = 0;
        r.call(game::gnw_get_input_addr);
        const uint32_t key = r.eax;                  // [ebp-0x1c] (unsigned compares)
        if (key == FLOW_KEY_ESC || key == FLOW_KEY_ENTER) {
            if (you_demo_mode != 0) {
                flow_goldman_winner = -1;
                flow_game_state = FLOW_STATE_QUIT;
            }
        } else if (key == FLOW_KEY_CTRL_Q) {
            flow_goldman_winner = -1;
            flow_game_state = FLOW_STATE_QUIT;
        } else if (key == FLOW_KEY_F1) {
            r.call(game::net1_get_mode_addr);
            if (r.eax == 0) {
                r.eax = 1;
                r.call(game::arena_set_paused_addr);
                r.call(game::misc_show_help_addr);
                r.eax = 0;
                r.call(game::arena_set_paused_addr);
            }
        } else if (key == FLOW_KEY_F10) {
            r.call(game::misc_get_kwd_addr);
            if (r.eax != 0 && flow_campaign_active != 0) campaign_stage_result = FLOW_STAGE_CLEARED;
            r.call(game::net1_get_mode_addr);
            if (r.eax != 1) {
                flow_round_aborted = 1;
                r.eax = (uint32_t)flow_round_aborted;
                r.call(game::net1_send_round_abort_addr);
                r.call(game::net1_service_addr);
            }
        } else if (key == FLOW_KEY_ALT_W) {
            flow_auto_continue = 1;
        } else if (key == FLOW_KEY_CTRL_D) {
            r.call(game::misc_debug_reset_addr);
        } else if (key == FLOW_KEY_CTRL_A) {
            r.call(game::misc_get_kwd_addr);
            if (r.eax != 0) r.call(game::debug_list_anims_addr);
        } else if (key == FLOW_KEY_CTRL_R) {
            r.call(game::misc_get_kwd_addr);
            if (r.eax != 0) r.call(game::graf_remap_window_toggle_addr);
        } else if (key == FLOW_KEY_ALT_N) {
            r.call(game::net1_write_netstats_addr);
        } else if (key == FLOW_KEY_ALT_D) {
            r.call(game::misc_show_info_addr);
        }
        r.call(game::you_get_alive_count_addr);
        if ((int32_t)r.eax <= 1) r.call(game::clock_stop_addr);
        // a campaign: only the stage result ends a round
        if (flow_campaign_active != 0) {
            if (campaign_stage_result != FLOW_STAGE_RUNNING) {
                r.eax = 1;
                r.call(game::arena_set_paused_addr);
                if (campaign_stage_result == FLOW_STAGE_FAILED) {
                    r.ecx = col_(0x49d38f);          // white
                    r.ebx = col_(0x49a390);          // red
                    r.eax = FLOW_MSG_STAGE_FAILED_2;
                    r.call(game::misc_get_message_addr);
                    r.edx = r.eax;
                    r.eax = FLOW_MSG_STAGE_FAILED_1;
                    r.call(game::misc_get_message_addr);
                    r.call(game::misc_message_box_addr);
                }
                r.call(game::match_start_addr);
                r.eax = 0;
                r.call(game::arena_set_paused_addr);
            }
            continue;
        }
        // round over?
        if (flow_round_aborted == 0) {
            r.call(game::you_get_alive_humans_addr);
            if ((int32_t)r.eax > 1) {
                r.call(game::clock_expired_addr);
                if (r.eax == 0) continue;
            }
        }
        if (you_demo_mode != 0) {
            demo_exit = true;
            break;
        }
        r.eax = FLOW_MUSIC_ROUND_END;
        r.call(game::tunes_play_music_addr);
        r.eax = 1;
        r.call(game::arena_set_paused_addr);
        r.edx = 0x45a8ea;                            // "Error..."
        r.eax = u(name);
        r.call(game::strcpy_addr);
        r.eax = u(name);
        r.call(game::you_find_winner_addr);
        if ((int32_t)r.eax == -1) {
            // a draw
            r.edx = 0;
            r.eax = 0x45a8f3;                        // "draw"
            r.call(game::menu_show_splash_addr);
            r.eax = FLOW_STREAM_DRAW;
            r.call(game::tunes_play_stream_random_addr);
            results_wait_(r, FLOW_KEY_NET_ADVANCE_DRAW, false);
            r.call(game::graf_clear_target_addr);
            r.call(game::graf_present_addr);
            r.call(game::graf_restore_palette_addr);
        }
        if (flow_game_state != FLOW_STATE_PLAYING) continue;
        // the results screen
        r.eax = 0x45a8f8;                            // "results.plt"
        r.call(game::misc_data_path_addr);
        r.call(game::graf_load_to_target_addr);
        int32_t win = -1;                            // [ebp-0x18]
        if (flow_round_aborted == 0) {
            r.eax = u(name);
            r.eax = FLOW_MSG_RESULTS_TITLE;
            r.call(game::misc_get_message_addr);
            {
                const uint32_t args[3] = {u(text), r.eax, u(name)};
                r.sprintf_(3, args);
            }
            const uint32_t black = col_(0x495390), white = col_(0x49d38f);
            r.eax = black;
            r.eax = white;
            const uint32_t y = r.vget(FLOW_VAL_RESULTS_TITLE_Y);
            r.ecx = r.vget(FLOW_VAL_RESULTS_TITLE_X);
            r.ebx = r.vget(FLOW_VAL_RESULTS_TITLE_W);
            print_(r, text, y, white, black);
            r.eax = 1;
            r.call(game::you_award_winner_addr);
        }
        int32_t count = 0;                           // [ebp-0xc]
        r.eax = 0;
        r.call(game::you_get_kills_addr);
        int32_t maxk = (int32_t)r.eax;               // [ebp-8]
        for (int32_t i = 0; i < 10; r.eax = (uint32_t)i, i++) {
            r.eax = (uint32_t)i;
            r.call(game::you_get_kills_addr);
            if ((int32_t)r.eax > maxk) {
                r.eax = (uint32_t)i;
                r.call(game::you_get_kills_addr);
                maxk = (int32_t)r.eax;
            }
        }
        int32_t ties = 0;                            // [ebp-4]
        for (int32_t i = 0; i < 10; r.eax = (uint32_t)i, i++) {
            r.eax = (uint32_t)i;
            r.call(game::you_get_kills_addr);
            if ((int32_t)r.eax == maxk) {
                r.eax = (uint32_t)ties;
                ties++;
            }
        }
        if (you_opt_team_play != 0) {
            // per team: its FIRST controlled player only
            for (int32_t t = 0; t < 2; r.eax = (uint32_t)t, t++) {
                for (int32_t i = 0; i < 10; r.eax = (uint32_t)i, i++) {
                    r.ebx = 0;
                    r.edx = u(&ctl_team);
                    r.eax = (uint32_t)i;
                    r.call(game::you_get_control_addr);
                    if (ctl_team == 0) continue;
                    r.eax = (uint32_t)i;
                    r.call(game::you_get_team_addr);
                    if (r.eax != (uint32_t)t) continue;
                    r.eax = (uint32_t)count;
                    count++;
                    r.eax = (uint32_t)i;
                    const uint32_t points = r.call(game::you_get_points_addr);
                    r.eax = (uint32_t)t + 1;
                    const uint32_t tn = r.eax;
                    r.eax = FLOW_MSG_TEAM_LINE;
                    r.call(game::misc_get_message_addr);
                    {
                        const uint32_t args[4] = {u(text), r.eax, tn, points};
                        r.sprintf_(4, args);
                    }
                    const uint32_t black = col_(0x495390);
                    r.eax = black;
                    r.eax = (uint32_t)t;
                    const uint32_t colour = r.call(game::misc_team_color_addr);
                    r.vget(FLOW_VAL_RESULTS_DY);
                    r.edx = (uint32_t)t;
                    r.edx = (uint32_t)mul_((int32_t)r.edx, (int32_t)r.eax);
                    r.vget(FLOW_VAL_RESULTS_Y);
                    r.eax += r.edx;
                    const uint32_t y = r.eax;
                    r.ecx = r.vget(FLOW_VAL_RESULTS_X);
                    r.vget(FLOW_VAL_RESULTS_W);
                    r.ebx = r.eax;
                    print_(r, text, y, colour, black);
                    r.eax = (uint32_t)i;
                    r.call(game::you_get_points_addr);
                    if ((int32_t)r.eax >= flow_opt_num_to_win) {
                        r.eax = (uint32_t)t;
                        win = t;
                    }
                    break;                           // next team
                }
            }
        } else {
            for (int32_t i = 0; i < 10; r.eax = (uint32_t)i, i++) {
                r.ebx = 0;
                r.edx = u(&ctl);
                r.eax = (uint32_t)i;
                r.call(game::you_get_control_addr);
                if (ctl == 0) continue;
                r.eax = (uint32_t)count;
                count++;
                r.eax = (uint32_t)i;
                const uint32_t kills = r.call(game::you_get_kills_addr);
                r.eax = (uint32_t)i;
                const uint32_t points = r.call(game::you_get_points_addr);
                r.eax = (uint32_t)i + 1;
                const uint32_t pn = r.eax;
                r.eax = FLOW_MSG_PLAYER_LINE;
                r.call(game::misc_get_message_addr);
                {
                    const uint32_t args[5] = {u(text), r.eax, pn, points, kills};
                    r.sprintf_(5, args);
                }
                r.eax = (uint32_t)i;
                const uint32_t back = r.call(game::graf_player_text_color_addr);
                r.eax = (uint32_t)i;
                const uint32_t colour = r.call(game::graf_player_color_addr);
                r.vget(FLOW_VAL_RESULTS_DY);
                r.edx = (uint32_t)i;
                r.edx = (uint32_t)mul_((int32_t)r.edx, (int32_t)r.eax);
                r.vget(FLOW_VAL_RESULTS_Y);
                r.eax += r.edx;
                const uint32_t y = r.eax;
                r.ecx = r.vget(FLOW_VAL_RESULTS_X);
                r.ebx = r.vget(FLOW_VAL_RESULTS_W);
                print_(r, text, y, colour, back);
                if (you_opt_win_by_kills != 0) {
                    r.eax = (uint32_t)maxk;
                    if (maxk >= flow_opt_num_to_win && ties == 1) {
                        r.eax = (uint32_t)i;
                        r.call(game::you_get_kills_addr);
                        if ((int32_t)r.eax == maxk) {
                            r.eax = (uint32_t)i;
                            win = i;
                        }
                    }
                } else {
                    r.eax = (uint32_t)i;
                    r.call(game::you_get_points_addr);
                    if ((int32_t)r.eax >= flow_opt_num_to_win) {
                        r.eax = (uint32_t)i;
                        win = i;
                    }
                }
            }
        }
        r.call(game::graf_present_addr);
        if (win != -1) {
            r.call(game::net1_get_mode_addr);
            if (r.eax == 0) {
                if (you_opt_goldman != 0) {
                    if (you_opt_team_play != 0) {
                        r.eax = (uint32_t)win;
                        r.call(game::you_get_team_addr);
                        r.eax = r.eax != 0 ? 2 : 0;  // [ebp-0x100]
                        flow_goldman_winner = (int32_t)r.eax;
                    } else {
                        r.eax = (uint32_t)win;
                        flow_goldman_winner = win;
                    }
                } else {
                    flow_goldman_winner = -1;
                }
            } else {
                flow_goldman_winner = -1;
            }
            r.eax = FLOW_STREAM_WIN;
            r.call(game::tunes_play_stream_random_addr);
            r.eax = FLOW_WIN_DELAY_MS;
            r.call(game::misc_delay_addr);
            if (you_opt_win_by_kills != 0) {
                r.eax = (uint32_t)win + 1;
                const uint32_t wn = r.eax;
                r.eax = FLOW_MSG_WINNER_KILLS;
                r.call(game::misc_get_message_addr);
                const uint32_t args[3] = {u(text), r.eax, wn};
                r.sprintf_(3, args);
            } else {
                r.eax = u(name);
                r.eax = FLOW_MSG_WINNER_NAME;
                r.call(game::misc_get_message_addr);
                const uint32_t args[3] = {u(text), r.eax, u(name)};
                r.sprintf_(3, args);
            }
            const uint32_t black = col_(0x495390), colour = col_(0x497f8f);
            r.eax = black;
            r.eax = colour;
            const uint32_t y = r.vget(FLOW_VAL_WINNER_Y);
            r.ecx = r.vget(FLOW_VAL_WINNER_X);
            r.ebx = r.vget(FLOW_VAL_WINNER_W);
            print_(r, text, y, colour, black);
            r.call(game::graf_present_addr);
        } else {
            const uint32_t need = (uint32_t)flow_opt_num_to_win;
            r.eax = (uint32_t)you_opt_win_by_kills + FLOW_MSG_NEED_TO_WIN;
            r.call(game::misc_get_message_addr);
            {
                const uint32_t args[3] = {u(text), r.eax, need};
                r.sprintf_(3, args);
            }
            const uint32_t black = col_(0x495390), grey = col_(0x49a624);
            r.eax = black;
            r.eax = grey;
            const uint32_t y = r.vget(FLOW_VAL_WINNER_Y);
            r.ecx = r.vget(FLOW_VAL_WINNER_X);
            r.vget(FLOW_VAL_WINNER_W);
            r.edx = u(text);
            r.ebx = r.eax;
            print_(r, text, y, grey, black);
            r.call(game::graf_present_addr);
        }
        results_wait_(r, FLOW_KEY_NET_ADVANCE_RESULTS, true);
        if (flow_game_state != FLOW_STATE_PLAYING) continue;
        if (win != -1) {
            r.eax = (uint32_t)win;
            {
                const uint32_t args[3] = {u(text), you_opt_team_play != 0 ? 0x45a904u : 0x45a90bu,   // "team%u"
                                          (uint32_t)win};                                          // "victory%u"
                r.sprintf_(3, args);
            }
            r.edx = 0;
            r.eax = u(text);
            r.call(game::menu_show_splash_addr);
            r.eax = FLOW_SPLASH_DELAY_MS;
            r.call(game::misc_delay_addr);
            flow_game_state = FLOW_STATE_MATCH_WON;
            r.call(game::menu_flush_input_addr);
            r.call(game::graf_clear_target_addr);
            r.call(game::graf_present_addr);
            r.call(game::graf_restore_palette_addr);
        } else if (count < 2) {
            r.ecx = col_(0x49d37a);                  // 0x7fea
            r.ebx = col_(0x49a390);                  // red
            r.eax = FLOW_MSG_NEED_PLAYERS;
            r.call(game::misc_get_message_addr);
            r.edx = r.eax;
            r.eax = FLOW_MSG_BOX_TITLE;
            r.call(game::misc_get_message_addr);
            r.call(game::misc_message_box_addr);
            flow_game_state = FLOW_STATE_QUIT;
        } else {
            // the next round
            r.call(game::match_start_addr);
            r.eax = 0;
            r.call(game::arena_set_paused_addr);
        }
    } while (flow_game_state == FLOW_STATE_PLAYING);
    if (!demo_exit) {
        r.eax = (uint32_t)flow_game_state;
        r.call(game::net1_send_match_state_addr);
        for (int32_t k = 0; k < (int32_t)FLOW_END_SERVICE_PASSES; r.eax = (uint32_t)k, k++) {
            r.call(game::net1_service_addr);
            r.eax = FLOW_HOST_WAIT_DELAY;
            r.call(game::misc_delay_addr);
        }
    }
    // EXIT2
    r.call(game::graf_remap_window_close_addr);
    r.call(game::clock_stop_addr);
    r.eax = game::arena_frame_addr;
    return r.call(game::gnw_remove_ticker_addr);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(roulette_run) { return roulette_run_(a); }
ADAPTER(game_init_timing) { return game_init_timing_(a); }
ADAPTER(match_start) { return match_start_(a); }
ADAPTER(arena_play) { return arena_play_(a); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

PORT_FN(roulette_run, roulette_run_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(game_init_timing, game_init_timing_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(match_start, match_start_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(arena_play, arena_play_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
