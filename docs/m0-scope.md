# M0 scope: Atomic Bomberman port

Goals (chosen 2026-10-12): a modern port that runs well on current PCs, and preservation. Modding and
lifting limits are not goals. Added 2026-10-13: native Linux. It comes from M2, once all the game code is
rewritten into a standalone engine; until then Linux runs the port under Wine. Route: the same as viper-racing-port. A proxy `dinput.dll` hooks the
original `BM95.EXE`, then the platform layer and the game code are replaced function by function and
checked against the original.

## The binary

- **BM95.EXE**: 424,448 bytes, linked 1997-07-12 02:12 UTC, sha256 `d1ff5f6f…6b3857`.
- **Toolchain**: Watcom C/C++32 (linker 2.18, sections `BEGTEXT`/`DGROUP`, Watcom runtime banner
  dated 1988-1995). The game is plain C. Its engine calls itself "Delirium" (© 1997 Interplay).
- **No symbols**: no map, no debug info, no Rich header.
- **Unoptimised**: most game functions keep an EBP frame, save every register and keep locals in
  memory, so they decompile almost like source.
- **Imports**: DDRAW (`DirectDrawCreate`), DSOUND (`DirectSoundCreate`), DINPUT (`DirectInputCreateA`
  only, which is the proxy hook point), WINMM (joystick, timers), WSOCK32 (12 functions by ordinal),
  and KERNEL32 serial-port and modem calls.
- **Calling convention (`__watcall`)**:
  - Arguments go in EAX, EDX, EBX and ECX, then on the stack, and the callee pops the stack.
  - The result comes back in EAX.
  - A function may clobber the registers it took arguments in and preserves all others. For example,
    the 2-argument `0x425fb9` saves EBX and ECX but not EDX.
  - Varargs functions (`sprintf` etc.) are stack-based and the caller cleans up.
  - Ghidra has no Watcom spec. `tools/AddWatcall.java` registers one as a program spec extension.

## Function inventory

| Step | Functions | Code covered |
|---|---|---|
| Ghidra auto-analysis | 1,176 | 70% |
| + relocation targets with a prologue, starts after rets and Watcom padding (`tools/find_starts.py`) | 1,724 | 95% |

The remaining ~14 KB is data in the code section (jump tables, FPU-emulator tables) plus the import
stubs. Compare Viper's ~3,700 real functions: this is about half the size, in plain C, with no classes.

## Module map (`tools/modules.py` → `out/modules.csv`)

The debug allocator takes `__FILE__`: `malloc(size, tag, "ani.c")`, `free(p, "ani.c")`,
`realloc(p, n, "ani.c")`. Error strings are prefixed `"sound.c: "` or `"soundPauseAll: "`.
Functions that reference such a string are tagged directly. Untagged functions between two tags of the
same file are tagged by contiguity, since Watcom links each object file as one block.

- **Tagged so far:** 307 functions in 22 named files. Link order: campaign, aliens, scheme, extra,
  options, search, ai, net1, misc, graf, datafile, ani, you, bombs, power, map, flame, tunes, pcx,
  color, memory.
- **Untagged spans, identified by their strings:**
  - **0x401000–0x42c9f9**: game modules between the named ones (schemes, extras/options writer,
    AI search, player, bombs, powerups, flames, menus, "hurry", results/victory screens).
  - **0x42dae0–0x444547, 89 KB / 360 functions: Interplay's GNW95 library.** This is the same
    window/button/input/font/debug layer as Fallout 1/2. Evidence: `GNW95 Class`, `GNW95MUTEX`,
    `scr%.5d.bmp` screen dumps, the `DEBUGACTIVE` mono/log/screen/gnw debug switch, and font%d.fon.
    fallout1-ce/fallout2-ce are public reimplementations of GNW and useful as a reference for
    identifying these functions. **They are not a source to copy.**
  - **0x444630–0x457e3e, 67 KB**: the memory checker ("Memory header stomped"), a serial and modem
    comms library (`\\.\COM%d`, AT command set, DCB dump: Greenleaf CommLib style) and the Watcom C
    runtime.
  - **Sound** wraps DirectSound behind HMI SOS-style error codes (`sound.c: SOS …`). Music and SFX
    are raw PCM (see data-formats.md).
- **Next steps for naming:** call-graph affinity (helpers called only from one module) and Watcom
  runtime signatures for the CRT.

## Data formats

See [data-formats.md](data-formats.md). Everything a port needs is understood well enough to load:
- **Sprites:** ANI, Fredit chunks, RGB555 with RLE.
- **Images:** PCX, 8-bit.
- **Sound:** RSS, raw 22 kHz 16-bit stereo PCM.
- **Maps:** SCH, a text 15x11 grid.
- **Tuning:** VALUELST.RES, text constants.
- **Fonts:** FON, 1 bpp.
- **Video:** the intro and trailer are Interplay MVE.

The rendering is 2D at 640x480, mixing 8-bit PCX backgrounds and 16-bit sprites. This needs checking
in game: either a 16-bit DirectDraw surface, or 8-bit with COLOR.PAL's RGB555→index table.

## Decompile check

`tools/ghidra_decompile.bat` writes `out/decomp_sample.c`:
- `you_getinput` (0x41e61e) reads as the original logic. It shows the player table at 0x461bc4
  (0x98 bytes per player) and input types 0–4 (none, keyboard sets A/B, joystick, mouse, network).
- The arena grid is `int cells[w*h]` at `*0x46222c`, with w at 0x4648ac and h at 0x4648b4.
  - Cell lookup: 0x425fb9; off the grid it returns 1 (solid).
  - Pixel → column/row: 0x42665c and 0x4266a3.
- `ani` frame lookup (0x41c5e0): a 5-argument function (4 registers plus the stack), correctly typed.

## Hook proof (`hook/bmport.cpp`)

The proxy `dinput.dll` forwards `DirectInputCreateA` to the system DLL, checks the timestamp
(0x33c6e80c) and the prologue bytes, then replaces the cell lookup (0x425fb9, 39 callers) with
identical C++. A naked thunk saves ECX and EDX around the MSVC code. Calls are counted in
`bmport.log`. Built with `hook/build.bat` (VS 18 Build Tools, x86).

Test installs:
- `atomic-bomberman/installs/stock`: pristine; hashes in `installs/PRISTINE.json`.
- `atomic-bomberman/installs/port`: the same files plus `dinput.dll`.

## Open (needs the game running)

1. Does stock BM95 run on Windows 11 as is, and what breaks? (Display mode, palette, sound, input,
   networking.)
2. Hook proof: does `bmport.log` show the hook and the cell-lookup counts after a match?
3. Is the game deterministic per tick? Does netplay send only inputs? This decides whether the M3
   record/replay bit-for-bit check carries over.
4. The surface format (8- or 16-bit) and the frame timing (the data says a 20 fps reference clock).

## M0 results (2026-10-12)

- Stock BM95 runs on Windows 11 with no fixes.
- The hook proof works: the cell lookup ran 5.4 million times through the new C++ in one match, and
  the game played normally.
