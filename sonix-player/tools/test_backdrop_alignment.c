// Unit harness for R12 item 3: backdrop geometry against the sleeve shown in
// Now Playing. Includes cover.c (so cover.o is left out) and supplies its own
// main() (so main.o is left out), linking the rest of the host objects.
//
// Checks, pixel by pixel on synthetic asymmetric covers (480x480 marker blocks
// and a linear R=x/G=y gradient):
//   - controls panel (Standard/Alternative/Waveform): reflection across the
//     horizontal seam under the cover, 1:1 scale, X unchanged, Y inverted,
//     bottom band of the square sleeve, centre aligned, corners right;
//   - Studio / lyrics full-screen backdrop: upright, centre-cropped to the box
//     aspect (no stretch), full coverage;
//   - screensaver bottom band: unflipped continuation of the bottom of the
//     picture (regression guard);
//   - both panel sizes 480x800 (backdrop 480x320) and 480x720 (480x240),
//     blur 0/50/100, dim 0/42/100.
//
// Built and run with `make test-backdrop-alignment`.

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

static void set_mode(int blur, int dim, bool upright) {
	backdrop_light = false;
	backdrop_upright = upright;
	backdrop_dim = clamp_percent(dim);
	backdrop_dim_loaded = true;
	backdrop_blur = clamp_percent(blur);
	backdrop_blur_loaded = true;
}

static inline void unpack565(uint16_t c, int *r, int *g, int *b) {
	unsigned r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
	*r = (int)((r5 << 3) | (r5 >> 2));
	*g = (int)((g6 << 2) | (g6 >> 4));
	*b = (int)((b5 << 3) | (b5 >> 2));
}

static inline uint16_t pixel565(const cover_image_t *img, int x, int y) {
	int stride = (int)img->dsc.header.stride / 2;
	return ((const uint16_t *)img->pixels)[(size_t)y * stride + x];
}

static void get_rgb(const cover_image_t *img, int x, int y, int *r, int *g, int *b) {
	unpack565(pixel565(img, x, y), r, g, b);
}

static int channel_diff(int a, int b) {
	int d = a - b;
	return d < 0 ? -d : d;
}

// Synthetic 4x2 block marker cover, 480x480. Every block is a distinct solid
// colour so orientation, scale and crop are unambiguous, including under blur.
static const uint8_t MARKERS[4][2][3] = {
	{{20, 20, 20}, {235, 235, 235}},   // row 0: never in the reflected band
	{{220, 30, 30}, {30, 200, 30}},	   // row 1: red / green
	{{30, 30, 220}, {230, 220, 30}},   // row 2: blue / yellow
	{{220, 30, 220}, {30, 220, 220}},  // row 3: magenta / cyan
};

static void fill_markers(raw_image_t *raw) {
	raw->w = 480;
	raw->h = 480;
	raw->pixels = malloc((size_t)raw->w * raw->h * 3);
	for (int y = 0; y < raw->h; y++) {
		int row = y / 120;
		if (row > 3)
			row = 3;
		for (int x = 0; x < raw->w; x++) {
			int col = x < 240 ? 0 : 1;
			uint8_t *px = raw->pixels + ((size_t)y * raw->w + x) * 3;
			px[0] = MARKERS[row][col][0];
			px[1] = MARKERS[row][col][1];
			px[2] = MARKERS[row][col][2];
		}
	}
}

static void marker_at(int x, int y, int *r, int *g, int *b) {
	int row = y / 120;
	if (row < 0)
		row = 0;
	if (row > 3)
		row = 3;
	int col = x < 240 ? 0 : 1;
	*r = MARKERS[row][col][0];
	*g = MARKERS[row][col][1];
	*b = MARKERS[row][col][2];
}

// Linear gradient: R encodes x, G encodes y, B is constant. A linear ramp is
// preserved by box blur in the interior, so geometry stays measurable at every
// blur setting.
static inline void gradient_at(int x, int y, int w, int h, int *r, int *g, int *b) {
	*r = 10 + (int)lroundf((float)x * 200.0f / (float)(w - 1));
	*g = 10 + (int)lroundf((float)y * 200.0f / (float)(h - 1));
	*b = 50;
}

static void fill_gradient(raw_image_t *raw, int w, int h) {
	raw->w = w;
	raw->h = h;
	raw->pixels = malloc((size_t)w * h * 3);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			int r, g, b;
			gradient_at(x, y, w, h, &r, &g, &b);
			uint8_t *px = raw->pixels + ((size_t)y * w + x) * 3;
			px[0] = (uint8_t)r;
			px[1] = (uint8_t)g;
			px[2] = (uint8_t)b;
		}
	}
}

// R13 stepped overlay: the harness tests dim 0/42/100. In the dark path the
// dimmed backdrop's luminance percent stays below dim (max ~15% at dim 42), so
// m = max(luma_pct, dim) equals dim here. White ramp 0% at 66 -> 25% at 100;
// black ramp 0% at 66 -> 15% at 0; a_pct rounded, a255 = (pct*255+50)/100;
// channel rounded with +127/255. Same integer math as cover.c.
static int overlay_channel(int v, bool overlay, int dim) {
	if (!overlay) {
		return v;
	}
	float m = (float)clamp_percent(dim);
	bool white = m >= 66.0f;
	float a = white ? 25.0f * (m - 66.0f) / 34.0f : 15.0f * (66.0f - m) / 66.0f;
	int max_pct = white ? 25 : 15;
	if (a < 0.0f) {
		a = 0.0f;
	} else if (a > (float)max_pct) {
		a = (float)max_pct;
	}
	int pct = (int)(a + 0.5f);
	int a255 = (pct * 255 + 50) / 100;
	if (a255 <= 0) {
		return v;
	}
	unsigned out;
	if (white) {
		out = (unsigned)v + ((unsigned)(255 - v) * (unsigned)a255 + 127u) / 255u;
	} else {
		out = ((unsigned)v * (unsigned)(255 - a255) + 127u) / 255u;
	}
	if (out > 255u) {
		out = 255u;
	}
	return (int)out;
}

static void check_rgb(const cover_image_t *img, const char *tag, int x, int y, int er, int eg, int eb,
					  int tol, int dim, bool overlay) {
	int r, g, b;
	get_rgb(img, x, y, &r, &g, &b);
	int sr = overlay_channel(dim >= 100 ? er : er * dim / 100, overlay, dim);
	int sg = overlay_channel(dim >= 100 ? eg : eg * dim / 100, overlay, dim);
	int sb = overlay_channel(dim >= 100 ? eb : eb * dim / 100, overlay, dim);
	// The backdrop is packed with the same ordered dither as cover.c; apply
	// that 565 quantisation to the expected pixel so the tolerance only has to
	// cover resampling/blur, not the 5/6-bit channel step.
	int offset = BAYER4[y & 3][x & 3];
	uint16_t packed = rgb_to_rgb565(dither_channel(sr, offset), dither_channel(sg, offset),
									dither_channel(sb, offset));
	unsigned r5 = (packed >> 11) & 0x1F, g6 = (packed >> 5) & 0x3F, b5 = packed & 0x1F;
	int qr = (int)((r5 << 3) | (r5 >> 2));
	int qg = (int)((g6 << 2) | (g6 >> 4));
	int qb = (int)((b5 << 3) | (b5 >> 2));
	CHECK(channel_diff(r, qr) <= tol && channel_diff(g, qg) <= tol && channel_diff(b, qb) <= tol,
		  "%s (%d,%d) dim %d: got %02x rgb(%d,%d,%d) want rgb(%d,%d,%d) tol %d", tag, x, y, dim,
		  pixel565(img, x, y), r, g, b, qr, qg, qb, tol);
}

static void build_cover_from_raw(const raw_image_t *raw, cover_image_t *cover) {
	uint8_t *tmp = malloc((size_t)raw->w * raw->h * 3);
	memcpy(tmp, raw->pixels, (size_t)raw->w * raw->h * 3);
	pack_rgb565(tmp, raw->w, raw->h, cover);
	free(tmp);
}

// Panel reflection on marker cover: checks corners, quadrant mapping, the
// 1:1 boundary rows (no stretch) and horizontal centre alignment.
static void test_panel_markers(int panel_w, int panel_h, int blur, int dim) {
	raw_image_t raw;
	fill_markers(&raw);
	set_mode(blur, dim, false);
	cover_image_t out;
	bool ok = make_backdrop(&raw, panel_w, panel_h, false, &out);
	CHECK(ok && out.pixels, "panel %dx%d blur %d dim %d: build failed", panel_w, panel_h, blur, dim);
	if (!ok) {
		free(raw.pixels);
		return;
	}
	char tag[96];
	snprintf(tag, sizeof(tag), "panel %dx%d blur %d", panel_w, panel_h, blur);

	if (dim == 0) {
		int r, g, b;
		get_rgb(&out, 0, 0, &r, &g, &b);
		CHECK(r == 0 && g == 0 && b == 0, "%s dim 0: corner not black (%d,%d,%d)", tag, r, g, b);
		get_rgb(&out, panel_w / 2, panel_h / 2, &r, &g, &b);
		CHECK(r == 0 && g == 0 && b == 0, "%s dim 0: centre not black (%d,%d,%d)", tag, r, g, b);
		cover_free(&out);
		free(raw.pixels);
		return;
	}

	// Expected source point for a panel pixel: same X, Y reflected across the
	// seam under the 480x480 square sleeve (backdrop row 0 = cover row 479).
	int tol = blur == 0 ? 16 : (blur == 50 ? 34 : 46);
	const int xs[2] = {120, 360};
	const int ys[3] = {60, 180, 280};
	int nys = panel_h > 240 ? 3 : 2;
	for (int xi = 0; xi < 2; xi++) {
		for (int yi = 0; yi < nys; yi++) {
			int x = xs[xi], y = ys[yi];
			if (y >= panel_h)
				continue;
			int er, eg, eb;
			marker_at(x, 479 - y, &er, &eg, &eb);
			check_rgb(&out, tag, x, y, er, eg, eb, tol, dim, true);
		}
	}
	// Corners: bottom band of the sleeve, reflected.
	const int pts[4][2] = {{30, 30}, {450, 30}, {30, panel_h - 31}, {450, panel_h - 31}};
	for (int i = 0; i < 4; i++) {
		int er, eg, eb;
		marker_at(pts[i][0], 479 - pts[i][1], &er, &eg, &eb);
		check_rgb(&out, tag, pts[i][0], pts[i][1], er, eg, eb, tol + (blur ? 14 : 0), dim, true);
	}

	if (blur == 0 && dim == 100) {
		// 1:1 vertical scale: source boundary at y=360 lands on backdrop row
		// 480-360=120; source y=240 lands on 240. Locate the half-way row of
		// the red step between the left column blocks (row 3 magenta R=220,
		// row 2 blue R=30, row 1 red R=220) and of the X step at x=240.
		int x = 120;
		int y1 = -1, y2 = -1;
		int prev = -1;
		for (int y = 0; y < panel_h; y++) {
			int r, g, b;
			// Average a horizontal strip to take the Bayer dither out.
			int sum = 0, n = 0;
			for (int dx = -4; dx <= 4; dx++) {
				get_rgb(&out, x + dx, y, &r, &g, &b);
				sum += r;
				n++;
			}
			int avg = sum / n;
			if (prev >= 0) {
				if (prev >= 125 && avg < 125 && y1 < 0)
					y1 = y;
				if (prev < 125 && avg >= 125 && y2 < 0)
					y2 = y;
			}
			prev = avg;
		}
		CHECK(y1 >= 118 && y1 <= 122, "%s vertical step (row3/row2) at y=%d want 120", tag, y1);
		if (panel_h > 240)
			CHECK(y2 >= 238 && y2 <= 242, "%s vertical step (row2/row1) at y=%d want 240", tag, y2);

		// Centre aligned in X: at source row 2 (output y=180 for 480x320,
		// y=180 still row 2 for 480x240) an R step from blue (30) to yellow
		// (230) sits at x=240.
		int xmid = -1;
		prev = -1;
		int yrow = 180;
		for (int xx = 0; xx < panel_w; xx++) {
			int r, g, b;
			int sum = 0, n = 0;
			for (int dy = -4; dy <= 4; dy++) {
				get_rgb(&out, xx, yrow + dy, &r, &g, &b);
				sum += r;
				n++;
			}
			int avg = sum / n;
			if (prev >= 0 && prev < 125 && avg >= 125) {
				xmid = xx;
				break;
			}
			prev = avg;
		}
		CHECK(xmid >= 238 && xmid <= 242, "%s horizontal step at x=%d want 240", tag, xmid);
	}
	cover_free(&out);
	free(raw.pixels);
}

// Transition width in rows across the y=120 block boundary at x=120. Grows
// with blur strength (configurable blur preserved).
static int transition_width(const cover_image_t *img, int x) {
	int width = 0;
	for (int y = 80; y < 160; y++) {
		// Average a horizontal strip to take the Bayer dither out; use red,
		// which steps 220 -> 30 across the row 3 / row 2 boundary here.
		int sum = 0, n = 0;
		for (int dx = -16; dx < 16; dx++) {
			int r, g, b;
			get_rgb(img, x + dx, y, &r, &g, &b);
			(void)g;
			(void)b;
			sum += r;
			n++;
		}
		int avg = sum / n;
		if (avg > 55 && avg < 195)
			width++;
	}
	return width;
}

static void test_panel_blur_monotonic(int panel_w, int panel_h) {
	raw_image_t raw;
	fill_markers(&raw);
	int widths[3];
	const int blurs[3] = {0, 50, 100};
	for (int i = 0; i < 3; i++) {
		set_mode(blurs[i], 100, false);
		cover_image_t out;
		bool ok = make_backdrop(&raw, panel_w, panel_h, false, &out);
		CHECK(ok && out.pixels, "panel %dx%d blur %d: build failed", panel_w, panel_h, blurs[i]);
		widths[i] = ok ? transition_width(&out, 120) : 0;
		if (ok)
			cover_free(&out);
	}
	CHECK(widths[0] < widths[1] && widths[1] < widths[2],
		  "panel %dx%d blur transition width not increasing: %d/%d/%d", panel_w, panel_h, widths[0], widths[1],
		  widths[2]);
	printf("blur transition width %dx%d: blur0=%d blur50=%d blur100=%d\n", panel_w, panel_h, widths[0], widths[1],
		   widths[2]);
	free(raw.pixels);
}

// Panel reflection on the gradient cover: checks X/Y mapping numerically at
// every blur and dim (no stretch, reflection, same scale).
static void test_panel_gradient(int panel_w, int panel_h) {
	raw_image_t raw;
	fill_gradient(&raw, 480, 480);
	const int blurs[3] = {0, 50, 100};
	const int dims[3] = {0, 42, 100};
	for (int bi = 0; bi < 3; bi++) {
		for (int di = 0; di < 3; di++) {
			set_mode(blurs[bi], dims[di], false);
			cover_image_t out;
			bool ok = make_backdrop(&raw, panel_w, panel_h, false, &out);
			CHECK(ok && out.pixels, "panel grad %dx%d blur %d dim %d: build failed", panel_w, panel_h, blurs[bi],
				  dims[di]);
			if (!ok)
				continue;
			char tag[96];
			snprintf(tag, sizeof(tag), "panel grad %dx%d blur %d", panel_w, panel_h, blurs[bi]);
			if (dims[di] == 0) {
				int r, g, b;
				get_rgb(&out, panel_w / 2, panel_h / 2, &r, &g, &b);
				CHECK(r == 0 && g == 0 && b == 0, "%s dim 0: not black", tag);
			} else {
				int tol = blurs[bi] == 0 ? 10 : (blurs[bi] == 50 ? 14 : 20);
				const int xs[3] = {110, 240, 370};
				const int ys[3] = {80, panel_h / 2, panel_h - 60};
				for (int xi = 0; xi < 3; xi++) {
					for (int yi = 0; yi < 3; yi++) {
						int x = xs[xi], y = ys[yi];
						int er, eg, eb;
						// Reflection: source (x, 479-y) for a 480x480 sleeve.
						gradient_at(x, 479 - y, 480, 480, &er, &eg, &eb);
						check_rgb(&out, tag, x, y, er, eg, eb, tol, dims[di], true);
					}
				}
			}
			cover_free(&out);
		}
	}
	free(raw.pixels);
}

// Cached path: backdrop_from_cover() must match the fresh-decode geometry.
static void test_panel_from_cover(int panel_w, int panel_h) {
	raw_image_t raw;
	fill_gradient(&raw, 480, 480);
	cover_image_t cover;
	build_cover_from_raw(&raw, &cover);
	set_mode(0, 100, false);
	cover_image_t via_raw, via_cover;
	bool ok1 = make_backdrop(&raw, panel_w, panel_h, false, &via_raw);
	bool ok2 = backdrop_from_cover(&cover, panel_w, panel_h, &via_cover);
	CHECK(ok1 && ok2, "panel from_cover %dx%d: build failed", panel_w, panel_h);
	if (ok1 && ok2) {
		const int xs[3] = {100, 240, 380};
		const int ys[3] = {60, panel_h / 2, panel_h - 50};
		for (int xi = 0; xi < 3; xi++) {
			for (int yi = 0; yi < 3; yi++) {
				int r1, g1, b1, r2, g2, b2;
				get_rgb(&via_raw, xs[xi], ys[yi], &r1, &g1, &b1);
				get_rgb(&via_cover, xs[xi], ys[yi], &r2, &g2, &b2);
				CHECK(channel_diff(r1, r2) <= 12 && channel_diff(g1, g2) <= 12 && channel_diff(b1, b2) <= 12,
					  "panel from_cover %dx%d (%d,%d): raw rgb(%d,%d,%d) cover rgb(%d,%d,%d) not aligned", panel_w,
					  panel_h, xs[xi], ys[yi], r1, g1, b1, r2, g2, b2);
			}
		}
	}
	if (ok1)
		cover_free(&via_raw);
	if (ok2)
		cover_free(&via_cover);
	cover_free(&cover);
	free(raw.pixels);
}

// Non-square source: the backdrop must use the same square centre crop as the
// displayed sleeve, not the raw frame.
static void test_panel_nonsquare(int panel_w, int panel_h) {
	raw_image_t raw;
	fill_gradient(&raw, 600, 400);
	set_mode(0, 100, false);
	cover_image_t out;
	bool ok = make_backdrop(&raw, panel_w, panel_h, false, &out);
	CHECK(ok && out.pixels, "panel nonsquare %dx%d: build failed", panel_w, panel_h);
	if (ok) {
		// Displayed sleeve: 400x400 centre square of the 600x400 source
		// (x 100..500), scaled to 480x480. Backdrop reflects the bottom band:
		// output (x,y) -> display (x, 479-y) -> source
		// ((100 + x*400/480), (479-y)*400/480).
		const int xs[3] = {110, 240, 370};
		const int ys[2] = {60, panel_h - 60};
		for (int xi = 0; xi < 3; xi++) {
			for (int yi = 0; yi < 2; yi++) {
				int x = xs[xi], y = ys[yi];
				int sx = (int)lroundf(100.0f + (float)x * 400.0f / 480.0f);
				int sy = (int)lroundf((float)(479 - y) * 400.0f / 480.0f);
				int er, eg, eb;
				gradient_at(sx, sy, 600, 400, &er, &eg, &eb);
				check_rgb(&out, "panel nonsquare", x, y, er, eg, eb, 16, 100, true);
			}
		}
		cover_free(&out);
	}
	free(raw.pixels);
}

// Studio / lyrics full screen: upright, centre-cropped to box aspect, 1:1
// scale on both axes (no stretch), full coverage, centre coincident.
static void test_full_geometry(int screen_h) {
	raw_image_t raw;
	fill_gradient(&raw, 480, 480);
	const int blurs[3] = {0, 50, 100};
	for (int bi = 0; bi < 3; bi++) {
		set_mode(blurs[bi], 100, true);
		cover_image_t out;
		bool ok = make_backdrop(&raw, 480, screen_h, false, &out);
		CHECK(ok && out.pixels, "full %dh blur %d: build failed", screen_h, blurs[bi]);
		if (!ok)
			continue;
		char tag[96];
		snprintf(tag, sizeof(tag), "full 480x%d blur %d", screen_h, blurs[bi]);
		// crop_to_aspect(480,480 -> 480,screen_h): height full 480, width
		// 480*480/screen_h, centred. Scale equal on both axes.
		float crop_w = 480.0f * 480.0f / (float)screen_h;
		float x0 = (480.0f - crop_w) / 2.0f;
		int tol = blurs[bi] == 0 ? 14 : (blurs[bi] == 50 ? 18 : 24);
		const int xs[3] = {100, 240, 380};
		const int ys[3] = {100, screen_h / 2, screen_h - 100};
		for (int xi = 0; xi < 3; xi++) {
			for (int yi = 0; yi < 3; yi++) {
				int x = xs[xi], y = ys[yi];
				int sx = (int)lroundf(x0 + ((float)x + 0.5f) * crop_w / 480.0f - 0.5f);
				int sy = (int)lroundf(((float)y + 0.5f) * 480.0f / (float)screen_h - 0.5f);
				if (sx < 0)
					sx = 0;
				if (sx > 479)
					sx = 479;
				if (sy < 0)
					sy = 0;
				if (sy > 479)
					sy = 479;
				int er, eg, eb;
				gradient_at(sx, sy, 480, 480, &er, &eg, &eb);
				check_rgb(&out, tag, x, y, er, eg, eb, tol, 100, true);
			}
		}
		cover_free(&out);
	}

	// cover_blur_fill() from the displayed square sleeve must match the same
	// upright centre-crop geometry (lyrics background path).
	cover_image_t cover;
	build_cover_from_raw(&raw, &cover);
	for (int bi = 0; bi < 3; bi++) {
		set_mode(blurs[bi], 100, false);
		cover_image_t out;
		bool ok = cover_blur_fill(&cover, 480, screen_h, &out);
		CHECK(ok && out.pixels, "blur_fill 480x%d blur %d: build failed", screen_h, blurs[bi]);
		if (!ok)
			continue;
		char tag[96];
		snprintf(tag, sizeof(tag), "blur_fill 480x%d blur %d", screen_h, blurs[bi]);
		float crop_w = 480.0f * 480.0f / (float)screen_h;
		float x0 = (480.0f - crop_w) / 2.0f;
		int tol = blurs[bi] == 0 ? 14 : (blurs[bi] == 50 ? 18 : 24);
		const int xs[3] = {100, 240, 380};
		const int ys[3] = {100, screen_h / 2, screen_h - 100};
		for (int xi = 0; xi < 3; xi++) {
			for (int yi = 0; yi < 3; yi++) {
				int x = xs[xi], y = ys[yi];
				int sx = (int)lroundf(x0 + ((float)x + 0.5f) * crop_w / 480.0f - 0.5f);
				int sy = (int)lroundf(((float)y + 0.5f) * 480.0f / (float)screen_h - 0.5f);
				if (sx < 0)
					sx = 0;
				if (sx > 479)
					sx = 479;
				if (sy < 0)
					sy = 0;
				if (sy > 479)
					sy = 479;
				int er, eg, eb;
				gradient_at(sx, sy, 480, 480, &er, &eg, &eb);
				check_rgb(&out, tag, x, y, er, eg, eb, tol, 100, true);
			}
		}
		cover_free(&out);
	}
	cover_free(&cover);
	free(raw.pixels);
}

// Studio marker corners: upright and centre-aligned (top keeps top row).
static void test_full_markers(int screen_h, int blur) {
	raw_image_t raw;
	fill_markers(&raw);
	set_mode(blur, 100, true);
	cover_image_t out;
	bool ok = make_backdrop(&raw, 480, screen_h, false, &out);
	CHECK(ok && out.pixels, "full markers 480x%d blur %d: build failed", screen_h, blur);
	if (!ok) {
		free(raw.pixels);
		return;
	}
	char tag[96];
	snprintf(tag, sizeof(tag), "full markers 480x%d blur %d", screen_h, blur);
	// Centre crop keeps source centre x=240 at output x=240 and source y maps
	// upright across the screen.
	float x0 = (480.0f - 480.0f * 480.0f / (float)screen_h) / 2.0f;
	// Top-left output maps to source (~x0, 0) => row 0 left (dark); top-right
	// maps to x~480-x0 => row 0 right (white).
	const int corners[4][2] = {{30, 20}, {450, 20}, {30, screen_h - 21}, {450, screen_h - 21}};
	int tol = blur == 0 ? 18 : (blur == 50 ? 34 : 48);
	for (int i = 0; i < 4; i++) {
		int x = corners[i][0], y = corners[i][1];
		int sx = (int)lroundf(x0 + ((float)x + 0.5f) * (480.0f * 480.0f / (float)screen_h) / 480.0f - 0.5f);
		int sy = (int)lroundf(((float)y + 0.5f) * 480.0f / (float)screen_h - 0.5f);
		if (sx < 0)
			sx = 0;
		if (sx > 479)
			sx = 479;
		if (sy < 0)
			sy = 0;
		if (sy > 479)
			sy = 479;
		int er, eg, eb;
		marker_at(sx, sy, &er, &eg, &eb);
		check_rgb(&out, tag, x, y, er, eg, eb, tol, 100, true);
	}
	// Upright: top of backdrop must be row 0, not row 3 (flipped would show
	// magenta/cyan at the top).
	int r, g, b;
	get_rgb(&out, 30, 20, &r, &g, &b);
	CHECK(r < 120 && g < 120 && b < 120, "%s top-left is not the dark row 0 (got %d,%d,%d)", tag, r, g, b);
	cover_free(&out);
	free(raw.pixels);
}

// Screensaver strip regression: unflipped bottom band continuation.
static void test_screensaver_bottom(void) {
	raw_image_t raw;
	fill_gradient(&raw, 480, 480);
	set_mode(0, 100, false);
	cover_image_t out;
	bool ok = make_backdrop(&raw, 480, 120, true, &out);
	CHECK(ok && out.pixels, "screensaver bottom: build failed");
	if (ok) {
		for (int x = 100; x <= 380; x += 140) {
			for (int y = 20; y <= 100; y += 40) {
				int er, eg, eb;
				// crop_to_aspect(480,480 -> 480x120) = bottom 120 rows (y 360..480), 1:1.
				gradient_at(x, 360 + y, 480, 480, &er, &eg, &eb);
				check_rgb(&out, "screensaver bottom", x, y, er, eg, eb, 14, 100, false);
			}
		}
		cover_free(&out);
	}
	free(raw.pixels);
}

int main(void) {
	const int panels[2][2] = {{480, 320}, {480, 240}}; // 480x800 and 480x720 controls blocks
	const int blurs[3] = {0, 50, 100};
	const int dims[3] = {0, 42, 100};

	printf("backdrop alignment: panels 480x320 (480x800) and 480x240 (480x720), blur 0/50/100, dim 0/42/100\n");
	for (int pi = 0; pi < 2; pi++) {
		int pw = panels[pi][0], ph = panels[pi][1];
		for (int bi = 0; bi < 3; bi++) {
			for (int di = 0; di < 3; di++) {
				test_panel_markers(pw, ph, blurs[bi], dims[di]);
			}
		}
		test_panel_blur_monotonic(pw, ph);
		test_panel_gradient(pw, ph);
		test_panel_from_cover(pw, ph);
		test_panel_nonsquare(pw, ph);
	}
	for (int pi = 0; pi < 2; pi++) {
		int screen_h = panels[pi][1] == 320 ? 800 : 720;
		test_full_geometry(screen_h);
		for (int bi = 0; bi < 3; bi++) {
			test_full_markers(screen_h, blurs[bi]);
		}
	}
	test_screensaver_bottom();

	if (failures) {
		fprintf(stderr, "backdrop alignment: %d of %d checks failed\n", failures, checks);
		return 1;
	}
	printf("backdrop alignment: all %d checks passed\n", checks);
	return 0;
}
