# Atomic Bomberman (1997) data formats - M0 inventory

Source: `atomic-bomberman/installs/stock` (read-only). Findings come from Interplay's
unsupported `TOOLS\*.TXT` / `FREDIT.DOC`, the `ab_aniex` extractor (fork of mmatyas/ab_aniex),
strings in `BM95.EXE`, and Python hexdump/decoding sweeps over every file of each type.
"Verified" means a parser was run across the whole set with no failures.

## Summary

| File(s) | What | Text/bin | Pixel/sample format | Confidence |
|---|---|---|---|---|
| `DATA\ANI\*.ANI` (95) | Fredit sprite+animation container (IFF-like chunks) | bin | **16-bit RGB555**, TGA-style RLE, per-frame colour key; 28 frames 8-bit pal (CLASSICS.ANI) | High (all 2327 frames decode) |
| `DATA\ANI\MASTER.ALI` | List of .ANI files to load | text | - | High |
| `DATA\RES\*.PCX` (61) | Backgrounds, menus, powerup icons | bin | PCX v5, 8-bit RLE, 256-col VGA palette each | High |
| `DATA\RES\VALUELST.RES` | Game tuning constants (`id,value[,value..]`) | text | - | High |
| `DATA\RES\SOUNDLST.RES` | Sound-id -> RSS basename table | text | - | High |
| `DATA\RES\EXTRA<n>.RES` (2,3,4,9,10) | Per-arena special objects (arrows, conveyors, warps, trampolines) | text | - | High (syntax), Medium (semantics) |
| `DATA\RES\*.CAM` (3) | Campaign stage lists | text | - | High |
| `DATA\SCHEMES\*.SCH` (68) | Map layout + spawns + powerup overrides | text | - | High |
| `DATA\SOUND\*.RSS` (2027) | Headerless raw PCM (SFX + music) | bin | 22050 Hz, 16-bit signed LE, **stereo** | High |
| `DATA\SOUND\*.GIF` (10) | Stray 493x400 GIF87a images, not referenced by the EXE | bin | GIF | High (irrelevant) |
| `COLOR.PAL` | 256-entry 6-bit VGA palette + 32 KB RGB555->index lookup | bin | - | High |
| `0..9.RMP` | Player colour remap: 256-byte index remap + RGB % triple | bin | 8-bit index | High (layout), Medium (use) |
| `FONT0/1/6.FON` | 1-bpp proportional bitmap fonts | bin | 1 bpp | High (decoded) |
| `*.BM` (10) | In-game help/info pages, text with `<IMGxxx>` / `<ESC>` tags | text | - | High |
| `MESSAGES.TXT` | All UI strings, `id,"text"` | text | printf `%` specifiers | High |
| `CFG.INI` | `hdhome`/`cdhome` paths, sound/net on-off | text | - | High |
| `LEVELS.DAT` | 4 opaque bytes (`81 fb bf 33`) | bin | - | **Low** - unknown |
| `TRAILER.SFA` | Interplay MVE movie (despite the extension) | bin | MVE | High |
| `INTRO\BMINTRO.EXE` | Self-playing exe with an embedded MVE at offset 52850 | bin | MVE | High |
| `INSTALL.DAT`, `AUTORUN.DAT` | Installer/autorun archives (big-endian directory) | bin | - | Medium (not needed) |
| `BM95.RES` | Watcom-compiled Win32 resources (sig `WATCOMRC` with high bit set) | bin | - | High (not needed) |
| `THEME\THEME.ZIP` | Win95 Plus! desktop theme | zip | - | High (not needed) |
| `TOOLS\BOMBPAL.PCX` | Reference palette for artists; == COLOR.PAL palette << 2 | bin | 8-bit | High |

Runtime-generated files referenced by the EXE (not shipped): `options.ini`, `nodename.ini`,
`sound.ini`, `bmstats.dat/.txt`, `critlog.txt`, `netstats.txt`, `*.snd`/`*.cds`/`*.hds` (sound cache),
`*.plt`.

All text files are CRLF, `;` starts a comment (also trailing), and several end with a DOS
`0x1A` EOF byte - parsers must ignore it. The EXE resolves resources as
`%s/%s/%s.<ext>` (hdhome/cdhome + `data\<dir>` + name) and is case-insensitive (DOS names).

---

## .ANI - sprite and animation container

Produced by Interplay's DOS tool Fredit. All little-endian.

**File header (16 bytes):** `"CHFILEANI "` (10 bytes) + u32 payload length + u16 id.

**Chunk:** `char[4] tag; u32 length; u16 id;` then `length` bytes. Top-level chunks per file:

| Tag | Size | Meaning |
|---|---|---|
| `HEAD` | 48 | File header (mostly constant; field at +4 = 100 in most files) |
| `PAL ` | 8192 | Fredit palette/remap data (8-byte hdr `00 00 00 01 08 00 00 00`) - not needed for 16-bit frames |
| `TPAL` | 1028 | 4-byte hdr `03 00 00 01` + 256 x 4-byte palette - target palette, not needed |
| `CBOX` | 4 | Always `16,16` (u16,u16) - meaning unknown (cell/collision box?) |
| `FRAM` | var | One image (container) |
| `SEQ ` | var | One named animation sequence (container) |

**FRAM** children: `HEAD` (2 bytes, usually `03 64`), `FNAM` (NUL-terminated source name like
`BRIK00.TGA`), `CIMG` (pixels), occasionally `ATBL` (11 frames, BFONT.ANI etc. - unknown, ignorable).
Frames are indexed in file order (0-based); sequences refer to them by index.

**CIMG layout:**
```
u16 type        4 = 16-bit RGB555 RLE (2299 frames), 11 = 8-bit palettised RLE (28, CLASSICS.ANI only)
u16 flags       4 on almost all type-4 frames (colour key active?), 0 on 56
u32 hdr_size    24, or 1056 when a palette block follows (24 + 8 + 1024)
u32 ?           0
u16 width, height
u16 hot_x, hot_y        anchor point (tiles 40x36 use 20,35 = bottom-centre)
u16 key_colour          RGB555 transparent colour, per frame (0x4210, 0x7F7F, 0x7C1F, 0 ...)
u16 ?           0
[hdr_size-24 bytes: 8-byte palette header + 256 x 4-byte palette, for type 11 / some type 4]
u16 a (17 for type 4, 16 for type 11), u16 b (12)
u32 comp_size + 12
u32 raw_size    = w*h*bpp
comp_size bytes of RLE, then a 0xFF terminator byte (2299/2327 frames)
```
**RLE** is exactly TGA RLE: header byte `h`, `n=(h&0x7F)+1`; if `h&0x80` repeat the next pixel
n times, else copy n literal pixels. Pixel = 2 bytes (type 4) or 1 byte (type 11). Rows top-down.
No pixel in the whole corpus has bit 15 set, so it is **RGB555**, not 565; the renderer should
upload as RGBA (555 -> 8888) with key colour -> alpha 0.

**SEQ** children: `HEAD` (96 bytes; NUL-terminated name in the first 32, rest is
uninitialised junk), then one `STAT` per animation state. `STAT` children:
- `HEAD` (46 bytes): u16 `delay` (30 in 2761 states, 0xFFFF in 655 - probably "hold/no advance";
  the remaining 44 bytes are always zero).
- `FRAM` (12 or 22 bytes): u16 `count`, then `count` x {u16 frame_index, s16 dx, s16 dy, u16 0, u16 0}.
  Multi-sprite states (count=2) exist in 3 sequences (CORNER6, KICK, XPLODE17).

The game looks sequences up **by name** across all files in MASTER.ALI. 249 sequences; naming
patterns from the EXE: `walk|stand|walkbomb|standbomb|kick|punch|pickup <dir> [green]`,
`die green <n>` (1-24), `cornerhead <n>` (0-12), `tile <level> brick|solid|blank`,
`flame brick <level>`, `flame center|mid<dir>|tip<dir> green`, `bomb regular|jelly|trigger green`,
`power <name>`, `extra arrow|conveyor <dir>`, `extra trampoline`, `extra warp 1`,
`ghost|rover <dir>`, `kface <dir>`, `hurry`, `shadow`, `goldman`, `numeric font`, etc. Directions are
`north|south|east|west`. "green" is the base player colour that gets remapped (see RMP).

Port needs: chunk walker, TGA-RLE decoder, frame atlas, name->sequence map, per-state frame
list with offsets relative to the frame hotspot. **Unknowns:** exact delay units (30 likely = ms or
1/1000 s step; confirm against the 20 fps reference clock), 0xFFFF semantics, CBOX, ATBL,
CIMG flags bit meaning. `ab_aniex` only extracts frames (SEQ is unimplemented) and writes the RLE
straight into a TGA type-10 file - consistent with the above.

## MASTER.ALI

Text. Lines `-name.ani` load a file; `;` comments out (stock disables trigbomb, flame, bomanim2).
Order seems not to matter since lookup is by sequence name. 76 files listed; 19 .ANI on disk are
unreferenced (classics, bomb alternates, powers variants, etc.).

## .PCX (DATA\RES)

Standard ZSoft PCX v5, RLE, 8 bpp, 1 plane, 256-colour palette appended (`0x0C` + 768 bytes).
`FIELD0-10` arena backgrounds, `GLUE0-6` transition screens, `VICTORY0-9`, `TEAM0/1`, `TITLE`,
`MAINMENU`, `RESULTS`, `ROULETTE`, `DRAW`, `BONUS` are 640x480. `POW*.PCX` are 40x36 powerup
icons (same as a tile cell). Most carry their own palette; a few equal BOMBPAL. The game runs
16-bit, so each PCX is expanded through its own palette. Any stock PCX decoder works.

## VALUELST.RES - game constants

Text, `id,value[,value...]` with `;` comments; the ID must stay fixed (the EXE exits if one is
missing). Values that a reimplementation should honour (all tagged "PGT" in the file are gameplay):

- **Clock:** nominal reference rate 20 fps (`25`, `30`); max frame step 150 ms (`31`). Speeds are in
  1/100 px per reference frame. Many durations are in reference frames.
- **Bomb:** fuse 40 frames (`41`); kicked bomb speed 1000, punched 1300 (`300/301`); punch arc 65 /
  bounce 20 (`660/661`); pick-up pause 2 (`665`); pick-up arc curve (`500-506`); jelly punch
  direction change 1-in-3 (`667`); wall closing on a bomb detonates it (`46`).
- **Player:** start speed 923 (`42`); skate +150, clogs -150 (`90/91`); start loadout 1 bomb,
  flame 2, nothing else (`50-64`); caps: 8 bombs, 8 flame, 4 skates, 1 of each ability (`550-564`);
  head-hit loses 1 + rand(3) powers (`670/671`); trampoline 30 frames, 35 px/frame (`680/681`).
- **Field:** powerup counts per level (`400-412`; negative = that many 1-in-10 rolls); no
  "over-powerful" powerups in the first 40 s (`102`); level count 11 (`35`); per-level tile
  regeneration seconds (`340-350`, only cemetery/haunted = 4) with clear radius 4 (`695`);
  ice control delay ms per level (`450-460`, hockey 250); random-level eligibility (`1150-1161`);
  conveyor speeds 250/350/450 (`190-192`); default enclosement depth (`27/28`).
- **Match:** round length 150 s (`100`), hurry at 60 s left (`101`); wins per match 2 (`310`);
  team colours shown after 40 frames (`32`); default spawn cells for 10 players (`600-618`,
  negative wraps from right/bottom).
- **Diseases:** destroyable, time-limited, multiply on spread, curable 1-in-10, last 300
  (`120-138`).
- **Duds:** every 180+rand(180) s, 1-in-3 chance, wait 120+rand(200) frames (`320-324`).
- **Counts:** 24 death anims (`105`), 13 cornerhead anims (`330`), 7 glue screens (`16`) -
  must match across net peers.
- **Player colours:** RGB percentages for remap tables 0-9 (`200-247`).
- **AI / campaign:** AI threat look-ahead, brick-blast and powerup-reach constants (`900-920`);
  ghost/rover turn chances and campaign scores (`1200-1320`).
- UI layout coordinates for menus/HUD (`110-119`, `700-815`), roulette wheel (`1000-1010`),
  net retransmit timeouts (`1100-1110`), sound cache sizes (`3-9`).

## SOUNDLST.RES

Text, `id,basename` -> `DATA\SOUND\<basename>.RSS`. 1051 entries, 974 distinct files. IDs are grouped
into ranges by event and the game picks randomly within a range (comments mark range ends, e.g.
200-299 explosions, 1100-1110 per-arena music, 2700-2799 hurry, 3000+ per-disease). Some ranges
are hard-coded (140-142 only for the closing-wall slam). 3 entries are deliberate dummies (`xxx`,
`0`) or missing (`ZAHPU111`). 1056 RSS files are unreferenced (unused voice takes).

## .RSS - audio

Headerless raw PCM, **22050 Hz, 16-bit signed little-endian, stereo interleaved** (stated in
SOUNDLST.RES and PLAYSH.TXT; data looks like L/R pairs). Music lives here too (e.g. 12.8 MB
GENERIC.RSS ~ 146 s). 25 files have a byte count of 2 mod 4 - truncate to whole frames. Total 445 MB:
a port should transcode to Ogg/Opus at import time. PSS.TXT also mentions `.RSM` (none shipped).

## .SCH - schemes (maps)

Text, machine-written, `-X,...` records:
- `-V,2` version; `-N,<name>`; `-B,<0-100>` brick density (% of `:` cells actually filled).
- `-R,<row>,<15 chars>` x 11 rows: `#` solid, `:` brick candidate, `.` empty. **Grid is 15 x 11.**
- `-S,<player 0-9>,<x>,<y>[,<team 0/1>]` spawn cells (team field absent in older files).
- `-P,<powerup 0-12>,<bornwith>,<has_override>,<override_value>,<forbidden>,<comment>`.
  Powerups: 0 bomb, 1 flame, 2 disease, 3 kick, 4 skate, 5 punch, 6 grab, 7 spooge, 8 goldflame,
  9 trigger, 10 jelly, 11 super-bad disease, 12 random.
The EXE writes these with `-R,%2u,%s` and `-P,%2u,%2d,%d,%2d,%2d,%s` (in-game editor).
Arena art (FIELD/TILES/XBRICK index) is chosen separately from the scheme.

## EXTRA<n>.RES - arena specials

Text, loaded as `extra%u.res` for arena n (stock: 2, 3, 4, 9, 10). Records:
- `-A,<dir>,<x>,<y>` direction arrow (redirects moving bombs); dir N/S/E/W.
- `-C,<dir>,<x>,<y>` conveyor cell.
- `-W,<group>,<index>,<x>,<y>,<dest index>` warp hole.
- `-T,<x>,<y>` trampoline; `H,H` = random hidden placement (assumed).
Negative coordinates wrap from the right/bottom edge.

## .CAM - campaign definitions

Text, `-C,<name>,<levelno>,<scheme>,<rovers>,<rover speed>,<ghosts>,<ghost speed>,<AIs>,<AI difficulty (unused)>`.
Scheme name is a .SCH basename. Three campaigns (Crouton, Ghosts, Simple).

## COLOR.PAL

33536 bytes = 768-byte VGA palette (6-bit components; entry 0 stored as `ff ff ff`) + 32768-byte
lookup: index by RGB555 value -> nearest palette index (verified: ~10/189 avg error). Same palette
as `TOOLS\BOMBPAL.PCX` >> 2. Indices 100-174 are the green player ramp.

## .RMP - player colour remaps (0-9)

259 bytes: 256-byte palette-index remap (non-zero only for 100-174, the green ramp) + 3 bytes RGB in
percent (e.g. 100,100,100 white; 100,0,10 red). 76% of WALK.ANI pixels map into 100-174 via the
COLOR.PAL LUT, so the likely pipeline is RGB555 -> LUT index -> if 100-174, RMP[index] ->
palette colour. VALUELST `200-247` holds similar but not identical RGB defaults. A port can
reproduce this exactly with the two tables, or approximate with a hue swap on green pixels.

## .FON - bitmap fonts

```
u32 glyph_count (128 or 256), u32 height (16/17), u32 ?, 8 bytes ?
glyph_count x { u32 width, u32 offset }      offset from end of table
glyph bitmaps: height rows x ceil(width/8) bytes, 1 bpp, MSB = leftmost
```
Verified: data size equals the last glyph's end; glyphs render correctly. Loaded as `font%d.fon`.
Additional coloured fonts are ANI sequences (`numeric font` in BFONT/KFONT.ANI).

## .BM - help pages

Plain CRLF text shown by the in-game reader (README, MANUAL, OPTIONS, NETWORK, EDITOR, INPUT,
ROULETTE, CREDITS, LOW/HIGHMEM). Inline tags: `<IMGname>` draws `DATA\RES\name.PCX`, `<ESC>`.
Not a bitmap format.

## MESSAGES.TXT

Text, `id,"string"` (quotes optional), C printf specifiers must be preserved. Arena names at
150-160 (149 = random), default net node names from 500 (count in VALUELST `47`).

## CFG.INI / LEVELS.DAT

CFG.INI: `hdhome=`, `cdhome=`, `soundonoff=`, `netonoff=`, optional `debug=`. LEVELS.DAT is 4 bytes,
read next to `credits.bm` in the EXE; purpose unknown (unlock flag, checksum or campaign progress).

## Movies

`TRAILER.SFA` and the payload of `INTRO\BMINTRO.EXE` are standard Interplay MVE
("Interplay MVE File\x1A" magic, 640x480 per header) - decodable by FFmpeg (`interplay_mve`).
A port can transcode once at import.

## Not needed by a port

`INSTALL.DAT`, `AUTORUN.DAT` (installer packs: font .AAF/.FON, PCX, WAV, BMP), `BM95.RES`, `THEME.ZIP`,
`DATA\SOUND\*.GIF`, DirectX setup DLLs, tool EXEs.

## Open questions

1. ANI state `delay` units (30 vs 0xFFFF) and the CIMG `flags` field; CBOX and ATBL meaning.
2. Is player recolouring really COLOR.PAL LUT + RMP, or a 16-bit tint from VALUELST 200-247?
   Settle by screenshotting each colour in game.
3. Arena pixel origin of the 15 x 11 grid on the 640x480 field (cells are 40x36 from the tile
   frames; 600x396 total) - not in VALUELST, needs measuring from FIELD*.PCX / a screenshot.
4. EXTRA<n> numbering: confirm it is 0-based arena index (same as FIELD<n>/TILES<n>), and the
   `-W` field semantics and `-T,H,H`.
5. LEVELS.DAT contents.
6. Exact random-pick rules inside SOUNDLST ranges (only first N used in some ranges).
