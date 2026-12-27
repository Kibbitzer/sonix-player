#include "cover.h"

#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "src/system/db/sqlite3.h"

#include "src/system/library/albumart.h"
#include "src/system/streaming/podcastcache.h"
#include "src/system/image/art_shrink.h"
#include "src/system/image/jpeg_planes.h"
#include "src/system/image/jpeg_scaled.h"
#include "src/system/image/png_scaled.h"
#include "src/system/image/stb_image_decl.h"
#include "src/system/core/utils.h"
#include "src/system/core/config.h"

// The backdrop is blurred at half resolution and stretched back up. Blurring
// the small copy (rather than relying on the stretch alone) is what keeps it
// smooth: a plain upscale of a heavily shrunk image shows the interpolation
// facets as visible blocks.
#define BACKDROP_SCALE_DIVISOR 2

// Box blur radius, in pixels of the half-size image. Repeated passes of a box
// blur approximate a gaussian closely enough that nothing looks boxy.
//
// Strength is configurable ([ui] player_backdrop_blur, 0..100, default 50):
// radius = (v * 18 + 50) / 100 gives exactly 0 at 0, 9 at the default 50 (the
// old fixed look) and 18 at 100, monotonically. 0 passes run at radius 0, so
// 0 is sharp apart from the shrink/stretch every backdrop already goes
// through; any radius > 0 runs BACKDROP_BLUR_PASSES passes. A box pass costs
// O(w*h) whatever the radius (running sum), so 18 costs about the same as 9
// -- and every caller here already runs on the loader/worker thread, never
// the GUI thread or per frame.
#define BACKDROP_BLUR_DEFAULT 50
#define BACKDROP_BLUR_MAX_RADIUS 18
#define BACKDROP_BLUR_PASSES 3

// How far the backdrop is pushed towards black (dark theme) or white (light
// theme) so the text on top of it stays readable. Default 42 preserves the
// original look; higher values keep it brighter, 100 = untouched.
#define BACKDROP_BRIGHTNESS_DEFAULT 42

static bool backdrop_light;
static bool backdrop_upright;
static int backdrop_dim = BACKDROP_BRIGHTNESS_DEFAULT;
static bool backdrop_dim_loaded;
static int backdrop_blur = BACKDROP_BLUR_DEFAULT;
static bool backdrop_blur_loaded;

static int clamp_percent(int pct) {
	if (pct < 0) {
		return 0;
	}
	if (pct > 100) {
		return 100;
	}
	return pct;
}

int cover_backdrop_dim(void) {
	if (!backdrop_dim_loaded) {
		backdrop_dim = clamp_percent((int)config_get_int("ui", "player_backdrop_dim", BACKDROP_BRIGHTNESS_DEFAULT));
		backdrop_dim_loaded = true;
	}
	return backdrop_dim;
}

void cover_set_backdrop_dim(int pct) {
	backdrop_dim = clamp_percent(pct);
	backdrop_dim_loaded = true;
	config_set_int("ui", "player_backdrop_dim", backdrop_dim);
	config_save();
}

int cover_backdrop_blur(void) {
	if (!backdrop_blur_loaded) {
		backdrop_blur = clamp_percent((int)config_get_int("ui", "player_backdrop_blur", BACKDROP_BLUR_DEFAULT));
		backdrop_blur_loaded = true;
	}
	return backdrop_blur;
}

void cover_set_backdrop_blur(int pct) {
	// Store + persist only: the blur itself runs when a backdrop is next
	// built on the loader/worker thread (see backdrop_blur_params()).
	backdrop_blur = clamp_percent(pct);
	backdrop_blur_loaded = true;
	config_set_int("ui", "player_backdrop_blur", backdrop_blur);
	config_save();
}

// Radius/passes for the strength in force; see the scale note at the top.
static void backdrop_blur_params(int *radius, int *passes) {
	*radius = (cover_backdrop_blur() * BACKDROP_BLUR_MAX_RADIUS + 50) / 100;
	*passes = *radius > 0 ? BACKDROP_BLUR_PASSES : 0;
}

// Which family of a sleeve becomes its accent (cover_accent_method_t in
// cover.h). Read lazily from [screen] cover_accent_method, like the backdrop
// brightness above; invalid values fall back to Highlight, the default.
static cover_accent_method_t accent_method = COVER_ACCENT_HIGHLIGHT;
static bool accent_method_loaded;

static cover_accent_method_t clamp_accent_method(int method) {
	switch (method) {
	case COVER_ACCENT_HIGHLIGHT:
	case COVER_ACCENT_DOMINANT:
	case COVER_ACCENT_CONTENT:
		return (cover_accent_method_t)method;
	default:
		return COVER_ACCENT_HIGHLIGHT;
	}
}

cover_accent_method_t cover_accent_method_get(void) {
	if (!accent_method_loaded) {
		accent_method = clamp_accent_method(
			(int)config_get_int("screen", "cover_accent_method", COVER_ACCENT_HIGHLIGHT));
		accent_method_loaded = true;
	}
	return accent_method;
}

void cover_accent_method_set(cover_accent_method_t method) {
	method = clamp_accent_method((int)method);
	accent_method = method;
	accent_method_loaded = true;
	config_set_int("screen", "cover_accent_method", (int)method);
	config_save();
	// Nothing cached is thrown away here: accents carry the method they were
	// extracted with (cover_image_t.accent_method, and the method in the
	// cover_colours key), so cover_accent_of() reworks a stale one on ask
	// and the loader thread reworks it on the next load.
}

void cover_set_backdrop_light(bool light) { backdrop_light = light; }

void cover_set_backdrop_upright(bool upright) { backdrop_upright = upright; }

// Push the backdrop away from the text colour: whatever the cover happens to
// be, the title has to stay readable on top of it.
static void apply_backdrop_dim(uint8_t *rgb, size_t pixels) {
	int pct = cover_backdrop_dim();
	for (size_t i = 0; i < pixels * 3; i++) {
		if (backdrop_light) {
			rgb[i] = (uint8_t)(255 - ((255 - rgb[i]) * pct) / 100);
		} else {
			rgb[i] = (uint8_t)((rgb[i] * pct) / 100);
		}
	}
}

// R13 contrast overlay (opacity ramped by effective brightness, @268): the
// overlay colour is the OR of the effective WCAG relative luminance of the
// blurred+dimmed backdrop and the [ui] player_backdrop_dim slider, at 66% or
// above -> white, otherwise black; the boundary 66% gets 0% overlay (no
// visual effect, white side on the tie). The ramp is driven by
// m = max(luma_pct, slider_pct), documented choice so raising the brightness
// slider past the threshold also ramps the white wash even if the backdrop
// itself stays dark. White: a_pct = 25*(m-66)/34 (0% at 66 -> 25% at 100).
// Black: a_pct = 15*(66-m)/66 (0% at 66 -> 15% at 0).
// Applied to the backdrop pixels after blur and dim, before the R10 ink is
// chosen from the cached post-overlay luminance (see store_image_luminance()).
#define BACKDROP_OVERLAY_THRESHOLD 66
#define BACKDROP_OVERLAY_WHITE_MAX 25
#define BACKDROP_OVERLAY_BLACK_MAX 15

// Effective brightness percent from one luminance and one slider snapshot:
// the larger of the backdrop's relative luminance (0..1 scaled to 0..100)
// and the slider, clamped to 0..100.
static float backdrop_overlay_m_with(float lum, int dim_pct) {
	float luma_pct = lum * 100.0f;
	float dim = (float)dim_pct;
	float m = luma_pct > dim ? luma_pct : dim;
	if (m < 0.0f) {
		m = 0.0f;
	} else if (m > 100.0f) {
		m = 100.0f;
	}
	return m;
}

static bool backdrop_overlay_white_m(float m) {
	return m >= (float)BACKDROP_OVERLAY_THRESHOLD;
}

// Overlay opacity as whole percent from an already-taken m, rounded to nearest
// and clamped to the ramp maximum. Boundary 66 and the nearest below round to
// 0% (no overlay).
static int backdrop_overlay_alpha_pct_m(float m) {
	bool white = backdrop_overlay_white_m(m);
	float a;
	int max_pct;
	if (white) {
		max_pct = BACKDROP_OVERLAY_WHITE_MAX;
		a = (float)BACKDROP_OVERLAY_WHITE_MAX * (m - (float)BACKDROP_OVERLAY_THRESHOLD) /
			(100.0f - (float)BACKDROP_OVERLAY_THRESHOLD);
	} else {
		max_pct = BACKDROP_OVERLAY_BLACK_MAX;
		a = (float)BACKDROP_OVERLAY_BLACK_MAX * ((float)BACKDROP_OVERLAY_THRESHOLD - m) /
			(float)BACKDROP_OVERLAY_THRESHOLD;
	}
	if (a < 0.0f) {
		a = 0.0f;
	} else if (a > (float)max_pct) {
		a = (float)max_pct;
	}
	int pct = (int)(a + 0.5f);
	if (pct < 0) {
		pct = 0;
	} else if (pct > max_pct) {
		pct = max_pct;
	}
	return pct;
}

// Convert the whole-percent opacity to 0..255 with integer rounding half up:
// a255 = (a_pct * 255 + 50) / 100, clamped to 0..255 (white max 64, black 38).
static int backdrop_overlay_alpha255_from_pct(int pct) {
	int a = (pct * 255 + 50) / 100;
	if (a < 0) {
		a = 0;
	} else if (a > 255) {
		a = 255;
	}
	return a;
}

// Mean WCAG relative luminance of RGB888 pixels, sampled every fourth pixel
// each way like luminance_of_rgb565() below. Used before packing, on the
// blurred and dimmed image, so the overlay decision sees the backdrop that
// will actually be displayed.
static float luminance_of_rgb888(const uint8_t *rgb, int w, int h) {
	if (!rgb || w <= 0 || h <= 0) {
		return -1.0f;
	}
	double sum = 0.0;
	unsigned count = 0;
	for (int y = 0; y < h; y += 4) {
		const uint8_t *row = rgb + (size_t)y * (size_t)w * 3;
		for (int x = 0; x < w; x += 4) {
			const uint8_t *p = row + (size_t)x * 3;
			sum += cover_relative_luminance(((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]);
			count++;
		}
	}
	return count ? (float)(sum / count) : -1.0f;
}

// Integer compositing with a in 0..255 and rounding to nearest (+127):
//   white: c' = c + ((255 - c) * a + 127) / 255
//   black: c' = (c * (255 - a) + 127) / 255
static uint8_t backdrop_overlay_channel(uint8_t c, int a, bool white) {
	if (a <= 0) {
		return c;
	}
	if (a > 255) {
		a = 255;
	}
	unsigned v;
	if (white) {
		v = (unsigned)c + ((unsigned)(255 - c) * (unsigned)a + 127u) / 255u;
	} else {
		v = ((unsigned)c * (unsigned)(255 - a) + 127u) / 255u;
	}
	if (v > 255u) {
		v = 255u;
	}
	return (uint8_t)v;
}

static void apply_backdrop_overlay(uint8_t *rgb, int w, int h) {
	size_t pixels = (size_t)w * (size_t)h;
	float lum = luminance_of_rgb888(rgb, w, h);
	// Snapshot the slider once: m, colour and alpha must agree on the same
	// value even if the setting changes while an async rebuild is running.
	int dim_pct = cover_backdrop_dim();
	float m = backdrop_overlay_m_with(lum, dim_pct);
	bool white = backdrop_overlay_white_m(m);
	int a = backdrop_overlay_alpha255_from_pct(backdrop_overlay_alpha_pct_m(m));
	if (a <= 0) {
		return;
	}
	for (size_t i = 0; i < pixels * 3; i++) {
		rgb[i] = backdrop_overlay_channel(rgb[i], a, white);
	}
}

// ---------------------------------------------------------------------------
// raw (decoded, RGB888) images
// ---------------------------------------------------------------------------

typedef struct {
	uint8_t *pixels; // RGB888, w*h*3 bytes
	int w;
	int h;
} raw_image_t;

// A rectangle of a source image, in source pixels.
typedef struct {
	int x;
	int y;
	int w;
	int h;
} crop_t;

static inline uint16_t rgb_to_rgb565(uint32_t r, uint32_t g, uint32_t b) {
	return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// The same, rounded to the nearest 5- and 6-bit level instead of cut down to
// the one below: round(v * 31 / 255) and round(v * 63 / 255), exact for every
// input byte. Half the worst-case error of the cut, which on a flat grey is
// the difference between grey and a faint tint.
static inline uint16_t rgb_to_rgb565_rounded(uint32_t r, uint32_t g, uint32_t b) {
	uint32_t r5 = (r * 249 + 1014) >> 11;
	uint32_t g6 = (g * 253 + 505) >> 10;
	uint32_t b5 = (b * 249 + 1014) >> 11;
	return (uint16_t)((r5 << 11) | (g6 << 5) | b5);
}

static void raw_free(raw_image_t *img) {
	if (!img)
		return;
	free(img->pixels);
	img->pixels = NULL;
}

// How much memory a single decode may take.
//
// On the device the budget is small and re-read every time: a quarter of what is
// free now, capped at 8 MB. It must not be derived from MemAvailable, which is
// mostly page cache -- mapped fonts, the player's own code, the audio decoder's
// read-ahead. The kernel cannot kill the player (it runs at oom_score_adj -500),
// so a large allocation is served by evicting all of that cache, and every glyph
// draw and instruction fetch then becomes a page fault against slow flash.
//
// A refused cover is a glyph; a thrashing kernel is a frozen device. The cap is
// what keeps the second from happening, and a larger one buys no artwork: the
// JPEG path decodes at half, a quarter or an eighth (see jpeg_planes.h), so even
// a poster-sized progressive cover fits in two megabytes. The host build keeps a
// large budget so a PC music library loses no artwork.
#define DECODE_BUDGET_MIN_BYTES (2 * 1024 * 1024)
#ifdef HOST_BUILD
#define DECODE_BUDGET_MAX_BYTES (64 * 1024 * 1024)
#define DECODE_BUDGET_DIVISOR 1
#define DECODE_BUDGET_RESERVE_BYTES (3 * 1024 * 1024)
#else
#define DECODE_BUDGET_MAX_BYTES (8 * 1024 * 1024)
#define DECODE_BUDGET_DIVISOR 4
#define DECODE_BUDGET_RESERVE_BYTES 0
#endif

static size_t read_mem_available(void) {
	FILE *f = fopen("/proc/meminfo", "r");
	if (!f) {
		return 0;
	}

	char line[256];
	size_t kb = 0;
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "MemAvailable: %zu kB", &kb) == 1) {
			break;
		}
	}

	fclose(f);
	return kb * 1024;
}

static size_t decode_budget_bytes(void) {
	// Recomputed on every call: what was free at boot says nothing about what is
	// free after an hour of playing. /proc/meminfo costs a few microseconds and
	// this only runs on the worker thread.
	size_t available = read_mem_available();
	size_t budget = available / DECODE_BUDGET_DIVISOR;

	if (budget > DECODE_BUDGET_RESERVE_BYTES) {
		budget -= DECODE_BUDGET_RESERVE_BYTES;
	}

	if (budget < DECODE_BUDGET_MIN_BYTES)
		budget = DECODE_BUDGET_MIN_BYTES;
	if (budget > DECODE_BUDGET_MAX_BYTES)
		budget = DECODE_BUDGET_MAX_BYTES;

	return budget;
}

// Peak bytes per source pixel while stb_image decodes a PNG: four channels out,
// plus the filtered scanline buffer. JPEGs need no estimate: the plane decoder
// works their peak out from the frame header and refuses on its own.
#define PNG_DECODE_BYTES_PER_PIXEL 8

// Decodes compressed JPEG/PNG bytes to RGB888. Alpha is dropped rather than
// composited: covers are opaque in practice, and three channels keep the
// intermediate buffer smaller.
//
// max_box is the largest output anybody wants from this decode. Baseline JPEGs,
// which is what album art overwhelmingly is, go through the vendored TJpgDec
// with its 1/2, 1/4, 1/8 output scaling: a 3000x3000 cover comes out as 750x750
// in under two megabytes instead of a 45 MB full-resolution pass this device
// cannot afford. That is how the stock player shows poster-sized covers on the
// same 64 MB. Progressive JPEGs and PNGs fall back to stb_image under the
// memory budget.
static bool decode_raw(const uint8_t *data, size_t size, int max_box, raw_image_t *out) {
	memset(out, 0, sizeof(*out));

	if (!data || size == 0)
		return false;

	if (size >= 2 && data[0] == 0xFF && data[1] == 0xD8 && max_box > 0) {
		int w = 0, h = 0, src_w = 0, src_h = 0;
		uint8_t *pixels = jpeg_scaled_decode(data, size, max_box, &w, &h, &src_w, &src_h);
		if (pixels) {
			// Both sizes, because the output on its own says nothing about what
			// happened: TJpgDec only ever halves, and a picture already smaller
			// than the box comes out untouched, so one number alone would make a
			// 360x360 cover look like something that had been reduced.
			fprintf(stderr, "cover: decoded jpeg %dx%d -> %dx%d\n", src_w, src_h, w, h);
			out->pixels = pixels;
			out->w = w;
			out->h = h;
			return true;
		}

		// Not readable by TJpgDec, which in practice means progressive. Those go
		// through stb, but not through its ordinary loader: that one interleaves
		// a full-resolution RGB buffer next to the planes it was built from,
		// which for a 1200x1200 cover peaks around 11 MB -- refused by any sane
		// budget on a 64 MB device.
		//
		// The plane decoder averages the components down to the size actually
		// wanted, and, when even that does not fit, decodes at half, a quarter or
		// an eighth by keeping only the low-frequency corner of each block. It
		// picks the best scale the budget allows and says which in the log. The
		// 2x margin is the same one the TJpgDec path leaves for the resampler
		// below.
		size_t peak = 0;
		pixels = jpeg_planes_decode(data, size, max_box * 2, decode_budget_bytes(), &w, &h, &peak);
		if (pixels) {
			fprintf(stderr, "cover: decoded progressive jpeg to %dx%d (planes, peak about %zu KB)\n", w, h,
					peak / 1024);
			out->pixels = pixels;
			out->w = w;
			out->h = h;
			return true;
		}
		if (peak > 0) {
			fprintf(stderr, "cover: skipping jpeg artwork, decoding it would need about %zu KB (budget %zu KB)\n",
					peak / 1024, decode_budget_bytes() / 1024);
		}
		return false;
	}

	if (size >= 4 && data[0] == 0x89 && data[1] == 'P' && max_box > 0) {
		// The streaming decoder, not stb: stb inflates the whole image first,
		// which for a 3000x3000 file is far more than a 64 MB device can spare.
		// This one works scanline by scanline and downsamples as it goes, so the
		// source size stops mattering. The 2x margin gives the final resampler
		// enough to average over, as on the JPEG path.
		int w = 0, h = 0;
		uint8_t *pixels = png_scaled_decode(data, size, max_box * 2, &w, &h);
		if (pixels) {
			fprintf(stderr, "cover: decoded png to %dx%d (scaled)\n", w, h);
			out->pixels = pixels;
			out->w = w;
			out->h = h;
			return true;
		}
		// Interlaced or 16-bit: falls through to stb, under the memory budget.
	}

	int w = 0, h = 0, comp = 0;
	if (!stbi_info_from_memory(data, (int)size, &w, &h, &comp))
		return false;
	if (w <= 0 || h <= 0)
		return false;
	int bpp = PNG_DECODE_BYTES_PER_PIXEL;
	size_t needed = (size_t)w * (size_t)h * (size_t)bpp;
	size_t budget = decode_budget_bytes();
	if (needed > budget) {
		// Better no artwork than an allocation that wedges the whole player
		// halfway down a folder.
		fprintf(stderr, "cover: skipping %dx%d artwork, decoding it would need about %zu KB (budget %zu KB)\n", w, h,
				needed / 1024, budget / 1024);
		return false;
	}

	uint8_t *pixels = stbi_load_from_memory(data, (int)size, &w, &h, &comp, 3);
	if (!pixels) {
		fprintf(stderr, "cover: decode of %dx%d artwork failed\n", w, h);
		return false;
	}

	// One line per decode: this is the most expensive thing the browser does, and
	// the log shows how many decodes a folder actually triggers.
	fprintf(stderr, "cover: decoded %dx%d (%d bytes/px)\n", w, h, bpp);

	out->pixels = pixels;
	out->w = w;
	out->h = h;
	return true;
}

// The largest centred rectangle of the source with the target's aspect ratio.
// This turns a square cover into an edge-to-edge banner: the sides stay put and
// the overflow at top and bottom is simply never sampled.
static crop_t crop_to_aspect(int src_w, int src_h, int dst_w, int dst_h) {
	crop_t c;

	if ((int64_t)src_w * dst_h > (int64_t)src_h * dst_w) {
		c.h = src_h;
		c.w = (int)((int64_t)src_h * dst_w / dst_h);
	} else {
		c.w = src_w;
		c.h = (int)((int64_t)src_w * dst_h / dst_w);
	}
	if (c.w < 1)
		c.w = 1;
	if (c.h < 1)
		c.h = 1;

	c.x = (src_w - c.w) / 2;
	c.y = (src_h - c.h) / 2;
	return c;
}

// ---------------------------------------------------------------------------
// Shrinking by area
//
// Each output pixel is the average of the source area it covers, with the
// pixels cut by its edges counted for the part that falls inside. The plain box
// average below counts whole pixels only, so at a ratio that is not a whole
// number its footprint alternates between one and two source pixels: 600 to 480
// takes one column in four twice. Thin lines, circles and lettering then come
// out uneven, a stroke thicker in one place and thinner a few pixels on.
//
// Weights are in 1/AREA_ONE of an output pixel along each axis, and add up to
// exactly AREA_ONE, so a flat colour stays that colour. Two axes of 12 bits and
// 8-bit samples fill 32 bits and no more: 4096 * 4096 * 255 plus the rounding
// half is below 2^32.
// ---------------------------------------------------------------------------

#define AREA_SHIFT 12
#define AREA_ONE (1 << AREA_SHIFT)

// The source pixels under one output pixel: `count` of them from `first`, with
// their weights from `weight_at` in the axis' weight table.
typedef struct {
	int first;
	int count;
	int weight_at;
} area_span_t;

// Fills the spans and weights of one axis, src_len source pixels onto dst_len
// output pixels, dst_len <= src_len. `weights` holds src_len + dst_len entries,
// which is enough: every source pixel belongs to one output pixel, except the
// ones an edge cuts, which belong to two. False when a ratio is so large that the
// weights cannot be made to add up; the caller then shrinks the old way.
static bool area_axis(int src_len, int dst_len, area_span_t *spans, uint16_t *weights) {
	int at = 0;
	for (int d = 0; d < dst_len; d++) {
		// Positions in 1/dst_len of a source pixel: output pixel d covers
		// [lo, hi), source pixel s covers [s * dst_len, (s + 1) * dst_len).
		int64_t lo = (int64_t)d * src_len;
		int64_t hi = lo + src_len;
		int first = (int)(lo / dst_len);
		int last = (int)((hi - 1) / dst_len);
		if (last >= src_len)
			last = src_len - 1;

		spans[d].first = first;
		spans[d].count = last - first + 1;
		spans[d].weight_at = at;

		int sum = 0, biggest = at;
		for (int s = first; s <= last; s++) {
			int64_t s_lo = (int64_t)s * dst_len;
			int64_t s_hi = s_lo + dst_len;
			int64_t overlap = (hi < s_hi ? hi : s_hi) - (lo > s_lo ? lo : s_lo);
			int w = (int)((overlap * AREA_ONE + src_len / 2) / src_len);
			weights[at] = (uint16_t)w;
			if (w > weights[biggest])
				biggest = at;
			sum += w;
			at++;
		}

		// Rounding leaves the sum a little off AREA_ONE; the largest weight
		// takes the difference.
		int fixed = weights[biggest] + (AREA_ONE - sum);
		if (fixed < 0 || fixed > AREA_ONE)
			return false;
		weights[biggest] = (uint16_t)fixed;
	}
	return true;
}

// resample_rgb() for a shrink, by area. NULL when a table cannot be had.
static uint8_t *resample_area(const raw_image_t *src, const crop_t *crop, int dst_w, int dst_h, bool flip_v) {
	if (dst_w > crop->w || dst_h > crop->h)
		return NULL;

	size_t row_len = (size_t)dst_w * 3;
	area_span_t *xs = malloc((size_t)dst_w * sizeof(*xs));
	area_span_t *ys = malloc((size_t)dst_h * sizeof(*ys));
	uint16_t *xw = malloc((size_t)(crop->w + dst_w) * sizeof(*xw));
	uint16_t *yw = malloc((size_t)(crop->h + dst_h) * sizeof(*yw));
	uint32_t *acc = malloc(row_len * sizeof(*acc));
	uint32_t *line = malloc(row_len * sizeof(*line));
	uint8_t *dst = malloc((size_t)dst_h * row_len);

	bool ok = xs && ys && xw && yw && acc && line && dst && area_axis(crop->w, dst_w, xs, xw) &&
			  area_axis(crop->h, dst_h, ys, yw);
	if (ok) {
		int cached = -1; // the source row `line` holds, shrunk across

		for (int y = 0; y < dst_h; y++) {
			memset(acc, 0, row_len * sizeof(*acc));

			for (int k = 0; k < ys[y].count; k++) {
				int s = ys[y].first + k;
				uint32_t wy = yw[ys[y].weight_at + k];

				// One source row across: at most AREA_ONE * 255 per sample.
				// Consecutive output rows share the row an edge cuts, so the
				// last one is kept.
				if (s != cached) {
					const uint8_t *in = src->pixels + ((size_t)(crop->y + s) * src->w + crop->x) * 3;
					uint32_t *o = line;
					for (int x = 0; x < dst_w; x++) {
						const uint8_t *px = in + (size_t)xs[x].first * 3;
						const uint16_t *w = xw + xs[x].weight_at;
						uint32_t r = 0, g = 0, b = 0;
						for (int i = 0; i < xs[x].count; i++) {
							r += w[i] * (uint32_t)px[0];
							g += w[i] * (uint32_t)px[1];
							b += w[i] * (uint32_t)px[2];
							px += 3;
						}
						o[0] = r;
						o[1] = g;
						o[2] = b;
						o += 3;
					}
					cached = s;
				}

				for (size_t i = 0; i < row_len; i++)
					acc[i] += wy * line[i];
			}

			int out_row = flip_v ? (dst_h - 1 - y) : y;
			uint8_t *out = dst + (size_t)out_row * row_len;
			for (size_t i = 0; i < row_len; i++)
				out[i] = (uint8_t)((acc[i] + (1u << (2 * AREA_SHIFT - 1))) >> (2 * AREA_SHIFT));
		}
	}

	free(xs);
	free(ys);
	free(xw);
	free(yw);
	free(acc);
	free(line);
	if (!ok) {
		free(dst);
		return NULL;
	}
	return dst;
}

// Resamples a crop of the source into a dst_w x dst_h RGB888 buffer, optionally
// upside down. It averages over the source footprint when shrinking, which
// keeps thumbnails from turning into noise, and interpolates when growing, so
// small covers stretched edge to edge do not come out blocky.
static uint8_t *resample_rgb(const raw_image_t *src, const crop_t *crop, int dst_w, int dst_h, bool flip_v) {
	if (dst_w < 1 || dst_h < 1)
		return NULL;

	bool magnify = (dst_w >= crop->w);

	// A shrink goes by area (above). The loop below stays for the case where
	// that cannot get its tables, and for growing.
	if (!magnify) {
		uint8_t *by_area = resample_area(src, crop, dst_w, dst_h, flip_v);
		if (by_area)
			return by_area;
	}

	uint8_t *dst = malloc((size_t)dst_w * dst_h * 3);
	if (!dst)
		return NULL;

	for (int y = 0; y < dst_h; y++) {
		int out_row = flip_v ? (dst_h - 1 - y) : y;
		uint8_t *dst_row = dst + (size_t)out_row * dst_w * 3;

		for (int x = 0; x < dst_w; x++) {
			uint32_t r, g, b;

			if (magnify) {
				// Bilinear: sample the source at the centre of this output pixel.
				float fx = ((float)x + 0.5f) * crop->w / dst_w - 0.5f;
				float fy = ((float)y + 0.5f) * crop->h / dst_h - 0.5f;
				if (fx < 0)
					fx = 0;
				if (fy < 0)
					fy = 0;

				int x0 = (int)fx, y0 = (int)fy;
				int x1 = x0 + 1 < crop->w ? x0 + 1 : x0;
				int y1 = y0 + 1 < crop->h ? y0 + 1 : y0;
				float tx = fx - x0, ty = fy - y0;

				const uint8_t *p00 = src->pixels + (((size_t)(crop->y + y0) * src->w) + crop->x + x0) * 3;
				const uint8_t *p10 = src->pixels + (((size_t)(crop->y + y0) * src->w) + crop->x + x1) * 3;
				const uint8_t *p01 = src->pixels + (((size_t)(crop->y + y1) * src->w) + crop->x + x0) * 3;
				const uint8_t *p11 = src->pixels + (((size_t)(crop->y + y1) * src->w) + crop->x + x1) * 3;

				float w00 = (1 - tx) * (1 - ty), w10 = tx * (1 - ty);
				float w01 = (1 - tx) * ty, w11 = tx * ty;

				r = (uint32_t)(p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11);
				g = (uint32_t)(p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11);
				b = (uint32_t)(p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11);
			} else {
				// Box average over every source pixel this output pixel covers.
				int sy0 = crop->y + (int)((int64_t)y * crop->h / dst_h);
				int sy1 = crop->y + (int)((int64_t)(y + 1) * crop->h / dst_h);
				int sx0 = crop->x + (int)((int64_t)x * crop->w / dst_w);
				int sx1 = crop->x + (int)((int64_t)(x + 1) * crop->w / dst_w);
				if (sy1 <= sy0)
					sy1 = sy0 + 1;
				if (sx1 <= sx0)
					sx1 = sx0 + 1;

				uint32_t sr = 0, sg = 0, sb = 0, n = 0;
				for (int sy = sy0; sy < sy1; sy++) {
					const uint8_t *row = src->pixels + (size_t)sy * src->w * 3;
					for (int sx = sx0; sx < sx1; sx++) {
						const uint8_t *px = row + (size_t)sx * 3;
						sr += px[0];
						sg += px[1];
						sb += px[2];
						n++;
					}
				}
				r = sr / n;
				g = sg / n;
				b = sb / n;
			}

			uint8_t *out_px = dst_row + (size_t)x * 3;
			out_px[0] = (uint8_t)r;
			out_px[1] = (uint8_t)g;
			out_px[2] = (uint8_t)b;
		}
	}

	return dst;
}

// One separable box-blur pass over an RGB888 buffer, using a running sum so the
// cost does not grow with the radius. scratch must hold w*h*3 bytes.
static void box_blur_pass(uint8_t *img, uint8_t *scratch, int w, int h, int radius) {
	if (radius < 1)
		return;

	// horizontal: img -> scratch
	for (int y = 0; y < h; y++) {
		const uint8_t *row = img + (size_t)y * w * 3;
		uint8_t *out = scratch + (size_t)y * w * 3;

		int32_t sum[3] = {0, 0, 0};
		int count = 0;
		for (int x = 0; x <= radius && x < w; x++) {
			sum[0] += row[x * 3];
			sum[1] += row[x * 3 + 1];
			sum[2] += row[x * 3 + 2];
			count++;
		}

		for (int x = 0; x < w; x++) {
			out[x * 3] = (uint8_t)(sum[0] / count);
			out[x * 3 + 1] = (uint8_t)(sum[1] / count);
			out[x * 3 + 2] = (uint8_t)(sum[2] / count);

			int add = x + radius + 1;
			int drop = x - radius;
			if (add < w) {
				sum[0] += row[add * 3];
				sum[1] += row[add * 3 + 1];
				sum[2] += row[add * 3 + 2];
				count++;
			}
			if (drop >= 0) {
				sum[0] -= row[drop * 3];
				sum[1] -= row[drop * 3 + 1];
				sum[2] -= row[drop * 3 + 2];
				count--;
			}
		}
	}

	// vertical: scratch -> img
	for (int x = 0; x < w; x++) {
		int32_t sum[3] = {0, 0, 0};
		int count = 0;
		for (int y = 0; y <= radius && y < h; y++) {
			const uint8_t *px = scratch + ((size_t)y * w + x) * 3;
			sum[0] += px[0];
			sum[1] += px[1];
			sum[2] += px[2];
			count++;
		}

		for (int y = 0; y < h; y++) {
			uint8_t *out = img + ((size_t)y * w + x) * 3;
			out[0] = (uint8_t)(sum[0] / count);
			out[1] = (uint8_t)(sum[1] / count);
			out[2] = (uint8_t)(sum[2] / count);

			int add = y + radius + 1;
			int drop = y - radius;
			if (add < h) {
				const uint8_t *px = scratch + ((size_t)add * w + x) * 3;
				sum[0] += px[0];
				sum[1] += px[1];
				sum[2] += px[2];
				count++;
			}
			if (drop >= 0) {
				const uint8_t *px = scratch + ((size_t)drop * w + x) * 3;
				sum[0] -= px[0];
				sum[1] -= px[1];
				sum[2] -= px[2];
				count--;
			}
		}
	}
}

// Ordered-dither offsets, one per position of a 4x4 tile. Added before the 565
// truncation they spread the quantisation error around, turning the backdrop's
// banded gradients into a smooth ramp. Range is +-half of the 5-bit step.
static const int8_t BAYER4[4][4] = {
	{-4, 2, -3, 3},
	{4, -2, 5, -1},
	{-3, 3, -4, 2},
	{5, -1, 4, -2},
};

static inline uint8_t dither_channel(int value, int offset) {
	value += offset;
	if (value < 0)
		value = 0;
	if (value > 255)
		value = 255;
	return (uint8_t)value;
}

// pack_rgb565 with the ordered dither above. Used for the blurred backdrops,
// whose soft gradients are exactly where 16-bit banding shows.
static bool pack_rgb565_dithered(const uint8_t *rgb, int w, int h, cover_image_t *out) {
	uint16_t *buf = malloc((size_t)w * h * sizeof(uint16_t));
	if (!buf)
		return false;

	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const uint8_t *px = rgb + ((size_t)y * w + x) * 3;
			int offset = BAYER4[y & 3][x & 3];
			buf[(size_t)y * w + x] = rgb_to_rgb565(dither_channel(px[0], offset), dither_channel(px[1], offset),
												   dither_channel(px[2], offset));
		}
	}

	memset(out, 0, sizeof(*out));
	out->pixels = (uint8_t *)buf;
	out->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	out->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
	out->dsc.header.w = (uint32_t)w;
	out->dsc.header.h = (uint32_t)h;
	out->dsc.header.stride = (uint32_t)w * 2;
	out->dsc.data_size = (uint32_t)w * h * 2;
	out->dsc.data = out->pixels;
	return true;
}

// Packs an RGB888 buffer into the cover_image_t LVGL draws from. Takes
// ownership of nothing: the source buffer is still the caller's to free.
static bool pack_rgb565(const uint8_t *rgb, int w, int h, cover_image_t *out) {
	uint16_t *buf = malloc((size_t)w * h * sizeof(uint16_t));
	if (!buf)
		return false;

	for (int i = 0; i < w * h; i++) {
		buf[i] = rgb_to_rgb565_rounded(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
	}

	memset(out, 0, sizeof(*out));
	out->pixels = (uint8_t *)buf;
	out->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	out->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
	out->dsc.header.w = (uint32_t)w;
	out->dsc.header.h = (uint32_t)h;
	out->dsc.header.stride = (uint32_t)w * 2;
	out->dsc.data_size = (uint32_t)w * h * 2;
	out->dsc.data = out->pixels;
	return true;
}

// Builds the visible picture: COVER_FIT_COVER crops to the box's aspect ratio,
// anything else fits the whole image inside the box.
static bool make_scaled(const raw_image_t *src, int box_w, int box_h, cover_fit_t fit, cover_image_t *out) {
	memset(out, 0, sizeof(*out));
	if (box_w < 1 || box_h < 1)
		return false;

	crop_t crop;
	int dst_w, dst_h;

	if (fit == COVER_FIT_COVER) {
		crop = crop_to_aspect(src->w, src->h, box_w, box_h);
		dst_w = box_w;
		dst_h = box_h;
	} else {
		// Whole picture, scaled down to fit the box, never blown up: a small
		// cover looks better small than stretched.
		crop = (crop_t){0, 0, src->w, src->h};
		dst_w = src->w;
		dst_h = src->h;

		if (dst_w > box_w) {
			dst_h = (int)((int64_t)dst_h * box_w / dst_w);
			dst_w = box_w;
		}
		if (dst_h > box_h) {
			dst_w = (int)((int64_t)dst_w * box_h / dst_h);
			dst_h = box_h;
		}
		if (dst_w < 1)
			dst_w = 1;
		if (dst_h < 1)
			dst_h = 1;
	}

	uint8_t *rgb = resample_rgb(src, &crop, dst_w, dst_h, false);
	if (!rgb)
		return false;

	bool ok = pack_rgb565(rgb, dst_w, dst_h, out);
	free(rgb);
	return ok;
}

// Mean WCAG relative luminance of the pixels as displayed. Sampled every
// fourth pixel each way, as cover_mean_luma() samples it; the backdrop is
// smooth after blurring, so the answer does not move in the last decimal.
static float luminance_of_rgb565(const cover_image_t *img) {
	int w = (int)img->dsc.header.w;
	int h = (int)img->dsc.header.h;
	int stride = (int)img->dsc.header.stride / 2;
	if (w <= 0 || h <= 0 || stride < w) {
		return -1.0f;
	}
	double sum = 0.0;
	unsigned count = 0;
	for (int y = 0; y < h; y += 4) {
		const uint16_t *row = (const uint16_t *)img->pixels + (size_t)y * stride;
		for (int x = 0; x < w; x += 4) {
			uint16_t c = row[x];
			unsigned r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
			unsigned r = (r5 << 3) | (r5 >> 2), g = (g6 << 2) | (g6 >> 4), b = (b5 << 3) | (b5 >> 2);
			sum += cover_relative_luminance((r << 16) | (g << 8) | b);
			count++;
		}
	}
	return count ? (float)(sum / count) : -1.0f;
}

float cover_image_luminance(const cover_image_t *img) {
	if (!img || !img->pixels) {
		return -1.0f;
	}
	if (img->has_luminance) {
		return img->luminance;
	}
	return luminance_of_rgb565(img);
}

static void store_image_luminance(cover_image_t *img) {
	float lum = luminance_of_rgb565(img);
	if (lum >= 0.0f) {
		img->has_luminance = true;
		img->luminance = lum;
	}
}

// Builds the upside-down, blurred, dimmed copy that sits behind the controls.
// The blur is a shrink, box-blur passes, then an interpolated stretch: visually
// a soft gaussian-like smear for a few hundred kilobytes of work.
static bool make_backdrop(const raw_image_t *src, int box_w, int box_h, bool from_bottom, cover_image_t *out) {
	memset(out, 0, sizeof(*out));
	if (box_w < 1 || box_h < 1)
		return false;

	// Flip while shrinking, so the stretch back up only has to interpolate and
	// no separate flip pass is needed. Not for a bottom band: that one stands
	// in for the pixels underneath it and has to face the same way. Nor when
	// the backdrop is the whole screen with the sleeve shown over it, where the
	// two are plainly the same picture and one of them being upside down is the
	// only thing anybody sees.
	bool flip = !from_bottom && !backdrop_upright;

	// Three framings, each preserving the sleeve's shape (no stretch):
	//
	// - controls panel (below the square sleeve): the mirror of the sleeve
	//   across the seam between them. Same X, Y inverted, same scale: the
	//   bottom band of the square sleeve crop that is still visible under the
	//   panel, reflected upwards. It is the bottom band of the *displayed*
	//   square crop (the sleeve's centre crop on non-square sources), not a
	//   centre band and not the whole picture squeezed into the panel.
	// - full-screen upright (Studio/lyrics, sleeve on top): the full picture
	//   centre-cropped to the screen's aspect, filling it edge to edge.
	// - screensaver strip (from_bottom): the bottom band of the picture,
	//   unflipped, as the continuation of the part it covers.
	crop_t crop;
	if (from_bottom) {
		crop = crop_to_aspect(src->w, src->h, box_w, box_h);
		crop.y = src->h - crop.h; // the band the block will be drawn over
		if (crop.y < 0)
			crop.y = 0;
	} else if (backdrop_upright) {
		crop = crop_to_aspect(src->w, src->h, box_w, box_h);
	} else {
		crop_t square = crop_to_aspect(src->w, src->h, 1, 1);
		int64_t band_h = (int64_t)square.w * box_h / box_w;
		if (band_h < 1)
			band_h = 1;
		if (band_h > square.h)
			band_h = square.h;
		crop = (crop_t){square.x, square.y + square.h - (int)band_h, square.w, (int)band_h};
	}

	int small_w = box_w / BACKDROP_SCALE_DIVISOR;
	int small_h = box_h / BACKDROP_SCALE_DIVISOR;
	if (small_w < 2)
		small_w = 2;
	if (small_h < 2)
		small_h = 2;
	uint8_t *small = resample_rgb(src, &crop, small_w, small_h, flip);
	if (!small)
		return false;

	int blur_radius, blur_passes;
	backdrop_blur_params(&blur_radius, &blur_passes);
	uint8_t *scratch = blur_passes ? malloc((size_t)small_w * small_h * 3) : NULL;
	if (scratch) {
		for (int i = 0; i < blur_passes; i++) {
			box_blur_pass(small, scratch, small_w, small_h, blur_radius);
		}
		free(scratch);
	}

	raw_image_t tiny = {.pixels = small, .w = small_w, .h = small_h};
	crop_t whole = {0, 0, small_w, small_h};

	uint8_t *rgb = resample_rgb(&tiny, &whole, box_w, box_h, false);
	free(small);
	if (!rgb)
		return false;

	apply_backdrop_dim(rgb, (size_t)box_w * (size_t)box_h);
	// Screensaver strip (from_bottom) is not the Now Playing backdrop and keeps
	// its own dim treatment; every player backdrop gets the R13 overlay.
	if (!from_bottom) {
		apply_backdrop_overlay(rgb, box_w, box_h);
	}

	bool ok = pack_rgb565_dithered(rgb, box_w, box_h, out);
	free(rgb);
	if (ok) {
		store_image_luminance(out);
	}
	return ok;
}

// A blurred, dimmed copy of a picture that has already been scaled and packed.
//
// Not make_backdrop() with different numbers: that one starts from the decoded
// source and is built while the track is being loaded, because it is wanted on
// every track. This is asked for from the sleeve already on screen, at the
// moment the VU meters are opened, and by then the decoded source has long been
// freed.
//
// Same treatment as the backdrop, so the sleeve behind the needles and the
// block behind the controls read as one surface: shrink, box-blur, stretch,
// and the same push away from the text colour.
// The one colour that stands for a sleeve: the pool of light under the record
// in Cover Flow, and what the player's alternative layout tints itself with.
//
// A plain average of a cover comes out mud: every sleeve has a lot of near-grey
// in it and the greys drown the one colour a person would name. So each pixel
// is weighted by how far it is from grey, and the near-greys count for almost
// nothing. What comes back is then pushed towards full saturation, because a
// glow is light and not paint: a washed-out tint reads as a smudge on the
// screen rather than as something lit.
//
// Every fourth pixel each way, which is a sixteenth of the work for a number
// that does not change in the last decimal.
//
// Two things here keep a black-and-white sleeve from coming out green.
//
// The first is how a 565 pixel is opened out. Shifting the five- and six-bit
// fields up by three and two leaves green a step ahead of red and blue on every
// grey there is: white arrives as 248,252,248 and mid grey as 96,100,96 -- four
// units of pure green, which the stretch below takes to full strength.
// Replicating the top bits down into the gap instead makes white 255,255,255
// and leaves the rest off by a unit or two either way, with no colour
// preferred.
//
// The second is the floor. Two units of rounding noise in a grey average is
// still a hue, and stretching it produces a confident colour out of nothing. So
// a sleeve whose average is that close to grey is taken at its word and lights
// the screen white.
#define TONE_CHROMA_FLOOR 14
#define TONE_MONO 0xF2EEE8 // barely warm white: light, not paint

// The sleeve's colours averaged with each pixel weighted by how far it is from
// grey (see above): what the eye would call the colour of the sleeve. False
// when there is nothing to look at.
static bool tone_weighted_average(const cover_image_t *cover, unsigned *r_out, unsigned *g_out, unsigned *b_out) {
	int w = (int)cover->dsc.header.w;
	int h = (int)cover->dsc.header.h;
	int stride = (int)cover->dsc.header.stride / 2;
	if (!cover->pixels || w <= 0 || h <= 0) {
		return false;
	}

	uint64_t ar = 0, ag = 0, ab = 0, weight = 0;
	for (int y = 0; y < h; y += 4) {
		const uint16_t *row = (const uint16_t *)cover->pixels + (size_t)y * stride;
		for (int x = 0; x < w; x += 4) {
			uint16_t c = row[x];
			unsigned r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
			unsigned r = (r5 << 3) | (r5 >> 2), g = (g6 << 2) | (g6 >> 4), b = (b5 << 3) | (b5 >> 2);
			unsigned hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
			unsigned lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
			// Distance from grey, and a little for being bright at all: a sleeve
			// that really is black and white still has to light something.
			unsigned k = (hi - lo) * 4 + hi / 8 + 1;
			ar += (uint64_t)r * k;
			ag += (uint64_t)g * k;
			ab += (uint64_t)b * k;
			weight += k;
		}
	}
	if (!weight) {
		return false;
	}
	*r_out = (unsigned)(ar / weight);
	*g_out = (unsigned)(ag / weight);
	*b_out = (unsigned)(ab / weight);
	return true;
}

// Pulls a colour away from grey: the gap between the strongest channel and
// the weakest is stretched, and the middle one moves with it, so the hue stays
// where it was and only the strength changes.
static uint32_t tone_stretch(unsigned r, unsigned g, unsigned b) {
	unsigned hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
	unsigned lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
	if (hi - lo < TONE_CHROMA_FLOOR) {
		return TONE_MONO; // no colour worth finding: this sleeve is grey
	}
	if (hi > lo) {
		unsigned reach = hi > 200 ? 200 : hi; // a dark average is not stretched to full
		r = lo + (r - lo) * 255 / (hi - lo) * reach / 200;
		g = lo + (g - lo) * 255 / (hi - lo) * reach / 200;
		b = lo + (b - lo) * 255 / (hi - lo) * reach / 200;
	}
	if (r > 255) {
		r = 255;
	}
	if (g > 255) {
		g = 255;
	}
	if (b > 255) {
		b = 255;
	}

	// And lift the whole thing if it is still dark, so a black sleeve throws a
	// faint light of its own colour instead of a shadow. Taken after the
	// stretch above, which has usually already done most of it.
	hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
	if (hi > 0 && hi < 180) {
		r = r * 180 / hi;
		g = g * 180 / hi;
		b = b * 180 / hi;
	}
	return (r << 16) | (g << 8) | b;
}

uint32_t cover_dominant_tone(const cover_image_t *cover) {
	unsigned r, g, b;
	if (!tone_weighted_average(cover, &r, &g, &b)) {
		return 0;
	}
	return tone_stretch(r, g, b);
}

uint32_t cover_tone_stretched(uint32_t tone) {
	return tone_stretch((tone >> 16) & 0xFF, (tone >> 8) & 0xFF, tone & 0xFF);
}

int cover_mean_luma(const cover_image_t *cover) {
	if (!cover || !cover->pixels) {
		return -1;
	}
	int w = (int)cover->dsc.header.w;
	int h = (int)cover->dsc.header.h;
	int stride = (int)cover->dsc.header.stride / 2;
	if (w <= 0 || h <= 0) {
		return -1;
	}

	// Every fourth pixel each way, as cover_dominant_tone() samples it.
	uint64_t sum = 0, count = 0;
	for (int y = 0; y < h; y += 4) {
		const uint16_t *row = (const uint16_t *)cover->pixels + (size_t)y * stride;
		for (int x = 0; x < w; x += 4) {
			uint16_t c = row[x];
			unsigned r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
			unsigned r = (r5 << 3) | (r5 >> 2), g = (g6 << 2) | (g6 >> 4), b = (b5 << 3) | (b5 >> 2);
			sum += (r * 299 + g * 587 + b * 114) / 1000;
			count++;
		}
	}
	return count ? (int)(sum / count) : -1;
}

// A page painted in a sleeve's colour cannot take the plain average of
// tone_weighted_average(): a yellow and blue sleeve averages to a grey-olive
// that is neither, and a yellow darkened for a dark page is olive whatever is
// done to it. So the sleeve's colours are sorted into families of hue, and the
// page takes one family rather than a mix of all of them.
//
// A family is three neighbouring bins of 15 degrees, scored by how much of the
// sleeve is that colour: each pixel votes with its saturation, its distance
// from grey measured against its own brightness. Measured against full scale
// instead, a deep navy (16,32,48) is as far from grey as a mid grey's rounding
// noise and gets no vote at all, and a dark blue sleeve with a gold crest on it
// is called gold. A pixel too dark to have a hue, or too close to grey, does
// not vote.
//
// The strongest family is always a candidate, and so is any other family that
// does not overlap it and scores at least half as much. A dark page takes the
// darkest candidate and a light page the lightest, so the page is a colour
// that looks right at that brightness. The family's colour is its pixels
// averaged as tone_weighted_average() weighs them, the vivid ones counting
// most, so a yellow is the yellow of the sleeve and not of its shaded edges.
// A sleeve with no colour worth sorting falls back to the plain average, which
// is near grey anyway.
#define TONE_BINS 24		 // 15 degrees of hue each
#define TONE_FAMILY_SAT 64	 // saturation out of 256 below which a pixel has no hue to vote for
#define TONE_FAMILY_DARK 24	 // and a brightest channel below which it is black
#define TONE_FAMILY_SPREAD 10 // and a channel spread below which its hue is noise
#define TONE_FAMILIES (TONE_BINS / 3)
// A yellow family that covers this much of the sleeve, in tenths, and is this
// bright makes a light page even on a darker sleeve: darkened, it would only
// be olive.
#define TONE_YELLOW_SHARE 3
#define TONE_YELLOW_LUMA 150
#define TONE_YELLOW_FROM 40 // degrees
#define TONE_YELLOW_TO 75

typedef struct {
	uint64_t r, g, b, weight; // the colours, weighted as tone_weighted_average() weighs them
	uint64_t score;			  // the saturation voted, for choosing between bins
	unsigned count;			  // how many samples
} tone_bin_t;

// The hue of a colour in degrees, 0..359, or -1 for a grey.
static int tone_hue(unsigned r, unsigned g, unsigned b) {
	unsigned hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
	unsigned lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
	int d = (int)(hi - lo);
	if (d == 0) {
		return -1;
	}
	int h;
	if (hi == r) {
		h = ((int)g - (int)b) * 60 / d;
	} else if (hi == g) {
		h = 120 + ((int)b - (int)r) * 60 / d;
	} else {
		h = 240 + ((int)r - (int)g) * 60 / d;
	}
	return (h % 360 + 360) % 360;
}

static int tone_luma(unsigned r, unsigned g, unsigned b) { return (int)((r * 299 + g * 587 + b * 114) / 1000); }

// How far apart two bins are around the circle.
static int bin_distance(int a, int b) {
	int d = a > b ? a - b : b - a;
	return d < TONE_BINS - d ? d : TONE_BINS - d;
}

bool cover_page_tone(const cover_image_t *cover, int light_from, uint32_t *tone, int *luma, bool *light) {
	int mean = cover_mean_luma(cover);
	if (mean < 0) {
		return false;
	}
	int w = (int)cover->dsc.header.w;
	int h = (int)cover->dsc.header.h;
	int stride = (int)cover->dsc.header.stride / 2;

	tone_bin_t bins[TONE_BINS];
	memset(bins, 0, sizeof(bins));
	unsigned samples = 0;
	uint64_t colour = 0;
	// Every fourth pixel each way, as tone_weighted_average() samples it.
	for (int y = 0; y < h; y += 4) {
		const uint16_t *row = (const uint16_t *)cover->pixels + (size_t)y * stride;
		for (int x = 0; x < w; x += 4) {
			uint16_t c = row[x];
			unsigned r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
			unsigned r = (r5 << 3) | (r5 >> 2), g = (g6 << 2) | (g6 >> 4), b = (b5 << 3) | (b5 >> 2);
			unsigned hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
			unsigned lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
			samples++;
			if (hi < TONE_FAMILY_DARK || hi - lo < TONE_FAMILY_SPREAD) {
				continue;
			}
			unsigned sat = (hi - lo) * 256 / hi;
			if (sat < TONE_FAMILY_SAT) {
				continue;
			}
			tone_bin_t *bin = &bins[tone_hue(r, g, b) * TONE_BINS / 360];
			unsigned k = (hi - lo) * 4 + hi / 8 + 1;
			bin->r += (uint64_t)r * k;
			bin->g += (uint64_t)g * k;
			bin->b += (uint64_t)b * k;
			bin->weight += k;
			bin->score += sat;
			bin->count++;
			colour += sat;
		}
	}

	bool is_light = mean >= light_from;
	unsigned r = 0, g = 0, b = 0;
	// On average less than an eighth of the floor's worth of saturation per
	// sample: a grey sleeve with a few coloured specks, which the plain average
	// describes better than any one family.
	if (colour * 8 < (uint64_t)samples * TONE_FAMILY_SAT) {
		if (!tone_weighted_average(cover, &r, &g, &b)) {
			return false;
		}
	} else {
		// Each family's score, centred on each bin.
		uint64_t score[TONE_BINS];
		int best = 0;
		for (int i = 0; i < TONE_BINS; i++) {
			score[i] = bins[(i + TONE_BINS - 1) % TONE_BINS].score + bins[i].score + bins[(i + 1) % TONE_BINS].score;
			if (score[i] > score[best]) {
				best = i;
			}
		}

		// The candidates, strongest first, none overlapping another.
		int picks[TONE_FAMILIES];
		int picked = 0;
		picks[picked++] = best;
		for (;;) {
			int next = -1;
			for (int i = 0; i < TONE_BINS; i++) {
				if (score[i] * 2 < score[best]) {
					continue;
				}
				bool apart = true;
				for (int j = 0; j < picked; j++) {
					if (bin_distance(i, picks[j]) < 3) {
						apart = false;
						break;
					}
				}
				if (apart && (next < 0 || score[i] > score[next])) {
					next = i;
				}
			}
			if (next < 0 || picked == TONE_FAMILIES) {
				break;
			}
			picks[picked++] = next;
		}

		// The darkest candidate for a dark page, the lightest for a light one.
		int chosen_luma = -1;
		unsigned chosen_count = 0;
		for (int j = 0; j < picked; j++) {
			uint64_t ar = 0, ag = 0, ab = 0, weight = 0;
			unsigned count = 0;
			for (int d = -1; d <= 1; d++) {
				const tone_bin_t *bin = &bins[(picks[j] + d + TONE_BINS) % TONE_BINS];
				ar += bin->r;
				ag += bin->g;
				ab += bin->b;
				weight += bin->weight;
				count += bin->count;
			}
			if (!weight) {
				continue;
			}
			unsigned fr = (unsigned)(ar / weight), fg = (unsigned)(ag / weight), fb = (unsigned)(ab / weight);
			int fl = tone_luma(fr, fg, fb);
			if (chosen_luma < 0 || (is_light ? fl > chosen_luma : fl < chosen_luma)) {
				r = fr;
				g = fg;
				b = fb;
				chosen_luma = fl;
				chosen_count = count;
			}
		}
		if (chosen_luma < 0) {
			return false;
		}

		int hue = tone_hue(r, g, b);
		if (!is_light && hue >= TONE_YELLOW_FROM && hue <= TONE_YELLOW_TO && chosen_luma >= TONE_YELLOW_LUMA &&
			chosen_count * 10 >= samples * TONE_YELLOW_SHARE) {
			is_light = true;
		}
	}

	// Never 0, which says "no sleeve": a black one comes back one step above.
	uint32_t packed = (r << 16) | (g << 8) | b;
	*tone = packed ? packed : 0x010101;
	*luma = mean;
	*light = is_light;
	return true;
}

// The accent a sleeve lends the whole UI: one family of its hues, chosen by
// the method in force (cover_accent_method_t), instead of by darkness or
// lightness as cover_page_tone() chooses -- because an accent has to be the
// colour the sleeve IS, turned up, not the darkest or lightest thing in it.
// Same bins, same weighting, no extra pass over a decoded buffer and nothing
// allocated. The winning colour then goes through cover_accent_normalize(),
// the shared contrast helper: saturation raised to >= 0.56 and WCAG relative
// luminance moved to ~0.179 while the hue stays put. Achromatic ground
// does not vote against the colour there is: a near-black or near-white
// sleeve with a coloured detail takes that detail's family, because every
// proportion below is of the coloured samples, not of all samples. Only a
// sleeve with too few coloured samples in absolute terms -- grey,
// monochrome, black or white through and through -- has no accent: false,
// and *accent left 0, so the caller keeps the theme's own.
//
// The methods, in the terms the settings note uses, adapted to the HSV bins
// already here -- no CAM16/HCT maths and no new dependency:
//   Highlight (default): the most vivid family -- the highest mean
//     saturation of its samples, however many there are. (Not the summed
//     saturation it used to be: that is vividness x occurrence, so the
//     biggest family won it whenever it was vivid at all, and Highlight
//     returned Dominant's family on most sleeves.) The 1/8 share floor
//     below keeps a vivid speck from winning: families under it are not
//     Highlight candidates at all, so the next most vivid eligible
//     family wins instead (and if none reaches it, there is no accent).
//   Dominant: the family with the most coloured samples, saturation aside
//     -- the largest colour cluster a quantizer would report for the image.
//   Content: the best trade-off of share and vividness -- the family's
//     share of the coloured samples times its mean saturation, so a family
//     that is both frequent and vivid beats one that is only frequent or
//     only vivid. (Material 3's Score.score() in material-color-utilities
//     is the same idea -- proportion plus a chroma term -- but with the
//     chroma term capped so small against the proportion range, 0.7 x 100,
//     that it could only overturn a proportion lead when the counts were
//     already close; Content then returned Dominant's family on most
//     sleeves too. The product trades vividness against share at every
//     scale.) cover_accent_normalize() then places luminance at the
//     contrast optimum, as SchemeContent places its tonal value.
// The three coincide only when one family leads on every criterion at
// once -- a one-family sleeve, or one colour that is at once the most
// frequent, the most vivid and the best trade-off. There is then nothing
// for the methods to tell apart.
#define COVER_ACCENT_MIN_SHARE 8	  // family must be at least 1/8 of the coloured samples
#define COVER_ACCENT_MIN_COLOURED 8 // absolute floor: fewer coloured samples than this is noise
#define COVER_ACCENT_MIN_DIV 512	  // and coloured must reach 1/512 of all samples (anti-noise)

// The floor above is 8 grid samples (step 4, so a mark of roughly 12x12
// pixels) and 1/512 of all samples (28 of 14400 on a 480x480 sleeve): a
// small coloured title or label on a black or white sleeve clears both,
// while a grey or pure black/white sleeve still has no coloured samples at
// all and a speck of noise -- a handful of samples that clear the hue
// filters above -- stays under the absolute floor or the share. Lower
// than this would start naming families out of compression artefacts.

// -- Shared accent contrast (R5.3) ------------------------------------------
//
// The dynamic accent paths (cover accent, theme cover override, player
// chrome/alt mark, quickpanel/global highlight) all pass through the helpers
// below. Luminance is WCAG relative luminance in linear sRGB, not Rec. 601:
// the band is the one that keeps an accent readable on both black and the
// dark/light/Metro surfaces, and the foreground picks black/white by contrast.

#define ACCENT_GREY_SAT 0.08f // below this a colour is truly grey: no accent
#define ACCENT_MIN_SAT 0.56f	// HSV saturation floor, exact on the packed bytes (accent_hsv_packed)
// WCAG relative luminance that maximises the worse of the contrasts against
// black and white: sqrt(1.05 * 0.05) - 0.05 ~= 0.179, giving ~4.58:1 against
// both. >= 4.5:1 against both needs luminance within [0.175, 0.1833], so a
// colour already in that window is left as it is and anything else is moved
// to the target (hue kept, saturation floor as the only concession).
#define ACCENT_LUM_TARGET 0.179f
#define ACCENT_LUM_OK_LO 0.175f
#define ACCENT_LUM_OK_HI 0.1833f

static float accent_channel_linear(unsigned c) {
	float v = (float)c / 255.0f;
	return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
}

float cover_relative_luminance(uint32_t rgb) {
	unsigned r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
	return 0.2126f * accent_channel_linear(r) + 0.7152f * accent_channel_linear(g) +
		   0.0722f * accent_channel_linear(b);
}

float cover_contrast_ratio(uint32_t a, uint32_t b) {
	float la = cover_relative_luminance(a);
	float lb = cover_relative_luminance(b);
	float hi = la > lb ? la : lb;
	float lo = la > lb ? lb : la;
	return (hi + 0.05f) / (lo + 0.05f);
}

static unsigned accent_unit_byte(float v) {
	int n = (int)(v * 255.0f + 0.5f);
	if (n < 0) {
		n = 0;
	} else if (n > 255) {
		n = 255;
	}
	return (unsigned)n;
}

static void accent_rgb_to_hsv(unsigned r, unsigned g, unsigned b, float *h, float *s, float *v) {
	float rf = (float)r / 255.0f, gf = (float)g / 255.0f, bf = (float)b / 255.0f;
	float hi = rf > gf ? (rf > bf ? rf : bf) : (gf > bf ? gf : bf);
	float lo = rf < gf ? (rf < bf ? rf : bf) : (gf < bf ? gf : bf);
	float d = hi - lo;
	*v = hi;
	*s = hi > 0.0f ? d / hi : 0.0f;
	if (d <= 0.0f) {
		*h = 0.0f;
	} else if (hi == rf) {
		*h = 60.0f * ((gf - bf) / d);
	} else if (hi == gf) {
		*h = 120.0f + 60.0f * ((bf - rf) / d);
	} else {
		*h = 240.0f + 60.0f * ((rf - gf) / d);
	}
	if (*h < 0.0f) {
		*h += 360.0f;
	} else if (*h >= 360.0f) {
		*h -= 360.0f;
	}
}

static void accent_hsv_to_rgb(float h, float s, float v, unsigned *r, unsigned *g, unsigned *b) {
	float hp = h / 60.0f;
	int sector = (int)hp;
	float f = hp - (float)sector;
	float p = v * (1.0f - s);
	float q = v * (1.0f - s * f);
	float t = v * (1.0f - s * (1.0f - f));
	float rf, gf, bf;
	switch (sector % 6) {
	case 0:
		rf = v; gf = t; bf = p;
		break;
	case 1:
		rf = q; gf = v; bf = p;
		break;
	case 2:
		rf = p; gf = v; bf = t;
		break;
	case 3:
		rf = p; gf = q; bf = v;
		break;
	case 4:
		rf = t; gf = p; bf = v;
		break;
	default:
		rf = v; gf = p; bf = q;
		break;
	}
	*r = accent_unit_byte(rf);
	*g = accent_unit_byte(gf);
	*b = accent_unit_byte(bf);
}

static uint32_t accent_pack(unsigned r, unsigned g, unsigned b) {
	return ((r & 0xFF) << 16) | ((g & 0xFF) << 8) | (b & 0xFF);
}

// HSV to packed RGB with the saturation floor held on the bytes, not the
// floats: rounding to 8 bits can drop a colour set to exactly
// ACCENT_MIN_SAT just below it (0xC88C8C normalises toward a value whose
// bytes read 106/190 = 0.5579). Walk the tied minimum channels down a
// step at a time -- hue and the maximum channel stay put, and a minimum
// tied between two channels moves both -- until (hi-lo)/hi >= 0.56 on
// integers, i.e. (hi-lo)*25 >= 14*hi. The luminance search in
// cover_accent_normalize() measures this packed colour, so the step is
// paid for in value there and the result still lands on the WCAG target.
static uint32_t accent_hsv_packed(float h, float s, float v) {
	unsigned r, g, b;
	accent_hsv_to_rgb(h, s, v, &r, &g, &b);
	unsigned hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
	unsigned lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
	while (hi > 0 && lo > 0 && (hi - lo) * 25u < 14u * hi) {
		if (r == lo) {
			r--;
		}
		if (g == lo) {
			g--;
		}
		if (b == lo) {
			b--;
		}
		lo--;
	}
	return accent_pack(r, g, b);
}

uint32_t cover_accent_normalize(uint32_t rgb) {
	unsigned r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
	float h, s, v;
	accent_rgb_to_hsv(r, g, b, &h, &s, &v);
	if (v <= 0.0f || s < ACCENT_GREY_SAT) {
		return 0; // truly grey: caller keeps the theme accent
	}
	if (s < ACCENT_MIN_SAT) {
		s = ACCENT_MIN_SAT;
	}
	uint32_t cur = accent_hsv_packed(h, s, v);
	float y = cover_relative_luminance(cur);
	if (y >= ACCENT_LUM_OK_LO && y <= ACCENT_LUM_OK_HI) {
		return cur;
	}

	float target = ACCENT_LUM_TARGET;

	// A high-saturation dark hue (pure blue) cannot reach the band at full
	// value; give saturation back down to the floor, which lifts luminance
	// without moving the hue.
	float y_hi = cover_relative_luminance(accent_hsv_packed(h, s, 1.0f));
	if (y_hi < target) {
		s = ACCENT_MIN_SAT;
		uint32_t capped = accent_hsv_packed(h, s, 1.0f);
		if (cover_relative_luminance(capped) < target) {
			return capped ? capped : 0;
		}
	}

	// Brightness moves with V at fixed hue/saturation; binary search it.
	float lo = 0.0f, hi = 1.0f;
	for (int i = 0; i < 24; i++) {
		float mid = (lo + hi) * 0.5f;
		if (cover_relative_luminance(accent_hsv_packed(h, s, mid)) < target) {
			lo = mid;
		} else {
			hi = mid;
		}
	}
	uint32_t out = accent_hsv_packed(h, s, (lo + hi) * 0.5f);
	return out ? out : 0;
}

uint32_t cover_ink_for_luminance(float y) {
	if (y < 0.0f) {
		y = 0.0f;
	}
	float on_black = (y + 0.05f) / 0.05f;
	float on_white = 1.05f / (y + 0.05f);
	return on_black >= on_white ? 0x000000u : 0xFFFFFFu;
}

static float luminance_contrast(uint32_t rgb, float base_lum) {
	float c = cover_relative_luminance(rgb);
	float hi = c > base_lum ? c : base_lum;
	float lo = c > base_lum ? base_lum : c;
	return (hi + 0.05f) / (lo + 0.05f);
}

uint32_t cover_secondary_ink_for_luminance(float y, uint32_t ink) {
	if (y < 0.0f) {
		y = 0.0f;
	}
	uint32_t dim = ink == 0x000000u ? 0x333333u : 0xC8C8C8u;
	return luminance_contrast(dim, y) >= 4.5f ? dim : ink;
}

uint32_t cover_accent_foreground(uint32_t rgb) {
	return cover_ink_for_luminance(cover_relative_luminance(rgb));
}

// The extraction under one method, snapshotted by the caller: the accent
// and the method stamped beside it (cover_image_t.accent_method, the
// cover_colours key) must be the same snapshot, never two reads of the
// setting that could disagree across a change made on the other thread.
static bool cover_page_accent_for(const cover_image_t *cover, cover_accent_method_t method, uint32_t *accent) {
	if (!accent) {
		return false;
	}
	*accent = 0;
	if (!cover || !cover->pixels) {
		return false;
	}
	int w = (int)cover->dsc.header.w;
	int h = (int)cover->dsc.header.h;
	int stride = (int)cover->dsc.header.stride / 2;
	if (w <= 0 || h <= 0 || stride < w) {
		return false;
	}

	tone_bin_t bins[TONE_BINS];
	memset(bins, 0, sizeof(bins));
	unsigned samples = 0;
	unsigned coloured = 0;
	for (int y = 0; y < h; y += 4) {
		const uint16_t *row = (const uint16_t *)cover->pixels + (size_t)y * stride;
		for (int x = 0; x < w; x += 4) {
			uint16_t c = row[x];
			unsigned r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
			unsigned r = (r5 << 3) | (r5 >> 2), g = (g6 << 2) | (g6 >> 4), b = (b5 << 3) | (b5 >> 2);
			unsigned hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
			unsigned lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
			samples++;
			if (hi < TONE_FAMILY_DARK || hi - lo < TONE_FAMILY_SPREAD) {
				continue;
			}
			unsigned sat = (hi - lo) * 256 / hi;
			if (sat < TONE_FAMILY_SAT) {
				continue;
			}
			coloured++;
			tone_bin_t *bin = &bins[tone_hue(r, g, b) * TONE_BINS / 360];
			unsigned k = (hi - lo) * 4 + hi / 8 + 1;
			bin->r += (uint64_t)r * k;
			bin->g += (uint64_t)g * k;
			bin->b += (uint64_t)b * k;
			bin->weight += k;
			bin->score += sat;
			bin->count++;
		}
	}
	// Too little colour to name a family: none at all (grey, black or white
	// through and through), below the absolute floor, or below a whisper of
	// all samples. Achromatic samples otherwise stay out of every proportion
	// below -- they say nothing about which colour the sleeve has.
	if (!coloured || coloured < COVER_ACCENT_MIN_COLOURED ||
		coloured * COVER_ACCENT_MIN_DIV < samples) {
		return false;
	}

	// The winning family, centred on each bin as in cover_page_tone(). What
	// is maximised depends on the method (see the note above): Highlight the
	// family's mean saturation, Dominant its sample count, Content its
	// share of the coloured samples times its mean saturation.
	int best = 0;
	uint64_t best_score = 0;
	unsigned best_count = 0;
	float best_mean_sat = -1.0f; // any family wins once, however dull its score
	float best_content = -1.0f;
	for (int i = 0; i < TONE_BINS; i++) {
		uint64_t score = 0;
		unsigned count = 0;
		for (int d = -1; d <= 1; d++) {
			const tone_bin_t *bin = &bins[(i + d + TONE_BINS) % TONE_BINS];
			score += bin->score;
			count += bin->count;
		}
		bool better;
		switch (method) {
		case COVER_ACCENT_DOMINANT:
			better = count > best_count || (count == best_count && score > best_score);
			break;
		case COVER_ACCENT_CONTENT: {
			// Share x vividness: the family's share of the coloured samples
			// times its mean saturation -- the same score/count mean
			// Highlight uses (0..256), not the saturation of the family's
			// average colour. `coloured` is the same for every family, so
			// it is left out of the product.
			float mean_sat = count ? (float)score / (float)count : 0.0f;
			float content = (float)count * mean_sat;
			better = content > best_content || (content == best_content && count > best_count);
			if (better) {
				best_content = content;
			}
			break;
		}
		default: { // COVER_ACCENT_HIGHLIGHT: the most vivid eligible family
			// The 1/8 floor is a candidate filter here, not only the
			// post-selection guard below: a vivid speck under it must not
			// win and then be discarded, losing the next eligible family.
			// If no family reaches the floor, `better` never fires and the
			// guard below still returns false (no accent, as for mono).
			float mean_sat = count ? (float)score / (float)count : 0.0f;
			bool eligible = count * COVER_ACCENT_MIN_SHARE >= coloured;
			better = eligible &&
					 (mean_sat > best_mean_sat || (mean_sat == best_mean_sat && count > best_count));
			if (better) {
				best_mean_sat = mean_sat;
			}
			break;
		}
		}
		if (better) {
			best = i;
			best_score = score;
			best_count = count;
		}
	}
	uint64_t ar = 0, ag = 0, ab = 0, weight = 0;
	unsigned count = 0;
	for (int d = -1; d <= 1; d++) {
		const tone_bin_t *bin = &bins[(best + d + TONE_BINS) % TONE_BINS];
		ar += bin->r;
		ag += bin->g;
		ab += bin->b;
		weight += bin->weight;
		count += bin->count;
	}
	if (!weight || count * COVER_ACCENT_MIN_SHARE < coloured) {
		return false; // the winning family is a sliver even of the colour there is
	}
	unsigned r = (unsigned)(ar / weight), g = (unsigned)(ag / weight), b = (unsigned)(ab / weight);
	unsigned hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
	unsigned lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
	if (!hi || (hi - lo) * 256 / hi < TONE_FAMILY_SAT) {
		return false; // the family averaged out to a wash
	}

	uint32_t packed = cover_accent_normalize((r << 16) | (g << 8) | b);
	if (!packed) {
		return false; // metrically grey after all: keep the theme accent
	}
	*accent = packed;
	return true;
}

bool cover_page_accent(const cover_image_t *cover, uint32_t *accent) {
	return cover_page_accent_for(cover, cover_accent_method_get(), accent);
}

uint32_t cover_accent_of(const cover_image_t *cover) {
	if (!cover) {
		return 0;
	}
	cover_accent_method_t method = cover_accent_method_get();
	if (cover->has_accent && cover->accent_method == (uint8_t)method) {
		return cover->accent;
	}
	// No accent cached, or one extracted under another method: work it out
	// under the method in force. The cache fields are written through the
	// const -- the picture itself is not touched, only its derived colour,
	// exactly as the loader thread fills them in (cover_tone_attach()).
	uint32_t accent = 0;
	cover_image_t *img = (cover_image_t *)cover;
	if (cover_page_accent_for(cover, method, &accent)) {
		img->accent = accent;
		img->has_accent = true;
	} else {
		img->accent = 0;
		img->has_accent = false;
	}
	img->accent_method = (uint8_t)method;
	return accent;
}

// A packed cover opened back out to RGB888, the form the resampler and the
// blur work in. The top bits are replicated into the low ones, so white comes
// back as 255.
static bool raw_from_cover(const cover_image_t *src, raw_image_t *out) {
	memset(out, 0, sizeof(*out));
	if (!src || !src->pixels) {
		return false;
	}
	int w = (int)src->dsc.header.w;
	int h = (int)src->dsc.header.h;
	int stride = (int)src->dsc.header.stride / 2;
	if (w < 2 || h < 2 || stride < w) {
		return false;
	}
	uint8_t *rgb = malloc((size_t)w * h * 3);
	if (!rgb) {
		return false;
	}
	for (int y = 0; y < h; y++) {
		const uint16_t *row = (const uint16_t *)src->pixels + (size_t)y * stride;
		uint8_t *drow = rgb + (size_t)y * w * 3;
		for (int x = 0; x < w; x++) {
			uint16_t c = row[x];
			unsigned r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
			drow[x * 3 + 0] = (uint8_t)((r5 << 3) | (r5 >> 2));
			drow[x * 3 + 1] = (uint8_t)((g6 << 2) | (g6 >> 4));
			drow[x * 3 + 2] = (uint8_t)((b5 << 3) | (b5 >> 2));
		}
	}
	out->pixels = rgb;
	out->w = w;
	out->h = h;
	return true;
}

bool cover_blur_copy(const cover_image_t *src, cover_image_t *out) {
	if (!src) {
		if (out) {
			memset(out, 0, sizeof(*out));
		}
		return false;
	}
	return cover_blur_fill(src, (int)src->dsc.header.w, (int)src->dsc.header.h, out);
}

bool cover_blur_fill(const cover_image_t *src, int out_w, int out_h, cover_image_t *out) {
	if (!out) {
		return false;
	}
	memset(out, 0, sizeof(*out));

	// Back out to RGB888: the blur and the resampler both work there, and five
	// and six bit channels have nowhere to put the intermediate values.
	raw_image_t opened;
	if (!raw_from_cover(src, &opened)) {
		return false;
	}
	uint8_t *rgb = opened.pixels;
	int w = opened.w;
	int h = opened.h;

	if (out_w < 2 || out_h < 2) {
		free(rgb);
		return false;
	}
	raw_image_t whole_img = {.pixels = rgb, .w = w, .h = h};
	// Centre crop to the box aspect, as in make_backdrop() for a full-screen
	// upright backdrop: aspect preserved, full coverage, centred on the
	// sleeve. Stretching the whole square into a tall screen distorts it.
	crop_t whole = crop_to_aspect(w, h, out_w, out_h);
	int small_w = out_w / BACKDROP_SCALE_DIVISOR;
	int small_h = out_h / BACKDROP_SCALE_DIVISOR;
	if (small_w < 2) {
		small_w = 2;
	}
	if (small_h < 2) {
		small_h = 2;
	}
	uint8_t *small = resample_rgb(&whole_img, &whole, small_w, small_h, false);
	free(rgb);
	if (!small) {
		return false;
	}

	int blur_radius, blur_passes;
	backdrop_blur_params(&blur_radius, &blur_passes);
	uint8_t *scratch = blur_passes ? malloc((size_t)small_w * small_h * 3) : NULL;
	if (scratch) {
		for (int i = 0; i < blur_passes; i++) {
			box_blur_pass(small, scratch, small_w, small_h, blur_radius);
		}
		free(scratch);
	}

	raw_image_t tiny = {.pixels = small, .w = small_w, .h = small_h};
	crop_t tiny_whole = {0, 0, small_w, small_h};
	uint8_t *big = resample_rgb(&tiny, &tiny_whole, out_w, out_h, false);
	free(small);
	if (!big) {
		return false;
	}

	apply_backdrop_dim(big, (size_t)out_w * (size_t)out_h);
	apply_backdrop_overlay(big, out_w, out_h);

	bool ok = pack_rgb565_dithered(big, out_w, out_h, out);
	free(big);
	if (ok) {
		store_image_luminance(out);
	}
	return ok;
}

// ---------------------------------------------------------------------------
// quickpanel album-art card
//
// Two full-card layers of the same sleeve crop and geometry: the original on
// the bottom and the blurred, luminance-toned copy over it, with a linear
// opacity mask 100% blur at the left edge to 0% at the right (t = x/(w-1)).
// The left text field keeps its own luminance sample for black/white ink. One
// worker pass per cover change; the card only swaps the finished RGB565 image.
// ---------------------------------------------------------------------------

#define ART_CARD_TEXT_PCT 48
#define ART_CARD_TONE_PCT BACKDROP_BRIGHTNESS_DEFAULT

static float rgb_mean_luminance(const uint8_t *rgb, int w, int h, int x_end) {
	double sum = 0.0;
	unsigned count = 0;
	int step = 4;
	for (int y = 0; y < h; y += step) {
		const uint8_t *row = rgb + (size_t)y * w * 3;
		for (int x = 0; x < x_end; x += step) {
			uint32_t c = ((uint32_t)row[x * 3 + 0] << 16) | ((uint32_t)row[x * 3 + 1] << 8) | row[x * 3 + 2];
			sum += cover_relative_luminance(c);
			count++;
		}
	}
	return count ? (float)(sum / count) : -1.0f;
}

static void art_card_tone(uint8_t *rgb, size_t pixels, bool lighten) {
	for (size_t i = 0; i < pixels * 3; i++) {
		if (lighten) {
			rgb[i] = (uint8_t)(255 - ((255 - rgb[i]) * ART_CARD_TONE_PCT) / 100);
		} else {
			rgb[i] = (uint8_t)((rgb[i] * ART_CARD_TONE_PCT) / 100);
		}
	}
}

bool cover_build_art_card(const cover_image_t *src, int out_w, int out_h, cover_image_t *out) {
	if (!out) {
		return false;
	}
	memset(out, 0, sizeof(*out));
	if (!src || !src->pixels || out_w < 2 || out_h < 2) {
		return false;
	}

	raw_image_t opened;
	if (!raw_from_cover(src, &opened)) {
		return false;
	}
	raw_image_t base = {.pixels = opened.pixels, .w = opened.w, .h = opened.h};
	crop_t fill = crop_to_aspect(base.w, base.h, out_w, out_h);

	// Both layers use the exact same full-card crop (fill) and output box: the
	// blur is built at half resolution in both axes only for speed, then
	// stretched back to out_w x out_h with the original's geometry.
	uint8_t *original = resample_rgb(&base, &fill, out_w, out_h, false);
	if (!original) {
		raw_free(&opened);
		return false;
	}

	int small_w = out_w / BACKDROP_SCALE_DIVISOR;
	int small_h = out_h / BACKDROP_SCALE_DIVISOR;
	if (small_w < 2)
		small_w = 2;
	if (small_h < 2)
		small_h = 2;
	uint8_t *small = resample_rgb(&base, &fill, small_w, small_h, false);
	raw_free(&opened);
	if (!small) {
		free(original);
		return false;
	}

	int blur_radius, blur_passes;
	backdrop_blur_params(&blur_radius, &blur_passes);
	uint8_t *scratch = blur_passes ? malloc((size_t)small_w * small_h * 3) : NULL;
	if (scratch) {
		for (int i = 0; i < blur_passes; i++) {
			box_blur_pass(small, scratch, small_w, small_h, blur_radius);
		}
		free(scratch);
	}
	raw_image_t tiny = {.pixels = small, .w = small_w, .h = small_h};
	crop_t whole = {0, 0, small_w, small_h};
	uint8_t *blurred = resample_rgb(&tiny, &whole, out_w, out_h, false);
	free(small);
	if (!blurred) {
		free(original);
		return false;
	}

	float blur_lum = rgb_mean_luminance(blurred, out_w, out_h, out_w);
	// Existing crossover helper: white ink means a dark surface (darken the
	// left); black ink means a light one (lighten it).
	bool lighten = cover_ink_for_luminance(blur_lum) == 0x000000u;
	art_card_tone(blurred, (size_t)out_w * (size_t)out_h, lighten);

	int text_w = out_w * ART_CARD_TEXT_PCT / 100;
	if (text_w < 1)
		text_w = 1;
	int denom = out_w - 1;
	if (denom < 1)
		denom = 1;
	// out = blur * (1 - t) + orig * t, t = x/(w-1): at x=0 the blurred layer
	// is fully opaque, at x=w-1 only the original remains, and the transition
	// spans the whole width. Both layers share the same full-card crop/scale.
	for (int y = 0; y < out_h; y++) {
		uint8_t *o_row = original + (size_t)y * out_w * 3;
		const uint8_t *b_row = blurred + (size_t)y * out_w * 3;
		for (int x = 0; x < out_w; x++) {
			int w_orig = x;
			int w_blur = denom - x;
			uint8_t *o = o_row + (size_t)x * 3;
			const uint8_t *b = b_row + (size_t)x * 3;
			for (int c = 0; c < 3; c++) {
				o[c] = (uint8_t)((b[c] * w_blur + o[c] * w_orig + denom / 2) / denom);
			}
		}
	}
	free(blurred);

	float text_lum = rgb_mean_luminance(original, out_w, out_h, text_w);
	bool ok = pack_rgb565_dithered(original, out_w, out_h, out);
	free(original);
	if (ok) {
		store_image_luminance(out);
		if (text_lum >= 0.0f) {
			out->has_text_luminance = true;
			out->text_luminance = text_lum;
		}
	}
	return ok;
}

// ---------------------------------------------------------------------------
// building the finished images
//
// Decoding is the one operation here that can ask for more memory than the
// device has. Everything downstream works on the scaled result and costs a few
// hundred kilobytes at most, so all the risk sits in a single call, which is
// what makes it worth isolating.
// ---------------------------------------------------------------------------

typedef struct {
	int w;
	int h;
	cover_fit_t fit;
	bool backdrop; // build the blurred, flipped copy instead of a plain scale
	// The backdrop comes from the BOTTOM band of the source instead of a
	// centred crop of it, and is not flipped. What the screensaver's
	// full-screen picture wants: there the blurred block sits over the picture
	// itself, so it has to be a blurred continuation of the part it covers --
	// a mirrored centre crop would read as a different photograph.
	bool from_bottom;
} image_request_t;

// Decodes once and produces every requested image from that one decode. The
// expensive part is the JPEG, not the scaling, so a track change asking for
// both the cover and its backdrop still only decodes once.
static bool build_images(const uint8_t *data, size_t size, const image_request_t *reqs, int n, cover_image_t *outs) {
	for (int i = 0; i < n; i++) {
		memset(&outs[i], 0, sizeof(outs[i]));
	}

	// Nobody asked for anything. Without this the box below comes out zero, both
	// scaled decoders are skipped (they need a box to aim at) and the picture
	// goes through the unbounded path at full resolution -- the one thing this
	// file exists to avoid.
	if (n < 1) {
		return false;
	}

	// The largest edge anybody asked for decides how much resolution the decode
	// must keep; everything smaller is resampled from that.
	int max_box = 0;
	for (int i = 0; i < n; i++) {
		if (reqs[i].w > max_box)
			max_box = reqs[i].w;
		if (reqs[i].h > max_box)
			max_box = reqs[i].h;
	}

	raw_image_t raw;
	if (!decode_raw(data, size, max_box, &raw)) {
		return false;
	}

	bool first_ok = false;
	for (int i = 0; i < n; i++) {
		bool ok;
		if (reqs[i].backdrop) {
			ok = make_backdrop(&raw, reqs[i].w, reqs[i].h, reqs[i].from_bottom, &outs[i]);
		} else {
			ok = make_scaled(&raw, reqs[i].w, reqs[i].h, reqs[i].fit, &outs[i]);
		}
		if (i == 0) {
			first_ok = ok;
		}
	}

	raw_free(&raw);
	return first_ok;
}

// ---------------------------------------------------------------------------
// bounded decoding
//
// No helper processes: the decode stays on the worker thread and is refused
// when it does not comfortably fit the memory actually free. The refusal is
// cheap (stbi_info reads only the header), the negative result is cached on disk
// like any other, and a folder whose cover is genuinely too big shows a glyph
// instead of gambling the whole player on an optimistic malloc.
//
// Isolating the decode in a forked child is not an option here. fork() on a
// single 1.2 GHz core copies the page tables of a ~25 MB process while holding
// mmap_sem, stalling every other thread's page faults, and fork() from a
// multithreaded process can catch another thread holding the malloc lock,
// leaving the child deadlocked in its first allocation.
// ---------------------------------------------------------------------------

// Source decodes attempted. The host harness reads it to prove a prefetch
// produces the player cover and every thumbnail size from one decode.
static unsigned cover_build_count;

static bool build_images_safely(const uint8_t *data, size_t size, const image_request_t *reqs, int n,
								cover_image_t *outs) {
	// The budget guard lives inside decode_raw and applies to the stb path only:
	// baseline JPEGs go through the scaled decoder, whose memory use is set by
	// the requested output rather than the source, so a poster-sized cover needs
	// no refusing at all.
	cover_build_count++;
	return build_images(data, size, reqs, n, outs);
}

// ---------------------------------------------------------------------------
// Walking the sources
//
// Finding artwork and decoding it are two different ways to fail, and the
// difference matters twice over.
//
// A track can carry a picture the decoder will not take -- a progressive JPEG
// well past the memory budget, an APIC truncated by a bad tagger. Committing to
// the first bytes found would leave that track showing nothing even with a
// perfectly good cover.jpg beside it, so every source is tried in turn until
// one decodes.
//
// And a decode that was refused is not the same answer as "there is no artwork
// here". The first depends on how much memory happened to be free; the second
// is a property of the files. Only the second is worth remembering on disk (see
// the thumbnail cache), which is why the outcome is reported as three states
// rather than a bool.
// ---------------------------------------------------------------------------

typedef enum {
	COVER_BUILD_OK,		// an image was produced
	COVER_BUILD_NONE,	// no source carried a picture
	COVER_BUILD_FAILED, // a picture was found, none of them would decode
} cover_build_t;

// A caller's say over each candidate's bytes: the thumbnails' picture cache
// (thumb_build_track) answers for a picture it has already made, and keeps the
// one just built.
typedef struct {
	// True when `outs` were filled without decoding `art`.
	bool (*lookup)(void *ctx, const albumart_t *art, cover_image_t *outs);
	// The images just built from the bytes last passed to lookup.
	void (*store)(void *ctx, const cover_image_t *outs);
	void *ctx;
} cover_source_hook_t;

// `used`, when given, is set to the candidate index the images came from.
// `hook` may be NULL.
static cover_build_t build_from_sources_at(const char *path, bool is_dir, const image_request_t *reqs, int n,
										   cover_image_t *outs, int *used, const cover_source_hook_t *hook) {
	bool had_bytes = false;

	// Noted for the crash handler and cleared on the way out, so a log that
	// still names a file says the fault landed inside the decode rather than
	// merely at the same moment as one -- which is as far as the log line
	// printed below can settle it, since that one comes from this thread while
	// the interface runs on another.
	crumb_set_artwork(path);

	// Zeroed here rather than only inside build_images: a path with no artwork
	// at all never reaches that function, and the caller still reads these.
	for (int i = 0; i < n; i++) {
		memset(&outs[i], 0, sizeof(outs[i]));
	}

	for (int i = 0; i < ALBUMART_CANDIDATES; i++) {
		albumart_t art;
		bool loaded = is_dir ? albumart_load_dir_candidate(path, i, &art) : albumart_load_candidate(path, i, &art);
		if (!loaded) {
			continue;
		}

		had_bytes = true;
		bool ok = hook && hook->lookup(hook->ctx, &art, outs);
		if (!ok) {
			// A card pulled out under the decode: an image made of zeros, not kept.
			ok = build_images_safely(art.data, art.size, reqs, n, outs) && !albumart_faulted(&art);
			if (ok && hook) {
				hook->store(hook->ctx, outs);
			}
		}
		albumart_free(&art);
		if (ok) {
			crumb_set_artwork(NULL);
			if (used) {
				*used = i;
			}
			return COVER_BUILD_OK;
		}

		// A build reports on its first image only, so a failure can still have
		// left a backdrop behind. Clear every slot before the next candidate
		// overwrites the pointers.
		for (int j = 0; j < n; j++) {
			cover_free(&outs[j]);
		}
	}

	crumb_set_artwork(NULL);
	return had_bytes ? COVER_BUILD_FAILED : COVER_BUILD_NONE;
}

static cover_build_t build_from_sources(const char *path, bool is_dir, const image_request_t *reqs, int n,
										cover_image_t *outs) {
	return build_from_sources_at(path, is_dir, reqs, n, outs, NULL, NULL);
}

// ---------------------------------------------------------------------------
// public loaders
// ---------------------------------------------------------------------------

bool cover_load_for_file(const char *filepath, int box_w, int box_h, cover_fit_t fit, cover_image_t *out) {
	memset(out, 0, sizeof(*out));

	image_request_t req = {.w = box_w, .h = box_h, .fit = fit, .backdrop = false};
	return build_from_sources(filepath, false, &req, 1, out) == COVER_BUILD_OK;
}

bool cover_load_for_dir(const char *dirpath, int box_w, int box_h, cover_fit_t fit, cover_image_t *out) {
	memset(out, 0, sizeof(*out));

	image_request_t req = {.w = box_w, .h = box_h, .fit = fit, .backdrop = false};
	return build_from_sources(dirpath, true, &req, 1, out) == COVER_BUILD_OK;
}

// A picture that is simply a file, with no track and no folder behind it.
// AirPlay is the caller: shairport writes the artwork the phone sent to
// /tmp/cover-<md5>.jpg and reports the path, so there is nothing to look up.
bool cover_load_image_file(const char *path, int box_w, int box_h, cover_fit_t fit, cover_image_t *out) {
	memset(out, 0, sizeof(*out));

	if (!path || !path[0])
		return false;

	FILE *f = fopen(path, "rb");
	if (!f)
		return false;

	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);

	if (size <= 0 || (size_t)size > ALBUMART_MAX_BYTES) {
		fclose(f);
		return false;
	}

	uint8_t *data = malloc((size_t)size);
	if (!data) {
		fclose(f);
		return false;
	}

	size_t got = fread(data, 1, (size_t)size, f);
	fclose(f);

	if (got != (size_t)size) {
		free(data);
		return false;
	}

	image_request_t req = {.w = box_w, .h = box_h, .fit = fit, .backdrop = false};
	bool ok = build_images_safely(data, got, &req, 1, out);
	free(data);
	return ok;
}

// A picture that is already in memory. The EPUB shelf is the caller: a book's
// cover is a member of its ZIP, so there is no file to open -- and writing one
// out just to read it back would put a temporary file on the card for every
// book on the shelf.
bool cover_load_image_memory(const void *data, size_t size, int box_w, int box_h, cover_fit_t fit,
							 cover_image_t *out) {
	if (!out) {
		return false;
	}
	memset(out, 0, sizeof(*out));
	if (!data || !size || size > ALBUMART_MAX_BYTES) {
		return false;
	}

	image_request_t req = {.w = box_w, .h = box_h, .fit = fit, .backdrop = false};
	return build_images_safely((const uint8_t *)data, size, &req, 1, out);
}

bool cover_load_screensaver_images(const char *path, int w, int h, cover_image_t *image_out, int strip_w,
								  int strip_h, cover_image_t *strip_out) {
	if (image_out)
		memset(image_out, 0, sizeof(*image_out));
	if (strip_out)
		memset(strip_out, 0, sizeof(*strip_out));
	if (!path || !path[0] || !image_out || !strip_out)
		return false;

	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	fseek(f, 0, SEEK_END);
	long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (size <= 0 || (size_t)size > ALBUMART_MAX_BYTES) {
		fclose(f);
		return false;
	}
	uint8_t *data = malloc((size_t)size);
	if (!data) {
		fclose(f);
		return false;
	}
	size_t got = fread(data, 1, (size_t)size, f);
	fclose(f);
	if (got != (size_t)size) {
		free(data);
		return false;
	}

	// One decode, two pictures, as on the player screen -- except that the
	// blurred one comes from the bottom of the same photograph rather than from
	// the middle of it.
	image_request_t reqs[2] = {
		{.w = w, .h = h, .fit = COVER_FIT_COVER, .backdrop = false, .from_bottom = false},
		{.w = strip_w, .h = strip_h, .fit = COVER_FIT_COVER, .backdrop = true, .from_bottom = true},
	};
	cover_image_t results[2];
	bool ok = build_images_safely(data, got, reqs, 2, results);
	free(data);

	if (!ok) {
		cover_free(&results[0]);
		cover_free(&results[1]);
		return false;
	}
	*image_out = results[0];
	*strip_out = results[1];
	return true;
}

// The size, with four kilobytes from each end folded in. Not the whole picture:
// hashing four megabytes on this processor would cost more than the question is
// worth, and two different covers that agree on their length and on both ends
// do not happen outside a deliberate attempt.
static uint64_t bytes_id(const uint8_t *data, size_t size) {
	uint64_t h = 1469598103934665603ULL;
	h ^= (uint64_t)size;
	h *= 1099511628211ULL;

	size_t edge = size < 4096 ? size : 4096;
	for (size_t i = 0; i < edge; i++) {
		h ^= data[i];
		h *= 1099511628211ULL;
	}
	for (size_t i = size - edge; i < size; i++) {
		h ^= data[i];
		h *= 1099511628211ULL;
	}
	// Never zero: that is the answer for "no artwork", and a picture that
	// hashed to it would read as one that is not there.
	return h ? h : 1;
}

// `index` is set to the candidate the bytes came from (see cover_source_id()).
static uint64_t source_id_uncached(const char *filepath, int *index) {
	*index = -1;
	if (!filepath || !filepath[0]) {
		return 0;
	}
	// The first source that has bytes, which is the one the decode will start
	// from. It may yet fail to decode and send the build on to the next
	// candidate -- but that outcome follows from these same bytes, so two
	// tracks that agree here agree about the picture that ends up on screen.
	for (int i = 0; i < ALBUMART_CANDIDATES; i++) {
		albumart_t art;
		if (!albumart_load_candidate(filepath, i, &art)) {
			continue;
		}
		uint64_t id = art.size ? bytes_id(art.data, art.size) : 0;
		if (albumart_faulted(&art)) {
			id = 0;
		}
		albumart_free(&art);
		if (id) {
			*index = i;
			return id;
		}
	}
	return 0;
}

// The largest square thumbnail kept on disk (the list/grid warm sizes).
#define THUMB_DISK_MAX_SIZE 256

// The player's cover cache, further down with the other tables.
static uint64_t player_source_id(const char *filepath, int *index);
static bool player_cover_load(uint64_t id, int w, int h, cover_image_t *out);
static bool player_cover_kept(uint64_t id, int w, int h);
static void player_cover_store(uint64_t id, int w, int h, const cover_image_t *img);
static void cover_tone_attach(uint64_t id, cover_image_t *img);
static bool thumb_key(char *out, size_t out_size, const char *path, int box, bool is_dir);
static bool thumb_db_load(const char *key, cover_image_t *out, bool *has_image);
static void thumb_db_store(const char *key, const cover_image_t *img, bool has_image);
static bool thumb_picture_get(uint64_t id, int size, cover_image_t *out, bool store);
static void thumb_picture_key(char *out, size_t out_size, uint64_t id, int box);
static void thumb_id_store(const char *path, uint64_t id);

// The backdrop made from a cover already scaled and packed, for a cover that
// came out of the cache with no source decoded.
static bool backdrop_from_cover(const cover_image_t *cover, int box_w, int box_h, cover_image_t *out) {
	raw_image_t raw;
	if (!raw_from_cover(cover, &raw)) {
		memset(out, 0, sizeof(*out));
		return false;
	}
	bool ok = make_backdrop(&raw, box_w, box_h, false, out);
	raw_free(&raw);
	return ok;
}

bool cover_load_player_images(const char *filepath, int cover_w, int cover_h, cover_image_t *cover_out,
							  int backdrop_w, int backdrop_h, cover_image_t *backdrop_out) {
	if (cover_out)
		memset(cover_out, 0, sizeof(*cover_out));
	if (backdrop_out)
		memset(backdrop_out, 0, sizeof(*backdrop_out));

	// The cover from the cache, the backdrop made from it: no source decoded.
	int source_index = -1;
	uint64_t id = cover_out ? player_source_id(filepath, &source_index) : 0;
	if (id && player_cover_load(id, cover_w, cover_h, cover_out)) {
		cover_tone_attach(id, cover_out);
		if (backdrop_out && backdrop_w > 0 && backdrop_h > 0) {
			backdrop_from_cover(cover_out, backdrop_w, backdrop_h, backdrop_out);
		}
		return true;
	}

	// One decode feeds both images: the expensive part is the JPEG, not the
	// scaling, so a track change decodes once rather than twice.
	image_request_t reqs[2] = {0}; // a caller may want neither image
	cover_image_t results[2];
	int n = 0;
	int cover_index = -1, backdrop_index = -1;

	if (cover_out) {
		cover_index = n;
		reqs[n++] = (image_request_t){.w = cover_w, .h = cover_h, .fit = COVER_FIT_COVER, .backdrop = false};
	}
	if (backdrop_out && backdrop_w > 0 && backdrop_h > 0) {
		backdrop_index = n;
		reqs[n++] = (image_request_t){.w = backdrop_w, .h = backdrop_h, .fit = COVER_FIT_COVER, .backdrop = true};
	}

	int used = -1;
	cover_build_t built = build_from_sources_at(filepath, false, reqs, n, results, &used, NULL);
	if (built == COVER_BUILD_NONE) {
		// A podcast episode with no cover file beside it: fetch it now, on the
		// loader thread, which can afford to wait on a network request, then
		// try again. This covers episodes started from the queue, whose tags
		// carry the cover URL but whose jpg was never downloaded.
		if (!podcastcache_ensure_cover(filepath)) {
			return false;
		}
		built = build_from_sources_at(filepath, false, reqs, n, results, &used, NULL);
	}
	bool ok = (built == COVER_BUILD_OK);

	// Kept only when the picture came from the source the id was taken from:
	// a cover that fell back to another one would be stored under a key that
	// does not describe it.
	if (ok && id && cover_index >= 0 && used == source_index) {
		player_cover_store(id, cover_w, cover_h, &results[cover_index]);
	}
	// The colour goes with it, kept under the same id on the same condition.
	if (ok && cover_index >= 0) {
		cover_tone_attach(used == source_index ? id : 0, &results[cover_index]);
	}

	// A missing backdrop is survivable; the controls just stay plain.
	if (cover_index >= 0)
		*cover_out = results[cover_index];
	if (backdrop_index >= 0)
		*backdrop_out = results[backdrop_index];

	return ok;
}

void cover_prefetch_player(const char *filepath, int cover_w, int cover_h, const int *thumb_sizes,
						   int thumb_count) {
	if (!filepath || !filepath[0] || cover_w <= 0 || cover_h <= 0) {
		return;
	}
	int source_index = -1;
	uint64_t id = player_source_id(filepath, &source_index);
	if (!id) {
		return;
	}
	// Sizes already in the shared cache (file or picture key) are skipped.
	int missing[8];
	int n = 0;
	for (int i = 0; thumb_sizes && i < thumb_count && i < 8; i++) {
		int size = thumb_sizes[i];
		if (size <= 0 || size > THUMB_DISK_MAX_SIZE) {
			continue;
		}
		char key[32];
		if (!thumb_key(key, sizeof(key), filepath, size, false)) {
			continue;
		}
		cover_image_t cached;
		memset(&cached, 0, sizeof(cached));
		bool has_image = false;
		if (thumb_db_load(key, &cached, &has_image)) {
			if (has_image) {
				cover_free(&cached);
			}
			continue;
		}
		if (thumb_picture_get(id, size, &cached, true)) {
			thumb_db_store(key, &cached, true);
			cover_free(&cached);
			continue;
		}
		bool dup = false;
		for (int j = 0; j < n; j++) {
			if (missing[j] == size) {
				dup = true;
				break;
			}
		}
		if (!dup) {
			missing[n++] = size;
		}
	}
	bool cover_kept = player_cover_kept(id, cover_w, cover_h);
	if (cover_kept && n == 0) {
		return;
	}

	// One decode (or one cached player-cover read): the full cover at the
	// player's size, then its missing thumbnails derived from it.
	cover_image_t cover;
	memset(&cover, 0, sizeof(cover));
	bool have_cover = cover_kept ? player_cover_load(id, cover_w, cover_h, &cover)
								 : cover_load_player_images(filepath, cover_w, cover_h, &cover, 0, 0, NULL);
	if (!have_cover || !cover.pixels) {
		cover_free(&cover);
		return;
	}
	bool keyed = player_cover_kept(id, cover_w, cover_h);
	if (keyed) {
		thumb_id_store(filepath, id);
	}
	for (int i = 0; i < n; i++) {
		cover_image_t thumb;
		memset(&thumb, 0, sizeof(thumb));
		if (!cover_scaled_copy(&cover, missing[i], &thumb)) {
			continue;
		}
		char key[32];
		if (thumb_key(key, sizeof(key), filepath, missing[i], false)) {
			thumb_db_store(key, &thumb, true);
		}
		if (keyed) {
			char pkey[40];
			thumb_picture_key(pkey, sizeof(pkey), id, missing[i]);
			thumb_db_store(pkey, &thumb, true);
		}
		cover_free(&thumb);
	}
	cover_free(&cover);
}

bool cover_load_shared(const char *filepath, int player_w, int player_h, int size, cover_image_t *out) {
	memset(out, 0, sizeof(*out));
	if (!filepath || player_w <= 0 || player_h <= 0 || size <= 0) {
		return false;
	}

	// The player's picture of this file: from its table, or decoded at the
	// player's size and kept there for the player too.
	int source_index = -1;
	uint64_t id = player_source_id(filepath, &source_index);
	cover_image_t big;
	bool have = id && player_cover_load(id, player_w, player_h, &big);
	bool keyed = have; // whether `id` describes the picture in `big`
	if (!have) {
		image_request_t req = {.w = player_w, .h = player_h, .fit = COVER_FIT_COVER, .backdrop = false};
		int used = -1;
		if (build_from_sources_at(filepath, false, &req, 1, &big, &used, NULL) != COVER_BUILD_OK) {
			return false;
		}
		keyed = id && used == source_index;
		if (keyed) {
			player_cover_store(id, player_w, player_h, &big);
		}
	}

	// Its colour, from the player's picture, so the player and the album page
	// share one row of it.
	cover_tone_attach(keyed ? id : 0, &big);

	// Then down to the size asked for.
	if (player_w == size && player_h == size) {
		*out = big;
		return true;
	}
	raw_image_t raw;
	bool ok = raw_from_cover(&big, &raw);
	cover_image_t tones = big;
	cover_free(&big);
	if (!ok) {
		return false;
	}
	ok = make_scaled(&raw, size, size, COVER_FIT_COVER, out);
	raw_free(&raw);
	if (ok) {
		out->has_tone = tones.has_tone;
		out->tone = tones.tone;
		out->tone_luma = tones.tone_luma;
		out->tone_light = tones.tone_light;
		out->has_accent = tones.has_accent;
		out->accent = tones.accent;
	}
	return ok;
}

bool cover_scaled_copy(const cover_image_t *src, int size, cover_image_t *out) {
	memset(out, 0, sizeof(*out));
	raw_image_t raw;
	if (size <= 0 || !raw_from_cover(src, &raw)) {
		return false;
	}
	bool ok = make_scaled(&raw, size, size, COVER_FIT_COVER, out);
	raw_free(&raw);
	if (ok) {
		out->has_tone = src->has_tone;
		out->tone = src->tone;
		out->tone_luma = src->tone_luma;
		out->tone_light = src->tone_light;
		out->has_accent = src->has_accent;
		out->accent = src->accent;
	}
	return ok;
}

void cover_free(cover_image_t *img) {
	if (!img)
		return;
	free(img->pixels);
	memset(img, 0, sizeof(*img));
}

// ---------------------------------------------------------------------------
// on-disk thumbnail cache
//
// The same mechanism the stock player uses: resized artwork is kept on the card
// so browsing a library never decodes the original twice. What is stored is the
// already-scaled RGB565 thumbnail: a 44x44 entry is under 4 KB and loading one
// is a single read, with no decoder involved. The first pass over a big folder
// decodes, every pass after it reads back a few kilobytes. "No artwork here" is
// stored too, so empty folders stop being rescanned as well.
//
// A database, not a directory of one file per entry: thousands of small files in
// one directory is the worst thing to ask of a FAT filesystem, where listing and
// cleaning up are both slow and every entry costs a directory entry. It is a
// single SQLite file named thumbnails under .local, alongside library.db. The
// key is a hash of path + size + mtime + source size, so replacing a cover
// invalidates its entry by itself; the value is the pixels, or an empty row
// meaning nothing was found there.
// ---------------------------------------------------------------------------

// The largest thumbnail kept in the thumbs table; the player's own cover has a
// table of its own (see the player's cover below).
//
// The album carousel sets the ceiling: it decodes at 210, and a carousel that
// re-decoded every cover on every visit would be the one page that never got
// cheaper the second time. An entry at that size is worth keeping for the few
// hundred albums a card holds, but not for anything larger.
#define THUMB_WAV_EPOCH "|w2"

// A cached "no artwork here" is a row with no width, and its height carries
// the epoch of the readers that gave that answer. A row from another epoch is
// a miss: raising the epoch has every file without artwork asked again, while
// every cached picture stays as it is.
#define THUMB_NONE_EPOCH 3

static sqlite3 *thumb_db;
// The thumbnail worker writes while the GUI thread may be reading, and a card
// change closes and reopens the database under both: one connection, guarded by
// this lock.
static pthread_mutex_t thumb_db_lock = PTHREAD_MUTEX_INITIALIZER;

// Where the open cache came from, and which file it was, so that a cache
// deleted from under it is noticed (see cover_cache_reopen_if_replaced).
static char thumb_db_base[512];
static char thumb_db_path[512];
static file_identity_t thumb_db_identity;

// Everything the player keeps beside the user's music lives under one hidden
// directory, so a card ends up with a single .local folder rather than one dot
// entry per feature.
#define THUMB_DB_SUBPATH ".local/thumbnails"

// An earlier release kept the cache as a directory at the path the database now
// wants, so on first open it is emptied and removed. Everything inside it was
// written by this player (16 hex-digit names), and the content is rebuilt in the
// database on the first pass over the lists.
static void thumb_wipe_old_dir(const char *dir) {
	DIR *d = opendir(dir);
	if (!d) {
		return;
	}
	struct dirent *e;
	char victim[600];
	while ((e = readdir(d)) != NULL) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
			continue;
		}
		if (snprintf(victim, sizeof(victim), "%s/%s", dir, e->d_name) < (int)sizeof(victim)) {
			unlink(victim);
		}
	}
	closedir(d);
	rmdir(dir);
	printf("cover: old folder cache removed (%s)\n", dir);
}

// Adds `column` to cover_colours when a database from before it existed is
// opened: existing rows read back with the column's default (0 = no accent
// worked out yet), so nothing already cached is lost or misread.
static void cover_colours_add_column(sqlite3 *db, const char *column) {
	bool have = false;
	sqlite3_stmt *stmt = NULL;
	if (sqlite3_prepare_v2(db, "PRAGMA table_info(cover_colours)", -1, &stmt, NULL) == SQLITE_OK) {
		while (sqlite3_step(stmt) == SQLITE_ROW) {
			const unsigned char *name = sqlite3_column_text(stmt, 1);
			if (name && strcmp((const char *)name, column) == 0) {
				have = true;
				break;
			}
		}
		sqlite3_finalize(stmt);
	}
	if (have) {
		return;
	}
	char sql[128];
	snprintf(sql, sizeof(sql), "ALTER TABLE cover_colours ADD COLUMN %s INTEGER NOT NULL DEFAULT 0", column);
	char *err = NULL;
	if (sqlite3_exec(db, sql, NULL, NULL, &err) != SQLITE_OK) {
		fprintf(stderr, "cover: cover_colours.%s: %s\n", column, err ? err : "?");
		sqlite3_free(err);
	}
}

// Schema plus pragma. synchronous=OFF because this is only a cache: an entry
// lost to a card pulled mid-write recomputes itself, and every fsync saved is
// smoother scrolling.
static bool thumb_db_prepare_schema(sqlite3 *db) {
	char *err = NULL;
	if (sqlite3_exec(db,
					 "PRAGMA synchronous=OFF;"
					 // SQLite's own default is 2 MB of page cache per
					 // connection, which browsing one big folder fills and
					 // keeps filled for the rest of the session. Every other
					 // database in the player (library, audiobooks,
					 // subscriptions, radio) asks for 64 to 256 kB.
					 "PRAGMA cache_size=-256;"
					 "CREATE TABLE IF NOT EXISTS thumbs("
					 " key TEXT PRIMARY KEY,"
					 " w INTEGER NOT NULL,"
					 " h INTEGER NOT NULL,"
					 " pixels BLOB);"
					 // The EPUB shelf's covers, with the title read from the
					 // same opening of the book (see cover_book_cached).
					 "CREATE TABLE IF NOT EXISTS books("
					 " key TEXT PRIMARY KEY,"
					 " title TEXT,"
					 " w INTEGER NOT NULL,"
					 " h INTEGER NOT NULL,"
					 " pixels BLOB);"
					 // The player's cover, one row per picture and size, and
					 // the picture of each track that carries its own (see
					 // the player's cover below).
					 "CREATE TABLE IF NOT EXISTS player_covers("
					 " key TEXT PRIMARY KEY,"
					 " w INTEGER NOT NULL,"
					 " h INTEGER NOT NULL,"
					 " used INTEGER NOT NULL,"
					 " pixels BLOB NOT NULL);"
					 "CREATE INDEX IF NOT EXISTS player_covers_used ON player_covers(used);"
					 "CREATE TABLE IF NOT EXISTS player_cover_ids("
					 " key TEXT PRIMARY KEY,"
					 " id TEXT NOT NULL);"
					 // The colour of each of those pictures, so the pages
					 // that wear it do not work it out again (see the
					 // picture's colour below).
					 "CREATE TABLE IF NOT EXISTS cover_colours("
					 " key TEXT PRIMARY KEY,"
					 " tone INTEGER NOT NULL,"
					 " luma INTEGER NOT NULL,"
					 " light INTEGER NOT NULL,"
					 " accent INTEGER NOT NULL DEFAULT 0,"
					 " has_accent INTEGER NOT NULL DEFAULT 0)",
					 NULL, NULL, &err) == SQLITE_OK) {
		cover_colours_add_column(db, "accent");
		cover_colours_add_column(db, "has_accent");
		return true;
	}
	fprintf(stderr, "cover: thumbnails db refused: %s\n", err ? err : "?");
	sqlite3_free(err);
	return false;
}

// Opens or creates <base>/.local/thumbnails and adopts it. Call with the lock
// already held.
static bool try_cache_db(const char *base) {
	char parent[512];
	char path[512];

	// A base path long enough to overflow these would leave a truncated name,
	// which is worse than simply having no cache.
	if (snprintf(parent, sizeof(parent), "%s/.local", base) >= (int)sizeof(parent)) {
		return false;
	}
	mkdir(parent, 0755);

	if (snprintf(path, sizeof(path), "%s/%s", base, THUMB_DB_SUBPATH) >= (int)sizeof(path)) {
		return false;
	}

	// The old cache directory occupies the same name as the database file, so
	// clear it out of the way first.
	struct stat st;
	if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
		thumb_wipe_old_dir(path);
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
			return false; // it would not go away, so no cache here
		}
	}

	sqlite3 *db = NULL;
	if (sqlite3_open(path, &db) != SQLITE_OK) {
		fprintf(stderr, "cover: cannot open %s: %s\n", path, db ? sqlite3_errmsg(db) : "?");
		sqlite3_close(db);
		return false;
	}

	if (!thumb_db_prepare_schema(db)) {
		// A corrupt database, typically a card pulled mid-write, does not heal:
		// delete the file and start clean, since it is only a cache.
		sqlite3_close(db);
		unlink(path);
		db = NULL;
		if (sqlite3_open(path, &db) != SQLITE_OK || !thumb_db_prepare_schema(db)) {
			sqlite3_close(db);
			return false;
		}
	}

	thumb_db = db;
	snprintf(thumb_db_base, sizeof(thumb_db_base), "%s", base);
	snprintf(thumb_db_path, sizeof(thumb_db_path), "%s", path);
	file_identity_read(path, &thumb_db_identity);
	printf("cover: thumbnail cache in %s\n", path);
	return true;
}

void cover_cache_reopen_if_replaced(void) {
	pthread_mutex_lock(&thumb_db_lock);
	if (thumb_db && thumb_db_path[0] && file_identity_changed(thumb_db_path, &thumb_db_identity)) {
		printf("cover: %s was deleted or replaced; opening it again\n", thumb_db_path);
		sqlite3_close(thumb_db);
		thumb_db = NULL;
		char base[sizeof(thumb_db_base)];
		snprintf(base, sizeof(base), "%s", thumb_db_base);
		if (!try_cache_db(base) && !try_cache_db("/tmp")) {
			printf("cover: thumbnail cache disabled\n");
		}
	}
	pthread_mutex_unlock(&thumb_db_lock);
}

void cover_set_cache_dir(const char *sd_root) {
	pthread_mutex_lock(&thumb_db_lock);

	if (thumb_db) {
		sqlite3_close(thumb_db);
		thumb_db = NULL;
	}

	bool ok = sd_root && sd_root[0] && try_cache_db(sd_root);
	if (!ok) {
		// The card may be missing or read-only; a tmpfs cache still saves the
		// rescan cost within a single run.
		ok = try_cache_db("/tmp");
	}

	pthread_mutex_unlock(&thumb_db_lock);

	if (!ok) {
		printf("cover: thumbnail cache disabled\n");
	}
	fprintf(stderr, "cover: %zu KB free, decode budget %zu KB\n", read_mem_available() / 1024,
			decode_budget_bytes() / 1024);
}

void cover_cache_root(char *out, size_t out_size) {
	if (!out || out_size == 0) {
		return;
	}
	pthread_mutex_lock(&thumb_db_lock);
	snprintf(out, out_size, "%s", thumb_db_base);
	pthread_mutex_unlock(&thumb_db_lock);
}

// FNV-1a. The cache key has to change when the source does, so the file's size
// and timestamp go into it: replacing a cover.jpg invalidates the thumbnail
// without anybody having to clear the cache.
static uint64_t stamp_fnv(uint64_t h, const char *text, size_t len) {
	for (size_t i = 0; i < len; i++) {
		h ^= (uint8_t)text[i];
		h *= 1099511628211ULL;
	}
	return h;
}

uint64_t cover_art_stamp(const char *path) {
	uint64_t h = 1469598103934665603ULL;
	if (!path || !path[0]) {
		return h;
	}
	struct stat st;
	if (stat(path, &st) == 0) {
		char buf[96];
		int n = snprintf(buf, sizeof(buf), "%lld|%lld", (long long)st.st_mtime, (long long)st.st_size);
		h = stamp_fnv(h, buf, (size_t)n);
	}
	char dir[512];
	snprintf(dir, sizeof(dir), "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) {
		if (slash == dir) {
			slash[1] = '\0';
		} else {
			*slash = '\0';
		}
	} else {
		snprintf(dir, sizeof(dir), ".");
	}
	static const char *const stems[] = {"cover", "folder", "front"};
	static const char *const exts[] = {".jpg", ".jpeg", ".png"};
	for (size_t i = 0; i < sizeof(stems) / sizeof(stems[0]); i++) {
		for (size_t k = 0; k < sizeof(exts) / sizeof(exts[0]); k++) {
			char file[640];
			snprintf(file, sizeof(file), "%s/%s%s", dir, stems[i], exts[k]);
			if (stat(file, &st) == 0) {
				char buf[160];
				int n = snprintf(buf, sizeof(buf), "|%s%s|%lld|%lld", stems[i], exts[k], (long long)st.st_mtime,
								 (long long)st.st_size);
				h = stamp_fnv(h, buf, (size_t)n);
			}
		}
	}
	if (stat(dir, &st) == 0) {
		char buf[64];
		int n = snprintf(buf, sizeof(buf), "|d%lld", (long long)st.st_mtime);
		h = stamp_fnv(h, buf, (size_t)n);
	}
	return h;
}

static uint64_t thumb_hash_stat(const char *path, int box, bool is_dir, const struct stat *st, bool have_st) {
	uint64_t h = 1469598103934665603ULL;

	// THUMB_WAV_EPOCH goes into the key of every folder and every .wav: both
	// were once answered "no artwork" for a WAV that has it in its ID3 chunk,
	// and that answer is on disk under keys nothing else would change.
	const char *epoch = (is_dir || has_extension(path, ".wav")) ? THUMB_WAV_EPOCH : "";

	char material[700];
	if (have_st) {
		snprintf(material, sizeof(material), "%s|%d|%c|%lld|%lld%s", path, box, is_dir ? 'd' : 'f',
				 (long long)st->st_mtime, (long long)st->st_size, epoch);
	} else {
		snprintf(material, sizeof(material), "%s|%d|%c|?%s", path, box, is_dir ? 'd' : 'f', epoch);
	}

	for (const char *p = material; *p; p++) {
		h ^= (uint8_t)*p;
		h *= 1099511628211ULL;
	}
	return h;
}

static void thumb_key_stat(char *out, size_t out_size, const char *path, int box, bool is_dir,
						   const struct stat *st, bool have_st) {
	snprintf(out, out_size, "%016llx",
			 (unsigned long long)thumb_hash_stat(path, box, is_dir, st, have_st));
}

// Builds the cache key. False means this size is not worth caching. Whether the
// database is open at all is decided under the lock, in load and store.
static bool thumb_key(char *out, size_t out_size, const char *path, int box, bool is_dir) {
	if (box > THUMB_DISK_MAX_SIZE) {
		return false;
	}
	struct stat st;
	bool have_st = stat(path, &st) == 0;
	thumb_key_stat(out, out_size, path, box, is_dir, &st, have_st);
	return true;
}

// The RGB565 pixels in column `col` of the current row as an image of `w` x `h`.
// False for a blob whose size does not match its dimensions -- an interrupted
// write, which counts as a miss: the picture is decoded again and the row
// overwritten.
static bool image_from_column(sqlite3_stmt *stmt, int col, int w, int h, cover_image_t *out) {
	if (w <= 0 || h <= 0 || w > 0xFFFF || h > 0xFFFF) {
		return false;
	}
	size_t bytes = (size_t)w * h * 2;
	const void *blob = sqlite3_column_blob(stmt, col);
	if (!blob || (size_t)sqlite3_column_bytes(stmt, col) != bytes) {
		return false;
	}
	uint8_t *pixels = malloc(bytes);
	if (!pixels) {
		return false;
	}
	memcpy(pixels, blob, bytes);
	memset(out, 0, sizeof(*out));
	out->pixels = pixels;
	out->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	out->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
	out->dsc.header.w = (uint32_t)w;
	out->dsc.header.h = (uint32_t)h;
	out->dsc.header.stride = (uint32_t)w * 2;
	out->dsc.data_size = (uint32_t)bytes;
	out->dsc.data = pixels;
	return true;
}

// Reads a cached thumbnail. Returns false on a miss; on a hit, has_image tells
// whether there was artwork at all.
static bool thumb_db_load(const char *key, cover_image_t *out, bool *has_image) {
	bool hit = false;

	pthread_mutex_lock(&thumb_db_lock);
	if (!thumb_db) {
		pthread_mutex_unlock(&thumb_db_lock);
		return false;
	}

	sqlite3_stmt *stmt = NULL;
	if (sqlite3_prepare_v2(thumb_db, "SELECT w, h, pixels FROM thumbs WHERE key = ?1", -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		if (sqlite3_step(stmt) == SQLITE_ROW) {
			int w = sqlite3_column_int(stmt, 0);
			int h = sqlite3_column_int(stmt, 1);

			if (w == 0) {
				if (h == THUMB_NONE_EPOCH) {
					*has_image = false; // cached "no artwork here"
					hit = true;
				}
			} else if (image_from_column(stmt, 2, w, h, out)) {
				*has_image = true;
				hit = true;
			}
		}
		sqlite3_finalize(stmt);
	}

	pthread_mutex_unlock(&thumb_db_lock);
	return hit;
}

// A single write, made atomic by SQLite: no more .tmp file and rename, since
// the database journal does the same job.
static void thumb_db_store(const char *key, const cover_image_t *img, bool has_image) {
	pthread_mutex_lock(&thumb_db_lock);
	if (!thumb_db) {
		pthread_mutex_unlock(&thumb_db_lock);
		return;
	}

	sqlite3_stmt *stmt = NULL;
	if (sqlite3_prepare_v2(thumb_db, "INSERT OR REPLACE INTO thumbs(key, w, h, pixels) VALUES(?1, ?2, ?3, ?4)", -1,
						   &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		if (has_image && img->pixels) {
			int w = (int)img->dsc.header.w;
			int h = (int)img->dsc.header.h;
			sqlite3_bind_int(stmt, 2, w);
			sqlite3_bind_int(stmt, 3, h);
			sqlite3_bind_blob(stmt, 4, img->pixels, (int)((size_t)w * h * 2), SQLITE_STATIC);
		} else {
			sqlite3_bind_int(stmt, 2, 0);
			sqlite3_bind_int(stmt, 3, THUMB_NONE_EPOCH);
			sqlite3_bind_null(stmt, 4);
		}
		sqlite3_step(stmt); // a failure here only costs a future re-decode
		sqlite3_finalize(stmt);
	}

	pthread_mutex_unlock(&thumb_db_lock);
}

// ---------------------------------------------------------------------------
// browser thumbnails
// ---------------------------------------------------------------------------

// A key for a picture rather than a file: the bytes' id (bytes_id) and the box.
// The two kinds never meet: a file's key is sixteen hex digits, and this one
// starts with a letter that is not one.
static void thumb_picture_key(char *out, size_t out_size, uint64_t id, int box) { snprintf(out, out_size, "p%016llx|%d", (unsigned long long)id, box); }

// The same picture already made at a larger size -- for Cover Flow, say --
// shrunk to `size`. The smallest one that is still big enough is taken. A few
// milliseconds against a decode, which for a large progressive JPEG is over a
// second on this processor.
static bool thumb_shrink_cached(uint64_t id, int size, cover_image_t *out) {
	char from[40], to[40];
	snprintf(from, sizeof(from), "p%016llx|", (unsigned long long)id);
	snprintf(to, sizeof(to), "p%016llx}", (unsigned long long)id);

	cover_image_t big;
	memset(&big, 0, sizeof(big));
	bool found = false;
	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db && sqlite3_prepare_v2(thumb_db,
									   "SELECT w, h, pixels FROM thumbs WHERE key >= ?1 AND key < ?2 AND w > 0"
									   " AND (w >= ?3 OR h >= ?3) ORDER BY w * h LIMIT 1",
									   -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, from, -1, SQLITE_STATIC);
		sqlite3_bind_text(stmt, 2, to, -1, SQLITE_STATIC);
		sqlite3_bind_int(stmt, 3, size);
		if (sqlite3_step(stmt) == SQLITE_ROW) {
			found = image_from_column(stmt, 2, sqlite3_column_int(stmt, 0), sqlite3_column_int(stmt, 1), &big);
		}
		sqlite3_finalize(stmt);
	}
	pthread_mutex_unlock(&thumb_db_lock);
	if (!found) {
		return false;
	}

	raw_image_t raw;
	bool ok = raw_from_cover(&big, &raw) && make_scaled(&raw, size, size, COVER_FIT_CONTAIN, out);
	raw_free(&raw);
	cover_free(&big);
	return ok;
}

static bool thumb_id_get(const char *path, uint64_t *id);
static void thumb_id_store(const char *path, uint64_t id);

// A picture at `size` from the shared picture cache: an exact cached size, or
// the smallest cached larger one shrunk to it. `store` keeps a shrunk copy
// under its own key so the next track asking for the same size reads it
// directly.
static bool thumb_picture_get(uint64_t id, int size, cover_image_t *out, bool store) {
	char key[40];
	thumb_picture_key(key, sizeof(key), id, size);
	bool has_image = false;
	if (thumb_db_load(key, out, &has_image)) {
		return has_image;
	}
	if (!thumb_shrink_cached(id, size, out)) {
		return false;
	}
	if (store) {
		thumb_db_store(key, out, true);
	}
	return true;
}

typedef struct {
	int box;
	uint64_t id;
	char key[40]; // empty when the bytes last looked up have no id
} thumb_picture_t;

static bool thumb_picture_lookup(void *ctx, const albumart_t *art, cover_image_t *outs) {
	thumb_picture_t *pic = ctx;
	pic->id = 0;
	pic->key[0] = '\0';
	if (!art->size) {
		return false;
	}
	uint64_t id = bytes_id(art->data, art->size);
	// Asked after the hash, not before: a card pulled during it leaves an id
	// computed over zeroed pages, which names nothing.
	if (albumart_faulted(art)) {
		return false;
	}
	pic->id = id;
	thumb_picture_key(pic->key, sizeof(pic->key), id, pic->box);
	return thumb_picture_get(id, pic->box, outs, true);
}

static void thumb_picture_store(void *ctx, const cover_image_t *outs) {
	thumb_picture_t *pic = ctx;
	if (pic->key[0]) {
		thumb_db_store(pic->key, outs, true);
	}
}

// A track's thumbnail, decoded at most once per picture.
//
// The file keys are per path, so the dozen tracks of an album that all carry
// the same embedded cover would otherwise be a dozen decodes the first time
// the album is opened -- seconds each for a large progressive JPEG, which
// TJpgDec cannot scale and stb_image decodes whole. So each candidate's bytes
// are identified before they are decoded, and a thumbnail already made from
// the same picture at the same size is taken instead. A picture key is only
// written for the bytes an image was actually built from, so the answer is
// the one the decode would have given.
static cover_build_t thumb_build_track(const char *path, int size, cover_image_t *out) {
	image_request_t req = {.w = size, .h = size, .fit = COVER_FIT_CONTAIN, .backdrop = false};
	if (size > THUMB_DISK_MAX_SIZE) {
		return build_from_sources(path, false, &req, 1, out);
	}
	thumb_picture_t pic = {.box = size};
	cover_source_hook_t hook = {.lookup = thumb_picture_lookup, .store = thumb_picture_store, .ctx = &pic};
	cover_build_t built = build_from_sources_at(path, false, &req, 1, out, NULL, &hook);
	if (built == COVER_BUILD_OK && pic.id) {
		thumb_id_store(path, pic.id);
	}
	return built;
}

static cover_build_t thumb_load_uncached(const char *path, bool is_dir, int size, cover_image_t *out) {
	if (!is_dir) {
		return thumb_build_track(path, size, out);
	}
	image_request_t req = {.w = size, .h = size, .fit = COVER_FIT_CONTAIN, .backdrop = false};
	return build_from_sources(path, is_dir, &req, 1, out);
}

// One SQLite lookup for a preview: the exact cached size first, then the
// shared warm sizes (Sleeves/Cover Flow keep 164 px) before the tiny ones.
static bool thumb_db_load_sizes(const char *path, const int *sizes, int count, cover_image_t *out) {
	char keys[8][32];
	int n = 0;
	struct stat st;
	bool have_st = stat(path, &st) == 0;
	for (int i = 0; i < count && n < 8; i++) {
		if (sizes[i] <= 0 || sizes[i] > THUMB_DISK_MAX_SIZE) {
			continue;
		}
		char key[32];
		thumb_key_stat(key, sizeof(key), path, sizes[i], false, &st, have_st);
		bool dup = false;
		for (int j = 0; j < n; j++) {
			if (strcmp(keys[j], key) == 0) {
				dup = true;
				break;
			}
		}
		if (!dup) {
			snprintf(keys[n], sizeof(keys[n]), "%s", key);
			n++;
		}
	}
	if (n == 0) {
		return false;
	}
	char sql[512];
	int used = snprintf(sql, sizeof(sql), "SELECT w, h, pixels FROM thumbs WHERE w > 0 AND key IN (");
	for (int i = 0; i < n && used < (int)sizeof(sql) - 128; i++) {
		used += snprintf(sql + used, sizeof(sql) - (size_t)used, "%s?%d", i ? "," : "", i + 1);
	}
	used += snprintf(sql + used, sizeof(sql) - (size_t)used, ") ORDER BY CASE key");
	for (int i = 0; i < n && used < (int)sizeof(sql) - 48; i++) {
		used += snprintf(sql + used, sizeof(sql) - (size_t)used, " WHEN ?%d THEN %d", i + 1, i);
	}
	snprintf(sql + used, sizeof(sql) - (size_t)used, " END LIMIT 1");

	bool found = false;
	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db && sqlite3_prepare_v2(thumb_db, sql, -1, &stmt, NULL) == SQLITE_OK) {
		for (int i = 0; i < n; i++) {
			sqlite3_bind_text(stmt, i + 1, keys[i], -1, SQLITE_STATIC);
		}
		if (sqlite3_step(stmt) == SQLITE_ROW) {
			found = image_from_column(stmt, 2, sqlite3_column_int(stmt, 0), sqlite3_column_int(stmt, 1), out);
		}
		sqlite3_finalize(stmt);
	}
	pthread_mutex_unlock(&thumb_db_lock);
	return found;
}

bool cover_thumb_cached(const char *path, int size, cover_image_t *out) {
	memset(out, 0, sizeof(*out));

	char key[32];
	if (!thumb_key(key, sizeof(key), path, size, false)) {
		return false;
	}

	bool has_image = false;
	if (thumb_db_load(key, out, &has_image)) {
		return has_image;
	}
	return false;
}

bool cover_thumb_preview(const char *path, int size, cover_image_t *out) {
	memset(out, 0, sizeof(*out));
	if (!path || !path[0] || size <= 0) {
		return false;
	}
	// The exact size first, then the shared warm sizes Sleeves/Cover Flow keep
	// (164 px), before the tiny ones. All candidates are one SQLite lookup so
	// a fast-scrolling row does not cost one query per candidate size.
	int sizes[8];
	int n = 0;
	sizes[n++] = size;
	static const int candidates[] = {164, 210, 256, 64, 134, 72};
	for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]) && n < 8; i++) {
		if (candidates[i] != size) {
			sizes[n++] = candidates[i];
		}
	}
	cover_image_t found;
	memset(&found, 0, sizeof(found));
	if (thumb_db_load_sizes(path, sizes, n, &found)) {
		if ((int)found.dsc.header.w == size && (int)found.dsc.header.h == size) {
			*out = found;
			out->dsc.data = out->pixels;
			return true;
		}
		bool ok = cover_scaled_copy(&found, size, out);
		cover_free(&found);
		if (ok) {
			return true;
		}
	}
	// A path already tied to a shared picture (Sleeves warmed one track of the
	// album) can show that picture without opening the file again.
	uint64_t id = 0;
	if (thumb_id_get(path, &id) && thumb_picture_get(id, size, out, false)) {
		return true;
	}
	return false;
}

// Worker-thread preview: when no per-path thumbnail exists, identify the
// file's picture without decoding it and take the shared cached size. This is
// what lets a fast-scrolling track list reuse Sleeves' 164 px cache.
bool cover_thumb_preview_source(const char *path, int size, cover_image_t *out) {
	memset(out, 0, sizeof(*out));
	if (!path || !path[0] || size <= 0 || size > THUMB_DISK_MAX_SIZE) {
		return false;
	}
	if (cover_thumb_preview(path, size, out)) {
		return true;
	}
	int index = -1;
	uint64_t id = source_id_uncached(path, &index);
	if (!id) {
		return false;
	}
	thumb_id_store(path, id);
	return thumb_picture_get(id, size, out, true);
}

// Rebuilds a thumbnail even when its cached key is still there (a folder cover
// changed beside a track whose own size and time did not). Used by the Sleeves
// packer when the artwork stamp changed.
bool cover_thumb_refresh(const char *path, bool is_dir, int size, cover_image_t *out) {
	memset(out, 0, sizeof(*out));
	if (!path || !path[0] || size <= 0) {
		return false;
	}
	char key[32];
	bool cacheable = thumb_key(key, sizeof(key), path, size, is_dir);
	cover_build_t built = thumb_load_uncached(path, is_dir, size, out);
	if (cacheable && built != COVER_BUILD_FAILED) {
		thumb_db_store(key, out, built == COVER_BUILD_OK);
	}
	return built == COVER_BUILD_OK;
}

bool cover_thumb_load(const char *path, bool is_dir, int size, cover_image_t *out) {
	memset(out, 0, sizeof(*out));

	// A track answers for itself: its embedded art, or a cover file next to it.
	// Asking the folder first -- the "an album shares one picture" shortcut --
	// breaks as soon as a folder holds tracks from different albums, since every
	// row below the first would show the first track's cover. The per-file disk
	// cache keeps the cost at one decode per file, ever, and tracks that carry
	// the same picture share one decode (thumb_build_track).

	char key[32];
	bool cacheable = thumb_key(key, sizeof(key), path, size, is_dir);

	// Disk first: a hit costs one small read instead of a decode, which is what
	// makes scrolling back over a folder cost nothing.
	if (cacheable) {
		bool has_image = false;
		if (thumb_db_load(key, out, &has_image)) {
			return has_image;
		}
	}
	// Another track of the same album may already have made this picture at a
	// known id: read/shrink that instead of opening the file again.
	if (!is_dir) {
		uint64_t id = 0;
		if (thumb_id_get(path, &id) && thumb_picture_get(id, size, out, true)) {
			if (cacheable) {
				thumb_db_store(key, out, true);
			}
			return true;
		}
	}

	cover_build_t built = thumb_load_uncached(path, is_dir, size, out);

	// "There is no artwork here" is worth storing too: a folder without any is
	// otherwise rescanned from scratch every time it scrolls past.
	//
	// A refused or failed decode is not stored. The decode budget is a quarter
	// of the memory free at that instant, so the same file can be refused now
	// and decode fine a minute later -- and the key is built from the file's own
	// size and mtime, so nothing would ever invalidate the entry. Storing a
	// failure would leave that track without a cover for good.
	if (cacheable && built != COVER_BUILD_FAILED) {
		thumb_db_store(key, out, built == COVER_BUILD_OK);
	}

	return built == COVER_BUILD_OK;
}

// ---------------------------------------------------------------------------
// background warm-up
// ---------------------------------------------------------------------------

// One source decode makes every missing size at once, so the background walk
// does not decode the same album once per list/grid size. The picture keys
// still let an already-made size be shared with any other track carrying the
// same bytes.
typedef struct {
	const int *sizes;
	int count;
	char file_keys[8][32];
	bool file_keyed[8];
	uint64_t id;
	bool have_id;
} warm_ctx_t;

static bool warm_lookup(void *ctx, const albumart_t *art, cover_image_t *outs) {
	warm_ctx_t *w = ctx;
	if (!art->size) {
		return false;
	}
	uint64_t id = bytes_id(art->data, art->size);
	if (albumart_faulted(art)) {
		return false;
	}
	w->id = id;
	w->have_id = true;
	for (int i = 0; i < w->count; i++) {
		if (!thumb_picture_get(id, w->sizes[i], &outs[i], true)) {
			for (int j = 0; j < i; j++) {
				cover_free(&outs[j]);
			}
			return false;
		}
	}
	for (int i = 0; i < w->count; i++) {
		if (w->file_keyed[i]) {
			thumb_db_store(w->file_keys[i], &outs[i], true);
		}
	}
	return true;
}

static void warm_store(void *ctx, const cover_image_t *outs) {
	warm_ctx_t *w = ctx;
	for (int i = 0; i < w->count; i++) {
		if (!outs[i].pixels) {
			continue;
		}
		// The picture key is shared by every track carrying the same bytes,
		// so a later request at another size can derive from this one without
		// decoding the source again. The file key is what cover_thumb_load()
		// asks for first.
		if (w->have_id) {
			char pkey[40];
			thumb_picture_key(pkey, sizeof(pkey), w->id, w->sizes[i]);
			thumb_db_store(pkey, &outs[i], true);
		}
		if (w->file_keyed[i]) {
			thumb_db_store(w->file_keys[i], &outs[i], true);
		}
	}
}

static bool cover_thumb_warm_common(const char *path, const int *sizes, int count, int out_size,
									cover_image_t *out) {
	if (out) {
		memset(out, 0, sizeof(*out));
	}
	if (!path || !path[0] || !sizes || count <= 0) {
		return false;
	}
	if (count > 8) {
		count = 8;
	}
	int missing[8];
	int n = 0;
	warm_ctx_t w;
	memset(&w, 0, sizeof(w));
	w.sizes = missing;
	for (int i = 0; i < count; i++) {
		int size = sizes[i];
		if (size <= 0 || size > THUMB_DISK_MAX_SIZE) {
			continue;
		}
		char key[32];
		if (!thumb_key(key, sizeof(key), path, size, false)) {
			continue;
		}
		cover_image_t cached;
		memset(&cached, 0, sizeof(cached));
		bool has_image = false;
		if (thumb_db_load(key, &cached, &has_image)) {
			if (has_image) {
				cover_free(&cached);
			}
			continue; // already answered, picture or no-artwork
		}
		missing[n] = size;
		snprintf(w.file_keys[n], sizeof(w.file_keys[n]), "%s", key);
		w.file_keyed[n] = true;
		n++;
	}
	if (n == 0) {
		if (out && out_size > 0) {
			return cover_thumb_cached(path, out_size, out);
		}
		return true;
	}
	w.count = n;
	image_request_t reqs[8];
	cover_image_t outs[8];
	memset(outs, 0, sizeof(outs));
	for (int i = 0; i < n; i++) {
		reqs[i] = (image_request_t){.w = missing[i], .h = missing[i], .fit = COVER_FIT_CONTAIN, .backdrop = false};
	}
	cover_source_hook_t hook = {.lookup = warm_lookup, .store = warm_store, .ctx = &w};
	cover_build_t built = build_from_sources_at(path, false, reqs, n, outs, NULL, &hook);
	if (built == COVER_BUILD_OK && w.have_id) {
		thumb_id_store(path, w.id);
	}
	if (built == COVER_BUILD_NONE) {
		for (int i = 0; i < n; i++) {
			if (w.file_keyed[i]) {
				thumb_db_store(w.file_keys[i], NULL, false);
			}
		}
	}
	bool got_out = false;
	if (built == COVER_BUILD_OK && out && out_size > 0) {
		for (int i = 0; i < n; i++) {
			if (missing[i] == out_size && outs[i].pixels) {
				*out = outs[i];
				memset(&outs[i], 0, sizeof(outs[i]));
				got_out = true;
				break;
			}
		}
	}
	for (int i = 0; i < n; i++) {
		cover_free(&outs[i]);
	}
	if (built == COVER_BUILD_OK && out && out_size > 0 && !got_out) {
		cover_thumb_cached(path, out_size, out);
	}
	return built == COVER_BUILD_OK;
}

bool cover_thumb_warm(const char *path, const int *sizes, int count) {
	return cover_thumb_warm_common(path, sizes, count, 0, NULL);
}

bool cover_thumb_warm_cover(const char *path, const int *sizes, int count, int out_size, cover_image_t *out) {
	return cover_thumb_warm_common(path, sizes, count, out_size, out);
}

bool cover_load_player_preview(const char *path, int size, cover_image_t *out) {
	memset(out, 0, sizeof(*out));
	if (!path || !path[0] || size <= 0) {
		return false;
	}
	static const int candidates[] = {210, 164, 256, 72, 192, 152, 134, 112, 96, 64, 60, 56};
	for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
		cover_image_t small;
		if (!cover_thumb_cached(path, candidates[i], &small)) {
			continue;
		}
		if ((int)small.dsc.header.w == size && (int)small.dsc.header.h == size) {
			*out = small;
			return true;
		}
		bool ok = cover_scaled_copy(&small, size, out);
		cover_free(&small);
		if (ok) {
			return true;
		}
	}
	return false;
}

// ---------------------------------------------------------------------------
// book covers
// ---------------------------------------------------------------------------

// The largest box a book cover is kept for: the shelf's tiles on either panel
// are well inside it, and a page asking for something bigger decodes it.
#define BOOK_DISK_MAX_W 512
#define BOOK_DISK_MAX_H 768

// A book without a cover is a row with no width, its height this epoch; one
// from another epoch is a miss.
#define BOOK_NONE_EPOCH 1

// FNV-1a over the book's path, size and modification time and the box: a book
// replaced or rewritten is a new key, and the old row is simply never asked for.
static bool book_key(char *out, size_t out_size, const char *path, int box_w, int box_h) {
	if (!path || box_w <= 0 || box_h <= 0 || box_w > BOOK_DISK_MAX_W || box_h > BOOK_DISK_MAX_H) {
		return false;
	}
	struct stat st;
	if (stat(path, &st) != 0) {
		return false;
	}
	char material[700];
	snprintf(material, sizeof(material), "book|%s|%d|%d|%lld|%lld", path, box_w, box_h, (long long)st.st_mtime,
			 (long long)st.st_size);
	uint64_t h = 1469598103934665603ULL;
	for (const char *p = material; *p; p++) {
		h ^= (uint8_t)*p;
		h *= 1099511628211ULL;
	}
	snprintf(out, out_size, "%016llx", (unsigned long long)h);
	return true;
}

bool cover_book_cached(const char *path, int box_w, int box_h, cover_image_t *out, bool *has_cover, char *title,
					   size_t title_size) {
	memset(out, 0, sizeof(*out));
	*has_cover = false;
	if (title && title_size) {
		title[0] = '\0';
	}
	char key[32];
	if (!book_key(key, sizeof(key), path, box_w, box_h)) {
		return false;
	}

	bool hit = false;
	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db && sqlite3_prepare_v2(thumb_db, "SELECT title, w, h, pixels FROM books WHERE key = ?1", -1, &stmt,
									   NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		if (sqlite3_step(stmt) == SQLITE_ROW) {
			int w = sqlite3_column_int(stmt, 1);
			int h = sqlite3_column_int(stmt, 2);
			if (w == 0) {
				hit = h == BOOK_NONE_EPOCH;
			} else {
				hit = image_from_column(stmt, 3, w, h, out);
				*has_cover = hit;
			}
			const char *text = (const char *)sqlite3_column_text(stmt, 0);
			if (hit && title && title_size && text) {
				snprintf(title, title_size, "%s", text);
			}
		}
		sqlite3_finalize(stmt);
	}
	pthread_mutex_unlock(&thumb_db_lock);
	return hit;
}

void cover_book_store(const char *path, int box_w, int box_h, const cover_image_t *cover, const char *title) {
	char key[32];
	if (!book_key(key, sizeof(key), path, box_w, box_h)) {
		return;
	}
	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db && sqlite3_prepare_v2(thumb_db,
									   "INSERT OR REPLACE INTO books(key, title, w, h, pixels) VALUES(?1, ?2, ?3, ?4, ?5)",
									   -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		sqlite3_bind_text(stmt, 2, title ? title : "", -1, SQLITE_STATIC);
		if (cover && cover->pixels) {
			int w = (int)cover->dsc.header.w;
			int h = (int)cover->dsc.header.h;
			sqlite3_bind_int(stmt, 3, w);
			sqlite3_bind_int(stmt, 4, h);
			sqlite3_bind_blob(stmt, 5, cover->pixels, (int)((size_t)w * h * 2), SQLITE_STATIC);
		} else {
			sqlite3_bind_int(stmt, 3, 0);
			sqlite3_bind_int(stmt, 4, BOOK_NONE_EPOCH);
			sqlite3_bind_null(stmt, 5);
		}
		sqlite3_step(stmt); // a failure here only costs opening the book again
		sqlite3_finalize(stmt);
	}
	pthread_mutex_unlock(&thumb_db_lock);
}

// ---------------------------------------------------------------------------
// the player's cover
//
// The finished cover is kept in player_covers under cover_source_id() and its
// size. The id is a hash of the picture's bytes, so the tracks of a record
// that carry the same picture share one row, and tracks that carry different
// pictures get one row each. player_cover_ids keeps the id of each track whose
// picture is embedded, keyed by the file's path, size and mtime, so a track
// already seen is matched without reading its picture. A picture from a cover
// file beside the track is hashed every time: replacing that file does not
// change the track.
//
// The backdrop is not kept; it is made from the cover (backdrop_from_cover()).
//
// A row holds the cover as a JPEG at quality PLAYER_COVER_QUALITY: some 60 to
// 100 KB at 480x480 against 450 KB as pixels, which is what lets the table
// keep five times as many in the same room. Above 90 the encoder keeps the
// colour at full resolution, so lettering on a sleeve stays clean. Reading one
// back is a small read and a decode at 1:1 -- far less than the poster-sized
// picture in the file it came from. A row written as pixels by an older build
// is still read, and written again as a JPEG.
// ---------------------------------------------------------------------------

// The most recently shown covers are kept, the rest deleted: about 90 MB at
// 480x480.
#define PLAYER_COVER_MAX_ROWS 1000
#define PLAYER_COVER_QUALITY 92
#define PLAYER_ID_MAX_ROWS 20000
#define PLAYER_ID_PRUNE_EVERY 256
// Part of every cover key: raising it makes every stored cover a miss.
#define PLAYER_COVER_EPOCH 1

static uint64_t fnv1a(const char *text) {
	uint64_t h = 1469598103934665603ULL;
	for (const char *p = text; *p; p++) {
		h ^= (uint8_t)*p;
		h *= 1099511628211ULL;
	}
	return h;
}

static bool player_id_key(const char *path, char *out, size_t out_size) {
	struct stat st;
	if (!path || !path[0] || stat(path, &st) != 0) {
		return false;
	}
	char material[700];
	snprintf(material, sizeof(material), "pid|%s|%lld|%lld", path, (long long)st.st_mtime, (long long)st.st_size);
	snprintf(out, out_size, "%016llx", (unsigned long long)fnv1a(material));
	return true;
}

static bool player_id_lookup(const char *key, uint64_t *id) {
	bool hit = false;
	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db &&
		sqlite3_prepare_v2(thumb_db, "SELECT id FROM player_cover_ids WHERE key = ?1", -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		if (sqlite3_step(stmt) == SQLITE_ROW) {
			const char *text = (const char *)sqlite3_column_text(stmt, 0);
			char *end = NULL;
			unsigned long long value = text ? strtoull(text, &end, 16) : 0;
			if (value && end && *end == '\0') {
				*id = (uint64_t)value;
				hit = true;
			}
		}
		sqlite3_finalize(stmt);
	}
	pthread_mutex_unlock(&thumb_db_lock);
	return hit;
}

// Every PLAYER_ID_PRUNE_EVERY stores the table is cut back to its newest
// PLAYER_ID_MAX_ROWS rows. Called with the lock held.
static void player_id_prune(void) {
	static unsigned stores;
	if (++stores % PLAYER_ID_PRUNE_EVERY) {
		return;
	}
	sqlite3_stmt *stmt = NULL;
	if (sqlite3_prepare_v2(thumb_db,
						   "DELETE FROM player_cover_ids WHERE rowid IN"
						   " (SELECT rowid FROM player_cover_ids ORDER BY rowid DESC LIMIT -1 OFFSET ?1)",
						   -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_int(stmt, 1, PLAYER_ID_MAX_ROWS);
		sqlite3_step(stmt);
		sqlite3_finalize(stmt);
	}
}

static void player_id_store(const char *key, uint64_t id) {
	char text[24];
	snprintf(text, sizeof(text), "%016llx", (unsigned long long)id);
	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db && sqlite3_prepare_v2(thumb_db, "INSERT OR REPLACE INTO player_cover_ids(key, id) VALUES(?1, ?2)", -1,
									   &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		sqlite3_bind_text(stmt, 2, text, -1, SQLITE_STATIC);
		sqlite3_step(stmt); // a failure here only costs reading the picture again
		sqlite3_finalize(stmt);
		player_id_prune();
	}
	pthread_mutex_unlock(&thumb_db_lock);
}

// Thumbnail-only path -> picture id cache, separate from the player's table so
// it may hold a folder cover too: a sibling track of the same album finds the
// picture Sleeves/Cover Flow already cached without opening its own file.
static bool thumb_id_key(const char *path, char *out, size_t out_size) {
	struct stat st;
	if (!path || !path[0] || stat(path, &st) != 0) {
		return false;
	}
	char material[700];
	snprintf(material, sizeof(material), "tid|%s|%lld|%lld", path, (long long)st.st_mtime, (long long)st.st_size);
	snprintf(out, out_size, "%016llx", (unsigned long long)fnv1a(material));
	return true;
}

static bool thumb_id_get(const char *path, uint64_t *id) {
	char key[32];
	return thumb_id_key(path, key, sizeof(key)) && player_id_lookup(key, id);
}

static void thumb_id_store(const char *path, uint64_t id) {
	char key[32];
	if (thumb_id_key(path, key, sizeof(key))) {
		player_id_store(key, id);
	}
}

// The id, and the candidate it came from (0 when it was found in the table,
// which only holds embedded pictures).
static uint64_t player_source_id(const char *filepath, int *index) {
	char key[32];
	bool keyed = player_id_key(filepath, key, sizeof(key));
	uint64_t id = 0;
	if (keyed && player_id_lookup(key, &id)) {
		*index = 0;
		return id;
	}
	id = source_id_uncached(filepath, index);
	if (keyed && id && *index == 0) {
		player_id_store(key, id);
	}
	return id;
}

uint64_t cover_source_id(const char *filepath) {
	int index;
	return player_source_id(filepath, &index);
}

bool cover_known_id(const char *filepath, uint64_t *id) {
	char key[32];
	return player_id_key(filepath, key, sizeof(key)) && player_id_lookup(key, id);
}

bool cover_picture_known(const char *filepath) {
	uint64_t id = 0;
	if (!cover_known_id(filepath, &id)) {
		return false;
	}
	// Any size of it: the rows of one picture share the id and then '|', and
	// '}' is the character after '|', so the range is exactly those rows and
	// is answered from the key's index.
	char from[24], to[24];
	snprintf(from, sizeof(from), "%016llx|", (unsigned long long)id);
	snprintf(to, sizeof(to), "%016llx}", (unsigned long long)id);
	bool kept = false;
	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db && sqlite3_prepare_v2(thumb_db, "SELECT 1 FROM player_covers WHERE key >= ?1 AND key < ?2 LIMIT 1", -1,
									   &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, from, -1, SQLITE_STATIC);
		sqlite3_bind_text(stmt, 2, to, -1, SQLITE_STATIC);
		kept = sqlite3_step(stmt) == SQLITE_ROW;
		sqlite3_finalize(stmt);
	}
	pthread_mutex_unlock(&thumb_db_lock);
	return kept;
}

static void player_cover_key(char *out, size_t out_size, uint64_t id, int w, int h) {
	snprintf(out, out_size, "%016llx|%dx%d|%d", (unsigned long long)id, w, h, PLAYER_COVER_EPOCH);
}

// A row's JPEG back as the cover it was made from. Its size has to be the one
// the key says, or the row is not the picture asked for.
static bool image_from_jpeg(const uint8_t *data, size_t size, int w, int h, cover_image_t *out) {
	int dw = 0, dh = 0;
	// The short side is under twice `w`, so TJpgDec decodes at 1:1.
	uint8_t *rgb = jpeg_scaled_decode(data, size, w > h ? w : h, &dw, &dh, NULL, NULL);
	if (!rgb) {
		int comp = 0;
		rgb = stbi_load_from_memory(data, (int)size, &dw, &dh, &comp, 3);
	}
	if (!rgb) {
		return false;
	}
	bool ok = dw == w && dh == h && pack_rgb565(rgb, w, h, out);
	free(rgb);
	return ok;
}

static bool player_cover_load(uint64_t id, int w, int h, cover_image_t *out) {
	memset(out, 0, sizeof(*out));
	if (w <= 0 || h <= 0 || w > 0xFFFF || h > 0xFFFF) {
		return false;
	}
	char key[64];
	player_cover_key(key, sizeof(key), id, w, h);

	// The row is copied out under the lock and decoded after it, so a list
	// asking for its thumbnails is not held up behind a decode.
	uint8_t *blob = NULL;
	size_t blob_len = 0;
	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db && sqlite3_prepare_v2(thumb_db, "SELECT w, h, pixels FROM player_covers WHERE key = ?1", -1, &stmt,
									   NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		if (sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_int(stmt, 0) == w && sqlite3_column_int(stmt, 1) == h) {
			const void *data = sqlite3_column_blob(stmt, 2);
			int len = sqlite3_column_bytes(stmt, 2);
			if (data && len > 0 && (blob = malloc((size_t)len)) != NULL) {
				memcpy(blob, data, (size_t)len);
				blob_len = (size_t)len;
			}
		}
		sqlite3_finalize(stmt);
	}
	if (blob && sqlite3_prepare_v2(thumb_db,
								   "UPDATE player_covers SET used = (SELECT IFNULL(MAX(used), 0) + 1 FROM player_covers)"
								   " WHERE key = ?1",
								   -1, &stmt, NULL) == SQLITE_OK) {
		// Moved to the front of the queue the pruning deletes from.
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		sqlite3_step(stmt);
		sqlite3_finalize(stmt);
	}
	pthread_mutex_unlock(&thumb_db_lock);
	if (!blob) {
		return false;
	}

	bool hit;
	bool legacy = blob_len == (size_t)w * h * 2;
	if (legacy) {
		// Pixels, as an older build wrote them: used as they are, and the row
		// rewritten as a JPEG.
		hit = true;
		memset(out, 0, sizeof(*out));
		out->pixels = blob;
		out->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
		out->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
		out->dsc.header.w = (uint32_t)w;
		out->dsc.header.h = (uint32_t)h;
		out->dsc.header.stride = (uint32_t)w * 2;
		out->dsc.data_size = (uint32_t)blob_len;
		out->dsc.data = blob;
		player_cover_store(id, w, h, out);
	} else {
		hit = blob_len > 2 && blob[0] == 0xFF && blob[1] == 0xD8 && image_from_jpeg(blob, blob_len, w, h, out);
		free(blob);
	}
	return hit;
}

// Whether the cover of picture `id` is kept at w x h, without reading it.
static bool player_cover_kept(uint64_t id, int w, int h) {
	char key[64];
	player_cover_key(key, sizeof(key), id, w, h);
	bool kept = false;
	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db &&
		sqlite3_prepare_v2(thumb_db, "SELECT 1 FROM player_covers WHERE key = ?1", -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		kept = sqlite3_step(stmt) == SQLITE_ROW;
		sqlite3_finalize(stmt);
	}
	pthread_mutex_unlock(&thumb_db_lock);
	return kept;
}

static void player_cover_store(uint64_t id, int w, int h, const cover_image_t *img) {
	if (!img || !img->pixels) {
		return;
	}
	char key[64];
	player_cover_key(key, sizeof(key), id, w, h);
	int iw = (int)img->dsc.header.w;
	int ih = (int)img->dsc.header.h;
	if (iw != w || ih != h) {
		return; // the key would not describe it
	}

	// Encoded before the lock is taken: it is the slow part.
	raw_image_t raw;
	if (!raw_from_cover(img, &raw)) {
		return;
	}
	size_t jpeg_len = 0;
	uint8_t *jpeg = art_encode_jpeg(raw.pixels, raw.w, raw.h, PLAYER_COVER_QUALITY, &jpeg_len);
	raw_free(&raw);
	if (!jpeg) {
		return;
	}

	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db && sqlite3_prepare_v2(thumb_db,
									   "INSERT OR REPLACE INTO player_covers(key, w, h, used, pixels) VALUES(?1, ?2, ?3,"
									   " (SELECT IFNULL(MAX(used), 0) + 1 FROM player_covers), ?4)",
									   -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		sqlite3_bind_int(stmt, 2, iw);
		sqlite3_bind_int(stmt, 3, ih);
		sqlite3_bind_blob(stmt, 4, jpeg, (int)jpeg_len, SQLITE_STATIC);
		sqlite3_step(stmt); // a failure here only costs a future decode
		sqlite3_finalize(stmt);

		// Everything older than the newest PLAYER_COVER_MAX_ROWS goes.
		if (sqlite3_prepare_v2(thumb_db,
							   "DELETE FROM player_covers WHERE used <="
							   " (SELECT used FROM player_covers ORDER BY used DESC LIMIT 1 OFFSET ?1)",
							   -1, &stmt, NULL) == SQLITE_OK) {
			sqlite3_bind_int(stmt, 1, PLAYER_COVER_MAX_ROWS);
			sqlite3_step(stmt);
			sqlite3_finalize(stmt);
		}
	}
	pthread_mutex_unlock(&thumb_db_lock);
	free(jpeg);
}

// ---------------------------------------------------------------------------
// the picture's colour
//
// What the pages that wear a sleeve's colour need from it: the colour an
// album's page is painted in, which the player is tinted with as well
// (cover_page_tone). Working it out is a few passes over the picture, small
// next to decoding it, but not something to repeat on the interface thread
// every time a page opens. It is kept in cover_colours under the picture's id,
// like the picture itself, so it is worked out once per picture, on the loader
// thread, and read back with the picture after that.
//
// The epoch is part of the key: raising it when the way the colour is worked
// out changes makes every stored row a miss.
// ---------------------------------------------------------------------------

// 3: cover_page_accent() now normalises accents with the shared WCAG contrast
// helper (vivid, luminance band 0.20-0.24), so rows from earlier epochs hold
// dark/dull accents and must miss once.
// 4: the accent method is selectable and luminance is normalised to ~0.179
// (maximum mutual contrast), and the method is part of the key below, so a
// row holds the accent of one method only.
// 5: proportions are of the coloured samples, so achromatic sleeves no
// longer miss an accent their coloured detail carries (and vice versa rows
// that held has_accent=false for them must miss once).
// 6: Highlight is the most vivid family (mean saturation, not the summed
// saturation) and Content is share x saturation (not the MCU score), so a
// row from epoch 5 can hold a different family's accent under either.
#define COVER_TONE_EPOCH 6
#define COVER_TONE_MAX_ROWS 20000
#define COVER_TONE_PRUNE_EVERY 256

static void cover_tone_key(char *out, size_t out_size, uint64_t id, cover_accent_method_t method) {
	// The accent method in the key: the stored accent is only valid for the
	// method it was extracted with, so each method keeps its own row (the
	// tone beside it is simply worked out again with it). Taken as a
	// parameter so the stamp beside the row is the snapshot the key used.
	snprintf(out, out_size, "%016llx|%d|%d|%d", (unsigned long long)id, COVER_PAGE_LIGHT_FROM, COVER_TONE_EPOCH,
			 (int)method);
}

// `method` is the caller's snapshot (cover_tone_attach): the cache key read
// here and the accent extracted/stamped there must be the same read of the
// setting, never two that a change on the other thread could split.
static bool cover_tone_load(uint64_t id, cover_image_t *img, cover_accent_method_t method) {
	char key[64];
	cover_tone_key(key, sizeof(key), id, method);
	bool hit = false;
	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db && sqlite3_prepare_v2(thumb_db,
									   "SELECT tone, luma, light, accent, has_accent FROM cover_colours WHERE key = ?1",
									   -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		if (sqlite3_step(stmt) == SQLITE_ROW) {
			img->tone = (uint32_t)sqlite3_column_int64(stmt, 0);
			img->tone_luma = (int16_t)sqlite3_column_int(stmt, 1);
			img->tone_light = sqlite3_column_int(stmt, 2) != 0;
			img->has_tone = true;
			img->accent = (uint32_t)sqlite3_column_int64(stmt, 3);
			img->has_accent = sqlite3_column_int(stmt, 4) != 0;
			img->accent_method = (uint8_t)method; // the key's method, snapshotted above
			hit = true;
		}
		sqlite3_finalize(stmt);
	}
	pthread_mutex_unlock(&thumb_db_lock);
	return hit;
}

static void cover_tone_store(uint64_t id, const cover_image_t *img) {
	static unsigned stores;
	char key[64];
	cover_tone_key(key, sizeof(key), id, (cover_accent_method_t)img->accent_method);
	pthread_mutex_lock(&thumb_db_lock);
	sqlite3_stmt *stmt = NULL;
	if (thumb_db && sqlite3_prepare_v2(thumb_db,
									   "INSERT OR REPLACE INTO cover_colours(key, tone, luma, light, accent, has_accent)"
									   " VALUES(?1, ?2, ?3, ?4, ?5, ?6)",
									   -1, &stmt, NULL) == SQLITE_OK) {
		sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
		sqlite3_bind_int64(stmt, 2, img->tone);
		sqlite3_bind_int(stmt, 3, img->tone_luma);
		sqlite3_bind_int(stmt, 4, img->tone_light ? 1 : 0);
		sqlite3_bind_int64(stmt, 5, img->accent);
		sqlite3_bind_int(stmt, 6, img->has_accent ? 1 : 0);
		sqlite3_step(stmt); // a failure here only costs working it out again
		sqlite3_finalize(stmt);

		// A row is a few dozen bytes, so the table keeps many more pictures
		// than player_covers does; past that the oldest rows go.
		if (++stores % COVER_TONE_PRUNE_EVERY == 0 &&
			sqlite3_prepare_v2(thumb_db,
							   "DELETE FROM cover_colours WHERE rowid IN"
							   " (SELECT rowid FROM cover_colours ORDER BY rowid DESC LIMIT -1 OFFSET ?1)",
							   -1, &stmt, NULL) == SQLITE_OK) {
			sqlite3_bind_int(stmt, 1, COVER_TONE_MAX_ROWS);
			sqlite3_step(stmt);
			sqlite3_finalize(stmt);
		}
	}
	pthread_mutex_unlock(&thumb_db_lock);
}

// Fills in the colour of `img`: read back under `id`, or worked out from the
// picture and written down. An id of 0 is a picture the id does not describe,
// whose colour is worked out and not kept.
static void cover_tone_attach(uint64_t id, cover_image_t *img) {
	cover_accent_method_t method = cover_accent_method_get(); // one snapshot for extraction + stamp
	img->has_tone = false;
	img->has_accent = false;
	img->accent = 0;
	img->accent_method = (uint8_t)method;
	if (!img->pixels) {
		return;
	}
	if (id && cover_tone_load(id, img, method)) {
		return;
	}
	uint32_t tone = 0;
	int luma = 0;
	bool light = false;
	if (!cover_page_tone(img, COVER_PAGE_LIGHT_FROM, &tone, &luma, &light)) {
		return;
	}
	img->tone = tone;
	img->tone_luma = (int16_t)luma;
	img->tone_light = light;
	img->has_tone = true;
	// The accent alongside, worked out here on the loader thread with the tone
	// it is kept beside -- never later, on the interface thread, per frame.
	uint32_t accent = 0;
	if (cover_page_accent_for(img, method, &accent)) {
		img->accent = accent;
		img->has_accent = true;
	}
	img->accent_method = (uint8_t)method;
	if (id) {
		cover_tone_store(id, img);
	}
}
