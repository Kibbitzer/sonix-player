// Unit harness for R15: the quickpanel album-art card background built by
// cover_build_art_card(). Includes cover.c (so cover.o is left out) and its
// own main() (so main.o is left out), linking the rest of the host objects.
//
// Checks both card sizes (450x334 for 480x800, 450x294 for 480x720), dark,
// light and medium solid sleeves, a 2x2 asymmetric marker sleeve, blur
// 0/50/100 where relevant:
//   - left field is toned away from its own luminance (dark darkened, light
//     lightened), no zero/empty coverage, WCAG text ink is white/black with
//     >=4.5:1 against the returned left-field luminance;
//   - right field is the untouched original cover (centre-cropped to card
//     aspect, orientation preserved, no blur/tone);
//   - the fade between them sits at the expected place and blends the two;
//   - returned text_luminance matches the actual left field pixels.
//
// Built and run with `make test-quickpanel-art`.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/gui/nowplaying/cover.c"
#include "src/gui/shell/quickpanel.h"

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

static int cdiff(int a, int b) {
	int d = a - b;
	return d < 0 ? -d : d;
}

static void set_blur(int pct) {
	backdrop_upright = false;
	backdrop_light = false;
	backdrop_dim = 42;
	backdrop_dim_loaded = true;
	backdrop_blur = clamp_percent(pct);
	backdrop_blur_loaded = true;
}

static void make_solid(cover_image_t *img, uint16_t *buf, int w, int h, unsigned r, unsigned g, unsigned b) {
	uint16_t c = rgb_to_rgb565_rounded(r, g, b);
	for (int i = 0; i < w * h; i++) {
		buf[i] = c;
	}
	memset(img, 0, sizeof(*img));
	img->pixels = (uint8_t *)buf;
	img->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	img->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
	img->dsc.header.w = (uint32_t)w;
	img->dsc.header.h = (uint32_t)h;
	img->dsc.header.stride = (uint32_t)(w * 2);
	img->dsc.data = img->pixels;
	img->dsc.data_size = (uint32_t)(w * h * 2);
}

static void make_markers(cover_image_t *img) {
	enum { W = 240, H = 240 };
	static const unsigned blocks[4][2][3] = {
		{{220, 30, 30}, {30, 200, 30}},	 // top: red / green
		{{30, 30, 220}, {230, 220, 30}},	 // bottom: blue / yellow
		{{30, 200, 200}, {220, 30, 220}}, // unused
		{{20, 20, 20}, {235, 235, 235}},
	};
	uint16_t *buf = malloc((size_t)W * H * sizeof(uint16_t));
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			int row = y < H / 2 ? 0 : 1;
			int col = x < W / 2 ? 0 : 1;
			unsigned r = blocks[row][col][0], g = blocks[row][col][1], b = blocks[row][col][2];
			buf[(size_t)y * W + x] = rgb_to_rgb565_rounded(r, g, b);
		}
	}
	memset(img, 0, sizeof(*img));
	img->pixels = (uint8_t *)buf;
	img->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	img->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
	img->dsc.header.w = W;
	img->dsc.header.h = H;
	img->dsc.header.stride = W * 2;
	img->dsc.data = img->pixels;
	img->dsc.data_size = W * H * 2;
}

static float contrast_on_lum(uint32_t rgb, float lum) {
	float hi = cover_relative_luminance(rgb);
	float lo = lum;
	if (hi < lo) {
		float t = hi;
		hi = lo;
		lo = t;
	}
	return (hi + 0.05f) / (lo + 0.05f);
}

static float mean_left_lum(const cover_image_t *img, int flat) {
	int h = (int)img->dsc.header.h;
	double sum = 0.0;
	unsigned n = 0;
	for (int y = 0; y < h; y += 4) {
		for (int x = 0; x < flat; x += 4) {
			int r, g, b;
			get_rgb(img, x, y, &r, &g, &b);
			uint32_t c = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
			sum += cover_relative_luminance(c);
			n++;
		}
	}
	return n ? (float)(sum / n) : -1.0f;
}

static void test_solid(const char *name, int W, int H, unsigned r, unsigned g, unsigned b, int blur, bool expect_light) {
	int text_w = W * ART_CARD_TEXT_PCT / 100;
	if (text_w < 1) {
		text_w = 1;
	}
	uint16_t srcbuf[240 * 240];
	cover_image_t src;
	make_solid(&src, srcbuf, 240, 240, r, g, b);
	cover_image_t out;
	set_blur(blur);
	bool ok = cover_build_art_card(&src, W, H, &out);
	CHECK(ok && out.pixels, "%s %dx%d blur %d: build failed", name, W, H, blur);
	if (!ok) {
		return;
	}
	CHECK((int)out.dsc.header.w == W && (int)out.dsc.header.h == H, "%s %dx%d wrong output size %dx%d", name, W, H,
		  out.dsc.header.w, out.dsc.header.h);
	CHECK(out.has_luminance, "%s %dx%d blur %d: overall luminance not cached", name, W, H, blur);
	CHECK(out.has_text_luminance, "%s %dx%d blur %d: text luminance not returned", name, W, H, blur);

	// Left field is toned away from its source luminance: dark darker, light
	// lighter; ink is the WCAG black/white with >= 4.5 contrast.
	float src_lum = cover_relative_luminance(((r << 16) | (g << 8) | b));
	uint32_t ink = cover_ink_for_luminance(out.text_luminance);
	float c_left = contrast_on_lum(ink, out.text_luminance);
	float c_mean = contrast_on_lum(ink, mean_left_lum(&out, text_w));
	CHECK(out.text_luminance > 0.0f, "%s %dx%d blur %d: non-positive text luminance", name, W, H, blur);
	CHECK(c_left >= 4.5f, "%s %dx%d blur %d: left ink %06x contrast %.2f < 4.5", name, W, H, blur, ink, c_left);
	CHECK(c_mean >= 4.5f, "%s %dx%d blur %d: left field mean contrast %.2f < 4.5", name, W, H, blur, c_mean);
	if (expect_light) {
		CHECK(out.text_luminance > src_lum, "%s %dx%d blur %d: light cover not lightened (src %.4f text %.4f)",
			  name, W, H, blur, src_lum, out.text_luminance);
		CHECK(ink == 0x000000u, "%s %dx%d blur %d: light cover ink %06x not black", name, W, H, blur, ink);
	} else {
		CHECK(out.text_luminance < src_lum, "%s %dx%d blur %d: dark cover not darkened (src %.4f text %.4f)",
			  name, W, H, blur, src_lum, out.text_luminance);
		CHECK(ink == 0xFFFFFFu, "%s %dx%d blur %d: dark cover ink %06x not white", name, W, H, blur, ink);
	}

	// Returned text luminance agrees with the actual left field pixels.
	float calc = mean_left_lum(&out, text_w);
	CHECK(fabsf(calc - out.text_luminance) < 0.025f,
		  "%s %dx%d blur %d: text_lum %.4f vs measured %.4f", name, W, H, blur, out.text_luminance, calc);

	// Right field is the untouched original cover.
	int rx = W - 12, ry = H / 2;
	int rr, rg, rb, er, eg, eb;
	get_rgb(&out, rx, ry, &rr, &rg, &rb);
	unpack565(srcbuf[0], &er, &eg, &eb);
	CHECK(cdiff(rr, er) <= 12 && cdiff(rg, eg) <= 12 && cdiff(rb, eb) <= 12,
		  "%s %dx%d blur %d: right side (%d,%d) rgb(%d,%d,%d) not original (%d,%d,%d)", name, W, H, blur, rx, ry, rr,
		  rg, rb, er, eg, eb);

	// (a) The right edge (t=1) is the exact original layer.
	int r0r, r0g, r0b;
	get_rgb(&out, W - 1, H / 2, &r0r, &r0g, &r0b);
	CHECK(cdiff(r0r, er) <= 12 && cdiff(r0g, eg) <= 12 && cdiff(r0b, eb) <= 12,
		  "%s %dx%d blur %d: right edge (%d,%d) rgb(%d,%d,%d) not original (%d,%d,%d)", name, W, H, blur, W - 1,
		  H / 2, r0r, r0g, r0b, er, eg, eb);

	// (b) The left edge (t=0) is the toned blurred layer (uniform solid).
	int l0r, l0g, l0b;
	get_rgb(&out, 0, H / 2, &l0r, &l0g, &l0b);
	int tr = expect_light ? 255 - (255 - er) * ART_CARD_TONE_PCT / 100 : er * ART_CARD_TONE_PCT / 100;
	int tg = expect_light ? 255 - (255 - eg) * ART_CARD_TONE_PCT / 100 : eg * ART_CARD_TONE_PCT / 100;
	int tb = expect_light ? 255 - (255 - eb) * ART_CARD_TONE_PCT / 100 : eb * ART_CARD_TONE_PCT / 100;
	CHECK(cdiff(l0r, tr) <= 12 && cdiff(l0g, tg) <= 12 && cdiff(l0b, tb) <= 12,
		  "%s %dx%d blur %d: left edge rgb(%d,%d,%d) not toned blur (%d,%d,%d)", name, W, H, blur, l0r, l0g, l0b,
		  tr, tg, tb);
	CHECK(cdiff(l0r, r0r) >= 4 || cdiff(l0g, r0g) >= 4 || cdiff(l0b, r0b) >= 4,
		  "%s %dx%d blur %d: left and right edges identical (%d,%d,%d)", name, W, H, blur, l0r, l0g, l0b);

	// (c) Linear opacity t=x/(w-1) across the whole width; samples follow
	// the two layer colours, and on a large-tone cover the sweep is monotonic.
	int denom = W - 1;
	const int xs[5] = {0, denom / 4, denom / 2, denom * 3 / 4, denom};
	int sweep[5];
	for (int i = 0; i < 5; i++) {
		int x = xs[i];
		int sr, sg, sb;
		get_rgb(&out, x, H / 2, &sr, &sg, &sb);
		int erp = (l0r * (denom - x) + r0r * x + denom / 2) / denom;
		int egp = (l0g * (denom - x) + r0g * x + denom / 2) / denom;
		int ebp = (l0b * (denom - x) + r0b * x + denom / 2) / denom;
		CHECK(cdiff(sr, erp) <= 18 && cdiff(sg, egp) <= 18 && cdiff(sb, ebp) <= 18,
			  "%s %dx%d blur %d: x=%d rgb(%d,%d,%d) not linear mask (%d,%d,%d)", name, W, H, blur, x, sr, sg, sb,
			  erp, egp, ebp);
		sweep[i] = sr + sg + sb;
	}
	int tone_delta = (l0r + l0g + l0b) - (r0r + r0g + r0b);
	if (tone_delta > 30) {
		for (int i = 1; i < 5; i++) {
			CHECK(sweep[i] <= sweep[i - 1], "%s %dx%d blur %d: mask not monotonically decreasing at x=%d (%d > %d)",
				  name, W, H, blur, xs[i], sweep[i], sweep[i - 1]);
		}
	} else if (tone_delta < -30) {
		for (int i = 1; i < 5; i++) {
			CHECK(sweep[i] >= sweep[i - 1], "%s %dx%d blur %d: mask not monotonically increasing at x=%d (%d < %d)",
				  name, W, H, blur, xs[i], sweep[i], sweep[i - 1]);
		}
	}

	// Midpoint of the full-width mask sits halfway between left and right.
	int xm = denom / 2;
	int mr, mg, mb;
	get_rgb(&out, xm, H / 2, &mr, &mg, &mb);
	CHECK(cdiff(mr, (l0r + r0r) / 2) <= 12 && cdiff(mg, (l0g + r0g) / 2) <= 12 &&
			  cdiff(mb, (l0b + r0b) / 2) <= 12,
		  "%s %dx%d blur %d: midpoint x=%d rgb(%d,%d,%d) not between left(%d,%d,%d) right(%d,%d,%d)", name, W, H,
		  blur, xm, mr, mg, mb, l0r, l0g, l0b, r0r, r0g, r0b);

	// Full coverage: no black/zero holes on solid non-black covers.
	int zr, zg, zb;
	get_rgb(&out, W / 2, H / 2, &zr, &zg, &zb);
	CHECK(zr + zg + zb > 0 || (!r && !g && !b), "%s %dx%d blur %d: hole at centre", name, W, H, blur);

	cover_free(&out);
}

// Red-channel transition width of a horizontal marker edge in a vertical
// column, between fractions 25% and 75% of the two solid sides.
static int marker_edge_width(const cover_image_t *img, int x) {
	int h = (int)img->dsc.header.h;
	int top_r, g, b, bot_r;
	get_rgb(img, x, h / 8, &top_r, &g, &b);
	get_rgb(img, x, h * 7 / 8, &bot_r, &g, &b);
	int span = top_r - bot_r;
	if (span < 0) {
		span = -span;
	}
	if (span < 20) {
		return -1;
	}
	int lo = (top_r < bot_r ? top_r : bot_r) + span / 4;
	int hi = (top_r > bot_r ? top_r : bot_r) - span / 4;
	int width = 0;
	for (int y = h / 4; y < h * 3 / 4; y++) {
		int r, gg, bb;
		get_rgb(img, x, y, &r, &gg, &bb);
		if (r > lo && r < hi) {
			width++;
		}
	}
	return width;
}

static void test_markers_blur(int W, int H) {
	cover_image_t src;
	make_markers(&src);
	const int blurs[3] = {0, 50, 100};
	int left_w[3], right_w[3];
	uint16_t right_ref[3][2];
	for (int i = 0; i < 3; i++) {
		set_blur(blurs[i]);
		cover_image_t out;
		bool ok = cover_build_art_card(&src, W, H, &out);
		CHECK(ok && out.pixels, "markers blur %d %dx%d: build failed", blurs[i], W, H);
		if (!ok) {
			continue;
		}
		left_w[i] = marker_edge_width(&out, 30);
		right_w[i] = marker_edge_width(&out, W - 1);
		right_ref[i][0] = pixel565(&out, W - 1, H / 8);
		right_ref[i][1] = pixel565(&out, W - 1, H * 7 / 8);
		// (d) Both layers share the full-card geometry: the marker's vertical
		// boundary stays at the centre for every blur level (a half-width blur
		// would shift the left-side colours across the boundary).
		int tr, tg, tb, gr, gg, gb, br, bg, bb, yr, yg, yb;
		get_rgb(&out, W * 30 / 100, H / 4, &tr, &tg, &tb);
		get_rgb(&out, W * 70 / 100, H / 4, &gr, &gg, &gb);
		get_rgb(&out, W * 30 / 100, H * 3 / 4, &br, &bg, &bb);
		get_rgb(&out, W * 70 / 100, H * 3 / 4, &yr, &yg, &yb);
		CHECK(tr > tg + 10 && tr > tb + 10,
			  "markers blur %d %dx%d: top-left layer squeezed (rgb %d,%d,%d)", blurs[i], W, H, tr, tg, tb);
		CHECK(gg > gr + 10 && gg > gb + 10,
			  "markers blur %d %dx%d: top-right layer squeezed (rgb %d,%d,%d)", blurs[i], W, H, gr, gg, gb);
		CHECK(bb > br + 10 && bb > bg + 10,
			  "markers blur %d %dx%d: bottom-left layer squeezed (rgb %d,%d,%d)", blurs[i], W, H, br, bg, bb);
		CHECK(yr > yb + 10 && yg > yb + 10,
			  "markers blur %d %dx%d: bottom-right layer squeezed (rgb %d,%d,%d)", blurs[i], W, H, yr, yg, yb);
		int top_mid = -1, bot_mid = -1;
		for (int x = W / 8; x < W - W / 8; x++) {
			int r, g, b;
			get_rgb(&out, x, H / 4, &r, &g, &b);
			if (top_mid < 0 && g > r) {
				top_mid = x;
			}
			get_rgb(&out, x, H * 3 / 4, &r, &g, &b);
			if (bot_mid < 0 && r > b) {
				bot_mid = x;
			}
		}
		CHECK(top_mid >= W * 42 / 100 && top_mid <= W * 58 / 100,
			  "markers blur %d %dx%d: top layer boundary x=%d not centred", blurs[i], W, H, top_mid);
		CHECK(bot_mid >= W * 42 / 100 && bot_mid <= W * 58 / 100,
			  "markers blur %d %dx%d: bottom layer boundary x=%d not centred", blurs[i], W, H, bot_mid);
		cover_free(&out);
	}
	CHECK(left_w[0] >= 0 && left_w[1] >= 0 && left_w[2] >= 0, "markers blur %dx%d: edge not measurable", W, H);
	CHECK(left_w[0] < left_w[1] && left_w[1] < left_w[2],
		  "markers blur %dx%d: left field blur not distinguishable 0=%d 50=%d 100=%d", W, H, left_w[0], left_w[1],
		  left_w[2]);
	CHECK(left_w[2] >= left_w[1] + 4 && left_w[1] >= left_w[0] + 2,
		  "markers blur %dx%d: blur steps too close 0=%d 50=%d 100=%d", W, H, left_w[0], left_w[1], left_w[2]);
	// The right original field must stay sharp and identical at every blur.
	for (int i = 0; i < 3; i++) {
		CHECK(right_w[i] >= 0 && right_w[i] < left_w[1],
			  "markers blur %dx%d: right field blurred too much (%d vs left50 %d)", W, H, right_w[i], left_w[1]);
		CHECK(right_ref[i][0] == right_ref[0][0] && right_ref[i][1] == right_ref[0][1],
			  "markers blur %dx%d: right field changed with blur %d", W, H, blurs[i]);
	}
	printf("marker edge width %dx%d: left blur0=%d blur50=%d blur100=%d right=%d\n", W, H, left_w[0], left_w[1],
		   left_w[2], right_w[0]);
	cover_free(&src);
}

static void test_markers(int W, int H) {
	cover_image_t src;
	make_markers(&src);
	set_blur(50);
	cover_image_t out;
	bool ok = cover_build_art_card(&src, W, H, &out);
	CHECK(ok && out.pixels, "markers %dx%d: build failed", W, H);
	if (!ok) {
		cover_free(&src);
		return;
	}
	// Right field must show the original centre-cropped to W:H, orientation
	// unchanged: top-right green, bottom-right yellow from the source quadrants.
	int exp_tr[3], exp_br[3];
	{
		uint16_t ctop = rgb_to_rgb565_rounded(30, 200, 30);
		uint16_t cbot = rgb_to_rgb565_rounded(230, 220, 30);
		unpack565(ctop, &exp_tr[0], &exp_tr[1], &exp_tr[2]);
		unpack565(cbot, &exp_br[0], &exp_br[1], &exp_br[2]);
	}
	int xr = W - 20;
	int r, g, b;
	get_rgb(&out, xr, 12, &r, &g, &b);
	CHECK(cdiff(r, exp_tr[0]) <= 14 && cdiff(g, exp_tr[1]) <= 14 && cdiff(b, exp_tr[2]) <= 14,
		  "markers %dx%d: right top rgb(%d,%d,%d) not original green (%d,%d,%d)", W, H, r, g, b, exp_tr[0], exp_tr[1],
		  exp_tr[2]);
	get_rgb(&out, xr, H - 13, &r, &g, &b);
	CHECK(cdiff(r, exp_br[0]) <= 14 && cdiff(g, exp_br[1]) <= 14 && cdiff(b, exp_br[2]) <= 14,
		  "markers %dx%d: right bottom rgb(%d,%d,%d) not original yellow (%d,%d,%d)", W, H, r, g, b, exp_br[0],
		  exp_br[1], exp_br[2]);
	// Left field is blurred/toned, not left-right swapped: source top-left is
	// red, bottom-left blue; after blur the left field must remain warm on top
	// and cool at the bottom (red channel > blue on top; blue > red on bottom).
	int tr, tg, tb, br, bg, bb;
	get_rgb(&out, 30, H / 4, &tr, &tg, &tb);
	get_rgb(&out, 30, H * 3 / 4, &br, &bg, &bb);
	CHECK(tr > tb, "markers %dx%d: left top not warm (rgb %d,%d,%d)", W, H, tr, tg, tb);
	CHECK(bb > br, "markers %dx%d: left bottom not cool (rgb %d,%d,%d)", W, H, br, bg, bb);
	// Rightmost column (t=1) is the untouched original cover.
	get_rgb(&out, W - 1, 12, &r, &g, &b);
	CHECK(cdiff(r, exp_tr[0]) <= 14 && cdiff(g, exp_tr[1]) <= 14 && cdiff(b, exp_tr[2]) <= 14,
		  "markers %dx%d: right edge top rgb(%d,%d,%d) not original green (%d,%d,%d)", W, H, r, g, b, exp_tr[0],
		  exp_tr[1], exp_tr[2]);
	get_rgb(&out, W - 1, H - 13, &r, &g, &b);
	CHECK(cdiff(r, exp_br[0]) <= 14 && cdiff(g, exp_br[1]) <= 14 && cdiff(b, exp_br[2]) <= 14,
		  "markers %dx%d: right edge bottom rgb(%d,%d,%d) not original yellow (%d,%d,%d)", W, H, r, g, b,
		  exp_br[0], exp_br[1], exp_br[2]);
	cover_free(&out);
	cover_free(&src);
}

static void test_pending_retention(void) {
	// Track change with option on: previous art card stays up while the next
	// composite decodes (no flicker to the default card).
	CHECK(quickpanel_art_card_keep_pending(true, true, true, true),
		  "pending: enabled + previous art + request must keep the art card");
	// First track with no image yet: nothing to keep, default card until it lands.
	CHECK(!quickpanel_art_card_keep_pending(true, false, false, true),
		  "pending: first track without image must not keep anything");
	// Option just enabled while the square cover was on screen: that image is not
	// an art card, so it is dropped while the composite is built.
	CHECK(!quickpanel_art_card_keep_pending(true, true, false, true),
		  "pending: square cover is not an art card to retain");
	// Option off: never retain the art card.
	CHECK(!quickpanel_art_card_keep_pending(false, true, true, true),
		  "pending: option off must not keep the art card");
	// No track / no request: old art must be cleared, not left stale.
	CHECK(!quickpanel_art_card_keep_pending(true, true, true, false),
		  "pending: no new request must clear the previous art");
}

int main(void) {
	test_pending_retention();
	const int sizes[2][2] = {{450, 334}, {450, 294}};
	for (int si = 0; si < 2; si++) {
		int W = sizes[si][0], H = sizes[si][1];
		for (int bi = 0; bi < 3; bi++) {
			int blur = bi == 0 ? 0 : (bi == 1 ? 50 : 100);
			test_solid("dark", W, H, 16, 16, 16, blur, false);
			test_solid("medium", W, H, 128, 128, 128, blur, true);
			test_solid("light", W, H, 240, 240, 240, blur, true);
		}
		test_markers(W, H);
		test_markers_blur(W, H);
	}
	if (failures) {
		fprintf(stderr, "quickpanel art: %d of %d checks failed\n", failures, checks);
		return 1;
	}
	printf("quickpanel art: all %d checks passed\n", checks);
	return 0;
}
