// Host harness for the background cover warm-up and player preview:
// one source decode fills every common thumbnail size, the rows persist in
// the on-disk cache across a reopen, a cached thumbnail gives an instant
// player preview, and a track without artwork is remembered as such.
//
// Includes cover.c (so cover.o is left out) and supplies its own main().

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "src/gui/nowplaying/cover.c"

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

static double now_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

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

#define TEST_ROOT "/tmp/opencode/cover-warmup-test"

static uint32_t crc_table[256];

static void crc_init(void) {
	for (uint32_t n = 0; n < 256; n++) {
		uint32_t c = n;
		for (int k = 0; k < 8; k++) {
			c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
		}
		crc_table[n] = c;
	}
}

static uint32_t crc32_buf(const uint8_t *data, size_t len) {
	uint32_t c = 0xFFFFFFFFu;
	for (size_t i = 0; i < len; i++) {
		c = crc_table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
	}
	return c ^ 0xFFFFFFFFu;
}

static void put_be32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void png_chunk(FILE *f, const char type[4], const uint8_t *data, uint32_t len) {
	uint8_t hdr[8];
	put_be32(hdr, len);
	memcpy(hdr + 4, type, 4);
	fwrite(hdr, 1, 8, f);
	if (len) {
		fwrite(data, 1, len, f);
	}
	uint8_t *crcbuf = malloc(len + 4);
	memcpy(crcbuf, type, 4);
	if (len) {
		memcpy(crcbuf + 4, data, len);
	}
	put_be32(hdr, crc32_buf(crcbuf, len + 4));
	free(crcbuf);
	fwrite(hdr, 1, 4, f);
}

static bool write_test_png(const char *path, int w, int h) {
	FILE *f = fopen(path, "wb");
	if (!f) {
		return false;
	}
	static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
	fwrite(sig, 1, sizeof(sig), f);
	uint8_t ihdr[13];
	put_be32(ihdr, (uint32_t)w);
	put_be32(ihdr + 4, (uint32_t)h);
	ihdr[8] = 8;  // bit depth
	ihdr[9] = 2;  // RGB
	ihdr[10] = 0; // deflate
	ihdr[11] = 0;
	ihdr[12] = 0;
	png_chunk(f, "IHDR", ihdr, sizeof(ihdr));

	size_t row = 1 + (size_t)w * 3;
	size_t raw_len = row * (size_t)h;
	uint8_t *raw = malloc(raw_len);
	for (int y = 0; y < h; y++) {
		uint8_t *r = raw + (size_t)y * row;
		r[0] = 0;
		for (int x = 0; x < w; x++) {
			r[1 + x * 3 + 0] = (uint8_t)(x * 255 / (w - 1));
			r[1 + x * 3 + 1] = (uint8_t)(y * 255 / (h - 1));
			r[1 + x * 3 + 2] = (uint8_t)((x + y) & 0xFF);
		}
	}
	// zlib stream with stored deflate blocks (each at most 65535 bytes).
	size_t blocks = (raw_len + 65534) / 65535;
	size_t zlen = 2 + blocks * 5 + raw_len + 4;
	uint8_t *z = malloc(zlen);
	size_t o = 0;
	z[o++] = 0x78;
	z[o++] = 0x01;
	size_t done = 0;
	while (done < raw_len) {
		size_t chunk = raw_len - done;
		if (chunk > 65535) {
			chunk = 65535;
		}
		bool last = done + chunk == raw_len;
		z[o++] = last ? 0x01 : 0x00;
		z[o++] = (uint8_t)(chunk & 0xFF);
		z[o++] = (uint8_t)((chunk >> 8) & 0xFF);
		z[o++] = (uint8_t)(~chunk & 0xFF);
		z[o++] = (uint8_t)((~chunk >> 8) & 0xFF);
		memcpy(z + o, raw + done, chunk);
		o += chunk;
		done += chunk;
	}
	uint32_t a = 1, b = 0;
	for (size_t i = 0; i < raw_len; i++) {
		a = (a + raw[i]) % 65521u;
		b = (b + a) % 65521u;
	}
	put_be32(z + o, (b << 16) | a);
	o += 4;
	png_chunk(f, "IDAT", z, (uint32_t)o);
	png_chunk(f, "IEND", NULL, 0);
	free(z);
	free(raw);
	fclose(f);
	return true;
}

int main(void) {
	crc_init();
	mkdir("/tmp/opencode", 0755);
	mkdir(TEST_ROOT, 0755);
	mkdir(TEST_ROOT "/.local", 0755);
	remove(TEST_ROOT "/.local/thumbnails");
	remove(TEST_ROOT "/cover.png");
	remove(TEST_ROOT "/track.mp3");
	remove(TEST_ROOT "/empty/empty.mp3");

	CHECK(write_test_png(TEST_ROOT "/cover.png", 256, 256), "could not write test png");
	FILE *t = fopen(TEST_ROOT "/track.mp3", "wb");
	if (t) {
		fclose(t);
	}
	mkdir(TEST_ROOT "/empty", 0755);
	remove(TEST_ROOT "/empty/empty.mp3");
	FILE *e = fopen(TEST_ROOT "/empty/empty.mp3", "wb");
	if (e) {
		fclose(e);
	}

	cover_set_cache_dir(TEST_ROOT);

	const int sizes[] = {72, 164, 210, 256};
	CHECK(cover_thumb_warm(TEST_ROOT "/track.mp3", sizes, 4), "warm-up failed on a track with a cover");

	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		cover_image_t img;
		memset(&img, 0, sizeof(img));
		bool hit = cover_thumb_cached(TEST_ROOT "/track.mp3", sizes[i], &img);
		CHECK(hit, "warmed size %d not cached", sizes[i]);
		if (hit) {
			CHECK((int)img.dsc.header.w == sizes[i] && (int)img.dsc.header.h == sizes[i],
				  "warmed size %d has wrong dimensions %dx%d", sizes[i], (int)img.dsc.header.w,
				  (int)img.dsc.header.h);
			cover_free(&img);
		}
	}

	// A cached thumbnail gives the player an instant preview at its own size.
	cover_image_t preview;
	memset(&preview, 0, sizeof(preview));
	CHECK(cover_load_player_preview(TEST_ROOT "/track.mp3", 360, &preview), "player preview missing");
	if (preview.pixels) {
		CHECK((int)preview.dsc.header.w == 360 && (int)preview.dsc.header.h == 360,
			  "preview dimensions %dx%d", (int)preview.dsc.header.w, (int)preview.dsc.header.h);
		cover_free(&preview);
	}

	// The Sleeves/Cover Flow 164 px cache entry and a decode-free preview
	// scaled from it: the list finds the same shared thumbnail database.
	cover_image_t sleeves_img;
	memset(&sleeves_img, 0, sizeof(sleeves_img));
	double s0 = now_ns();
	bool got_sleeves = cover_thumb_load(TEST_ROOT "/track.mp3", false, 164, &sleeves_img);
	double s1 = now_ns();
	CHECK(got_sleeves, "shared sleeves 164 px lookup missing");
	if (got_sleeves) {
		CHECK((int)sleeves_img.dsc.header.w == 164 && (int)sleeves_img.dsc.header.h == 164,
			  "sleeves image size %dx%d", (int)sleeves_img.dsc.header.w, (int)sleeves_img.dsc.header.h);
		cover_free(&sleeves_img);
	}
	cover_image_t scaled;
	memset(&scaled, 0, sizeof(scaled));
	double pv0 = now_ns();
	bool got_scaled = cover_thumb_preview(TEST_ROOT "/track.mp3", 100, &scaled);
	double pv1 = now_ns();
	CHECK(got_scaled, "preview scaled from shared cache missing");
	if (got_scaled) {
		CHECK((int)scaled.dsc.header.w == 100 && (int)scaled.dsc.header.h == 100, "scaled preview size %dx%d",
			  (int)scaled.dsc.header.w, (int)scaled.dsc.header.h);
		cover_free(&scaled);
	}
	CHECK((pv1 - pv0) / 1e6 < 50.0, "cached preview took %.2f ms", (pv1 - pv0) / 1e6);
	printf("[bench] shared 164 px read %.2f ms, cached preview %.2f ms\n", (s1 - s0) / 1e6, (pv1 - pv0) / 1e6);

	// Persistence: closing and reopening the cache still answers from disk.
	cover_set_cache_dir(TEST_ROOT);
	cover_image_t again;
	memset(&again, 0, sizeof(again));
	CHECK(cover_thumb_cached(TEST_ROOT "/track.mp3", 210, &again), "warmed thumbnail did not survive reopen");
	cover_free(&again);

	// A second warm pass finds everything cached and does not fail.
	CHECK(cover_thumb_warm(TEST_ROOT "/track.mp3", sizes, 4), "second warm-up failed");

	// No artwork: remembered as a miss, and no preview is invented.
	CHECK(!cover_thumb_warm(TEST_ROOT "/empty/empty.mp3", sizes, 4), "warm-up claimed artwork for an empty track");
	cover_image_t none;
	memset(&none, 0, sizeof(none));
	CHECK(!cover_thumb_cached(TEST_ROOT "/empty/empty.mp3", 210, &none), "empty track produced a cached image");
	CHECK(!cover_load_player_preview(TEST_ROOT "/empty/empty.mp3", 360, &none), "empty track produced a preview");

	// R448: the neighbouring tracks' covers are precached warm, over the whole
	// size set the background warm-up uses, so prev/next land from cache.
	mkdir(TEST_ROOT "/prev", 0755);
	mkdir(TEST_ROOT "/next", 0755);
	remove(TEST_ROOT "/pf/cover.png");
	remove(TEST_ROOT "/pf/pf.mp3");
	rmdir(TEST_ROOT "/pf");
	remove(TEST_ROOT "/prev/cover.png");
	remove(TEST_ROOT "/prev/prev.mp3");
	remove(TEST_ROOT "/next/cover.png");
	remove(TEST_ROOT "/next/prev.mp3");
	remove(TEST_ROOT "/next/next.mp3");
	CHECK(write_test_png(TEST_ROOT "/prev/cover.png", 256, 256), "could not write prev png");
	CHECK(write_test_png(TEST_ROOT "/next/cover.png", 192, 192), "could not write next png");
	FILE *pn = fopen(TEST_ROOT "/prev/prev.mp3", "wb");
	if (pn) {
		fclose(pn);
	}
	FILE *nn = fopen(TEST_ROOT "/next/next.mp3", "wb");
	if (nn) {
		fclose(nn);
	}
	const int warm_all[] = {256, 210, 164, 134, 72, 64};
	double t0 = now_ns();
	bool pwarm = cover_thumb_warm(TEST_ROOT "/prev/prev.mp3", warm_all, 6);
	double t1 = now_ns();
	bool nwarm = cover_thumb_warm(TEST_ROOT "/next/next.mp3", warm_all, 6);
	double t2 = now_ns();
	CHECK(pwarm, "prev cover did not precache");
	CHECK(nwarm, "next cover did not precache");
	for (size_t i = 0; i < sizeof(warm_all) / sizeof(warm_all[0]); i++) {
		cover_image_t img;
		memset(&img, 0, sizeof(img));
		CHECK(cover_thumb_cached(TEST_ROOT "/prev/prev.mp3", warm_all[i], &img), "prev size %d not warm", warm_all[i]);
		if (img.pixels) {
			CHECK((int)img.dsc.header.w == warm_all[i], "prev size %d cached as %d", warm_all[i],
				  (int)img.dsc.header.w);
			cover_free(&img);
		}
		memset(&img, 0, sizeof(img));
		CHECK(cover_thumb_cached(TEST_ROOT "/next/next.mp3", warm_all[i], &img), "next size %d not warm", warm_all[i]);
		if (img.pixels) {
			cover_free(&img);
		}
	}

	// Player prefetch: one decode makes the full cover and every shared
	// thumbnail size for the neighbour; the next request comes from cache.
	mkdir(TEST_ROOT "/pf", 0755);
	remove(TEST_ROOT "/pf/cover.png");
	remove(TEST_ROOT "/pf/pf.mp3");
	CHECK(write_test_png(TEST_ROOT "/pf/cover.png", 256, 256), "could not write pf png");
	FILE *pff = fopen(TEST_ROOT "/pf/pf.mp3", "wb");
	if (pff) {
		fclose(pff);
	}
	const int pf_sizes[] = {210, 164, 256, 72, 134, 64};
	unsigned decodes_before = cover_build_count;
	cover_prefetch_player(TEST_ROOT "/pf/pf.mp3", 360, 360, pf_sizes, 6);
	CHECK(cover_build_count - decodes_before == 1, "prefetch used %u source decodes, expected 1",
		  cover_build_count - decodes_before);
	cover_image_t pf_first, pf_second;
	memset(&pf_first, 0, sizeof(pf_first));
	memset(&pf_second, 0, sizeof(pf_second));
	unsigned decodes_cached = cover_build_count;
	CHECK(cover_load_player_images(TEST_ROOT "/pf/pf.mp3", 360, 360, &pf_first, 0, 0, NULL),
		  "prefetch did not keep the player cover");
	if (pf_first.pixels) {
		CHECK((int)pf_first.dsc.header.w == 360 && (int)pf_first.dsc.header.h == 360,
			  "prefetched cover size %dx%d", (int)pf_first.dsc.header.w, (int)pf_first.dsc.header.h);
		cover_free(&pf_first);
	}
	CHECK(cover_build_count == decodes_cached, "prefetched cover needed a second decode");
	for (size_t i = 0; i < sizeof(pf_sizes) / sizeof(pf_sizes[0]); i++) {
		cover_image_t pf_thumb;
		memset(&pf_thumb, 0, sizeof(pf_thumb));
		CHECK(cover_thumb_cached(TEST_ROOT "/pf/pf.mp3", pf_sizes[i], &pf_thumb),
			  "prefetch thumb %d missing", pf_sizes[i]);
		if (pf_thumb.pixels) {
			CHECK((int)pf_thumb.dsc.header.w == pf_sizes[i], "prefetch thumb %d cached as %d", pf_sizes[i],
				  (int)pf_thumb.dsc.header.w);
			cover_free(&pf_thumb);
		}
	}
	unsigned decodes_repeat = cover_build_count;
	cover_prefetch_player(TEST_ROOT "/pf/pf.mp3", 360, 360, pf_sizes, 6);
	CHECK(cover_build_count == decodes_repeat, "repeat prefetch decoded again");
	cover_prefetch_player(TEST_ROOT "/next/next.mp3", 360, 360, warm_all, 6);
	cover_image_t pf_cover, pf_backdrop;
	memset(&pf_cover, 0, sizeof(pf_cover));
	memset(&pf_backdrop, 0, sizeof(pf_backdrop));
	double pf0 = now_ns();
	bool got_pf = cover_load_player_images(TEST_ROOT "/next/next.mp3", 360, 360, &pf_cover, 0, 0, NULL);
	double pf1 = now_ns();
	CHECK(got_pf, "prefetched player cover missing");
	if (got_pf) {
		CHECK((int)pf_cover.dsc.header.w == 360 && (int)pf_cover.dsc.header.h == 360,
			  "prefetched player cover size %dx%d", (int)pf_cover.dsc.header.w, (int)pf_cover.dsc.header.h);
		cover_free(&pf_cover);
	}
	printf("[bench] prefetched player cover hit %.2f ms\n", (pf1 - pf0) / 1e6);

	// Low-res impostor first frame: with the cache warm, the player asks for
	// its box and a frame comes back instantly (no decode on the UI path).
	cover_image_t imp;
	memset(&imp, 0, sizeof(imp));
	double f0 = now_ns();
	bool got_imp = cover_load_player_preview(TEST_ROOT "/next/next.mp3", 72, &imp);
	double f1 = now_ns();
	CHECK(got_imp, "warm next gave no first-frame impostor");
	if (got_imp) {
		CHECK((int)imp.dsc.header.w == 72 && (int)imp.dsc.header.h == 72, "impostor size %dx%d",
			  (int)imp.dsc.header.w, (int)imp.dsc.header.h);
		CHECK(imp.pixels != NULL, "impostor has no pixels");
	}
	double imp_ms = (f1 - f0) / 1e6;
	printf("[bench] first-frame impostor from warm cache: %.2f ms\n", imp_ms);
	CHECK(imp_ms < 50.0, "first-frame impostor took %.2f ms (not instant from warm cache)", imp_ms);

	// Sharp swap, no blank: back-to-back box loads (the swap window asks the
	// cache twice) must both return pixels of the exact size.
	cover_image_t sw1, sw2;
	memset(&sw1, 0, sizeof(sw1));
	memset(&sw2, 0, sizeof(sw2));
	CHECK(cover_load_player_preview(TEST_ROOT "/next/next.mp3", 256, &sw1), "swap load 1 blank");
	CHECK(cover_load_player_preview(TEST_ROOT "/next/next.mp3", 256, &sw2), "swap load 2 blank");
	if (sw1.pixels && sw2.pixels) {
		CHECK((int)sw1.dsc.header.w == 256 && (int)sw2.dsc.header.w == 256, "swap loads sized %d/%d",
			  (int)sw1.dsc.header.w, (int)sw2.dsc.header.w);
	}
	cover_free(&sw1);
	cover_free(&sw2);
	if (imp.pixels) {
		cover_free(&imp);
	}
	printf("[bench] prev precache %.2f ms, next precache %.2f ms (cold decodes)\n", (t1 - t0) / 1e6, (t2 - t1) / 1e6);
	// Only the 164 px shared cache warms: the player preview still finds it
	// (candidates now include 164) without another source decode.
	mkdir(TEST_ROOT "/only164", 0755);
	remove(TEST_ROOT "/only164/cover.png");
	remove(TEST_ROOT "/only164/only.mp3");
	CHECK(write_test_png(TEST_ROOT "/only164/cover.png", 200, 200), "could not write only164 png");
	FILE *o = fopen(TEST_ROOT "/only164/only.mp3", "wb");
	if (o) {
		fclose(o);
	}
	const int only164[] = {164};
	CHECK(cover_thumb_warm(TEST_ROOT "/only164/only.mp3", only164, 1), "164-only warm failed");
	cover_image_t only_prev;
	memset(&only_prev, 0, sizeof(only_prev));
	CHECK(cover_load_player_preview(TEST_ROOT "/only164/only.mp3", 360, &only_prev),
		  "player preview did not use the 164 px cache");
	if (only_prev.pixels) {
		CHECK((int)only_prev.dsc.header.w == 360 && (int)only_prev.dsc.header.h == 360,
			  "164-only preview size %dx%d", (int)only_prev.dsc.header.w, (int)only_prev.dsc.header.h);
		cover_free(&only_prev);
	}
	// List rows reuse that shared 164 px warm entry: a sibling track of the
	// same cover gets a 72 px preview from the worker, then the sharp load
	// takes the cached picture without decoding it again.
	mkdir(TEST_ROOT "/shared", 0755);
	remove(TEST_ROOT "/shared/cover.png");
	remove(TEST_ROOT "/shared/a.mp3");
	remove(TEST_ROOT "/shared/b.mp3");
	CHECK(write_test_png(TEST_ROOT "/shared/cover.png", 200, 200), "could not write shared png");
	FILE *sa = fopen(TEST_ROOT "/shared/a.mp3", "wb");
	if (sa) {
		fclose(sa);
	}
	FILE *sb = fopen(TEST_ROOT "/shared/b.mp3", "wb");
	if (sb) {
		fclose(sb);
	}
	CHECK(cover_thumb_warm(TEST_ROOT "/shared/a.mp3", only164, 1), "shared a 164 warm failed");
	cover_image_t list_prev;
	memset(&list_prev, 0, sizeof(list_prev));
	CHECK(cover_thumb_preview_source(TEST_ROOT "/shared/b.mp3", 72, &list_prev),
		  "sibling track preview did not reuse the shared picture cache");
	if (list_prev.pixels) {
		CHECK((int)list_prev.dsc.header.w == 72 && (int)list_prev.dsc.header.h == 72,
			  "list preview size %dx%d", (int)list_prev.dsc.header.w, (int)list_prev.dsc.header.h);
		cover_free(&list_prev);
	}
	cover_image_t list_fast;
	memset(&list_fast, 0, sizeof(list_fast));
	CHECK(cover_thumb_load(TEST_ROOT "/shared/b.mp3", false, 72, &list_fast),
		  "sibling sharp load missed the shared picture cache");
	if (list_fast.pixels) {
		CHECK((int)list_fast.dsc.header.w == 72 && (int)list_fast.dsc.header.h == 72,
			  "shared sharp size %dx%d", (int)list_fast.dsc.header.w, (int)list_fast.dsc.header.h);
		cover_free(&list_fast);
	}
	cover_image_t warmed_out;
	memset(&warmed_out, 0, sizeof(warmed_out));
	const int sleeve_list[] = {164, 72};
	CHECK(cover_thumb_warm_cover(TEST_ROOT "/shared/a.mp3", sleeve_list, 2, 164, &warmed_out) &&
			  warmed_out.pixels != NULL,
		  "warm_cover did not hand back its 164 px picture");
	if (warmed_out.pixels) {
		CHECK((int)warmed_out.dsc.header.w == 164 && (int)warmed_out.dsc.header.h == 164,
			  "warm_cover out size %dx%d", (int)warmed_out.dsc.header.w, (int)warmed_out.dsc.header.h);
		cover_free(&warmed_out);
	}
	cover_image_t warm_derived;
	memset(&warm_derived, 0, sizeof(warm_derived));
	const int seventy_two[] = {72};
	CHECK(cover_thumb_warm(TEST_ROOT "/shared/a.mp3", seventy_two, 1), "72 warm from 164 failed");
	CHECK(cover_thumb_cached(TEST_ROOT "/shared/a.mp3", 72, &warm_derived),
		  "derived 72 cache entry missing");
	if (warm_derived.pixels) {
		cover_free(&warm_derived);
	}
	remove(TEST_ROOT "/shared/cover.png");
	remove(TEST_ROOT "/shared/a.mp3");
	remove(TEST_ROOT "/shared/b.mp3");
	rmdir(TEST_ROOT "/shared");

	remove(TEST_ROOT "/only164/cover.png");
	remove(TEST_ROOT "/only164/only.mp3");
	rmdir(TEST_ROOT "/only164");

	// Re-warm pass is pure cache: much faster than the cold precache.
	double t3 = now_ns();
	CHECK(cover_thumb_warm(TEST_ROOT "/next/next.mp3", warm_all, 6), "next re-warm failed");
	double t4 = now_ns();
	printf("[bench] re-warm from cache: %.2f ms\n", (t4 - t3) / 1e6);
	CHECK((t4 - t3) < (t2 - t1), "cached re-warm (%.2f ms) not faster than cold precache (%.2f ms)", (t4 - t3) / 1e6,
		  (t2 - t1) / 1e6);

	remove(TEST_ROOT "/pf/cover.png");
	remove(TEST_ROOT "/pf/pf.mp3");
	rmdir(TEST_ROOT "/pf");
	remove(TEST_ROOT "/prev/cover.png");
	remove(TEST_ROOT "/prev/prev.mp3");
	remove(TEST_ROOT "/next/cover.png");
	remove(TEST_ROOT "/next/next.mp3");
	rmdir(TEST_ROOT "/prev");
	rmdir(TEST_ROOT "/next");
	remove(TEST_ROOT "/.local/thumbnails");
	remove(TEST_ROOT "/cover.png");
	remove(TEST_ROOT "/track.mp3");
	remove(TEST_ROOT "/empty/empty.mp3");
	rmdir(TEST_ROOT "/empty");
	rmdir(TEST_ROOT "/.local");
	rmdir(TEST_ROOT);
	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
