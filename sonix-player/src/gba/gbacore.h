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

// Framebuffer format: RGB565, 240x160, row pitch 240 pixels. Evidence in
// the vendored core: the Makefile builds it with
// -DFRONTEND_SUPPORTS_RGB565, USE_XBGR1555_FORMAT is nowhere defined, so
// convert_palette() in core/common.h:108-110 expands each 15-bit GBA
// colour to 16 bits, and the blend masks in core/video.cc:1734-1736 are
// the RGB565 fields (R 0xF800, G 0x07E0, B 0x001F). The core therefore
// emits RGB565 already: no RGB555->RGB565 conversion anywhere in the
// player (that would convert twice and shift the colours). The panel
// path only upscales 2x to 480x320.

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

// Initialises the core. `bios_path` may be NULL: without a valid user
// BIOS the project HLE BIOS (core/bios_hle.c) handles SWIs and the IRQ
// vector; with one, the classic BIOS path at 0x08 is kept. A BIOS is
// optional and user-supplied, never shipped (`gba_bios.bin` beside the
// ROM is also recognised at load). The runtime passes NULL today.
// False on allocation error.
bool gba_core_init(gba_core_t *core, const char *bios_path);

// Loads a ROM from a file path. False on error, including a file that
// cannot be a cartridge: under 256 bytes (no room for a GBA header),
// over 32 MB (the 32 MB ROM space at 0x08000000, and ROM_BUFFER_SIZE in
// gpsp_config.h), or a header the ROM list page would also reject (the
// Nintendo logo at 0x04 and the fixed 0x96 at 0xB2; the core's
// load_gamepak accepts non-cartridges, so the gate lives here). Size and
// header are checked before the core sees the file, so an invalid ROM
// fails without disturbing core state.
// The memory variant always returns false: upstream load_gamepak_raw reads
// from a file only, and a borrowed-buffer load would need a vendored patch.
bool gba_core_load_rom_file(gba_core_t *core, const char *path);
bool gba_core_load_rom_data(gba_core_t *core, const void *data, size_t size);

// Runs one emulated frame (240x160, 59.73 Hz). False without a loaded ROM.
bool gba_core_run_frame(gba_core_t *core);

// Runs one frame rendering straight into caller-owned `fb` (240x160
// RGB565, GBA_FRAME_PIXELS pixels), so the emulation thread never copies
// the core's frame out between frames. `fb` must stay valid until the
// next run on this core; NULL renders into the facade's own buffer (the
// gba_core_run_frame behaviour). The runtime hands over the double
// buffer it is about to publish; the UI upscales the published one.
bool gba_core_run_frame_buffer(gba_core_t *core, uint16_t *fb);

// Full button state as a mask of GBA_KEY_*.
void gba_core_set_input(gba_core_t *core, uint16_t keys);

// Finished framebuffer, 240x160 RGB565. NULL until initialised. The
// facade's own buffer unless the last frame ran via
// gba_core_run_frame_buffer(), then the caller's buffer for that frame.
const uint16_t *gba_core_framebuffer(gba_core_t *core);

// Drains up to `max_frames` stereo frames of s16 interleaved audio into
// `samples` (2 int16 per frame). Returns frames written; 0 when empty or on
// error. Runtime resamples 32768 Hz to 44100/48000 Hz.
size_t gba_core_audio(gba_core_t *core, int16_t *samples, size_t max_frames);

// Native output rate in Hz (GBA_NATIVE_AUDIO_RATE), 0 without a core.
unsigned gba_core_audio_rate(gba_core_t *core);

// Battery-backed RAM (SRAM/Flash/EEPROM): the core's single
// gamepak_backup buffer (core/gba_memory.h:393, 128 KB), sized by the
// detected type -- SRAM 32 KB, Flash 64/128 KB by bank count, EEPROM
// 8 KB (the same sizes the core itself uses in
// normalize_blank_backup_for_detected_type, gba_memory.c:3232-3237).
// Load must happen after gba_core_load_rom_file(), which is where the
// type is detected; a missing file is not an error on load (first boot
// of that cartridge). Both are false without a loaded ROM. Must be
// called on the emulation thread, like the save states. Saves are
// written through a `<path>.tmp` sibling renamed over `path`, so an
// interrupted write keeps the previous save instead of truncating it.
//
// The battery file stays the raw gamepak_backup bytes under the name
// the runtime derives from the ROM path (`<rom>.sav`); the save state
// below additionally carries the loaded ROM's CRC32 up front, so a
// state left behind by a different cartridge is refused, not loaded.
bool gba_core_load_battery(gba_core_t *core, const char *path);
bool gba_core_save_battery(gba_core_t *core, const char *path);

// Single save-state slot (whole core state to/from `path`). False on error.
bool gba_core_save_state(gba_core_t *core, const char *path);
bool gba_core_load_state(gba_core_t *core, const char *path);

// Stops emulation and releases core state. Safe to call more than once.
void gba_core_shutdown(gba_core_t *core);

#ifdef __cplusplus
}
#endif

#endif /* GBACORE_H */
