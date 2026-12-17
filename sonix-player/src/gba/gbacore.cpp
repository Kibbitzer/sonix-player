// C facade over the vendored gpSP core (src/gba/core, see README.md and
// PATCHES.md). The core keeps its state in globals, so one gba_core exists
// at a time; create() only allocates the facade struct.

#include "gbacore.h"

extern "C" {
#include "core/common.h"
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
	return new (std::nothrow) gba_core{false, false, false, 0};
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
	gba_screen_pixels = (u16 *)malloc(GBA_SCREEN_BUFFER_SIZE);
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
	}
#endif
#endif

	// Optional user BIOS; anything else (missing, wrong first byte) leaves
	// the zero-filled buffer and the HLE BIOS handles SWIs, as upstream.
	memset(bios_rom, 0, sizeof(bios_rom));
	if (bios_path && load_bios((char *)bios_path) == 0 && bios_rom[0] == 0x18) {
		// user BIOS kept
	} else {
		memset(bios_rom, 0, sizeof(bios_rom));
	}

	libretro_supports_bitmasks = true;
	retro_set_input_state(gba_input_state);
	active_core = core;
	core->initialized = true;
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

bool gba_core_run_frame(gba_core_t *core) {
	if (!core || !core->initialized || !core->rom_loaded) {
		return false;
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

void gba_core_set_input(gba_core_t *core, uint16_t keys) {
	if (core) {
		core->keys = keys;
	}
}

const uint16_t *gba_core_framebuffer(gba_core_t *core) {
	if (!core || !core->initialized) {
		return NULL;
	}
	// RGB565, as built (see gbacore.h). This one buffer is rewritten
	// every frame: callers that hand frames to another thread must copy
	// out of it between frames, as the runtime does.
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
	size_t size = gba_battery_size();
	FILE *fp = fopen(path, "wb");
	bool ok = fp && fwrite(gamepak_backup, 1, size, fp) == size;
	if (fp) {
		fclose(fp);
	}
	return ok;
}

bool gba_core_save_state(gba_core_t *core, const char *path) {
	if (!core || !core->initialized || !path) {
		return false;
	}
	void *buffer = malloc(GBA_STATE_MEM_SIZE);
	if (!buffer) {
		return false;
	}
	gba_save_state(buffer);
	FILE *fp = fopen(path, "wb");
	bool ok = fp && fwrite(buffer, 1, GBA_STATE_MEM_SIZE, fp) == GBA_STATE_MEM_SIZE;
	if (fp) {
		fclose(fp);
	}
	free(buffer);
	return ok;
}

bool gba_core_load_state(gba_core_t *core, const char *path) {
	if (!core || !core->initialized || !path) {
		return false;
	}
	void *buffer = malloc(GBA_STATE_MEM_SIZE);
	if (!buffer) {
		return false;
	}
	FILE *fp = fopen(path, "rb");
	bool ok = fp && fread(buffer, 1, GBA_STATE_MEM_SIZE, fp) == GBA_STATE_MEM_SIZE;
	if (fp) {
		fclose(fp);
	}
	ok = ok && gba_load_state(buffer);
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
		free(gba_screen_pixels);
		gba_screen_pixels = NULL;
		if (active_core == core) {
			active_core = NULL;
		}
	}
	core->initialized = false;
	core->rom_loaded = false;
	core->keys = 0;
}
