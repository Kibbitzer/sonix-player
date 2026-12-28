// Host harness for P4 album saved-state cache invalidation: a finished,
// cleared or removed queue record changes the signature once and triggers a
// new saved-file scan; unchanged status ticks do not rescan.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "src/gui/streaming/ytmpage.h"

#include "lvgl/lvgl.h"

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

int main(void) {
	uint32_t last = 0;
	uint32_t running = ytm_album_job_sig(true, 9, 1);
	uint32_t done = ytm_album_job_sig(true, 9, 2);
	uint32_t gone = ytm_album_job_sig(false, 0, 0);
	CHECK(running != 0 && done != 0, "signature zero");
	CHECK(running != done, "running/done signatures must differ");
	CHECK(gone == 0, "absent job signature should be 0");
	CHECK(ytm_album_saved_cache_needs_scan(&last, done), "done should trigger scan");
	CHECK(!ytm_album_saved_cache_needs_scan(&last, done), "unchanged status must not rescan");
	CHECK(ytm_album_saved_cache_needs_scan(&last, gone), "cleared/removed job should rescan saved files");
	CHECK(!ytm_album_saved_cache_needs_scan(&last, gone), "still-absent must not rescan again");
	CHECK(ytm_album_saved_cache_needs_scan(&last, running), "new job should rescan");
	CHECK(!ytm_album_saved_cache_needs_scan(NULL, running), "NULL cache must be safe");
	// Different album ids differ even in the same state.
	CHECK(ytm_album_job_sig(true, 9, 1) != ytm_album_job_sig(true, 10, 1), "album job ids collided");
	printf("test_album_state: %d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
