# GBA UI (placeholder)

No UI exists yet. Planned for G2 in `PLAN.md`:

- ROM list on microSD (`.gba`) with header/database names.
- Game screen: 240x160 upscaled 2x to 480x320, touch controls (D-pad, A/B, L/R,
  Start/Select, up to 5 contacts), in-game menu (save state/load state/quit).
- Layout must fit both 480x800 (R1) and 480x720 (R3 Pro II); strings in the
  14 existing languages and both UI trees.
- Depends on `src/system/gba/` runtime (stub today).
