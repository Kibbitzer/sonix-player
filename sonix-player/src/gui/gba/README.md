# GBA UI (G2)

- `gbapage.c` — list page ("gba" tile in More/`morepage.c`): valid
  `.gba` cartridges in `Games/GBA` on the card, named by header title
  (0xA0), cleaned file name as fallback, sorted, rescanned on entry.
  Files failing the header check (Nintendo logo, fixed byte, size)
  are not listed. No cartridge database ships for GBA, so no CRC
  lookup and no scan thread: one 256-byte read per candidate.
- `gbaplay.c` — play page: the 480x320 picture (240x160 upscaled 2x
  integer in `gba_present()`, off the emulation thread's double
  buffer), D-pad + A/B + L/R + Select/Start touch controls driven
  through the shared multitouch reader (`gbinput.c`, keys handed to
  `gba_set_keys`) with a one-finger LVGL fallback, and the in-game
  menu in the middle of the picture (resume / save state / load
  state / quit, single slot). One bottom-anchored layout for both
  panels: picture rows 0..320, `pill_y = panel_h - 76`,
  `B_Y = pill_y - 126`, `A_Y = B_Y - 142`, `DPAD_Y0 = B_Y - 126`
  (220px D-pad), L/R in the gap under the picture, menu zone
  160x120 centred on the picture. No back swipe while playing.

Strings: `gba*` keys in all 14 languages, `sonix-packer/assets/{R1,R3PII}/.../language/*.ini`
(tracked) plus the host mirror under `sonix-player/usr/resource/sonix/language/`.

Still open (G3/G4, device): real-panel feel of L/R placement, touch
contact counts (R1 reports 2, R3 Pro II 5), performance/memory on the
R1, and a GBA cartridge database if one is ever shipped.
