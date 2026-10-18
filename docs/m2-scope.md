# M2 scope: rewriting the game, toward a native Linux build

Goal: every function of `BM95.EXE` rewritten in C++, checked against the original, until none of the
original code runs. The result is a standalone engine that loads the user's own game files and builds
natively for Windows and Linux. This is the same route viper-racing-port took (its M3).
Status: **2.0 done** (2026-10-14); **2.1 runtime + memory done** (2026-10-14: 2.1a-h). Decisions below.

## What there is to rewrite

| Region | Functions | Code | Notes |
|---|---|---|---|
| The game, 0x401000-0x42dae0 | 791 | 181 KB | 22 `.c` files identified so far; plain C, unoptimised |
| GNW95, 0x42dae0-0x444550 | 360 | 90 KB | Interplay's window/input/font/debug library (Fallout's) |
| Libraries, 0x444550-0x458000 | 573 | 68 KB | memory checker, serial/modem comms, the Watcom C runtime |
| **Total** | **1,724** | **339 KB** | about a fifth of Viper's ~8,300 |

Much of the last row isn't rewritten line by line. Watcom runtime functions (`memcpy`, `sprintf`,
`strtok`, file I/O, …) are identified and replaced by the host C library's equivalents. The checks
still have to confirm they behave the same for the game's inputs.

## How a rewrite is checked

Viper's bar was bit for bit, and it applies here too: same state, same output. Bomberman does no
floating point in its game logic and has a deterministic integer simulation, so that is achievable.

1. **Session record/replay (the main check).** Record everything the game reads that can differ
   between runs, in order: input (DirectInput keyboard events, joysticks, mouse), every clock reading
   (`timeGetTime` drives `frame_ms`, so a replay must hand back the same milliseconds), the random
   numbers, and network packets. Replaying runs the game with nobody playing and compares a hash of
   every frame (the 8-bit screen plus palette) with the recording. A rewrite passes if recorded
   sessions (menus, matches, campaign, network) still replay identically.
2. **Shadow mode per function**, as in Viper: run the original, restore, run the rewrite on the same
   inputs, compare everything either touched, then continue on the original's result. Switched per
   function: `new`, `original` or `shadow`.
3. **Offline fuzzing** for pure functions (maths, string and runtime helpers): load `BM95.EXE`'s code in
   a test program and compare the original and the rewrite on millions of random inputs.

## What is different from Viper

- **No symbols.** Viper had a linker map; here naming is part of the work. Sources:
  - debug strings;
  - the `__FILE__` tags;
  - fallout1-ce/fallout2-ce for GNW (as a reference to identify functions, not code to copy);
  - Watcom runtime signatures.
- **Watcom's register calling convention.** Every rewrite needs a thunk (arguments in EAX/EDX/EBX/ECX,
  argument registers may be clobbered, everything else kept). The thunks are generated from the
  Ghidra signatures, not written by hand.
- **The bulk is small.** The game logic is about 800 functions in plain C, with no classes or vtables.

## Stages (proposed)

| Stage | What | Checked by |
|---|---|---|
| **2.0 Foundations** | naming pass; Watcom thunk generator; the per-function switch (`new`/`original`/`shadow`); session recorder/replayer with per-frame hashes; offline fuzz harness | a recorded session replays identically on the unmodified game |
| **2.1 Runtime + memory** | Watcom CRT → host CRT, the debug allocator, the memory checker | fuzz, sessions |
| **2.2 GNW95** | windows, buttons, text/fonts, mouse/keyboard queues, timers, colour, debug, file I/O | sessions (all menus), shadow |
| **2.3 Data** | datafile, `.ANI`, PCX, schemes, extras, campaigns, options, value/sound lists | shadow, sessions |
| **2.4 Graphics + sound** | `graf.c`, `color.c`, `sound.c`, `tunes.c` | per-frame hashes, sessions |
| **2.5 Gameplay** | map, bombs, flames, powerups, players (`you.c`), aliens, AI (`ai.c`, `search.c`), the arena frame | sessions of matches (incl. AI-only matches) |
| **2.6 Menus + flow** | menus, player setup, results/victory, campaign, help, options screens | sessions |
| **2.7 Network** | `net1.c` and the IPX driver on top of the UDP layer | network sessions (two copies over loopback) |
| **2.8 Standalone** | `WinMain`, the last Win32 calls behind SDL, a standalone executable; **native Linux build** and packages | everything above, on both OSes |

GNW and the runtime come early (2.1–2.2) because they are what ties the game to Windows. Once they're
done, a Linux build only waits on the game code itself.

### 2.2 GNW95: the plan (the user, 2026-10-14)

GNW is 430 functions (the 0x42dae0-0x444550 block plus its colour, debug, DirectInput, VCR, rect, LZSS,
assoc, MMX-blit and argv modules). `tools/reach.py gnw` follows calls and function pointers (in code and
in data) from the game: **284 are reachable, 146 are not** (32 KB: most dialogs and menus, the VCR
recorder, assoc saving, the other video modes, many `db_*` variants). Decisions:

- **Reachable only.** The unreachable 146 are left out (`tools/reach.py gnw --names` lists them).
- **The platform layer goes to 2.8**, with the runtime's startup: `window_proc`, `create_window`,
  `set_video_mode`/`init_mode`/`mode_640x480x8`/`get_start_mode`, `dd_init/exit/set_palette/get_palette`,
  the `show_rect_*` surface copies, `get_shift_for_bit_mask`, `input_init/exit`, `input_activate`,
  `hook_input`, `build_normalized_keys`, `set_focus_func`, `set_timer_resolution`, `keyboard_hook`,
  `process_messages`, `wait_while_inactive`, `win_set_minimized_title` and the `dinput_*`/`*_device_*`/
  `mouse_read`/`keyboard_read_event` wrappers (38). The rest calls them through their game addresses.
- MMX code (the blits) goes in the assembly the x87 code went in.
- `gnw_get_input` carries the port's frame pacing (a jump at its first bytes today); its rewrite calls the
  pacing itself.

| Sub-stage | What |
|---|---|
| 2.2a pixels, colour | buffers and drawing (`draw_*`, `buf_*`, `lighten_buf`, `swap_color_buf`, the MMX blits), `rect_*`, the colour module (palette load, intensity/mix/blend tables, the inverse table, brightness) |
| 2.2b files, memory | `db_*` (DAT files, patches, the hash tables, LZSS), the assoc arrays, GNW's allocators and memchk (from 2.1c) |
| 2.2c text, input, time | fonts (`text_*`), mouse and keyboard logic (the five layouts' maps), the input queue, tickers, pause, screen dump, `get_time`, the VCR's reachable half, timed messages |
| 2.2d windows | the window manager (`win_init`, `window_*`, `win_refresh`, clipping, dragging), buttons, the reachable dialogs and menus, debug output |

Done:

| Sub-stage | Files | Checked by |
|---|---|---|
| 2.2a pixels, colour (2026-10-14) | `hook/rw_gnw_draw.cpp` (lines, boxes, fills, texture tiling, lighten/swap, the blit wrappers, the rect lists, MMX on/off), `hook/rw_gnw_color.cpp` (palette load, system palette, intensity and blend tables, the inverse-table search); `hook/gnw_asm.asm` from `tools/gnw_asm.spec` (the MMX blits, the CPUID probe, the two x87 colour functions) | 20k fuzz cases per function (the table builds capped), planted bugs caught; both sessions, every 2.2a C++ rewrite shadowed (0 differences) |
| 2.2b files, memory (2026-10-14) | `hook/rw_gnw_db.cpp` (the db file layer: DAT archives -- stored, LZSS whole, LZSS in 16 KB blocks -- and the patches directory, streams, typed reads/writes, the patches name hash), `hook/rw_gnw_lzss.cpp`, `hook/rw_gnw_assoc.cpp` (the assoc arrays' reachable half), `hook/rw_gnw_mem.cpp` (GNW's allocator hooks and memchk) | 3k fuzz cases per function on DAT archives built by the fuzz (with its own LZSS encoder) and loose files; planted bugs caught; both sessions, the 2.2b rewrites shadowed with the OS replayed |
| 2.2c text, input, time (2026-10-14) | `hook/rw_gnw_kb.cpp` (the keyboard: events, the ring, the five layouts' decoders; the map builders from `hook/gnw_kbmaps.inc`, which `tools/kbmap.py` makes by running the original builders), `hook/rw_gnw_text.cpp` (font managers, GNW's bitmap fonts, drawing and measuring), `hook/rw_gnw_mouse.cpp` (the cursor, its animation, clicks and double clicks, clipping; `mouse_info`'s x87 sensitivity sum in `hook/gnw_asm.asm`), `hook/rw_gnw_input.cpp` (`get_input`, the queue, tickers, pause, the screen dump and its BMP writer, the clock), `hook/rw_gnw_vcr.cpp` (the VCR's reachable half), `hook/rw_gnw_tm.cpp` (timed messages) | 1-5k fuzz cases per function, planted bugs caught; both sessions IDENTICAL in new mode, the 2.2c rewrites shadowed |
| 2.2d windows, buttons, dialogs, debug (2026-10-14) | `hook/rw_gnw_win.cpp` (the window manager: set-up and close-down, windows made/freed/moved/shown, drawing in them, compositing them to the screen with the cursor on top, dragging), `hook/rw_gnw_button.cpp` (buttons: image and text buttons, their states, toggles and radio groups, the mouse pass with its keys and callbacks), `hook/rw_gnw_listsel.cpp`, `hook/rw_gnw_menu.cpp` and `hook/rw_gnw_dialog.cpp` (the list box, menu bars and pull-downs, the string/yes-no/message dialogs, the line editor, the debug window), `hook/rw_gnw_debug.cpp` (debug output: log, screen, a function, the DOS mono screen) | 3k fuzz cases per function on window stacks built by the fuzz (the dialogs run on scripted keys through GNW's own input queue), planted bugs caught; both sessions IDENTICAL, the 2.2d rewrites the sessions reach shadowed with 0 differences |

Found on the way (kept, as the original does them): the transparent blit's non-MMX path doesn't check for a
height of 0 and runs off the buffers; the MMX probe's CPUID changes EBX unsaved, and `mmx_set_enabled` keeps
its argument in EBX, so its first call stores CPUID's EBX (never 0) as the MMX flag. Tooling: `x87asm.py`
refuses a range that doesn't end on a `ret`/`jmp` (functions.csv's ends can be one short), the fuzz pins
itself to one core (CPUID's APIC ID), and `fuzz_original_at` calls an original that has no rewrite yet.

2.2b kept: `hash_string_to_index` takes the length of what's left at each step (only about half the name
counts); clearing a hash bit clears its whole byte (the mask is built from 0); `reset_hash_table` on a database
without a table makes one and returns -1 (or clears address 0 when out of memory); a stored DAT file read with
the progress callback on reads count*size whatever is left and counts its allowance on top; `db_fgets` with
n = 0 copies the rest of the line; reads with the progress callback loop forever at a file's end;
`init_database`'s directory hooks leave a fifth dword of stack garbage (the fuzz clears it on both sides).
Replays: a focus change reaching the game mid-replay (GNW lets go of its input devices, takes them back,
reads the lock keys) made calls the recording didn't have, so a replay launched behind another window could
diverge (the session's exit code 3); a replay now keeps WM_ACTIVATEAPP from the game (display.cpp).
The game itself opens no DAT: `db_init(0, 0, patches)`, every file from disk. Fuzz tooling: `name@variant`
targets (another generator for the same function), a per-case `normalize`.

2.2c: `get_input`'s rewrite calls the frame pacing itself (`bmport.cpp` hooks the original only when the rewrite
isn't installed, `port_mode`). Thirteen functions reached only through pointers, with no prologue, were missing
from the inventory (`find_starts` missed them): GNW's font-manager callbacks `text_height`/`text_spacing`/
`text_size` (the table at 0x431af0), the colour module's default malloc/realloc, `gnw_mem_realloc`,
`gnw_debug_screen` (with 2.2d) and six null network-driver entries; added to `out/all_starts.txt` and
`tools/names/batch_10.csv`. Kept: a key press passed with a high byte (only a release clears it) indexes past
the key table; a playback's start waits for the mouse buttons to come up (forever with the mouse disabled);
`mouse_show` with no cursor buffer recurses through `refresh_all` without end; a font file of 0 glyphs sizes its
bitmap from glyph -1; `get_input` is checked by the replays only; `default_pause_window` and `do_pause` by neither yet (the
sessions never pause, and their fuzz needs windows: it comes with 2.2d). The fuzz restores only the static data up to 0x4a6200: an original that
writes past it changes what the rewrite then sees.

2.2d: two more functions reached only through pointers joined the inventory (`gnw_debug_log`, the debug window's Close
callback `gnw_win_debug_close`). Kept: debug output passes its text to `fprintf`/`printf` as the format (a `%` reads
stack garbage) and the mono output writes to DOS's text screen at 0xb0000; a button its radio group doesn't list is
never freed; `win_list_select_at` takes the highlighted row on a row click, not the row clicked; `process_menu` puts the
chosen item into the input queue and returns the menu's key; `win_input_str`'s first Backspace clears all the starting
text. Dialogs only work with GNW set up: `get_input`'s menu-bar check gives -1 otherwise. Fuzz tooling: the DOS text
screens (0xb0000) are reserved in the fuzz process, windows are built straight into GNW's lists (or by the original
`window_create`), the dialogs' get_input runs with the message pump stubbed and keys scripted in the input queue,
`tools/syncheck.bat` checks one file's syntax.

### 2.3 Data: the plan (the user, 2026-10-14)

- **Data parts only.** The loaders, parsers and savers; in the mixed modules the per-frame code goes to 2.5
  (`extra_update_draw`, the campaign stage checks), the network sync to 2.7 (`scheme_net_sync`, the extras'
  send/receive), the option screens and file pickers to 2.6. About 85 functions, ~33 KB.
- **Fuzz on the real files.** The fuzz program reads the game's own ANI/PCX/RES/SCH/CAM/INI files from the
  user's install at run time (never copied into the repo), plus damaged copies and generated ones.
- **A third session** at the end of 2.3: options changed, another scheme, a campaign stage, the scheme editor --
  the data paths the two sessions don't reach (and a regression test 2.6 will want).

| Sub-stage | What |
|---|---|
| 2.3a images | `datafile_*` (loading, palette conversion, trimming), `pcx_*`, `ani_*` (RLE, frames, sequences, master.ali) |
| 2.3b text data | VALUELST.RES and MESSAGES.TXT (`misc_load_*`, `value_get`/`value_set`, `misc_init`), options.ini (load, save, defaults, first run), SOUNDLST.RES and sound.ini (`tunes_load_list`, `tunes_cull_series`), the string and file-list helpers |
| 2.3c level data | `scheme_*` (load, save, defaults, cells, titles), `extra_*` setup and EXTRA<n>.RES parsing, `campaign_load` and its table |

Done:

| Sub-stage | Files | Checked by |
|---|---|---|
| 2.3a images (2026-10-14) | `hook/rw_datafile.cpp` (`pcx_*`: header, RLE lines, the trailing palette, the loader; `datafile_*`: the name mangler and loader hooks, read/read_raw through the RGB555 inverse table, palette-only and whole-file loads, trimming), `hook/rw_ani.cpp` (the rest of ani.c: the chunk walk, CIMG frames -- raw and RLE16, the key colour, cropping -- SEQ/STAT/FRAM sequences, master.ali with the small-memory skips, the sorted name search, the sequence lists, the exit-time free) | 1k fuzz cases per function on the user's own PCX and ANI files (read at run time from the install, whole or damaged -- never a chunk header or PCX size field -- or cut short, and the fields the real files never vary -- a key colour's top half, negative sequence words, a SEQ marked a leaf -- set), planted bugs caught (the four missed changed nothing observable: allocator line tags, a pointer a memset clears anyway, a missing-name search step); both sessions IDENTICAL in new mode, every 2.3a rewrite the sessions reach shadowed with 0 differences (inner layers in passes of their own, their callers new) except the three below |
| 2.3b text data (2026-10-14) | `hook/rw_misc_game.cpp` (misc.c: VALUELST.RES and MESSAGES.TXT, `value_get`/`value_set`, `get_message` with its "<<FM:n!!>>" slots, `misc_init`, the debug clues and the fatal exit, the deinit table, the string, path and word helpers, the file lists), `hook/rw_options_ini.cpp` (options.ini: load with its clamps, save, the default keys, first run, `options_init`), `hook/rw_tunes_list.cpp` (SOUNDLST.RES into the sound table, the series culls, sound.ini, the reload, tunes' allocator wrappers) -- the three transcribed by parallel subagents | 1k fuzz cases per function on the install's own text files (and made-up options.ini/sound.ini), edited as a person might (lines dropped, doubled, over-long, numbers and signs, CRs, the end cut), planted bugs caught (the misses changed nothing observable, or turned a fatal exit into a value: cases where the original exits are skipped, so the fuzz can't see that); both sessions IDENTICAL, every reached shadowable 2.3b rewrite shadowed with 0 differences |
| 2.3c level data (2026-10-15) | `hook/rw_scheme.cpp` (.SCH schemes: load with its boxes, save, the defaults, the grid cells, the title, the file name), `hook/rw_extra.cpp` (EXTRA<n>.RES: arrows, warps, conveyors, trampolines -- random free cells for `T,H` -- the table, the warp links, the level set-up), `hook/rw_campaign_data.cpp` (.CAM campaign tables) -- transcribed by two parallel subagents | 1k fuzz cases per function on the install's 68 schemes, EXTRA and CAM files and made-up ones (every line kind, wrong counts, rows of the wrong width, negative and edge coordinates, unknown letters), message boxes compared by their text (the box stubbed and logged on both sides), planted bugs all caught; both sessions IDENTICAL, every reached shadowable 2.3c rewrite shadowed with 0 differences |

2.3a kept: `pcx_read_word` returns its uninitialised stack word on a short read; `pcx_load` steps its rows by the
width, not the bytes per line; `datafile_trim`'s width is stack garbage when no row is kept; `datafile_load_block`
leaves the file open when malloc fails; `ani_find_sequence` loops for ever on a name that isn't there and is fatal
whenever only one sequence is loaded; `ani_load_frame` reads the chunk past the table's end before its end test; an
all-key-colour frame crops to a negative size; `ani_free_all` frees the states but keeps their pointers. Not
shadowed: `ani_open_file`'s chunk tables keep two fields of stack leftovers (never read, but compared), and they depend
on the caller's frame, so a shadow of it or of `ani_load_file` (whose nested `open_file` runs as the original) always
differs; the fuzz clears those bytes wherever the tables are in the heap (by size, leaf and offset: a freed block's
first entry has the allocator's links over its tag and size) and checks `load_file`/`load_all` with the rewritten
`open_file` under both sides (`fuzz_use_rewrite`); the sessions check them in new mode. `ani_load_all` and
`ani_free_all` are no-shadow (the progress bar and the exit handler). Found by shadowing: the PCX stream readers'
footprints lacked the heap, where the stream buffers live (a refill in the original left the rewrite reading
other bytes). Fuzz tooling: the install's files at run time (`fuzz_real_file`, `fuzz_real_list`, read-only
`fuzz_fs_put_ro` slots), an arena size per target (up to 16 MB), `fuzz_use_rewrite`, `FUZZ_DUMP_DIFF` (the bytes
around the first difference) and the fault's return addresses under `FUZZ_TRACE_SETUP`. The fuzz's static data
held garbage the game zeroes or sets at start-up (misc_data_path's rotating index, memory.c's hooks, the message
table): the ANI setup sets them.

2.3b kept: VALUELST.RES's array is its largest number + 30 (a line's extra commas fill the next numbers unchecked); MESSAGES.TXT is read from the current directory, its array is never freed before a reload and a repeated number leaks; options.ini's `schemefilename` and `modemdial` are copied unbounded over the globals after them, a one-character line is skipped (`line[1]` tested), the clamps run with no file; SOUNDLST.RES's names past ~95 characters overrun the name buffer, an unparsed huge number makes a huge table, and the "*.snd" cross-check never matches (the files are .RSS); `tunes_cull_series` packs its range before checking it against the table, so a SOUNDLST.RES without the high numbers (the culls reach 3449) has it swap heap words past the table and the game later hangs. Not shadowed: the UI and exit paths (`misc_init`, `clue`, `iclue`, `misc_fatal_exit`, the deinits, `options_first_run`, `options_init`, `tunes_reload_list*`). Fuzz tooling: `game_setup` (the start-up globals the fuzz image holds garbage in), `text_mutate`/`text_serve`, the values/messages/sound list loaded by the originals in setups.

2.3c kept: a .SCH start's x or y equal to the width/height is kept (`>` not `>=`), and a negative one wraps by adding the size (for ever with a size of 0); `-V` without a comma passes NULL to atoi; a wrong version only shows a box and every row repeats it; `read_title` cuts its line after finding the comma, so a comma past the cut overruns the title into the next globals; `set_default` clears 15 power-up entries of the 13 used and copies `width` bytes from 15-character patterns; an EXTRA line of 56 or more fields overwrites the parser's own pointers (emulated) and is always fatal; `T,H` picks a random free cell of mixed parity and after 100 tries takes the last; trampolines are skipped in network games; the extras' set-up as a network client waits for the host for ever (Escape ends it); a .CAM line needs exactly 9 commas and its names are not terminated at full length. The third session (20261015-071122, 5262 frames: options, another scheme with its extras) replays IDENTICAL on the original and on all 613 rewrites, and the 2.3 set shadows with 0 differences over it; it never reached `campaign_load`, `scheme_save` or `scheme_read_title`. A fourth session (20261015-072800, 4741 frames: the scheme editor -- Ctrl+E six times on the main menu -- with a save, then a campaign -- C five times on player setup) reaches `campaign_load`, `scheme_save`, `scheme_read_title` and the cell edits, all shadowed with 0 differences. The recorder now snapshots DATA\SCHEMES (the editor saves there) and replays on a copy. Frames 440-561 of it (the editor's first seconds) differ from the recording on the original code too: input the recorder misses, left for 2.6, which rewrites the editor; the session is rebased (`rebase=1`: the original code's replay becomes its reference, the recording kept as session.recorded.bin). One heavy shadow replay of it diverged (at frame 1471, then 741 for a subset) where the same settings then passed three times: something real-time the recorder doesn't hold (focus, most likely), not a rewrite. Fuzz tooling: `fuzz_patch_jmp` (a stub for one case), the message-box log, GNW's text manager in `game_setup`.

### 2.4 Graphics + sound: the plan (the user, 2026-10-15)

Everything in these modules is reachable (`tools/reach.py`): about 178 functions, ~31 KB.

- **The whole sound library now.** sound.c (79 functions, 13 KB: the DirectSound wrapper -- buffers, streaming,
  volume/pan, fades, its timer) is rewritten in full; the 17 that call DirectSound keep calling it through the
  same COM interfaces. The fuzz gets a fake DirectSound (and buffer) object that logs every call, so call
  sequences and arguments are compared exactly. Those 17 can't be shadowed (a sound would play twice): the
  sessions check them, which record DirectSound's status and play position. In 2.8 the fake becomes the SDL
  audio backend.
- **joy in 2.4, install/cfg in 2.6.** Joystick polling (10 functions, winmm, recorded by the sessions) comes
  here; the text-console installer and `cfg_get_info` are menu flow and go with 2.6.
- graf.c makes no Windows calls (it draws through GNW): fuzz on GNW buffers, shadow, frame hashes.

| Sub-stage | What |
|---|---|
| 2.4a sound library | the fake DirectSound for the fuzz; sound.c's 79 functions (memory/file hooks, buffers, streaming and refill, play/stop/pause, volume/pan/position, fades, the timer, `soundInit`) |
| 2.4b tunes | the rest of tunes.c (29): music, effects, the cache and its staging, preload, `tunes_init` |
| 2.4c graf + joy | graf.c (59: pictures, frames and the draw queue, remaps and the debug remap window, player colours, text, nine-slice boxes, clipping) and joy (10) |

Done:

| Sub-stage | Files | Checked by |
|---|---|---|
| 2.4a sound library (2026-10-15) | `hook/sound_lib.h` (the record, the fade record, the I/O table, the globals, the DirectSound vtable calls), `hook/rw_sound_util.cpp` (hooks, accessors, setters, stubs, `sound_link`), `hook/rw_sound_core.cpp` (`soundInit`/`sound_exit`, allocate, load, set_data, the buffer fill and the streaming refresh, delete), `hook/rw_sound_play.cpp` (play/stop/pause/resume, `soundContinue` and the all-sounds walks, volume/pan/position, the fade timer and fades); the two volume conversions (x87) in `hook/gnw_asm.asm` -- the header and the three files by four subagents | `test/fuzz_dsound.cpp`: a fake DirectSound (and its buffers, and the winmm timer) whose state, call log included, is a compared region; 1k fuzz cases per function on the install's .RSS files with DirectSound failing on a schedule both sides share, planted bugs caught; all four sessions IDENTICAL with the library replaced; the 47 shadowable ones shadowed with 0 differences |
| 2.4b tunes (2026-10-15) | `hook/tunes_lib.h` (the cache entry, the staging records, the globals), `hook/rw_tunes_play.cpp` (music -- start, stop, random, the .hds staging copy of CD music -- effects through the cache with its eviction and history, streams, the least-played pick, throttling, preload, `tunes_init`, shutdown) -- by a subagent | 1k fuzz cases per function (300 for the preload/init ones, on a 16 MB heap) on the fake DirectSound, SOUNDLST.RES loaded by the original and every sound file served from the install on demand (`fuzz_fs_fallback`), with the state a long game leaves (hit history, play counts, tied stamps, a full budget, staged music); planted bugs all caught; all four sessions IDENTICAL; the 8 shadowable ones shadowed with 0 differences |
| 2.4c graf + joy (2026-10-15) | `hook/graf_lib.h` (the queue entry, the clip, the remap records, the globals), `hook/rw_graf_draw.cpp` (targets, pictures, blits, fills, the frame draws with their clipping), `hook/rw_graf_queue.cpp` (`graf_init`/`graf_exit`, the draw queue and its flush, present, the palettes), `hook/rw_graf_remap.cpp` (player colour remaps and their .rmp cache, the debug remap window, text, nine-slice boxes), `hook/rw_joy.cpp` (joystick polling, scaling and caps) -- header and files by five subagents | 1k fuzz cases per function on GNW windows with real ANI frames and PCX pictures, made-up joysticks (`test/fuzz_joy.cpp`), boxes that fit, frames at the clip edges, tied palettes; planted bugs caught (the misses changed only a VOID function's EAX, or a fatal exit); all four sessions IDENTICAL -- every frame now drawn by the rewrites; every reached shadowable graf/joy rewrite shadowed with 0 differences |

2.4a kept: `sound_play` and `sound_get_position` read the play cursor even when GetCurrentPosition fails (their
uninitialised stack word; the fake writes 0 then, so both sides read the same); `sound_set_volume` stores the
volume before its null check; pause/resume set an error for a null sound and carry on; four setters return
"bad argument" on success; `soundInit` ignores two arguments and exits when the primary buffer can't be made;
`sound_load` tiles a short read for a looping memory sound (a 0-byte read loops for ever); the refresh's retry
Lock uses the global block size and a short lock below the minimum returns still locked; `sound_set_looping`
keeps only 16 bits of the count; a fade-to-0 of an auto-delete sound reads the freed sound. The fade timer runs
on winmm's thread in the game (`sound_fade_tick`). Plants that couldn't differ: the pan/frequency bits (the
default flags already hold both), the 0x20 error-string boundary, the play-count drop (only reached playing).

2.4b kept: the cache evicts for ever when it is over budget and nothing is older than the clock, and a negative eviction count runs ~4 billion rounds; `tunes_play_exact`/`tunes_play_stream` set the play count to the frame number (not a count); preload, the wave tune and the staging loop index the sound list unbounded; `sound_stageup` copies the CD music (.cds) to the hard disk (.hds) and deletes the oldest staged copies; the stock install has no .cds/.hds, so music loads fail quietly. Fuzz tooling: `fuzz_fs_fallback` (files served on demand into a slot freed on the last close), `fuzz_fs_drop`; `game_setup` now also empties the data directories (the install's and the CD's), cfg.ini's read-once flag and GNW's ticker list.

2.4c kept: blits, fills and the background-rect restore don't clip; a frame draw with an empty trimmed size still blits; the queue counts first and tests `> 400` after (a 401st request writes past it, then is fatal); a player request costs two queue slots; `graf_print_centered_v` centres horizontally; `graf_print_boxed` fills on the draw target, not the window; blue-down wraps 1..4 to 252..255; `graf_exit` works once (freeing nothing is fatal); `joy_poll` divides by the signed range, faulting where the original does. Fuzz tooling: `test/fuzz_joy.cpp`; `game_globals` (the start-up globals alone, after another setup); the heap arena now has an uncommitted guard after it (and 64 KB before): until then an original's runaway fill on a fault path could run into the fuzz program's own memory and kill it (rc 127) a case later; fatal exits skip the debug window's mouse and message (its flag cleared). graf_init isn't fuzzed (it brings GNW up from nothing): the sessions check it.

### 2.5 Gameplay: the plan (the user, 2026-10-15)

About 200 functions, ~63 KB, nearly all integer C (x87 only in `bomb_update` and two roulette helpers). Menus and
option screens stay in 2.6, network sync in 2.7.

- **Five sub-stages**, each building on the one before (below).
- **Two new sessions first**, recorded on the original code before 2.5a: an AI-only match (every player an AI, a few
  rounds) and a long match on a busy scheme using every power-up (kick, punch, grab, triggers, jellies, diseases,
  conveyors, trampolines, warps). They check every sub-stage as it lands.
- **Fuzz worlds from session snapshots.** New tooling: a replay dumps the game's state (static data and heap) every N
  frames; the fuzz loads a snapshot, mutates it a little and calls the function -- real mid-game worlds for every
  module. Snapshots stay outside the repo (game-derived).
- **x87 as before**: `bomb_update` and the roulette helpers whole, through `tools/gnw_asm.spec`.

| Sub-stage | What |
|---|---|
| 2.5a world | `map_*`, `flame_*`, `power_*`, `extra_update_draw`, `effect_anim_update`, `clock_*`, the ANI sequence helpers |
| 2.5b bombs | `bomb_*`, `bombs_*` (placing, ticking, kicking, punching, triggers, jellies, the influence map) |
| 2.5c players | `you_*`, `player_*`, `players_*` (input, movement, power-ups and diseases, dying, the per-round reset) |
| 2.5d AI | `ai_*`, `search_*`, `aliens_*` (the behaviours, pathfinding, campaign aliens) |
| 2.5e the frame and flow | `arena_*` (the frame, the enclosure, regrowth), `match_start`, the campaign stage flow, `roulette_*`, `stats_*`, `debug_*` |

Done:

| Sub-stage | Files | Checked by |
|---|---|---|
| 2.5a world (2026-10-15) | `hook/world_lib.h` (the flame / power-up / extra / sparkle records, the clock, the map geometry, the globals), `hook/rw_map.cpp` (cells, tiles and their redraw, crosses, `map_generate` with its client wait, `map_init`/`map_free`, the pixel helpers, the two ANI sequence helpers), `hook/rw_power.cpp` (power.c: the grid, its per-frame draw, reveal, place / take / remove, random respawns, `power_distribute`), `hook/rw_world_misc.cpp` (flame.c, the clock, `effect_anim_update`, `extra_update_draw`) -- 59 functions, header and files by four subagents | 1k fuzz cases per function in session snapshots, mutated (planted cells, flame / power-up / extra / sparkle records in every state, the clock either side of no limit, network client or alone), plus focused worlds for a flame's age on its life, a warp among bricks and the brick density; planted bugs all caught; all six sessions IDENTICAL; the 53 shadowable ones shadowed with 0 differences |

| 2.5b bombs (2026-10-15) | `hook/bomb_lib.h` (the bomb record, the pending net explodes, the explode queue, the influence grid, the player fields bombs touch, `bomb_update`'s full behaviour as reference), `hook/rw_bomb_place.cpp` (the pending table, init / reset / free, allocation, `bomb_at`, `bomb_place` with its dud roll, the cell tests, the explode queue, net explodes), `hook/rw_bomb_act.cpp` (the per-frame wrappers, kicks, punches, grabs, triggers, net moves, the influence grid); `bomb_update` whole in `hook/gnw_asm.asm` (its x87 arc; an inline jump table) -- 36 functions, header and files by three subagents | 1k fuzz cases per function in mutated snapshots (bombs in every state / type / motion, shared owners and ids, positions on and off cell centres, ages around the fuse, the queue and the pending table at their edges, holders among the real players; `bomb_update` through the x87 shim with the game's masked control word); planted bugs all caught; all six sessions IDENTICAL; the shadowable ones shadowed with 0 differences |

| 2.5c players (2026-10-15) | `hook/you_lib.h` (the player record, 10 static at 0x461bc4; teams, input tables, controls, `player_update`'s state map), `hook/rw_player_update.cpp` (`player_update`, 6.8 KB: spawning, dying, flames and pickups, disease spread, input or AI, movement and conveyors, actions, drawing, bombs), `hook/rw_you_mech.cpp` (`player_step`, input, pickups, diseases, dying and kills, bomb drops, power-up limits, bombs on the head, sparkles), `hook/rw_you_misc.cpp` (the round, controls, teams, counts and winners, cell queries, the network setters, AI slots) -- 54 functions, header and files by four subagents | 1k fuzz cases per function in mutated snapshots (the player under test pushed hard: every control type with keys held and joysticks at their thresholds, dying around "still alive", buttons and their edges, a neighbour to catch a disease, rolling bombs of its own; teams, options, start positions at the arena's edges); planted bugs all caught; all six sessions IDENTICAL; the shadowable ones shadowed |

| 2.5d AI and aliens (2026-10-16) | `hook/ai_lib.h` (the AI records, the 20 x 20 obstacle grid and the 100 walkers of the breadth-first searches, the behaviour table, the alien record, the globals), `hook/rw_ai_search.cpp` (the grid, the three searches, AI init / reset), `hook/rw_ai_think.cpp` (the campaign aliens, `ai_think` and its behaviour table, the simple behaviours), `hook/rw_ai_behave.cpp` (bombing players and bricks, escaping danger, dodging, chasing, seeking power-ups, grabbing and punching bombs) -- 43 functions, header and files by four subagents | 1k fuzz cases per function in mutated snapshots (one player made an AI with its record's tasks, timers and targets varied; the danger grid none, level or scattered; aliens planted with players and flames on their way); planted bugs all caught; all six sessions IDENTICAL, and a seventh -- the CROUTON campaign with its aliens (20261016-041115, 6188 frames) -- IDENTICAL original and new; the shadowable ones shadowed |

| 2.5e the frame and flow (2026-10-16) | `hook/flow_lib.h` (the per-frame order, `arena_play`'s states, `match_start`'s steps, the enclosure spiral, the campaign stage record and flow, the roulette and enclosure state, the statistics), `hook/rw_flow_campaign.cpp` (the campaign stages and pickers, the stage-end check, statistics, the roulette's small parts, pause), `hook/rw_flow_arena.cpp` (`arena_frame`, the closing-in walls, brick regrowth, the network bail-outs, the debug lists), `hook/rw_flow_match.cpp` (`arena_play`, `match_start`, `roulette_run`, `game_init_timing`); the roulette's two slot positions (x87) whole in `hook/gnw_asm.asm` -- 25 functions, header and files by four subagents | 1k fuzz cases for the 17 that a snapshot can reach (`arena_frame` included) in mutated worlds (a campaign in progress, the stage's clear timer at its limit, the walls part-way with players, network players and bombs on the closing cell, the regrowth clock at its interval -- the fake clock's next reading predicted); planted bugs caught (three couldn't differ: the "local" player lookup already skips network players, a player with no control is never alive, the hex dump prints nothing without a hook); the modal ones (`arena_play`, `match_start`, `roulette_run`, the campaign pickers, `game_init_timing`) checked by the seven sessions -- all IDENTICAL; the 172 shadowable 2.5 rewrites shadowed with 0 differences on all seven |

2.5e kept: `game_init_timing` is the game's one-off init (it seeds `rand` from the clock twice); `arena_frame` runs as
a GNW ticker, so a frame runs in every input pass, menus and message boxes included; the walls close one cell per
250 ms of real time (at most four a frame, the clock read once per call), close every corner and each lap's last
cell twice, and can kill an invulnerable player up to 100 times; regrowth's last time is never reset; the roulette
steps once per loop pass (its speed is the pacing's); a campaign stage can't be cleared while an AI player thinks
(every AI update zeroes the clear timer); `campaign_choose` sets the campaign going even when its file didn't
load; ESC only quits a match in demo mode. Stage 2.5 is complete: 1009 rewrites, seven sessions.

2.5d kept: `ai_think` allocates and frees two random-sized blocks every call (two `rand`s); a personality other
than 0 is fatal (so any value 0x384 above 1 would be); `search_find_powerup` tests the walker's own cell in its side
and ahead tests; the searches' fixed 20-column grid is bounds-checked against the arena; more than 100 live walkers
end the game (code 0xa); seeking a power-up resets the chase timer, not its own; `ai_shuffle_dir_offset` re-rolls on
every call and stores the wall clock's second; an alien's kill loop asks for the player on its cell 11 times
(an AI player there shields humans after it; an invulnerable human is killed 11 times) and a flame kill scores on
every step. `ai_cell_open`, `ai_behave_random_step`, `ai_behave_patrol` and `ai_behave_dodge_bombs` (with its two
helpers) are never called; they're rewritten all the same. `ai_danger_map` builds the obstacle grid;
`ai_behave_trigger` grabs.

2.5c kept: `you_kill` ignores invulnerability and `player_update` runs the dying branch anyway; FINISH can run more
than once a frame; `you_die` sends the victim's score and leaves the player's held bomb pointing at the freed record
(the next throw punches it); the "random" power-up writes its roll into the power record; the speed is divided
unsigned (enough clogs walk billions of pixel steps); an unknown death number's animation lookup never ends; the
team byte indexes 2-entry arrays unchecked (`you_count_sides` with team 7 and up reaches its own saved registers,
which a rewrite can't reproduce: teams are 0/1 in play); `player_set_name` / `player_set_net_info` /
`player_set_field_6a` / `_6c` are misnamed (powers, disease state, points, kills). Fuzz tooling: a watchdog stops a
case that runs over 10 s (FUZZ_HANG_MS), names where it was, and skips it like a fault; snapshot cases seed `rand`
afresh (they had all started from one state); snapshots drop the recording's DirectInput devices; worlds that no
game makes (death numbers without an animation, negative speeds, no frame time before a match) are kept out.

2.5b kept: searches that run off the end leave the last record's address in EAX; `bomb_place` applies a pending
net explode without freeing it; `bomb_kick` sends the "push" message and `bomb_punch` the "kick" one;
`bomb_start_punch` clears the bomb's holder but not the player's link back; the influence grid's size is a byte
count, so its bounds check only fires when the arena has grown fourfold; `player_punch_bomb` plays its sound even
when nothing was punched and always returns 1; `bomb_place` and `bombs_schedule_next_dud` read the wall clock
(sessions replay it). Fuzz tooling: snapshots now drop the sound library's sounds, fades and DirectSound (theirs
belong to the recording process); the bomb worlds use the real player records (0x461bc4).

2.5a kept: `extra_update_draw` returns the last record's address (its loop step loads the pointer before advancing
it); flame ages are read sign-extended and compared unsigned, a burnt-out brick is drawn once more as state -1, and
the animation timer loops for ever if the nominal frame time is 0; `map_set_cell` off the grid reads SOLID and so
redraws (to no effect) for any other value; `map_px_to_col` subtracts the origin twice left of it;
`map_generate` and `power_distribute` keep the network client's modal wait (a coin flip per pass asks the host for the
first missing cell); a client's clock draws the host's value unclamped. Fuzz tooling: the snapshot loader keeps the
fuzz world's C runtime thread data (a snapshot's points into the recording process, and `rand` keeps its state there).
Shadow tooling: a check saved and compared only the first 256 heap regions, and a long session reaches more (the
flame grid fell past them, so it wasn't restored between the original's run and the rewrite's); the cap is now
4096 and reaching it is logged.

### 2.6 Menus: the plan (the user, 2026-10-16)

The menus, dialogs, option screens and the scheme editor: about 56 functions, ~26 KB, all local.

- **The network screens and sync go to 2.7** (`menu_net_server` / `_client`, `options_modem_setup`,
  `options_choose_protocol`, `scheme_net_sync`, `extra_send_block`, `extra_net_end`, `menu_request_player_resend`,
  `misc_net_start_delay`): only network sessions can check them.
- **The text-console installer goes to 2.8** (`install_main` and its ten console helpers): nothing in the EXE calls
  it, and its console calls are the platform layer's. Rewritten there, fuzz-checked against a fake console.
- **The fourth session's editor gap is solved** (2026-10-16): no input was missing. That session was recorded
  before the recorder kept the schemes, and the snapshot added afterwards was the install's -- but three short
  attempts just before it (072444, 072658, 072739) had edited and saved 4CORNERS.SCH, so the session opened a
  changed file. Replaying the attempts in order rebuilt it; with it as the session's start\schemes, the ORIGINAL
  recording replays IDENTICAL (the rebased one is kept as session.rebased.bin). 072444 (6481 frames, editing)
  joins the session set. Then **two new sessions** are recorded on the original: a menu tour (every options screen, the key setup, help, info, the scheme chooser,
  the quit confirm) and a scheme-editor session (edit a scheme and its power-ups, save), each from a checklist.
- Most of 2.6 is modal (it waits on keys): the sessions check it; the fuzz takes the pieces it can reach.

| Sub-stage | What |
|---|---|
| 2.6a input + dialogs | `menu_get_key` / queue / flush, the message / yes-no / list boxes, the progress bar, the text viewer, help, info, the cursor and hint drawing, `misc_data_path`, the delay, the debug init |
| 2.6b option screens | `options_*` (match setup, keyboard config, scheme chooser, play time, memory, info, `options_menu`), the settings save / restore, `cfg_get_info` |
| 2.6c menus | `menu_main`, `menu_player_setup`, the splash, the intro, `game_main` |
| 2.6d scheme editor | the twelve `editor_*` |

Done:

| Sub-stage | Files | Checked by |
|---|---|---|
| 2.6 menus (2026-10-16) | `hook/menu_lib.h` (the menu flow and its hidden keys, every screen's layout and keys, the dialogs, the settings and where they live, the editor and its stack frame), `hook/rw_menu_dialogs.cpp` (2.6a: the key queue, data paths, progress, the message / yes-no / list boxes, help, the cursor, the delay, the watermark), `hook/rw_menu_options.cpp` (2.6b: the option screens, the match setup, the key layouts, the scheme picker, the play-time ladder, the saved settings, `cfg_get_info`), `hook/rw_menu_main.cpp` (2.6c: `menu_main`, `menu_player_setup`, the splash, the intro, `game_main`, the text viewer), `hook/rw_menu_editor.cpp` (2.6d: the scheme editor); `misc_show_info` (an x87 ratio) whole in `hook/gnw_asm.asm` -- 54 functions, header and files by five subagents | 1k fuzz cases for the 28 a snapshot can reach (the key queue, paths, progress, debug set-up, cursor, watermark, field preview, play time, settings, cfg lines, the editor's grid and tiles), planted bugs caught; the modal rest by the sessions: ten now -- the eight before (the fourth now on its original recording), a menu tour (20261016-145204) and a scheme-editor session (20261016-153931) -- all IDENTICAL original and new; the 193 shadowable 2.5 + 2.6 rewrites shadowed with 0 differences on all ten |

2.6 kept: `menu_main` never returns (quitting exits through `misc_confirm_quit`); every GNW window costs two `rand`
calls; `menu_get_key` stays the port's own (input.cpp: gamepads become keys); `misc_data_path` bumps its slot
before use and drops unknown extensions; `menu_player_setup` returns three ways that skip `campaign_end`; the
editor's '0' key (and a start on team 2 or more) asks for an animation that doesn't exist and hangs; quitting the
editor saves even when the file-name box was cancelled; a long scheme name overruns the editor's frame (the frame
layouts are kept so it lands on the same locals); the options' item 18 can't be selected; `cfg_get_info` reads
cfg.ini unbounded and exits without it. Fuzz tooling: the menu worlds plant cfg.ini as read and the editor's field.

### 2.7 Network: the plan (the user, 2026-10-16)

The game's network code: `net1_*` (153 functions, ~17 KB), `net_get_player_state`, the driver layer (`netdrv_*`,
`ipx_*`: the IPX driver over Winsock, which the port already carries over UDP in hook/net.cpp) and the nine
network screens and sync functions moved from 2.6 -- about 190 functions, ~23 KB.

- **The serial / modem library is left out** (`comm_*`, `call_*`, `modem_*`, `serial_*`: ~116 functions, ~10 KB):
  the Windows DLL keeps the original code, and the native engine reports serial and modem unavailable (the
  decision of 2026-10-13 below).
- **Network sessions, two copies on one PC over loopback**: the host with the user and AI players, the client
  joining with AI players only. Each copy records its own session: what it receives (datagrams, the bytes-waiting
  answers) and a fingerprint of what it sends, so each replays alone and its sends are checked. One LAN match of a
  few rounds, then a short one where the host quits mid-match.
- **Tooling first**: the recorder and replay for the network calls, a fake socket in the fuzz, and the network calls
  replayed inside shadow checks (like the other OS calls) so a check never sends twice.

| Sub-stage | What |
|---|---|
| 2.7a tooling | network sessions (record / replay / compare sends), the fuzz's fake socket, network calls in shadow checks |
| 2.7b drivers | `netdrv_*`, `ipx_*`, `net_get_player_state` |
| 2.7c protocol | `net1_*`: connecting, the message builders and sends, the handlers, the per-frame service |
| 2.7d screens and sync | `menu_net_server` / `_client`, `options_modem_setup`, `options_choose_protocol`, `scheme_net_sync`, `extra_send_block`, `extra_net_end`, `menu_request_player_resend`, `misc_net_start_delay` |

Done:

| Sub-stage | Files | Checked by |
|---|---|---|
| 2.7a tooling (2026-10-16) | `hook/net.cpp` (the Winsock calls under a session: socket, bind, getsockname, ioctlsocket, sendto, recvfrom, closesocket recorded and answered with a stand-in socket; every send's bytes kept and compared on replay, masked where the game never wrote them), `hook/osreplay.cpp` (the eight WSOCK32 ordinals replayed inside shadow checks, so a check never sends twice), `hook/session.cpp` (the network items, the keyboard's `Acquire` result: an unfocused copy can't acquire it, so the result is recorded (older recordings, all made in front, replay DI_OK), `trace=`), `hook/rw_misc.cpp` (`__CHK`'s stack probe: a naked `gro_touch` that touches from its own ESP; the C++ loop wrote over `chk_`'s saved registers, which hung the network replays on the rewrites) | four network sessions recorded on two copies over loopback: a LAN match (host 20261016-175553 with the user and AIs, client 20261016-175600 with AIs) and a short one the host quits mid-match (20261016-175941 / 175951) -- all replay IDENTICAL original and new |
| 2.7b-d network (2026-10-16) | `hook/net_lib.h` (the wire format, every message and who fills which bytes, the resend / ack scheme, the driver table, the screens), `hook/rw_net_drv.cpp` (2.7b: `netdrv_*` and the null driver, `ipx_*` over Winsock, the hidden `netdrv_error_string`), `hook/rw_net_core.cpp` (2.7c: modes, sequence numbers, the resend table, connect / disconnect, packets, the dispatcher, the getters and setters), `hook/rw_net_msg.cpp` (2.7c: the 40-odd builders and handlers), `hook/rw_net_menus.cpp` (2.7d: the server / client screens, the protocol and modem pickers, the scheme sync); `net1_shutdown` (x87) whole in `hook/gnw_asm.asm` -- 191 functions, header and files by subagents | 1k fuzz cases for the 166 a snapshot can reach, all IDENTICAL (the network worlds: a mode, our node and the host's, clients, games, the null driver, a resend table with real waiting messages sent by the original `net1_send`, partly acked; the ipx_* reach Winsock and are left to the sessions); the fuzz found one real bug -- the row requests are (x, y) and the host sends row y, the rewrites sent row x; 14 of 16 planted bugs caught (the other two, a `> 0` for `!= 0` on node ids, can't differ: node ids are 15-bit rand values); the four network sessions plus the ten before, the four network sessions plus the ten before all IDENTICAL original and new; the 358 shadowable 2.5-2.7 rewrites shadowed with 0 differences on all fourteen (the network matches alone check 3.2M calls); the shadow check and the replay's send check skip the bytes the five partly-filled messages never write (`net_packet_byte_defined`), in the packet and in the resend copies of the two reliable ones |

2.7 kept: five messages (game advert, join request, node list, player powers, disease) go out with the sender's stack in
their unwritten bytes (the rewrites zero them: the masks in `net_lib.h` say which bytes count); a client's node list
copies 10 bytes whatever the count; the receive loop re-counts the last datagram on its final pass and trusts every
size; a map / power-up row request is (x, y) and the host sends row y; duplicates are acked again, unknown senders'
reliable messages dropped un-acked, resends given up after 25 tries; the server screen restarts its start delay when
the SUM of the client node ids changes; `ipx_open`'s FIONBIO argument is uninitialised stack; the ring of 64
datagrams silently drops everything when full; netstats.txt's in / out columns are swapped; a client whose host
quits mid-match waits for ever with no message (session B; the original code replays it the same). Left out (the user's call):
the serial / modem library (`comm_*`, `call_*`, `modem_*`, `serial_*`) stays original. Not reached by any session:
`options_modem_setup` and `options_choose_protocol` (modal pickers; their callees are fuzzed).

### 2.8 Standalone and Linux: the plan (the user, 2026-10-17)

What is left of BM95.EXE: 540 functions, ~62 KB. Rewritten here: the GNW platform layer (38: the window,
DirectDraw, DirectInput, the message pump, the timer), the dead text-console installer (11, against a fake
console) and the float formatting the rewrites still reach (`_FtoS`, `__CvtDbl`, `__fp_binexp` and their
helpers: x87, whole in the NASM file). Replaced, not transcribed: the runtime's start-up, threads, console
input, `system` / spawn and the MBCS helpers (a native `main` and the platform API take their place). Left
out: the serial / modem library (the native engine reports it unavailable) and the 146 unreachable GNW
functions.

- **The standalone engine maps BM95.EXE and patches it**: every function entry becomes a jump to its
  rewrite, and anything else that tries to run original code is trapped and reported. The rewrites keep
  calling through game addresses, so the DLL's shadow and fuzz checks keep working unchanged; the user's
  EXE supplies the data tables and starting globals, its code bytes are loaded but never run.
- **A platform API** under the rewrites: the Win32, DirectX and Winsock calls they make go through one
  interface backed by SDL2 (window, OpenGL, audio, input, timer) and BSD sockets -- what display.cpp,
  audio.cpp, input.cpp and net.cpp already do behind fake COM objects.
- **Windows players get a standalone `bmport.exe`** pointed at their game folder; the dinput.dll stays as
  the verification build (shadow checks and the fuzz need the original code beside the rewrites).
- **Linux: a native i386 build**, tested under WSL2 on this PC (WSLg for the window and GL; 32-bit SDL2
  installed there -- ask first). MSVC `__asm` blocks (~50, mostly watcom.h / port.h) are ported, NASM builds
  elf32, the EXE image is mapped at 0x400000. The bar: the sessions replay with the same frame hashes on
  Linux as on Windows. Packaged as a tarball with its 32-bit libraries bundled and a launcher.

| Sub-stage | What | Checked by |
|---|---|---|
| 2.8a last rewrites | the platform layer, the installer (fake console), the float formatting | sessions, shadow where it can't draw twice, fuzz |
| 2.8b platform API | the OS calls behind one interface, SDL2 / sockets backends; the DLL uses it too | all sessions IDENTICAL |
| 2.8c standalone Windows | `bmport.exe`: map + patch BM95.EXE, a native `main`, a trap on any original code | all sessions IDENTICAL in the exe, 0 traps |
| 2.8d native Linux | i386 build, asm ported, the tarball | all sessions IDENTICAL under WSL2 (same frame hashes) |

Done:

| Sub-stage | Files | Checked by |
|---|---|---|
| 2.8a last rewrites (2026-10-17) | `hook/gnw_platform_lib.h` (the window, video mode, DirectDraw and DirectInput as GNW uses them: every global, the COM vtable offsets, the IAT slots each call goes through so the port's replacements still answer, the normalized key table), `hook/rw_gnw_dd.cpp` (16: the window and its procedure, the video mode, DirectDraw set-up and palette, the four show-rects), `hook/rw_gnw_dinput.cpp` (23: input set-up, DirectInput devices, the key table, the keyboard hook, the timer resolution, the message pump), `hook/install_lib.h` + `hook/rw_install.cpp` (11: the dead installer -- a GNW window, not a console) -- 50 functions (1304 rewrites in all), by four subagents | 1k fuzz cases for the 21 that run without Windows (the key table, the mask shift, the 16-bit and fake-palette paths, the show-rects against a fake DirectDraw surface, the installer with its outside calls stubbed and logged -- `system`, `chdir`, `exit`, the files, the keys, the boxes), all IDENTICAL; 17 of 19 planted bugs caught (the other two can't differ); all 14 sessions IDENTICAL original and new, 371 shadowable rewrites shadowed with 0 differences on all fourteen |

2.8a kept: the hidden dead functions beside the layer (focus / idle getters, a VESA stub, the palette-update callback
setter, a keyed row converter) stay out; `gnw_hook_input` installs a global keyboard hook with module handle 0 (likely
to fail on NT, kept); the 16-bit palette read shifts right by 2 twice; the 16-bit show-rects count `h` down in their
own argument slot; `gnw_dinput_init` fails if DirectInput exists; `gnw_create_window` asks for the screen height
before the width; failed set-ups clean nothing up; the installer's picture goes at buffer + x * 641, it is never
checked or freed, and its writable-cfg.ini check is dead. `gnw_get_start_mode` (one `ret`) can't be shadowed: a
trampoline's 5 bytes run into the next instruction. Fuzz tooling: `fuzz_end_case` (a stub of `exit` or of input
that runs out ends a case as a finish, compared), cdecl originals entered with the case's EAX (`cdecl_call_eax` in
watcom.h, also what `gnw_show_rect_8to16_stack` needed: it hands its callee argument 2 in EAX).

### 2.8b The platform API: the plan (the user, 2026-10-17)

The rewrites reach 67 imports: kernel32 28 (files, directories, time, memory, the mutex, the console), user32 15
(the window, the message pump, the keyboard hook, the cursor), winmm 9 (the timer, the multimedia timer, the
joysticks), wsock32 12 (IPX over UDP), and DirectDrawCreate / DirectSoundCreate / DirectInputCreateA. The rest of
the import table is reached only by the original start-up and the serial code, which the native `main` replaces.

- **Win32-shaped shims.** The platform API is those 67 functions themselves, written portably (SDL2, C++17,
  POSIX) with the Win32 behaviour the game relies on (results, last-error codes, handles, flags), and the IAT
  pointed at them. The rewrites don't change (still the bit-for-bit checked code), the sessions keep recording at
  the same boundary (all 14 stay valid), and the Linux build compiles the same shims.
- **One SDL path on Windows too.** The window, keyboard and mouse come from SDL everywhere: a fake HWND, window
  messages synthesised from SDL events for the game's window procedure, a DirectInput fed by SDL key and mouse
  events, display.cpp's OpenGL on an SDL context instead of WGL. Windows becomes the test bed for exactly what
  Linux runs.
- The sessions can't check live input (a replay hands back the recorded input), so the input and window steps end
  with a play test by the user: keys and layouts, mouse, gamepads, focus / Alt-Tab, fullscreen, a network match.

| Step | What | Checked by |
|---|---|---|
| 2.8b1 kernel32 | files and directories (case-insensitive paths for Linux), time and time zone, memory, the mutex, the console | a test program comparing each shim with real Windows on the same calls; all sessions IDENTICAL |
| 2.8b2 winmm | timeGetTime and the periods, the multimedia timer (a thread), the joysticks over SDL | sessions IDENTICAL |
| 2.8b3 sockets | net.cpp over portable BSD sockets (Winsock on Windows, POSIX on Linux) | the four network sessions IDENTICAL; a live LAN match |
| 2.8b4 window + input | user32 over SDL (the window, synthesised messages, cursor, title, hook no-ops), DirectInput over SDL events, display.cpp on SDL's GL context | sessions IDENTICAL; the user's play test |

Done (2026-10-17): all 75 imports on the platform API -- kernel32 30, winmm 9, wsock32 12, user32 + gdi32 24
(`hook/plat.h`, `plat_kernel32.cpp`, `plat_winmm.cpp`, `plat_net.cpp`, `plat_user32.cpp`; commits eb658d4, bdb6b36).
`test/plat_test.exe` compares the kernel32 and winmm shims with real Windows (120k checks, 0 mismatches),
`test/net_test.exe` the sockets with real Winsock and between two processes (also native i386 under WSL2),
`test/sdl_input_test.exe` the window messages, the SDL -> DIK table and DirectInput (632 checks). All 14 sessions
IDENTICAL original and new, 371 shadowed rewrites with 0 differences; the user's play test passed (keys, mouse,
pads, window, network). Device names (COMn) are refused, so serial play is off in the DLL too.

### 2.8c The standalone Windows exe (built 2026-10-17; the sessions in the exe are the user's to run)

`hook/build_exe.bat` -> `hook/build/bmport.exe`: the DLL's sources plus `hook/standalone.cpp`, compiled with
`BMPORT_STANDALONE`, linked fixed at 0x20000000, GUI subsystem, 1 MB stack committed. `bmport.exe [--game <folder>]`
(else `[standalone] game=` in a bmport.ini next to it, else the current folder, else its own); bmport.ini / bmport.log
in the game's folder as for the DLL; `tools/replay.py --exe` (or `BMPORT_EXE`) runs it instead of BM95.EXE.

- **Shared code, five `#ifdef`s**: bmport.cpp (`game_image()` = 0x400000 instead of `GetModuleHandleA(0)`; DllMain
  only in the DLL, the attach / detach bodies shared as `bmport_attach` / `bmport_detach`; the program path for the
  GetModuleFileNameA shim set by whichever mapped the game; the get_input pacing hook impossible in the exe), port.cpp
  (`original` / `shadow` refused: the exe has no original code).
- **The loader** maps the file's headers and sections (not .bss's bogus raw data), points every import slot at a trap
  that names it, then `install()` as in the DLL fills the platform API's 77 (kernel32 32: + GetModuleFileNameA and
  GetVersionExA for WinMain's rewrite; winmm 9; wsock32 12; user32 23 + gdi32 1) and the three DirectX creators.
  Windows usually has something at 0x400000 at start, so bmport.exe starts itself again suspended with the range
  reserved (as the fuzz does), in a job that dies with it.
- **No original instruction runs**: after the hooks are in, the code section is int 3 but for the 1,310 hook jumps,
  the import thunks (`jmp [IAT]`, checked), 7 data ranges the rewrites read (the baud list, GNW's font manager, the
  IPX broadcast node, utoa's two digit strings, `__fp_binexp`'s powers of ten, DirectInput's data formats) and the
  loader's 12 stubs (4 one-byte `ret` null routines, 2 jumps to hooked entries, 6 native routines: `__CloseSemaphore`,
  the stream and semaphore fini routines, sscanf's string uncget, matherr, `__STKOVERFLOW`). A vectored handler names
  any original function reached (`hook/game_functions.inc`, `tools/gen_functions.py`) and stops with a message box.
- **WinMain rewritten** (`hook/rw_gnw_winmain.cpp`: gnw_winmain, gnw_register_class, gnw_check_windows_version,
  gnw_argv_clear / build / free), shared with the DLL, whose sessions check it. argv_build's one-`movsd` copy is kept.
- **The native start-up** (`native_start`) replaces _wstart_ / __WinMainStartup / __NTMainInit / __NTInit /
  __InitRtns statement for statement, calling the rewritten pieces through their addresses (memset, strdup,
  __initPOSIXHandles, __setenvp, __setEFGfmt, __init_amblksiz, stackavail, exit) and doing the rest natively (the
  thread data, the FPU detection -> control word 0x127f, the FDIV check, __mbinit, the stream list, the signal table).
  Not installed: the runtime's SEH filter (thread data +0x54 stays 0; the exe's handler reports faults).
- `bmport.exe --check [BM95.EXE] [-v]`: maps, traps and verifies without starting the game, and runs the ORIGINAL
  start-up on the mapped code against the native one under the trap: static data, thread data, heap, WinMain's
  arguments and the FPU control word identical.

### 2.8d Native Linux: done (2026-10-18)

`hook/build_linux.sh` (under WSL) builds `hook/build/linux/bmport`, an i386 ELF, from the same sources as the
Windows DLL and exe: every MSVC `__asm` site keeps its block under `_MSC_VER` beside a GCC equivalent (the Watcom
thunks in `watcom_gcc.h`), `hook/linux/` holds the Win32 / DirectX subset the host code needs, x87 only, no PIC.
The loader maps BM95.EXE at 0x400000 and traps original code as on Windows (signal handlers instead of the
vectored one); the game runs on a 3 MB stack below the image. The Windows builds are unchanged (the DLL's code and
data byte-identical). Nothing was installed in WSL: Ubuntu already had the 32-bit SDL2, Mesa and multilib
compilers, and the Windows NASM assembles elf32.

Checked: `bmport --check` passes on Linux (the original start-up compared with the native one); **all 14 sessions
replay IDENTICAL under WSLg** (`tools/replay.py --linux`), 0 traps -- the same frame hashes as the Windows
recordings, the four network sessions included. One Linux-only fix on the way: OpenGL's `APIENTRY` is cdecl on
Linux (it had been defined as Win32's stdcall, which broke the shader set-up).

`hook/package_linux.sh` makes `dist/atomic-bomberman-port-linux-i386.tar.gz` (11 MB): the binary, a launcher
(`./bomberman <game folder>`), a readme, and every library it needs but the C library, the loader and the OpenGL
stack (those must match the system and its GPU driver). Tested from a clean extract. Nothing from the game is in it.

## Decisions (the user, 2026-10-13)

1. **The bar: bit for bit.** Same state and output as the original, proven by session replays and
   shadow checks.
2. **The standalone: 32-bit, as Viper.** The engine maps the user's `BM95.EXE` at its own address for
   its data tables and starting globals. Native Linux is an i386 build. A 64-bit rework can come later
   (an M3).
3. **Serial and modem: dropped from the native engine.** IPX over UDP covers LAN and internet play. The
   menus keep the options, and they report themselves unavailable.

## Stage 2.0, done (2026-10-14)

| Tool | Where | Checked |
|---|---|---|
| Session recorder | `hook/session.cpp`, `[session] record=1` / `play=<name>`, `tools/replay.py` | the user's match replays IDENTICAL (6,039 frames, ~10 s); corrupted hash and shifted clock caught |
| Naming pass | `tools/names/`, `tools/autoname.py`, `tools/ghidra_names.bat`, `docs/code-map.md` | all 1,753 functions named, 300+ globals |
| Thunk generator | `tools/gen_api.py` -> `hook/game_api.h`, `hook/watcom.h` | arguments from the binary (Ghidra wrong for 530); first rewrite `ani_frame_info` |
| Per-function switch | `hook/port.h` / `port.cpp`, `PORT_FN`, `[port]` | shadow: 0 differences over 139k + 11k calls; injected bugs caught every time |
| Fuzz harness | `test/fuzz.exe` (`test/build_fuzz.bat`) | 1,000,000 cases per target IDENTICAL in ~20 s; injected bugs caught; imports/faults trapped |

How a rewrite goes in: write it in `hook/rw_<module>.cpp` with an adapter and `PORT_FN(...)`; add an input
generator to `test/fuzz_targets.cpp` if it's pure; then fuzz it, shadow it in a replay, and replay every
recorded session in `new` mode.

## Stage 2.1, the runtime and memory (in progress)

| Step | Rewrites | Checked |
|---|---|---|
| 2.1a strings, memory, conversion | `hook/rw_crt.cpp`: 24 clib functions incl. Watcom's own qsort | fuzz IDENTICAL; both sessions; ~730k shadow checks, 0 differences |
| 2.1b printf, scanf | `hook/rw_printf.cpp` (sprintf, vsprintf), `hook/rw_scanf.cpp` (sscanf, vsscanf) | 1M / 300k fuzz cases each; `fuzz.exe -probe` / `-sprobe` show both sides; 113k sprintf shadow checks |
| 2.1d low-level I/O, stdio | `hook/rw_io.cpp` (34: open/read/write/lseek/close, the POSIX handle tables, errno), `hook/rw_stdio.cpp` (44: Watcom's FILE, buffers, fopen..fclose, fgetc..fread, fputc..fwrite, fseek/ftell, fflush, vfprintf/fprintf/printf/_vbprintf); `__prtf` itself ported in `hook/rw_printf.cpp` | 20k fuzz cases per function on made-up files; shadow with the OS replayed |
| 2.1e internals, helpers | heap and scanf internals switchable on their own (scanf on the game's own source record); `hook/rw_misc.cpp` (number text, strdup/strncat, getenv/environ, fills, stack probe, qsort's median) | fuzz; replays; sampled shadow |
| 2.1f directories, time | `hook/rw_dir.cpp` (opendir/readdir/_dos_find*), `hook/rw_time.cpp` (time, mktime, gmtime, TZ and the OS zone, DST rules) | fuzz with made-up finds, clock and zone; 2,407 time + 4,054 find shadow checks |
| 2.1g the way out | `hook/rw_exit.cpp` (exit/_exit/__exit, atexit, the fini routines, signal/raise and the Ctrl handler, _control87, the fatal errors) | fuzz (the exits trapped); replays end through it |
| 2.1c heap, memory.c | `hook/rw_heap.cpp`: Watcom's mini-heap allocator (malloc free realloc calloc _msize _expand _heapshrink _heapenable); `hook/rw_memory.cpp`: the 21 `mem_*` functions | 100k fuzz cases per heap function on randomly built heaps; both sessions with every allocation through the rewrite; the whole heap shadowed |
| 2.1h floats, maths | `hook/x87_math.asm` (NASM, generated by `tools/x87asm.py` from `tools/x87_math.spec`: sin/cos/tan/round, log/log10/log2, pow, exp, matherr's way, the Pentium FDIV checks, `__FDFS`, and the number side of printf/scanf: `_FtoS`, `__CvtDbl`, `strtod`, `__cnvs2d`, `modf` and Watcom's hand-written helpers), registered by `hook/rw_x87.cpp` (`PORT_ASM`); `hook/rw_efg.cpp` the C side (`_EFG_Format`, `%g`'s zero trim, the exponent, digits, justify, inf/nan, `__setEFGfmt`) | fuzz through `test/x87shim.asm` (80-bit FPU inputs, control words, the FDIV flag; FPU registers, status/control/tag words, CPU registers, ESP and memory compared), 20k cases on 53 entries, planted bugs caught; both sessions |

What the runtime turned out to be:

- **Floating point in printf and scanf comes from a hook.** `__prtf` hands `%e %f %g` to `_EFG_Format`
  and `__scnf` to `__cnvs2d` through two pointers (0x45c9d0/0x45c9d4) that a startup routine fills in
  (`__setEFGfmt`, from the init table). Until then they hold the "Floating point support not loaded"
  stub. The fuzz harness maps the image without running its startup, so 2.1b first concluded BM95 had
  no float printf; it does. The one float format in the game is a timing report printed at exit
  (`%6.3f`). `__prtf` is now ported structure for structure (its specs record is what `_EFG_Format`
  reads and writes), and the harness installs the hooks as the startup does. `%hf` is Watcom's 16.16
  fixed point, in `__prtf` itself.
- **The heap is Watcom's mini heaps** (VirtualAlloc'd regions in address order, address-ordered free
  lists, a rover, coalescing on free). The rewrite keeps every header and link in the game's memory, so
  the same calls leave the same heap, block for block. One original bug kept: `_heapshrink` releasing the
  only heap while it is malloc's rover leaves the rover on the freed region (the game always holds
  blocks, so it can't happen there).

- **The x87 code is assembly, instruction for instruction** (the user, 2026-10-14): one NASM file that
  builds into the Windows DLL now and the Linux i386 engine later (`SYM()` gives the win32 underscore).
  `tools/x87asm.py` brings byte ranges over: internal branches become labels, branches out go through
  slots holding the game's addresses (a conditional one turned round over `jmp [slot]`), the FDIV jump
  table is rebuilt over the labels, data inside a range is skipped, and every instruction is reassembled
  alone and compared with the original bytes (three come over as `db`: NASM picks another encoding).
  Watcom's position-independent table lookup (`call` a `pop edi; ret`) is replaced by the table's address.
  The integer-only C functions around it are C++ (`rw_efg.cpp`); the hand-written integer helpers
  (carry chains, `aam`, `cs:` reads) stay in the assembly with their callers. `PORT_ASM` hooks an entry
  straight to its symbol (new/original only, no shadow); only entries the game reaches from outside are
  hooked (11), the rest come along. `__log_x87_chk_thunk` sits 4 bytes before `log`, too close for a hook;
  its one outside caller (`_FtoS`) is in the same file.

Tooling added on the way:

- The fuzz harness hands both sides the same made-up `VirtualAlloc`/`VirtualFree` (a 1 MB arena), and
  traps the game's own `exit` and `printf` like imports (exit's teardown unhooks the harness's SEH chain).
- The shadow check replays the OS to the rewrite: the original's `VirtualAlloc` calls are recorded and
  handed to the rewrite (new regions zeroed again, then compared), its `VirtualFree`s deferred until the
  check is over. Footprints are saved whole (up to 96 MB: the heap reaches ~11 MB in a match).
- GNW's own allocators (`gnw_my_malloc`, memchk) and the modules' allocator thunks move to 2.2.
- `hook/osreplay.cpp`: 25 kernel32 imports (files, finds, time, last error, memory) are recorded while the
  original runs in a shadow check and answered from the record for the rewrite (bytes given compared,
  bytes handed back replayed); the fuzz has made-up files (`FuzzFs`: 6 files of 12 KB, handles, std
  handles, a hash of every call) beside the made-up memory.
- **Left to 2.8** (the user, 2026-10-14): the runtime's startup (`_wstart_`, `__WinMainStartup`, `__NTMainInit`,
  `__NTInit`, `__InitRtns` and the init routines `__init_80x87`, `__x87id`, `__mbinit`, `__NewExceptionFilter`,
  `__sig_init_tls`, `__AllocInitThreadData`), its threads (`_beginthread` at 0x451230 is reached only through
  an unused hook: `__InitMultipleThread`, `__MultipleThread*`, `__NTThreadInit/AddThread/RemoveThread/ThreadFini`,
  `__FiniSema4s`, the semaphores, the thread-data list and hooks, `begin_thread_helper`, `_endthread`),
  console input (`getch`, `getche`, `putch`, `__read_console_key`, `__NTRealKey`, the console handles; only an
  unbuffered console stdin reads it) and `system`/spawn (`spawnl/lp/vp/vpe/ve`, `_dospawn`, `__cenvarg`,
  `__ccmdline`, `__shell_switch`, `__file_exists`, `_splitpath2`, `_makepath` and the MBCS helpers; only
  `install_main` calls `system`). The native main and the platform layer replace them; `__sigint_ctrl_handler`
  (an OS callback) goes with them.
- C's rule for streams (a seek or flush between reading and writing) matters: Watcom's fwrite after an
  ungetc copies past the buffer. The fuzz setup keeps to it, as the game does.
