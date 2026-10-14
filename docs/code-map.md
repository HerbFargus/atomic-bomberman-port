# Code map: what each part of BM95.EXE is

Generated from the naming pass (`out/names.csv`, built by `tools/autoname.py` from `tools/names/`). Names
and summaries are ours; every function has one. Modules in address order (a module can span gaps):

| Module | Functions | Code | From | To |
|---|---|---|---|---|
| campaign | 10 | 1.9 KB | 401010 | 40179f |
| aliens | 12 | 2.1 KB | 4017be | 401f76 |
| stats | 2 | 0.4 KB | 40200c | 402150 |
| editor | 12 | 3.4 KB | 4021a8 | 40330e |
| roulette | 6 | 1.9 KB | 40334e | 403a9c |
| scheme | 12 | 4.5 KB | 403abe | 404be9 |
| extra | 15 | 4.2 KB | 404cda | 405d7e |
| options | 18 | 12.4 KB | 405de3 | 4080dc |
| search | 9 | 4.0 KB | 40902a | 409c1f |
| game | 60 | 32.4 KB | 4090e7 | 42be22 |
| ai | 21 | 7.5 KB | 40a0c2 | 40be02 |
| net1 | 154 | 16.8 KB | 40bee7 | 410262 |
| misc | 44 | 11.1 KB | 410ebf | 4148e5 |
| graf | 59 | 10.6 KB | 41495a | 4175c6 |
| ? | 13 | 1.4 KB | 41739c | 44d3d4 |
| install | 11 | 3.1 KB | 4175db | 417866 |
| memory | 21 | 1.3 KB | 418225 | 418756 |
| sound | 79 | 12.8 KB | 418777 | 41bb0b |
| datafile | 11 | 1.3 KB | 41bb56 | 41c016 |
| ani | 19 | 6.5 KB | 41c0ba | 41da5c |
| you | 51 | 9.6 KB | 41dbfe | 422928 |
| bombs | 35 | 4.7 KB | 422991 | 424dfe |
| power | 19 | 3.6 KB | 424ecf | 425cdf |
| map | 15 | 2.1 KB | 425d22 | 4265eb |
| flame | 7 | 1.2 KB | 426c4c | 427115 |
| tunes | 38 | 8.7 KB | 427138 | 428ce3 |
| pcx | 5 | 1.1 KB | 429aa9 | 429de7 |
| gnw | 430 | 114.0 KB | 42be50 | 44b688 |
| crt | 364 | 37.3 KB | 433ac0 | 456a1c |
| net | 35 | 4.5 KB | 43b81d | 446710 |
| memchk | 4 | 0.4 KB | 444550 | 44470c |
| comm | 95 | 6.9 KB | 445c4d | 4500e0 |
| import | 67 | 0.4 KB | 457b38 | 457e38 |

Region boundaries, corrected by the naming pass:

- **0x401000-0x42be50, the game.** campaign, aliens, stats, the scheme editor, the Goldman roulette, scheme,
  extra, options, search/ai, net1 (the protocol), clock/match/menus, misc, graf, an HD installer, sound (Interplay's
  sound library), memory, datafile, ani, you, bombs, power, map, flame, tunes, pcx, game flow.
- **0x42be50-0x443f64, GNW95**, with the IPX/null network drivers at 0x43b98d-0x43bdde. It holds debug, color,
  the dialogs, mouse, text, buttons, keyboard layouts, input, the window manager, the db file library, grbuf
  drawing and svga/DirectDraw.
- **0x443f64-0x444550, Watcom clib** (math, memcmp/strncmp, fseek/ftell, atexit).
- **0x444550-0x445a27, GNW** (memory checker, DirectInput, VCR input record/playback, rect lists).
- **0x445a93-0x446880, the modem and serial network drivers** and the network library's print hook.
- **0x446880-0x44b688, GNW** (LZSS, assoc files, MMX blits, argv).
- **0x44ca20-0x450050, a Greenleaf-style CommLib** (COM ports, Hayes AT commands).
- **The rest to 0x458000: the Watcom C runtime and the import stubs.**
