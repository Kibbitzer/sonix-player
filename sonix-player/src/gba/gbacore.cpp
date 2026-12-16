// C facade over the Game Boy Advance core. See gbacore.h.
//
// Skeleton only: no upstream emulator code is vendored yet. Each entry point
// returns a failure/empty result until gpSP (licence VERIFICAR) is imported;
// nothing here fabricates frames, audio or state.

#include "gbacore.h"

#include <new>

struct gba_core {
	bool initialized;
	bool rom_loaded;
	uint16_t keys;
};

gba_core_t *gba_core_create(void) {
	return new (std::nothrow) gba_core{false, false, 0};
}

void gba_core_destroy(gba_core_t *core) {
	delete core;
}

bool gba_core_init(gba_core_t *core, const char *bios_path) {
	if (!core) {
		return false;
	}
	(void)bios_path;
	// TODO: initialise gpSP memory, CPU/PPU/APU, HLE BIOS, alloc dynarec cache.
	return false;
}

bool gba_core_load_rom_file(gba_core_t *core, const char *path) {
	if (!core || !path) {
		return false;
	}
	// TODO: open/mmap the ROM read-only once, validate header, load into core.
	return false;
}

bool gba_core_load_rom_data(gba_core_t *core, const void *data, size_t size) {
	if (!core || !data || size == 0) {
		return false;
	}
	// TODO: load borrowed ROM bytes into gpSP without a second full copy.
	return false;
}

bool gba_core_run_frame(gba_core_t *core) {
	if (!core) {
		return false;
	}
	// TODO: run gpSP CPU/PPU/APU for one frame, including dynarec dispatch
	// and audio sample collection at 32768 Hz.
	return false;
}

void gba_core_set_input(gba_core_t *core, uint16_t keys) {
	if (core) {
		core->keys = keys;
	}
}

const uint16_t *gba_core_framebuffer(gba_core_t *core) {
	(void)core;
	// TODO: return gpSP's 240x160 framebuffer after the first frame.
	return NULL;
}

size_t gba_core_audio(gba_core_t *core, int16_t *samples, size_t max_frames) {
	(void)core;
	(void)samples;
	(void)max_frames;
	// TODO: copy queued stereo s16 frames at GBA_NATIVE_AUDIO_RATE.
	return 0;
}

unsigned gba_core_audio_rate(gba_core_t *core) {
	if (!core) {
		return 0;
	}
	return GBA_NATIVE_AUDIO_RATE;
}

bool gba_core_save_state(gba_core_t *core, const char *path) {
	if (!core || !path) {
		return false;
	}
	// TODO: serialise CPU/memory/PPU/APU/save-RAM state to `path`.
	return false;
}

bool gba_core_load_state(gba_core_t *core, const char *path) {
	if (!core || !path) {
		return false;
	}
	// TODO: restore state from `path`.
	return false;
}

void gba_core_shutdown(gba_core_t *core) {
	if (!core) {
		return;
	}
	// TODO: free dynarec cache and core allocations.
	core->initialized = false;
	core->rom_loaded = false;
	core->keys = 0;
}
