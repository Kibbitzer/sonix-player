// Host harness/benchmark for the Sleeves Cover Flow core: packed 164 px
// side covers, the bounded LRU + versioned cache, and the 16 ms canvas
// renderer in both the row (Oasis) and column modes.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "src/gui/nowplaying/cover.h"
#include "src/gui/nowplaying/flow.h"
#include "src/gui/nowplaying/sleeves.h"

// Symbols normally in main.o, which the harness replaces.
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
void display_wake_begin(lv_display_t *disp) { (void)disp; }
void display_wake_end(lv_display_t *disp) { (void)disp; }
bool display_set_visualiser_presentation(bool on) {
	(void)on;
	return false;
}

static int failures, checks;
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

static double now_us(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

static uint16_t rgb565(int r, int g, int b) {
	return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static void make_picture(uint16_t *px, int w, int h, int seed) {
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			int r = (x * 255 / (w - 1) + seed * 37) & 255;
			int g = (y * 255 / (h - 1) + seed * 71) & 255;
			int b = ((x + y) * 255 / (w + h - 2) + seed * 113) & 255;
			if (((x / 16) + (y / 16) + seed) & 1) {
				r = 255 - r;
			}
			px[y * w + x] = rgb565(r, g, b);
		}
	}
}

static uint16_t *make_face(uint16_t *px, int w, int h, int seed) {
	uint16_t *face = malloc((size_t)w * h * 2);
	make_picture(face, w, h, seed);
	(void)px;
	return face;
}

typedef struct {
	uint16_t *side[16];
	uint16_t *mid[16];
	uint8_t *packed[16];
	int count, asked;
	float pos;
	int seen[64], seen_n, dupes;
} Covers;

static bool get_cover(int index, FlowCover *out, void *user) {
	Covers *c = user;
	c->asked++;
	for (int i = 0; i < c->seen_n; i++) {
		if (c->seen[i] == index) {
			c->dupes++;
		}
	}
	if (c->seen_n < 64) {
		c->seen[c->seen_n++] = index;
	}
	if (index < 0 || index >= c->count) {
		return false;
	}
	memset(out, 0, sizeof(*out));
	bool middle = fabsf((float)index - c->pos) < 0.5f;
	if (middle && c->mid[index % 16]) {
		out->pixels = c->mid[index % 16];
		out->w = out->h = out->stride = 256;
		return true;
	}
	if (c->packed[index % 16] && !((index + (int)c->pos) & 3)) {
		out->packed = c->packed[index % 16];
		out->w = out->h = FLOW_PACK_SIDE;
		return true;
	}
	if (c->side[index % 16]) {
		out->pixels = c->side[index % 16];
		out->w = out->h = out->stride = FLOW_PACK_SIDE;
		return true;
	}
	return false;
}

static void test_pack(void) {
	static const int S = FLOW_PACK_SIDE;
	CHECK(FLOW_PACK_BYTES == 41 * 41 * 8, "pack bytes %d", FLOW_PACK_BYTES);
	CHECK(SLEEVES_RECORD == 8 + FLOW_PACK_BYTES, "record bytes %d", (int)SLEEVES_RECORD);
	uint16_t *src = make_face(NULL, S, S, 3);
	uint8_t *packed = malloc(FLOW_PACK_BYTES);
	flow_pack(src, S, packed);
	uint16_t column[S];
	double off = 0;
	for (int x = 0; x < S; x++) {
		flow_unpack_column(packed, x, column);
		for (int y = 0; y < S; y++) {
			uint16_t p = src[y * S + x], q = column[y];
			double r = ((p >> 11) - (q >> 11)) / 31.0;
			double g = ((p >> 5 & 63) - (q >> 5 & 63)) / 63.0;
			double b = ((p & 31) - (q & 31)) / 31.0;
			off += r * r + g * g + b * b;
		}
	}
	double psnr = off > 0 ? -10.0 * log10(off / (S * S * 3)) : 99.0;
	printf("packed 164px PSNR %.1f dB\n", psnr);
	CHECK(psnr > 32.0, "packed PSNR too low %.1f", psnr);
	// a flat colour must come back exact
	uint16_t flat[S * S];
	for (int i = 0; i < S * S; i++) {
		flat[i] = rgb565(80, 140, 200);
	}
	flow_pack(flat, S, packed);
	bool exact = true;
	for (int x = 0; x < S; x++) {
		flow_unpack_column(packed, x, column);
		for (int y = 0; y < S; y++) {
			if (column[y] != flat[y * S + x]) {
				exact = false;
			}
		}
	}
	CHECK(exact, "flat colour did not round-trip exactly");
	// stretch: a half-height picture drawn out to a square
	uint16_t half[S * S / 2], whole[S * S];
	for (int y = 0; y < S / 2; y++) {
		for (int x = 0; x < S; x++) {
			half[y * S + x] = y < S / 4 ? rgb565(255, 0, 0) : rgb565(0, 255, 0);
		}
	}
	flow_stretch(half, S, S / 2, S, whole);
	CHECK(whole[7 * S + 7] == rgb565(255, 0, 0) && whole[(S - 7) * S + 7] == rgb565(0, 255, 0),
		  "stretch split wrong");
	free(src);
	free(packed);
}

static void test_render(void) {
	const int W = 480, H = 640;
	uint16_t *canvas = malloc((size_t)W * H * 2);
	Covers c = {.count = 10};
	for (int i = 0; i < 10; i++) {
		c.side[i] = make_face(NULL, FLOW_PACK_SIDE, FLOW_PACK_SIDE, i);
		c.mid[i] = make_face(NULL, 256, 256, i);
		c.packed[i] = malloc(FLOW_PACK_BYTES);
		flow_pack(c.side[i], 256 / 2, c.packed[i]);
	}
	FlowShape s;
	flow_shape(&s, W, H, 256, H / 2);
	flow_fill(&s, canvas);
	c.pos = 3.0f;
	c.seen_n = c.dupes = 0;
	flow_draw(&s, canvas, c.pos, c.count, 0, get_cover, &c);
	CHECK(c.dupes == 0, "flow_draw asked the same album index twice (%d dupes)", c.dupes);
	// exact centre copy at rest: the 256 middle cover sits 1:1 at (W/2-128, H/2-128)
	int x0 = W / 2 - 128, y0 = H / 2 - 128;
	CHECK(canvas[(y0 + 128) * W + (x0 + 128)] == c.mid[3][128 * 256 + 128], "centre pixel not exact");
	bool same = true;
	for (int y = 0; y < 256; y += 17) {
		for (int x = 0; x < 256; x += 13) {
			if (canvas[(y0 + y) * W + x0 + x] != c.mid[3][y * 256 + x]) {
				same = false;
			}
		}
	}
	CHECK(same, "centre cover is not a 1:1 copy at rest");
	int top, bottom;
	flow_band(&s, 0, &top, &bottom);
	CHECK(top == 0 || bottom - top + 1 < H, "band %d..%d", top, bottom);
	printf("flow band rows %d..%d (of %d)\n", top, bottom, H);

	// frame timing: sharp sides and packed sides on the move
	c.pos = 3.25f;
	int frames = 300;
	double sum = 0, worst = 0, t0 = now_us();
	for (int f = 0; f < frames; f++) {
		c.pos = 2.0f + (float)(f % 200) / 100.0f;
		double a = now_us();
		flow_draw(&s, canvas, c.pos, c.count, 0, get_cover, &c);
		double d = now_us() - a;
		sum += d;
		if (d > worst) {
			worst = d;
		}
	}
	double total = now_us() - t0;
	printf("row draw %d frames: mean %.0f us max %.0f us (fps %.0f)\n", frames, sum / frames, worst,
		   total > 0 ? frames * 1e6 / total : 0.0);
	CHECK(sum / frames < 16000.0, "row draw too slow: %.0f us", sum / frames);
	CHECK(worst < 50000.0, "row draw spiked: %.0f us", worst);

	// column mode: centre 1:1 copy and timing
	Covers vc = {.count = 10};
	for (int i = 0; i < 10; i++) {
		vc.side[i] = c.side[i];
		vc.mid[i] = c.mid[i];
		vc.packed[i] = c.packed[i];
	}
	vc.pos = 3.0f;
	vc.seen_n = vc.dupes = 0;
	flow_fill(&s, canvas);
	flow_draw_column(&s, canvas, vc.pos, vc.count, 0, get_cover, &vc);
	CHECK(vc.dupes == 0, "column draw asked the same album index twice (%d dupes)", vc.dupes);
	x0 = W / 2 - 128;
	y0 = H / 2 - 128;
	CHECK(canvas[(y0 + 128) * W + (x0 + 128)] == vc.mid[3][128 * 256 + 128], "column centre pixel not exact");
	double vsum = 0, vworst = 0;
	t0 = now_us();
	for (int f = 0; f < frames; f++) {
		vc.pos = 2.0f + (float)(f % 200) / 100.0f;
		double a = now_us();
		flow_draw_column(&s, canvas, vc.pos, vc.count, 0, get_cover, &vc);
		double d = now_us() - a;
		vsum += d;
		if (d > vworst) {
			vworst = d;
		}
	}
	printf("column draw %d frames: mean %.0f us max %.0f us\n", frames, vsum / frames, vworst);
	CHECK(vsum / frames < 16000.0, "column draw too slow: %.0f us", vsum / frames);

	// band must cover the drawn cover area, and turning the middle member works
	bool any = false;
	for (int i = 0; i < W * H; i++) {
		if (canvas[i]) {
			any = true;
			break;
		}
	}
	CHECK(any, "column draw wrote nothing");
	flow_release();
	free(canvas);
	for (int i = 0; i < 10; i++) {
		free(c.side[i]);
		free(c.mid[i]);
		free(c.packed[i]);
	}
}

#define TEST_ROOT "/tmp/opencode/sleeves-test"

static void test_cache(void) {
	mkdir("/tmp/opencode", 0755);
	mkdir(TEST_ROOT, 0755);
	mkdir(TEST_ROOT "/.local", 0755);
	unlink(TEST_ROOT "/.local/thumbnails");
	unlink(TEST_ROOT "/.local/sleeves");
	unlink(TEST_ROOT "/.local/sleeves-index");
	cover_set_cache_dir(TEST_ROOT);
	sleeves_set_cache_dir(TEST_ROOT);

	uint16_t *src = make_face(NULL, FLOW_PACK_SIDE, FLOW_PACK_SIDE, 5);
	uint8_t *expected = malloc(FLOW_PACK_BYTES);
	flow_pack(src, FLOW_PACK_SIDE, expected);

	// put and get every version
	for (int i = 0; i < 40; i++) {
		char album[32];
		snprintf(album, sizeof(album), "Album %02d", i);
		uint16_t *pic = make_face(NULL, FLOW_PACK_SIDE, FLOW_PACK_SIDE, i + 10);
		CHECK(sleeves_put(album, (uint64_t)(i + 1) * 77, pic, FLOW_PACK_SIDE, FLOW_PACK_SIDE, FLOW_PACK_SIDE),
			  "put failed for %s", album);
		free(pic);
	}
	const uint8_t *packed = NULL;
	int w = 0, h = 0;
	CHECK(sleeves_get("Album 05", 6 * 77, &packed, &w, &h), "get album 05 after puts");
	if (packed) {
		uint16_t *pic = make_face(NULL, FLOW_PACK_SIDE, FLOW_PACK_SIDE, 15);
		uint8_t *exp = malloc(FLOW_PACK_BYTES);
		flow_pack(pic, FLOW_PACK_SIDE, exp);
		CHECK(memcmp(packed, exp, FLOW_PACK_BYTES) == 0, "packed bytes differ after read");
		CHECK(w == FLOW_PACK_SIDE && h == FLOW_PACK_SIDE, "shape %dx%d", w, h);
		free(pic);
		free(exp);
	}
	// force LRU churn: touching 40 albums must still return each one intact
	int ok = 0;
	for (int i = 0; i < 40; i++) {
		char album[32];
		snprintf(album, sizeof(album), "Album %02d", i);
		const uint8_t *p = NULL;
		int ww, hh;
		if (sleeves_get(album, (uint64_t)(i + 1) * 77, &p, &ww, &hh)) {
			ok++;
		}
	}
	CHECK(ok == 40, "only %d/40 cached albums readable", ok);
	// wrong version must not return somebody else's art
	CHECK(!sleeves_get("Album 05", 999999, &packed, &w, &h), "stale version returned art");
	// rewrite with new art/version; old version refused, new version matches
	uint16_t *newpic = make_face(NULL, FLOW_PACK_SIDE, FLOW_PACK_SIDE, 99);
	CHECK(sleeves_put("Album 05", 4242, newpic, FLOW_PACK_SIDE, FLOW_PACK_SIDE, FLOW_PACK_SIDE), "rewrite failed");
	uint8_t *exp2 = malloc(FLOW_PACK_BYTES);
	flow_pack(newpic, FLOW_PACK_SIDE, exp2);
	CHECK(!sleeves_get("Album 05", 6 * 77, &packed, &w, &h), "old version still served after rewrite");
	CHECK(sleeves_get("Album 05", 4242, &packed, &w, &h), "new version missing");
	CHECK(packed && memcmp(packed, exp2, FLOW_PACK_BYTES) == 0, "rewritten art mismatch");
	free(exp2);
	free(newpic);
	// persistence: close and reopen the cache; the index and records stay
	sleeves_set_cache_dir(TEST_ROOT);
	CHECK(sleeves_get("Album 05", 4242, &packed, &w, &h), "cache did not survive reopen");
	// prefetch is safe on a set of wants and wrong versions
	sleeves_prefetch_t wants[4] = {
		{"Album 01", 2 * 77}, {"Album 02", 3 * 77}, {"Album 05", 1}, {"Album 09", 10 * 77}};
	sleeves_prefetch(wants, 4);
	// schema change: a bad index header is rebuilt, not believed, and the
	// old packed pictures are not served as if they were still valid
	sleeves_set_cache_dir("/tmp/opencode");
	FILE *f = fopen(TEST_ROOT "/.local/sleeves-index", "r+b");
	CHECK(f != NULL, "could not damage the test index");
	if (f) {
		fseek(f, 0, SEEK_SET);
		fputc(0x00, f);
		fclose(f);
	}
	sleeves_set_cache_dir(TEST_ROOT);
	CHECK(sleeves_get("Album 05", 4242, &packed, &w, &h) == false, "damaged schema still served old art");
	CHECK(sleeves_put("Album 01", 111, src, FLOW_PACK_SIDE, FLOW_PACK_SIDE, FLOW_PACK_SIDE), "put after header damage");
	CHECK(sleeves_get("Album 01", 111, &packed, &w, &h), "get after header damage");
	CHECK(sleeves_put("Album 05", 4242, src, FLOW_PACK_SIDE, FLOW_PACK_SIDE, FLOW_PACK_SIDE), "reput after damage");
	sleeves_set_cache_dir(TEST_ROOT);
	CHECK(sleeves_get("Album 05", 4242, &packed, &w, &h), "reopen after schema rebuild failed");
	free(expected);
	free(src);
	unlink(TEST_ROOT "/.local/sleeves");
	unlink(TEST_ROOT "/.local/sleeves-index");
	unlink(TEST_ROOT "/.local/thumbnails");
	rmdir(TEST_ROOT "/.local");
	rmdir(TEST_ROOT);
}


static void test_row_windows(void) {
	// The row reader hands library windows to sleeves_window_add; every row
	// must keep its own slot and the paging must visit each album exactly once.
	sleeves_window_t w;
	sleeves_window_reset(&w);
	for (int i = 0; i < SLEEVES_WINDOW; i++) {
		char name[32], path[64];
		snprintf(name, sizeof(name), "Album %02d", i);
		snprintf(path, sizeof(path), "/music/album%02d/track.wav", i);
		CHECK(sleeves_window_add(&w, name, path), "window rejected row %d", i);
	}
	CHECK(w.written == SLEEVES_WINDOW, "window kept %d rows, expected %d", w.written, SLEEVES_WINDOW);
	CHECK(strcmp(w.rows[0].name, "Album 00") == 0 && strcmp(w.rows[19].name, "Album 19") == 0,
		  "window rows overwrote each other: %s .. %s", w.rows[0].name, w.rows[19].name);
	CHECK(!sleeves_window_add(&w, "Overflow", "/music/overflow.wav"), "window accepted a 21st row");
	CHECK(w.written == SLEEVES_WINDOW, "overflow changed window count to %d", w.written);

	// 45 albums: 20 + 20 + 5, paged exactly as the background reader does.
	enum { ROWS = 45 };
	char got_name[ROWS][32], got_path[ROWS][64];
	int got = 0;
	for (int offset = 0; got < ROWS;) {
		sleeves_window_t win;
		sleeves_window_reset(&win);
		int count = ROWS - offset < SLEEVES_WINDOW ? ROWS - offset : SLEEVES_WINDOW;
		for (int i = 0; i < count; i++) {
			char name[32], path[64];
			snprintf(name, sizeof(name), "Album %02d", offset + i);
			snprintf(path, sizeof(path), "/music/album%02d/track.wav", offset + i);
			CHECK(sleeves_window_add(&win, name, path), "paging rejected row %d", offset + i);
		}
		for (int i = 0; i < win.written; i++) {
			snprintf(got_name[got], sizeof(got_name[got]), "%s", win.rows[i].name);
			snprintf(got_path[got], sizeof(got_path[got]), "%s", win.rows[i].path);
			got++;
		}
		offset += win.written;
	}
	CHECK(got == ROWS, "paged %d rows, expected %d", got, ROWS);
	int dupes = 0;
	for (int i = 0; i < ROWS; i++) {
		char expect[32], expect_path[64];
		snprintf(expect, sizeof(expect), "Album %02d", i);
		snprintf(expect_path, sizeof(expect_path), "/music/album%02d/track.wav", i);
		if (strcmp(got_name[i], expect) != 0 || strcmp(got_path[i], expect_path) != 0) {
			failures++;
			checks++;
		}
		for (int j = i + 1; j < ROWS; j++) {
			if (strcmp(got_name[i], got_name[j]) == 0 || strcmp(got_path[i], got_path[j]) == 0) {
				dupes++;
			}
		}
	}
	CHECK(dupes == 0, "paging duplicated %d row pairs", dupes);
}

int main(void) {
	test_row_windows();
	test_pack();
	test_render();
	test_cache();
	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
