# Atomic Bomberman port

A modern port of **Atomic Bomberman** (Interplay, 1997) for Windows and Linux. The game's code is rewritten and checked
against the original by replaying recorded sessions, comparing every frame. It runs in a window or fullscreen at any
size, at a steady frame rate, with modern gamepads and network play that works on today's networks.

**You need your own copy of the game** (version 1.0, the one with `BM95.EXE`). The port reads the art, sound, levels and
data tables from it, and no game files are included here.

Not affiliated with Interplay, Hudson Soft or Konami. Atomic Bomberman and Bomberman belong to their owners.

## Play it

Download from [Releases](https://github.com/HerbFargus/atomic-bomberman-port/releases).

**Windows:** unzip into your Atomic Bomberman folder (the one holding `BM95.EXE`) and run `bmport.exe`.

**Linux:** unpack anywhere and run `./bomberman "/path/to/your/Atomic Bomberman"`. It needs a recent distribution
(glibc 2.43 or newer, such as Ubuntu 26.04) with 32-bit C and OpenGL libraries; the packages are listed in its README.

The game only has to be copied off the CD; it doesn't need its installer.

### Controls

| | |
|---|---|
| Alt+Enter | fullscreen / window |
| F1 | help |
| Gamepad in a match | d-pad or left stick moves, A / Cross drops a bomb, B / Circle is the special |
| Gamepad in menus | d-pad or left stick moves, A or Start selects, B goes back |

Up to 10 gamepads (Xbox, PlayStation, Switch and others) work and can be plugged in at any time. Keyboard controls are
the game's own.

### Settings

Optional: make a text file called `bmport.ini` in the game folder.

```ini
[display]
fullscreen=1          ; start fullscreen

[pacing]
fps=60                ; leave out to follow your display's refresh rate; 0 = unlimited, as the original

[net]
host=203.0.113.5      ; only to join an internet game: the host's address
port=25669            ; only to change the UDP port (everyone must match)
```

### Network play

The game's IPX runs over UDP, so Windows and Linux players can join each other.

- **LAN:** nothing to set up. Allow the game through your firewall if it asks.
- **Internet:** the host forwards UDP port 25669 on their router, and everyone else sets `host=` to the host's address.
  This is built in but hasn't had a real test between two homes yet.

Serial and modem play aren't supported.

If something goes wrong, `bmport.log` in the game folder says what happened. Please include it when you open an issue.

## How it works

`bmport.exe` maps your `BM95.EXE` into memory for its data tables and replaces its code: every function that runs is one
of 1,310 rewrites, and anything else would be trapped and reported. The Windows calls the game makes go to a small
platform layer over SDL2 and OpenGL, which is also what makes the Linux build possible.

Most rewrites are C++ that follows the original function by function. A few routines (the x87 maths, the MMX blits and
some mixed integer/float functions) are kept as assembly generated from the original program, so that results match bit
for bit.

The same sources also build `dinput.dll`, a developer tool: loaded by the original `BM95.EXE`, it can run an original
function and its rewrite side by side and compare them. Players don't need it, so it isn't in the releases.

- `hook/` -- the engine: `rw_*.cpp` are the rewrites, `plat_*.cpp` the platform layer, `standalone.cpp` the program
- `test/` -- the fuzz tester and platform tests
- `tools/` -- Ghidra and Python analysis, and `replay.py`, which replays recorded sessions
- `docs/m0-scope.md` -- what the original program is; `docs/m2-scope.md` -- the rewrite plan and results
- `docs/data-formats.md` -- the game's file formats

## Build it

- **Windows:** Visual Studio 2026 Build Tools (C++), NASM, and the SDL2 2.32.10 Visual C++ development package unpacked
  beside this repository as `..\sdl2\SDL2-2.32.10`. Then `hook\build_exe.bat` (`hook\build\bmport.exe`), or
  `hook\build.bat` for the developer DLL.
- **Linux:** a 32-bit (multilib) GCC, NASM, `libsdl2-dev:i386` and `libgl-dev:i386`. Then `hook/build_linux.sh` and
  `hook/package_linux.sh`.

`bmport.exe --check` tests a build against your `BM95.EXE` without starting the game.

## Licence

GPL-3.0 (`LICENSE`) for this project's own work; it gives no rights in the original game. The releases bundle SDL2 (zlib
licence), and the Linux one also carries the shared libraries it needs under their own licences.
