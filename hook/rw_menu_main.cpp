// bmport -- rewrites from the menus (see menu_lib.h, 2.6c + misc_text_viewer): the program's top (game_main), the
// intro (intro_play), a full-screen picture with an optional wait (menu_show_splash), the main menu (menu_main,
// never returns), the controls screen before every match (menu_player_setup) and the modal text viewer with
// <IMG> pictures (misc_text_viewer).
//
// All six are modal or one-off (sounds, input waits, net sends, windows): PORT_NO_SHADOW, checked by session
// replay. They follow the disassembly register by register: `Regs` carries EAX (whatever the last callee or
// instruction left) and EDX / EBX / ECX (changed only where the original sets them), and every call hands all
// four on, so a callee that reads a leftover gets what the original passes (the same model as rw_flow_match.cpp;
// callees that clobber their argument registers -- graf_print, misc_message_box... -- are modelled as keeping
// them, and no later callee here reads one of those).
// The functions with buffers keep their whole stack frame as a struct at the original's offsets, so a string
// that overflows a buffer lands on the same neighbours (misc_text_viewer's unterminated tab line and its 0x64
// "%s.plt" buffer, the sprintf targets of the others).
// menu_get_key is input.cpp's hook, called through its address like everything else; network calls (2.7) and
// the stored font procs ([0x45c378] / [0x45c37c] / [0x45c380], watcall, keep EBX / ECX / EDX) are called through
// their addresses.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "menu_lib.h"

#include <stddef.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline uint32_t col_(uint32_t addr) { return G(uint8_t, addr); }   // a colour byte, zero-extended (xor; mov al)
inline uint32_t d_(uint32_t addr) { return *(uint32_t*)addr; }     // a dword in game memory

const uint32_t COL_BLACK = 0x495390, COL_WHITE = 0x49d38f, COL_RED = 0x49a390, COL_7FEA = 0x49d37a,
               COL_GREY = 0x49a624;

struct Regs {
    uint32_t eax, edx, ebx, ecx;
    uint32_t call(uint32_t fn) { return eax = watcall(fn, eax, edx, ebx, ecx); }
    uint32_t call_s(uint32_t fn, int n, const uint32_t* s) { return eax = watcall_stack(fn, n, s, eax, edx, ebx, ecx); }
    uint32_t vget(uint32_t n) { eax = n; return call(game::value_get_addr); }
    uint32_t msg(uint32_t n) { eax = n; return call(game::misc_get_message_addr); }
    // mov edx, eax; sar edx, 0x1f; idiv d: EAX = quotient, EDX = remainder (0 faults, as idiv)
    void idiv(int32_t d) {
        const int32_t n = (int32_t)eax;
        eax = (uint32_t)(n / d);
        edx = (uint32_t)(n % d);
    }
    // the cdecl ones (sprintf, gnw_debug_print, gnw_trans_buf_to_buf): every argument on the stack; sprintf keeps
    // EBX / ECX / EDX
    uint32_t cdecl_(uint32_t fn, int n, const uint32_t* args) { return eax = cdecl_call(fn, n, args); }
    // graf_print(EAX win, EDX str, EBX max_w, ECX x; y, colour, outline) -- the registers already loaded
    uint32_t print_(uint32_t y, uint32_t colour, uint32_t outline) {
        const uint32_t s[3] = {y, colour, outline};
        return call_s(game::graf_print_addr, 3, s);
    }
};

// ---- game_main 0x42be22 -----------------------------------------------------------------------------------------
// game_init_timing; intro_play; menu_main (never returns); gnw_win_exit (dead). EAX = gnw_win_exit's.
uint32_t game_main_(const WatcomArgs& a) {
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    r.call(game::game_init_timing_addr);
    r.call(game::intro_play_addr);
    r.call(game::menu_main_addr);
    return r.call(game::gnw_win_exit_addr);
}

// ---- intro_play 0x42b060 ----------------------------------------------------------------------------------------
// tunes_play_music(0x3e8); no KWD -> splashes "iplogo", "hslogo" (wait 1); tunes_play_stream_random(0xaf0);
// splash "title" (wait 1); graf_clear_target; graf_present; graf_restore_palette. EAX = graf_restore_palette's.
// (menu_show_splash clobbers EDX in the original; nothing after it here reads EDX.)
uint32_t intro_play_(const WatcomArgs& a) {
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    r.eax = MENU_MUSIC_INTRO;
    r.call(game::tunes_play_music_addr);
    r.call(game::misc_get_kwd_addr);
    if (r.eax == 0) {
        r.edx = 1;
        r.eax = 0x45a915;                            // "iplogo"
        r.call(game::menu_show_splash_addr);
        r.edx = 1;
        r.eax = 0x45a91c;                            // "hslogo"
        r.call(game::menu_show_splash_addr);
    }
    r.eax = MENU_STREAM_TITLE;
    r.call(game::tunes_play_stream_random_addr);
    r.edx = 1;
    r.eax = 0x45a923;                                // "title"
    r.call(game::menu_show_splash_addr);
    r.call(game::graf_clear_target_addr);
    r.call(game::graf_present_addr);
    return r.call(game::graf_restore_palette_addr);
}

// ---- menu_show_splash 0x42a088 ----------------------------------------------------------------------------------
// (name, wait): clear + present; graf_show_picture(misc_data_path(sprintf("%s.plt", name))); watermark (forces
// world_frame_no = 0x40); present; menu_flush_input; one menu_get_key (discarded). wait == 0 -> EAX = that key.
// Else time(&t0); loop { key = menu_get_key(); time(&now); value_get(0x0c) + t0 < now (UNSIGNED) -> key = Enter;
// click unless -1 / -2; ESC / Enter / Space -> tunes_play(0xa), done }. EAX = that tunes_play's.
// The original does NOT save EDX (the thunk restores it; no caller reads EDX after it).
#pragma pack(push, 1)
struct SplashFrame {                 // ebp-0x7c .. ebp
    char buf[0x64];                  // -0x7c  "%s.plt" (an overlong name runs into the locals below)
    uint32_t name;                   // -0x18
    int32_t key;                     // -0x14
    int32_t done;                    // -0x10
    uint32_t wait;                   // -0xc
    uint32_t t0;                     // -8     time()
    uint32_t now;                    // -4
};
#pragma pack(pop)
static_assert(sizeof(SplashFrame) == 0x7c, "splash frame");

uint32_t menu_show_splash_(const WatcomArgs& a) {
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    SplashFrame f = {};                              // the original's frame is uninitialised; every read is after a write
    f.name = r.eax;
    f.wait = r.edx;
    r.call(game::graf_clear_target_addr);
    r.call(game::graf_present_addr);
    {
        const uint32_t s[3] = {u(f.buf), 0x45a8cc, f.name};   // "%s.plt"
        r.cdecl_(game::sprintf_addr, 3, s);
    }
    r.eax = u(f.buf);
    r.call(game::misc_data_path_addr);
    r.call(game::graf_show_picture_addr);
    r.call(game::misc_draw_watermark_now_addr);
    r.call(game::graf_present_addr);
    r.call(game::menu_flush_input_addr);
    r.call(game::menu_get_key_addr);
    if (f.wait == 0) return r.eax;
    r.eax = u(&f.t0);
    r.call(game::time_addr);
    f.done = 0;
    do {
        r.call(game::menu_get_key_addr);
        f.key = (int32_t)r.eax;
        r.eax = u(&f.now);
        r.call(game::time_addr);
        r.vget(MENU_VAL_SPLASH_SECONDS);
        r.eax += f.t0;
        if (r.eax < f.now) f.key = FLOW_KEY_ENTER;
        if (f.key != FLOW_KEY_NONE && f.key != FLOW_KEY_CLICK) {
            r.eax = FLOW_SND_CLICK;
            r.call(game::tunes_play_addr);
        }
        const uint32_t k = (uint32_t)f.key;
        if (k == FLOW_KEY_ESC || k == FLOW_KEY_ENTER || k == FLOW_KEY_SPACE) {
            r.eax = FLOW_SND_ADVANCE;
            r.call(game::tunes_play_addr);
            f.done = 1;
        }
    } while (f.done == 0);
    return r.eax;
}

// ---- menu_main 0x42b9ce -----------------------------------------------------------------------------------------
// The main menu (menu_lib.h). NEVER RETURNS (quit is misc_confirm_quit -> misc_fatal_exit). anim and sel are set
// once; every OUTER pass (after a dispatch or the editor) restores the attract demo's controls / levelno / team
// play, logs the memory use, reloads mainmenu.plt and restarts the music. INNER: the bomb cursor (one frame per
// pass), "V1.0", the key (SIGNED compare chain: Enter / Space go, Ctrl-E x6 editor, Ctrl-Q / ESC quit, Alt-O
// options, Alt-A demo, Alt-D info, F1 help, Up / Down, -1 / -2 nothing, other keys reset the Ctrl-E count); idle
// for value 0x5c s (> 5) -> the DEMO. DISPATCH (table 0x42bd86, sel > 6 unsigned -> OUTER) with EAX = sel << 2.
uint32_t menu_main_(const WatcomArgs& a) {
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    int32_t ctrl_e = 0, music = 0, anim = 0, y = 0, x = 0, sel = 0, go = 0, key = 0, frame = 0;   // [ebp-4..-0x24]
    uint32_t seq = 0, now = 0;                                                                     // [ebp-0x28], -0x2c
    (void)key;
    anim = 0;
    sel = 0;
    for (;;) {
        // OUTER 0x42b9ea
        r.call(game::gnw_get_time_addr);
        menu_idle_time = r.eax;
        if (you_demo_mode != 0) {
            r.call(game::players_restore_controls_addr);
            you_demo_mode = 0;
            r.eax = (uint32_t)menu_saved_levelno;
            flow_opt_levelno = (int32_t)r.eax;
            r.eax = (uint32_t)menu_saved_team_play;
            you_opt_team_play = (int32_t)r.eax;
        }
        {
            r.call(game::tunes_cache_bytes_addr);
            const uint32_t audio = r.eax;
            r.call(game::mem_get_total_addr);
            const uint32_t s[3] = {0x45a929, r.eax, audio};   // "Mainmenu:  Current memory usage: ..."
            r.eax = 0x45a929;
            r.cdecl_(game::gnw_debug_print_addr, 3, s);
        }
        r.call(game::menu_flush_input_addr);
        r.call(game::graf_target_background_addr);
        r.eax = 0x45a95d;                            // "mainmenu.plt"
        r.call(game::misc_data_path_addr);
        r.call(game::graf_load_to_target_addr);
        r.call(game::graf_target_window_addr);
        r.call(game::gnw_mouse_hide_addr);
        r.call(game::menu_flush_input_addr);
        go = 0;
        music = 1;
        ctrl_e = 0;
        bool editor = false;
        do {
            // INNER 0x42ba77
            r.call(game::graf_restore_background_addr);
            x = (int32_t)r.vget(MENU_VAL_MAIN_X);
            r.vget(MENU_VAL_MAIN_DY);
            r.edx = (uint32_t)sel * r.eax;
            r.vget(MENU_VAL_MAIN_Y);
            r.eax += r.edx;
            y = (int32_t)r.eax;
            r.eax = 0x45a96a;                        // "bomb trigger green"
            seq = r.call(game::ani_find_sequence_addr);
            r.edx = (uint32_t)anim++;
            r.eax = seq;
            frame = (int32_t)r.call(game::ani_seqno_to_frameno_addr);
            r.ebx = (uint32_t)frame;
            r.edx = (uint32_t)y;
            r.eax = (uint32_t)x;
            r.call(game::graf_queue_frame_addr);
            {
                const uint32_t outline = col_(COL_BLACK), colour = col_(COL_GREY);
                r.ecx = 0;
                r.ebx = 0x32;
                r.edx = 0x45a97d;                    // "V1.0"
                r.eax = (uint32_t)graf_main_window;
                r.print_(0, colour, outline);
            }
            r.call(game::graf_present_addr);
            if (music != 0) {
                r.eax = MENU_MUSIC_MAIN;
                r.call(game::tunes_play_music_addr);
                music = 0;
            }
            r.call(game::menu_get_key_addr);
            key = (int32_t)r.eax;
            if (key != FLOW_KEY_NONE && key != FLOW_KEY_CLICK) {
                r.eax = FLOW_SND_CLICK;
                r.call(game::tunes_play_addr);
                r.call(game::gnw_get_time_addr);
                menu_idle_time = r.eax;
            }
            bool demo = false;
            if (key == FLOW_KEY_NONE || key == FLOW_KEY_CLICK) {
                r.vget(MENU_VAL_IDLE_SECONDS);
                if ((int32_t)r.eax > 5) {
                    now = r.call(game::gnw_get_time_addr);
                    r.vget(MENU_VAL_IDLE_SECONDS);
                    r.eax *= 1000u;
                    r.edx = now - menu_idle_time;
                    if (r.edx > r.eax) demo = true;   // UNSIGNED
                }
            }
            if (!demo) {
                // SIGNED compare chain 0x42bbcc
                switch (key) {
                case FLOW_KEY_ENTER:
                case FLOW_KEY_SPACE:
                    r.eax = FLOW_SND_ADVANCE;
                    r.call(game::tunes_play_addr);
                    go = 1;
                    break;
                case MENU_KEY_CTRL_E:
                    r.eax = (uint32_t)ctrl_e++;
                    if (ctrl_e > 5) {
                        ctrl_e = 0;
                        r.eax = FLOW_SND_ADVANCE;
                        r.call(game::tunes_play_addr);
                        r.call(game::editor_run_addr);
                        editor = true;
                    }
                    break;
                case FLOW_KEY_CTRL_Q:
                case FLOW_KEY_ESC:
                    r.eax = FLOW_SND_ADVANCE;
                    r.call(game::tunes_play_addr);
                    sel = 6;
                    go = 1;
                    break;
                case MENU_KEY_ALT_O:
                    r.eax = FLOW_SND_ADVANCE;
                    r.call(game::tunes_play_addr);
                    sel = 3;
                    go = 1;
                    break;
                case MENU_KEY_ALT_A:
                    demo = true;
                    break;
                case FLOW_KEY_ALT_D:
                    r.call(game::misc_show_info_addr);
                    break;
                case FLOW_KEY_F1:
                    r.eax = FLOW_SND_ADVANCE;
                    r.call(game::tunes_play_addr);
                    sel = 5;
                    go = 1;
                    break;
                case MENU_KEY_UP:
                    r.eax = (uint32_t)sel--;
                    if (sel < 0) sel = 6;
                    break;
                case MENU_KEY_DOWN:
                    r.eax = (uint32_t)sel++;
                    if (sel > 6) sel = 0;
                    break;
                case FLOW_KEY_NONE:
                case FLOW_KEY_CLICK:
                    break;
                default:
                    ctrl_e = 0;
                    break;
                }
                if (editor) break;
            }
            if (demo) {
                // DEMO 0x42bb86
                ++flow_stats_session[15];
                you_demo_mode = 1;
                r.call(game::players_save_controls_addr);
                r.eax = (uint32_t)flow_opt_levelno;
                menu_saved_levelno = (int32_t)r.eax;
                r.eax = (uint32_t)you_opt_team_play;
                menu_saved_team_play = (int32_t)r.eax;
                you_opt_team_play = 0;
                sel = 0;
                key = FLOW_KEY_ENTER;
                break;                               // straight to DISPATCH
            }
        } while (go == 0);
        if (editor) continue;                        // -> OUTER
        // DISPATCH 0x42bda2 (inline table 0x42bd86: 0x42bdb5 0x42bdc1 0x42bdcd 0x42bdd9 0x42bde7 0x42bdf3 0x42bdfa)
        if ((uint32_t)sel > 6) continue;
        r.eax = (uint32_t)sel << 2;
        switch (sel) {
        case 0:
            r.call(game::misc_load_valuelst_addr);
            r.call(game::arena_play_addr);
            break;
        case 1:
            r.call(game::misc_load_valuelst_addr);
            r.call(game::menu_net_server_addr);
            break;
        case 2:
            r.call(game::misc_load_valuelst_addr);
            r.call(game::menu_net_client_addr);
            break;
        case 3:
            r.call(game::options_menu_addr);
            sel = 0;
            break;
        case 4:
            r.eax = 0x45a982;                        // "credits.bm"
            r.call(game::misc_text_viewer_addr);
            break;
        case 5:
            r.call(game::misc_show_help_addr);
            break;
        case 6:
            r.call(game::misc_confirm_quit_addr);
            sel = 0;
            break;
        }
    }
}

// ---- menu_player_setup 0x410f81 ---------------------------------------------------------------------------------
// The controls screen before every match (menu_lib.h A..E, EXIT). Early returns WITHOUT campaign_end: the gold-man
// roulette left with game_state != 0 (EAX = roulette_run's), a client's ESC in the start-flag wait (EAX 0x1b),
// the attract demo (3..10 AI players, a random field; EAX = the idiv quotient). Otherwise EXIT: quit -> net
// closing sends; start -> net1_send_start_locations, options_match_setup; then campaign_end (EAX = its).
// The per-player control text is the inline table 0x411341 indexed by type - 1 (1 AI, 2 keyboard %d, 3 joystick
// %d, 4 network; 0 and > 4 -> "off"). Key switch: UNSIGNED compare chain.
#pragma pack(push, 1)
struct SetupFrame {                  // ebp-0x144 .. ebp
    int32_t tmp;                     // -0x144 the 'T' ternary
    int32_t team_t;                  // -0x140
    int32_t type_t;                  // -0x13c
    int32_t idx_t;                   // -0x138
    int32_t type_r;                  // -0x134 Right
    int32_t idx_r;                   // -0x130
    int32_t type_l;                  // -0x12c Left
    int32_t idx_l;                   // -0x128
    int32_t joys;                    // -0x124
    int32_t saved_tp;                // -0x120
    char ctl_text[0x64];             // -0x11c
    int32_t type_d;                  // -0xb8  draw
    int32_t idx_d;                   // -0xb4
    int32_t team_d;                  // -0xb0
    int32_t sw;                      // -0xac  type - 1 (the table index)
    int32_t m;                       // -0xa8  demo: max(value 0x23, 1)
    int32_t n2;                      // -0xa4  demo: the ternary temp
    int32_t n;                       // -0xa0  demo: AI players
    int32_t type_c;                  // -0x9c  client resend
    int32_t idx_c;                   // -0x98
    int32_t team_h;                  // -0x94  host resend
    int32_t type_h;                  // -0x90
    int32_t idx_h;                   // -0x8c
    char line[0x64];                 // -0x88
    int32_t key;                     // -0x24
    int32_t cursor;                  // -0x20
    int32_t i;                       // -0x1c
    int32_t done;                    // -0x18
    uint32_t tnow;                   // -0x14  time() (dead)
    uint32_t tmax;                   // -0x10  time() (dead)
    uint32_t t0;                     // -0xc   gnw_get_time
    uint32_t now;                    // -8
    int32_t camp;                    // -4     'C' presses
};
#pragma pack(pop)
static_assert(sizeof(SetupFrame) == 0x144, "setup frame");
static_assert(offsetof(SetupFrame, ctl_text) == 0x144 - 0x11c, "setup ctl_text");
static_assert(offsetof(SetupFrame, line) == 0x144 - 0x88, "setup line");

uint32_t menu_player_setup_(const WatcomArgs& a) {
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    SetupFrame f = {};                               // the original's frame is uninitialised; every read is after a write
    const uint32_t main_win = 0x464ae4;              // graf_main_window (re-read at each use)
    f.camp = 0;
    flow_game_state = FLOW_STATE_PLAYING;
    r.call(game::tunes_reload_list_2_addr);
    r.call(game::scheme_net_sync_addr);
    r.call(game::net1_reset_counters_addr);
    if (you_demo_mode == 0 && you_opt_goldman != 0) {
        r.call(game::net1_get_mode_addr);
        if (r.eax == 0) {
            r.call(game::roulette_run_addr);
            if (flow_game_state != 0) return r.eax;  // NO campaign_end
        }
    }
    ++flow_stats_session[0];
    r.call(game::joy_caps_all_addr);
    r.call(game::net1_get_mode_addr);
    if (r.eax == 0) r.call(game::you_clear_network_controls_addr);

    // B. the resend
    if (menu_player_resend != 0) {
        menu_player_resend = 0;
        r.call(game::net1_get_mode_addr);
        if (r.eax != 0) r.call(game::you_clear_controls_addr);
        r.call(game::net1_get_mode_addr);
        if (r.eax == 2) {
            r.eax = 1000;
            r.call(game::misc_delay_addr);
            r.call(game::you_assign_default_controls_addr);
            for (f.i = 0; f.i < 10; r.eax = (uint32_t)f.i, f.i++) {
                r.ebx = u(&f.idx_h);
                r.edx = u(&f.type_h);
                r.eax = (uint32_t)f.i;
                r.call(game::you_get_control_addr);
                if (f.type_h != 0) {
                    r.ebx = (uint32_t)f.idx_h;
                    r.edx = (uint32_t)f.type_h;
                    r.eax = (uint32_t)f.i;
                    r.call(game::net1_send_player_intype_addr);
                    r.call(game::net1_service_addr);
                }
            }
            r.call(game::net1_send_start_to_clients_addr);
            r.call(game::net1_service_addr);
            for (f.i = 0; f.i < 10; r.eax = (uint32_t)f.i, f.i++) {
                r.eax = (uint32_t)f.i;
                f.team_h = (int32_t)r.call(game::you_get_team_addr);
                r.edx = (uint32_t)f.team_h;
                r.eax = (uint32_t)f.i;
                r.call(game::net1_send_player_team_addr);
            }
            r.call(game::net1_service_addr);
        }
        r.call(game::net1_get_mode_addr);
        if (r.eax == 1) {
            r.call(game::net1_clear_start_flag_addr);
            r.call(game::menu_flush_input_addr);
            for (;;) {
                r.call(game::net1_service_addr);
                f.key = (int32_t)r.call(game::menu_get_key_addr);
                if (f.key == FLOW_KEY_ESC) {
                    flow_goldman_winner = -1;
                    flow_game_state = FLOW_STATE_QUIT;
                    return r.eax;                    // 0x1b; NO campaign_end
                }
                r.call(game::net1_get_start_flag_addr);
                if (r.eax != 0) break;
            }
            r.call(game::you_assign_default_controls_addr);
            for (f.i = 0; f.i < 10; r.eax = (uint32_t)f.i, f.i++) {
                r.ebx = u(&f.idx_c);
                r.edx = u(&f.type_c);
                r.eax = (uint32_t)f.i;
                r.call(game::you_get_control_addr);
                if (f.type_c == 0 || f.type_c == 4) continue;
                r.ebx = (uint32_t)f.idx_c;
                r.edx = (uint32_t)f.type_c;
                r.eax = (uint32_t)f.i;
                r.call(game::net1_send_player_intype_addr);
                r.call(game::net1_service_addr);
            }
        }
    }

    // C.
    r.call(game::you_shuffle_start_positions_addr);
    r.call(game::ai_reset_addr);
    r.call(game::misc_load_glue_background_addr);
    f.cursor = 0;
    r.eax = u(&f.tmax);
    r.call(game::time_addr);
    f.t0 = r.call(game::gnw_get_time_addr);

    // D. the attract demo (non-modal)
    if (you_demo_mode != 0) {
        for (f.i = 0; f.i < 10; r.eax = (uint32_t)f.i, f.i++) {
            r.ebx = 0;
            r.edx = 0;
            r.eax = (uint32_t)f.i;
            r.call(game::you_set_control_addr);
        }
        r.call(game::rand_addr);
        r.edx = r.eax;
        r.ebx = 10;
        r.idiv(10);
        r.edx++;
        f.n = (int32_t)r.edx;
        if (f.n < 3) {
            f.n2 = 3;
        } else {
            r.eax = (uint32_t)f.n;
            f.n2 = (int32_t)r.eax;
        }
        r.eax = (uint32_t)f.n2;
        f.n = (int32_t)r.eax;
        for (f.i = 0; r.eax = (uint32_t)f.i, f.i < f.n; r.eax = (uint32_t)f.i, f.i++) {
            r.ebx = 0;
            r.edx = 1;
            r.eax = (uint32_t)f.i;
            r.call(game::you_set_control_addr);
        }
        r.vget(FLOW_VAL_FIELD_COUNT);
        if ((int32_t)r.eax > 1) {
            f.m = (int32_t)r.vget(FLOW_VAL_FIELD_COUNT);
        } else {
            f.m = 1;
        }
        r.call(game::rand_addr);
        r.edx = r.eax;
        r.idiv(f.m);
        flow_opt_levelno = (int32_t)r.edx;
        return r.eax;                                // the quotient; NO campaign_end, no options_match_setup
    }

    // E. the screen
    r.call(game::menu_flush_input_addr);
    f.done = 0;
    do {
        r.call(game::net1_service_addr);
        r.call(game::net1_get_mode_addr);            // `cmp eax, 2` discarded
        r.call(game::net1_get_mode_addr);
        if (r.eax == 1) {
            r.call(game::net1_get_host_node_addr);
            if (r.eax == 0) {
                f.done = 1;
                flow_game_state = FLOW_STATE_QUIT;
                r.call(game::match_server_bailed_addr);
                goto exit_;
            }
        }
        r.call(game::graf_restore_background_addr);
        r.call(game::joy_poll_addr);
        {
            const uint32_t outline = col_(COL_BLACK), colour = col_(COL_WHITE);
            const uint32_t y = r.vget(MENU_VAL_PS_TITLE_Y);
            r.ecx = r.vget(MENU_VAL_PS_TITLE_X);
            r.ebx = r.vget(MENU_VAL_PS_TITLE_W);
            r.edx = r.msg(MENU_MSG_PLAYERS);
            r.eax = d_(main_win);
            r.print_(y, colour, outline);
        }
        for (f.i = 0; f.i < 10; r.eax = (uint32_t)f.i, f.i++) {
            r.ebx = u(&f.idx_d);
            r.edx = u(&f.type_d);
            r.eax = (uint32_t)f.i;
            r.call(game::you_get_control_addr);
            r.eax = (uint32_t)f.i;
            f.team_d = (int32_t)r.call(game::you_get_team_addr);
            r.eax = (uint32_t)f.type_d;
            r.eax--;
            f.sw = (int32_t)r.eax;
            if ((uint32_t)f.sw > 3) {
                // default 0x411399
                r.edx = r.msg(MENU_MSG_CTL_OFF);
                r.eax = u(f.ctl_text);
                r.call(game::strcpy_addr);
            } else {
                r.eax = (uint32_t)f.sw << 2;
                switch (f.sw) {                      // table 0x411341: 0x4113b5 0x4113ce 0x4113f1 0x411414
                case 0:
                    r.edx = r.msg(MENU_MSG_CTL_AI);
                    r.eax = u(f.ctl_text);
                    r.call(game::strcpy_addr);
                    break;
                case 1: {
                    const uint32_t idx = (uint32_t)f.idx_d;
                    r.eax = idx;
                    const uint32_t s[3] = {u(f.ctl_text), r.msg(MENU_MSG_CTL_KEY), idx};
                    r.eax = u(f.ctl_text);
                    r.cdecl_(game::sprintf_addr, 3, s);
                    break;
                }
                case 2: {
                    const uint32_t idx = (uint32_t)f.idx_d;
                    r.eax = idx;
                    const uint32_t s[3] = {u(f.ctl_text), r.msg(MENU_MSG_CTL_JOY), idx};
                    r.eax = u(f.ctl_text);
                    r.cdecl_(game::sprintf_addr, 3, s);
                    break;
                }
                case 3:
                    r.edx = r.msg(MENU_MSG_CTL_NET);
                    r.eax = u(f.ctl_text);
                    r.call(game::strcpy_addr);
                    break;
                }
            }
            r.eax = (uint32_t)you_opt_team_play;
            f.saved_tp = (int32_t)r.eax;
            you_opt_team_play = 0;
            {
                r.eax = (uint32_t)f.i + 1;
                const uint32_t num = r.eax;
                const uint32_t s[4] = {u(f.line), r.msg(MENU_MSG_PLAYER_LINE), num, u(f.ctl_text)};
                r.eax = u(f.line);
                r.cdecl_(game::sprintf_addr, 4, s);
            }
            {
                r.eax = (uint32_t)f.i;
                const uint32_t tc = r.call(game::graf_player_text_color_addr);
                r.eax = (uint32_t)f.i;
                const uint32_t pc = r.call(game::graf_player_color_addr);
                r.vget(MENU_VAL_PS_DY);
                r.edx = (uint32_t)f.i * r.eax;
                r.vget(MENU_VAL_PS_Y);
                r.eax += r.edx;
                const uint32_t y = r.eax;
                r.ecx = r.vget(MENU_VAL_PS_X);
                r.ebx = r.vget(MENU_VAL_PS_W);
                r.edx = u(f.line);
                r.eax = d_(main_win);
                r.print_(y, pc, tc);
            }
            r.eax = (uint32_t)f.saved_tp;
            you_opt_team_play = (int32_t)r.eax;
            r.eax = (uint32_t)f.cursor;
            if ((int32_t)r.eax == f.i) {
                r.vget(MENU_VAL_PS_DY);
                r.edx = (uint32_t)f.i * r.eax;
                r.vget(MENU_VAL_PS_Y);
                r.eax += 0x10;
                r.edx += r.eax;
                r.vget(MENU_VAL_PS_X);
                r.eax -= 0xf;
                r.call(game::misc_draw_cursor_addr);
            }
            if (you_opt_team_play != 0) {
                const uint32_t outline = col_(COL_BLACK);
                r.eax = (uint32_t)f.team_d;
                const uint32_t tcol = r.call(game::misc_team_color_addr);
                r.vget(MENU_VAL_PS_DY);
                r.edx = (uint32_t)f.i * r.eax;
                r.vget(MENU_VAL_PS_Y);
                r.eax += r.edx;
                const uint32_t y = r.eax;
                r.ecx = r.vget(MENU_VAL_PS_X);
                r.vget(MENU_VAL_PS_W);
                r.ecx += r.eax;
                r.msg(MENU_MSG_TEAM);
                r.ebx = r.call(graf_text_width_proc);   // INDIRECT 0x41155d
                r.edx = r.msg(MENU_MSG_TEAM);
                r.eax = d_(main_win);
                r.print_(y, tcol, outline);
            }
        }
        {
            const uint32_t outline = col_(COL_BLACK), colour = col_(COL_WHITE);
            const uint32_t y = r.vget(MENU_VAL_JOY_TITLE_Y);
            r.ecx = r.vget(MENU_VAL_JOY_TITLE_X);
            r.ebx = r.vget(MENU_VAL_JOY_TITLE_W);
            r.edx = r.msg(MENU_MSG_JOY_TITLE);
            r.eax = d_(main_win);
            r.print_(y, colour, outline);
        }
        f.joys = 0;
        for (f.i = 0; f.i < 10; r.eax = (uint32_t)f.i, f.i++) {
            f.line[0] = 0;
            r.eax = (uint32_t)f.i;
            r.call(game::joy_is_connected_addr);
            if (r.eax != 0) {
                r.eax = (uint32_t)f.i;
                const uint32_t name = r.call(game::joy_get_name_addr);
                r.eax = (uint32_t)f.i;
                const uint32_t s[4] = {u(f.line), r.msg(MENU_MSG_JOY_LINE), (uint32_t)f.i, name};
                r.eax = u(f.line);
                r.cdecl_(game::sprintf_addr, 4, s);
                r.eax = (uint32_t)f.joys++;
            }
            const uint32_t outline = col_(COL_BLACK), colour = col_(COL_WHITE);
            r.vget(MENU_VAL_JOY_DY);
            r.edx = (uint32_t)f.i * r.eax;
            r.vget(MENU_VAL_JOY_Y);
            r.eax += r.edx;
            const uint32_t y = r.eax;
            r.ecx = r.vget(MENU_VAL_JOY_X);
            r.ebx = r.vget(MENU_VAL_JOY_W);
            r.edx = u(f.line);
            r.eax = d_(main_win);
            r.print_(y, colour, outline);
        }
        if (f.joys == 0) {
            const uint32_t outline = col_(COL_BLACK), colour = col_(COL_WHITE);
            const uint32_t y = r.vget(MENU_VAL_JOY_Y);
            r.ecx = r.vget(MENU_VAL_JOY_X);
            r.ebx = r.vget(MENU_VAL_JOY_W);
            r.edx = r.msg(MENU_MSG_JOY_NONE);
            r.eax = d_(main_win);
            r.print_(y, colour, outline);
        }
        r.call(game::net1_get_mode_addr);
        if (r.eax != 1) r.call(game::misc_draw_help_hint_addr);
        r.call(game::graf_present_addr);
        r.eax = u(&f.tnow);
        r.call(game::time_addr);
        r.eax = f.tnow;
        if (r.eax > f.tmax) {                        // UNSIGNED; dead
            r.eax = f.tnow;
            f.tmax = r.eax;
        }
        f.key = (int32_t)r.call(game::menu_get_key_addr);
        if (f.key != FLOW_KEY_NONE && f.key != FLOW_KEY_CLICK) {
            r.eax = FLOW_SND_CLICK;
            r.call(game::tunes_play_addr);
        }
        {
            bool start = false;
            switch ((uint32_t)f.key) {
            case 'C':
            case 'c':                                // 0x41186d
                r.call(game::net1_get_mode_addr);
                if (r.eax == 0) {
                    r.eax = (uint32_t)f.camp++;
                    if (f.camp == (int32_t)MENU_CAMPAIGN_PRESSES) {
                        r.call(game::campaign_choose_addr);
                        f.camp = 0;
                    }
                }
                break;
            case FLOW_KEY_CTRL_A:                    // 0x411893
                r.call(game::net1_get_mode_addr);
                if (r.eax == 0) {
                    for (f.i = 0; f.i < 10; r.eax = (uint32_t)f.i, f.i++) {
                        r.ebx = 0;
                        r.edx = 1;
                        r.eax = (uint32_t)f.i;
                        r.call(game::you_set_control_addr);
                    }
                }
                break;
            case MENU_KEY_UP:                        // 0x4118c9
                r.eax = (uint32_t)f.cursor--;
                if (f.cursor < 0) f.cursor = 9;
                break;
            case MENU_KEY_DOWN:                      // 0x4118e1
                r.eax = (uint32_t)f.cursor++;
                if (f.cursor >= 10) f.cursor = 0;
                break;
            case MENU_KEY_LEFT:                      // 0x4118f9
                r.ebx = u(&f.idx_l);
                r.edx = u(&f.type_l);
                r.eax = (uint32_t)f.cursor;
                r.call(game::you_get_control_addr);
                if (f.type_l == 4) {
                    r.eax = FLOW_SND_BUZZ;
                    r.call(game::tunes_play_addr);
                    break;
                }
                f.type_l = 0;
                f.idx_l = 0;
                r.ebx = (uint32_t)f.idx_l;
                r.edx = (uint32_t)f.type_l;
                r.eax = (uint32_t)f.cursor;
                r.call(game::you_set_control_addr);
                r.call(game::net1_get_mode_addr);
                if (r.eax != 0) {
                    r.ebx = (uint32_t)f.idx_l;
                    r.edx = (uint32_t)f.type_l;
                    r.eax = (uint32_t)f.cursor;
                    r.call(game::net1_send_player_intype_addr);
                    r.call(game::net1_service_addr);
                }
                break;
            case MENU_KEY_RIGHT:                     // 0x411971
                r.ebx = u(&f.idx_r);
                r.edx = u(&f.type_r);
                r.eax = (uint32_t)f.cursor;
                r.call(game::you_get_control_addr);
                if (f.type_r == 4) {
                    r.eax = FLOW_SND_BUZZ;
                    r.call(game::tunes_play_addr);
                    break;
                }
                r.eax = (uint32_t)f.cursor;
                r.call(game::you_cycle_control_addr);
                r.ebx = u(&f.idx_r);
                r.edx = u(&f.type_r);
                r.eax = (uint32_t)f.cursor;
                r.call(game::you_get_control_addr);
                r.call(game::net1_get_mode_addr);
                if (r.eax != 0) {
                    r.ebx = (uint32_t)f.idx_r;
                    r.edx = (uint32_t)f.type_r;
                    r.eax = (uint32_t)f.cursor;
                    r.call(game::net1_send_player_intype_addr);
                    r.call(game::net1_service_addr);
                }
                break;
            case 'T':
            case 't':                                // 0x4119dd
                r.call(game::net1_get_mode_addr);
                if (r.eax == 1) {
                    r.eax = FLOW_SND_BUZZ;
                    r.call(game::tunes_play_addr);
                    break;
                }
                r.ebx = u(&f.idx_t);
                r.edx = u(&f.type_t);
                r.eax = (uint32_t)f.cursor;
                r.call(game::you_get_control_addr);
                if (f.type_t == 0) {
                    r.eax = FLOW_SND_BUZZ;
                    r.call(game::tunes_play_addr);
                    break;
                }
                r.eax = (uint32_t)f.cursor;
                f.team_t = (int32_t)r.call(game::you_get_team_addr);
                f.tmp = f.team_t == 0 ? 1 : 0;
                r.eax = (uint32_t)f.tmp;
                f.team_t = (int32_t)r.eax;
                r.edx = (uint32_t)f.team_t;
                r.eax = (uint32_t)f.cursor;
                r.call(game::you_set_team_addr);
                r.call(game::net1_get_mode_addr);
                if (r.eax != 0) {
                    r.edx = (uint32_t)f.team_t;
                    r.eax = (uint32_t)f.cursor;
                    r.call(game::net1_send_player_team_addr);
                    r.call(game::net1_service_addr);
                }
                break;
            case '0':
            case 'O':
            case 'o':                                // 0x411a87
                r.call(game::net1_get_mode_addr);
                if (r.eax == 1) {
                    r.eax = FLOW_SND_BUZZ;
                    r.call(game::tunes_play_addr);
                    break;
                }
                r.ebx = 0;
                r.edx = 0;
                r.eax = (uint32_t)f.cursor;
                r.call(game::you_set_control_addr);
                r.call(game::net1_get_mode_addr);
                if (r.eax != 0) {
                    r.ebx = 0;
                    r.edx = 0;
                    r.eax = (uint32_t)f.cursor;
                    r.call(game::net1_send_player_intype_addr);
                    r.call(game::net1_service_addr);
                }
                break;
            case FLOW_KEY_ESC:                       // 0x411ac8 (any net mode)
                flow_goldman_winner = -1;
                r.eax = FLOW_SND_ADVANCE;
                r.call(game::tunes_play_addr);
                flow_game_state = FLOW_STATE_QUIT;
                f.done = 1;
                r.eax = FLOW_KEY_ESC;
                r.call(game::net1_send_key_addr);
                r.call(game::net1_service_addr);
                r.call(game::net1_send_leave_addr);
                r.call(game::net1_service_addr);
                break;
            case FLOW_KEY_F1:                        // 0x411b0b
                r.call(game::net1_get_mode_addr);
                if (r.eax == 1) {
                    r.eax = FLOW_SND_BUZZ;
                    r.call(game::tunes_play_addr);
                } else {
                    r.call(game::misc_show_help_addr);
                }
                break;
            case FLOW_KEY_ALT_D:                     // 0x411b2b
                r.call(game::net1_get_mode_addr);
                if (r.eax == 1) {
                    r.eax = FLOW_SND_BUZZ;
                    r.call(game::tunes_play_addr);
                } else {
                    r.call(game::misc_show_info_addr);
                }
                break;
            case FLOW_KEY_ENTER:
            case FLOW_KEY_SPACE:                     // 0x411b4b
                r.call(game::net1_get_mode_addr);
                if (r.eax == 1) {
                    r.eax = FLOW_SND_BUZZ;
                    r.call(game::tunes_play_addr);
                    break;
                }
                f.now = r.call(game::gnw_get_time_addr);
                r.eax = f.now;
                if (r.eax < f.t0) {                  // UNSIGNED
                    r.eax = f.now;
                    f.t0 = r.eax;
                }
                r.call(game::misc_net_start_delay_addr);
                r.eax *= 1000u;
                r.eax += f.t0;
                if (r.eax >= f.now) break;           // UNSIGNED: inside the start delay -> nothing
                start = true;
                break;
            case MENU_KEY_NET_START:                 // 0x385 (the host's start, queued) -> 0x411b91
                start = true;
                break;
            default:
                break;
            }
            if (start) {
                // START 0x411b91
                bool refused = false;
                r.call(game::net1_get_mode_addr);
                if (r.eax == 1) {
                    r.call(game::you_resolve_control_conflicts_addr);
                } else {
                    r.call(game::you_count_control_conflicts_addr);
                    if (r.eax != 0) {
                        r.call(game::gnw_mouse_show_addr);
                        r.ecx = col_(COL_7FEA);
                        r.ebx = col_(COL_RED);
                        r.edx = r.msg(MENU_MSG_CONFLICT);
                        r.msg(MENU_MSG_PROBLEM);
                        r.call(game::misc_message_box_addr);
                        r.call(game::gnw_mouse_hide_addr);
                        refused = true;
                    }
                }
                if (!refused && flow_campaign_active == 0) {
                    r.call(game::you_count_sides_addr);
                    if ((int32_t)r.eax < 2) {
                        r.call(game::gnw_mouse_show_addr);
                        r.ecx = col_(COL_7FEA);
                        r.ebx = col_(COL_RED);
                        r.edx = r.msg(you_opt_team_play != 0 ? MENU_MSG_NEED_TEAMS : MENU_MSG_NEED_TWO);
                        r.msg(MENU_MSG_PROBLEM);
                        r.call(game::misc_message_box_addr);
                        r.call(game::gnw_mouse_hide_addr);
                        refused = true;
                    }
                }
                if (!refused) {
                    r.eax = FLOW_SND_ADVANCE;
                    r.call(game::tunes_play_addr);
                    f.done = 1;
                    r.call(game::net1_get_mode_addr);
                    if (r.eax == 2) {
                        r.eax = MENU_KEY_NET_START;
                        r.call(game::net1_send_key_addr);
                        r.call(game::net1_service_addr);
                    }
                }
            }
        }
        // 0x411c93
        if (flow_game_state != 0) f.done = 1;
    } while (f.done == 0);

exit_:
    // 0x411cad
    if (flow_game_state != 0) {
        r.call(game::net1_get_mode_addr);
        if (r.eax == 2) r.call(game::net1_send_game_closed_addr);
        r.call(game::net1_get_mode_addr);
        if (r.eax == 1) r.call(game::net1_send_leave_addr);
        r.call(game::net1_service_addr);
    } else {
        r.call(game::net1_send_start_locations_addr);
        r.call(game::net1_service_addr);
        r.call(game::options_match_setup_addr);
    }
    return r.call(game::campaign_end_addr);
}

// ---- misc_text_viewer 0x41302d ----------------------------------------------------------------------------------
// The modal text viewer (menu_lib.h A..E): a 0x258 x 0x1b8 window (2 rands), the file read twice (count, then
// keep: tabs to 4-column stops with one extra column each -- the stops drift; <IMG name> tags load name.plt, the
// 100th loaded picture is fatal), 5 buttons, the scroll loop (UNSIGNED keys) and the clean-up. Window -1 -> EAX -1.
// Else EAX = the last mem_free's (pictures) or gnw_window_destroy's (no picture array).
// The whole 0x400-byte frame is kept at the original's offsets: a 253-char line + a tab leaves `out` unterminated
// (mem_strdup reads on into `buf`), such a line overflows `line` in the draw loop onto idx / rows / ..., and a
// > 95-char tag overflows `tmp` onto q / c / out.
#pragma pack(push, 1)
struct ViewerFrame {                 // ebp-0x400 .. ebp
    int32_t cut;                     // -0x400
    int32_t ch;                      // -0x3fc
    int32_t cw;                      // -0x3f8
    int32_t dy;                      // -0x3f4
    int32_t x0;                      // -0x3f0
    uint32_t src;                    // -0x3ec
    int32_t y;                       // -0x3e8
    int32_t w;                       // -0x3e4
    int32_t x;                       // -0x3e0
    uint32_t tag;                    // -0x3dc
    char line[0x100];                // -0x3d8
    int32_t idx;                     // -0x2d8
    int32_t rows;                    // -0x2d4
    int32_t rows_tmp;                // -0x2d0
    char tmp[0x64];                  // -0x2cc "%s.plt"
    uint32_t q;                      // -0x268
    uint8_t c;                       // -0x264 (one byte written)
    uint8_t c_pad[3];
    char out[0x100];                 // -0x260 the expanded line
    char buf[0x100];                 // -0x160 fgets
    uint32_t fname;                  // -0x60
    int32_t n;                       // -0x5c
    uint32_t lines;                  // -0x58 char*[count]
    int32_t count;                   // -0x54
    int32_t r;                       // -0x50
    int32_t i;                       // -0x4c
    int32_t key;                     // -0x48
    int32_t col;                     // -0x44
    int32_t pass;                    // -0x40
    int32_t top;                     // -0x3c
    int32_t win;                     // -0x38
    uint32_t p;                      // -0x34
    uint32_t o;                      // -0x30
    uint32_t f;                      // -0x2c FILE*
    int32_t text_w;                  // -0x28
    int32_t visible;                 // -0x24
    uint32_t fb;                     // -0x20
    int32_t redraw;                  // -0x1c
    int32_t done;                    // -0x18
    int32_t was_hidden;              // -0x14
    uint32_t imgs;                   // -0x10 menu_viewer_img[100]
    uint32_t img_cur;                // -0xc
    int32_t img_cap;                 // -8
    int32_t img_count;               // -4
};
#pragma pack(pop)
static_assert(sizeof(ViewerFrame) == 0x400, "viewer frame");
static_assert(offsetof(ViewerFrame, line) == 0x400 - 0x3d8, "viewer line");
static_assert(offsetof(ViewerFrame, tmp) == 0x400 - 0x2cc, "viewer tmp");
static_assert(offsetof(ViewerFrame, out) == 0x400 - 0x260, "viewer out");
static_assert(offsetof(ViewerFrame, buf) == 0x400 - 0x160, "viewer buf");
static_assert(offsetof(ViewerFrame, fname) == 0x400 - 0x60, "viewer fname");

const uint32_t VIEWER_FILE = 0x458fb0;               // "misc.c"
const uint32_t S_IMG = 0x459114;                     // "<IMG"

inline menu_viewer_img* img_(const ViewerFrame& v, int32_t i) {
    return (menu_viewer_img*)(v.imgs + ((uint32_t)i << 5));
}

uint32_t misc_text_viewer_(const WatcomArgs& a) {
    Regs r = {a.eax, a.edx, a.ebx, a.ecx};
    static_assert(sizeof(menu_viewer_img) == 0x20, "img");
    ViewerFrame v = {};                              // the original's frame is uninitialised; every read is after a write
    const uint32_t white_addr = COL_WHITE;
    v.fname = r.eax;

    // A. the window
    {
        const uint32_t s[2] = {0x100, 4};
        r.ecx = 0x1b8;
        r.ebx = 0x258;
        r.edx = 0x14;
        r.eax = 0x14;
        v.win = (int32_t)r.call_s(game::gnw_window_create_addr, 2, s);
    }
    if (v.win == -1) return r.eax;

    // B. the file
    v.img_cap = (int32_t)MENU_VIEWER_IMGS;
    v.img_count = 0;
    r.ecx = 0x2b9;
    r.ebx = VIEWER_FILE;
    r.edx = (uint32_t)v.img_cap;
    r.eax = 0x20;
    v.imgs = r.call(game::mem_calloc_addr);
    r.eax = v.imgs;
    v.img_cur = r.eax;
    r.edx = 0x458fad;                                // "rt"
    r.eax = v.fname;
    v.f = r.call(game::fopen_addr);
    if (v.f != 0) {
        v.count = 0;
        for (v.pass = 1; v.pass <= 2; r.eax = (uint32_t)v.pass, v.pass++) {
            r.eax = v.f;
            r.call(game::rewind_addr);
            v.n = 0;
            do {
                v.buf[0] = 0;
                r.ebx = v.f;
                r.edx = 0xff;
                r.eax = u(v.buf);
                r.call(game::fgets_addr);
                if (v.buf[0] != 0) {
                    r.edx = 0x0a;
                    r.eax = u(v.buf);
                    v.p = r.call(game::strchr_addr);
                    if (v.p != 0) {
                        r.eax = v.p;
                        *(char*)v.p = 0;
                    }
                    if (v.pass == 2) {
                        // PROCESS
                        if (v.buf[0] == 0) {
                            r.edx = 0x459112;        // " "
                            r.eax = u(v.buf);
                            r.call(game::strcat_addr);
                        }
                        v.col = 0;
                        r.eax = u(v.buf);
                        v.p = r.eax;
                        r.eax = u(v.out);
                        v.o = r.eax;
                        r.ebx = 0x100;
                        r.edx = 0;
                        r.eax = u(v.out);
                        r.call(game::memset_addr);
                        for (;;) {
                            r.eax = v.p;
                            if (*(char*)v.p == 0) break;
                            r.eax = (r.eax & 0xffffff00u) | *(uint8_t*)v.p;
                            v.c = *(uint8_t*)v.p;
                            if (v.c == '\t') {
                                do {
                                    r.eax = v.o++;
                                    *(char*)r.eax = ' ';
                                    r.eax = (uint32_t)v.col++;
                                } while (v.col & 3);
                            } else {
                                r.edx = v.o++;
                                r.eax = v.p;
                                r.eax = (r.eax & 0xffffff00u) | *(uint8_t*)r.eax;
                                *(char*)r.edx = (char)r.eax;
                            }
                            r.eax = v.p++;
                            r.eax = (uint32_t)v.col++;
                            if (!(v.col < 0xff)) break;
                        }
                        r.ebx = 0x2e2;
                        r.edx = VIEWER_FILE;
                        r.eax = u(v.out);
                        r.edx = r.call(game::mem_strdup_addr);
                        r.eax = ((uint32_t)v.n << 2) + v.lines;
                        *(uint32_t*)r.eax = r.edx;
                        r.edx = S_IMG;
                        r.eax = u(v.out);
                        v.q = r.call(game::strstr_addr);
                        while (v.q != 0) {
                            v.q += 4;
                            r.edx = '>';
                            r.eax = v.q;
                            v.p = r.call(game::strchr_addr);
                            if (v.p != 0) {
                                r.eax = v.p++;
                                *(char*)r.eax = 0;
                            }
                            r.ebx = 0x13;
                            r.edx = v.q;
                            r.eax = v.img_cur;
                            r.call(game::strncpy_addr);
                            {
                                const uint32_t s[3] = {u(v.tmp), 0x459119, v.q};   // "%s.plt"
                                r.eax = u(v.tmp);
                                r.cdecl_(game::sprintf_addr, 3, s);
                            }
                            r.ebx = v.img_cur + 0x1c;
                            r.edx = v.img_cur + 0x18;
                            r.eax = u(v.tmp);
                            r.call(game::misc_data_path_addr);       // keeps EDX / EBX: &w, &h
                            r.edx = r.call(game::graf_load_picture_addr);
                            r.eax = v.img_cur;
                            ((menu_viewer_img*)r.eax)->pic = (uint8_t*)r.edx;
                            r.eax = v.img_cur;
                            if (((menu_viewer_img*)r.eax)->pic != 0) {
                                r.eax = v.img_cur;
                                v.img_cur += 0x20;
                                r.eax = (uint32_t)v.img_count++;
                                r.eax = (uint32_t)v.img_count;
                                if (v.img_count >= v.img_cap) {
                                    r.eax = 0x459120;        // "numimgs >= maximgs"
                                    r.call(game::clue_addr);
                                    r.eax = 10;
                                    r.call(game::misc_fatal_exit_addr);   // FATAL (does not return)
                                }
                            }
                            r.eax = v.p;
                            v.q = r.eax;
                        }
                    }
                    r.eax = (uint32_t)v.n++;
                }
                r.eax = v.f;
            } while ((*(uint8_t*)(v.f + 0xc) & 0x10) == 0);   // until EOF (an error without EOF loops forever)
            if (v.pass == 1) {
                r.eax = (uint32_t)v.n;
                v.count = (int32_t)r.eax;
                r.ecx = 0x304;
                r.ebx = VIEWER_FILE;
                r.edx = (uint32_t)v.count;
                r.eax = 4;
                v.lines = r.call(game::mem_calloc_addr);
            }
        }
        r.eax = v.f;
        r.call(game::fclose_addr);
    } else {
        r.ecx = 0x30a;
        r.ebx = VIEWER_FILE;
        r.edx = 2;
        r.eax = 4;
        v.lines = r.call(game::mem_calloc_addr);
        r.ebx = 0x30b;
        r.edx = VIEWER_FILE;
        r.eax = 0x459133;                            // "unable to open file:"
        r.edx = r.call(game::mem_strdup_addr);
        r.eax = v.lines;
        *(uint32_t*)r.eax = r.edx;
        r.ebx = 0x30c;
        r.edx = VIEWER_FILE;
        r.eax = v.fname;
        r.edx = r.call(game::mem_strdup_addr);
        r.eax = v.lines;
        *(uint32_t*)(r.eax + 4) = r.edx;
        v.count = 2;
    }

    // C. buffer, page size, buttons
    r.eax = (uint32_t)v.win;
    v.fb = r.call(game::gnw_window_get_buffer_addr);
    v.text_w = 0x214;
    r.call(graf_text_height_proc);
    r.ebx = r.eax;
    r.eax = 0x158;
    r.idiv((int32_t)r.ebx);                          // font height 0 faults, as the original
    v.visible = (int32_t)r.eax;
    {
        struct Btn { uint32_t x, press, label; };
        static const Btn btns[5] = {{0x1e, MENU_KEY_UP, 0x459148},      // "\x18"
                                    {0x3c, MENU_KEY_DOWN, 0x45914a},    // "\x19"
                                    {0x78, MENU_KEY_PGUP, 0x45914c},    // "Page \x18"
                                    {0xbe, MENU_KEY_PGDN, 0x459153},    // "Page \x19"
                                    {0x204, FLOW_KEY_ESC, 0x45915a}};   // "Done"
        for (int k = 0; k < 5; k++) {
            const uint32_t s[5] = {0xffffffffu, btns[k].press, 0xffffffffu, btns[k].label, 0};
            r.eax = btns[k].label;
            r.ecx = 0xffffffffu;
            r.ebx = 0x184;
            r.edx = btns[k].x;
            r.eax = (uint32_t)v.win;
            r.call_s(game::gnw_button_create_text_addr, 5, s);
        }
    }
    v.top = 0;
    v.redraw = 1;
    v.done = 0;
    v.was_hidden = (int32_t)r.call(game::gnw_mouse_hidden_addr);
    if (v.was_hidden != 0) r.call(game::gnw_mouse_show_addr);

    // D. the loop
    do {
        if (v.redraw != 0) {
            r.eax = (uint32_t)v.win;
            r.call(game::graf_window_fill_frame_addr);
            r.eax = (uint32_t)(v.count - v.top);
            if ((int32_t)r.eax > v.visible) {
                r.eax = (uint32_t)v.visible;
                v.rows_tmp = (int32_t)r.eax;
            } else {
                r.eax = (uint32_t)(v.count - v.top);
                v.rows_tmp = (int32_t)r.eax;
            }
            r.eax = (uint32_t)v.rows_tmp;
            v.rows = (int32_t)r.eax;
            for (v.r = -16; r.eax = (uint32_t)v.rows + 16, (int32_t)r.eax > v.r; r.eax = (uint32_t)v.r, v.r++) {
                r.eax = (uint32_t)v.top + (uint32_t)v.r;
                v.idx = (int32_t)r.eax;
                if (v.idx < 0) continue;
                r.eax = (uint32_t)v.idx;
                if (!((int32_t)r.eax < v.count)) continue;
                r.edx = (uint32_t)v.top + (uint32_t)v.r;
                r.edx = (r.edx << 2) + v.lines;
                r.edx = *(uint32_t*)r.edx;
                r.eax = u(v.line);
                r.call(game::strcpy_addr);
                r.edx = S_IMG;
                r.eax = u(v.line);
                v.tag = r.call(game::strstr_addr);
                if (v.tag == 0) {
                    // 0x41386b: a plain line
                    if (v.r < 0) continue;
                    r.eax = (uint32_t)v.r;
                    if (!((int32_t)r.eax < v.rows)) continue;
                    const uint32_t white = col_(white_addr);
                    r.eax = white;
                    r.eax = (uint32_t)v.win;
                    r.ecx = r.call(game::gnw_window_get_width_addr);
                    r.ebx = (uint32_t)v.text_w;
                    r.eax = (((uint32_t)v.top + (uint32_t)v.r) << 2) + v.lines;
                    r.edx = *(uint32_t*)r.eax;
                    r.call(graf_text_height_proc);
                    uint32_t esi = (uint32_t)v.r * r.eax;
                    r.eax = (uint32_t)v.win;
                    r.call(game::gnw_window_get_width_addr);
                    esi += 0x22;
                    r.eax *= esi;
                    esi = v.fb + 0x22;
                    r.eax += esi;
                    const uint32_t s[1] = {white};
                    r.call_s(graf_text_to_buf_proc, 1, s);
                    continue;
                }
                v.x = 0x22;
                r.eax = (uint32_t)v.text_w;
                v.w = (int32_t)r.eax;
                do {
                    // 0x413567
                    if (v.tag != 0) {
                        r.eax = v.tag;
                        *(char*)v.tag = 0;
                        v.tag += 4;
                        r.edx = '>';
                        r.eax = v.tag;
                        v.p = r.call(game::strchr_addr);
                        if (v.p != 0) {
                            r.eax = v.p++;
                            *(char*)r.eax = 0;
                        }
                    } else {
                        v.p = 0;
                    }
                    r.call(graf_text_height_proc);
                    r.eax *= (uint32_t)v.r;
                    r.eax += 0x22;
                    v.y = (int32_t)r.eax;
                    if (v.r >= 0) {
                        r.eax = (uint32_t)v.r;
                        if ((int32_t)r.eax < v.rows) {
                            const uint32_t white = col_(white_addr);
                            r.eax = white;
                            r.eax = (uint32_t)v.win;
                            r.ecx = r.call(game::gnw_window_get_width_addr);
                            r.ebx = (uint32_t)v.w;
                            r.edx = u(v.line);
                            r.eax = (uint32_t)v.win;
                            r.call(game::gnw_window_get_width_addr);
                            r.eax *= (uint32_t)v.y;
                            const uint32_t esi = v.fb + (uint32_t)v.x;
                            r.eax += esi;
                            const uint32_t s[1] = {white};
                            r.call_s(graf_text_to_buf_proc, 1, s);
                        }
                    }
                    r.eax = u(v.line);
                    r.call(graf_text_width_proc);
                    v.x += (int32_t)r.eax;
                    r.eax = u(v.line);
                    r.call(graf_text_width_proc);
                    v.w -= (int32_t)r.eax;
                    if (v.tag != 0) {
                        for (v.i = 0; r.eax = (uint32_t)v.i, v.i < v.img_count; r.eax = (uint32_t)v.i, v.i++) {
                            r.edx = v.tag;
                            r.eax = u(img_(v, v.i));
                            r.call(game::strcmp_addr);
                            if (r.eax != 0) continue;
                            // IMAGE 0x413678
                            r.eax = u(img_(v, v.i));
                            r.eax = u(img_(v, v.i)->pic);
                            v.src = r.eax;
                            r.eax = (uint32_t)v.x;
                            v.x0 = (int32_t)r.eax;
                            r.edx = u(img_(v, v.i));
                            r.call(graf_text_height_proc);             // keeps EDX = &img
                            r.edx = (uint32_t)((menu_viewer_img*)r.edx)->h;
                            r.edx -= r.eax;
                            r.eax = (uint32_t)((int32_t)r.edx / 2);   // sar 31; sub; sar 1
                            r.edx = (uint32_t)((int32_t)r.edx >> 31);
                            r.edx = (uint32_t)v.y - r.eax;
                            v.dy = (int32_t)r.edx;
                            r.eax = (uint32_t)img_(v, v.i)->w;
                            v.cw = (int32_t)r.eax;
                            r.eax = (uint32_t)img_(v, v.i)->h;
                            v.ch = (int32_t)r.eax;
                            r.eax = (uint32_t)v.dy + (uint32_t)v.ch;
                            if ((int32_t)r.eax < 0x22) break;
                            r.eax = (uint32_t)v.win;
                            r.call(game::gnw_window_get_height_addr);
                            r.eax -= 0x3e;
                            if ((int32_t)r.eax < v.dy) break;
                            if (v.dy < 0x22) {
                                r.eax = 0x22u - (uint32_t)v.dy;
                                v.cut = (int32_t)r.eax;
                                r.eax = u(img_(v, v.i));
                                r.edx = (uint32_t)v.cut * (uint32_t)img_(v, v.i)->w;
                                r.eax = r.edx;
                                v.src += r.eax;
                                r.eax = (uint32_t)v.cut;
                                v.ch -= (int32_t)r.eax;
                                v.dy = 0x22;
                            }
                            r.eax = (uint32_t)v.cw;
                            if ((int32_t)r.eax > v.w) {
                                r.eax = (uint32_t)v.w;
                                v.cw = (int32_t)r.eax;
                            }
                            r.eax = (uint32_t)v.win;
                            r.call(game::gnw_window_get_height_addr);
                            r.edx = (uint32_t)v.dy + (uint32_t)v.ch;
                            r.eax -= 0x3e;
                            if ((int32_t)r.edx > (int32_t)r.eax) {
                                r.eax = (uint32_t)v.win;
                                r.call(game::gnw_window_get_height_addr);
                                r.eax -= 0x3e;
                                r.eax -= (uint32_t)v.dy;
                                v.ch = (int32_t)r.eax;
                            }
                            r.eax = (uint32_t)v.win;
                            const uint32_t ww = r.call(game::gnw_window_get_width_addr);
                            r.eax = (uint32_t)v.win;
                            r.call(game::gnw_window_get_width_addr);
                            r.eax *= (uint32_t)v.dy;
                            r.edx = v.fb + (uint32_t)v.x0;
                            r.eax += r.edx;
                            const uint32_t dst = r.eax;
                            r.eax = u(img_(v, v.i));
                            const uint32_t pitch = (uint32_t)img_(v, v.i)->w;
                            const uint32_t s[6] = {v.src, (uint32_t)v.cw, (uint32_t)v.ch, pitch, dst, ww};
                            r.eax = v.src;
                            r.cdecl_(game::gnw_trans_buf_to_buf_addr, 6, s);
                            r.eax = (uint32_t)img_(v, v.i)->w;
                            v.x += (int32_t)r.eax;
                            r.eax = (uint32_t)img_(v, v.i)->w;
                            v.w -= (int32_t)r.eax;
                            break;
                        }
                    }
                    // 0x413820
                    if (v.p != 0) {
                        r.edx = v.p;
                        r.eax = u(v.line);
                        r.call(game::strcpy_addr);
                        if (v.tag != 0) {
                            r.edx = S_IMG;
                            r.eax = u(v.line);
                            v.tag = r.call(game::strstr_addr);
                        }
                    } else {
                        v.tag = 0;
                    }
                } while (v.p != 0);
            }
            r.eax = (uint32_t)v.win;
            r.call(game::gnw_window_refresh_addr);
            v.redraw = 0;
        }
        v.key = (int32_t)r.call(game::menu_get_key_addr);
        switch ((uint32_t)v.key) {                   // UNSIGNED compare chain 0x4138e5
        case FLOW_KEY_ENTER:
        case FLOW_KEY_ESC:
            v.done = 1;
            break;
        case MENU_KEY_PGUP:
        case MENU_KEY_LEFT:                          // 0x413978
            r.eax = (uint32_t)v.visible - 1;
            v.top -= (int32_t)r.eax;
            if (v.top < 0) v.top = 0;
            r.eax = (uint32_t)v.redraw++;
            break;
        case MENU_KEY_RIGHT:
        case MENU_KEY_PGDN:                          // 0x413997
            r.eax = (uint32_t)v.visible - 1;
            v.top += (int32_t)r.eax;
            r.eax = (uint32_t)(v.count - v.visible);
            if ((int32_t)r.eax < v.top) {
                r.eax = (uint32_t)(v.count - v.visible);
                v.top = (int32_t)r.eax;
            }
            if (v.top < 0) v.top = 0;
            r.eax = (uint32_t)v.redraw++;
            break;
        case MENU_KEY_UP:                            // 0x4139c7
            if (v.top != 0) {
                r.eax = (uint32_t)v.top--;
                r.eax = (uint32_t)v.redraw++;
            }
            break;
        case MENU_KEY_DOWN:                          // 0x4139db
            r.eax = (uint32_t)v.top++;
            r.eax = (uint32_t)(v.count - v.visible);
            if ((int32_t)r.eax < v.top) {
                r.eax = (uint32_t)(v.count - v.visible);
                v.top = (int32_t)r.eax;
            }
            if (v.top < 0) v.top = 0;
            r.eax = (uint32_t)v.redraw++;
            break;
        default:
            break;
        }
    } while (v.done == 0);

    // E. clean-up
    if (v.was_hidden != 0) r.call(game::gnw_mouse_hide_addr);
    for (v.r = 0; r.eax = (uint32_t)v.r, v.r < v.count; r.eax = (uint32_t)v.r, v.r++) {
        r.ebx = 0x3bd;
        r.edx = VIEWER_FILE;
        r.eax = *(uint32_t*)(((uint32_t)v.r << 2) + v.lines);
        r.call(game::mem_free_addr);
    }
    r.ebx = 0x3bf;
    r.edx = VIEWER_FILE;
    r.eax = v.lines;
    r.call(game::mem_free_addr);
    r.eax = (uint32_t)v.win;
    r.call(game::gnw_window_destroy_addr);
    if (v.imgs != 0) {
        for (v.r = 0; r.eax = (uint32_t)v.r, v.r < v.img_count; r.eax = (uint32_t)v.r, v.r++) {
            r.eax = u(img_(v, v.r));
            if (img_(v, v.r)->pic == 0) continue;
            r.ebx = 0x3c7;
            r.edx = VIEWER_FILE;
            r.eax = u(img_(v, v.r)->pic);
            r.call(game::mem_free_addr);
            r.eax = u(img_(v, v.r));
            img_(v, v.r)->pic = 0;
        }
        r.ebx = 0x3cb;
        r.edx = VIEWER_FILE;
        r.eax = v.imgs;
        r.call(game::mem_free_addr);
        v.imgs = 0;
    }
    return r.eax;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(game_main) { return game_main_(a); }
ADAPTER(intro_play) { return intro_play_(a); }
ADAPTER(menu_show_splash) { return menu_show_splash_(a); }
ADAPTER(menu_main) { return menu_main_(a); }
ADAPTER(menu_player_setup) { return menu_player_setup_(a); }
ADAPTER(misc_text_viewer) { return misc_text_viewer_(a); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

PORT_FN(game_main, game_main_in, 0, fp_heap, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(intro_play, intro_play_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(menu_show_splash, menu_show_splash_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(menu_main, menu_main_in, 0, fp_heap, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(menu_player_setup, menu_player_setup_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(misc_text_viewer, misc_text_viewer_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
