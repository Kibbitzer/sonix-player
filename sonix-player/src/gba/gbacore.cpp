// C facade over the vendored gpSP core (src/gba/core, see README.md and
// PATCHES.md). The core keeps its state in globals, so one gba_core exists
// at a time; create() only allocates the facade struct.

#include "gbacore.h"

extern "C" {
#include "core/common.h"
#include "core/bios_hle.h"
// Detected at ROM load (gba_memory.c) but not declared in its header;
// the battery size below keys off it, as the core's own
// normalize_blank_backup_for_detected_type does.
extern u32 backup_type_reset;
}

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <sys/stat.h>

struct gba_core {
	bool initialized;
	bool rom_loaded;
	bool jit_mapped;
	uint16_t keys;
	uint16_t *owned_fb; // facade's own framebuffer; freed here, never a caller's
	uint32_t rom_crc;   // CRC32 of the loaded ROM file, binds the save state
};

static gba_core_t *active_core = NULL;

// input.c asks the registered callback either per button (upstream ids) or
// with RETRO_DEVICE_ID_JOYPAD_MASK for the combined bitmask. The facade key
// bits (GBA_KEY_*) match gpSP's BUTTON_* values, so only the retropad-id
// translation is needed here.
static int16_t gba_input_state(unsigned port, unsigned device, unsigned index,
                               unsigned id) {
	(void)port;
	(void)device;
	(void)index;
	uint16_t keys = active_core ? active_core->keys : 0;
	if (id == RETRO_DEVICE_ID_JOYPAD_MASK) {
		uint32_t mask = 0;
		if (keys & GBA_KEY_B) mask |= 1u << RETRO_DEVICE_ID_JOYPAD_B;
		if (keys & GBA_KEY_SELECT) mask |= 1u << RETRO_DEVICE_ID_JOYPAD_SELECT;
		if (keys & GBA_KEY_START) mask |= 1u << RETRO_DEVICE_ID_JOYPAD_START;
		if (keys & GBA_KEY_UP) mask |= 1u << RETRO_DEVICE_ID_JOYPAD_UP;
		if (keys & GBA_KEY_DOWN) mask |= 1u << RETRO_DEVICE_ID_JOYPAD_DOWN;
		if (keys & GBA_KEY_LEFT) mask |= 1u << RETRO_DEVICE_ID_JOYPAD_LEFT;
		if (keys & GBA_KEY_RIGHT) mask |= 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT;
		if (keys & GBA_KEY_A) mask |= 1u << RETRO_DEVICE_ID_JOYPAD_A;
		if (keys & GBA_KEY_R) mask |= 1u << RETRO_DEVICE_ID_JOYPAD_R;
		if (keys & GBA_KEY_L) mask |= 1u << RETRO_DEVICE_ID_JOYPAD_L;
		return (int16_t)mask;
	}
	switch (id) {
		case RETRO_DEVICE_ID_JOYPAD_B: return (keys & GBA_KEY_B) != 0;
		case RETRO_DEVICE_ID_JOYPAD_SELECT: return (keys & GBA_KEY_SELECT) != 0;
		case RETRO_DEVICE_ID_JOYPAD_START: return (keys & GBA_KEY_START) != 0;
		case RETRO_DEVICE_ID_JOYPAD_UP: return (keys & GBA_KEY_UP) != 0;
		case RETRO_DEVICE_ID_JOYPAD_DOWN: return (keys & GBA_KEY_DOWN) != 0;
		case RETRO_DEVICE_ID_JOYPAD_LEFT: return (keys & GBA_KEY_LEFT) != 0;
		case RETRO_DEVICE_ID_JOYPAD_RIGHT: return (keys & GBA_KEY_RIGHT) != 0;
		case RETRO_DEVICE_ID_JOYPAD_A: return (keys & GBA_KEY_A) != 0;
		case RETRO_DEVICE_ID_JOYPAD_R: return (keys & GBA_KEY_R) != 0;
		case RETRO_DEVICE_ID_JOYPAD_L: return (keys & GBA_KEY_L) != 0;
		default: return 0;
	}
}

gba_core_t *gba_core_create(void) {
	return new (std::nothrow) gba_core{false, false, false, 0, NULL, 0};
}

void gba_core_destroy(gba_core_t *core) {
	if (core && core->initialized) {
		gba_core_shutdown(core);
	}
	delete core;
}

bool gba_core_init(gba_core_t *core, const char *bios_path) {
	if (!core) {
		return false;
	}
	if (core->initialized) {
		return true;
	}
	init_gamepak_buffer();
	init_sound();
	core->owned_fb = (uint16_t *)malloc(GBA_SCREEN_BUFFER_SIZE);
	gba_screen_pixels = (u16 *)core->owned_fb;
	if (!gba_screen_pixels) {
		// init_gamepak_buffer() above already allocated the ROM buffers;
		// hand them back or a failed init leaks them (memory_term frees
		// exactly what init_gamepak_buffer allocated).
		memory_term();
		return false;
	}
	// Native rate (header contract); the core renders at sound_frequency.
	sound_frequency = GBA_NATIVE_AUDIO_RATE;
	sound_frequency_changed();

#ifdef HAVE_DYNAREC
#if defined(MMAP_JIT_CACHE)
	// Mirror upstream retro_init: map the translation caches near the text
	// segment; on failure dynarec_enable stays 0 and the interpreter runs.
	rom_translation_cache = (u8 *)map_jit_block(ROM_TRANSLATION_CACHE_SIZE +
	                                            RAM_TRANSLATION_CACHE_SIZE);
	if (rom_translation_cache) {
		ram_translation_cache = &rom_translation_cache[ROM_TRANSLATION_CACHE_SIZE];
		core->jit_mapped = true;
		dynarec_enable = 1;
	} else {
		// Not silent: the interpreter fallback is a large slowdown, and
		// on the device it is the difference between playable and not.
		rom_translation_cache = NULL;
		ram_translation_cache = NULL;
		fprintf(stderr, "gba: dynarec cache does not map; interpreter fallback\n");
	}
#endif
#endif

	// Optional user BIOS; anything else (missing, wrong first byte)
	// runs the project HLE BIOS (core/bios_hle.c, incl. the IRQ
	// trampoline at 0x18). A real BIOS keeps the classic 0x08 path.
	memset(bios_rom, 0, sizeof(bios_rom));
	bool real_bios = bios_path && load_bios((char *)bios_path) == 0 &&
	                 bios_rom[0] == 0x18;
	if (!real_bios) {
		memset(bios_rom, 0, sizeof(bios_rom));
	}
	bios_hle_init(real_bios ? 1 : 0);

	libretro_supports_bitmasks = true;
	retro_set_input_state(gba_input_state);
	active_core = core;
	core->initialized = true;
	return true;
}

// The Nintendo logo every GBA header carries at 0x04..0x9F, byte for
// byte the table the vendored core checks (core/cpu.cc gba_header_logo)
// and the ROM list page checks (src/gui/gba/gbapage.c). The core's
// load_gamepak nonetheless boots non-cartridges, so the facade gates on
// it before the core ever sees the file.
static const unsigned char gba_facade_header_logo[156] = {
	0x24, 0xFF, 0xAE, 0x51, 0x69, 0x9A, 0xA2, 0x21, 0x3D, 0x84, 0x82, 0x0A,
	0x84, 0xE4, 0x09, 0xAD, 0x11, 0x24, 0x8B, 0x98, 0xC0, 0x81, 0x7F, 0x21,
	0xA3, 0x52, 0xBE, 0x19, 0x93, 0x09, 0xCE, 0x20, 0x10, 0x46, 0x4A, 0x4A,
	0xF8, 0x27, 0x31, 0xEC, 0x58, 0xC7, 0xE8, 0x33, 0x82, 0xE3, 0xCE, 0xBF,
	0x85, 0xF4, 0xDF, 0x94, 0xCE, 0x4B, 0x09, 0xC1, 0x94, 0x56, 0x8A, 0xC0,
	0x13, 0x72, 0xA7, 0xFC, 0x9F, 0x84, 0x4D, 0x73, 0xA3, 0xCA, 0x9A, 0x61,
	0x58, 0x97, 0xA3, 0x27, 0xFC, 0x03, 0x98, 0x76, 0x23, 0x1D, 0xC7, 0x61,
	0x03, 0x04, 0xAE, 0x56, 0xBF, 0x38, 0x84, 0x00, 0x40, 0xA7, 0x0E, 0xFD,
	0xFF, 0x52, 0xFE, 0x03, 0x6F, 0x95, 0x30, 0xF1, 0x97, 0xFB, 0xC0, 0x85,
	0x60, 0xD6, 0x80, 0x25, 0xA9, 0x63, 0xBE, 0x03, 0x01, 0x4E, 0x38, 0xE2,
	0xF9, 0xA2, 0x34, 0xFF, 0xBB, 0x3E, 0x03, 0x44, 0x78, 0x00, 0x90, 0xCB,
	0x88, 0x11, 0x3A, 0x94, 0x65, 0xC0, 0x7C, 0x63, 0x87, 0xF0, 0x3C, 0xAF,
	0xD6, 0x25, 0xE4, 0x8B, 0x38, 0x0A, 0xAC, 0x72, 0x21, 0xD4, 0xF8, 0x07,
};

static bool gba_header_valid(const char *path) {
	unsigned char hdr[256];
	FILE *fp = fopen(path, "rb");
	if (!fp) {
		return false;
	}
	size_t got = fread(hdr, 1, sizeof(hdr), fp);
	fclose(fp);
	return got == sizeof(hdr) &&
	       memcmp(hdr + 0x04, gba_facade_header_logo, sizeof(gba_facade_header_logo)) == 0 &&
	       hdr[0xB2] == 0x96;
}

// IEEE CRC32 of the whole ROM file, streamed. One sequential pass at load
// (the core reads the file again right after); the value binds the save
// state to this cartridge. False when the file cannot be read fully.
static bool gba_rom_crc32(const char *path, uint32_t *out) {
	static uint32_t table[256];
	static bool table_ready = false;
	if (!table_ready) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++) {
				c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
			}
			table[i] = c;
		}
		table_ready = true;
	}
	FILE *fp = fopen(path, "rb");
	if (!fp) {
		return false;
	}
	uint32_t crc = 0xFFFFFFFFu;
	unsigned char buf[16384];
	size_t got;
	bool ok = true;
	while ((got = fread(buf, 1, sizeof(buf), fp)) > 0) {
		for (size_t i = 0; i < got; i++) {
			crc = table[(crc ^ buf[i]) & 0xFFu] ^ (crc >> 8);
		}
	}
	if (ferror(fp)) {
		ok = false;
	}
	fclose(fp);
	if (ok) {
		*out = crc ^ 0xFFFFFFFFu;
	}
	return ok;
}

// Writes `size` bytes to `<path>.tmp` beside `path`, then renames over
// it: an interrupted save keeps the previous file intact. False (and no
// trailing .tmp left behind) on any error or a path with no room for the
// suffix. Same directory, so the rename stays on one filesystem.
static bool gba_write_file_atomic(const char *path, const void *data, size_t size) {
	char tmp[1024];
	int n = snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	if (n < 0 || (size_t)n >= sizeof(tmp)) {
		return false;
	}
	FILE *fp = fopen(tmp, "wb");
	if (!fp) {
		return false;
	}
	bool ok = fwrite(data, 1, size, fp) == size;
	if (fclose(fp) != 0) {
		ok = false;
	}
	if (!ok || rename(tmp, path) != 0) {
		remove(tmp);
		return false;
	}
	return true;
}

bool gba_core_load_rom_file(gba_core_t *core, const char *path) {
	if (!core || !core->initialized || !path) {
		return false;
	}
	// Reject what cannot be a cartridge before the core touches it: no
	// room for the 192-byte header under 256 bytes, and past 32 MB there
	// is no ROM space left to map into (gpsp_config.h ROM_BUFFER_SIZE).
	struct stat st;
	if (stat(path, &st) != 0 || st.st_size < 256 ||
	    st.st_size > (off_t)32 * 1024 * 1024) {
		return false;
	}
	if (!gba_header_valid(path)) {
		return false;
	}
	uint32_t crc = 0;
	if (!gba_rom_crc32(path, &crc)) {
		return false;
	}
	core->rom_crc = crc;
	// Optional user BIOS beside the ROM (<rom dir>/gba_bios.bin, never
	// in the repo): only a full 16 KB file starting 0x18 replaces the
	// HLE BIOS; anything else leaves HLE running untouched.
	if (bios_hle_enabled) {
		char bios_side[1024];
		int n = snprintf(bios_side, sizeof(bios_side), "%s", path);
		char *slash = n > 0 ? strrchr(bios_side, '/') : NULL;
		if (slash && (size_t)(slash + 1 - bios_side) + 12 <
		             sizeof(bios_side)) {
			strcpy(slash + 1, "gba_bios.bin");
			struct stat bst;
			FILE *bf = NULL;
			unsigned char first = 0;
			if (stat(bios_side, &bst) == 0 &&
			    bst.st_size >= (off_t)sizeof(bios_rom) &&
			    (bf = fopen(bios_side, "rb")) != NULL) {
				first = (unsigned char)fgetc(bf);
				fclose(bf);
			}
			if (first == 0x18 &&
			    load_bios(bios_side) == 0 && bios_rom[0] == 0x18) {
				bios_hle_init(1);
			}
		}
	}
	struct retro_game_info info;
	memset(&info, 0, sizeof(info));
	info.path = path;
	if (load_gamepak(&info, path, FEAT_AUTODETECT, FEAT_AUTODETECT,
	                 SERIAL_MODE_AUTO) != 0) {
		return false;
	}
	reset_gba();
	core->rom_loaded = true;
	return true;
}

bool gba_core_load_rom_data(gba_core_t *core, const void *data, size_t size) {
	(void)core;
	(void)data;
	(void)size;
	// Upstream load_gamepak_raw reads from a file only; a borrowed-buffer
	// load would need a vendored patch. Report unsupported honestly.
	return false;
}

static bool gba_run_frame_impl(gba_core_t *core, uint16_t *fb) {
	if (!core || !core->initialized || !core->rom_loaded) {
		return false;
	}
	if (fb) {
		// The core reads gba_screen_pixels per scanline (video.cc
		// get_screen_pixels), so pointing it at the caller's buffer
		// between frames renders the whole frame there, no copy.
		gba_screen_pixels = (u16 *)fb;
	}
	update_input();
	rtc_frame_update();
#ifdef HAVE_DYNAREC
	if (dynarec_enable) {
		execute_arm_translate(execute_cycles);
	} else
#endif
	{
		clear_gamepak_stickybits();
		execute_arm(execute_cycles);
	}
	return true;
}

bool gba_core_run_frame(gba_core_t *core) {
	return gba_run_frame_impl(core, NULL);
}

bool gba_core_run_frame_buffer(gba_core_t *core, uint16_t *fb) {
	return gba_run_frame_impl(core, fb);
}

void gba_core_set_input(gba_core_t *core, uint16_t keys) {
	if (core) {
		core->keys = keys;
	}
}

const uint16_t *gba_core_framebuffer(gba_core_t *core) {
	if (!core || !core->initialized) {
		return NULL;
	}
	// RGB565, as built (see gbacore.h). Rewritten every frame: the
	// facade's own buffer, or the caller's buffer given to the last
	// gba_core_run_frame_buffer() (see gbacore.h).
	return (const uint16_t *)gba_screen_pixels;
}

size_t gba_core_audio(gba_core_t *core, int16_t *samples, size_t max_frames) {
	if (!core || !core->initialized || !samples) {
		return 0;
	}
	return (size_t)sound_read_samples((s16 *)samples, (u32)max_frames);
}

unsigned gba_core_audio_rate(gba_core_t *core) {
	if (!core) {
		return 0;
	}
	return (unsigned)sound_frequency;
}

// Bytes of gamepak_backup the detected backup type actually exposes.
// Mirrors normalize_blank_backup_for_detected_type (gba_memory.c:3232):
// Flash by bank count, EEPROM 8 KB, SRAM 32 KB, unknown defaults to SRAM.
static size_t gba_battery_size(void) {
	if (backup_type_reset == BACKUP_FLASH) {
		return flash_bank_cnt == FLASH_SIZE_128KB ? 128 * 1024 : 64 * 1024;
	}
	if (backup_type_reset == BACKUP_EEPROM) {
		return 8 * 1024;
	}
	return 32 * 1024;
}

bool gba_core_load_battery(gba_core_t *core, const char *path) {
	if (!core || !core->initialized || !core->rom_loaded || !path) {
		return false;
	}
	FILE *fp = fopen(path, "rb");
	if (!fp) {
		return true; // first boot of this cartridge: blank battery
	}
	size_t size = gba_battery_size();
	// Flash/EEPROM idle erased, SRAM idle zeroed; a short file (e.g. a
	// 512-byte EEPROM save) leaves the rest at its idle value.
	memset(gamepak_backup, backup_type_reset == BACKUP_SRAM ? 0x00 : 0xFF, size);
	size_t got = fread(gamepak_backup, 1, size, fp);
	fclose(fp);
	// A blank save file created by some frontend is all zero; the core
	// normalizes that to erased (0xFF) at ROM load for Flash/EEPROM
	// (gba_memory.c:3242-3254), and the same applies to one loaded here.
	if (backup_type_reset != BACKUP_SRAM && got == size) {
		bool all_zero = true;
		for (size_t i = 0; i < size; i++) {
			if (gamepak_backup[i] != 0x00) {
				all_zero = false;
				break;
			}
		}
		if (all_zero) {
			memset(gamepak_backup, 0xFF, size);
		}
	}
	return true;
}

bool gba_core_save_battery(gba_core_t *core, const char *path) {
	if (!core || !core->initialized || !core->rom_loaded || !path) {
		return false;
	}
	return gba_write_file_atomic(path, gamepak_backup, gba_battery_size());
}

bool gba_core_save_state(gba_core_t *core, const char *path) {
	if (!core || !core->initialized || !core->rom_loaded || !path) {
		return false;
	}
	// File layout: ROM CRC32 (little-endian) then the core state blob.
	// The prefix binds the single slot to the cartridge that made it;
	// gba_load_state's own checks only validate internal consistency, so
	// a state from another game would otherwise load cleanly into this
	// one. Built in one buffer so the atomic write stays one rename.
	const size_t total = 4 + GBA_STATE_MEM_SIZE;
	void *buffer = malloc(total);
	if (!buffer) {
		return false;
	}
	unsigned char *bytes = (unsigned char *)buffer;
	uint32_t crc = core->rom_crc;
	bytes[0] = (unsigned char)(crc & 0xFFu);
	bytes[1] = (unsigned char)((crc >> 8) & 0xFFu);
	bytes[2] = (unsigned char)((crc >> 16) & 0xFFu);
	bytes[3] = (unsigned char)((crc >> 24) & 0xFFu);
	gba_save_state(bytes + 4);
	bool ok = gba_write_file_atomic(path, buffer, total);
	free(buffer);
	return ok;
}

bool gba_core_load_state(gba_core_t *core, const char *path) {
	if (!core || !core->initialized || !core->rom_loaded || !path) {
		return false;
	}
	const size_t total = 4 + GBA_STATE_MEM_SIZE;
	void *buffer = malloc(total);
	if (!buffer) {
		return false;
	}
	FILE *fp = fopen(path, "rb");
	bool ok = fp && fread(buffer, 1, total, fp) == total;
	if (fp) {
		fclose(fp);
	}
	if (ok) {
		const unsigned char *bytes = (const unsigned char *)buffer;
		uint32_t crc = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
		               ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
		ok = crc == core->rom_crc && gba_load_state(bytes + 4);
	}
	free(buffer);
	return ok;
}

void gba_core_shutdown(gba_core_t *core) {
	if (!core) {
		return;
	}
	if (core->initialized) {
		dynarec_enable = 0;
#ifdef HAVE_DYNAREC
#if defined(MMAP_JIT_CACHE)
		if (core->jit_mapped && rom_translation_cache) {
			unmap_jit_block(rom_translation_cache,
			                ROM_TRANSLATION_CACHE_SIZE + RAM_TRANSLATION_CACHE_SIZE);
			rom_translation_cache = NULL;
			ram_translation_cache = NULL;
			core->jit_mapped = false;
		}
#endif
#endif
		memory_term();
		// Free only the facade's own buffer: gba_screen_pixels may
		// point at a caller's framebuffer since the last run.
		free(core->owned_fb);
		core->owned_fb = NULL;
		gba_screen_pixels = NULL;
		if (active_core == core) {
			active_core = NULL;
		}
	}
	core->initialized = false;
	core->rom_loaded = false;
	core->keys = 0;
	core->rom_crc = 0;
}
