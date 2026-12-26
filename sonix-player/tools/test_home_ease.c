// Host harness for Rev 448: the Home mini-player ease. The ease step must be
// exact at both ends (a finished animation may never leave the Home layout a
// pixel off from one built directly at the final inset), monotonic between
// them, and the tile/text re-fit in gridpage_home_inset_apply() must be
// idempotent. Also benchmarks the ease math and the per-tick re-fit.
//
// Includes gridpage.c and miniplayer.c so the ease timer's static state
// (home_inset, home_ease_start/tick/finish) can be driven directly; both
// objects are left out of the link.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "src/gui/shell/gridpage.c"
#include "src/gui/nowplaying/miniplayer.c"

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

#define TEST_ROOT "/tmp/opencode/home-ease-test"
#define TEST_CONFIG TEST_ROOT "/device_config.ini"

#define MAX_TILES 12

static uint32_t fake_ms;

static uint32_t fake_tick_get(void) { return fake_ms; }

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
	(void)area;
	(void)px;
	lv_display_flush_ready(disp);
}

static lv_display_t *new_display(int w, int h) {
	lv_display_t *disp = lv_display_create(w, h);
	size_t bytes = (size_t)w * (size_t)h * 2u;
	uint8_t *buf = malloc(bytes);
	memset(buf, 0, bytes);
	lv_display_set_buffers(disp, buf, NULL, (uint32_t)bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, flush_cb);
	return disp;
}

typedef struct {
	int32_t w[MAX_TILES];
	int32_t h[MAX_TILES];
	int32_t pad_bottom;
	int count;
} geom_t;

static void geom_snapshot(lv_obj_t *grid, geom_t *g) {
	lv_obj_update_layout(main_menu_screen);
	g->count = (int)lv_obj_get_child_count(grid);
	if (g->count > MAX_TILES) {
		g->count = MAX_TILES;
	}
	for (int i = 0; i < g->count; i++) {
		lv_obj_t *tile = lv_obj_get_child(grid, (int32_t)i);
		g->w[i] = lv_obj_get_width(tile);
		g->h[i] = lv_obj_get_height(tile);
	}
	g->pad_bottom = lv_obj_get_style_pad_bottom(grid, LV_PART_MAIN);
}

static bool geom_equal(const geom_t *a, const geom_t *b, char *why, size_t whylen) {
	if (a->count != b->count) {
		snprintf(why, whylen, "tile count %d vs %d", a->count, b->count);
		return false;
	}
	for (int i = 0; i < a->count; i++) {
		if (a->w[i] != b->w[i] || a->h[i] != b->h[i]) {
			snprintf(why, whylen, "tile %d %dx%d vs %dx%d", i, (int)a->w[i], (int)a->h[i], (int)b->w[i],
					 (int)b->h[i]);
			return false;
		}
	}
	if (a->pad_bottom != b->pad_bottom) {
		snprintf(why, whylen, "pad_bottom %d vs %d", (int)a->pad_bottom, (int)b->pad_bottom);
		return false;
	}
	return true;
}

static lv_obj_t *dummy_targets[MAX_TILES];

static void fill_entries(grid_entry_t *entries, int count) {
	static const char *labels[6] = {"music", "streaming", "wireless", "audiobooks", "settings", "more"};
	for (int i = 0; i < count; i++) {
		dummy_targets[i] = lv_obj_create(NULL);
		entries[i] = (grid_entry_t){labels[i % 6], &icon_menu_music, &dummy_targets[i], NULL, false, false, NULL,
									 NULL};
	}
}

static void teardown_grid(lv_obj_t *grid, lv_display_t *disp) {
	(void)grid;
	home_carousel_hide();
	lv_obj_t *blank = lv_obj_create(NULL);
	lv_screen_load(blank);
	if (main_menu_screen && gui_obj_alive(main_menu_screen)) {
		lv_obj_delete(main_menu_screen);
	}
	main_menu_screen = NULL;
	lv_display_delete(disp);
	tile_grid_count = 0;
}

// ---------------------------------------------------------------- ease math

static void check_pure_ease(void) {
	CHECK(home_miniplayer_ease_step(0, 72, 0, 180) == 0, "elapsed 0 did not land on from");
	CHECK(home_miniplayer_ease_step(0, 72, 180, 180) == 72, "elapsed == duration did not land on to");
	CHECK(home_miniplayer_ease_step(0, 72, 5000, 180) == 72, "elapsed past duration did not clamp to to");
	CHECK(home_miniplayer_ease_step(0, 72, -10, 180) == 0, "negative elapsed did not clamp to from");
	CHECK(home_miniplayer_ease_step(30, 90, 40, 0) == 90, "zero duration did not snap to to");
	CHECK(home_miniplayer_ease_step(30, 90, 40, -5) == 90, "negative duration did not snap to to");
	CHECK(home_miniplayer_ease_step(72, 0, 90, 180) == 36, "midpoint of 72->0 is not 36");
	CHECK(home_miniplayer_ease_step(0, 72, 90, 180) == 36, "midpoint of 0->72 is not 36");

	// Monotonic, in-bounds, exact endpoint across every millisecond of the
	// real 180 ms animation.
	int prev = 0;
	for (int t = 0; t <= MINI_ANIM_MS; t++) {
		int v = home_miniplayer_ease_step(0, MINI_HEIGHT, t, MINI_ANIM_MS);
		CHECK(v >= 0 && v <= MINI_HEIGHT, "inset %d out of [0,72] at t=%d", v, t);
		CHECK(v >= prev, "inset decreased mid-animation (%d after %d) at t=%d", v, prev, t);
		prev = v;
	}
	CHECK(prev == MINI_HEIGHT, "final ms did not reach the exact inset (%d)", prev);

	// Hide direction: 72 -> 0, monotone non-increasing, exact at the end.
	prev = MINI_HEIGHT;
	for (int t = 1; t <= MINI_ANIM_MS; t++) {
		int v = home_miniplayer_ease_step(MINI_HEIGHT, 0, t, MINI_ANIM_MS);
		CHECK(v >= 0 && v <= MINI_HEIGHT, "hide inset %d out of range at t=%d", v, t);
		CHECK(v <= prev, "hide inset increased mid-animation at t=%d", t);
		prev = v;
	}
	CHECK(prev == 0, "hide did not settle on 0 (%d)", prev);

	// Symmetry: the show and hide curves are mirror images of each other.
	for (int t = 0; t <= 200; t += 7) {
		int up = home_miniplayer_ease_step(0, 100, t, 200);
		int down = home_miniplayer_ease_step(100, 0, t, 200);
		CHECK(up + down == 100, "asymmetric curve at t=%d: %d + %d", t, up, down);
	}

	// No overshoot for arbitrary spans, including negatives.
	static const int froms[3] = {-40, 0, 1000};
	static const int tos[3] = {-1000, 512, 7};
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			int lo = froms[i] < tos[j] ? froms[i] : tos[j];
			int hi = froms[i] < tos[j] ? tos[j] : froms[i];
			for (int t = 0; t <= 180; t += 3) {
				int v = home_miniplayer_ease_step(froms[i], tos[j], t, 180);
				CHECK(v >= lo && v <= hi, "overshoot %d outside [%d,%d] (from %d to %d t %d)", v, lo, hi, froms[i],
					  tos[j], t);
			}
		}
	}
}

// -------------------------------------------------- animated geometry tests

static void run_animated_scene(int w, int h) {
	gui_config_t cfg = {
		.screen_width = (uint32_t)w, .screen_height = (uint32_t)h, .top_bar_height = 44, .padding = 15,
		.sd_root_path = TEST_ROOT};

	// Reference: a Home grid built with the bar already up (inset = MINI_HEIGHT).
	home_inset = MINI_HEIGHT;
	lv_display_t *disp = new_display(w, h);
	main_menu_screen = lv_obj_create(NULL);
	lv_screen_load(main_menu_screen);
	grid_entry_t entries[6];
	fill_entries(entries, 6);
	lv_obj_t *ref_grid = gridpage_build(main_menu_screen, &cfg, entries, 6, 3, 2, false);
	geom_t ref;
	geom_snapshot(ref_grid, &ref);
	CHECK(ref.count == 6, "%dx%d reference tile count %d", w, h, ref.count);
	teardown_grid(ref_grid, disp);

	// Animated: build at inset 0, ease to MINI_HEIGHT, compare tile-for-tile.
	home_inset = 0;
	disp = new_display(w, h);
	main_menu_screen = lv_obj_create(NULL);
	lv_screen_load(main_menu_screen);
	lv_obj_t *grid = gridpage_build(main_menu_screen, &cfg, entries, 6, 3, 2, false);
	geom_t base;
	geom_snapshot(grid, &base);
	CHECK(base.count == 6, "%dx%d animated tile count %d", w, h, base.count);
	CHECK(ref.count == base.count, "%dx%d ref/animated tile counts differ", w, h);
	bool differs = false;
	for (int i = 0; i < base.count && !differs; i++) {
		if (base.h[i] != ref.h[i] || base.w[i] != ref.w[i]) {
			differs = true;
		}
	}
	CHECK(differs, "%dx%d inset 0 and inset 72 built identical geometry; scene proves nothing", w, h);

	// Re-fit at the current (zero) inset must be a no-op: home layout unchanged.
	geom_t rest;
	gridpage_home_inset_apply();
	geom_snapshot(grid, &rest);
	char why[160];
	CHECK(geom_equal(&base, &rest, why, sizeof(why)), "%dx%d inset-0 re-fit moved the layout: %s", w, h, why);

	// Drive the real ease timer at its 16 ms tick period.
	home_ease_start(MINI_HEIGHT, h);
	CHECK(home_ease_active, "%dx%d ease did not start with motion on", w, h);
	int last_inset = 0;
	int last_h = base.h[0];
	bool moved = false;
	int ticks = 0;
	while (home_ease_active && ticks <= MINI_ANIM_MS / MINI_EASE_TICK_MS + 2) {
		fake_ms += MINI_EASE_TICK_MS;
		home_ease_tick_cb(NULL);
		ticks++;
		CHECK(home_inset >= last_inset && home_inset <= MINI_HEIGHT, "%dx%d inset %d after %d out of bounds", w, h,
			  home_inset, last_inset);
		lv_obj_update_layout(main_menu_screen);
		int32_t th = lv_obj_get_height(lv_obj_get_child(grid, 0));
		CHECK(th <= last_h, "%dx%d tile grew while the bar rose (%d after %d)", w, h, (int)th, (int)last_h);
		if (th != last_h) {
			moved = true;
		}
		last_h = th;
		last_inset = home_inset;
	}
	CHECK(!home_ease_active, "%dx%d ease never finished", w, h);
	CHECK(ticks <= MINI_ANIM_MS / MINI_EASE_TICK_MS + 1, "%dx%d ease ran %d ticks (>180 ms + one tick)", w, h, ticks);
	CHECK(moved, "%dx%d tiles never resized during the ease", w, h);
	CHECK(home_inset == MINI_HEIGHT, "%dx%d finished inset %d != %d", w, h, home_inset, MINI_HEIGHT);
	geom_t done;
	geom_snapshot(grid, &done);
	CHECK(geom_equal(&ref, &done, why, sizeof(why)), "%dx%d animated final geometry differs from built-at-inset: %s",
		  w, h, why);

	// Mid-flight reversal still lands exact (interrupted animation, then a
	// double interrupt for good measure).
	home_ease_start(0, h);
	fake_ms += MINI_EASE_TICK_MS * 2;
	home_ease_tick_cb(NULL);
	home_ease_start(MINI_HEIGHT, h);
	fake_ms += MINI_EASE_TICK_MS;
	home_ease_tick_cb(NULL);
	home_ease_start(0, h);
	int guard = 0;
	while (home_ease_active && guard++ < 20) {
		fake_ms += MINI_EASE_TICK_MS;
		home_ease_tick_cb(NULL);
	}
	CHECK(home_inset == 0, "%dx%d interrupted hide settled on %d, not 0", w, h, home_inset);
	geom_t back;
	geom_snapshot(grid, &back);
	CHECK(geom_equal(&base, &back, why, sizeof(why)), "%dx%d interrupted hide geometry differs from base: %s", w, h,
		  why);

	// Idempotent re-fit at the rest inset: calling apply repeatedly (tick spam,
	// theme refresh) must not drift the geometry.
	geom_t again;
	for (int i = 0; i < 5; i++) {
		gridpage_home_inset_apply();
	}
	geom_snapshot(grid, &again);
	CHECK(geom_equal(&base, &again, why, sizeof(why)), "%dx%d re-fit drifted the layout: %s", w, h, why);

	teardown_grid(grid, disp);
	for (int i = 0; i < 6; i++) {
		if (gui_obj_alive(dummy_targets[i])) {
			lv_obj_delete(dummy_targets[i]);
		}
	}
}

static void run_snap_scene(int w, int h) {
	// Animations off: the ease must apply the final inset instantly (the
	// duration-zero exact endpoint), with the exact same geometry.
	gui_config_t cfg = {
		.screen_width = (uint32_t)w, .screen_height = (uint32_t)h, .top_bar_height = 44, .padding = 15,
		.sd_root_path = TEST_ROOT};
	motion_set_enabled(false);
	home_inset = 0;
	lv_display_t *disp = new_display(w, h);
	main_menu_screen = lv_obj_create(NULL);
	lv_screen_load(main_menu_screen);
	grid_entry_t entries[6];
	fill_entries(entries, 6);
	lv_obj_t *grid = gridpage_build(main_menu_screen, &cfg, entries, 6, 3, 2, false);
	home_ease_start(MINI_HEIGHT, h);
	CHECK(!home_ease_active, "%dx%d ease timer ran with animations off", w, h);
	CHECK(home_inset == MINI_HEIGHT, "%dx%d snap inset %d", w, h, home_inset);

	// Reference built directly at the final inset.
	int saved_inset = home_inset;
	teardown_grid(grid, disp);
	home_inset = saved_inset;
	disp = new_display(w, h);
	main_menu_screen = lv_obj_create(NULL);
	lv_screen_load(main_menu_screen);
	lv_obj_t *ref = gridpage_build(main_menu_screen, &cfg, entries, 6, 3, 2, false);
	geom_t ref_geom, snap_geom;
	geom_snapshot(ref, &ref_geom);
	home_inset = 0;
	gridpage_home_inset_apply();
	home_ease_apply(MINI_HEIGHT, 0, true);
	geom_snapshot(ref, &snap_geom);
	char why[160];
	CHECK(geom_equal(&ref_geom, &snap_geom, why, sizeof(why)), "%dx%d snap geometry differs: %s", w, h, why);
	teardown_grid(ref, disp);
	for (int i = 0; i < 6; i++) {
		if (gui_obj_alive(dummy_targets[i])) {
			lv_obj_delete(dummy_targets[i]);
		}
	}
	motion_set_enabled(true);
}

static void run_text_pad_scene(int w, int h) {
	// The text Home grid only moves its bottom padding; it must equal
	// pad + inset for both the direct build path and the animated re-fit.
	gui_config_t cfg = {
		.screen_width = (uint32_t)w, .screen_height = (uint32_t)h, .top_bar_height = 44, .padding = 15,
		.sd_root_path = TEST_ROOT};
	home_inset = 0;
	lv_display_t *disp = new_display(w, h);
	main_menu_screen = lv_obj_create(NULL);
	lv_screen_load(main_menu_screen);
	grid_entry_t entries[6];
	fill_entries(entries, 6);
	lv_obj_t *grid = gridpage_build(main_menu_screen, &cfg, entries, 6, 3, 2, false);
	gridpage_set_text_menu(true);
	lv_obj_update_layout(main_menu_screen);
	tile_grid_t *slot = NULL;
	for (int i = 0; i < tile_grid_count; i++) {
		if (tile_grids[i].grid == grid) {
			slot = &tile_grids[i];
			break;
		}
	}
	CHECK(slot && slot->is_text, "%dx%d text grid not marked is_text", w, h);
	if (!slot) {
		teardown_grid(grid, disp);
		return;
	}
	int32_t pad_at_rest = lv_obj_get_style_pad_bottom(grid, LV_PART_MAIN);
	CHECK(pad_at_rest == cfg.padding, "%dx%d rest pad %d != %d", w, h, (int)pad_at_rest, (int)cfg.padding);

	// Animated value: inset 40 (mid-flight), re-fit must set pad = 15 + 40.
	home_inset = 40;
	gridpage_home_inset_apply();
	lv_obj_update_layout(main_menu_screen);
	CHECK(lv_obj_get_style_pad_bottom(grid, LV_PART_MAIN) == (int32_t)cfg.padding + 40, "%dx%d mid pad %d", w, h,
		  (int)lv_obj_get_style_pad_bottom(grid, LV_PART_MAIN));

	// Final inset 72 equals what the direct build/shape path produces at 72.
	home_inset = MINI_HEIGHT;
	gridpage_home_inset_apply();
	lv_obj_update_layout(main_menu_screen);
	int32_t pad_animated = lv_obj_get_style_pad_bottom(grid, LV_PART_MAIN);
	gridpage_set_text_menu(false);
	gridpage_set_text_menu(true); // re-shapes through miniplayer_inset_h() at 72
	lv_obj_update_layout(main_menu_screen);
	int32_t pad_direct = lv_obj_get_style_pad_bottom(grid, LV_PART_MAIN);
	CHECK(pad_animated == (int32_t)cfg.padding + MINI_HEIGHT, "%dx%d final pad %d", w, h, (int)pad_animated);
	CHECK(pad_animated == pad_direct, "%dx%d eased pad %d != built pad %d", w, h, (int)pad_animated, (int)pad_direct);

	// Hiding the bar restores the rest padding exactly.
	home_inset = 0;
	gridpage_home_inset_apply();
	lv_obj_update_layout(main_menu_screen);
	CHECK(lv_obj_get_style_pad_bottom(grid, LV_PART_MAIN) == pad_at_rest, "%dx%d pad did not return to rest", w, h);

	teardown_grid(grid, disp);
	for (int i = 0; i < 6; i++) {
		if (gui_obj_alive(dummy_targets[i])) {
			lv_obj_delete(dummy_targets[i]);
		}
	}
}

// --------------------------------------------------------------- benchmarks

static double ns_now(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static void run_benchmarks(int w, int h) {
	gui_config_t cfg = {
		.screen_width = (uint32_t)w, .screen_height = (uint32_t)h, .top_bar_height = 44, .padding = 15,
		.sd_root_path = TEST_ROOT};
	volatile int sink = 0;
	long iters = 2000000;
	double t0 = ns_now();
	for (long i = 0; i < iters; i++) {
		sink = home_miniplayer_ease_step(0, MINI_HEIGHT, (int)(i % (MINI_ANIM_MS + 1)), MINI_ANIM_MS);
	}
	double t1 = ns_now();
	double ns_per = (t1 - t0) / (double)iters;
	(void)sink;
	printf("[bench] home_miniplayer_ease_step: %.1f ns/op (%ld iters)\n", ns_per, iters);
	CHECK(ns_per < 100.0, "ease step costs %.1f ns/op (>100), too slow for a 16 ms UI tick", ns_per);

	home_inset = 0;
	lv_display_t *disp = new_display(w, h);
	main_menu_screen = lv_obj_create(NULL);
	lv_screen_load(main_menu_screen);
	grid_entry_t entries[6];
	fill_entries(entries, 6);
	lv_obj_t *grid = gridpage_build(main_menu_screen, &cfg, entries, 6, 3, 2, false);
	(void)grid;
	int refits = 2000; // ~32 s of real 16 ms ticks worth of re-fits
	t0 = ns_now();
	for (int i = 0; i < refits; i++) {
		home_inset = i % (MINI_HEIGHT + 1);
		gridpage_home_inset_apply();
	}
	t1 = ns_now();
	double us_per = (t1 - t0) / (double)refits / 1000.0;
	printf("[bench] gridpage_home_inset_apply (6 tiles): %.2f us/call\n", us_per);
	CHECK(us_per < 500.0, "home re-fit costs %.2f us/call (>500 us), too slow for a 16 ms tick budget", us_per);

	teardown_grid(grid, disp);
	for (int i = 0; i < 6; i++) {
		if (gui_obj_alive(dummy_targets[i])) {
			lv_obj_delete(dummy_targets[i]);
		}
	}
}

int main(void) {
	mkdir(TEST_ROOT, 0755);
	remove(TEST_CONFIG);
	FILE *seed = fopen(TEST_CONFIG, "w");
	if (seed) {
		fclose(seed);
	}
	CHECK(config_init(TEST_CONFIG), "config_init failed");
	config_set_bool("ui", "text_menu", false);
	config_set_bool("ui", "animations", true);
	config_set_bool("rageos", "mini_player", true);
	config_set_bool("rageos", "home_screen", false);
	config_save();

	lv_init();
	lv_tick_set_cb(fake_tick_get);
	if (!fonts_init()) {
		fprintf(stderr, "fonts_init failed\n");
		return 1;
	}
	theme_init();

	CHECK(miniplayer_enabled(), "mini_player feature did not stick");
	CHECK(miniplayer_inset_h() == 0, "rest inset %d", miniplayer_inset_h());

	check_pure_ease();
	run_animated_scene(480, 800);
	run_animated_scene(320, 640);
	run_snap_scene(480, 800);
	run_text_pad_scene(480, 800);
	run_benchmarks(480, 800);

	remove(TEST_CONFIG);
	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
