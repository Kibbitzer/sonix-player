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

static int cancel_calls;
static int cancel_after;
static bool cancel_cb(void *user) {
	(void)user;
	cancel_calls++;
	return cancel_after > 0 && cancel_calls >= cancel_after;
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

	// Smart Mix job CAS: cancel before commit wins and prevents the save;
	// commit first makes a later cancel a no-op, so the saved playlist is
	// reported instead of silently hidden. No transition can overwrite a
	// terminal state.
	int state = SMARTMIX_STATE_WORKING;
	CHECK(!smartmix_state_cancelled(&state), "new job started cancelled");
	CHECK(smartmix_state_cancel(&state) && state == SMARTMIX_STATE_CANCELLED, "cancel before commit failed");
	CHECK(smartmix_state_cancelled(&state), "cancelled state not visible");
	CHECK(!smartmix_state_begin_commit(&state) && state == SMARTMIX_STATE_CANCELLED,
		  "commit overwrote cancel and would silently save");
	CHECK(!smartmix_state_cancel(&state) && state == SMARTMIX_STATE_CANCELLED, "repeated cancel changed state");
	state = SMARTMIX_STATE_WORKING;
	CHECK(smartmix_state_begin_commit(&state) && state == SMARTMIX_STATE_COMMITTING, "commit after work failed");
	CHECK(!smartmix_state_cancelled(&state), "committing job reported cancelled");
	CHECK(!smartmix_state_cancel(&state) && state == SMARTMIX_STATE_COMMITTING, "late cancel overwrote commit");
	CHECK(!smartmix_state_begin_commit(&state) && state == SMARTMIX_STATE_COMMITTING, "commit ran twice");
	// Worker decision mirrors this: only a successful WORKING->COMMITTING CAS
	// reaches the playlist replace; a cancelled job leaves it untouched.
	bool saved = false;
	int cancel_state = SMARTMIX_STATE_WORKING;
	smartmix_state_cancel(&cancel_state);
	if (smartmix_state_begin_commit(&cancel_state)) {
		saved = true;
	}
	CHECK(!saved && cancel_state == SMARTMIX_STATE_CANCELLED, "cancelled job reached save");
	int commit_state = SMARTMIX_STATE_WORKING;
	saved = smartmix_state_begin_commit(&commit_state);
	CHECK(saved && commit_state == SMARTMIX_STATE_COMMITTING, "commit did not reach save");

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
	// Cancellable build stops and reports nothing.
	cancel_calls = 0;
	cancel_after = 1;
	CHECK(smartmix_build_cancellable(seed_path, 20, 42, a, SMARTMIX_MAX, cancel_cb, NULL) == 0,
		  "pre-cancelled mix should return 0");
	CHECK(cancel_calls >= 1, "pre-cancel callback not called");
	cancel_calls = 0;
	cancel_after = 3;
	CHECK(smartmix_build_cancellable(seed_path, 20, 42, a, SMARTMIX_MAX, cancel_cb, NULL) == 0,
		  "mid-scan cancelled mix should return 0");
	CHECK(cancel_calls >= 3, "mid-scan cancel callback not polled [%d]", cancel_calls);
	cancel_calls = 0;
	cancel_after = 0;
	CHECK(smartmix_build_cancellable(seed_path, 20, 42, b, SMARTMIX_MAX, cancel_cb, NULL) == n,
		  "uncancelled cancellable mix count");
	CHECK(memcmp(b, first, sizeof(first)) == 0, "uncancelled cancellable mix differs");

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
	// Replacing an existing playlist writes the new rows before replacing, keeps
	// the old list on failure, and leaves no temp/backup names behind.
	const char *const replacement[1] = {"/tmp/opencode/smartmix-test/small/t00.mp3"};
	CHECK(playlists_replace_tracks("Smart Mix", replacement, 1), "replace existing playlist");
	CHECK(playlists_count_tracks("Smart Mix") == 1 &&
			  playlists_has_track("Smart Mix", replacement[0]) &&
			  !playlists_has_track("Smart Mix", save_list[1]),
		  "replacement playlist contents");
	CHECK(!playlists_exists("Smart Mix (replace)") && !playlists_exists("Smart Mix (replace backup)"),
		  "replacement left temp/backup playlist");
	const char *const bad_replacement[2] = {save_list[1], ""};
	CHECK(!playlists_replace_tracks("Smart Mix", bad_replacement, 2), "invalid replacement must fail");
	CHECK(playlists_count_tracks("Smart Mix") == 1 && playlists_has_track("Smart Mix", replacement[0]),
		  "failed replacement destroyed old playlist");
	CHECK(!playlists_exists("Smart Mix (replace)") && !playlists_exists("Smart Mix (replace backup)"),
		  "failed replacement left temp/backup playlist");
	// Existing user playlists with temp-looking names must survive a replace.
	CHECK(playlists_create("Smart Mix (replace)") &&
			  playlists_add_tracks("Smart Mix (replace)", save_list, 2) == 2 &&
			  playlists_create("Smart Mix (replace backup)") &&
			  playlists_add_tracks("Smart Mix (replace backup)", save_list, 2) == 2,
		  "create colliding user playlists");
	CHECK(playlists_replace_tracks("Smart Mix", replacement, 1) && playlists_count_tracks("Smart Mix") == 1 &&
			  playlists_has_track("Smart Mix", replacement[0]),
		  "replace with colliding names");
	CHECK(playlists_exists("Smart Mix (replace)") && playlists_count_tracks("Smart Mix (replace)") == 2 &&
			  playlists_has_track("Smart Mix (replace)", save_list[1]) &&
			  playlists_exists("Smart Mix (replace backup)") &&
			  playlists_count_tracks("Smart Mix (replace backup)") == 2 &&
			  playlists_has_track("Smart Mix (replace backup)", save_list[1]),
		  "colliding user playlists were clobbered");
	// Replacing an absent name creates the playlist.
	CHECK(playlists_replace_tracks("New Mix", save_list, 2) && playlists_count_tracks("New Mix") == 2,
		  "replace absent playlist");

	// Persistence: close and reopen the same database, regenerate the mix.
	library_close();
	CHECK(library_open(db), "reopen large library");
	memset(a, 0, sizeof(a));
	CHECK(smartmix_build(seed_path, 20, 42, a, SMARTMIX_MAX) == n, "reopened mix count");
	CHECK(memcmp(a, first, sizeof(first)) == 0, "reopened database changed the mix");
	library_close();

	// Seed with genre/year and no album must still pull same genre/year tracks
	// ahead of unrelated fallback even though album filtering has nothing.
	const char *na_root = "/tmp/opencode/smartmix-test/noalbum";
	mkdir(na_root, 0755);
	const char *na_db = "/tmp/opencode/smartmix-test/noalbum.db";
	unlink(na_db);
	for (int i = 0; i < 40; i++) {
		char genre[16], year[16], album[16];
		if (i == 0) {
			snprintf(genre, sizeof(genre), "Rock");
			snprintf(year, sizeof(year), "2001");
			album[0] = '\0';
		} else if (i <= 10) {
			snprintf(genre, sizeof(genre), "Rock");
			snprintf(year, sizeof(year), "2002");
			snprintf(album, sizeof(album), "Other");
		} else if (i <= 20) {
			snprintf(genre, sizeof(genre), "Jazz");
			snprintf(year, sizeof(year), "2001");
			snprintf(album, sizeof(album), "Other");
		} else {
			snprintf(genre, sizeof(genre), "Jazz");
			snprintf(year, sizeof(year), "1999");
			snprintf(album, sizeof(album), "Other");
		}
		CHECK(make_track(na_root, i, genre, i ? "Other Artist" : "SeedOnly", album, year), "write noalbum %d", i);
	}
	CHECK(library_open(na_db) && library_scan_start(na_root), "open/scan noalbum library");
	wait_scan();
	CHECK(library_track_count() == 40, "noalbum count %d", library_track_count());
	char seed_genre[64] = "";
	int seed_year = 0;
	CHECK(library_track_genre_year("/tmp/opencode/smartmix-test/noalbum/t00.mp3", seed_genre, sizeof(seed_genre),
								   &seed_year) &&
				  strcmp(seed_genre, "Rock") == 0 && seed_year == 2001,
				  "seed genre/year lookup [%s:%d]", seed_genre, seed_year);
	memset(a, 0, sizeof(a));
	CHECK(smartmix_build("/tmp/opencode/smartmix-test/noalbum/t00.mp3", 10, 17, a, SMARTMIX_MAX) == 10,
			  "noalbum mix count");
	bool close_only = true;
	for (int i = 0; i < 10; i++) {
		int idx = -1;
		if (sscanf(a[i], "/tmp/opencode/smartmix-test/noalbum/t%d.mp3", &idx) != 1 || idx < 1 || idx > 20) {
			close_only = false;
		}
	}
	CHECK(close_only, "no-album seed did not prioritize its genre/year");
	library_close();

	// Real-container scanner/metadata coverage across the tag manager formats.
	// Uses ffmpeg only when present; no new build dependency.
	if (system("command -v ffmpeg >/dev/null 2>&1") == 0) {
		static const char *exts[] = {"mp3", "flac", "m4a", "opus", "ogg"};
		static const char *codecs[] = {"libmp3lame", "flac", "aac", "libopus", "libvorbis"};
		const char *fmt_root = "/tmp/opencode/smartmix-test/formats";
		mkdir(fmt_root, 0755);
		char fmt_paths[5][512];
		for (int i = 0; i < 5; i++) {
			snprintf(fmt_paths[i], sizeof(fmt_paths[i]), "%s/sample.%s", fmt_root, exts[i]);
			char cmd[4096];
			snprintf(cmd, sizeof(cmd),
					 "ffmpeg -v error -y -f lavfi -i 'sine=frequency=440:duration=0.12' "
					 "-metadata title='Format Title' -metadata artist='Format Artist' "
					 "-metadata album='Format Album' -metadata genre='Rock' -metadata date=2023 "
					 "-c:a %s %s '%s' >/dev/null 2>&1",
					 codecs[i], strcmp(exts[i], "mp3") == 0 ? "-id3v2_version 3" : "", fmt_paths[i]);
			CHECK(system(cmd) == 0, "ffmpeg generate %s", exts[i]);
			song_metadata_t fm;
			memset(&fm, 0, sizeof(fm));
			metadata_read(fmt_paths[i], &fm);
			CHECK(strcmp(fm.title, "Format Title") == 0 && strcmp(fm.artist, "Format Artist") == 0 &&
					  strcmp(fm.album, "Format Album") == 0 && strcmp(fm.genre, "Rock") == 0 && fm.year == 2023,
				  "metadata_read %s [%s|%s|%s|%s|%d]", exts[i], fm.title, fm.artist, fm.album, fm.genre, fm.year);
		}
		const char *fmt_db = "/tmp/opencode/smartmix-test/formats.db";
		unlink(fmt_db);
		CHECK(library_open(fmt_db) && library_scan_start(fmt_root), "open/scan real formats");
		wait_scan();
		CHECK(library_track_count() == 5, "real formats scan count %d", library_track_count());
		for (int i = 0; i < 5; i++) {
			char title[128] = "", artist[128] = "", genre[64] = "";
			int year = 0;
			CHECK(library_track_names(fmt_paths[i], title, sizeof(title), artist, sizeof(artist)) &&
					  strcmp(title, "Format Title") == 0 && strcmp(artist, "Format Artist") == 0,
				  "scanner read %s title/artist [%s|%s]", exts[i], title, artist);
			CHECK(library_track_genre_year(fmt_paths[i], genre, sizeof(genre), &year) &&
					  strcmp(genre, "Rock") == 0 && year == 2023,
				  "scanner read %s genre/year [%s|%d]", exts[i], genre, year);
		}
		library_close();
	} else {
		printf("test_smartmix: real format scan skipped: ffmpeg not found\n");
	}

	printf("test_smartmix: %d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
