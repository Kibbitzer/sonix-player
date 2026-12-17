#ifndef GBA_H
#define GBA_H

#include <stdbool.h>
#include <stdint.h>

// The running Game Boy Advance emulator: a thread producing frames, a
// framebuffer to look at, ten buttons to press. Same contract as
// src/system/gearboy/gearboy.h, over the gpSP core (src/gba/gbacore.h).
//
// Pacing comes from the audio, not from a clock. Each emulated frame
// produces ~549 stereo samples at the native 32768 Hz; the runtime
// resamples them (statefully, across frames) to the DAC's 44100 Hz and
// writing them to an ALSA PCM opened with a short buffer blocks until
// the card has consumed them, so video and sound cannot drift apart.
// Without a PCM the loop paces itself with a ~16 ms sleep instead.
//
// The core emits RGB565 (see gbacore.h for the evidence), so there is
// no colour conversion, only the 2x upscale to 480x320. That upscale
// runs on the UI thread inside gba_present(), reading the small
// 240x160 buffer the emulation thread has just finished; the core
// renders each frame straight into the other double-buffer slot (see
// gba_core_run_frame_buffer), so there is no frame copy, and it never
// writes the buffer the UI is reading.

#define GBA_SCREEN_W 480
#define GBA_SCREEN_H 320

// (Landscape is a display rotation, owned by main.c/power.h; this
// framebuffer stays the portrait 480x320 the page stretches.)

#define GBA_TITLE_MAX 128

// Display orientation for the play page, persisted as [screen]
// gba_orientation (0/1/2). The legacy [screen] gba_landscape bool is
// the mirror of "not portrait", kept written for older readers:
// gba_orientation_set writes both, and gba_orientation_get migrates
// an old bool-only config (true reads as landscape 270) without
// deleting anything. 1 is the original landscape (rotation 270);
// 2 is rotation 90, the same logical layout held the other way up.
typedef enum {
	GBA_ORIENT_PORTRAIT = 0,
	GBA_ORIENT_LAND270 = 1,
	GBA_ORIENT_LAND90 = 2,
} gba_orientation_t;

gba_orientation_t gba_orientation_get(void);
void gba_orientation_set(gba_orientation_t orient); // writes enum + bool mirror, saves

// The shader (the real panel's pixel grid, as in gearboy.c): [gba]
// shader, 0 pixel perfect (default) .. 3. Reread by the settings page
// on the GUI thread, which is also where the upscale runs. The grid
// is drawn in portrait only: landscape shows the native 480x320
// picture with no upscale for a grid to live in, so the play page
// reports its mode with gba_set_shader_portrait(!landscape).
void gba_refresh_video_settings(void);
void gba_set_shader_portrait(bool portrait);

// Starts a game. `rom_path` is the file on the card, `title` the name
// to show. False when the path is empty, a game is already running,
// or memory for the buffers runs out. Stops music playback first: a
// PCM has one writer.
bool gba_start(const char *rom_path, const char *title);

// Stops the game: the thread ends, the battery save is flushed next
// to the ROM, the core is destroyed and the buffers are freed. Safe
// to call when nothing is running, and more than once. Anyone holding
// the framebuffer (gba_screen()) must drop it before calling this.
void gba_stop(void);

bool gba_running(void);

// The game did not start: the ROM does not load, or memory ran out.
// False until that is known, since startup happens on the thread.
bool gba_failed(void);

// The running game's title, for the page. Empty when not running.
const char *gba_title(void);

// The framebuffer, 480x320 RGB565. NULL until a game is running.
// Only the UI thread writes it, inside gba_present().
const uint16_t *gba_screen(void);

// Takes the emulation thread's last finished frame and upscales it
// 2x into the framebuffer above. Call from the UI thread, immediately
// before invalidating. False when there is nothing to show yet.
bool gba_present(void);

// Frames produced so far. The UI watches it to redraw only when
// there is something new.
uint32_t gba_frame_count(void);

// All button states at once, as a mask of GBA_KEY_* (src/gba/gbacore.h).
// Written by the UI/input side; the emulation thread copies the mask
// into the core between frames, and only there.
void gba_set_keys(uint16_t mask);

// Physical shoulder keys, kept apart from the touch mask above: the
// input threads set their bits here (landscape mode only, see
// system.c) and the emulation thread feeds the core key_mask |
// phys_keys, so a touch packet recomputing the touch mask can never
// clear a shoulder key that is still held, nor the reverse. Pausing
// clears both masks, and clearing every bit at once is for mode
// changes and leaving the page: no L/R stays pressed behind them.
void gba_set_phys_keys(uint16_t mask);
void gba_phys_key(uint16_t bit, bool down);

// Whether the physical capture is armed: the play page sets it while
// loaded in landscape with no menu or system overlay up (the same
// shape as volume_overlay_allow_outside_player). system.c asks here
// and also checks running, paused and screen-on itself.
void gba_set_keys_armed(bool armed);
bool gba_keys_armed(void);

// ---------------------------------------------------------------------------
// Pausing, and what can be done while paused
// ---------------------------------------------------------------------------

// Stops emulation without tearing anything down: the thread stays
// alive, the core stays in memory, the ROM stays loaded. The PCM
// stays open and is fed silence, one frame at a time, which paces
// the loop and keeps the DAC from underrunning. Pausing clears the
// key mask, so no direction stays pressed behind a menu.
void gba_set_paused(bool paused);
bool gba_paused(void);

// Saves or reloads machine state (the single slot, `<rom>.state1`
// next to the ROM). Neither call does the work: they post a request
// that the emulation thread services between frames while paused.
// Call these with emulation paused.
void gba_request_savestate(void);
void gba_request_loadstate(void);

// The outcome of the last request, once: reading it consumes it.
//   0  nothing new
//  +1  saved    +2  loaded
//  -1  save failed    -2  load failed
int gba_take_state_result(void);

#endif /* GBA_H */
