// Host harness for PLAN.md Rev 42: local YouTube Music album favourites.
//
// Checks add/list/remove with MPREb_ ids and metadata, no login/network for
// listing, persistence across a reload (simulated restart), duplicates,
// removal of missing ids, corrupt database recovery and concurrent writes.
//
// Built and run with `make test-ytm-albums`.

#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lvgl/lvgl.h"
#include "src/system/core/config.h"
#include "src/system/streaming/ytm.h"
#include "src/system/streaming/ytmalbums.h"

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

#define TEST_ROOT "/tmp/opencode/ytm-albums-test"
#define TEST_CONFIG TEST_ROOT "/device_config.ini"
#define TEST_DB TEST_ROOT "/ytm_albums.db"
#define TEST_DB_ENV TEST_ROOT "/env-albums.db"

static void clean_file(const char *path) {
	char journal[512];
	snprintf(journal, sizeof(journal), "%s-journal", path);
	unlink(path);
	unlink(journal);
}

static ytm_album_t make_album(const char *id, const char *title, const char *artist, const char *cover,
							  const char *released, int tracks, bool hires) {
	ytm_album_t a = {0};
	snprintf(a.id_text, sizeof(a.id_text), "%s", id);
	snprintf(a.title, sizeof(a.title), "%s", title);
	snprintf(a.artist, sizeof(a.artist), "%s", artist);
	snprintf(a.cover, sizeof(a.cover), "%s", cover);
	snprintf(a.released, sizeof(a.released), "%s", released);
	a.track_count = tracks;
	a.hires = hires;
	a.id = ytm_id_for(id);
	return a;
}

typedef struct {
	int slot;
} worker_arg_t;

static void *add_worker(void *user) {
	int slot = ((worker_arg_t *)user)->slot;
	for (int i = 0; i < 10; i++) {
		char id[64], title[64];
		snprintf(id, sizeof(id), "MPREb_W%d_%d", slot, i);
		snprintf(title, sizeof(title), "Worker album %d-%d", slot, i);
		ytm_album_t a = make_album(id, title, "Thread artist", "https://example/cover.jpg", "2020", i + 1, i == 0);
		if (!ytm_favorite_add_album_info(&a)) {
			fprintf(stderr, "worker add failed: %s\n", ytm_last_error());
		}
	}
	// Same id from every thread: must collapse into one entry.
	ytm_album_t shared = make_album("MPREb_SHARED", "Shared", "Artist", "", "2021", 7, false);
	ytm_favorite_add_album_info(&shared);
	return NULL;
}

int main(void) {
	mkdir(TEST_ROOT, 0755);
	clean_file(TEST_DB);
	clean_file(TEST_DB_ENV);
	remove(TEST_CONFIG);
	FILE *seed = fopen(TEST_CONFIG, "w");
	if (seed) {
		fclose(seed);
	}
	unsetenv("SONIX_YTM_ALBUMS");
	CHECK(config_init(TEST_CONFIG), "config_init");

	// Initial empty local list needs no login and leaves no error.
	ytm_album_t out[YTMALBUMS_MAX];
	CHECK(ytm_favorite_albums(0, out, YTMALBUMS_MAX) == 0, "initial list not empty");
	CHECK(ytm_last_error()[0] == '\0', "initial list set an error: %s", ytm_last_error());
	CHECK(!ytm_favorite_album_is("MPREb_A"), "unexpected favourite");

	// Add with metadata, persisted beside the config file.
	ytm_album_t a = make_album("MPREb_A", "Album One", "Artist One", "https://example/a.jpg", "2024", 12, true);
	CHECK(ytm_favorite_add_album_info(&a), "add A failed: %s", ytm_last_error());
	CHECK(ytm_last_error()[0] == '\0', "add A set an error: %s", ytm_last_error());
	CHECK(ytm_favorite_album_is("MPREb_A"), "A not favourite");
	struct stat st;
	CHECK(stat(TEST_DB, &st) == 0, "database not created beside config");

	CHECK(ytm_favorite_albums(0, out, YTMALBUMS_MAX) == 1, "list A count");
	CHECK(strcmp(out[0].id_text, "MPREb_A") == 0, "A id");
	CHECK(out[0].id == ytm_id_for("MPREb_A"), "A numeric id");
	CHECK(strcmp(out[0].title, "Album One") == 0, "A title");
	CHECK(strcmp(out[0].artist, "Artist One") == 0, "A artist");
	CHECK(strcmp(out[0].cover, "https://example/a.jpg") == 0, "A cover");
	CHECK(strcmp(out[0].released, "2024") == 0, "A released");
	CHECK(out[0].track_count == 12, "A track_count");
	CHECK(out[0].hires, "A hires");

	// Legacy id-only add still stores an id; newest comes first.
	CHECK(ytm_favorite_add_album("MPREb_B"), "add B failed: %s", ytm_last_error());
	CHECK(ytm_last_error()[0] == '\0', "add B set an error");
	CHECK(ytm_favorite_albums(0, out, YTMALBUMS_MAX) == 2, "list A+B count");
	CHECK(strcmp(out[0].id_text, "MPREb_B") == 0, "newest first");
	CHECK(strcmp(out[1].id_text, "MPREb_A") == 0, "older second");

	// Adding the same album again fills metadata without duplicating.
	ytm_album_t a2 = make_album("MPREb_B", "Album B", "Artist B", "https://example/b.jpg", "2022", 9, false);
	CHECK(ytm_favorite_add_album_info(&a2), "re-add B failed");
	CHECK(ytm_favorite_albums(0, out, YTMALBUMS_MAX) == 2, "duplicate add grew list");
	CHECK(strcmp(out[0].title, "Album B") == 0, "B metadata fill");
	CHECK(out[0].track_count == 9, "B track_count fill");

	// Pagination slice.
	CHECK(ytm_favorite_albums(1, out, 10) == 1, "offset list");
	CHECK(strcmp(out[0].id_text, "MPREb_A") == 0, "offset row");

	// Reload from disk simulates a restart: metadata survives.
	CHECK(ytmalbums_init(NULL), "reload");
	CHECK(ytm_favorite_albums(0, out, YTMALBUMS_MAX) == 2, "reloaded count");
	CHECK(strcmp(out[0].id_text, "MPREb_B") == 0 && strcmp(out[0].title, "Album B") == 0, "B after reload");
	CHECK(out[1].hires && out[1].track_count == 12 && strcmp(out[1].artist, "Artist One") == 0, "A metadata after reload");

	// Remove persists too; removing an absent id is a harmless no-op.
	CHECK(ytm_favorite_remove_album("MPREb_B"), "remove B failed: %s", ytm_last_error());
	CHECK(ytm_last_error()[0] == '\0', "remove B set an error");
	CHECK(!ytm_favorite_album_is("MPREb_B"), "B still favourite");
	CHECK(ytm_favorite_remove_album("MPREb_MISSING"), "remove missing failed");
	CHECK(ytmalbums_init(NULL), "reload after remove");
	CHECK(ytm_favorite_albums(0, out, YTMALBUMS_MAX) == 1, "removed count after reload");
	CHECK(strcmp(out[0].id_text, "MPREb_A") == 0, "A remains after remove reload");

	// Empty id rejected with an error.
	CHECK(!ytm_favorite_add_album(""), "empty add accepted");
	CHECK(ytm_last_error()[0] != '\0', "empty add no error");
	CHECK(!ytm_favorite_add_album_info(NULL), "null info add accepted");

	// SONIX_YTM_ALBUMS override gets its own file.
	setenv("SONIX_YTM_ALBUMS", TEST_DB_ENV, 1);
	CHECK(ytmalbums_init(NULL), "env init");
	CHECK(ytm_favorite_albums(0, out, YTMALBUMS_MAX) == 0, "env list not empty");
	CHECK(ytm_favorite_add_album("MPREb_ENV"), "env add");
	CHECK(stat(TEST_DB_ENV, &st) == 0, "env db not created");
	unsetenv("SONIX_YTM_ALBUMS");

	// Corrupt database: recovered by starting a fresh one, list still works.
	clean_file(TEST_DB);
	FILE *garbage = fopen(TEST_DB, "wb");
	if (garbage) {
		fputs("this is not a sqlite database", garbage);
		fclose(garbage);
	}
	CHECK(ytmalbums_init(NULL), "corrupt init");
	CHECK(ytm_favorite_albums(0, out, YTMALBUMS_MAX) == 0, "corrupt list not empty");
	ytm_album_t c = make_album("MPREb_C", "After Corrupt", "Artist", "", "2023", 3, false);
	CHECK(ytm_favorite_add_album_info(&c), "add after corrupt: %s", ytm_last_error());
	CHECK(ytm_favorite_albums(0, out, YTMALBUMS_MAX) == 1, "list after corrupt");

	// Concurrent writes: 4 threads x 10 unique albums plus one shared id.
	clean_file(TEST_DB);
	CHECK(ytmalbums_init(NULL), "concurrent init");
	pthread_t threads[4];
	worker_arg_t args[4];
	for (int i = 0; i < 4; i++) {
		args[i].slot = i;
		CHECK(pthread_create(&threads[i], NULL, add_worker, &args[i]) == 0, "pthread_create %d", i);
	}
	for (int i = 0; i < 4; i++) {
		pthread_join(threads[i], NULL);
	}
	CHECK(ytm_favorite_albums(0, out, YTMALBUMS_MAX) == 41, "concurrent count %d",
		  ytm_favorite_albums(0, out, YTMALBUMS_MAX));
	CHECK(ytm_favorite_album_is("MPREb_SHARED"), "shared id missing");
	CHECK(ytmalbums_init(NULL), "concurrent reload");
	CHECK(ytm_favorite_albums(0, out, YTMALBUMS_MAX) == 41, "concurrent reload count");

	printf("ytm-albums: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
