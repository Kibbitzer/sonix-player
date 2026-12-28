// Host harness for P5.3 Smart Mix offline: deterministic shuffle, closed
// library returns no tracks, and deterministic repeat generation helper.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lvgl/lvgl.h"
#include "src/system/core/config.h"
#include "src/system/library/library.h"
#include "src/system/library/metadata.h"
#include "src/system/library/playlists.h"
#include "src/system/library/smartmix.h"
#include "src/system/tagmanager/tagwrite.h"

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


static void put_be32(unsigned char *p, unsigned n) {
	p[0] = (unsigned char)(n >> 24);
	p[1] = (unsigned char)(n >> 16);
	p[2] = (unsigned char)(n >> 8);
	p[3] = (unsigned char)n;
}

static size_t id3_frame(unsigned char *out, const char *id, const char *value) {
	size_t len = strlen(value);
	memcpy(out, id, 4);
	put_be32(out + 4, (unsigned)(len + 1));
	out[8] = 0;
	out[9] = 0;
	out[10] = 0;
	memcpy(out + 11, value, len);
	return 10 + len + 1;
}

static bool write_mp3(const char *path, const char *title, const char *artist, const char *album, const char *genre,
			  const char *year, const char *track) {
	unsigned char frames[1024];
	size_t n = 0;
	n += id3_frame(frames + n, "TIT2", title);
	n += id3_frame(frames + n, "TPE1", artist);
	n += id3_frame(frames + n, "TALB", album);
	n += id3_frame(frames + n, "TCON", genre);
	n += id3_frame(frames + n, "TDRC", year);
	n += id3_frame(frames + n, "TRCK", track);
	unsigned char header[10] = {'I', 'D', '3', 3, 0, 0};
	put_be32(header + 6, (unsigned)n);
	header[6] = (unsigned char)((n >> 21) & 0x7f);
	header[7] = (unsigned char)((n >> 14) & 0x7f);
	header[8] = (unsigned char)((n >> 7) & 0x7f);
	header[9] = (unsigned char)(n & 0x7f);
	FILE *f = fopen(path, "wb");
	if (!f) {
		return false;
	}
	unsigned char audio[64] = {0xff, 0xfb, 0x90, 0x00};
	bool ok = fwrite(header, 1, sizeof(header), f) == sizeof(header) && fwrite(frames, 1, n, f) == n &&
			  fwrite(audio, 1, sizeof(audio), f) == sizeof(audio);
	fclose(f);
	return ok;
}

static bool make_track(const char *dir, int i, const char *genre, const char *artist, const char *album,
			   const char *year) {
	char path[512];
	char title[32], track[16];
	snprintf(path, sizeof(path), "%s/t%02d.mp3", dir, i);
	snprintf(title, sizeof(title), "Track %02d", i);
	snprintf(track, sizeof(track), "%d", i + 1);
	return write_mp3(path, title, artist, album, genre, year, track);
}

static void wait_scan(void) {
	for (int i = 0; i < 5000 && library_scan_running(); i++) {
		usleep(2 * 1000);
	}
}

static int failures;
static int checks;
#define CHECK(cond, ...)                                                                                               \
	do {                                                                                                               \
		checks++;                                                                                                      \
		if (!(cond)) {                                                                                                 \
			fprintf(stderr, "FAIL: ");                                                                                 \
			fprintf(stderr, __VA_ARGS__);                                                                              \
			fprintf(stderr, "\n");                                                                                     \
			failures++;                                                                                                \
		}                                                                                                              \
	} while (0)

int main(void) {
	char a[SMARTMIX_MAX][SMARTMIX_PATH_MAX];
	char b[SMARTMIX_MAX][SMARTMIX_PATH_MAX];
	for (int i = 0; i < SMARTMIX_MAX; i++) {
		snprintf(a[i], sizeof(a[i]), "/music/%02d.mp3", i);
		snprintf(b[i], sizeof(b[i]), "/music/%02d.mp3", i);
	}
	smartmix_shuffle(a, SMARTMIX_MAX, 12345);
	smartmix_shuffle(b, SMARTMIX_MAX, 12345);
	bool same = true, permuted = false;
	bool seen[SMARTMIX_MAX] = {false};
	for (int i = 0; i < SMARTMIX_MAX; i++) {
		if (strcmp(a[i], b[i]) != 0) {
			same = false;
		}
		int idx = -1;
		if (sscanf(a[i], "/music/%d.mp3", &idx) == 1 && idx >= 0 && idx < SMARTMIX_MAX) {
			if (idx != i) {
				permuted = true;
			}
			CHECK(!seen[idx], "duplicate %d after shuffle", idx);
			seen[idx] = true;
		}
	}
	CHECK(same, "same seed produced different order");
	CHECK(permuted, "shuffle did not move anything");
	for (int i = 0; i < SMARTMIX_MAX; i++) {
		CHECK(seen[i], "missing track %d after shuffle", i);
	}
	// Shuffle must be deterministic and different for another seed on 30 items
	// (not guaranteed non-identical for every pair of seeds, so just check it
	// still preserves the permutation).
	char c[SMARTMIX_MAX][SMARTMIX_PATH_MAX];
	for (int i = 0; i < SMARTMIX_MAX; i++) {
		snprintf(c[i], sizeof(c[i]), "/music/%02d.mp3", i);
	}
	smartmix_shuffle(c, SMARTMIX_MAX, 999);
	for (int i = 0; i < SMARTMIX_MAX; i++) {
		seen[i] = false;
	}
	for (int i = 0; i < SMARTMIX_MAX; i++) {
		int idx = -1;
		if (sscanf(c[i], "/music/%d.mp3", &idx) == 1 && idx >= 0 && idx < SMARTMIX_MAX) {
			CHECK(!seen[idx], "duplicate %d after second seed", idx);
			seen[idx] = true;
		}
	}

	// Library closed: no mix, no crash.
	memset(a, 0, sizeof(a));
	CHECK(smartmix_build("/music/00.mp3", 20, 7, a, SMARTMIX_MAX) == 0, "closed library should build nothing");
	CHECK(smartmix_build(NULL, 20, 7, NULL, 0) == 0, "NULL output should build nothing");

	// Real scanned libraries: small, deterministic dedup, 10..30 clamp, seed
	// exclusion, close-candidate priority, DB reopen and saved playlist.
	mkdir("/tmp/opencode", 0755);
	mkdir("/tmp/opencode/smartmix-test", 0755);
	FILE *cfg = fopen("/tmp/opencode/smartmix-test/device_config.ini", "w");
	if (cfg) {
		fclose(cfg);
	}
	config_init("/tmp/opencode/smartmix-test/device_config.ini");
	const char *small_root = "/tmp/opencode/smartmix-test/small";
	mkdir(small_root, 0755);
	const char *db_small = "/tmp/opencode/smartmix-test/small.db";
	unlink(db_small);
	CHECK(make_track(small_root, 0, "Rock", "Artist A", "Album A", "2001"), "write small 0");
	CHECK(make_track(small_root, 1, "Rock", "Artist B", "Album B", "2002"), "write small 1");
	CHECK(tagwrite_set("/tmp/opencode/smartmix-test/small/t01.mp3", TAGWRITE_TITLE, "Edited title") == TAGWRITE_OK,
		  "tagwrite small track");
	song_metadata_t edited;
	memset(&edited, 0, sizeof(edited));
	metadata_read("/tmp/opencode/smartmix-test/small/t01.mp3", &edited);
	CHECK(strcmp(edited.title, "Edited title") == 0, "tagwrite round-trip metadata_read title [%s]", edited.title);
	CHECK(library_open(db_small), "open small library");
	CHECK(library_scan_start(small_root), "start small scan");
	wait_scan();
	CHECK(library_track_count() == 2, "small library count %d", library_track_count());
	char scan_title[128] = "", scan_artist[128] = "";
	CHECK(library_track_names("/tmp/opencode/smartmix-test/small/t01.mp3", scan_title, sizeof(scan_title), scan_artist,
						  sizeof(scan_artist)) &&
			  strcmp(scan_title, "Edited title") == 0,
		  "scanner read tagwrite title [%s]", scan_title);
	memset(a, 0, sizeof(a));
	int n = smartmix_build("/tmp/opencode/smartmix-test/small/t00.mp3", 20, 5, a, SMARTMIX_MAX);
	CHECK(n == 1, "small mix count %d expected 1", n);
	CHECK(strcmp(a[0], "/tmp/opencode/smartmix-test/small/t01.mp3") == 0, "small mix excluded seed");
	library_close();

	const char *root = "/tmp/opencode/smartmix-test/lib";
	mkdir(root, 0755);
	const char *db = "/tmp/opencode/smartmix-test/lib.db";
	unlink(db);
	for (int i = 0; i < 35; i++) {
		char genre[16], artist[16], album[16], year[16];
		snprintf(genre, sizeof(genre), "%s", i < 9 ? "Rock" : "Jazz");
		snprintf(artist, sizeof(artist), "%s", i < 15 ? "Artist A" : "Artist B");
		snprintf(album, sizeof(album), "%s", i < 15 ? "Album A" : "Album B");
		snprintf(year, sizeof(year), "%s", i < 15 ? "2001" : "2002");
		if (!make_track(root, i, genre, artist, album, year)) {
			CHECK(false, "write large track %d", i);
		}
	}
	CHECK(library_open(db), "open large library");
	CHECK(library_scan_start(root), "start large scan");
	wait_scan();
	CHECK(library_track_count() == 35, "large library count %d", library_track_count());
	const char *seed_path = "/tmp/opencode/smartmix-test/lib/t00.mp3";
	char first[SMARTMIX_MAX][SMARTMIX_PATH_MAX];
	memset(first, 0, sizeof(first));
	n = smartmix_build(seed_path, 20, 42, first, SMARTMIX_MAX);
	CHECK(n == 20, "default mix count %d expected 20", n);
	bool distinct = true, excludes_seed = true, close_first = true;
	for (int i = 0; i < n; i++) {
		if (strcmp(first[i], seed_path) == 0) {
			excludes_seed = false;
		}
		for (int j = 0; j < i; j++) {
			if (strcmp(first[i], first[j]) == 0) {
				distinct = false;
			}
		}
		if (strstr(first[i], "/t") && atoi(strstr(first[i], "/t") + 2) >= 15) {
			close_first = false;
		}
	}
	CHECK(distinct, "mix has duplicates");
	CHECK(excludes_seed, "mix includes seed");
	CHECK(close_first, "same genre/artist/album/year candidates were not prioritized");
	memset(a, 0, sizeof(a));
	CHECK(smartmix_build(seed_path, 20, 42, a, SMARTMIX_MAX) == n, "repeat mix count");
	CHECK(memcmp(a, first, sizeof(first)) == 0, "same seed built a different mix");
	memset(b, 0, sizeof(b));
	CHECK(smartmix_build(seed_path, 20, 43, b, SMARTMIX_MAX) == n, "other seed mix count");
	CHECK(memcmp(a, b, sizeof(a)) != 0, "different seed produced same order");
	memset(a, 0, sizeof(a));
	CHECK(smartmix_build(seed_path, 1, 42, a, SMARTMIX_MAX) == 10, "minimum want clamp");
	CHECK(smartmix_build(seed_path, 99, 42, a, SMARTMIX_MAX) == 30, "maximum want clamp");
	CHECK(smartmix_build(seed_path, 20, 42, a, 4) == 4, "max_out clamp");

	// Saved local playlist uses the same library index.
	char pl_root[512];
	snprintf(pl_root, sizeof(pl_root), "/tmp/opencode/smartmix-test/small-root");
	mkdir(pl_root, 0755);
	playlists_init(pl_root);
	CHECK(playlists_create("Smart Mix"), "create Smart Mix playlist");
	const char *const save_list[2] = {"/tmp/opencode/smartmix-test/small/t00.mp3",
								  "/tmp/opencode/smartmix-test/small/t01.mp3"};
	CHECK(playlists_add_tracks("Smart Mix", save_list, 2) == 2, "save Smart Mix tracks");
	CHECK(playlists_count_tracks("Smart Mix") == 2, "saved Smart Mix count");
	CHECK(playlists_has_track("Smart Mix", save_list[1]), "saved track lookup");

	// Persistence: close and reopen the same database, regenerate the mix.
	library_close();
	CHECK(library_open(db), "reopen large library");
	memset(a, 0, sizeof(a));
	CHECK(smartmix_build(seed_path, 20, 42, a, SMARTMIX_MAX) == n, "reopened mix count");
	CHECK(memcmp(a, first, sizeof(first)) == 0, "reopened database changed the mix");
	library_close();

	printf("test_smartmix: %d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
