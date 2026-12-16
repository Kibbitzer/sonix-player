#ifndef GBACORE_H
#define GBACORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The gate between the player, which is C, and the Game Boy Advance core,
// which is C++. See src/gba/README.md.
//
// The core is the vendored gpSP (src/gba/core/, pinned upstream commit and
// licence in src/gba/README.md). The interpreter runs on the host; the MIPS
// dynarec runs on the target when its cache maps, else the interpreter.

#ifdef __cplusplus
extern "C" {
#endif

// GBA screen size. 2x upscale is 480x320, inside both panel sizes.
#define GBA_WIDTH 240
#define GBA_HEIGHT 160
#define GBA_FRAME_PIXELS (GBA_WIDTH * GBA_HEIGHT)

// Native GBA audio rate: 32768 Hz on hardware. PCM is stereo interleaved s16.
// A 59.73 Hz frame makes about 549 stereo frames; the max leaves margin.
#define GBA_NATIVE_AUDIO_RATE 32768
#define GBA_AUDIO_MAX_FRAMES 4096

// Framebuffer format: RGB565 (the core is built with
// FRONTEND_SUPPORTS_RGB565), 240x160, row pitch 240 pixels. The panel path
// upscales 2x to 480x320; no format conversion is needed.

// Input bit mask, one bit per button. TODO: map to gpSP button values.
#define GBA_KEY_A 0x0001
#define GBA_KEY_B 0x0002
#define GBA_KEY_SELECT 0x0004
#define GBA_KEY_START 0x0008
#define GBA_KEY_RIGHT 0x0010
#define GBA_KEY_LEFT 0x0020
#define GBA_KEY_UP 0x0040
#define GBA_KEY_DOWN 0x0080
#define GBA_KEY_R 0x0100
#define GBA_KEY_L 0x0200

typedef struct gba_core gba_core_t;

// Creates a core. NULL when memory runs out.
gba_core_t *gba_core_create(void);
void gba_core_destroy(gba_core_t *core);

// Initialises the core. `bios_path` may be NULL to use HLE BIOS; a real BIOS
// is optional and user-supplied, never shipped. False on allocation error.
bool gba_core_init(gba_core_t *core, const char *bios_path);

// Loads a ROM from a file path. False on error.
// The memory variant always returns false: upstream load_gamepak_raw reads
// from a file only, and a borrowed-buffer load would need a vendored patch.
bool gba_core_load_rom_file(gba_core_t *core, const char *path);
bool gba_core_load_rom_data(gba_core_t *core, const void *data, size_t size);

// Runs one emulated frame (240x160, 59.73 Hz). False without a loaded ROM.
bool gba_core_run_frame(gba_core_t *core);

// Full button state as a mask of GBA_KEY_*.
void gba_core_set_input(gba_core_t *core, uint16_t keys);

// Finished framebuffer, 240x160 RGB565. NULL until initialised.
const uint16_t *gba_core_framebuffer(gba_core_t *core);

// Drains up to `max_frames` stereo frames of s16 interleaved audio into
// `samples` (2 int16 per frame). Returns frames written; 0 when empty or on
// error. Runtime resamples 32768 Hz to 44100/48000 Hz.
size_t gba_core_audio(gba_core_t *core, int16_t *samples, size_t max_frames);

// Native output rate in Hz (GBA_NATIVE_AUDIO_RATE), 0 without a core.
unsigned gba_core_audio_rate(gba_core_t *core);

// Single save-state slot (whole core state to/from `path`). False on error.
bool gba_core_save_state(gba_core_t *core, const char *path);
bool gba_core_load_state(gba_core_t *core, const char *path);

// Stops emulation and releases core state. Safe to call more than once.
void gba_core_shutdown(gba_core_t *core);

#ifdef __cplusplus
}
#endif

#endif /* GBACORE_H */
