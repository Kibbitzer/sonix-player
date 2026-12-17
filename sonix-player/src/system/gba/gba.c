#include "gba.h"

// The core sits behind the Makefile's GBA_CORE switch (default on), as
// Gearboy sits behind GB_CORE in gearboy.c. Without it this file is only
// its stub shell: the More tile is absent (see morepage.c), the gpSP
// objects are not linked, and main.c still compiles unchanged.
#ifndef GBA_CORE
#define GBA_CORE 0
#endif

// Orientation preference: lives above the GBA_CORE split because the
// settings pages write it even in a stub build, and the play page is
// the only reader of the rotation itself. GUI thread only.
#include "src/system/core/config.h"

gba_orientation_t gba_orientation_get(void) {
	long v = config_get_int("screen", "gba_orientation", -1);
	if (v >= 0) {
		if (v > GBA_ORIENT_LAND90) {
			v = GBA_ORIENT_LAND90;
		}
		return (gba_orientation_t)v;
	}
	// Old config: only the bool. True was landscape 270; persist the
	// enum (and its mirror) so the migration happens exactly once.
	if (config_get_bool("screen", "gba_landscape", false)) {
		gba_orientation_set(GBA_ORIENT_LAND270);
		return GBA_ORIENT_LAND270;
	}
	return GBA_ORIENT_PORTRAIT;
}

void gba_orientation_set(gba_orientation_t orient) {
	if (orient != GBA_ORIENT_PORTRAIT && orient != GBA_ORIENT_LAND270 && orient != GBA_ORIENT_LAND90) {
		orient = GBA_ORIENT_PORTRAIT;
	}
	config_set_int("screen", "gba_orientation", (long)orient);
	config_set_bool("screen", "gba_landscape", orient != GBA_ORIENT_PORTRAIT);
	config_save();
}

#if !GBA_CORE

void gba_refresh_video_settings(void) {}
void gba_set_shader_portrait(bool portrait) { (void)portrait; }

#include <stddef.h>

bool gba_start(const char *rom_path, const char *title) {
	(void)rom_path;
	(void)title;
	return false;
}
void gba_stop(void) {}
bool gba_running(void) { return false; }
bool gba_failed(void) { return true; }
const char *gba_title(void) { return ""; }
const uint16_t *gba_screen(void) { return NULL; }
bool gba_present(void) { return false; }
uint32_t gba_frame_count(void) { return 0; }
void gba_set_keys(uint16_t mask) { (void)mask; }
void gba_set_phys_keys(uint16_t mask) { (void)mask; }
void gba_phys_key(uint16_t bit, bool down) { (void)bit; (void)down; }
void gba_set_keys_armed(bool armed) { (void)armed; }
bool gba_keys_armed(void) { return false; }
void gba_set_paused(bool paused) { (void)paused; }
bool gba_paused(void) { return false; }
void gba_request_savestate(void) {}
void gba_request_loadstate(void) {}
int gba_take_state_result(void) { return 0; }

#else

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "src/gba/gbacore.h"
#include "src/system/audio/audio.h"

// Runtime for the Game Boy Advance mode (G1 in PLAN.md), following
// src/system/gearboy/gearboy.c: one emulation thread owning the core,
// the blocking PCM write as the frame clock, the UI thread doing the
// upscale in gba_present(), save states serviced on the emulation
// thread while paused, battery RAM flushed on stop.
//
// The difference from Gearboy is the audio rate: gpSP renders at the
// native 32768 Hz, so the runtime resamples to the DAC's 44100 Hz
// (the rate this DAC plays without resampling, as Gearboy does).

#define SAMPLE_RATE 44100

// ALSA buffer depth, as Gearboy: 46 ms is both the clock and the
// finger-to-sound delay (see gearboy.c).
#define AUDIO_BUFFER_MS 46

// Audio frames written per iteration while paused: what one real
// GBA frame produces at 44100 Hz, so the paused loop ticks at the
// same rate as the running one.
#define PAUSE_FRAMES 738

// Input is drained from the core in chunks of this many stereo
// frames, so no buffer has to hold a whole frame's worth of audio
// however long the emulated frame runs.
#define AUDIO_CHUNK_FRAMES 1024
#define AUDIO_OUT_FRAMES 2048

static pthread_t worker;
static bool thread_live;
static volatile bool stop_flag;
static volatile bool running_flag;
static volatile bool failed_flag;
static volatile bool paused_flag;

// ---------------------------------------------------------------------------
// Buffers and the double-buffer handover (see gearboy.c for the why):
// the core renders straight into one of the two small buffers (see
// gba_core_run_frame_buffer in gbacore.h), the emulation thread
// publishes the finished one, and the UI thread upscales it. No frame
// copy on the emulation thread. A sequence counter guards the small
// buffers; nobody ever blocks.
// ---------------------------------------------------------------------------

#define GBA_FRAME_BUFFERS 2

static uint16_t *screen;					// 480x320, the upscaled image
static uint16_t *gba_frames[GBA_FRAME_BUFFERS]; // 240x160, as they leave the core
static int16_t *audio_raw;					// one drained chunk, 32768 Hz
static int16_t *audio_out;					// one resampled chunk, 44100 Hz

static volatile int gba_write_index;
static volatile int gba_ready_index = -1;
static volatile uint32_t frame_count;
static volatile uint16_t key_mask;
static volatile int phys_keys; // physical L/R, landscape only (gba.h)
static volatile bool keys_armed;

// Requests from the menu and their outcome, serviced by the emulation
// thread while paused (see gearboy.h).
static volatile bool want_savestate;
static volatile bool want_loadstate;
static volatile int state_result;

static char rom_path[512];
static char title[GBA_TITLE_MAX];
static char sav_path[640];   // <rom>.sav, next to the ROM
static char state_path[640]; // <rom>.state1, the single save-state slot

// The shader, read only by the UI thread (the upscale runs there),
// written by the settings page on that same thread (see gearboy.c).
static int g_shader; // 0 pixel perfect, 1 LCD grid, 2 dot matrix, 3 scanlines
static bool g_shader_portrait = true;

static int clamp_shader(long v) { return v < 0 ? 0 : v > 3 ? 3 : (int)v; }

void gba_refresh_video_settings(void) { g_shader = clamp_shader(config_get_int("gba", "shader", 0)); }
void gba_set_shader_portrait(bool portrait) { g_shader_portrait = portrait; }

bool gba_running(void) { return running_flag; }
bool gba_failed(void) { return failed_flag; }
const char *gba_title(void) { return title; }
const uint16_t *gba_screen(void) { return screen; }
uint32_t gba_frame_count(void) { return frame_count; }
void gba_set_keys(uint16_t mask) { key_mask = mask; }
bool gba_paused(void) { return paused_flag; }
void gba_set_phys_keys(uint16_t mask) { phys_keys = mask; }

// One shoulder key, atomic: two keys can be held at once, and the
// input threads (one per node) must not clear each other's bit.
void gba_phys_key(uint16_t bit, bool down) {
	if (down) {
		__sync_fetch_and_or(&phys_keys, (int)bit);
	} else {
		__sync_fetch_and_and(&phys_keys, ~(int)bit);
	}
}

void gba_set_keys_armed(bool armed) { keys_armed = armed; }
bool gba_keys_armed(void) { return keys_armed; }

void gba_set_paused(bool paused) {
	if (paused) {
		key_mask = 0; // no key survives a pause (see gearboy.c)
		phys_keys = 0;
	}
	paused_flag = paused;
}

void gba_request_savestate(void) { want_savestate = true; }
void gba_request_loadstate(void) { want_loadstate = true; }

int gba_take_state_result(void) {
	int r = state_result;
	state_result = 0;
	return r;
}

// ---------------------------------------------------------------------------
// The 2x upscale: 240x160 RGB565 -> 480x320 RGB565, no conversion --
// the core already emits RGB565 (see gbacore.h). Integer scale, every
// pixel an exact 2x2 square. Source width is even, so pixels go out
// as aligned 32-bit stores, two at a time, like blit3x in gearboy.c.
// ---------------------------------------------------------------------------

static void blit2x(const uint16_t *src, uint16_t *dst) {
	const int dst_w = GBA_SCREEN_W;
	const size_t row_bytes = (size_t)dst_w * 2;

	for (int y = 0; y < GBA_HEIGHT; y++) {
		const uint16_t *s = src + (size_t)y * GBA_WIDTH;
		uint16_t *row = dst + (size_t)(y * 2) * dst_w;
		uint32_t *d = (uint32_t *)row;

		for (int x = 0; x < GBA_WIDTH; x += 2) {
			uint32_t p0 = s[x];
			uint32_t p1 = s[x + 1];
			d[0] = p0 | (p0 << 16);
			d[1] = p1 | (p1 << 16);
			d += 2;
		}
		memcpy(row + dst_w, row, row_bytes);
	}
}

// The "shaders": the pixel grid of the real panel, drawn into the 2x
// upscale, the same technique as blit3x_grid in gearboy.c. Each game
// pixel is a 2x2 square; the right column and bottom row are the grid
// lines between cells. Portrait only (see gba.h).
//
//   LCD grid    light grid (75%): the dense colour panel
//   Dot matrix  strong grid (50%), corner darker (25%)
//   Scanlines   bottom row only (50%): columns stay full
//
// RGB565 arithmetic without splitting channels (gearboy.c).
static inline uint16_t dim75(uint16_t p) { return (uint16_t)(((p >> 1) & 0x7BEF) + ((p >> 2) & 0x39E7)); }
static inline uint16_t dim50(uint16_t p) { return (uint16_t)((p >> 1) & 0x7BEF); }
static inline uint16_t dim25(uint16_t p) { return (uint16_t)((p >> 2) & 0x39E7); }

static void blit2x_grid(const uint16_t *src, uint16_t *dst, int shader) {
	const int dst_w = GBA_SCREEN_W;

	for (int y = 0; y < GBA_HEIGHT; y++) {
		const uint16_t *s = src + (size_t)y * GBA_WIDTH;
		uint16_t *row0 = dst + (size_t)(y * 2) * dst_w;
		uint16_t *row1 = row0 + dst_w;

		for (int x = 0; x < GBA_WIDTH; x++) {
			uint16_t p = s[x];
			uint16_t *d0 = row0 + x * 2;
			uint16_t *d1 = row1 + x * 2;
			if (shader == 3) { // scanlines: bottom row dimmed, columns full
				uint16_t dimmed = dim50(p);
				d0[0] = p;
				d0[1] = p;
				d1[0] = dimmed;
				d1[1] = dimmed;
			} else {
				uint16_t side = shader == 2 ? dim50(p) : dim75(p);
				uint16_t corner = shader == 2 ? dim25(p) : side;
				d0[0] = p;
				d0[1] = side;
				d1[0] = side;
				d1[1] = corner;
			}
		}
	}
}

bool gba_present(void) {
	if (!screen || gba_ready_index < 0) {
		return false;
	}

	// Same two-attempt guard as gearboy_present(): if the emulation
	// thread catches up during the upscale, the frame is redone once,
	// but retrying forever is worse than an occasional seam.
	for (int attempt = 0; attempt < 2; attempt++) {
		uint32_t before = frame_count;
		int index = gba_ready_index;
		if (index < 0 || index >= GBA_FRAME_BUFFERS || !gba_frames[index]) {
			return false;
		}
		__sync_synchronize();
		if (g_shader != 0 && g_shader_portrait) {
			blit2x_grid(gba_frames[index], screen, g_shader);
		} else {
			blit2x(gba_frames[index], screen);
		}
		__sync_synchronize();
		if (frame_count - before < GBA_FRAME_BUFFERS) {
			return true;
		}
	}
	return true;
}

// Marks the frame just finished as the good one and moves the core
// to the other buffer. The barrier before the counter matters on
// MIPS, which does not order stores (see gearboy.c).
static void publish_frame(void) {
	__sync_synchronize();
	gba_ready_index = gba_write_index;
	frame_count++;
	gba_write_index = (gba_write_index + 1) % GBA_FRAME_BUFFERS;
}

// ---------------------------------------------------------------------------
// Resampler: 32768 Hz -> SAMPLE_RATE, linear interpolation, stateful
// across chunks and frames. Unconsumed input (at most a frame or two)
// and the fractional read position carry over, so resampling a stream
// in pieces sounds the same as resampling it whole. Emulation thread
// only. Linear interpolation, so it aliases the top octave a little;
// a sinc/polyphase resampler is a quality upgrade to measure on the
// device first, not to add blind (see PLAN.md G3).
// ---------------------------------------------------------------------------

static int16_t rs_buf[(AUDIO_CHUNK_FRAMES + 4) * 2];
static int rs_count;	 // frames buffered in rs_buf
static uint32_t rs_frac; // next output position, Q16 frames from rs_buf[0]

static void resampler_reset(void) {
	rs_count = 0;
	rs_frac = 0;
}

static int resampler_feed(const int16_t *in, int frames, int16_t *out) {
	const uint32_t step = ((uint32_t)GBA_NATIVE_AUDIO_RATE << 16) / SAMPLE_RATE;

	// Hard guard: rs_buf holds AUDIO_CHUNK_FRAMES + 4 frames. The only
	// caller drains in chunks of at most AUDIO_CHUNK_FRAMES and the loop
	// below leaves at most a frame or two unconsumed, so this never
	// drops audio in practice; it keeps a future caller from overflowing
	// the buffer instead of corrupting whatever follows it.
	const int rs_capacity = AUDIO_CHUNK_FRAMES + 4;
	if (frames > rs_capacity - rs_count) {
		frames = rs_capacity - rs_count;
	}
	if (frames < 0) {
		frames = 0;
	}

	if (frames > 0) {
		memcpy(rs_buf + (size_t)rs_count * 2, in, (size_t)frames * 2 * sizeof(int16_t));
		rs_count += frames;
	}

	int produced = 0;
	while (produced < AUDIO_OUT_FRAMES) {
		uint32_t index = rs_frac >> 16;
		if (index + 1 >= (uint32_t)rs_count) {
			break; // need the next input frame to interpolate against
		}
		uint32_t f = rs_frac & 0xFFFF;
		for (int ch = 0; ch < 2; ch++) {
			int32_t a = rs_buf[index * 2 + ch];
			int32_t b = rs_buf[(index + 1) * 2 + ch];
			out[produced * 2 + ch] = (int16_t)(a + ((b - a) * (int32_t)f >> 16));
		}
		produced++;
		rs_frac += step;
	}

	uint32_t consumed = rs_frac >> 16;
	if (consumed > 0) {
		rs_count -= (int)consumed;
		memmove(rs_buf, rs_buf + (size_t)consumed * 2,
				(size_t)rs_count * 2 * sizeof(int16_t));
		rs_frac -= consumed << 16;
	}
	return produced;
}

// ---------------------------------------------------------------------------
// Where the saves go: next to the ROM, extension swapped. "<rom>.sav"
// for the battery, "<rom>.state1" for the single save-state slot.
// False when either path would truncate.
// ---------------------------------------------------------------------------

static bool derive_save_paths(const char *rom, char *sav, size_t sav_size,
							  char *state, size_t state_size) {
	const char *slash = strrchr(rom, '/');
	const char *base = slash ? slash + 1 : rom;
	const char *dot = strrchr(base, '.');
	size_t stem = dot ? (size_t)(dot - rom) : strlen(rom);

	int n1 = snprintf(sav, sav_size, "%.*s.sav", (int)stem, rom);
	int n2 = snprintf(state, state_size, "%.*s.state1", (int)stem, rom);
	return n1 >= 0 && (size_t)n1 < sav_size && n2 >= 0 && (size_t)n2 < state_size;
}

// ---------------------------------------------------------------------------
// The worker thread
// ---------------------------------------------------------------------------

static void *emu_worker(void *unused) {
	(void)unused;

	gba_core_t *core = NULL;
	bool have_audio = false;

	core = gba_core_create();
	if (!core || !gba_core_init(core, NULL) ||
		!gba_core_load_rom_file(core, rom_path)) {
		fprintf(stderr, "gba: %s does not load\n", rom_path);
		failed_flag = true;
		goto done;
	}

	// After the ROM load, which is where the core detects the backup
	// type. A missing .sav means a first boot, not an error.
	gba_core_load_battery(core, sav_path);

	printf("gba: %s\n", title);

	// If the PCM does not open the game still runs, silently, paced
	// by the sleep below instead of the blocking write.
	have_audio = audio_external_begin_latency(SAMPLE_RATE, 2, 16, AUDIO_BUFFER_MS);
	if (!have_audio) {
		fprintf(stderr, "gba: no audio; playing silently\n");
	}

	resampler_reset();

	while (!stop_flag) {
		if (paused_flag) {
			// The menu's requests are served here, the only point
			// where the core is stopped with no frame in flight.
			if (want_savestate) {
				want_savestate = false;
				state_result = gba_core_save_state(core, state_path) ? 1 : -1;
			}
			if (want_loadstate) {
				want_loadstate = false;
				bool ok = gba_core_load_state(core, state_path);
				state_result = ok ? 2 : -2;
				if (ok) {
					// Run one frame discarding its audio, so the
					// screen shows the restored point, not the
					// pre-load image. Resampler state belongs to
					// the old timeline: reset it.
					gba_core_set_input(core, 0);
					if (gba_core_run_frame_buffer(core, gba_frames[gba_write_index])) {
						publish_frame();
						while (gba_core_audio(core, audio_raw, AUDIO_CHUNK_FRAMES) > 0) {
						}
					}
					resampler_reset();
				}
			}

			// Fed silence: paces the loop and keeps the DAC from
			// underrunning and clicking on resume.
			if (have_audio) {
				memset(audio_out, 0, (size_t)PAUSE_FRAMES * 2 * sizeof(*audio_out));
				audio_external_write(audio_out, PAUSE_FRAMES);
			} else {
				usleep(16000);
			}
			continue;
		}

		// The key mask enters the core only here, on this thread.
		// The physical shoulder bits ride along (see gba.h).
		gba_core_set_input(core, (uint16_t)(key_mask | (uint16_t)phys_keys));

		if (!gba_core_run_frame_buffer(core, gba_frames[gba_write_index])) {
			failed_flag = true;
			break;
		}
		publish_frame();

		// Drain every audio chunk the frame produced. The blocking
		// write paces the loop; without a PCM, drain and sleep.
		for (;;) {
			size_t frames = gba_core_audio(core, audio_raw, AUDIO_CHUNK_FRAMES);
			if (frames == 0) {
				break;
			}
			if (have_audio) {
				int out = resampler_feed(audio_raw, (int)frames, audio_out);
				if (out > 0) {
					audio_external_write(audio_out, out);
				}
			}
		}
		if (!have_audio) {
			usleep(16000);
		}
	}

	if (have_audio) {
		audio_external_end();
	}

	// Flush the battery save before dropping the core.
	if (!gba_core_save_battery(core, sav_path)) {
		fprintf(stderr, "gba: %s could not be written\n", sav_path);
	}

done:
	if (core) {
		gba_core_destroy(core);
	}
	running_flag = false;
	return NULL;
}

bool gba_start(const char *rom_path_in, const char *title_in) {
	if (!rom_path_in || !rom_path_in[0]) {
		return false;
	}
	// The paths are copied into fixed buffers below; refuse a name that
	// would truncate instead of loading a different file than asked.
	if (strlen(rom_path_in) >= sizeof(rom_path) ||
		(title_in && strlen(title_in) >= sizeof(title))) {
		failed_flag = true;
		return false;
	}
	if (running_flag) {
		return false;
	}

	// A previous thread may have exited on its own without being
	// joined: a ROM that fails to load returns immediately.
	if (thread_live) {
		pthread_join(worker, NULL);
		thread_live = false;
	}

	if (!derive_save_paths(rom_path_in, sav_path, sizeof(sav_path),
						   state_path, sizeof(state_path))) {
		failed_flag = true;
		return false;
	}

	// One PCM writer: music stops while a game runs.
	audio_stop();

	if (!screen) {
		screen = calloc(1, (size_t)GBA_SCREEN_W * GBA_SCREEN_H * 2);
	}
	for (int i = 0; i < GBA_FRAME_BUFFERS; i++) {
		if (!gba_frames[i]) {
			gba_frames[i] = calloc(1, (size_t)GBA_FRAME_PIXELS * 2);
		}
	}
	if (!audio_raw) {
		audio_raw = calloc((size_t)AUDIO_CHUNK_FRAMES * 2, sizeof(*audio_raw));
	}
	if (!audio_out) {
		audio_out = calloc((size_t)AUDIO_OUT_FRAMES * 2, sizeof(*audio_out));
	}
	if (!screen || !gba_frames[0] || !gba_frames[1] || !audio_raw || !audio_out) {
		fprintf(stderr, "gba: not enough memory for the buffers\n");
		failed_flag = true;
		return false;
	}

	gba_refresh_video_settings();

	snprintf(rom_path, sizeof(rom_path), "%s", rom_path_in);
	snprintf(title, sizeof(title), "%s", title_in && title_in[0] ? title_in : rom_path_in);

	frame_count = 0;
	gba_write_index = 0;
	gba_ready_index = -1;
	key_mask = 0;
	phys_keys = 0;
	keys_armed = false;
	paused_flag = false;
	want_savestate = false;
	want_loadstate = false;
	state_result = 0;
	stop_flag = false;
	failed_flag = false;
	running_flag = true;

	if (pthread_create(&worker, NULL, emu_worker, NULL) != 0) {
		fprintf(stderr, "gba: the thread does not start\n");
		running_flag = false;
		failed_flag = true;
		return false;
	}
	thread_live = true;
	return true;
}

void gba_stop(void) {
	if (!thread_live) {
		return;
	}
	// The paused loop checks stop_flag like the rest, so no wakeup
	// is needed; the pause flag is cleared so the next game does
	// not start already paused.
	stop_flag = true;
	paused_flag = false;
	pthread_join(worker, NULL);
	thread_live = false;
	running_flag = false;
	title[0] = '\0';

	free(screen);
	screen = NULL;
	for (int i = 0; i < GBA_FRAME_BUFFERS; i++) {
		free(gba_frames[i]);
		gba_frames[i] = NULL;
	}
	free(audio_raw);
	audio_raw = NULL;
	free(audio_out);
	audio_out = NULL;
}

#endif /* GBA_CORE */
