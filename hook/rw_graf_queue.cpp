// bmport -- rewrites from graf.c (the game's drawing module): set-up and shut-down, the draw queue, presenting
// a frame and the palette setters. The data and the per-frame cycle are described in graf_lib.h.
//
//   graf_init / graf_exit             the main window, the background, the queue, the remap tables, color.pal
//   graf_queue_frame*                 append one request to graf_queue (fatal past GRAF_QUEUE_MAX)
//   graf_draw_frame_player            re-queues a PLAYER request as a REMAP one with that player's table
//   graf_draw_sequence_by_name        queues frame 0 of a named ANI sequence
//   graf_flush_queue / graf_present   draw the queue in order (and refresh the main window)
//   graf_restore_palette / _apply_palette / _black_palette / _show_picture   gnw_set_system_palette
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "graf_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }

void clue_(uint32_t s) { watcall(game::clue_addr, s); }
void fatal_(uint32_t code) { watcall(game::misc_fatal_exit_addr, code); }
uint32_t mem_free_(uint32_t p, uint32_t line) { return watcall(game::mem_free_addr, p, GRAF_FILE_TAG, line); }

// graf_exit (0x41495a, registered by graf_init): frees the ten remap tables (always -- mem_free of a null
// pointer is mem_free's fatal "free of NULL" + exit(1), so a second graf_exit dies there) and zeroes them;
// then the background, the field bitmap, the queue and the dialog picture when set, each zeroed; destroys
// the main window and sets it to -1. (EAX: gnw_window_destroy's leftover.)
uint32_t graf_exit_() {
    for (int32_t i = 0; i < GRAF_PLAYERS; i++) {
        mem_free_(u(graf_remap_tables[i]), 0x3e);
        graf_remap_tables[i] = 0;
    }
    if (graf_background) {
        mem_free_(u(graf_background), 0x42);
        graf_background = 0;
    }
    if (graf_field_bitmap) {
        mem_free_(u(graf_field_bitmap), 0x46);
        graf_field_bitmap = 0;
    }
    if (graf_queue) {
        mem_free_(u(graf_queue), 0x4a);
        graf_queue = 0;
    }
    if (graf_dialog_pic) {
        mem_free_(u(graf_dialog_pic), 0x4e);
        graf_dialog_pic = 0;
    }
    const uint32_t r = watcall(game::gnw_window_destroy_addr, (uint32_t)graf_main_window);
    graf_main_window = -1;
    return r;
}

// graf_init (0x414df4): GNW windowing (gnw_win_init's result to the debug log), no pause key, the mouse shown
// and hidden; the dialog picture (missing: clue + fatal 0x1e, and on); the queue (0x2580 bytes, empty);
// color.pal from the cwd into graf_palette (entry 0 forced black) and its copy graf_saved_palette (skipped
// when it won't open); W x H = 640 x 480; the main window (failure: debug line + exit(1)); the background
// (calloc); pitch / rows; target = the window buffer, cleared; clip = the screen; ten zeroed remap tables,
// table 0 then filled with i+3 for i != 0 (byte, wraps); every player's table from value_get (called blue,
// green, red); font 6; graf_exit registered. (EAX: misc_register_deinit's.)
uint32_t graf_init_() {
    const uint32_t wi = watcall(game::gnw_win_init_addr, 0x442e24, 0x44324c, 0);
    {
        const uint32_t args[2] = {0x45918c, wi};
        cdecl_call(game::gnw_debug_print_addr, 2, args);
    }
    watcall(game::gnw_register_pause_addr, 0xffffffff, 0);
    watcall(game::gnw_mouse_show_addr);
    watcall(game::gnw_mouse_hide_addr);
    // misc_data_path keeps EDX/EBX, so they arrive at graf_load_picture as the out-pointers
    const uint32_t path = watcall(game::misc_data_path_addr, 0x4591a4, 0x460bb4, 0x460bb8);
    graf_dialog_pic = (uint8_t*)watcall(game::graf_load_picture_addr, path, 0x460bb4, 0x460bb8);
    if (!graf_dialog_pic) {
        clue_(0x4591ad);
        fatal_(GRAF_FATAL_NO_DIALOG_PIC);
    }
    graf_queue = (graf_queue_entry*)watcall(game::mem_malloc_addr, GRAF_QUEUE_BYTES, GRAF_FILE_TAG, 0xc3);
    graf_queue_count = 0;
    const uint32_t fp = watcall(game::fopen_addr, 0x4591b2, 0x459186);          // "color.pal", "rb"
    if (fp) {
        watcall(game::fread_addr, u(graf_palette), 3, 0x100, fp);
        graf_palette[0] = 0;
        graf_palette[1] = 0;
        graf_palette[2] = 0;
        watcall(game::fclose_addr, fp);
        watcall(game::memcpy_addr, u(graf_saved_palette), u(graf_palette), 0x300);
    }
    graf_screen_w = 0x280;
    graf_screen_h = 0x1e0;
    {
        const uint32_t args[2] = {graf_rgb555_to_index[0], 1};
        graf_main_window = (int32_t)watcall_stack(game::gnw_window_create_addr, 2, args, 0, 0,
                                                  (uint32_t)graf_screen_w, (uint32_t)graf_screen_h);
    }
    if (graf_main_window == -1) {
        const uint32_t fmt = 0x4591bc;
        cdecl_call(game::gnw_debug_print_addr, 1, &fmt);
        watcall(game::exit_addr, 1);
    }
    graf_background = (uint8_t*)watcall(game::mem_calloc_addr, (uint32_t)graf_screen_w, (uint32_t)graf_screen_h,
                                        GRAF_FILE_TAG, 0xdb);
    graf_pitch = graf_screen_w;
    graf_target_height = graf_screen_h;
    const uint32_t t = watcall(game::graf_target_window_addr, (uint32_t)graf_screen_h);   // (EAX = H, unused)
    watcall(game::graf_clear_target_addr, t);                                            // (EAX unused)
    graf_clip_x0 = 0;
    graf_clip_y0 = 0;
    graf_clip_x1 = graf_screen_w;
    graf_clip_y1 = graf_screen_h;
    for (int32_t i = 0; i < GRAF_PLAYERS; i++) {
        graf_remap_tables[i] = (uint8_t*)watcall(game::mem_malloc_addr, 0x100, GRAF_FILE_TAG, 0xe9);
        watcall(game::memset_addr, u(graf_remap_tables[i]), 0, 0x100);
    }
    uint8_t* p = graf_remap_tables[0];
    for (int32_t i = 0; i < 0x100; i++, p++)
        if (i != 0) *p = (uint8_t)((uint8_t)i + 3);
    for (int32_t n = 0; n < GRAF_PLAYERS; n++) {
        const uint32_t blue = watcall(game::value_get_addr, (uint32_t)(n * 5 + GRAF_VALUE_REMAP_BASE + 2));
        const uint32_t green = watcall(game::value_get_addr, (uint32_t)(n * 5 + GRAF_VALUE_REMAP_BASE + 1));
        const uint32_t red = watcall(game::value_get_addr, (uint32_t)(n * 5 + GRAF_VALUE_REMAP_BASE));
        const uint32_t args[1] = {0};
        watcall_stack(game::graf_make_remap_addr, 1, args, (uint32_t)n, red, green, blue);
    }
    watcall(game::gnw_text_font_addr, 6);
    return watcall(game::misc_register_deinit_addr, game::graf_exit_addr);
}

// The next queue slot: count++ first, THEN count > 400 -> clue("numgrafreqs") + fatal 0x0a (and on, writing
// slot `count - 1`, past the allocation when it was 400).
graf_queue_entry* queue_slot() {
    const int32_t i = graf_queue_count++;
    graf_queue_entry* e = (graf_queue_entry*)((uint8_t*)graf_queue + i * (int32_t)sizeof(graf_queue_entry));
    if (graf_queue_count > (int32_t)GRAF_QUEUE_MAX) {
        clue_(0x4591d2);
        fatal_(GRAF_FATAL_QUEUE);
    }
    return e;
}

// graf_queue_frame (0x415920): a PLAIN request (type, x, y, frameno; +0x10/+0x14 untouched). EAX: frameno.
uint32_t graf_queue_frame_(int32_t x, int32_t y, int32_t frameno) {
    graf_queue_entry* e = queue_slot();
    e->type = GRAF_REQ_PLAIN;
    e->x = x;
    e->y = y;
    e->frameno = frameno;
    return (uint32_t)frameno;
}

// graf_queue_frame_solid (0x415999): a SOLID request (+0x10 = the colour dword; +0x14 untouched). EAX: colour.
uint32_t graf_queue_frame_solid_(int32_t x, int32_t y, int32_t frameno, uint32_t color) {
    graf_queue_entry* e = queue_slot();
    e->type = GRAF_REQ_SOLID;
    e->x = x;
    e->y = y;
    e->frameno = frameno;
    e->color = (int32_t)color;
    return color;
}

// graf_queue_frame_remap (0x415a1c): a REMAP request (+0x14 = the table; +0x10 untouched). EAX: the table.
uint32_t graf_queue_frame_remap_(int32_t x, int32_t y, int32_t frameno, uint32_t table) {
    graf_queue_entry* e = queue_slot();
    e->type = GRAF_REQ_REMAP;
    e->x = x;
    e->y = y;
    e->frameno = frameno;
    e->remap = (uint8_t*)table;
    return table;
}

// graf_queue_frame_player (0x415a9f): a PLAYER request (+0x10 = the player, unclamped; +0x14 untouched).
// EAX: the player.
uint32_t graf_queue_frame_player_(int32_t x, int32_t y, int32_t frameno, uint32_t player) {
    graf_queue_entry* e = queue_slot();
    e->type = GRAF_REQ_PLAYER;
    e->x = x;
    e->y = y;
    e->frameno = frameno;
    e->color = (int32_t)player;
    return player;
}

// graf_draw_frame_player (0x4158cf): draws nothing -- clamps the player to 0..9 (signed) and queues a REMAP
// request with that player's table (drawn later in the same flush). EAX: graf_queue_frame_remap's (the table).
uint32_t graf_draw_frame_player_(int32_t x, int32_t y, int32_t frameno, int32_t player) {
    if (player < 0) player = 0;
    if (player >= GRAF_PLAYERS) player = 9;
    return watcall(game::graf_queue_frame_remap_addr, (uint32_t)x, (uint32_t)y, (uint32_t)frameno,
                   u(graf_remap_tables[player]));
}

// graf_draw_sequence_by_name (0x41735a): queues (graf_queue_frame) frame 0 of the named sequence
// (ani_find_sequence -- a name not there loops for ever or is fatal there -- then ani_seqno_to_frameno(seq, 0)).
// EAX: graf_queue_frame's.
uint32_t graf_draw_sequence_by_name_(int32_t x, int32_t y, uint32_t name) {
    const uint32_t seq = watcall(game::ani_find_sequence_addr, name);
    const uint32_t frameno = watcall(game::ani_seqno_to_frameno_addr, seq, 0);
    return watcall(game::graf_queue_frame_addr, (uint32_t)x, (uint32_t)y, frameno);
}

// graf_flush_queue (0x415b22): every request in order, re-reading graf_queue_count each time (PLAYER requests
// append REMAP ones, drawn in the same loop); ++graf_draw_count per request; a type outside 0..3 (unsigned
// compare: negatives too) is skipped. Count zeroed at the end. EAX: the loop index at the exit test.
uint32_t graf_flush_queue_() {
    int32_t i = 0;
    graf_queue_entry* e = graf_queue;
    for (; i < graf_queue_count; i++, e++) {
        graf_draw_count++;
        switch ((uint32_t)e->type) {
        case GRAF_REQ_PLAIN:
            watcall(game::graf_draw_frame_addr, (uint32_t)e->x, (uint32_t)e->y, (uint32_t)e->frameno);
            break;
        case GRAF_REQ_SOLID:
            watcall(game::graf_draw_frame_solid_addr, (uint32_t)e->x, (uint32_t)e->y, (uint32_t)e->frameno,
                    (uint32_t)e->color);
            break;
        case GRAF_REQ_REMAP:
            watcall(game::graf_draw_frame_remap_addr, (uint32_t)e->x, (uint32_t)e->y, (uint32_t)e->frameno,
                    u(e->remap));
            break;
        case GRAF_REQ_PLAYER:
            watcall(game::graf_draw_frame_player_addr, (uint32_t)e->x, (uint32_t)e->y, (uint32_t)e->frameno,
                    (uint32_t)e->color);
            break;
        default:
            break;
        }
    }
    graf_queue_count = 0;
    return (uint32_t)i;
}

// graf_present (0x415c1f): ++graf_present_count, flush the queue, refresh the main window (the frame reaches
// the screen). EAX: gnw_window_refresh's leftover.
uint32_t graf_present_() {
    graf_present_count++;
    watcall(game::graf_flush_queue_addr);
    return watcall(game::gnw_window_refresh_addr, (uint32_t)graf_main_window);
}

// graf_restore_palette (0x4150bd): graf_palette = graf_saved_palette (game memcpy), then set it.
uint32_t graf_restore_palette_() {
    watcall(game::memcpy_addr, u(graf_palette), u(graf_saved_palette), 0x300);
    return watcall(game::gnw_set_system_palette_addr, u(graf_palette));
}

// graf_apply_palette (0x415c49): sets graf_palette (its EAX ignored).
uint32_t graf_apply_palette_() { return watcall(game::gnw_set_system_palette_addr, u(graf_palette)); }

// graf_black_palette (0x415c6d): sets an all-zero palette (a stack buffer cleared with the game's memset);
// graf_palette is not touched (its EAX ignored).
uint32_t graf_black_palette_() {
    uint8_t pal[0x300];
    watcall(game::memset_addr, u(pal), 0, 0x300);
    return watcall(game::gnw_set_system_palette_addr, u(pal));
}

// graf_show_picture (0x41522d): the raw picture (graf_load_picture_raw, w/h not used); graf_get_loaded_palette
// (EAX = the picture, as the original leaves it; ebx 0x300) copies datafile's (8-bit) palette into
// graf_palette; a copy of it shifted >> 2 is set as the system palette -- whether the picture loaded or not;
// then, if it loaded, W*H bytes of it go to the target (no size check) and it is freed.
// (EAX: mem_free's leftover, or gnw_set_system_palette's when nothing loaded.)
uint32_t graf_show_picture_(uint32_t name) {
    int32_t w = 0, h = 0;          // out-pointers for datafile_read_raw (never read back here)
    uint8_t pal[0x300];
    const uint32_t pic = watcall(game::graf_load_picture_raw_addr, name, u(&w), u(&h));
    const uint32_t src = watcall(game::graf_get_loaded_palette_addr, pic, 0, 0x300);
    watcall(game::memcpy_addr, u(pal), src, 0x300);
    for (int32_t i = 0; i < 0x300; i++) pal[i] = (uint8_t)(pal[i] >> 2);
    uint32_t r = watcall(game::gnw_set_system_palette_addr, u(pal));
    if (pic) {
        watcall(game::memcpy_addr, u(graf_target), pic, (uint32_t)(graf_screen_w * graf_screen_h));
        r = mem_free_(pic, 0x159);
    }
    return r;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(init) { (void)a; return graf_init_(); }
ADAPTER(exit) { (void)a; return graf_exit_(); }
ADAPTER(queue_frame) { return graf_queue_frame_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx); }
ADAPTER(queue_frame_solid) { return graf_queue_frame_solid_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx); }
ADAPTER(queue_frame_remap) { return graf_queue_frame_remap_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx); }
ADAPTER(queue_frame_player) { return graf_queue_frame_player_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, a.ecx); }
ADAPTER(draw_frame_player) {
    return graf_draw_frame_player_((int32_t)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx);
}
ADAPTER(draw_sequence_by_name) { return graf_draw_sequence_by_name_((int32_t)a.eax, (int32_t)a.edx, a.ebx); }
ADAPTER(flush_queue) { (void)a; return graf_flush_queue_(); }
ADAPTER(present) { (void)a; return graf_present_(); }
ADAPTER(restore_palette) { (void)a; return graf_restore_palette_(); }
ADAPTER(apply_palette) { (void)a; return graf_apply_palette_(); }
ADAPTER(black_palette) { (void)a; return graf_black_palette_(); }
ADAPTER(show_picture) { return graf_show_picture_(a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
// the queue slot the call takes (graf_queue[graf_queue_count] at entry)
static int fp_slot(const WatcomArgs&, PortRegion* r, int max) {
    if (max < 1) return 0;
    r[0] = {(uint8_t*)graf_queue + graf_queue_count * (int32_t)sizeof(graf_queue_entry), sizeof(graf_queue_entry)};
    return 1;
}

// Not shadowed: graf_init / graf_exit create / destroy the main window, show the mouse, register the exit
// handler and read color.pal; graf_present refreshes the main window to the screen; the palette setters and
// graf_show_picture change the display's palette.
PORT_FN(graf_init, init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_exit, exit_in, 0, fp_heap, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_queue_frame, queue_frame_in, 0, fp_slot, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(graf_queue_frame_solid, queue_frame_solid_in, 0, fp_slot, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_queue_frame_remap, queue_frame_remap_in, 0, fp_slot, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_queue_frame_player, queue_frame_player_in, 0, fp_slot, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_draw_frame_player, draw_frame_player_in, 0, fp_slot, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(graf_draw_sequence_by_name, draw_sequence_by_name_in, 0, fp_slot, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(graf_flush_queue, flush_queue_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_present, present_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_restore_palette, restore_palette_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_apply_palette, apply_palette_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_black_palette, black_palette_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(graf_show_picture, show_picture_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x57)
