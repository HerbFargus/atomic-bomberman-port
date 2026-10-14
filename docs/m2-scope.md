# M2 scope: rewriting the game, toward a native Linux build

Goal: every function of `BM95.EXE` rewritten in C++, checked against the original, until none of the
original code runs. The result is a standalone engine that loads the user's own game files and builds
natively for Windows and Linux. This is the same route viper-racing-port took (its M3).
Status: **2.0 done** (2026-10-14); **2.1 runtime + memory in progress** (2.1a-c done). Decisions below.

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
