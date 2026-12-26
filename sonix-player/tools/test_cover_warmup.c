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

	const int sizes[] = {210, 134, 72};
	CHECK(cover_thumb_warm(TEST_ROOT "/track.mp3", sizes, 3), "warm-up failed on a track with a cover");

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

	// Persistence: closing and reopening the cache still answers from disk.
	cover_set_cache_dir(TEST_ROOT);
	cover_image_t again;
	memset(&again, 0, sizeof(again));
	CHECK(cover_thumb_cached(TEST_ROOT "/track.mp3", 210, &again), "warmed thumbnail did not survive reopen");
	cover_free(&again);

	// A second warm pass finds everything cached and does not fail.
	CHECK(cover_thumb_warm(TEST_ROOT "/track.mp3", sizes, 3), "second warm-up failed");

	// No artwork: remembered as a miss, and no preview is invented.
	CHECK(!cover_thumb_warm(TEST_ROOT "/empty/empty.mp3", sizes, 3), "warm-up claimed artwork for an empty track");
	cover_image_t none;
	memset(&none, 0, sizeof(none));
	CHECK(!cover_thumb_cached(TEST_ROOT "/empty/empty.mp3", 210, &none), "empty track produced a cached image");
	CHECK(!cover_load_player_preview(TEST_ROOT "/empty/empty.mp3", 360, &none), "empty track produced a preview");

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
