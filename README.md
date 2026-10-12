# atomic-bomberman-port

A modern port of Atomic Bomberman (Interplay, 1997), built the same way as viper-racing-port: a proxy
`dinput.dll` hooks the original `BM95.EXE`, and its platform layer and game code are replaced function by
function, checked against the original. You need your own copy of the game; nothing from it is in this
repository.

- `docs/m0-scope.md` -- what the binary is and how it is put together
- `docs/data-formats.md` -- the game's file formats
- `tools/` -- Ghidra and Python analysis (out/ holds everything derived from the game, never committed)
- `hook/` -- the DLL
