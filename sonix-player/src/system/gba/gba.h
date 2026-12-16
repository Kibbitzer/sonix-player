#ifndef GBA_H
#define GBA_H

#include <stdbool.h>
#include <stdint.h>

// Runtime skeleton for the Game Boy Advance emulator. See gba.c for the design
// notes and TODO(G1) list. No UI calls these yet; every entry point is a stub
// that reports "not available".

// Panel framebuffer after the 2x upscale: 240x160 -> 480x320 RGB565.
#define GBA_SCREEN_W 480
#define GBA_SCREEN_H 320

#define GBA_TITLE_MAX 128

// Starts a game. False until the G1 runtime and real gpSP core exist.
bool gba_start(const char *rom_path, const char *title);

// Stops the emulation thread and frees its buffers. Safe when not running.
void gba_stop(void);

bool gba_running(void);

// Finished 480x320 RGB565 frame. NULL until a game is running.
const uint16_t *gba_screen(void);

// Copies the latest finished frame into gba_screen() on the UI thread.
bool gba_present(void);

// Button state as a mask of GBA_KEY_* (src/gba/gbacore.h).
void gba_set_keys(uint16_t mask);

#endif /* GBA_H */
