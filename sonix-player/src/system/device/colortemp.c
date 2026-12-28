#include "colortemp.h"

#include <stddef.h>

#include "src/system/core/config.h"

// Gains are fixed-point over 1000 at the extremes:
//   warm (0):   R +15%, B -20%
//   cool (100): R -15%, B +20%
// Green is untouched, so brightness stays close to the original luminance.
#define COLORTEMP_GAIN_SCALE 1000
#define COLORTEMP_R_SLOPE 3 // +-150 at the ends
#define COLORTEMP_B_SLOPE 4 // +-200 at the ends

static int g_level = COLORTEMP_NEUTRAL;

uint16_t colortemp_lut_r[32];
uint16_t colortemp_lut_g[64];
uint16_t colortemp_lut_b[32];

static int clamp_level(int level) {
	if (level < COLORTEMP_MIN) {
		return COLORTEMP_MIN;
	}
	if (level > COLORTEMP_MAX) {
		return COLORTEMP_MAX;
	}
	return level;
}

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

static void rebuild_luts(void) {
	int delta = g_level - COLORTEMP_NEUTRAL; // warm is negative, cool positive
	int gain_r = COLORTEMP_GAIN_SCALE - delta * COLORTEMP_R_SLOPE;
	int gain_b = COLORTEMP_GAIN_SCALE + delta * COLORTEMP_B_SLOPE;

	for (int r = 0; r < 32; r++) {
		colortemp_lut_r[r] = (uint16_t)(scale_channel(r, 31, gain_r) << 11);
	}
	for (int g = 0; g < 64; g++) {
		colortemp_lut_g[g] = (uint16_t)(g << 5);
	}
	for (int b = 0; b < 32; b++) {
		colortemp_lut_b[b] = (uint16_t)scale_channel(b, 31, gain_b);
	}
}

int colortemp_get_level(void) { return g_level; }

bool colortemp_is_neutral(void) { return g_level == COLORTEMP_NEUTRAL; }

void colortemp_set_level(int level) {
	level = clamp_level(level);
	g_level = level;
	rebuild_luts();
	config_set_int("screen", "color_temp", level);
}

bool colortemp_save(void) { return config_save(); }

void colortemp_init(void) {
	int level = (int)config_get_int("screen", "color_temp", COLORTEMP_NEUTRAL);
	g_level = clamp_level(level);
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
