#include "gba.h"

#include <stddef.h>

// Runtime skeleton for the Game Boy Advance mode (G1 in PLAN.md). Stub only:
// nothing here runs an emulator or allocates buffers until gpSP is integrated.
//
// Planned design, following src/system/gearboy/gearboy.c but kept separate:
//
// - Emulation thread: one worker owns the core (src/gba/gbacore.h), loads the
//   ROM from microSD, and runs one frame per iteration. Before start, stop
//   music playback and drop cover/music caches so the GBA buffers are
//   ephemeral and freed on stop; peak target <= ~24 MB extra with a <=16 MB ROM.
//
// - Video: double buffer two 240x160 frames (RGB555 native from gpSP, or
//   RGB565 if the core emits that). The emulation thread fills the back buffer;
//   the UI thread converts to RGB565 if needed and upscales 2x to 480x320 in
//   gba_present(), then swaps. The emulator thread never writes the buffer the
//   UI is reading, so no mid-screen seam shows.
//
// - Audio: GBA APU produces 32768 Hz stereo s16. Resample to the DAC rate
//   (44100 or 48000 Hz) in the runtime, then write blocking PCM with the same
//   ~46 ms buffer as Gearboy. The blocking write paces frames at 59.73 Hz;
//   no timer sleep. Resampler quality vs CPU cost: TODO(G1) measure on R1.
//
// - Input: gbinput.c pattern, multitouch pad (D-pad, A/B, L/R, Start/Select)
//   mapped to GBA_KEY_* and passed with gba_set_keys().
//
// - Saves: SRAM/Flash/EEPROM battery files next to the ROM; a single save-state
//   slot serviced on the emulation thread while paused, as Gearboy does.
//
// - Memory/code: dynarec cache allocated at start and freed at stop; executable
//   memory and cache flush still VERIFICAR on kernel 4.4 (see src/gba/README.md).
//
// TODO(G1): replace these stubs with the thread, buffers, resample and save
// handling once G0 validates performance and the gpSP licence is cleared.

bool gba_start(const char *rom_path, const char *title) {
	(void)rom_path;
	(void)title;
	return false;
}

void gba_stop(void) {
}

bool gba_running(void) {
	return false;
}

const uint16_t *gba_screen(void) {
	return NULL;
}

bool gba_present(void) {
	return false;
}

void gba_set_keys(uint16_t mask) {
	(void)mask;
}
