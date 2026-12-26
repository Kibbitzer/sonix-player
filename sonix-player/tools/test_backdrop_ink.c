// Unit harness for R10/R13: the backdrop's effective luminance and the
// black/white ink it selects, plus the R13 stepped contrast overlay
// (opacity ramped by m = max(luma_pct, slider_pct)): m >= 66 -> white
// a_pct = 25*(m-66)/34; m < 66 -> black a_pct = 15*(66-m)/66; 66 gets 0%.
// Includes cover.c to reach the static backdrop builders and exercises them on
// synthetic solid light, dark, medium and near-crossover covers at brightness
// 0/42/100, for the controls block and full-screen shapes of 480x800 and
// 480x720 panels. It checks the OR rule and ramp values, exact integer channel
// compositing, post-overlay cached luminance/ink, the primary and secondary ink
// helpers, and measures the accent's contrast (documented exception when
// <3:1; the accent itself is never changed).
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
bool display_set_visualiser_presentation(bool on) {
	(void)on;
	return false;
}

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

// Harness-side single-value wrappers over the production m-based helpers
// (cover.c snapshots the slider once inside apply_backdrop_overlay()).
static float backdrop_overlay_m(float lum) {
	return backdrop_overlay_m_with(lum, cover_backdrop_dim());
}

static bool backdrop_overlay_white(float lum) {
	return backdrop_overlay_white_m(backdrop_overlay_m(lum));
}

static int backdrop_overlay_alpha_pct(float lum) {
	return backdrop_overlay_alpha_pct_m(backdrop_overlay_m(lum));
}

static int backdrop_overlay_alpha255(float lum) {
	return backdrop_overlay_alpha255_from_pct(backdrop_overlay_alpha_pct(lum));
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

// R13: colour is the OR of effective backdrop luminance and the dim slider
// at 66% (boundary white); the opacity ramp is driven by m = max of both.
static void check_overlay_thresholds(void) {
	const float lumas[] = {0.65f, 0.66f, 0.67f};
	const int dims[] = {0, 65, 66, 67, 100};
	printf("R13 overlay OR table (white if luma >= 0.66 OR dim >= 66; boundary white):\n");
	for (size_t li = 0; li < sizeof(lumas) / sizeof(lumas[0]); li++) {
		for (size_t di = 0; di < sizeof(dims) / sizeof(dims[0]); di++) {
			set_dim(dims[di]);
			bool want = lumas[li] >= 0.66f || dims[di] >= 66;
			bool got = backdrop_overlay_white(lumas[li]);
			printf("  luma=%.2f dim=%3d -> %s (want %s)\n", lumas[li], dims[di], got ? "white" : "black",
				   want ? "white" : "black");
			CHECK(got == want, "overlay table luma %.2f dim %d: got %s want %s", lumas[li], dims[di],
				  got ? "white" : "black", want ? "white" : "black");
		}
	}
	// Explicit corners named in the request.
	set_dim(67);
	CHECK(backdrop_overlay_white(0.65f), "luma 65 + slider 67 must pick white (OR)");
	set_dim(0);
	CHECK(backdrop_overlay_white(0.67f), "luma 67 + slider 0 must pick white (luma OR)");
	set_dim(65);
	CHECK(!backdrop_overlay_white(0.65f), "luma 65 + slider 65 must pick black");
	set_dim(66);
	CHECK(backdrop_overlay_white(0.66f), "luma 66 + slider 66 must pick white (boundary white)");
	CHECK(backdrop_overlay_white(0.65f), "luma 65 + slider 66 must pick white (slider boundary)");
}

// R13 ramp: m = max(luma_pct, slider_pct); white ramp 0% at 66 -> 25% at 100,
// black ramp 0% at 66 -> 15% at 0. a_pct is integer rounded half up; a255 is
// (a_pct * 255 + 50) / 100.
static void check_overlay_ramp(void) {
	static const struct {
		const char *tag;
		float luma;
		int dim;
		float m;
		bool white;
		int pct;
		int a255;
	} cases[] = {
		{"m=0", 0.0f, 0, 0.0f, false, 15, 38},
		{"m=33", 0.0f, 33, 33.0f, false, 8, 20}, // exact 7.5% rounds to 8%
		{"m=66", 0.0f, 66, 66.0f, true, 0, 0},	 // boundary: no overlay
		{"m=83", 0.0f, 83, 83.0f, true, 13, 33}, // exact 12.5% rounds to 13%
		{"m=100", 0.0f, 100, 100.0f, true, 25, 64},
		{"OR luma65+slider83", 0.65f, 83, 83.0f, true, 13, 33},
		{"OR luma83+slider0", 0.83f, 0, 83.0f, true, 13, 33},
		{"OR luma33+slider0", 0.33f, 0, 33.0f, false, 8, 20},
	};
	printf("R13 opacity ramp (a255 = (a_pct*255+50)/100):\n");
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		set_dim(cases[i].dim);
		float m = backdrop_overlay_m(cases[i].luma);
		bool white = backdrop_overlay_white(cases[i].luma);
		int pct = backdrop_overlay_alpha_pct(cases[i].luma);
		int a255 = backdrop_overlay_alpha255(cases[i].luma);
		printf("  %-20s m=%6.2f %-5s a_pct=%2d a255=%3d\n", cases[i].tag, m, white ? "white" : "black", pct,
			   a255);
		CHECK(fabsf(m - cases[i].m) < 1e-3f, "ramp %s: m %.3f want %.3f", cases[i].tag, m, cases[i].m);
		CHECK(white == cases[i].white, "ramp %s: colour %s want %s", cases[i].tag, white ? "white" : "black",
			  cases[i].white ? "white" : "black");
		CHECK(pct == cases[i].pct, "ramp %s: a_pct %d want %d", cases[i].tag, pct, cases[i].pct);
		CHECK(a255 == cases[i].a255, "ramp %s: a255 %d want %d", cases[i].tag, a255, cases[i].a255);
		CHECK(a255 >= 0 && a255 <= 64, "ramp %s: a255 %d out of range", cases[i].tag, a255);
	}
	// Reference fractional values named in the request.
	set_dim(33);
	CHECK(fabsf(backdrop_overlay_m(0.0f) - 33.0f) < 1e-3f, "m=33 not derived from slider");
	set_dim(83);
	CHECK(fabsf(backdrop_overlay_m(0.0f) - 83.0f) < 1e-3f, "m=83 not derived from slider");
	set_dim(0);
	CHECK(fabsf(backdrop_overlay_m(0.83f) - 83.0f) < 1e-3f, "m=83 not derived from luma");
}

static void fill_rgb888(uint8_t *rgb, size_t pixels, uint8_t r, uint8_t g, uint8_t b) {
	for (size_t i = 0; i < pixels; i++) {
		rgb[i * 3 + 0] = r;
		rgb[i * 3 + 1] = g;
		rgb[i * 3 + 2] = b;
	}
}

// R13: stepped compositing is exact integer math, no float drift. Reference
// channels: white c' = c + (255-c)*a/255; black c' = c*(255-a)/255, rounded.
static void check_overlay_composition(void) {
	// 25% white (a255 64) and 15% black (a255 38) reference channels.
	CHECK(backdrop_overlay_channel(0, 64, true) == 64, "white 64/255 of 0 should be 64");
	CHECK(backdrop_overlay_channel(100, 64, true) == 139, "white 64/255 of 100 should be 139");
	CHECK(backdrop_overlay_channel(255, 64, true) == 255, "white 64/255 of 255 should be 255");
	CHECK(backdrop_overlay_channel(0, 38, false) == 0, "black 38/255 of 0 should be 0");
	CHECK(backdrop_overlay_channel(100, 38, false) == 85, "black 38/255 of 100 should be 85");
	CHECK(backdrop_overlay_channel(255, 38, false) == 217, "black 38/255 of 255 should be 217");
	// Mid-ramp: m=33 black (a255 20) and m=83 white (a255 33).
	CHECK(backdrop_overlay_channel(100, 20, false) == 92, "black a=20 of 100 should be 92");
	CHECK(backdrop_overlay_channel(100, 33, true) == 120, "white a=33 of 100 should be 120");
	// a=0 returns the input exactly for every channel, and nothing overflows.
	for (int c = 0; c <= 255; c++) {
		CHECK(backdrop_overlay_channel((uint8_t)c, 0, true) == c, "a=0 white altered %d", c);
		CHECK(backdrop_overlay_channel((uint8_t)c, 0, false) == c, "a=0 black altered %d", c);
		CHECK(backdrop_overlay_channel((uint8_t)c, 255, true) == 255, "white a=255 not 255 at %d", c);
		CHECK(backdrop_overlay_channel((uint8_t)c, 255, false) == 0, "black a=255 not 0 at %d", c);
	}
	printf("R13 channel test: white25%% [0->%u 100->%u 255->%u]; black15%% [0->%u 100->%u 255->%u]; "
		   "mid [black a20 100->%u; white a33 100->%u]\n",
		   backdrop_overlay_channel(0, 64, true), backdrop_overlay_channel(100, 64, true),
		   backdrop_overlay_channel(255, 64, true), backdrop_overlay_channel(0, 38, false),
		   backdrop_overlay_channel(100, 38, false), backdrop_overlay_channel(255, 38, false),
		   backdrop_overlay_channel(100, 20, false), backdrop_overlay_channel(100, 33, true));

	// 255 is the clamp ceiling: white never exceeds it, black never below 0.
	// Repeated apply is deterministic (same inputs/settings -> same output).
	uint8_t one[12], one_copy[12];
	fill_rgb888(one, 4, 100, 100, 100);
	set_dim(42); // luma low -> m=42, black a_pct=5 -> a255=13, channel 100->95
	memcpy(one_copy, one, sizeof(one));
	apply_backdrop_overlay(one, 2, 2);
	apply_backdrop_overlay(one_copy, 2, 2);
	uint8_t want_m42 = backdrop_overlay_channel(100, 13, false);
	CHECK(want_m42 == 95, "black m42 of 100 should be 95 (got %u)", want_m42);
	for (size_t i = 0; i < sizeof(one); i++) {
		CHECK(one[i] == want_m42 && one_copy[i] == want_m42, "m42 pixel byte %zu: got %u/%u want %u", i,
			  one[i], one_copy[i], want_m42);
	}

	// Slider m=83 triggers white ramp 13% (a255 33) on a dark effective pixel.
	uint8_t slope[12];
	fill_rgb888(slope, 4, 40, 40, 40);
	set_dim(83);
	apply_backdrop_overlay(slope, 2, 2);
	uint8_t want_slope = backdrop_overlay_channel(40, 33, true);
	for (size_t i = 0; i < sizeof(slope); i++) {
		CHECK(slope[i] == want_slope, "m83 white byte %zu: got %u want %u", i, slope[i], want_slope);
	}

	// Boundary m=66: 0% overlay leaves the effective pixels untouched.
	uint8_t none[12];
	fill_rgb888(none, 4, 40, 40, 40);
	set_dim(66);
	apply_backdrop_overlay(none, 2, 2);
	for (size_t i = 0; i < sizeof(none); i++) {
		CHECK(none[i] == 40, "m66 boundary altered byte %zu: %u", i, none[i]);
	}

	// Bright effective backdrop (grey 216, luma ~0.686 = 68.6%) with slider
	// low: m=68.6 white, a_pct 25*2.6/34 = 1.9 -> 2%, a255=5; 216 -> 217.
	uint8_t lit[12];
	fill_rgb888(lit, 4, 216, 216, 216);
	set_dim(0);
	float lit_before = luminance_of_rgb888(lit, 2, 2);
	CHECK(lit_before >= 0.66f, "synthetic lit backdrop luma %.4f should be >= 0.66", lit_before);
	int lit_a = backdrop_overlay_alpha255(lit_before);
	CHECK(lit_a == 5, "lit backdrop a255 %d want 5", lit_a);
	apply_backdrop_overlay(lit, 2, 2);
	uint8_t want_lit = backdrop_overlay_channel(216, lit_a, true);
	for (size_t i = 0; i < sizeof(lit); i++) {
		CHECK(lit[i] == want_lit, "lit white byte %zu: got %u want %u", i, lit[i], want_lit);
	}
}

// R13: end-to-end through make_backdrop() -- a known uniform cover yields the
// dimmed+ramped channel (within 565 quantisation) and the cached luminance is
// the post-overlay one.
static void check_overlay_end_to_end(void) {
	static const struct {
		unsigned v;
		int dim;
	} cases[] = {
		{200, 0}, {200, 33}, {200, 42}, {200, 66}, {200, 83}, {200, 100},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		raw_image_t raw;
		fill_raw(&raw, 64, 64, cases[i].v, cases[i].v, cases[i].v);
		set_dim(cases[i].dim);
		cover_image_t out;
		bool ok = make_backdrop(&raw, 96, 64, false, &out);
		CHECK(ok && out.pixels, "overlay e2e dim %d: build failed", cases[i].dim);
		if (ok) {
			unsigned dimmed_u = cases[i].v * (unsigned)cases[i].dim / 100u;
			uint8_t dimmed = (uint8_t)dimmed_u;
			float pre_lum = cover_relative_luminance(((uint32_t)dimmed << 16) | ((uint32_t)dimmed << 8) | dimmed);
			bool white = backdrop_overlay_white(pre_lum);
			int a_pct = backdrop_overlay_alpha_pct(pre_lum);
			int a255 = backdrop_overlay_alpha255(pre_lum);
			int want565_channel = backdrop_overlay_channel(dimmed, a255, white);
			int stride = (int)out.dsc.header.stride / 2;
			uint16_t c = ((const uint16_t *)out.pixels)[(size_t)32 * stride + 48];
			unsigned r5 = (c >> 11) & 0x1F;
			int got = (int)((r5 << 3) | (r5 >> 2));
			float cached = cover_image_luminance(&out);
			// Compare against the actual packed picture, not the request: the
			// cache must be the post-overlay luminance, never a pre-overlay one.
			float recomputed = luminance_of_rgb565(&out);
			printf("R13 e2e v=%u dim=%d %s a_pct=%d a255=%d: pixel=%d want~%d cached_lum=%.4f ink=%06x\n",
				   cases[i].v, cases[i].dim, white ? "white" : "black", a_pct, a255, got, want565_channel, cached,
				   cover_ink_for_luminance(cached));
			CHECK(got >= want565_channel - 8 && got <= want565_channel + 8,
				  "overlay e2e dim %d: pixel %d want ~%d", cases[i].dim, got, want565_channel);
			CHECK(out.has_luminance, "overlay e2e dim %d: luminance not cached", cases[i].dim);
			CHECK(fabsf(cached - recomputed) < 1e-6f, "overlay e2e dim %d: cache %.4f is not post-overlay %.4f",
				  cases[i].dim, cached, recomputed);
			// The cached luminance must select the same ink the post-overlay
			// picture does (re-evaluated after the overlay).
			CHECK(cover_ink_for_luminance(cached) == cover_ink_for_luminance(recomputed),
				  "overlay e2e dim %d: ink mismatch after overlay", cases[i].dim);
			cover_free(&out);
		}
		free(raw.pixels);
	}
}

// R13: contrast of the resulting ink before/after the overlay. Text ink must
// hold >=4.5:1 and icons >=3:1; any contrast drop on a mid surface is recorded
// as an exception rather than hidden.
static void check_overlay_contrast_gain(void) {
	static const struct {
		const char *name;
		unsigned v;
	} covers[] = {{"dark", 16}, {"medium", 128}, {"light", 240}};
	static const int dims[] = {0, 33, 42, 66, 83, 100};
	int drops = 0;
	printf("R13 overlay contrast gain (pre-overlay effective -> post-overlay cached):\n");
	for (size_t ci = 0; ci < sizeof(covers) / sizeof(covers[0]); ci++) {
		for (size_t di = 0; di < sizeof(dims) / sizeof(dims[0]); di++) {
			int dim = dims[di];
			raw_image_t raw;
			fill_raw(&raw, 64, 64, covers[ci].v, covers[ci].v, covers[ci].v);
			set_dim(dim);
			cover_image_t out;
			bool ok = make_backdrop(&raw, 96, 64, false, &out);
			CHECK(ok && out.pixels, "contrast gain %s dim %d: build failed", covers[ci].name, dim);
			if (ok) {
				unsigned dimmed = covers[ci].v * (unsigned)dim / 100u;
				float lum_pre = cover_relative_luminance(dimmed << 16 | dimmed << 8 | dimmed);
				float lum_post = cover_image_luminance(&out);
				uint32_t ink_pre = cover_ink_for_luminance(lum_pre);
				uint32_t ink_post = cover_ink_for_luminance(lum_post);
				float c_pre = contrast_on_luminance(ink_pre, lum_pre);
				float c_post = contrast_on_luminance(ink_post, lum_post);
				uint32_t sec = cover_secondary_ink_for_luminance(lum_post, ink_post);
				float c_sec = contrast_on_luminance(sec, lum_post);
				bool white = backdrop_overlay_white(lum_pre);
				int a_pct = backdrop_overlay_alpha_pct(lum_pre);
				CHECK(c_post >= 4.5f, "contrast gain %s dim %d: text ink contrast %.2f below 4.5", covers[ci].name,
					  dim, c_post);
				CHECK(c_post >= 3.0f, "contrast gain %s dim %d: icon ink contrast %.2f below 3.0",
					  covers[ci].name, dim, c_post);
				CHECK(c_sec >= 4.5f, "contrast gain %s dim %d: secondary contrast %.2f below 4.5",
					  covers[ci].name, dim, c_sec);
				printf("  %-6s dim=%3d overlay=%s a_pct=%2d lum %.4f -> %.4f ink %06x -> %06x contrast "
					   "%.2f -> %.2f (delta %+.2f) sec=%.2f\n",
					   covers[ci].name, dim, white ? "white" : "black", a_pct, lum_pre, lum_post, ink_pre, ink_post,
					   c_pre, c_post, c_post - c_pre, c_sec);
				if (c_post < c_pre) {
					printf("  OVERLAY_CONTRAST_DROP %s dim=%d: %.2f -> %.2f (ink kept by max-contrast rule)\n",
						   covers[ci].name, dim, c_pre, c_post);
					drops++;
				}
				cover_free(&out);
			}
			free(raw.pixels);
		}
	}
	printf("R13 overlay contrast drops recorded: %d\n", drops);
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
	check_overlay_thresholds();
	check_overlay_ramp();
	check_overlay_composition();
	check_overlay_end_to_end();
	check_overlay_contrast_gain();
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
