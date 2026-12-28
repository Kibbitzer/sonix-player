// Host harness for P9: software colour temperature for the RGB565 display.
//
// Checks neutral identity, warm/cool channel direction, per-channel clamping,
// monotonicity across levels, 0/100 boundaries, rectangle mapping and the
// [screen] color_temp config round-trip.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "src/system/core/config.h"
#include "src/system/device/colortemp.h"

static int failures;
static int checks;

#define CHECK(cond, ...)                                                                                               \
	do {                                                                                                               \
		checks++;                                                                                                      \
		if (!(cond)) {                                                                                                 \
			if (failures < 40) {                                                                                       \
				fprintf(stderr, "FAIL: ");                                                                             \
				fprintf(stderr, __VA_ARGS__);                                                                          \
				fprintf(stderr, "\n");                                                                                 \
			}                                                                                                          \
			failures++;                                                                                                \
		}                                                                                                              \
	} while (0)

#define TEST_ROOT "/tmp/opencode/colortemp-test"
#define TEST_CONFIG TEST_ROOT "/device_config.ini"

static int red5(uint16_t px) { return px >> 11; }
static int green6(uint16_t px) { return (px >> 5) & 0x3F; }
static int blue5(uint16_t px) { return px & 0x1F; }

static uint16_t pack565(int r, int g, int b) {
	return (uint16_t)((r << 11) | (g << 5) | b);
}

int main(void) {
	mkdir(TEST_ROOT, 0755);
	remove(TEST_CONFIG);
	FILE *seed = fopen(TEST_CONFIG, "w");
	if (seed) {
		fclose(seed);
	}
	CHECK(config_init(TEST_CONFIG), "config_init failed");

	// Default is neutral and an exact identity, both pixel-level and rect-level.
	colortemp_init();
	CHECK(colortemp_get_level() == COLORTEMP_NEUTRAL, "default level %d", colortemp_get_level());
	CHECK(colortemp_is_neutral(), "default not neutral");
	for (int r = 0; r < 32; r++) {
		CHECK(colortemp_lut_r[r] == (uint16_t)(r << 11), "neutral red LUT %d", r);
	}
	for (int g = 0; g < 64; g++) {
		CHECK(colortemp_lut_g[g] == (uint16_t)(g << 5), "neutral green LUT %d", g);
	}
	for (int b = 0; b < 32; b++) {
		CHECK(colortemp_lut_b[b] == (uint16_t)b, "neutral blue LUT %d", b);
	}
	for (uint32_t px = 0; px <= 0xFFFF; px++) {
		CHECK(colortemp_map_pixel((uint16_t)px) == (uint16_t)px, "neutral changed %04x", (unsigned)px);
	}

	// Neutral map_rect and map_span do nothing.
	uint16_t rect[4 * 3];
	for (int i = 0; i < 12; i++) {
		rect[i] = (uint16_t)(0x1234 + i * 0x1111);
	}
	uint16_t before[12];
	memcpy(before, rect, sizeof(before));
	colortemp_map_rect(rect, 4, 0, 0, 3, 2);
	CHECK(memcmp(rect, before, sizeof(before)) == 0, "neutral map_rect changed pixels");
	colortemp_map_span(rect, 12);
	CHECK(memcmp(rect, before, sizeof(before)) == 0, "neutral map_span changed pixels");

	// Warm (0): red never drops, blue never rises, green unchanged, all clamped.
	colortemp_set_level(0);
	CHECK(colortemp_get_level() == 0, "warm level %d", colortemp_get_level());
	CHECK(!colortemp_is_neutral(), "warm still neutral");
	int warm_changed = 0;
	for (int r = 0; r < 32; r++) {
		for (int g = 0; g < 64; g++) {
			for (int b = 0; b < 32; b++) {
				uint16_t in = pack565(r, g, b);
				uint16_t out = colortemp_map_pixel(in);
				int ro = red5(out), go = green6(out), bo = blue5(out);
				CHECK(ro >= r && ro <= 31, "warm red %d -> %d", r, ro);
				CHECK(go == g && go <= 63, "warm green %d -> %d", g, go);
				CHECK(bo <= b && bo >= 0, "warm blue %d -> %d", b, bo);
				if (out != in) {
					warm_changed++;
				}
			}
		}
	}
	CHECK(warm_changed > 0, "warm changed no pixels");
	CHECK(red5(colortemp_map_pixel(pack565(31, 63, 31))) == 31, "warm red clamp failed");
	CHECK(blue5(colortemp_map_pixel(pack565(0, 0, 31))) < 31, "warm blue not reduced");

	// Cool (100): red never rises, blue never drops, green unchanged, all clamped.
	colortemp_set_level(100);
	CHECK(colortemp_get_level() == 100, "cool level %d", colortemp_get_level());
	int cool_changed = 0;
	for (int r = 0; r < 32; r++) {
		for (int g = 0; g < 64; g++) {
			for (int b = 0; b < 32; b++) {
				uint16_t in = pack565(r, g, b);
				uint16_t out = colortemp_map_pixel(in);
				int ro = red5(out), go = green6(out), bo = blue5(out);
				CHECK(ro <= r && ro >= 0, "cool red %d -> %d", r, ro);
				CHECK(go == g && go <= 63, "cool green %d -> %d", g, go);
				CHECK(bo >= b && bo <= 31, "cool blue %d -> %d", b, bo);
				if (out != in) {
					cool_changed++;
				}
			}
		}
	}
	CHECK(cool_changed > 0, "cool changed no pixels");
	CHECK(blue5(colortemp_map_pixel(pack565(31, 63, 31))) == 31, "cool blue clamp failed");

	// Monotonic across the whole range on a mid grey: as the level moves from
	// warm to cool, red never rises and blue never drops.
	uint16_t grey = pack565(16, 32, 16);
	int prev_r = 1000, prev_b = -1;
	for (int level = 0; level <= 100; level += 10) {
		colortemp_set_level(level);
		uint16_t out = colortemp_map_pixel(grey);
		int r = red5(out), b = blue5(out);
		CHECK(r <= prev_r, "red not monotonic at %d: %d > %d", level, r, prev_r);
		CHECK(b >= prev_b, "blue not monotonic at %d: %d < %d", level, b, prev_b);
		prev_r = r;
		prev_b = b;
	}
	colortemp_set_level(COLORTEMP_NEUTRAL);
	CHECK(colortemp_is_neutral(), "level 50 not neutral");
	CHECK(colortemp_map_pixel(grey) == grey, "level 50 not identity");

	// Clamping of the level boundaries.
	colortemp_set_level(-25);
	CHECK(colortemp_get_level() == COLORTEMP_MIN, "negative level not clamped: %d", colortemp_get_level());
	colortemp_set_level(250);
	CHECK(colortemp_get_level() == COLORTEMP_MAX, "high level not clamped: %d", colortemp_get_level());

	// Rectangle mapping only touches the asked rectangle and equals map_pixel.
	colortemp_set_level(15);
	uint16_t img[6 * 4];
	for (int i = 0; i < 24; i++) {
		img[i] = (uint16_t)(0x2104 + i * 0x0841);
	}
	uint16_t orig[24];
	memcpy(orig, img, sizeof(orig));
	colortemp_map_rect(img, 6, 1, 1, 4, 2);
	for (int y = 0; y < 4; y++) {
		for (int x = 0; x < 6; x++) {
			int i = y * 6 + x;
			uint16_t expect = orig[i];
			if (x >= 1 && x <= 4 && y >= 1 && y <= 2) {
				expect = colortemp_map_pixel(orig[i]);
			}
			CHECK(img[i] == expect, "rect pixel (%d,%d) %04x != %04x", x, y, img[i], expect);
		}
	}

	// Persist and reload [screen] color_temp.
	colortemp_set_level(20);
	CHECK(config_get_int("screen", "color_temp", -1) == 20, "set_level did not remember config");
	CHECK(colortemp_save(), "colortemp_save failed");
	config_init(TEST_CONFIG);
	CHECK(config_get_int("screen", "color_temp", -1) == 20, "saved color_temp not on disk");
	colortemp_set_level(50); // change the live state to prove init() reads the file
	config_init(TEST_CONFIG);
	colortemp_init();
	CHECK(colortemp_get_level() == 20, "init did not reload saved level: %d", colortemp_get_level());

	config_set_int("screen", "color_temp", 999);
	config_save();
	config_init(TEST_CONFIG);
	colortemp_init();
	CHECK(colortemp_get_level() == COLORTEMP_MAX, "saved out-of-range level not clamped: %d", colortemp_get_level());

	remove(TEST_CONFIG);
	config_init(TEST_CONFIG);
	colortemp_init();
	CHECK(colortemp_is_neutral(), "missing config did not default neutral");

	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
