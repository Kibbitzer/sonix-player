#include "screensavergrid.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "lvgl/lvgl.h"

#include "src/gui/flappybird/flappybird.h"
#include "src/gui/gearboy/gearboyplay.h"
#include "src/gui/nowplaying/cover.h"
#include "src/gui/nowplaying/coverloader.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/settings/screensaver.h"
#include "src/gui/settings/timeset.h"
#include "src/gui/shell/confirm.h"
#include "src/gui/shell/popover.h"
#include "src/gui/shell/powermenu.h"
#include "src/gui/shell/quickpanel.h"
#include "src/gui/shell/theme.h"
#include "src/system/core/config.h"
#include "src/system/device/power.h"
#include "src/system/device/usb.h"
#include "src/system/gearboy/gearboy.h"

// The cover grid is a slow, quiet thing: a pan drifting a few pixels a second
// and one tile at a time turning over. 70 ms is around 14 frames a second,
// which is enough for the pan and the flip without burning the core the audio
// decoder lives on. While it is not up the timer only checks the conditions,
// four times a second.
#define GRID_TICK_MS 70
#define GRID_HIDDEN_TICK_MS 250

// Show after this much input silence, with the screen still on and the mode
// allowing it. Shorter than the default 30 s screen-off timeout so the grid
// gets a moment on screen before the panel blanks, and it never holds the
// screen on: the power code's own idle clock is untouched.
#define GRID_IDLE_MS 10000u

#define GRID_COLS_DEFAULT 3
#define GRID_COLS_MIN 2
#define GRID_COLS_MAX 5

// A tile thumbnail is requested at the cell size, capped below the display
// cache ceiling (216) and close to the 128-192 px the layout targets.
#define GRID_TILE_PX_MAX 192

#define GRID_PAUSE_MIN_MS 1800
#define GRID_PAUSE_MAX_MS 6500
#define GRID_FLIP_MIN_MS 450
#define GRID_FLIP_MAX_MS 1100
#define GRID_PAN_TURN_MIN_MS 3500
#define GRID_PAN_TURN_MAX_MS 9000
#define GRID_PAN_SPEED_MIN 8
#define GRID_PAN_SPEED_MAX 22

#define GRID_ALBUM_BAD (-1)
#define GRID_ALBUM_UNKNOWN 0
#define GRID_ALBUM_OK 1
#define GRID_RETRY_MAX 8

typedef enum {
	LOAD_NONE = 0,
	LOAD_CURRENT,
	LOAD_NEXT,
} load_kind_t;

typedef enum {
	FLIP_IDLE = 0,
	FLIP_WAIT_COVER,
	FLIP_RUNNING,
} flip_state_t;

typedef struct {
	lv_obj_t *box;
	lv_obj_t *img;
	cover_image_t cover;   // what the tile shows
	cover_image_t pending; // the next cover, loaded before the flip starts
	bool has_cover;
	bool has_pending;
	bool ready; // the first cover attempt has finished (or nothing exists)
	int album;  // index into albums, or -1
	int load_album;
	load_kind_t loading;
	flip_state_t flip_state;
	int flip_axis; // 0 x, 1 y
	int flip_angle;
	uint32_t flip_elapsed;
	uint32_t flip_duration;
	bool flipped;
	uint32_t pause_left;
	int fails;
	int slot_x;
	int slot_y;
} tile_t;

static lv_obj_t *overlay;
static lv_timer_t *tick_timer;
static bool visible;
static int screen_w, screen_h;
static bool geometry_built;
static int cols, rows, cell_size, pool_w, pool_h, pool_count, tile_px;
static tile_t tiles[COVERLOADER_GRID_COUNT];

// Panning: the tile plane advances vertically/horizontally while the pool's
// slot indices rotate when it crosses a cell, so the grid wraps forever with
// no blanks and no tiles moving backwards.
static int frac_milli_x, frac_milli_y;
static int pan_vx, pan_vy;
static uint32_t pan_turn_left;
static uint32_t last_anim_ms;

// A bounded sample of album representative tracks, filled by the cover
// loader's worker. The module owns this copy; the worker's stays in its job.
static char albums[COVERLOADER_ALBUM_PATHS_MAX][COVERLOADER_ALBUM_PATH_LEN];
static int8_t album_state[COVERLOADER_ALBUM_PATHS_MAX];
static int albums_count;
static bool albums_ready;
static bool albums_requested;
static void grid_request_albums(void);

static uint32_t rng_state = 0x9e3779b9u;
static bool (*charger_hook)(void);

static void grid_show(void);
static void grid_hide(bool notify);
static void grid_tick_cb(lv_timer_t *timer);

// ---------------------------------------------------------------------------
// small helpers
// ---------------------------------------------------------------------------

static uint32_t rng_next(void) {
	uint32_t x = rng_state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	rng_state = x ? x : 0x9e3779b9u;
	return rng_state;
}

static int rng_range(int lo, int hi) {
	if (hi <= lo) {
		return lo;
	}
	return lo + (int)(rng_next() % (uint32_t)(hi - lo + 1));
}

static int rng_sign(void) { return (rng_next() & 1u) ? 1 : -1; }

static int clamp_cols(int value) {
	if (value < GRID_COLS_MIN) {
		return GRID_COLS_MIN;
	}
	if (value > GRID_COLS_MAX) {
		return GRID_COLS_MAX;
	}
	return value;
}

static screensavergrid_mode_t clamp_mode(long value) {
	if (value <= SCREENSAVERGRID_OFF) {
		return SCREENSAVERGRID_OFF;
	}
	if (value >= SCREENSAVERGRID_ALWAYS) {
		return SCREENSAVERGRID_ALWAYS;
	}
	return (screensavergrid_mode_t)value;
}

screensavergrid_mode_t screensavergrid_mode(void) {
	const char *raw = config_get("screen", "screensaver_covers_mode", NULL);
	if (raw && raw[0]) {
		return clamp_mode(config_get_int("screen", "screensaver_covers_mode", SCREENSAVERGRID_CHARGING));
	}
	// Older configs only have the boolean, written by R8/R12: true was the
	// charger-only grid, false was disabled. Preserve both readings.
	const char *legacy = config_get("screen", "screensaver_covers", NULL);
	if (legacy && legacy[0]) {
		return config_get_bool("screen", "screensaver_covers", true) ? SCREENSAVERGRID_CHARGING
																	: SCREENSAVERGRID_OFF;
	}
	return SCREENSAVERGRID_CHARGING;
}

void screensavergrid_set_mode(screensavergrid_mode_t mode) {
	mode = clamp_mode((long)mode);
	config_set_int("screen", "screensaver_covers_mode", (long)mode);
	// Keep the legacy boolean in step so an older build still sees on/off.
	config_set_bool("screen", "screensaver_covers", mode != SCREENSAVERGRID_OFF);
	config_save();
	if (mode == SCREENSAVERGRID_OFF && visible) {
		grid_hide(false);
	}
	if (mode != SCREENSAVERGRID_OFF) {
		grid_request_albums();
	}
}

bool screensavergrid_get_enabled(void) { return screensavergrid_mode() != SCREENSAVERGRID_OFF; }

void screensavergrid_set_enabled(bool on) { screensavergrid_set_mode(on ? SCREENSAVERGRID_CHARGING : SCREENSAVERGRID_OFF); }

int screensavergrid_cols(void) {
	return clamp_cols((int)config_get_int("screen", "screensaver_covers_cols", GRID_COLS_DEFAULT));
}

void screensavergrid_set_cols(int value) {
	config_set_int("screen", "screensaver_covers_cols", clamp_cols(value));
	config_save();
}

bool screensavergrid_is_visible(void) { return visible; }

void screensavergrid_dismiss(void) {
	if (visible) {
		grid_hide(true);
	}
}

void screensavergrid_on_screen_off(void) {
	if (visible) {
		grid_hide(false);
	}
}

void screensavergrid_set_rng_seed(uint32_t seed) { rng_state = seed ? seed : 0x9e3779b9u; }

void screensavergrid_set_charger_hook(bool (*hook)(void)) { charger_hook = hook; }

static bool charger_connected(void) { return charger_hook ? charger_hook() : usb_vbus_present(); }

static bool grid_blocked(void) {
	if (screensaver_is_visible() || quickpanel_is_open() || popover_is_open() || confirm_is_open() ||
		gui_popup_visible() || gui_modal_visible() || powermenu_is_open() || player_sheet_is_open() ||
		gearboy_running() || timeset_is_open()) {
		return true;
	}
	lv_obj_t *active = lv_screen_active();
	return active == flappybird_screen || active == gearboyplay_screen;
}

// ---------------------------------------------------------------------------
// tile state
// ---------------------------------------------------------------------------

static void tile_set_source(tile_t *t) {
	lv_image_set_src(t->img, NULL);
	if (!t->has_cover) {
		return;
	}
	lv_image_set_src(t->img, &t->cover.dsc);
	int w = (int)t->cover.dsc.header.w;
	int h = (int)t->cover.dsc.header.h;
	if (w < 1) {
		w = 1;
	}
	if (h < 1) {
		h = 1;
	}
	lv_obj_set_size(t->img, w, h);
	lv_obj_center(t->img);
}

static void tile_reset_visual(tile_t *t) {
	lv_image_set_scale_x(t->img, LV_SCALE_NONE);
	lv_image_set_scale_y(t->img, LV_SCALE_NONE);
	lv_obj_set_style_image_opa(t->img, LV_OPA_COVER, 0);
}

static void tile_apply_angle(tile_t *t) {
	int angle = t->flip_angle;
	if (angle < 0) {
		angle = 0;
	}
	if (angle > 180) {
		angle = 180;
	}
	float rad = (float)angle * 3.14159265f / 180.0f;
	int scale = (int)(cosf(rad) * (float)LV_SCALE_NONE);
	if (scale < 0) {
		scale = -scale;
	}
	if (scale < 12) {
		scale = 12; // an edge, not a division by zero
	}
	uint32_t sx = LV_SCALE_NONE;
	uint32_t sy = LV_SCALE_NONE;
	if (t->flip_axis == 0) {
		sx = (uint32_t)scale;
	} else {
		sy = (uint32_t)scale;
	}
	lv_image_set_scale_x(t->img, sx);
	lv_image_set_scale_y(t->img, sy);
	// Darken toward the edge so the turn reads as a card: brightest face-on,
	// almost black at 90 degrees.
	lv_opa_t opa = (lv_opa_t)(70 + scale * (LV_OPA_COVER - 70) / LV_SCALE_NONE);
	lv_obj_set_style_image_opa(t->img, opa, 0);
}

static void tile_schedule_pause(tile_t *t) {
	t->flip_state = FLIP_IDLE;
	t->pause_left = (uint32_t)rng_range(GRID_PAUSE_MIN_MS, GRID_PAUSE_MAX_MS);
	t->flip_angle = 0;
	t->flip_elapsed = 0;
	t->flipped = false;
	t->fails = 0;
}

static void tile_clear(tile_t *t, int index) {
	if (t->loading != LOAD_NONE) {
		coverloader_release(COVERLOADER_GRID_BASE + index);
		t->loading = LOAD_NONE;
	}
	if (t->img) {
		lv_image_set_src(t->img, NULL);
		tile_reset_visual(t);
	}
	cover_free(&t->cover);
	cover_free(&t->pending);
	t->has_cover = false;
	t->has_pending = false;
	t->ready = false;
	t->album = -1;
	t->flip_state = FLIP_IDLE;
	t->flip_angle = 0;
	t->flip_elapsed = 0;
	t->flipped = false;
	t->fails = 0;
}

// Picks an album with artwork left to try. Skips the album already on the tile
// (so a flip never repeats the same sleeve) and any album already found to
// have no artwork during this showing.
static int pick_album(int exclude) {
	if (albums_count <= 0) {
		return -1;
	}
	int usable = 0;
	for (int i = 0; i < albums_count; i++) {
		if (album_state[i] != GRID_ALBUM_BAD) {
			usable++;
		}
	}
	if (usable == 0) {
		return -1;
	}
	int start = (int)(rng_next() % (uint32_t)albums_count);
	for (int pass = 0; pass < 2; pass++) {
		for (int n = 0; n < albums_count; n++) {
			int i = (start + n) % albums_count;
			if (album_state[i] == GRID_ALBUM_BAD) {
				continue;
			}
			if (pass == 0 && i == exclude) {
				continue;
			}
			return i;
		}
	}
	return -1;
}

static void tile_request(tile_t *t, int index, int album_index, load_kind_t kind) {
	if (album_index < 0 || album_index >= albums_count) {
		return;
	}
	t->loading = kind;
	t->load_album = album_index;
	coverloader_request(COVERLOADER_GRID_BASE + index, albums[album_index], tile_px);
}

static void tile_swap_at_half(tile_t *t) {
	lv_image_set_src(t->img, NULL);
	cover_free(&t->cover);
	t->cover = t->pending;
	memset(&t->pending, 0, sizeof(t->pending));
	t->has_pending = false;
	t->has_cover = true;
	t->album = t->load_album;
	tile_set_source(t);
}

// ---------------------------------------------------------------------------
// geometry and panning
// ---------------------------------------------------------------------------

static void grid_build_geometry(int want_cols) {
	if (geometry_built) {
		for (int i = 0; i < pool_count; i++) {
			tile_clear(&tiles[i], i);
		}
		lv_obj_clean(overlay);
		geometry_built = false;
	}

	cols = want_cols;
	cell_size = (screen_w + cols - 1) / cols;
	if (cell_size < 1) {
		cell_size = 1;
	}
	rows = (screen_h + cell_size - 1) / cell_size;
	if (rows < 1) {
		rows = 1;
	}
	pool_w = cols + 1;
	pool_h = rows + 1;
	pool_count = pool_w * pool_h;
	if (pool_count > COVERLOADER_GRID_COUNT) {
		pool_h = COVERLOADER_GRID_COUNT / pool_w;
		pool_count = pool_w * pool_h;
	}
	tile_px = cell_size > GRID_TILE_PX_MAX ? GRID_TILE_PX_MAX : cell_size;
	if (tile_px < 1) {
		tile_px = 1;
	}

	for (int i = 0; i < pool_count; i++) {
		tile_t *t = &tiles[i];
		memset(t, 0, sizeof(*t));
		t->album = -1;
		t->slot_x = i % pool_w;
		t->slot_y = i / pool_w;
		t->box = lv_obj_create(overlay);
		lv_obj_set_size(t->box, cell_size, cell_size);
		lv_obj_set_pos(t->box, 0, 0);
		lv_obj_set_style_bg_color(t->box, lv_color_make(24, 24, 28), 0);
		lv_obj_set_style_bg_opa(t->box, LV_OPA_COVER, 0);
		lv_obj_set_style_border_width(t->box, 0, 0);
		lv_obj_set_style_shadow_width(t->box, 0, 0);
		lv_obj_set_style_pad_all(t->box, 0, 0);
		theme_set_radius(t->box, 0, 0);
		lv_obj_set_scrollable(t->box, false);
		lv_obj_set_clickable(t->box, false);
		t->img = lv_image_create(t->box);
		lv_obj_center(t->img);
	}
	geometry_built = true;
}

static void rotate_slots_x(int dir) {
	for (int i = 0; i < pool_count; i++) {
		if (dir > 0) {
			tiles[i].slot_x = (tiles[i].slot_x + pool_w - 1) % pool_w;
		} else {
			tiles[i].slot_x = (tiles[i].slot_x + 1) % pool_w;
		}
	}
}

static void rotate_slots_y(int dir) {
	for (int i = 0; i < pool_count; i++) {
		if (dir > 0) {
			tiles[i].slot_y = (tiles[i].slot_y + pool_h - 1) % pool_h;
		} else {
			tiles[i].slot_y = (tiles[i].slot_y + 1) % pool_h;
		}
	}
}

static void pan_advance(int *milli, int delta, int limit, bool horizontal) {
	if (limit <= 0) {
		return;
	}
	int span = limit * 1000;
	*milli += delta;
	while (*milli >= span) {
		*milli -= span;
		if (horizontal) {
			rotate_slots_x(1);
		} else {
			rotate_slots_y(1);
		}
	}
	while (*milli < 0) {
		*milli += span;
		if (horizontal) {
			rotate_slots_x(-1);
		} else {
			rotate_slots_y(-1);
		}
	}
}

static void pan_pick(void) {
	int mode = rng_range(0, 2);
	int vx = rng_range(GRID_PAN_SPEED_MIN, GRID_PAN_SPEED_MAX) * rng_sign();
	int vy = rng_range(GRID_PAN_SPEED_MIN, GRID_PAN_SPEED_MAX) * rng_sign();
	if (mode == 0) {
		vy = 0;
	} else if (mode == 1) {
		vx = 0;
	}
	pan_vx = vx;
	pan_vy = vy;
	pan_turn_left = (uint32_t)rng_range(GRID_PAN_TURN_MIN_MS, GRID_PAN_TURN_MAX_MS);
}

static void grid_place_tiles(void) {
	int fx = frac_milli_x / 1000;
	int fy = frac_milli_y / 1000;
	for (int i = 0; i < pool_count; i++) {
		tile_t *t = &tiles[i];
		if (!t->box) {
			continue;
		}
		lv_obj_set_pos(t->box, t->slot_x * cell_size - fx, t->slot_y * cell_size - fy);
	}
}

// ---------------------------------------------------------------------------
// albums and tile loading
// ---------------------------------------------------------------------------

static void grid_request_albums(void) {
	if (!albums_requested) {
		albums_requested = true;
		coverloader_request_album_paths();
	}
}

static void grid_assign_initial(void) {
	for (int i = 0; i < pool_count; i++) {
		tile_t *t = &tiles[i];
		int ai = pick_album(-1);
		if (ai < 0) {
			t->ready = true;
			continue;
		}
		t->fails = 0;
		tile_request(t, i, ai, LOAD_CURRENT);
	}
}

static void grid_collect_albums(void) {
	int count = 0;
	bool finished = false;
	if (!coverloader_take_album_paths(albums, COVERLOADER_ALBUM_PATHS_MAX, &count, &finished) || !finished) {
		return;
	}
	albums_requested = false;
	if (count < 0) {
		count = 0;
	}
	if (count > COVERLOADER_ALBUM_PATHS_MAX) {
		count = COVERLOADER_ALBUM_PATHS_MAX;
	}
	albums_count = count;
	for (int i = 0; i < albums_count; i++) {
		album_state[i] = GRID_ALBUM_UNKNOWN;
	}
	albums_ready = true;
	grid_assign_initial();
}

static void grid_collect_tiles(void) {
	for (int i = 0; i < pool_count; i++) {
		tile_t *t = &tiles[i];
		if (t->loading == LOAD_NONE) {
			continue;
		}
		cover_image_t image;
		memset(&image, 0, sizeof(image));
		bool finished = false;
		if (!coverloader_take(COVERLOADER_GRID_BASE + i, &image, &finished)) {
			if (!finished) {
				continue; // still decoding
			}
			// No artwork for that album: remember it for this showing and
			// move on to another.
			int alb = t->load_album;
			if (alb >= 0 && alb < albums_count) {
				album_state[alb] = GRID_ALBUM_BAD;
			}
			load_kind_t kind = t->loading;
			t->loading = LOAD_NONE;
			t->fails++;
			int next = t->fails < GRID_RETRY_MAX ? pick_album(t->album) : -1;
			if (kind == LOAD_CURRENT) {
				if (next >= 0) {
					tile_request(t, i, next, LOAD_CURRENT);
				} else {
					t->ready = true;
				}
			} else {
				if (next >= 0) {
					tile_request(t, i, next, LOAD_NEXT);
				} else {
					tile_schedule_pause(t);
				}
			}
			continue;
		}

		int alb = t->load_album;
		if (alb >= 0 && alb < albums_count) {
			album_state[alb] = GRID_ALBUM_OK;
		}
		load_kind_t kind = t->loading;
		t->loading = LOAD_NONE;
		if (kind == LOAD_CURRENT) {
			lv_image_set_src(t->img, NULL);
			cover_free(&t->cover);
			t->cover = image;
			t->has_cover = true;
			t->album = alb;
			tile_set_source(t);
			tile_reset_visual(t);
			t->ready = true;
		} else {
			cover_free(&t->pending);
			t->pending = image;
			t->has_pending = true;
			t->flip_state = FLIP_RUNNING;
			t->flip_axis = (int)(rng_next() & 1u);
			t->flip_angle = 0;
			t->flip_elapsed = 0;
			t->flip_duration = (uint32_t)rng_range(GRID_FLIP_MIN_MS, GRID_FLIP_MAX_MS);
			t->flipped = false;
			tile_apply_angle(t);
		}
	}
}

static void grid_animate_tiles(uint32_t dt) {
	for (int i = 0; i < pool_count; i++) {
		tile_t *t = &tiles[i];
		if (!t->ready) {
			continue;
		}
		if (t->flip_state == FLIP_IDLE && t->loading == LOAD_NONE) {
			if (t->pause_left > dt) {
				t->pause_left -= dt;
				continue;
			}
			int next = pick_album(t->album);
			if (next < 0) {
				t->pause_left = (uint32_t)GRID_PAUSE_MAX_MS;
				continue;
			}
			t->fails = 0;
			t->flip_state = FLIP_WAIT_COVER;
			tile_request(t, i, next, LOAD_NEXT);
			continue;
		}
		if (t->flip_state != FLIP_RUNNING) {
			continue;
		}
		t->flip_elapsed += dt;
		int angle = (int)((uint64_t)180u * t->flip_elapsed / (t->flip_duration ? t->flip_duration : 1u));
		if (angle > 180) {
			angle = 180;
		}
		if (!t->flipped && angle >= 90 && t->has_pending) {
			tile_swap_at_half(t);
			t->flipped = true;
		}
		if (angle >= 180) {
			tile_reset_visual(t);
			tile_schedule_pause(t);
			continue;
		}
		t->flip_angle = angle;
		tile_apply_angle(t);
	}
}

// ---------------------------------------------------------------------------
// show / hide / tick
// ---------------------------------------------------------------------------

static void grid_show(void) {
	if (!overlay || visible) {
		return;
	}
	int want_cols = screensavergrid_cols();
	if (!geometry_built || cols != want_cols) {
		grid_build_geometry(want_cols);
	}

	for (int i = 0; i < pool_count; i++) {
		tile_t *t = &tiles[i];
		tile_clear(t, i);
		t->slot_x = i % pool_w;
		t->slot_y = i / pool_w;
		t->pause_left = (uint32_t)rng_range(500, GRID_PAUSE_MAX_MS + 3000);
		t->flip_duration = 1;
		tile_set_source(t);
		tile_reset_visual(t);
	}

	frac_milli_x = 0;
	frac_milli_y = 0;
	pan_pick();
	last_anim_ms = lv_tick_get();
	grid_place_tiles();

	lv_obj_set_hidden(overlay, false);
	lv_obj_move_foreground(overlay);
	visible = true;
	if (tick_timer) {
		lv_timer_set_period(tick_timer, GRID_TICK_MS);
	}
	if (albums_ready) {
		for (int i = 0; i < albums_count; i++) {
			album_state[i] = GRID_ALBUM_UNKNOWN;
		}
		grid_assign_initial();
	} else {
		grid_request_albums();
		grid_collect_albums();
	}
}

static void grid_hide(bool notify) {
	if (!visible) {
		return;
	}
	for (int i = 0; i < pool_count; i++) {
		tile_clear(&tiles[i], i);
	}
	lv_obj_set_hidden(overlay, true);
	visible = false;
	if (tick_timer) {
		lv_timer_set_period(tick_timer, GRID_HIDDEN_TICK_MS);
	}
	if (notify) {
		power_notify_activity();
	}
	if (screensavergrid_mode() != SCREENSAVERGRID_OFF) {
		grid_request_albums();
	}
}

static void overlay_pressed_cb(lv_event_t *e) {
	(void)e;
	screensavergrid_dismiss();
}

static void grid_tick_cb(lv_timer_t *timer) {
	(void)timer;
	if (!overlay) {
		return;
	}
	screensavergrid_mode_t mode = screensavergrid_mode();
	if (mode == SCREENSAVERGRID_OFF) {
		if (visible) {
			grid_hide(false);
		}
		return;
	}
	if (visible && screensavergrid_cols() != cols) {
		grid_hide(false);
		grid_show();
		return;
	}

	bool charging_only = mode == SCREENSAVERGRID_CHARGING;
	bool can_show = (!charging_only || charger_connected()) && power_screen_is_on() && !grid_blocked() &&
					power_get_input_idle_ms() >= GRID_IDLE_MS;
	if (!visible) {
		if (can_show) {
			grid_show();
		} else if (!albums_ready) {
			grid_request_albums();
		}
		return;
	}
	if (!can_show) {
		grid_hide(false);
		return;
	}

	uint32_t now = lv_tick_get();
	uint32_t dt = now - last_anim_ms;
	if (dt == 0) {
		dt = 1;
	}
	if (dt > 200) {
		dt = 200;
	}
	last_anim_ms = now;

	if (pan_turn_left > dt) {
		pan_turn_left -= dt;
	} else {
		pan_pick();
	}
	pan_advance(&frac_milli_x, pan_vx * (int)dt, cell_size, true);
	pan_advance(&frac_milli_y, pan_vy * (int)dt, cell_size, false);
	grid_place_tiles();

	if (!albums_ready) {
		grid_collect_albums();
	} else {
		grid_collect_tiles();
		grid_animate_tiles(dt);
	}
}

void screensavergrid_init(gui_config_t *cfg) {
	screen_w = (int)cfg->screen_width;
	screen_h = (int)cfg->screen_height;

	overlay = lv_obj_create(lv_layer_top());
	lv_obj_set_size(overlay, screen_w, screen_h);
	lv_obj_set_pos(overlay, 0, 0);
	lv_obj_set_style_bg_color(overlay, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(overlay, 0, 0);
	lv_obj_set_style_shadow_width(overlay, 0, 0);
	lv_obj_set_style_pad_all(overlay, 0, 0);
	theme_set_radius(overlay, 0, 0);
	lv_obj_set_scrollable(overlay, false);
	lv_obj_set_clickable(overlay, true);
	lv_obj_set_hidden(overlay, true);
	lv_obj_add_event_cb(overlay, overlay_pressed_cb, LV_EVENT_PRESSED, NULL);

	tick_timer = lv_timer_create(grid_tick_cb, GRID_HIDDEN_TICK_MS, NULL);
	power_pause_in_standby(tick_timer);
	if (screensavergrid_mode() != SCREENSAVERGRID_OFF) {
		grid_request_albums();
	}
}
