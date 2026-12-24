// Host harness for PLAN.md Rev 45: main-menu text layout anchored bottom-up and
// the faded album-sleeve carousel started/hidden with the page, without
// touching text_menu=0 or subpages.
//
// Includes gridpage.c so the static carousel/timer state can be inspected; the
// rest of the host objects are linked as usual (gridpage.o left out).

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "src/gui/fonts/fonts.h"
#include "src/gui/nowplaying/cover.h"
#include "src/gui/nowplaying/coverloader.h"
#include "src/gui/shell/gridpage.c"
#include "src/gui/shell/main_menu.h"
#include "src/gui/shell/motion.h"
#include "src/gui/shell/theme.h"
#include "src/system/core/config.h"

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

#define TEST_ROOT "/tmp/opencode/home-text-test"
#define TEST_CONFIG TEST_ROOT "/device_config.ini"

static uint32_t fake_ms;

static uint32_t fake_tick_get(void) { return fake_ms; }

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
	(void)area;
	(void)px;
	lv_display_flush_ready(disp);
}

static lv_display_t *new_display(int w, int h, uint8_t **buf_out) {
	lv_display_t *disp = lv_display_create(w, h);
	size_t bytes = (size_t)w * (size_t)h * 2u;
	uint8_t *buf = malloc(bytes);
	memset(buf, 0, bytes);
	lv_display_set_buffers(disp, buf, NULL, (uint32_t)bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, flush_cb);
	*buf_out = buf;
	return disp;
}

static void check_layout(int w, int h, const gui_config_t *cfg) {
	lv_obj_t *grid = home_carousel_grid;
	CHECK(grid && gui_obj_alive(grid), "%dx%d home grid not registered", w, h);
	if (!grid || !gui_obj_alive(grid)) {
		return;
	}
	lv_obj_update_layout(main_menu_screen);
	uint32_t n = lv_obj_get_child_count(grid);
	CHECK(n == 6, "%dx%d text line count %u", w, h, (unsigned)n);
	CHECK(lv_obj_get_style_flex_main_place(grid, LV_PART_MAIN) == LV_FLEX_ALIGN_END, "%dx%d text lines not bottom-up",
		  w, h);
	lv_area_t ga;
	lv_obj_get_coords(grid, &ga);
	int32_t pad_bottom = lv_obj_get_style_pad_bottom(grid, LV_PART_MAIN);
	CHECK(pad_bottom >= cfg->padding, "%dx%d bottom padding %d", w, h, (int)pad_bottom);

	int32_t prev_y = -1;
	lv_area_t first = {0};
	lv_area_t last = {0};
	for (uint32_t i = 0; i < n; i++) {
		lv_obj_t *line = lv_obj_get_child(grid, (int32_t)i);
		lv_area_t a;
		lv_obj_get_coords(line, &a);
		CHECK(a.y1 >= prev_y, "%dx%d line %u moved up (order lost: %d < %d)", w, h, (unsigned)i, (int)a.y1,
			  (int)prev_y);
		if (i == 0) {
			first = a;
		}
		prev_y = a.y1;
		last = a;
	}
	int32_t expected_bottom = ga.y2 - pad_bottom;
	CHECK(abs((int)(last.y2 - expected_bottom)) <= 2, "%dx%d last line bottom %d, expected %d", w, h,
		  (int)last.y2, (int)expected_bottom);
	CHECK(last.y1 > ga.y1 + (ga.y2 - ga.y1) / 3, "%dx%d list did not anchor near the bottom (%d in %d..%d)", w, h,
		  (int)last.y1, (int)ga.y1, (int)ga.y2);

	// The carousel sits only in the upper right corner, clear of the item column.
	CHECK(home_carousel != NULL && gui_obj_alive(home_carousel), "%dx%d carousel missing", w, h);
	if (home_carousel && gui_obj_alive(home_carousel)) {
		lv_area_t ca;
		lv_obj_get_coords(home_carousel, &ca);
		CHECK(ca.x1 >= w / 2, "%dx%d carousel not in right half (x1=%d)", w, h, (int)ca.x1);
		CHECK(ca.x2 <= w, "%dx%d carousel past right edge (x2=%d)", w, h, (int)ca.x2);
		CHECK(ca.y1 >= cfg->top_bar_height, "%dx%d carousel under the status bar", w, h);
		CHECK(ca.y2 < first.y1, "%dx%d carousel overlaps the top text line (%d >= %d)", w, h, (int)ca.y2,
			  (int)first.y1);
		// With the mini-player (72 px) up the list is pushed upward; it still
		// has to fit between the carousel and the footer at rest.
		CHECK(ca.y2 < first.y1 - 72, "%dx%d list cannot clear the mini-player and carousel (%d/%d)", w, h,
			  (int)(ca.y2), (int)(first.y1 - 72));
	}
}

static void run_scene(int w, int h) {
	home_carousel_hide();
	uint8_t *fb = NULL;
	lv_display_t *disp = new_display(w, h, &fb);
	(void)disp;

	main_menu_screen = lv_obj_create(NULL);
	gui_config_t cfg = {
		.screen_width = (uint32_t)w, .screen_height = (uint32_t)h, .top_bar_height = 44, .padding = 15,
		.sd_root_path = TEST_ROOT};
	lv_screen_load(main_menu_screen);
	main_menu_init(&cfg);

	CHECK(gridpage_text_menu(), "%dx%d text menu setting not read", w, h);
	check_layout(w, h, &cfg);

	// Carousel timer runs while the page is up; leaving cleans it up and pauses.
	CHECK(home_carousel_timer != NULL, "%dx%d carousel timer missing", w, h);
	CHECK(home_carousel_timer && !lv_timer_get_paused(home_carousel_timer), "%dx%d carousel timer not running", w, h);
	CHECK(home_covers[0].img != NULL, "%dx%d cover objects missing", w, h);

	// Animation: synthetic sleeve moves right-to-left and wraps, opacity stays
	// inside the faded band and reaches zero at the edges.
	home_albums_ready = true;
	home_album_count = 1;
	home_tiles_ready = true;
	home_cover_t *c = &home_covers[0];
	c->has_cover = true;
	c->pending = false;
	c->x_milli = (home_band_w / 2) * 1000;
	c->speed_milli = 15;
	fake_ms = 1000;
	home_last_tick = 900;
	home_carousel_place(c);
	int32_t mid_opa = lv_obj_get_style_image_opa(c->img, 0);
	CHECK(mid_opa >= LV_OPA_20 && mid_opa <= LV_OPA_40, "%dx%d mid opacity %d outside 20-40%%", w, h, (int)mid_opa);
	int32_t before = c->x_milli;
	home_carousel_tick_cb(home_carousel_timer);
	CHECK(c->x_milli == before - 15 * 100, "%dx%d animation x moved %d", w, h, (int)(c->x_milli - before));
	c->x_milli = home_band_w * 1000;
	home_carousel_place(c);
	CHECK(lv_obj_is_hidden(c->img), "%dx%d sleeve not faded out at right edge", w, h);
	c->x_milli = -home_cover_size * 1000;
	home_carousel_place(c);
	CHECK(lv_obj_is_hidden(c->img), "%dx%d sleeve not faded out at left edge", w, h);
	c->x_milli = -home_cover_size * 1000 - 10;
	fake_ms = 1050;
	home_last_tick = 1000;
	home_carousel_tick_cb(home_carousel_timer);
	CHECK(c->x_milli > 0, "%dx%d sleeve did not wrap to the right (%d)", w, h, (int)c->x_milli);

	// text_menu off: old tile layout restored, carousel removed and paused.
	gridpage_set_text_menu(false);
	lv_obj_update_layout(main_menu_screen);
	lv_obj_t *grid = home_carousel_grid ? home_carousel_grid : NULL;
	if (!grid) {
		// shape_grid cleared the pointer with the carousel; find the main grid in tile_grids.
		for (int i = 0; i < tile_grid_count; i++) {
			if (lv_obj_get_parent(tile_grids[i].grid) == main_menu_screen) {
				grid = tile_grids[i].grid;
				break;
			}
		}
	}
	CHECK(home_carousel == NULL, "%dx%d carousel left after text_menu off", w, h);
	CHECK(home_carousel_timer && lv_timer_get_paused(home_carousel_timer), "%dx%d timer running with text_menu off",
		  w, h);
	CHECK(grid != NULL, "%dx%d main grid missing after off", w, h);
	if (grid) {
		CHECK(lv_obj_get_style_flex_flow(grid, LV_PART_MAIN) == LV_FLEX_FLOW_ROW_WRAP, "%dx%d tiles not restored",
			  w, h);
		CHECK(lv_obj_get_style_flex_main_place(grid, LV_PART_MAIN) == LV_FLEX_ALIGN_START,
			  "%dx%d tile align changed with text_menu off", w, h);
		CHECK(lv_obj_get_child_count(grid) == 6, "%dx%d tile count changed", w, h);
		for (uint32_t i = 0; i < lv_obj_get_child_count(grid); i++) {
			lv_obj_t *tile = lv_obj_get_child(grid, (int32_t)i);
			CHECK(((uintptr_t)lv_obj_get_user_data(tile) & TILE_TEXT_FLAG) == 0, "%dx%d tile %u is a text line", w,
				  h, (unsigned)i);
		}
	}

	// Turn it back on while home is active: bottom-up and carousel return.
	gridpage_set_text_menu(true);
	lv_obj_update_layout(main_menu_screen);
	home_albums_ready = false;
	home_tiles_ready = false;
	// The synthetic cover was not real artwork; reset so the new scene starts clean.
	home_covers[0].has_cover = false;
	home_covers[0].x_milli = 0;
	check_layout(w, h, &cfg);

	// Leaving the page tears the layer down; coming back rebuilds it.
	lv_obj_t *other = lv_obj_create(NULL);
	lv_screen_load(other);
	CHECK(home_carousel == NULL, "%dx%d carousel survived leaving home", w, h);
	CHECK(home_carousel_timer && lv_timer_get_paused(home_carousel_timer), "%dx%d timer survived leaving home", w, h);
	lv_screen_load(main_menu_screen);
	CHECK(home_carousel != NULL && home_carousel_timer && !lv_timer_get_paused(home_carousel_timer),
		  "%dx%d carousel did not return on home", w, h);

	// Animations off: no carousel, timer paused.
	motion_set_enabled(false);
	lv_screen_load(other);
	lv_screen_load(main_menu_screen);
	CHECK(home_carousel == NULL, "%dx%d carousel shown with animations off", w, h);
	CHECK(home_carousel_timer && lv_timer_get_paused(home_carousel_timer), "%dx%d timer runs with animations off",
		  w, h);
	motion_set_enabled(true);
	lv_screen_load(other);
	lv_screen_load(main_menu_screen);
	CHECK(home_carousel != NULL, "%dx%d carousel missing after animations on", w, h);

	// Theme changes repaint the text page without stacking a second carousel.
	for (int mode = 0; mode < THEME_MODE_COUNT; mode++) {
		theme_set_mode(mode);
		lv_obj_update_layout(main_menu_screen);
		CHECK(home_carousel != NULL && gui_obj_alive(home_carousel), "%dx%d carousel gone in theme %d", w, h, mode);
		check_layout(w, h, &cfg);
	}
	theme_set_mode(0);

	// Cleanup before the next panel size.
	home_carousel_hide();
	lv_obj_t *blank = lv_obj_create(NULL);
	lv_screen_load(blank);
	lv_obj_delete(main_menu_screen);
	main_menu_screen = NULL;
	lv_display_delete(disp);
	free(fb);
	tile_grid_count = 0;
	home_carousel_timer = NULL;
}

int main(void) {
	mkdir(TEST_ROOT, 0755);
	remove(TEST_CONFIG);
	FILE *seed = fopen(TEST_CONFIG, "w");
	if (seed) {
		fclose(seed);
	}
	CHECK(config_init(TEST_CONFIG), "config_init failed");
	config_set_bool("ui", "text_menu", true);
	config_set_bool("ui", "animations", true);
	config_save();

	lv_init();
	lv_tick_set_cb(fake_tick_get);
	if (!fonts_init()) {
		fprintf(stderr, "fonts_init failed\n");
		return 1;
	}
	theme_init();

	run_scene(480, 800);
	run_scene(320, 640);

	remove(TEST_CONFIG);
	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
