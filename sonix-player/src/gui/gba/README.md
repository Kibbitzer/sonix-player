# GBA UI (G1 minimum)

What exists now is only what G1 needs to compile, run and be smoke-tested
on the host — the G2 UI in `PLAN.md` replaces it:

- `gbapage.c` — list page ("gba" tile in More/`morepage.c`): `.gba` files
  in `Games/GBA` on the card, named by file name, rescan on entry.
- `gbaplay.c` — play page: the 480x320 picture (RGB565 straight from the
  core, 2x upscale in `gba_present()`), a starting/failed veil, tap the
  picture to pause/resume, back out of the page to stop.

Deliberately not yet (G2): header/database ROM names, touch controls
(D-pad, A/B, L/R, Start/Select), in-game menu (save state/load
state/quit/settings) — the runtime (`src/system/gba/gba.h`) already
exposes `gba_set_paused`/`gba_request_savestate`/`gba_take_state_result`
for that menu, mirroring Gearboy. Layout for both 480x800 (R1) and
480x720 (R3 Pro II), and the 14-language strings (`gba`,
`gba_empty_note`), land with G2.
