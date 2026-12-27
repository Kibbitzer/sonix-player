// Host regression harness for the medialist query window cap: a window larger
// than WINDOW_ROWS (the album grid uses 56 rows at ROW_POOL_MAX) must fill its
// full capacity rather than truncating at 48 and leaving the last albums
// unreachable.
//
// Includes medialist.c so the static window callback and sizing helper can be
// driven directly; the rest of the host objects are linked as usual with
// medialist.o and main.o left out.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "src/gui/library/medialist.c"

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

int main(void) {
	panel_t panel;
	memset(&panel, 0, sizeof(panel));
	panel.pool_cap = 12;
	CHECK(window_rows_for(&panel) == WINDOW_ROWS, "base window rows %d != %d", window_rows_for(&panel),
		  WINDOW_ROWS);
	panel.pool_cap = ROW_POOL_MAX;
	CHECK(ROW_POOL_MAX * 2 == 56, "ROW_POOL_MAX grid window is %d, expected 56", ROW_POOL_MAX * 2);
	CHECK(window_rows_for(&panel) == 56, "grid window rows %d != 56", window_rows_for(&panel));
	CHECK(window_rows_for(&panel) > WINDOW_ROWS, "grid window did not grow past WINDOW_ROWS");

	// Fill a 56-row window: every row must land and the 57th must stop the
	// callback instead of the old hard cap at WINDOW_ROWS (48).
	panel.window_rows = 56;
	panel.window = calloc((size_t)panel.window_rows, sizeof(*panel.window));
	CHECK(panel.window != NULL, "window allocation failed");
	if (panel.window) {
		window_fill_t fill = {.panel = &panel, .filled = 0, .capacity = panel.window_rows};
		int accepted = 0;
		for (int i = 0; i < 56; i++) {
			char name[64];
			char path[64];
			char artist[64];
			snprintf(name, sizeof(name), "Album %02d", i + 1);
			snprintf(path, sizeof(path), "/music/album%02d.flac", i + 1);
			snprintf(artist, sizeof(artist), "Artist %02d", i + 1);
			if (window_fill_cb(name, path, artist, &fill)) {
				accepted++;
			}
		}
		CHECK(accepted == 56, "filled %d of 56 rows", accepted);
		CHECK(fill.filled == 56, "fill count %d != 56", fill.filled);
		CHECK(strcmp(panel.window[55].name, "Album 56") == 0, "last row name %s", panel.window[55].name);
		CHECK(panel.window[55].has_path, "last row lost its path");
		CHECK(!window_fill_cb("Overflow", NULL, NULL, &fill), "callback accepted row past capacity");
		CHECK(fill.filled == 56, "overflow changed fill count to %d", fill.filled);
		free(panel.window);
	}

	// When a scroll settles, a row still blank gets one more cache look (the
	// background Sleeves warm-up may have filled it during the scroll); rows
	// already showing art or settled keep their one-look flag.
	{
		row_t rows[4];
		memset(rows, 0, sizeof(rows));
		panel_t scrolled;
		memset(&scrolled, 0, sizeof(scrolled));
		scrolled.rows = rows;
		scrolled.pool_cap = 4;
		rows[0].index = 0;
		rows[0].thumb_cache_checked = true; // blank, unsettled: look again
		rows[1].index = 1;
		rows[1].thumb_cache_checked = true;
		rows[1].has_thumb = true; // already showing a cover
		rows[2].index = 2;
		rows[2].thumb_cache_checked = true;
		rows[2].thumb_settled = true; // finished answer
		rows[3].index = -1;
		rows[3].thumb_cache_checked = true; // unused pool row
		panel_recheck_blank_thumbs(&scrolled);
		CHECK(!rows[0].thumb_cache_checked, "blank row was not rechecked on settle");
		CHECK(rows[1].thumb_cache_checked, "row with a thumb lost its checked flag");
		CHECK(rows[2].thumb_cache_checked, "settled row lost its checked flag");
		CHECK(rows[3].thumb_cache_checked, "unbound pool row was touched");
	}

	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
