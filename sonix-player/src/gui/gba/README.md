# GBA UI (G2)

- One emulator page: the Gearboy tile in More (`morepage.c`, not
  renamed) opens `gearboypage.c`, whose pills are now GB | GBC | GBA.
  The GBA pill exists only in a `GBA_CORE=1` build (`GBA_CORE=0` drops
  it, its gpSP objects and nothing else; the page is exactly the old
  GB|GBC one). The separate GBA tile is gone. Scanners stay separate:
  GB/GBC keep the threaded CRC scan (`gbdb`, `gearboypage.c`), GBA
  keeps its own synchronous 256-byte header scan (`gbapage_scan()` in
  `gbapage.c`, the former list page's scanner now a pure function:
  valid `.gba` cartridges in `Games/GBA`, header title at 0xA0, file
  name fallback, sorted, rescanned on entry and on pill switch; no
  cartridge database, so no CRC lookup). Opening a row dispatches by
  the selected pill (GB/GBC -> `gearboyplay_open`, GBA ->
  `gbaplay_open`); each empty view has its own note.
- `gbaplay.c` — play page: the 480x320 picture (240x160 upscaled 2x
  integer in `gba_present()`, off the emulation thread's double
  buffer), D-pad + A/B + L/R + Select/Start touch controls driven
  through the shared multitouch reader (`gbinput.c`, keys handed to
  `gba_set_keys`) with a one-finger LVGL fallback, and the in-game
  menu in the middle of the picture (resume / save state / load
  state / settings / quit, single slot). One bottom-anchored layout for
  both panels: picture rows 0..320, `pill_y = panel_h - 76`,
  `B_Y = pill_y - 126`, `A_Y = B_Y - 142`, `DPAD_Y0 = B_Y - 126`
  (220px D-pad), L/R in the gap under the picture, menu zone
  160x120 centred on the picture. No back swipe while playing.
  Opening Settings from the menu keeps the game paused and loaded
  (`visiting_settings`, as in `gearboyplay.c`); returning rereads the
  orientation and resumes.

## Settings (shared emulator page)

The gear on the emulator page and the in-game menu's Settings row open
the one settings page (`gearboysettings.c`) in the guise set by the
entry point (`gearboysettings_set_for_gba`): GB/GBC shows palette,
shader, colour correction and boot ROM; GBA hides the GB-only cards
and shows the orientation card instead. Title and shader pill names
follow the guise on every entry.

- GBA shader (`[gba] shader`, default 0 = Pixel perfect): LCD grid
  (75%), Dot matrix (strong grid, dark corner), Scanlines — the
  Gearboy grid technique (`blit3x_grid`) at 2x (`blit2x_grid` in
  `src/system/gba/gba.c`), drawn in **portrait only**. Landscape shows
  the native 480x320 picture with no upscale for a grid to live in, so
  no shader applies there (documented behaviour, not a bug).
- GBA orientation (`[screen] gba_orientation`, 0 portrait / 1
  landscape 270 / 2 landscape 90, default portrait): the layout is the
  same in both landscapes; 90 is the player held the other way up.
  270 is the original mode; 90 runs through the same paths mirrored —
  LVGL rotation, the fb page-flipping `blit_rotated_90`, the fbdev
  fallback, the `gbinput` touch transpose, and the physical shoulders
  (in 90, Vol+ is R and Next is L, swapped by hand). Overlay-forced
  portrait, leaving the page, and the portrait restores behave the
  same in both. Any landscape arms the physical L/R.
- Migration: the old `[screen] gba_landscape` bool is the mirror of
  "orientation is not portrait". `gba_orientation_set` writes both;
  `gba_orientation_get` migrates a bool-only config (`true` reads as
  landscape 270) once, keeping the bool for older readers. The
  Settings ▸ Screen switch is the coarse form of the same preference:
  on = landscape 270, off = portrait, and it reflects a 90 choice as
  on.

Strings: `gba*`/`gearboy_gba`/`gearboy_shader_*` keys in all 14 languages,
`sonix-packer/assets/{R1,R3PII}/.../language/*.ini` (tracked) plus
the host mirror under `sonix-player/usr/resource/sonix/language/`.
The in-game menu's old landscape toggle rows (`gba_landscape_mode_*`)
stay in the files for downgrade readers; the menu row is now
Settings.

Still open (G3/G4, device): real-panel feel of L/R placement, touch
contact counts (R1 reports 2, R3 Pro II 5), performance/memory on the
R1, the 90-degree landscape and the portrait shaders on real hardware
(host SDL covers the rotation transpose, the fb blit90 and `gbinput`
do not run there), and a GBA cartridge database if one is ever shipped.
