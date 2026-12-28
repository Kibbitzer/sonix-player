#include "colortemp.h"

#include <stddef.h>

#include "src/system/core/config.h"

// Gains are fixed-point over 1000. The level is in tenths, so the slopes are
// applied per ten units. At the new ends (+-170 tenths = +-17 old units):
//   warm (330): R +5.1%, B -6.8%
//   cool (670): R -5.1%, B +6.8%
// That is one third of the original range, so each step is finer.
// Green is untouched by the global temperature; brightness stays close.
#define COLORTEMP_GAIN_SCALE 1000
#define COLORTEMP_R_SLOPE 3 // per old unit, /10 for tenths
#define COLORTEMP_B_SLOPE 4
// Individual channel adjustment: neutral 50, full 0/100 gives -/+20%.
#define COLORTEMP_CH_SLOPE 4

static int g_level = COLORTEMP_NEUTRAL;
static bool g_rgb_enabled;
static int g_channels[3] = {COLORTEMP_CHANNEL_NEUTRAL, COLORTEMP_CHANNEL_NEUTRAL, COLORTEMP_CHANNEL_NEUTRAL};

uint16_t colortemp_lut_r[32];
uint16_t colortemp_lut_g[64];
uint16_t colortemp_lut_b[32];

static int clamp_int(int value, int min, int max) {
	if (value < min) {
		return min;
	}
	if (value > max) {
		return max;
	}
	return value;
}

static int clamp_level(int level) { return clamp_int(level, COLORTEMP_MIN, COLORTEMP_MAX); }

static int clamp_channel(int value) { return clamp_int(value, COLORTEMP_CHANNEL_MIN, COLORTEMP_CHANNEL_MAX); }

static int scale_channel(int value, int max, int gain) {
	int out = (value * gain + COLORTEMP_GAIN_SCALE / 2) / COLORTEMP_GAIN_SCALE;
	if (out < 0) {
		out = 0;
	}
	if (out > max) {
		out = max;
	}
	return out;
}

static int channel_gain(int channel) {
	return COLORTEMP_GAIN_SCALE + (channel - COLORTEMP_CHANNEL_NEUTRAL) * COLORTEMP_CH_SLOPE;
}

static int combine_gains(int base, int channel) {
	return (base * channel + COLORTEMP_GAIN_SCALE / 2) / COLORTEMP_GAIN_SCALE;
}

static bool rgb_is_neutral(void) {
	return !g_rgb_enabled || (g_channels[0] == COLORTEMP_CHANNEL_NEUTRAL &&
							  g_channels[1] == COLORTEMP_CHANNEL_NEUTRAL &&
							  g_channels[2] == COLORTEMP_CHANNEL_NEUTRAL);
}

static void rebuild_luts(void) {
	int delta = g_level - COLORTEMP_NEUTRAL; // warm negative, cool positive, tenths
	int gain_r = COLORTEMP_GAIN_SCALE - (delta * COLORTEMP_R_SLOPE) / 10;
	int gain_b = COLORTEMP_GAIN_SCALE + (delta * COLORTEMP_B_SLOPE) / 10;
	int gain_g = COLORTEMP_GAIN_SCALE;
	if (g_rgb_enabled) {
		gain_r = combine_gains(gain_r, channel_gain(g_channels[COLORTEMP_CHANNEL_R]));
		gain_g = combine_gains(gain_g, channel_gain(g_channels[COLORTEMP_CHANNEL_G]));
		gain_b = combine_gains(gain_b, channel_gain(g_channels[COLORTEMP_CHANNEL_B]));
	}

	for (int r = 0; r < 32; r++) {
		colortemp_lut_r[r] = (uint16_t)(scale_channel(r, 31, gain_r) << 11);
	}
	for (int g = 0; g < 64; g++) {
		colortemp_lut_g[g] = (uint16_t)(scale_channel(g, 63, gain_g) << 5);
	}
	for (int b = 0; b < 32; b++) {
		colortemp_lut_b[b] = (uint16_t)scale_channel(b, 31, gain_b);
	}
}

int colortemp_get_level(void) { return g_level; }

bool colortemp_is_neutral(void) { return g_level == COLORTEMP_NEUTRAL && rgb_is_neutral(); }

void colortemp_set_level(int level) {
	level = clamp_level(level);
	g_level = level;
	rebuild_luts();
	config_set_int("screen", "color_temp", level);
}

bool colortemp_get_rgb_enabled(void) { return g_rgb_enabled; }

void colortemp_set_rgb_enabled(bool enabled) {
	g_rgb_enabled = enabled;
	rebuild_luts();
	config_set_int("screen", "color_temp_rgb", enabled ? 1 : 0);
}

int colortemp_get_channel(int channel) {
	if (channel < 0 || channel > 2) {
		return COLORTEMP_CHANNEL_NEUTRAL;
	}
	return g_channels[channel];
}

void colortemp_set_channel(int channel, int value) {
	if (channel < 0 || channel > 2) {
		return;
	}
	value = clamp_channel(value);
	g_channels[channel] = value;
	rebuild_luts();
	static const char *const keys[3] = {"color_temp_r", "color_temp_g", "color_temp_b"};
	config_set_int("screen", keys[channel], value);
}

void colortemp_set_rgb(int r, int g, int b) {
	colortemp_set_channel(COLORTEMP_CHANNEL_R, r);
	colortemp_set_channel(COLORTEMP_CHANNEL_G, g);
	colortemp_set_channel(COLORTEMP_CHANNEL_B, b);
}

bool colortemp_save(void) { return config_save(); }

void colortemp_init(void) {
	int level = (int)config_get_int("screen", "color_temp", COLORTEMP_NEUTRAL);
	if (level >= 0 && level <= 100) {
		// Legacy 0..100 scale: rescale the old full range onto the centre third,
		// so 50 stays neutral and 0/100 land on the new clamped ends.
		level = COLORTEMP_MIN + (level * (COLORTEMP_MAX - COLORTEMP_MIN) + 50) / 100;
	}
	g_level = clamp_level(level);
	g_rgb_enabled = config_get_int("screen", "color_temp_rgb", 0) != 0;
	g_channels[COLORTEMP_CHANNEL_R] =
		clamp_channel((int)config_get_int("screen", "color_temp_r", COLORTEMP_CHANNEL_NEUTRAL));
	g_channels[COLORTEMP_CHANNEL_G] =
		clamp_channel((int)config_get_int("screen", "color_temp_g", COLORTEMP_CHANNEL_NEUTRAL));
	g_channels[COLORTEMP_CHANNEL_B] =
		clamp_channel((int)config_get_int("screen", "color_temp_b", COLORTEMP_CHANNEL_NEUTRAL));
	rebuild_luts();
}

void colortemp_map_rect(uint16_t *base, int stride, int x1, int y1, int x2, int y2) {
	if (!base || colortemp_is_neutral()) {
		return;
	}
	if (x1 < 0) {
		x1 = 0;
	}
	if (y1 < 0) {
		y1 = 0;
	}
	if (x2 < x1 || y2 < y1) {
		return;
	}
	for (int y = y1; y <= y2; y++) {
		uint16_t *row = base + (size_t)y * (size_t)stride;
		for (int x = x1; x <= x2; x++) {
			row[x] = colortemp_map_pixel(row[x]);
		}
	}
}

void colortemp_map_span(uint16_t *pixels, int count) {
	if (!pixels || count <= 0 || colortemp_is_neutral()) {
		return;
	}
	for (int i = 0; i < count; i++) {
		pixels[i] = colortemp_map_pixel(pixels[i]);
	}
}
