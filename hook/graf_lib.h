// graf_lib.h -- shared description of graf.c's data (0x41495a-0x4175db, the graf_* functions in game_api.h;
// cfg_get_info 0x41739c sits in the range but is not graf.c's and is not described here), so every
// transcription of the graf_* functions uses the same names.
//
// WHAT IT IS
// graf.c draws the game on top of GNW (windows, buffers, text, palette) and ani.c (sprite frames). All its
// drawing is 8-bit, palette-indexed, into a "draw target": a W x H byte buffer (W = graf_screen_w = 640,
// H = graf_screen_h = 480) with pitch graf_pitch (= W). The target is either the main GNW window's buffer
// (graf_target_window) or the background copy (graf_target_background). Pieces:
//  - Pictures: graf_load_picture / _raw wrap datafile_read / datafile_read_raw (name, &w, &h) -> mem_malloc'd
//    pixels (remapped to the game palette / left raw). The callers copy W*H bytes and mem_free them.
//  - The background (graf_background, W*H, mem_calloc'd by graf_init): the static screen behind the sprites.
//    graf_load_background fills it from a picture, graf_save_screen copies the main window into it,
//    graf_restore_background copies it into the target (start of every frame).
//  - The field bitmap (graf_field_bitmap, W*H): the arena picture, loaded by graf_load_field_bitmap (fatal unless
//    exactly W x H); graf_restore_background_rect copies a rect of it into the target (dirty-cell repair).
//  - Frames: graf_draw_frame* draw an ANI frame (ani_frame_info: bitmap, width, height, hotspot) at x,y minus
//    the hotspot, clipped to graf_clip, through gnw_trans_buf_to_buf (index 0 = transparent). Plain: straight
//    from the frame bitmap (source pitch = frame width). Solid: every non-0 pixel -> one colour. Remap: every
//    non-0 pixel p -> table[p] (a table entry of 0 makes it transparent). Solid/remap build the clipped
//    rectangle in a temporary mem_malloc'd buffer (pitch = clipped width) and free it after the blit.
//  - The draw queue (graf_queue, GRAF_QUEUE_MAX entries of 0x18 bytes, graf_queue_count used): graf_queue_frame*
//    append a request; graf_flush_queue draws them in order and empties the queue.
//  - Player colours: ten remap tables (graf_remap_tables[10], 256 bytes each) built by graf_make_remap from
//    per-player red/green/blue percentages (graf_remap_red/green/blue[10], 0..100): every "green" palette
//    colour (g > r and g > b) is re-tinted and matched to the nearest palette entry; other colours map to
//    themselves. Cached in "<n>.rmp" files (graf_rmp_file) in the current directory.
//  - Palettes: graf_palette (768 bytes, the current palette), graf_saved_palette (graf_init's copy of
//    color.pal). Set with gnw_set_system_palette.
//  - Text: graf_print renders a string with a 1-pixel outline into a temporary buffer and blits it into a GNW
//    window's buffer; graf_print_boxed / graf_print_centered_v wrap it or GNW's window text.
//  - Nine-slice: graf_blit_nine_slice tiles a picture cut in 3x3 across a buffer; graf_window_fill_frame
//    fills a GNW window with graf_dialog_pic (the dialog background loaded by graf_init).
//  - The remap debug window (graf_remap_win*): a GNW window with arrow buttons to change one player's
//    percentages and rebuild its table live; graf_remap_debug_draw redraws it every arena frame while open.
//
// DATA FLOW
//   picture file --datafile--> pixels --memcpy W*H--> graf_target (window buffer or graf_background)
//   ANI frame --graf_queue_frame*--> graf_queue --graf_flush_queue--> graf_draw_frame* --> graf_target
//   graf_present: graf_flush_queue then gnw_window_refresh(graf_main_window) (the window reaches the screen).
//
// PER-FRAME CYCLE (arena_frame 0x42a191; menus/editor/roulette loops do the same with fewer steps)
//   graf_restore_background                 background -> target (target = the window buffer)
//   map_blit_dirty -> graf_set_clip, graf_restore_background_rect ...   repaint dirty cells
//   the game's draw code -> graf_queue_frame / graf_queue_frame_player (x, y, frameno [, player])
//   graf_remap_debug_draw                   only draws when graf_remap_win_open
//   graf_present                            ++graf_present_count, flush the queue, refresh the main window
// Per-frame functions: graf_restore_background, graf_restore_background_rect, graf_set_clip, graf_queue_frame*,
// graf_draw_sequence_by_name, graf_flush_queue, graf_present, graf_draw_frame* (from the flush),
// graf_remap_debug_draw, graf_print (HUD text), graf_player_color / graf_player_text_color.
// One-off: graf_init, graf_exit, graf_make_remap, the picture loaders, palette setters, targets, the remap
// window, graf_load_field_bitmap, graf_save_screen, graf_window_fill_frame.
//
// ALLOCATE / FREE (mem_malloc/mem_calloc/mem_free with file tag GRAF_FILE_TAG and these line numbers)
//   graf_init: graf_queue malloc 0x2580 (line 0xc3); graf_background calloc(W, H) (0xdb); each remap table
//     malloc 0x100 (0xe9); graf_dialog_pic via graf_load_picture (datafile's own allocation).
//   graf_exit (registered by graf_init with misc_register_deinit): frees the ten remap tables (0x3e, always,
//     even when 0) and zeroes them; then, if non-zero, graf_background (0x42), graf_field_bitmap (0x46),
//     graf_queue (0x4a), graf_dialog_pic (0x4e), each zeroed; gnw_window_destroy(graf_main_window), = -1.
//   Temporaries: graf_load_to_target frees the picture (0x13d), graf_show_picture (0x159),
//     graf_draw_frame_solid malloc/free (0x1c3 / 0x1d0), graf_draw_frame_remap (0x203 / 0x214),
//     graf_load_background (0x2a9), graf_load_field_bitmap frees the old bitmap (0x371), graf_print (0x3bd /
//     0x3ce). Pictures from graf_load_picture* are freed with mem_free like the rest.
//
// GNW (windows, screen)
//   graf_init: gnw_win_init(0x442e24, 0x44324c, 0) (result to gnw_debug_print), gnw_register_pause(-1, 0),
//     gnw_mouse_show then gnw_mouse_hide, gnw_window_create(0, 0, W, H, rgb555_to_index[0], flags 1) ->
//     graf_main_window (-1 -> gnw_debug_print + exit(1)), gnw_text_font(6).
//   graf_target_window: gnw_window_get_buffer(graf_main_window). graf_save_screen: same buffer.
//   graf_present: gnw_window_refresh(graf_main_window).  graf_exit: gnw_window_destroy.
//   Palette: graf_restore_palette, graf_apply_palette, graf_black_palette, graf_show_picture call
//     gnw_set_system_palette; graf_make_remap reads gnw_get_system_palette (256 x 3 bytes; whatever palette
//     the system has at that moment -- at graf_init that is GNW's, graf_init itself never sets one).
//   Text: graf_print / graf_print_boxed take a GNW window id (gnw_window_get_buffer/_width/_height,
//     gnw_window_draw_text) and use the current font's procs (gnw_text_*_proc).
//   Remap window: gnw_window_create / _draw_border / _draw_text / _fill / _refresh / _destroy,
//     gnw_button_create_text, gnw_button_set_mouse_callbacks, gnw_mouse_show / _hide.
//   Blits: gnw_buf_to_buf (cdecl: src, w, h, src_pitch, dst, dst_pitch), gnw_trans_buf_to_buf (same args, 0
//     skipped), gnw_buf_fill (watcall: dst, w, h, pitch, colour).
//
// STATE A TRANSCRIBER / FUZZ AUTHOR MUST KNOW
//  - graf_init sets everything: W/H (graf_screen_w/h), graf_pitch = W, graf_target_height = H, target = the
//    window buffer (cleared), clip = {0,0,W,H}, queue empty, the remap tables and percentages (value_get
//    0xc8+5n red, 0xc9+5n green, 0xca+5n blue; called blue, green, red for each n -- argument evaluation
//    order), graf_palette/graf_saved_palette from color.pal (palette[0] forced to 0,0,0; skipped if it won't
//    open). Before the make_remap loop, table 0 is filled with i+3 (i != 0); make_remap overwrites it.
//  - Drawing group (graf_blit, _blit_trans, _fill_rect, _draw_frame*, _clear_target, _restore_background,
//    _load_to_target): needs graf_target (W*H bytes, or at least pitch*rows reached), graf_pitch and the clip.
//    graf_blit / _blit_trans / _fill_rect do NOT clip. graf_clear_target / _restore_background /
//    _load_to_target / _show_picture copy W*H (graf_screen_w * graf_screen_h, not graf_pitch).
//  - Frames: ani_frames/ani_frame_count loaded (an unknown frameno or one without bitmap is fatal 0x69 inside
//    ani_frame_info). ani_frame_info(frameno, &w, &h, &hot_x, &hot_y) -> bitmap; x -= hot_x, y -= hot_y.
//  - Clip test (all draw_frame kinds): drawn only when x+w > x0 && y+h > y0 && x < x1 && y < y1 (x1/y1
//    exclusive); then trimmed on each side. Solid/remap also return when the trimmed w or h is 0.
//  - Queue: graf_queue allocated; graf_queue_count < GRAF_QUEUE_MAX. Each queue call takes slot count++ and
//    THEN tests count > 400 -> clue("numgrafreqs" 0x4591d2) + misc_fatal_exit(10). Only the fields of the
//    request kind are written (the rest keep whatever the slot held).
//  - graf_flush_queue re-reads graf_queue_count every iteration and ++graf_draw_count per request. A PLAYER
//    request calls graf_draw_frame_player, which does not draw: it clamps the player to 0..9 and APPENDS a
//    REMAP request (graf_queue_frame_remap with graf_remap_tables[player]) -- drawn later in the same flush,
//    after everything queued before the flush. So player sprites cost two slots and land on top. A type
//    above 3 is skipped. The count is zeroed at the end.
//  - Remap group (graf_make_remap, graf_remap_*): graf_make_remap(n, r, g, b, no_cache) writes the three
//    percentages; unless no_cache it tries "<n>.rmp" ("rb"): fread 256 bytes into the table, then three fgetc
//    overwrite the percentages, then every 0 entry becomes its own index; else it computes (system palette)
//    and writes "<n>.rmp" ("wb"): fwrite 256, fputc r, g, b. Files are relative to the CURRENT DIRECTORY --
//    a fuzz run must sandbox the cwd or it reads/writes the game's .rmp files. graf_remap_rebuild (and so
//    every arrow button and graf_remap_reset) passes no_cache = 1.
//  - Remap computation per palette entry i (r,g,b the system palette bytes): if !(g > r && g > b) -> i;
//    else avg = (r + b) / 2, target_c = avg + (g - avg) * pct_c / 100 (signed int division) for c = r, g, b;
//    nearest over all 256 entries by squared distance, strict '<', best distance starts at 99999 and best
//    index starts at i (so if nothing is closer than 99999, i).
//  - Remap window group: needs GNW windows/buttons/mouse; graf_remap_player (0..9) picks the player.
//    Arrow callbacks: down = if pct > 5 (blue: != 0) pct -= 5 else 0; up = if pct < 100 pct += 5 else 100
//    (byte arithmetic; blue_down on 1..4 wraps). prev/next player wrap 0..9 and do NOT rebuild or redraw.
//  - Text group: a GNW window id with a buffer, the font procs set (graf_init sets font 6). graf_print is
//    fatal 0x69 (message 0x45924e) if x + box_w > window width or y + box_h > window height.
//  - Palette group: graf_palette must hold 6-bit values for gnw_set_system_palette; graf_show_picture
//    leaves the picture's (8-bit) palette in graf_palette and sets a >>2 copy.
//
// FUNCTION NOTES (arguments in watcall order eax, edx, ebx, ecx, then stack)
//   graf_load_picture(name, int* w, int* h) / _raw: datafile_read / datafile_read_raw, result returned.
//   graf_get_loaded_palette(eax, passed on untouched to datafile_get_palette with ebx = 0x300): memcpy(graf_palette, datafile_get_palette(), 0x300); returns graf_palette.
//   graf_load_to_target(name): picture -> target (W*H, no size check), freed. graf_show_picture(name): raw
//     picture, palette as above, picture -> target if loaded. graf_load_background(name): if graf_background:
//     zero it, then picture -> graf_background if loaded. graf_load_field_bitmap(name): frees the old one;
//     null -> clue(name), fatal 0x69; w != W or h != H -> clue(0x459229), clue(name), fatal 0x69.
//   graf_blit(src, x, y, w, h, src_pitch) / graf_blit_trans: gnw_(trans_)buf_to_buf(src, w, h, src_pitch,
//     target + y*pitch + x, pitch). graf_fill_rect(x, y, w, h, colour): gnw_buf_fill on the target.
//   graf_draw_frame(x, y, frameno); _solid(x, y, frameno, colour byte); _remap(x, y, frameno, uint8_t* table);
//     _player(x, y, frameno, player) (queues, see above). graf_queue_frame(x, y, frameno); _solid(.., colour);
//     _remap(.., table); _player(.., player). graf_draw_sequence_by_name(x, y, name): graf_queue_frame of
//     frame 0 of the sequence (ani_find_sequence, ani_seqno_to_frameno(seq, 0)).
//   graf_present / graf_apply_palette / graf_black_palette ignore their eax.
//   graf_set_clip(const graf_rect*): copy, then x1 = max(x1, x0), y1 = max(y1, y0), x0 = max(x0, 0),
//     y0 = max(y0, 0), x1 = min(x1, W), y1 = min(y1, H) -- in that order.
//   graf_restore_background_rect(x, y, w, h): if graf_field_bitmap: gnw_buf_to_buf(field + y*W + x, w, h, W,
//     target + y*W + x, W) (pitch W = graf_screen_w for both, not graf_pitch).
//   graf_save_screen(): if graf_background: memcpy(graf_background, window buffer, graf_pitch *
//     graf_target_height).
//   graf_player_color(player): opt_team_play -> misc_team_color(you_get_team(player)); else
//     rgb555_to_index[min(r/3,31) << 10 | min(g/3,31) << 5 | min(b/3,31)] (r,g,b = that player's percentages).
//   graf_player_text_color(player): opt_team_play -> rgb555_to_index[0]; player 1 -> rgb555_to_index[0x7fff];
//     else rgb555_to_index[0].
//   graf_print(win, str, max_w, x, y, colour, outline): tw = min(text_width(str), max_w); box_w = tw + 2,
//     box_h = text_height() + 4; buffer box_w*box_h (malloc, zeroed); text_to_buf(buf + off, str, box_w - 2,
//     box_w, outline | 0x2000000) at off = 0, 2*box_w + 2, 2*box_w, 2 (in that order), then text_to_buf(buf +
//     box_w + 1, ..., colour | 0x2000000); bounds check (fatal); gnw_trans_buf_to_buf(buf, box_w, box_h, box_w,
//     window buffer + y*win_w + x, win_w); free. No window refresh.
//   graf_print_boxed(win, str, w, x, y, colour, bg): text_width(str) is called and discarded; h = text_height();
//     graf_fill_rect(x, y, w, h, bg) -- on the DRAW TARGET, not the window -- then gnw_window_draw_text(win,
//     str, w, x, y, colour | 0x2000000). Callee pops 3 stack args (ret 0xc).
//   graf_print_centered_v(win, str, cx, y, colour, outline): despite the name it centres HORIZONTALLY:
//     bw = text_width(str) + 2; graf_print(win, str, bw, cx - bw/2, y, colour, outline). ret 8.
//   graf_blit_nine_slice(src, src_w, src_h, dst, dst_w, dst_h): cells cw = src_w/3, ch = src_h/3 (source
//     pitch src_w, dest pitch dst_w); tiles the centre cell over the whole dest, then the top and bottom edge
//     cells along x, the left and right edge cells along y, then the four corners, each piece cut at the
//     dest's right/bottom edge (gnw_buf_to_buf). No globals. ret 8.
//   graf_window_fill_frame(win): graf_blit_nine_slice(graf_dialog_pic, graf_dialog_pic_w, graf_dialog_pic_h,
//     window buffer, window width, window height).
//   graf_remap_print_value(x, y, value, colour): sprintf "%u" -> gnw_window_draw_text(graf_remap_win, s, 0x3c,
//     x, y, colour).
//   graf_remap_debug_draw(): if open: title (0x4591e1, player twice) at (0xa, 0xa) width 0xc8 white
//     (rgb555_to_index[0x7fff]); the three percentages at (0x32, 0x28/0x50/0x78) in rgb555_to_index[0x7d4a] /
//     [0x2bea] / [0x2bff]; a 0x32 x 0x32 swatch at (0xc8, 0x3c) of rgb555_to_index[(r*31/100) << 10 |
//     (g*31/100) << 5 | b*31/100]; gnw_window_refresh.
//   graf_remap_window_open(): if not open: open = 1; gnw_window_create(0x28, 0x28, 0x12c, 0x100,
//     rgb555_to_index[0x294a], 0x84), draw_border; text buttons (up 0x4591fa / down 0x4591fc) at (x 0xa / 0x5a,
//     y 0x28 red, 0x50 green, 0x78 blue), next player (0xa, 0xe2), prev player (0x28, 0xe2), label 0x4591fe at
//     (0x46, 0xe2) width 0xc8 white, reset (0x459214) at (0xa, 0xba); each button's mouse callback = the
//     graf_remap_* function; gnw_mouse_show. Close: if open: open = 0, destroy, graf_remap_win = 0,
//     gnw_mouse_hide. Toggle(ignored): close if open else open.
//   graf_stub_4175c6: empty.
#pragma once
#include <stdint.h>
#include <stddef.h>

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

#pragma pack(push, 1)

// A draw-queue request (0x18 bytes; graf_queue[GRAF_QUEUE_MAX], graf_queue_count used).
struct graf_queue_entry {
    int32_t type;            // +0x00 GRAF_REQ_*: which graf_draw_frame* the flush calls
    int32_t x;               // +0x04 screen x of the frame's hotspot
    int32_t y;               // +0x08 screen y of the hotspot
    int32_t frameno;         // +0x0c ANI frame number (ani_frame_info)
    int32_t color;           // +0x10 SOLID: the colour (low byte used); PLAYER: the player number (clamped 0..9
                             //       at draw time). Not written by PLAIN / REMAP requests.
    uint8_t* remap;          // +0x14 REMAP: the 256-byte colour table. Written only by REMAP requests.
};
static_assert(sizeof(graf_queue_entry) == 0x18, "graf queue entry");
static_assert(offsetof(graf_queue_entry, frameno) == 0x0c, "queue frameno");
static_assert(offsetof(graf_queue_entry, color) == 0x10, "queue color");
static_assert(offsetof(graf_queue_entry, remap) == 0x14, "queue remap");

// A rectangle as graf.c keeps it: left/top inclusive, right/bottom EXCLUSIVE (graf_clip; graf_set_clip's argument).
struct graf_rect {
    int32_t x0;              // +0x00 left
    int32_t y0;              // +0x04 top
    int32_t x1;              // +0x08 right (exclusive), <= graf_screen_w
    int32_t y1;              // +0x0c bottom (exclusive), <= graf_screen_h
};
static_assert(sizeof(graf_rect) == 0x10, "graf rect");
static_assert(offsetof(graf_rect, x1) == 0x08, "rect x1");

// One palette entry (graf_palette / graf_saved_palette / gnw_get_system_palette are 256 of these, 0x300 bytes).
struct graf_rgb {
    uint8_t r, g, b;         // 6-bit values for gnw_set_system_palette (graf_show_picture shifts 8-bit >> 2)
};
static_assert(sizeof(graf_rgb) == 3, "graf rgb");

// A "<n>.rmp" cache file as graf_make_remap reads / writes it (fread/fwrite 256 then fgetc/fputc x3).
struct graf_rmp_file {
    uint8_t table[0x100];    // +0x000 the remap table (on read, 0 entries become their own index)
    uint8_t red;             // +0x100 percentages, 0..100 (read back into graf_remap_red/green/blue[n])
    uint8_t green;           // +0x101
    uint8_t blue;            // +0x102
};
static_assert(sizeof(graf_rmp_file) == 0x103, "rmp file");
static_assert(offsetof(graf_rmp_file, red) == 0x100, "rmp red");

#pragma pack(pop)

enum : int32_t {
    GRAF_REQ_PLAIN = 0,      // graf_queue_frame        -> graf_draw_frame(x, y, frameno)
    GRAF_REQ_SOLID = 1,      // graf_queue_frame_solid  -> graf_draw_frame_solid(x, y, frameno, color)
    GRAF_REQ_REMAP = 2,      // graf_queue_frame_remap  -> graf_draw_frame_remap(x, y, frameno, remap)
    GRAF_REQ_PLAYER = 3,     // graf_queue_frame_player -> graf_draw_frame_player(x, y, frameno, color) which
                             //   appends a REMAP request (see the top comment)
};

enum : uint32_t {
    GRAF_FILE_TAG = 0x459178,        // "graf.c": the mem_* allocator's file tag
    GRAF_QUEUE_MAX = 400,            // 0x190 requests; 0x2580 bytes allocated
    GRAF_QUEUE_BYTES = 0x2580,
    GRAF_PLAYERS = 10,               // remap tables / percentage slots
    GRAF_REMAP_STEP = 5,             // the debug window's arrow step (percent)
    GRAF_VALUE_REMAP_BASE = 0xc8,    // value_get(0xc8 + 5n) red, +1 green, +2 blue: player n's default colour
    GRAF_FATAL_NO_DIALOG_PIC = 0x1e, // misc_fatal_exit code: graf_dialog_pic missing (clue 0x4591ad)
    GRAF_FATAL_QUEUE = 0x0a,         // queue overflow (clue 0x4591d2)
    GRAF_FATAL_BAD_IMAGE = 0x69,     // field bitmap missing / wrong size; graf_print off the window
    GRAF_TEXT_NO_BG = 0x2000000,     // GNW text colour flag ORed in by graf_print / _print_boxed: no background
};

// ---- graf.c's globals ----
#define graf_remap_tables      ((uint8_t**)0x460564)         // [10] uint8_t* remap table per player (0x100 bytes each,
                                                             // mem_malloc'd by graf_init; 0x460564..0x46058b)
#define graf_clip              G(graf_rect, 0x46058c)        // the clip rect for graf_draw_frame* (0x46058c..0x46059b)
#define graf_clip_x0           G(int32_t, 0x46058c)          //   left
#define graf_clip_y0           G(int32_t, 0x460590)          //   top
#define graf_clip_x1           G(int32_t, 0x460594)          //   right (exclusive)
#define graf_clip_y1           G(int32_t, 0x460598)          //   bottom (exclusive)
#define graf_palette           ((uint8_t*)0x46059c)          // [0x300] the current palette (256 graf_rgb)
#define graf_saved_palette     ((uint8_t*)0x46089c)          // [0x300] color.pal as loaded by graf_init (restore source)
#define graf_remap_win         G(int32_t, 0x460b9c)          // the remap debug window's GNW id; 0 when closed
#define graf_remap_player      G(int32_t, 0x460ba0)          // the player (0..9) the remap debug window edits
#define graf_remap_win_open    G(int32_t, 0x460ba4)          // 1 while the remap debug window is open
#define graf_target_height     G(int32_t, 0x460ba8)          // rows of the target = graf_screen_h (graf_save_screen)
#define graf_dialog_pic        G(uint8_t*, 0x460bac)         // dialog background picture (misc_data_path of
                                                             // 0x4591a4), loaded by graf_init, 9-sliced into windows
#define graf_queue             G(graf_queue_entry*, 0x460bb0) // [400] the draw queue (mem_malloc'd by graf_init)
#define graf_dialog_pic_w      G(int32_t, 0x460bb4)          // graf_dialog_pic's width
#define graf_dialog_pic_h      G(int32_t, 0x460bb8)          // graf_dialog_pic's height
#define graf_queue_count       G(int32_t, 0x460bbc)          // requests in graf_queue; 0 after every flush
#define graf_field_bitmap      G(uint8_t*, 0x460bc0)         // the arena picture, W x H (graf_load_field_bitmap); 0 = none
#define graf_target            G(uint8_t*, 0x460bc4)         // the draw target: window buffer or graf_background
#define graf_pitch             G(int32_t, 0x460bc8)          // the target's pitch = graf_screen_w (set by graf_init)
#define graf_background        G(uint8_t*, 0x460bcc)         // W x H background / saved screen (mem_calloc'd by graf_init)
#define graf_remap_red         ((uint8_t*)0x460bd0)          // [10] red percentage per player (0..100)
#define graf_remap_green       ((uint8_t*)0x460bda)          // [10] green percentage per player
#define graf_remap_blue        ((uint8_t*)0x460be4)          // [10] blue percentage per player (ends 0x460bed)
#define graf_present_count     G(int32_t, 0x4642a4)          // ++ per graf_present (written only, nothing reads it)
#define graf_draw_count        G(int32_t, 0x4642a8)          // ++ per request flushed (written only)

// Globals graf.c reads/writes that are not its own
#define graf_screen_w          G(int32_t, 0x464a70)          // W: 640, set by graf_init (the field's width too)
#define graf_screen_h          G(int32_t, 0x464a6c)          // H: 480, set by graf_init
#define graf_main_window       G(int32_t, 0x464ae4)          // main_window: the GNW window graf_init creates; -1 after exit
#define graf_opt_team_play     G(int32_t, 0x464964)          // opt_team_play: player colours come from the team
#define graf_rgb555_to_index   ((uint8_t*)0x495390)          // rgb555_to_index[0x8000]: RGB555 -> nearest palette index
#define graf_text_to_buf_proc  G(uint32_t, 0x45c378)         // font proc (buf, str, width, pitch, colour) -- watcall
#define graf_text_height_proc  G(uint32_t, 0x45c37c)         // font proc () -> height
#define graf_text_width_proc   G(uint32_t, 0x45c380)         // font proc (str) -> width in pixels

// String literals graf.c uses (addresses only): 0x45917f the .rmp name format (player number), 0x459186 / 0x459189
// fopen modes "rb" / "wb", 0x45918c the win_init debug line, 0x4591a4 the dialog picture's name, 0x4591ad its
// clue, 0x4591b2 the palette file (color.pal, opened relative to the cwd), 0x4591bc the window-create failure
// line, 0x4591d2 the queue-overflow clue, 0x4591de "%u", 0x4591e1 the debug title format, 0x4591fa / 0x4591fc
// the up / down arrow glyphs, 0x4591fe the debug label, 0x459214 the reset button, 0x459229 the field-size clue,
// 0x45924e graf_print's off-screen message.
