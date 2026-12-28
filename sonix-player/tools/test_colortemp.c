// Host harness for P9/P9.1: software colour temperature for the RGB565 display.
//
// Checks neutral identity, the narrowed/clamped global range (1/3 of the old
// range), warm/cool direction, monotonicity, legacy 0..100 migration,
// individual R/G/B adjustment and toggle, rectangle mapping and the [screen]
// color_temp* config round-trips.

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

static void expect_identity(const char *tag) {
	for (int r = 0; r < 32; r++) {
		CHECK(colortemp_lut_r[r] == (uint16_t)(r << 11), "%s red LUT %d", tag, r);
	}
	for (int g = 0; g < 64; g++) {
		CHECK(colortemp_lut_g[g] == (uint16_t)(g << 5), "%s green LUT %d", tag, g);
	}
	for (int b = 0; b < 32; b++) {
		CHECK(colortemp_lut_b[b] == (uint16_t)b, "%s blue LUT %d", tag, b);
	}
	for (uint32_t px = 0; px <= 0xFFFF; px++) {
		CHECK(colortemp_map_pixel((uint16_t)px) == (uint16_t)px, "%s changed %04x", tag, (unsigned)px);
	}
}

static void reset_config(void) {
	remove(TEST_CONFIG);
	config_init(TEST_CONFIG);
	colortemp_init();
}

static void load_saved_value(const char *key, int value) {
	reset_config();
	config_set_int("screen", key, value);
	config_save();
	config_init(TEST_CONFIG);
	colortemp_init();
}

int main(void) {
	mkdir(TEST_ROOT, 0755);
	reset_config();

	// Range is the centre third of the old 0..100 range (old width 100 -> ~34;
	// the stored level is in tenths, so 340 tenths = 34 old units).
	int width = (COLORTEMP_MAX - COLORTEMP_MIN) / 10;
	CHECK(width >= 32 && width <= 36, "range width %d is not 1/3 of 100", width);
	CHECK(COLORTEMP_NEUTRAL - COLORTEMP_MIN == COLORTEMP_MAX - COLORTEMP_NEUTRAL, "neutral not centred");

	// Default is neutral and an exact identity, both pixel-level and rect-level.
	CHECK(colortemp_get_level() == COLORTEMP_NEUTRAL, "default level %d", colortemp_get_level());
	CHECK(!colortemp_get_rgb_enabled(), "RGB default enabled");
	for (int i = 0; i < 3; i++) {
		CHECK(colortemp_get_channel(i) == COLORTEMP_CHANNEL_NEUTRAL, "channel %d default %d", i,
			  colortemp_get_channel(i));
	}
	CHECK(colortemp_is_neutral(), "default not neutral");
	expect_identity("default");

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

	// Warm (MIN): red never drops, blue never rises, green unchanged, all clamped.
	colortemp_set_level(COLORTEMP_MIN);
	CHECK(colortemp_get_level() == COLORTEMP_MIN, "warm level %d", colortemp_get_level());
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

	// Cool (MAX): red never rises, blue never drops, green unchanged, all clamped.
	colortemp_set_level(COLORTEMP_MAX);
	CHECK(colortemp_get_level() == COLORTEMP_MAX, "cool level %d", colortemp_get_level());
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

	// Monotonic across the whole range on a mid grey.
	uint16_t grey = pack565(16, 32, 16);
	int prev_r = 1000, prev_b = -1;
	for (int level = COLORTEMP_MIN; level <= COLORTEMP_MAX; level += 10) {
		colortemp_set_level(level);
		uint16_t out = colortemp_map_pixel(grey);
		int r = red5(out), b = blue5(out);
		CHECK(r <= prev_r, "red not monotonic at %d: %d > %d", level, r, prev_r);
		CHECK(b >= prev_b, "blue not monotonic at %d: %d < %d", level, b, prev_b);
		prev_r = r;
		prev_b = b;
	}
	colortemp_set_level(COLORTEMP_NEUTRAL);
	CHECK(colortemp_is_neutral(), "neutral level not neutral");
	CHECK(colortemp_map_pixel(grey) == grey, "neutral level not identity");

	// Clamping of the level boundaries.
	colortemp_set_level(-25);
	CHECK(colortemp_get_level() == COLORTEMP_MIN, "negative level not clamped: %d", colortemp_get_level());
	colortemp_set_level(250000);
	CHECK(colortemp_get_level() == COLORTEMP_MAX, "high level not clamped: %d", colortemp_get_level());

	// Legacy 0..100 persistence migrates onto the centre third; 50 stays neutral.
	load_saved_value("color_temp", 0);
	CHECK(colortemp_get_level() == COLORTEMP_MIN, "legacy 0 -> %d", colortemp_get_level());
	load_saved_value("color_temp", 50);
	CHECK(colortemp_get_level() == COLORTEMP_NEUTRAL, "legacy 50 -> %d", colortemp_get_level());
	CHECK(colortemp_is_neutral(), "legacy 50 not neutral");
	load_saved_value("color_temp", 100);
	CHECK(colortemp_get_level() == COLORTEMP_MAX, "legacy 100 -> %d", colortemp_get_level());
	load_saved_value("color_temp", 25);
	CHECK(colortemp_get_level() > COLORTEMP_MIN && colortemp_get_level() < COLORTEMP_NEUTRAL, "legacy 25 -> %d",
		  colortemp_get_level());
	load_saved_value("color_temp", 750);
	CHECK(colortemp_get_level() == COLORTEMP_MAX, "saved out-of-range level not clamped: %d", colortemp_get_level());
	load_saved_value("color_temp", 999);
	CHECK(colortemp_get_level() == COLORTEMP_MAX, "legacy 999 not clamped: %d", colortemp_get_level());

	// Rectangle mapping only touches the asked rectangle and equals map_pixel.
	reset_config();
	colortemp_set_level(COLORTEMP_MIN + 30);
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

	// RGB toggle: disabled ignores channels; enabled neutral channels stay a
	// no-op; a single channel only shifts its own colour; clamps 0..100.
	reset_config();
	colortemp_set_rgb_enabled(true);
	colortemp_set_rgb(50, 50, 50);
	CHECK(colortemp_is_neutral(), "RGB neutral not neutral");
	expect_identity("rgb-neutral");
	colortemp_set_channel(COLORTEMP_CHANNEL_R, 100);
	CHECK(!colortemp_is_neutral(), "RGB red change still neutral");
	CHECK(colortemp_lut_g[32] == (uint16_t)(32 << 5), "RGB red changed green LUT");
	CHECK(colortemp_lut_b[16] == 16, "RGB red changed blue LUT");
	CHECK(colortemp_map_pixel(grey) != grey, "RGB red changed no pixels");
	colortemp_set_channel(COLORTEMP_CHANNEL_R, 50);
	colortemp_set_channel(COLORTEMP_CHANNEL_G, 0);
	CHECK(colortemp_lut_r[20] == (uint16_t)(20 << 11), "RGB green changed red LUT");
	CHECK(colortemp_lut_b[16] == 16, "RGB green changed blue LUT");
	CHECK(colortemp_map_pixel(grey) != grey, "RGB green changed no pixels");
	colortemp_set_channel(COLORTEMP_CHANNEL_G, 50);
	colortemp_set_channel(COLORTEMP_CHANNEL_B, 100);
	CHECK(colortemp_lut_r[20] == (uint16_t)(20 << 11), "RGB blue changed red LUT");
	CHECK(colortemp_lut_g[32] == (uint16_t)(32 << 5), "RGB blue changed green LUT");
	CHECK(colortemp_map_pixel(grey) != grey, "RGB blue changed no pixels");
	colortemp_set_channel(COLORTEMP_CHANNEL_B, 50);
	CHECK(colortemp_is_neutral(), "RGB back to neutral not neutral");
	colortemp_set_channel(COLORTEMP_CHANNEL_R, 999);
	colortemp_set_channel(COLORTEMP_CHANNEL_G, -5);
	CHECK(colortemp_get_channel(COLORTEMP_CHANNEL_R) == COLORTEMP_CHANNEL_MAX, "R not clamped");
	CHECK(colortemp_get_channel(COLORTEMP_CHANNEL_G) == COLORTEMP_CHANNEL_MIN, "G not clamped");
	CHECK(colortemp_get_channel(99) == COLORTEMP_CHANNEL_NEUTRAL, "bad channel not neutral");
	colortemp_set_rgb(50, 50, 50);
	colortemp_set_rgb_enabled(false);
	colortemp_set_rgb(100, 0, 100);
	CHECK(colortemp_is_neutral(), "disabled RGB channels not ignored");
	expect_identity("rgb-disabled");
	colortemp_set_rgb_enabled(true);
	CHECK(!colortemp_is_neutral(), "re-enabled RGB channels not applied");

	// Persist and reload level, RGB toggle and channels.
	reset_config();
	colortemp_set_level(COLORTEMP_MIN + 85);
	colortemp_set_rgb_enabled(true);
	colortemp_set_rgb(70, 40, 90);
	CHECK(config_get_int("screen", "color_temp", -1) == COLORTEMP_MIN + 85, "set_level did not remember config");
	CHECK(config_get_int("screen", "color_temp_rgb", -1) == 1, "toggle did not remember config");
	CHECK(config_get_int("screen", "color_temp_r", -1) == 70, "R did not remember config");
	CHECK(config_get_int("screen", "color_temp_g", -1) == 40, "G did not remember config");
	CHECK(config_get_int("screen", "color_temp_b", -1) == 90, "B did not remember config");
	CHECK(colortemp_save(), "colortemp_save failed");
	colortemp_set_level(COLORTEMP_NEUTRAL);
	colortemp_set_rgb(50, 50, 50);
	colortemp_set_rgb_enabled(false);
	config_init(TEST_CONFIG);
	colortemp_init();
	CHECK(colortemp_get_level() == COLORTEMP_MIN + 85, "init did not reload level: %d", colortemp_get_level());
	CHECK(colortemp_get_rgb_enabled(), "init did not reload RGB toggle");
	CHECK(colortemp_get_channel(COLORTEMP_CHANNEL_R) == 70, "init R %d", colortemp_get_channel(0));
	CHECK(colortemp_get_channel(COLORTEMP_CHANNEL_G) == 40, "init G %d", colortemp_get_channel(1));
	CHECK(colortemp_get_channel(COLORTEMP_CHANNEL_B) == 90, "init B %d", colortemp_get_channel(2));
	CHECK(!colortemp_is_neutral(), "reloaded RGB not active");

	remove(TEST_CONFIG);
	config_init(TEST_CONFIG);
	colortemp_init();
	CHECK(colortemp_is_neutral(), "missing config did not default neutral");

	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
