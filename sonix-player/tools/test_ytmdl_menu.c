// Host harness for PLAN.md Rev 44: "Download" in the player overflow menu.
//
// Checks the YouTube Music condition, reconstruction of ytm_track_t from a
// cache file and its sidecar, the duplicate-download check on the card, and
// that a non-YouTube-Music path is not accepted.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lvgl/lvgl.h"
#include "src/system/streaming/ytm.h"
#include "src/system/streaming/ytmcache.h"
#include "src/system/streaming/ytmdl.h"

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
void display_wake_begin(void *disp) { (void)disp; }
void display_wake_end(void *disp) { (void)disp; }
bool display_set_visualiser_presentation(bool on) {
	(void)on;
	return false;
}

#define ROOT "/tmp/opencode/ytmdl-menu-test"
#define CACHE ROOT "/.local/ytm-cache"
#define LIBRARY ROOT "/library"

static int failures;

#define CHECK(cond, ...)                                                                                               \
	do {                                                                                                               \
		if (!(cond)) {                                                                                                 \
			printf("FAIL: ");                                                                                          \
			printf(__VA_ARGS__);                                                                                       \
			printf("\n");                                                                                              \
			failures++;                                                                                                \
		}                                                                                                              \
	} while (0)

static void ensure_dir(const char *path) {
	char tmp[512];
	snprintf(tmp, sizeof(tmp), "%s", path);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(tmp, 0777);
			*p = '/';
		}
	}
	mkdir(tmp, 0777);
}

static void write_file(const char *path, const char *text) {
	char dir[512];
	snprintf(dir, sizeof(dir), "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) {
		*slash = '\0';
		ensure_dir(dir);
	}
	FILE *f = fopen(path, "w");
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

int main(void) {
	system("rm -rf " ROOT);
	ensure_dir(CACHE);
	ensure_dir(LIBRARY);
	ytmcache_set_root(ROOT);
	ytmdl_set_root(LIBRARY);

	long id = ytm_id_for("dQw4w9WgXcQ");
	CHECK(id > 0, "ytm_id_for failed");

	char cache_path[512];
	snprintf(cache_path, sizeof(cache_path), "%s/%ld.opus", CACHE, id);
	write_file(cache_path, "x");
	char tags_path[600];
	snprintf(tags_path, sizeof(tags_path), "%s.tags", cache_path);
	write_file(tags_path,
			   "title=Never Gonna Give You Up\n"
			   "artist=Rick Astley\n"
			   "album=Whenever You Need Somebody\n"
			   "album_id=MPREb_abc123\n"
			   "track=1\n"
			   "cover_px=320\n");

	// The menu shows Download only for a YouTube Music cache track.
	CHECK(ytmcache_track_id(cache_path) == id, "cache path should map to track id");
	CHECK(ytmcache_track_id(LIBRARY "/Music/YouTube/Artist/Album/01 - Song.opus") == 0,
		  "local file must not be treated as YouTube Music");
	CHECK(ytmcache_track_id("") == 0, "empty path must not be treated as YouTube Music");

	ytm_track_t track;
	memset(&track, 0, sizeof(track));
	CHECK(ytmdl_track_from_path(cache_path, &track), "reconstruct cache track failed");
	CHECK(track.id == id, "id mismatch: %ld != %ld", track.id, id);
	CHECK(strcmp(track.title, "Never Gonna Give You Up") == 0, "title=[%s]", track.title);
	CHECK(strcmp(track.artist, "Rick Astley") == 0, "artist=[%s]", track.artist);
	CHECK(strcmp(track.album, "Whenever You Need Somebody") == 0, "album=[%s]", track.album);
	CHECK(strcmp(track.album_id, "MPREb_abc123") == 0, "album_id=[%s]", track.album_id);
	CHECK(track.track_number == 1, "track_number=%d", track.track_number);
	CHECK(track.streamable, "reconstructed track must be streamable");
	CHECK(!ytmdl_track_from_path(LIBRARY "/Music/YouTube/Artist/Album/01 - Song.opus", &track),
		  "local file must not reconstruct as cache track");

	memset(&track, 0, sizeof(track));
	CHECK(ytmdl_track_from_path(cache_path, &track), "reconstruct cache track failed (second)");
	CHECK(!ytmdl_track_pending(track.id), "nothing should be pending yet");

	// Already-downloaded detection in the library tree.
	CHECK(!ytmdl_track_saved(&track), "nothing saved yet");
	char saved_path[1024];
	snprintf(saved_path, sizeof(saved_path), "%s/Music/YouTube/Rick Astley/1987 - Whenever You Need Somebody/01 - Never Gonna Give You Up.opus",
			 LIBRARY);
	write_file(saved_path, "x");
	CHECK(ytmdl_track_saved(&track), "saved copy should be found");
	ytm_track_t other = track;
	snprintf(other.title, sizeof(other.title), "Another Song");
	CHECK(!ytmdl_track_saved(&other), "different title must not match");

	// P4 queue snapshot path from the menu harness: no card root fails fast,
	// the record carries track metadata and clear-done retires it.
	ytmdl_set_root(NULL);
	CHECK(ytmdl_enqueue_track(&track), "queue enqueue for snapshot failed");
	for (int i = 0; i < 200 && ytmdl_busy(); i++) {
		usleep(10 * 1000);
	}
	ytmdl_job_t jobs[YTMDL_QUEUE_MAX];
	int jn = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	CHECK(jn == 1, "snapshot count %d", jn);
	if (jn == 1) {
		CHECK(jobs[0].kind == YTMDL_KIND_TRACK && jobs[0].state == YTMDL_JOB_FAILED, "job kind/state %d/%d",
			  (int)jobs[0].kind, (int)jobs[0].state);
		CHECK(strcmp(jobs[0].title, "Never Gonna Give You Up") == 0, "snapshot title [%s]", jobs[0].title);
		CHECK(strcmp(jobs[0].artist, "Rick Astley") == 0, "snapshot artist [%s]", jobs[0].artist);
	}
	CHECK(ytmdl_jobs_clear_done() == jn, "clear done snapshot");
	CHECK(ytmdl_jobs(jobs, YTMDL_QUEUE_MAX) == 0, "snapshot not empty after clear");
	ytmdl_set_root(LIBRARY);

	printf("FAILURES=%d\n", failures);
	return failures == 0 ? 0 : 1;
}
