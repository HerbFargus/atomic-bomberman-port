# M1.1 Frame pacing

## What the original does

- **No frame limit.** The original never caps its frame rate. VALUELST #30 ("how many frames per
  second are we gonna attempt to get", 20) is only used as the nominal rate. On a modern PC it runs
  at 800–3,800 fps and keeps one core busy.
- **Variable timestep.** The arena frame (`0x42a191`, a GNW ticker) sets
  `frame_ms = now - last` (`0x464958`), capped at VALUELST #31 (150 ms). It then advances everything by
  that amount.
- **Movement.** Each frame, `accum += speed * frame_ms / 50`, where 50 = 1000 / VALUELST #30, stored
  at `0x46494c`. The player's step loop (`0x41ec84`) moves one pixel and subtracts 100 for as long as
  `accum > 0`. Cornering slides are part of those steps, so they are time-based too.
- **Things that do count frames** (`frame_no`, `0x464994`). None of these changes game speed:
  - the AI danger-map refresh (`0x4090e7`);
  - one effect animation (`0x420e39`);
  - the order bombs are placed in, for the remote trigger;
  - the blink of the "hurry" graphic.
- **Every loop calls GNW's `get_input`** (`0x43a508`) once per pass. That is where the message pump
  and the tickers run, so it is the natural place to pace.

## The hook

`get_input` waits for the next frame deadline before it runs:
- a high-resolution waitable timer for the bulk of the wait, then a spin for the last ~1.5 ms;
- no catch-up after a stall.

The cap comes from `bmport.ini` `[pacing] fps=`. The default is 60; `fps=0` is the original unlimited
behaviour.

## Measured (speed probe in bmport.cpp: pixels moved ÷ game time between steps, all players)

| Run | fps | Moving players' speed, by 10 s window |
|---|---|---|
| 2 | 60.0 steady | 238, 240, 240, 257, 290 px/s |
| 4 | 1,390–3,175 (uncapped) | 245, 219, 237, 250, 241, 261, 267 px/s |

Game speed is the same either way, within the noise of different matches and powerups. 60 fps also
frees the CPU core. If 60 fps feels slower, that comes from input latency and how motion looks, not
from game speed. Polling input at 60 Hz instead of ~1,400 Hz adds up to ~16 ms. Presenting in step
with vsync (the display stage) is the place to address that.

Also: skates raise speed during a match, so a fresh round at base speed can feel slower whatever the
frame rate.

(Runs 1 and 3 used earlier versions of the probe that overstated speeds at high frame rates.)
