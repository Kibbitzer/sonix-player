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
#include "src/gui/shell/rageos_ui.h"
#include "src/gui/shell/theme.h"
#include "src/gui/settings/settings.h"
#include "src/gui/settings/rageos.h"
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

static lv_obj_t *main_menu_grid_now(void) {
	for (int i = 0; i < tile_grid_count; i++) {
		if (tile_grids[i].grid && lv_obj_get_parent(tile_grids[i].grid) == main_menu_screen) {
			return tile_grids[i].grid;
		}
	}
	return NULL;
}

static const lv_image_dsc_t *const simple_main_icons[6] = {
	&icon_home_music,
	&icon_simpledark_streaming,
	&icon_home_wireless,
	&icon_home_audiobooks,
	&icon_home_more,
	&icon_home_settings,
};

static const lv_image_dsc_t *const metro_main_icons[6] = {
	&icon_menu_metro_music,
	&icon_menu_metro_streaming,
	&icon_menu_metro_wireless,
	&icon_menu_metro_audiobooks,
	&icon_menu_metro_more,
	&icon_menu_metro_settings,
};

static const lv_image_dsc_t *const original_main_icons[6] = {
	&icon_menu_music,
	&icon_menu_streaming,
	&icon_menu_wireless,
	&icon_menu_audiobooks,
	&icon_menu_more,
	&icon_menu_settings,
};

static void check_simple_tile_icons(int w, int h, lv_obj_t *grid) {
	for (uint32_t i = 0; i < 6; i++) {
		lv_obj_t *tile = lv_obj_get_child(grid, (int32_t)i);
		CHECK(tile != NULL, "%dx%d tile %u missing", w, h, (unsigned)i);
		if (!tile) {
			continue;
		}
		lv_obj_t *img = tile_icon(tile);
		const lv_image_dsc_t *src = img ? lv_image_get_src(img) : NULL;
		CHECK(src == simple_main_icons[i], "%dx%d tile %u shows icon style instead of SimpleDark artwork", w, h,
			  (unsigned)i);
		uintptr_t mark = (uintptr_t)lv_obj_get_user_data(tile);
		CHECK((mark & TILE_KEEP_COLOR_FLAG) != 0, "%dx%d tile %u drops its colours", w, h, (unsigned)i);
		CHECK((mark & TILE_MONO_FLAG) == 0, "%dx%d tile %u treated as monochrome", w, h, (unsigned)i);
		CHECK(lv_obj_get_style_image_recolor_opa(img, 0) == LV_OPA_TRANSP,
			  "%dx%d tile %u recolours SimpleDark artwork", w, h, (unsigned)i);
	}
}

static void check_icon_style_table(int w, int h) {
	for (size_t i = 0; i < sizeof(simple_icons) / sizeof(simple_icons[0]); i++) {
		CHECK(simple_icon_for(simple_icons[i].original) == simple_icons[i].simple,
			  "%dx%d original icon %u does not map to SimpleDark", w, h, (unsigned)i);
		CHECK(simple_icon_for(simple_icons[i].metro) == simple_icons[i].simple,
			  "%dx%d metro icon %u does not map to SimpleDark", w, h, (unsigned)i);
	}
}

static void run_simple_dark_scene(int w, int h) {
	gridpage_set_text_menu(false);
	theme_set_mode(THEME_MODE_SIMPLE_DARK);
	// Must already be Metro from the previous scene or process default; changing
	// it while no screen exists would touch the stale main-menu grid pointer.
	CHECK(main_menu_icon_theme() == ICON_THEME_METRO, "%dx%d icon style not restored to Metro", w, h);

	uint8_t *fb = NULL;
	lv_display_t *disp = new_display(w, h, &fb);
	(void)disp;

	main_menu_screen = lv_obj_create(NULL);
	gui_config_t cfg = {
		.screen_width = (uint32_t)w, .screen_height = (uint32_t)h, .top_bar_height = 44, .padding = 15,
		.sd_root_path = TEST_ROOT};
	lv_screen_load(main_menu_screen);
	main_menu_init(&cfg);
	lv_obj_update_layout(main_menu_screen);

	lv_obj_t *grid = main_menu_grid_now();
	CHECK(grid != NULL && gui_obj_alive(grid), "%dx%d SimpleDark main grid missing", w, h);
	if (!grid) {
		lv_obj_delete(main_menu_screen);
		main_menu_screen = NULL;
		lv_display_delete(disp);
		free(fb);
		tile_grid_count = 0;
		return;
	}
	CHECK(lv_obj_get_child_count(grid) == 6, "%dx%d SimpleDark tile count %u", w, h,
		  (unsigned)lv_obj_get_child_count(grid));
	CHECK(lv_obj_get_style_pad_left(grid, LV_PART_MAIN) == THEME_SIMPLE_DARK_GAP &&
			  lv_obj_get_style_pad_right(grid, LV_PART_MAIN) == THEME_SIMPLE_DARK_GAP &&
			  lv_obj_get_style_pad_top(grid, LV_PART_MAIN) == THEME_SIMPLE_DARK_GAP &&
			  lv_obj_get_style_pad_bottom(grid, LV_PART_MAIN) == THEME_SIMPLE_DARK_GAP,
		  "%dx%d SimpleDark grid padding %d/%d/%d/%d", w, h, (int)lv_obj_get_style_pad_left(grid, LV_PART_MAIN),
		  (int)lv_obj_get_style_pad_right(grid, LV_PART_MAIN), (int)lv_obj_get_style_pad_top(grid, LV_PART_MAIN),
		  (int)lv_obj_get_style_pad_bottom(grid, LV_PART_MAIN));
	CHECK(lv_obj_get_style_pad_column(grid, LV_PART_MAIN) == THEME_SIMPLE_DARK_GAP,
		  "%dx%d SimpleDark grid column gap %d", w, h, (int)lv_obj_get_style_pad_column(grid, LV_PART_MAIN));
	CHECK(lv_obj_get_style_pad_row(grid, LV_PART_MAIN) == THEME_SIMPLE_DARK_GAP, "%dx%d SimpleDark grid row gap %d",
		  w, h, (int)lv_obj_get_style_pad_row(grid, LV_PART_MAIN));

	lv_area_t ga;
	lv_obj_get_coords(grid, &ga);
	int32_t left = ga.x1 + lv_obj_get_style_pad_left(grid, LV_PART_MAIN);
	int32_t right = ga.x2 - lv_obj_get_style_pad_right(grid, LV_PART_MAIN);
	int32_t top = ga.y1 + lv_obj_get_style_pad_top(grid, LV_PART_MAIN);
	int32_t bottom = ga.y2 - lv_obj_get_style_pad_bottom(grid, LV_PART_MAIN);

	lv_area_t first_col = {0};
	lv_area_t row_start[3] = {{0}};
	int32_t col_left[2] = {0};
	int32_t row_top[3] = {0};
	bool col_seen[2] = {false, false};
	int cols = 0, rows = 0;
	for (uint32_t i = 0; i < 6; i++) {
		lv_obj_t *tile = lv_obj_get_child(grid, (int32_t)i);
		lv_area_t a;
		lv_obj_get_coords(tile, &a);
		CHECK(a.x1 >= left && a.x2 <= right && a.y1 >= top && a.y2 <= bottom,
			  "%dx%d tile %u outside grid content (%d,%d)-(%d,%d) in (%d,%d)-(%d,%d)", w, h, (unsigned)i,
			  (int)a.x1, (int)a.y1, (int)a.x2, (int)a.y2, (int)left, (int)top, (int)right, (int)bottom);
		CHECK(a.x1 < a.x2 && a.y1 < a.y2, "%dx%d tile %u has empty size", w, h, (unsigned)i);
		lv_obj_t *label = lv_obj_get_child(tile, TILE_LABEL_CHILD);
		CHECK(label != NULL && lv_obj_get_style_pad_left(label, LV_PART_MAIN) == SIMPLE_DARK_CAPTION_INSET,
			  "%dx%d tile %u SimpleDark caption inset %d", w, h, (unsigned)i,
			  label ? (int)lv_obj_get_style_pad_left(label, LV_PART_MAIN) : -1);
		int col = (int)i % 2;
		int row = (int)i / 2;
		if (!col_seen[col]) {
			col_seen[col] = true;
			col_left[col] = a.x1;
			cols++;
		} else {
			CHECK(a.x1 == col_left[col], "%dx%d tile %u misaligned in column %d (%d != %d)", w, h, (unsigned)i,
				  col, (int)a.x1, (int)col_left[col]);
		}
		if (i == 0) {
			first_col = a;
		}
		if (i % 2 == 0) {
			row_start[row] = a;
			row_top[row] = a.y1;
			rows++;
		} else {
			CHECK(a.y1 == row_start[row].y1 && a.y2 == row_start[row].y2,
				  "%dx%d tile %u misaligned in row %d", w, h, (unsigned)i, row);
		}
	}
	CHECK(cols == 2 && rows == 3, "%dx%d SimpleDark grid is %dx%d, expected 2x3", w, h, cols, rows);
	CHECK(row_top[1] > row_top[0] && row_top[2] > row_top[1], "%dx%d rows out of order", w, h);
	CHECK(first_col.x2 < col_left[1], "%dx%d columns overlap", w, h);

	// Settings is the sixth tile, bottom right, inside the grid and wired to
	// the settings page.
	lv_obj_t *settings_tile = lv_obj_get_child(grid, 5);
	lv_area_t sa;
	lv_obj_get_coords(settings_tile, &sa);
	CHECK(sa.x1 >= left && sa.x2 <= right && sa.y1 >= top && sa.y2 <= bottom,
		  "%dx%d Settings tile unreachable (%d,%d)-(%d,%d)", w, h, (int)sa.x1, (int)sa.y1, (int)sa.x2,
		  (int)sa.y2);
	CHECK(sa.y1 > first_col.y1, "%dx%d Settings tile not below the first row", w, h);
	tile_grid_t *slot = tile_info(grid);
	CHECK(slot && slot->entries && slot->count == 6, "%dx%d SimpleDark grid entries missing", w, h);
	if (slot && slot->entries && slot->count == 6) {
		CHECK(slot->entries[5].target == &settings_screen, "%dx%d Settings tile target wrong", w, h);
	}
	uintptr_t settings_mark = (uintptr_t)lv_obj_get_user_data(settings_tile);
	CHECK((settings_mark & TILE_UNAVAILABLE_FLAG) == 0, "%dx%d Settings tile unavailable", w, h);

	check_icon_style_table(w, h);
	check_simple_tile_icons(w, h, grid);

	// Switch icon style while SimpleDark is active: both Original and Metro
	// entries must still use SimpleDark's coloured artwork.
	main_menu_set_icon_theme(ICON_THEME_ORIGINAL);
	lv_obj_update_layout(main_menu_screen);
	check_simple_tile_icons(w, h, main_menu_grid_now());
	main_menu_set_icon_theme(ICON_THEME_METRO);
	lv_obj_update_layout(main_menu_screen);
	check_simple_tile_icons(w, h, main_menu_grid_now());

	// Other themes keep the selected icon style: Metro shows the white Metro
	// glyphs on Metro tiles; Original keeps the original artwork's colours.
	theme_set_mode(THEME_MODE_METRO);
	lv_obj_update_layout(main_menu_screen);
	grid = main_menu_grid_now();
	for (uint32_t i = 0; i < 6; i++) {
		lv_obj_t *tile = lv_obj_get_child(grid, (int32_t)i);
		lv_obj_t *img = tile_icon(tile);
		CHECK(lv_image_get_src(img) == metro_main_icons[i], "%dx%d Metro icon %u mismatch", w, h, (unsigned)i);
		uintptr_t mark = (uintptr_t)lv_obj_get_user_data(tile);
		CHECK((mark & TILE_MONO_FLAG) != 0 && (mark & TILE_KEEP_COLOR_FLAG) == 0,
			  "%dx%d Metro icon %u recolour flags wrong", w, h, (unsigned)i);
		lv_obj_t *label = lv_obj_get_child(tile, TILE_LABEL_CHILD);
		CHECK(label && lv_obj_get_style_pad_left(label, LV_PART_MAIN) == 0,
			  "%dx%d tile %u keeps SimpleDark caption inset outside SimpleDark", w, h, (unsigned)i);
	}
	main_menu_set_icon_theme(ICON_THEME_ORIGINAL);
	lv_obj_update_layout(main_menu_screen);
	grid = main_menu_grid_now();
	for (uint32_t i = 0; i < 6; i++) {
		lv_obj_t *tile = lv_obj_get_child(grid, (int32_t)i);
		lv_obj_t *img = tile_icon(tile);
		CHECK(lv_image_get_src(img) == original_main_icons[i], "%dx%d Original icon %u mismatch", w, h,
			  (unsigned)i);
		uintptr_t mark = (uintptr_t)lv_obj_get_user_data(tile);
		CHECK((mark & TILE_KEEP_COLOR_FLAG) != 0 && (mark & TILE_MONO_FLAG) == 0,
			  "%dx%d Original icon %u keep-colour flags wrong", w, h, (unsigned)i);
	}
	theme_set_mode(THEME_MODE_DARK);
	lv_obj_update_layout(main_menu_screen);
	main_menu_set_icon_theme(ICON_THEME_METRO);
	lv_obj_update_layout(main_menu_screen);
	grid = main_menu_grid_now();
	for (uint32_t i = 0; i < 6; i++) {
		lv_obj_t *tile = lv_obj_get_child(grid, (int32_t)i);
		CHECK(lv_image_get_src(tile_icon(tile)) == metro_main_icons[i], "%dx%d Dark Metro icon %u mismatch", w,
			  h, (unsigned)i);
	}
	theme_set_mode(THEME_MODE_SIMPLE_DARK);
	lv_obj_update_layout(main_menu_screen);
	check_simple_tile_icons(w, h, main_menu_grid_now());

	// Cleanup before the next panel size.
	lv_obj_t *blank = lv_obj_create(NULL);
	lv_screen_load(blank);
	lv_obj_delete(main_menu_screen);
	main_menu_screen = NULL;
	lv_display_delete(disp);
	free(fb);
	tile_grid_count = 0;
	home_carousel_timer = NULL;
}

static void run_home_screen_scene(int w, int h, const char *tiles, const lv_image_dsc_t *const *expected,
								  const char *label) {
	gridpage_set_text_menu(false);
	theme_set_mode(THEME_MODE_DARK);
	config_set_bool("rageos", "home_screen", true);
	config_set("home", "tiles", tiles ? tiles : "");
	config_save();

	uint8_t *fb = NULL;
	lv_display_t *disp = new_display(w, h, &fb);
	(void)disp;

	main_menu_screen = lv_obj_create(NULL);
	gui_config_t cfg = {
		.screen_width = (uint32_t)w, .screen_height = (uint32_t)h, .top_bar_height = 44, .padding = 15,
		.sd_root_path = TEST_ROOT};
	lv_screen_load(main_menu_screen);
	main_menu_init(&cfg);
	lv_obj_update_layout(main_menu_screen);

	lv_obj_t *grid = main_menu_grid_now();
	CHECK(grid != NULL && gui_obj_alive(grid), "%dx%d home %s grid missing", w, h, label);
	if (grid) {
		CHECK(lv_obj_get_child_count(grid) == 6, "%dx%d home %s tile count %u", w, h, label,
			  (unsigned)lv_obj_get_child_count(grid));
		CHECK(lv_color_eq(lv_obj_get_style_bg_color(main_menu_screen, LV_PART_MAIN), RAGEOS_COLOR_BG),
			  "%dx%d home %s page not pure black", w, h, label);
		int expect_h = w >= 480 && h >= 800 ? RAGEOS_TILE_H_R1 : w >= 480 && h >= 720 ? RAGEOS_TILE_H_R3 : -1;
		for (uint32_t i = 0; i < 6; i++) {
			lv_obj_t *tile = lv_obj_get_child(grid, (int32_t)i);
			lv_obj_t *img = tile_icon(tile);
			CHECK(img && lv_image_get_src(img) == expected[i], "%dx%d home %s tile %u order wrong", w, h, label,
				  (unsigned)i);
			CHECK(lv_obj_get_style_radius(tile, LV_PART_MAIN) == RAGEOS_TILE_RADIUS,
				  "%dx%d home %s tile %u radius %d", w, h, label, (unsigned)i,
				  (int)lv_obj_get_style_radius(tile, LV_PART_MAIN));
			CHECK(lv_color_eq(lv_obj_get_style_bg_color(tile, LV_PART_MAIN), RAGEOS_COLOR_CARD),
				  "%dx%d home %s tile %u card colour wrong", w, h, label, (unsigned)i);
			CHECK(lv_obj_get_child_count(tile) == 3, "%dx%d home %s tile %u missing subtitle (%u children)", w, h,
				  label, (unsigned)i, (unsigned)lv_obj_get_child_count(tile));
			if (expect_h > 0) {
				CHECK(lv_obj_get_height(tile) == expect_h, "%dx%d home %s tile %u height %d != %d", w, h, label,
					  (unsigned)i, (int)lv_obj_get_height(tile), expect_h);
			}
			lv_area_t a;
			lv_obj_get_coords(tile, &a);
			CHECK(a.x1 >= RAGEOS_HOME_PAD && a.y1 >= 44 + RAGEOS_HOME_PAD,
				  "%dx%d home %s tile %u outside card grid (%d,%d)", w, h, label, (unsigned)i, (int)a.x1, (int)a.y1);
		}
		CHECK(lv_obj_get_style_pad_left(grid, LV_PART_MAIN) == RAGEOS_HOME_PAD &&
				  lv_obj_get_style_pad_column(grid, LV_PART_MAIN) == RAGEOS_HOME_GAP,
			  "%dx%d home %s grid padding/gap wrong", w, h, label);
	}

	lv_obj_t *blank = lv_obj_create(NULL);
	lv_screen_load(blank);
	lv_obj_delete(main_menu_screen);
	main_menu_screen = NULL;
	lv_display_delete(disp);
	free(fb);
	tile_grid_count = 0;
	home_carousel_timer = NULL;

	config_set_bool("rageos", "home_screen", false);
	config_set("home", "tiles", "");
	config_save();
}

static void check_home_order(int w, int h, lv_obj_t *grid, const lv_image_dsc_t *const *expected, const char *label) {
	CHECK(grid != NULL && gui_obj_alive(grid), "%dx%d home %s grid missing", w, h, label);
	if (!grid) {
		return;
	}
	CHECK(lv_obj_get_child_count(grid) == 6, "%dx%d home %s tile count %u", w, h, label,
		  (unsigned)lv_obj_get_child_count(grid));
	for (uint32_t i = 0; i < 6; i++) {
		lv_obj_t *tile = lv_obj_get_child(grid, (int32_t)i);
		lv_obj_t *img = tile_icon(tile);
		CHECK(img && lv_image_get_src(img) == expected[i], "%dx%d home %s tile %u order wrong", w, h, label,
			  (unsigned)i);
	}
}

static void run_home_refresh_scene(int w, int h) {
	gridpage_set_text_menu(false);
	theme_set_mode(THEME_MODE_DARK);
	config_set_bool("rageos", "home_screen", false);
	config_set("home", "tiles", "");
	config_save();

	uint8_t *fb = NULL;
	lv_display_t *disp = new_display(w, h, &fb);
	(void)disp;
	main_menu_screen = lv_obj_create(NULL);
	gui_config_t cfg = {
		.screen_width = (uint32_t)w, .screen_height = (uint32_t)h, .top_bar_height = 44, .padding = 15,
		.sd_root_path = TEST_ROOT};
	lv_screen_load(main_menu_screen);
	main_menu_init(&cfg);
	lv_obj_update_layout(main_menu_screen);

	static const lv_image_dsc_t *const base_order[6] = {
		&icon_menu_metro_music, &icon_menu_metro_streaming, &icon_menu_metro_wireless,
		&icon_menu_metro_audiobooks, &icon_menu_metro_more, &icon_menu_metro_settings,
	};
	static const lv_image_dsc_t *const rage_order[6] = {
		&icon_menu_metro_music, &icon_menu_metro_streaming, &icon_menu_metro_wireless,
		&icon_menu_metro_audiobooks, &icon_menu_metro_settings, &icon_menu_metro_more,
	};
	check_home_order(w, h, main_menu_grid_now(), base_order, "base");
	rageos_feature_set(RAGEOS_FEATURE_HOME_SCREEN, true);
	main_menu_refresh();
	lv_obj_update_layout(main_menu_screen);
	check_home_order(w, h, main_menu_grid_now(), rage_order, "toggle-on");
	rageos_feature_set(RAGEOS_FEATURE_HOME_SCREEN, false);
	main_menu_refresh();
	lv_obj_update_layout(main_menu_screen);
	check_home_order(w, h, main_menu_grid_now(), base_order, "toggle-off");

	lv_obj_t *blank = lv_obj_create(NULL);
	lv_screen_load(blank);
	lv_obj_delete(main_menu_screen);
	main_menu_screen = NULL;
	lv_display_delete(disp);
	free(fb);
	tile_grid_count = 0;
	home_carousel_timer = NULL;
	config_set_bool("rageos", "home_screen", false);
	config_set("home", "tiles", "");
	config_save();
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
	run_simple_dark_scene(480, 800);
	run_simple_dark_scene(320, 640);

	// Rage-os Home screen toggle: Settings before More by default, and the
	// optional [home] tiles list reorders the six built-in tiles (unknown or
	// missing names left out/appended in the default order).
	static const lv_image_dsc_t *const rage_default[6] = {
		&icon_menu_metro_music, &icon_menu_metro_streaming, &icon_menu_metro_wireless,
		&icon_menu_metro_audiobooks, &icon_menu_metro_settings, &icon_menu_metro_more,
	};
	static const lv_image_dsc_t *const rage_custom[6] = {
		&icon_menu_metro_settings, &icon_menu_metro_music, &icon_menu_metro_wireless,
		&icon_menu_metro_audiobooks, &icon_menu_metro_more, &icon_menu_metro_streaming,
	};
	run_home_screen_scene(480, 800, NULL, rage_default, "default");
	run_home_screen_scene(320, 640, NULL, rage_default, "default");
	run_home_screen_scene(480, 800, "settings,music,networks,audiobooks,more,streaming,bogus,music",
						  rage_custom, "custom");
	run_home_screen_scene(320, 640, "settings,music,networks,audiobooks,more,streaming,bogus,music",
						  rage_custom, "custom");
	run_home_refresh_scene(480, 800);
	run_home_refresh_scene(320, 640);

	remove(TEST_CONFIG);
	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
