// Unit harness for R10: the backdrop's effective luminance and the black/white
// ink it selects. Includes cover.c to reach the static backdrop builders and
// exercises them on synthetic solid light, dark, medium and near-crossover
// covers at brightness 0/42/100, for the controls block and full-screen shapes
// of 480x800 and 480x720 panels. It checks the primary and secondary ink
// helpers and measures the accent's contrast (documented exception when <3:1;
// the accent itself is never changed).
//
// Limitation: `player_backdrop_ink` and the widget token application live in
// player.c and need the GUI; the harness does not link player.c. Those are
// covered by GDB on the host binary, not here.
//
// Built and run with `make test-backdrop-ink`.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/gui/nowplaying/cover.c"

// Stubs for symbols normally in main.o, which the harness replaces.
bool display_rotation_supported(void) { return false; }
bool display_landscape_supported(void) { return false; }
lv_display_rotation_t display_get_rotation_mode(void) { return LV_DISPLAY_ROTATION_0; }
void display_set_rotation_mode(lv_display_rotation_t mode) { (void)mode; }
bool display_get_rotated(void) { return false; }
void display_set_rotated(bool rotated) { (void)rotated; }
void panel_touch_enable(bool enabled) { (void)enabled; }
const char *panel_touch_device(void) { return NULL; }
uint16_t *display_capture_frame(int *out_w, int *out_h) {
	(void)out_w;
	(void)out_h;
	return NULL;
}
void display_wake_begin(void *disp) { (void)disp; }
void display_wake_end(void *disp) { (void)disp; }

static int failures;
static int accent_exceptions;

#define CHECK(cond, ...)                                                                                               \
	do {                                                                                                               \
		if (!(cond)) {                                                                                                 \
			fprintf(stderr, "FAIL: ");                                                                                 \
			fprintf(stderr, __VA_ARGS__);                                                                              \
			fprintf(stderr, "\n");                                                                                     \
			failures++;                                                                                                \
		}                                                                                                              \
	} while (0)

// Contrast of a packed colour against a surface known by its luminance.
static float contrast_on_luminance(uint32_t rgb, float base_lum) {
	float c_lum = cover_relative_luminance(rgb);
	float hi = c_lum > base_lum ? c_lum : base_lum;
	float lo = c_lum > base_lum ? base_lum : c_lum;
	return (hi + 0.05f) / (lo + 0.05f);
}

static void fill_raw(raw_image_t *raw, int w, int h, unsigned r, unsigned g, unsigned b) {
	raw->w = w;
	raw->h = h;
	raw->pixels = malloc((size_t)w * h * 3);
	for (int i = 0; i < w * h; i++) {
		raw->pixels[i * 3 + 0] = (uint8_t)r;
		raw->pixels[i * 3 + 1] = (uint8_t)g;
		raw->pixels[i * 3 + 2] = (uint8_t)b;
	}
}

static void fill_cover(cover_image_t *img, uint16_t *buf, int w, int h, unsigned r, unsigned g, unsigned b) {
	uint16_t c = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
	for (int i = 0; i < w * h; i++) {
		buf[i] = c;
	}
	memset(img, 0, sizeof(*img));
	img->pixels = (uint8_t *)buf;
	img->dsc.header.w = (uint32_t)w;
	img->dsc.header.h = (uint32_t)h;
	img->dsc.header.stride = (uint32_t)(w * 2);
	img->dsc.data = img->pixels;
	img->dsc.data_size = (uint32_t)(w * h * 2);
}

static void set_dim(int pct) {
	backdrop_light = false;
	backdrop_upright = false;
	backdrop_dim = clamp_percent(pct);
	backdrop_dim_loaded = true;
}

typedef struct {
	const char *name;
	unsigned r, g, b;
} synth_t;

static const synth_t SYNTHS[] = {
	{"light", 240, 240, 240},
	{"dark", 16, 16, 16},
	{"medium", 128, 128, 128},
	{"midgray-hi", 121, 121, 121}, // near the black/white crossover
	{"midgray-lo", 117, 117, 117}, // near the black/white crossover, lower side
};
static const int DIMS[] = {0, 42, 100};

static void check_image(const char *shape, int w, int h, const synth_t *s, int dim, const cover_image_t *out) {
	float lum = cover_image_luminance(out);
	uint32_t ink = cover_ink_for_luminance(lum);
	float on_black = (lum + 0.05f) / 0.05f;
	float on_white = 1.05f / (lum + 0.05f);
	float best = on_black >= on_white ? on_black : on_white;
	uint32_t expect = on_black >= on_white ? 0x000000u : 0xFFFFFFu;
	float chosen = contrast_on_luminance(ink, lum);
	uint32_t dim_candidate = ink == 0x000000u ? 0x333333u : 0xC8C8C8u;
	float dim_contrast = contrast_on_luminance(dim_candidate, lum);
	uint32_t expect_secondary = dim_contrast >= 4.5f ? dim_candidate : ink;
	uint32_t secondary_ink = cover_secondary_ink_for_luminance(lum, ink);
	float secondary = contrast_on_luminance(secondary_ink, lum);
	uint32_t accent = cover_accent_normalize(0x0078D7u);
	float accent_c = accent ? contrast_on_luminance(accent, lum) : 0.0f;

	printf("%-13s %4dx%-4d %-12s dim=%3d lum=%.4f ink=%06x contrast=%.2f (best %.2f) "
		   "sec=%06x contrast=%.2f accent=%06x contrast=%.2f\n",
		   shape, w, h, s->name, dim, lum, ink, chosen, best, secondary_ink, secondary, accent, accent_c);

	CHECK(out->has_luminance, "%s %s dim %d: luminance not cached", shape, s->name, dim);
	CHECK(fabsf(out->luminance - lum) < 1e-6f, "%s %s dim %d: cached luminance mismatch", shape, s->name, dim);
	CHECK(ink == expect, "%s %s dim %d: ink %06x not max contrast (%06x)", shape, s->name, dim, ink, expect);
	CHECK(chosen >= best - 1e-3f, "%s %s dim %d: chosen contrast %.3f below best %.3f", shape, s->name, dim, chosen, best);
	CHECK(best >= 4.5f, "%s %s dim %d: primary contrast %.2f below 4.5", shape, s->name, dim, best);
	CHECK(chosen >= 4.5f, "%s %s dim %d: chosen primary contrast %.2f below 4.5", shape, s->name, dim, chosen);
	CHECK(secondary_ink == expect_secondary, "%s %s dim %d: secondary %06x want %06x (L=%.4f)", shape, s->name, dim,
		  secondary_ink, expect_secondary, lum);
	CHECK(secondary >= 4.5f, "%s %s dim %d: secondary contrast %.2f below 4.5 (ink %06x on L=%.4f)", shape, s->name,
		  dim, secondary, secondary_ink, lum);
	if (accent_c < 3.0f) {
		printf("  ACCENT_EXCEPTION %s %s dim=%d: accent=%06x contrast=%.2f <3.0 on L=%.4f "
			   "(accent kept unchanged)\n",
			   shape, s->name, dim, accent, accent_c, lum);
		accent_exceptions++;
	}
}

static void check_unit_helpers(void) {
	// Crossover: relative luminance 0.1791287847 splits white (below) from
	// black (above); both sides are within a hair of 4.58:1.
	CHECK(cover_ink_for_luminance(0.1792f) == 0x000000u, "crossover 0.1792 should pick black");
	CHECK(cover_ink_for_luminance(0.1790f) == 0xFFFFFFu, "0.1790 should pick white");
	CHECK(cover_ink_for_luminance(0.0f) == 0xFFFFFFu, "black surface should pick white");
	CHECK(cover_ink_for_luminance(1.0f) == 0x000000u, "white surface should pick black");
	CHECK(cover_image_luminance(NULL) < 0.0f, "no image should answer -1");
	cover_image_t empty;
	memset(&empty, 0, sizeof(empty));
	CHECK(cover_image_luminance(&empty) < 0.0f, "no pixels should answer -1");

	// The accent helper and the luminance helper must pick the same ink.
	const uint32_t samples[] = {0x000000u, 0x808080u, 0xFFFFFFu, 0x0078D7u, 0xF0E0C0u};
	for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
		CHECK(cover_accent_foreground(samples[i]) ==
				  cover_ink_for_luminance(cover_relative_luminance(samples[i])),
			  "accent foreground disagrees with ink helper for %06x", samples[i]);
	}

	// Secondary ink keeps the dimmer grey when it holds >=4.5:1, and falls
	// back to the primary ink when it would not.
	CHECK(cover_secondary_ink_for_luminance(0.9f, 0x000000u) == 0x333333u,
		  "black ink on white surface should keep #333 secondary");
	CHECK(cover_secondary_ink_for_luminance(0.0f, 0xFFFFFFu) == 0xC8C8C8u,
		  "white ink on black surface should keep #CCCCCC secondary");
	CHECK(cover_secondary_ink_for_luminance(0.1792f, 0x000000u) == 0x000000u,
		  "black ink near crossover should fall back to primary");
	CHECK(cover_secondary_ink_for_luminance(0.1210f, 0xFFFFFFu) == 0xFFFFFFu,
		  "white ink on 0.121 surface should fall back to primary");
	CHECK(cover_secondary_ink_for_luminance(0.2124f, 0x000000u) == 0x000000u,
		  "black ink on 0.212 surface should fall back to primary");
}

static void run_shape_bar(const char *shape, int panel_w, int panel_h) {
	int box_w = panel_w;
	int box_h = panel_h - panel_w; // controls block below the square sleeve
	if (box_h < 210) {
		box_h = 210;
	}
	for (size_t si = 0; si < sizeof(SYNTHS) / sizeof(SYNTHS[0]); si++) {
		raw_image_t raw;
		fill_raw(&raw, 240, 240, SYNTHS[si].r, SYNTHS[si].g, SYNTHS[si].b);
		for (size_t di = 0; di < sizeof(DIMS) / sizeof(DIMS[0]); di++) {
			set_dim(DIMS[di]);
			cover_image_t out;
			bool ok = make_backdrop(&raw, box_w, box_h, false, &out);
			CHECK(ok && out.pixels, "%s %s dim %d: make_backdrop failed", shape, SYNTHS[si].name, DIMS[di]);
			if (ok) {
				check_image(shape, box_w, box_h, &SYNTHS[si], DIMS[di], &out);
				cover_free(&out);
			}
		}
		free(raw.pixels);
	}
}

static void run_shape_full(const char *shape, int panel_w, int panel_h) {
	enum { CW = 240, CH = 240 };
	uint16_t *buf = malloc((size_t)CW * CH * sizeof(uint16_t));
	cover_image_t src;
	for (size_t si = 0; si < sizeof(SYNTHS) / sizeof(SYNTHS[0]); si++) {
		fill_cover(&src, buf, CW, CH, SYNTHS[si].r, SYNTHS[si].g, SYNTHS[si].b);
		for (size_t di = 0; di < sizeof(DIMS) / sizeof(DIMS[0]); di++) {
			set_dim(DIMS[di]);
			cover_image_t out;
			bool ok = cover_blur_fill(&src, panel_w, panel_h, &out);
			CHECK(ok && out.pixels, "%s %s dim %d: cover_blur_fill failed", shape, SYNTHS[si].name, DIMS[di]);
			if (ok) {
				check_image(shape, panel_w, panel_h, &SYNTHS[si], DIMS[di], &out);
				cover_free(&out);
			}
		}
	}
	free(buf);
}

static void check_expectations(void) {
	// Expected ink by scenario, read from the real builders at brightness 100
	// and 42: a light cover only turns black at full brightness, while a dark
	// one stays white at every setting.
	const struct {
		const char *name;
		unsigned r, g, b;
		int dim;
		uint32_t expect;
	} cases[] = {
		{"light", 240, 240, 240, 100, 0x000000u},
		{"light", 240, 240, 240, 42, 0xFFFFFFu},
		{"light", 240, 240, 240, 0, 0xFFFFFFu},
		{"dark", 16, 16, 16, 100, 0xFFFFFFu},
		{"dark", 16, 16, 16, 42, 0xFFFFFFu},
		{"dark", 16, 16, 16, 0, 0xFFFFFFu},
		{"medium", 128, 128, 128, 100, 0x000000u},
		{"medium", 128, 128, 128, 42, 0xFFFFFFu},
		{"medium", 128, 128, 128, 0, 0xFFFFFFu},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		raw_image_t raw;
		fill_raw(&raw, 64, 64, cases[i].r, cases[i].g, cases[i].b);
		set_dim(cases[i].dim);
		cover_image_t out;
		bool ok = make_backdrop(&raw, 96, 64, false, &out);
		CHECK(ok && out.pixels, "expectation %s dim %d build failed", cases[i].name, cases[i].dim);
		if (ok) {
			float lum = cover_image_luminance(&out);
			uint32_t ink = cover_ink_for_luminance(lum);
			CHECK(ink == cases[i].expect, "expectation %s dim %d: ink %06x want %06x", cases[i].name,
				  cases[i].dim, ink, cases[i].expect);
			uint32_t sec = cover_secondary_ink_for_luminance(lum, ink);
			float sec_c = contrast_on_luminance(sec, lum);
			CHECK(sec_c >= 4.5f, "expectation %s dim %d: secondary %06x contrast %.2f below 4.5",
				  cases[i].name, cases[i].dim, sec, sec_c);
			cover_free(&out);
		}
		free(raw.pixels);
	}
}

int main(void) {
	check_unit_helpers();
	run_shape_bar("bar-480x800", 480, 800); // R1: controls block 480x320
	run_shape_bar("bar-480x720", 480, 720); // R3PII: controls block 480x240
	run_shape_full("full-480x800", 480, 800);
	run_shape_full("full-480x720", 480, 720);
	check_expectations();
	if (failures) {
		fprintf(stderr, "backdrop ink: %d failure(s)\n", failures);
		return 1;
	}
	printf("backdrop ink: all checks passed (accent <3:1 exceptions documented: %d)\n", accent_exceptions);
	return 0;
}
