// Host harness for P5.1 editable queue: playlist move/remove/insert and
// revision tracking using local playlist API.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lvgl/lvgl.h"
#include "src/system/core/config.h"
#include "src/system/playback/playlist.h"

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
			fprintf(stderr, "FAIL: ");                                                                                 \
			fprintf(stderr, __VA_ARGS__);                                                                              \
			fprintf(stderr, "\n");                                                                                     \
			failures++;                                                                                                \
		}                                                                                                              \
	} while (0)

static bool expect_at(int i, const char *want) {
	char path[512];
	return playlist_path_at(i, path, sizeof(path)) && strcmp(path, want) == 0;
}

int main(void) {
	mkdir("/tmp/opencode", 0755);
	mkdir("/tmp/opencode/playlist-edit-test", 0755);
	FILE *f = fopen("/tmp/opencode/playlist-edit-test/device_config.ini", "w");
	if (f) fclose(f);
	CHECK(config_init("/tmp/opencode/playlist-edit-test/device_config.ini"), "config init");
	const char *paths[] = {"/music/a.mp3", "/music/b.mp3", "/music/c.mp3"};
	playlist_load_paths(paths, 3, 0);
	CHECK(playlist_count() == 3, "load count %d", playlist_count());
	CHECK(expect_at(0, paths[0]) && expect_at(1, paths[1]) && expect_at(2, paths[2]), "initial order");
	unsigned rev = playlist_revision();
	CHECK(playlist_move(0, 2), "move 0->2");
	CHECK(playlist_revision() != rev, "move did not bump revision");
	CHECK(expect_at(0, paths[1]) && expect_at(1, paths[2]) && expect_at(2, paths[0]), "move result");
	int rm[] = {1};
	CHECK(playlist_remove(rm, 1), "remove index 1");
	CHECK(playlist_count() == 2, "remove count %d", playlist_count());
	CHECK(expect_at(0, paths[1]) && expect_at(1, paths[0]), "remove result");
	CHECK(playlist_insert_at("/music/d.mp3", 1), "insert at 1");
	CHECK(playlist_count() == 3, "insert count %d", playlist_count());
	CHECK(expect_at(0, paths[1]) && expect_at(1, "/music/d.mp3") && expect_at(2, paths[0]), "insert result");
	CHECK(playlist_current_index() == 2, "current follows playing track, got %d", playlist_current_index());
	CHECK(playlist_insert_next("/music/e.mp3"), "insert next");
	CHECK(playlist_count() == 4, "insert next count %d", playlist_count());
	// The playing track is "a" at slot 2, so the next addition lands after it.
	CHECK(expect_at(0, paths[1]) && expect_at(1, "/music/d.mp3") && expect_at(2, paths[0]) &&
			  expect_at(3, "/music/e.mp3"),
		  "insert next result");
	CHECK(playlist_current_index() == 2, "insert next kept playback slot, got %d", playlist_current_index());
	CHECK(!playlist_remove(NULL, 0), "invalid remove must fail");
	playlist_clear();
	printf("test_playlist_edit: %d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
