// Host harness for PLAN.md Rev52 Onda 0 (52.2-52.4) and P3: four persisted
// Rage-os feature toggles, defaults off, legacy home_screen ignored, independent
// config reload, restore Sonix OS defaults and the settings-page callbacks.
//
// Includes rageos.c so the UI object pointers can be driven directly; links the
// rest of the host objects with rageos.o and main.o left out.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "src/gui/fonts/fonts.h"
#include "src/gui/nowplaying/ipodmode.h"
#include "src/gui/nowplaying/miniplayer.h"
#include "src/gui/nowplaying/visualiser.h"
#include "src/gui/settings/rageos.c"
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

#define TEST_ROOT "/tmp/opencode/rageos-test"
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

static void check_all(bool expected, const char *where) {
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		CHECK(rageos_feature_get((rageos_feature_t)i) == expected, "%s: feature %d expected %d", where, i,
			  expected ? 1 : 0);
	}
}

static void check_switches(bool expected, const char *where) {
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		CHECK(feature_switch[i] != NULL, "%s: switch %d missing", where, i);
		if (feature_switch[i]) {
			CHECK(lv_obj_has_state(feature_switch[i], LV_STATE_CHECKED) == expected,
				  "%s: switch %d state expected %d", where, i, expected ? 1 : 0);
		}
	}
}

static void reload_config(void) { CHECK(config_init(TEST_CONFIG), "config_init reload failed"); }

int main(void) {
	mkdir(TEST_ROOT, 0755);
	remove(TEST_CONFIG);
	FILE *seed = fopen(TEST_CONFIG, "w");
	if (seed) {
		fclose(seed);
	}
	CHECK(config_init(TEST_CONFIG), "config_init failed");

	// Defaults: all four off, stable keys, legacy home_screen absent and invalid ids harmless.
	check_all(false, "defaults");
	const char *expected_keys[RAGEOS_FEATURE_COUNT] = {
		"visualizer", "quick_settings", "ipod_mode", "mini_player",
	};
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		const char *key = rageos_feature_config_key((rageos_feature_t)i);
		CHECK(key && strcmp(key, expected_keys[i]) == 0, "feature %d key %s", i, key ? key : "(null)");
		CHECK(key && strcmp(key, "home_screen") != 0, "legacy home_screen still a feature key");
		CHECK(feature_keys[i] && strcmp(feature_keys[i], "home_screen") != 0, "home_screen still in toggle list");
		CHECK(feature_labels[i] && strcmp(feature_labels[i], "rageos_home_screen") != 0,
			  "home screen still has a toggle label");
	}
	CHECK(RAGEOS_FEATURE_COUNT == 4, "feature count %d, expected 4", (int)RAGEOS_FEATURE_COUNT);
	CHECK(rageos_feature_config_key(RAGEOS_FEATURE_COUNT) == NULL, "invalid feature key not NULL");
	rageos_feature_set(RAGEOS_FEATURE_COUNT, true);
	CHECK(!rageos_feature_get(RAGEOS_FEATURE_COUNT), "invalid feature get not false");

	// Default-off feature gates expose false to the consumers.
	CHECK(!visualiser_enabled(), "visualizer gate not off by default");
	CHECK(!ipod_mode_enabled(), "ipod gate not off by default");
	CHECK(!miniplayer_enabled(), "miniplayer gate not off by default");
	CHECK(miniplayer_inset_h() == 0, "miniplayer inset not zero while off");

	// Each gate follows its own toggle only.
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		rageos_feature_set((rageos_feature_t)i, true);
		CHECK(visualiser_enabled() == (i == RAGEOS_FEATURE_VISUALIZER), "visualizer gate mismatch at %d", i);
		CHECK(ipod_mode_enabled() == (i == RAGEOS_FEATURE_IPOD_MODE), "ipod gate mismatch at %d", i);
		CHECK(miniplayer_enabled() == (i == RAGEOS_FEATURE_MINI_PLAYER), "miniplayer gate mismatch at %d", i);
		rageos_feature_set((rageos_feature_t)i, false);
	}
	rageos_restore_defaults();

	// Persistence/reload: each toggle survives on its own, no cross-talk.
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		rageos_restore_defaults();
		rageos_feature_set((rageos_feature_t)i, true);
		reload_config();
		for (int j = 0; j < RAGEOS_FEATURE_COUNT; j++) {
			CHECK(rageos_feature_get((rageos_feature_t)j) == (j == i), "toggle %d leaked into feature %d", i, j);
		}
	}

	// Turning one back off persists independently while the rest stay on.
	rageos_restore_defaults();
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		rageos_feature_set((rageos_feature_t)i, true);
	}
	reload_config();
	check_all(true, "all-on after reload");
	rageos_feature_set(RAGEOS_FEATURE_QUICK_SETTINGS, false);
	reload_config();
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		CHECK(rageos_feature_get((rageos_feature_t)i) == (i != RAGEOS_FEATURE_QUICK_SETTINGS),
			  "feature %d wrong after independent off", i);
	}

	// Restore defaults: memory, disk reload, explicit zero values and legacy key retire.
	// Legacy [rageos] home_screen from the old Rage-os home is ignored.
	{
		FILE *legacy = fopen(TEST_CONFIG, "w");
		if (legacy) {
			fputs("[rageos]\nhome_screen=1\n", legacy);
			fclose(legacy);
		}
	}
	reload_config();
	check_all(false, "legacy home_screen ignored");
	CHECK(config_get_bool("rageos", "home_screen", false), "legacy key not seeded");

	rageos_restore_defaults();
	check_all(false, "restore memory");
	CHECK(!config_get_bool("rageos", "home_screen", true), "restore did not retire legacy home_screen");
	reload_config();
	check_all(false, "restore reload");
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		const char *value = config_get("rageos", expected_keys[i], NULL);
		CHECK(value && strcmp(value, "0") == 0, "restore key %s value %s", expected_keys[i], value ? value : "(null)");
	}

	// Settings UI: switches reflect/save each toggle, restore row resets all.
	lv_init();
	lv_tick_set_cb(fake_tick_get);
	if (!fonts_init()) {
		fprintf(stderr, "fonts_init failed\n");
		return 1;
	}
	theme_init();

	uint8_t *fb = NULL;
	lv_display_t *disp = new_display(480, 800, &fb);
	rageos_screen = lv_obj_create(NULL);
	gui_config_t cfg = {
		.screen_width = 480, .screen_height = 800, .top_bar_height = 44, .padding = 15, .sd_root_path = TEST_ROOT};
	lv_screen_load(rageos_screen);
	rageos_init(&cfg);
	lv_obj_update_layout(rageos_screen);
	CHECK(restore_row != NULL, "restore action row missing");
	check_switches(false, "UI defaults");

	// Tap switch 0 on: persisted and checked.
	lv_obj_send_event(feature_switch[RAGEOS_FEATURE_VISUALIZER], LV_EVENT_CLICKED, NULL);
	CHECK(rageos_feature_get(RAGEOS_FEATURE_VISUALIZER), "UI switch did not enable visualizer");
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		CHECK(lv_obj_has_state(feature_switch[i], LV_STATE_CHECKED) == (i == RAGEOS_FEATURE_VISUALIZER),
			  "after visualizer on: switch %d state wrong", i);
		CHECK(rageos_feature_get((rageos_feature_t)i) == (i == RAGEOS_FEATURE_VISUALIZER),
			  "after visualizer on: feature %d wrong", i);
	}
	reload_config();
	CHECK(rageos_feature_get(RAGEOS_FEATURE_VISUALIZER), "UI toggle not persisted");
	CHECK(!rageos_feature_get(RAGEOS_FEATURE_QUICK_SETTINGS), "UI toggle leaked");

	// Tap it off again.
	lv_obj_send_event(feature_switch[RAGEOS_FEATURE_VISUALIZER], LV_EVENT_CLICKED, NULL);
	CHECK(!rageos_feature_get(RAGEOS_FEATURE_VISUALIZER), "UI switch did not disable visualizer");
	check_switches(false, "after visualizer off");
	reload_config();
	CHECK(!rageos_feature_get(RAGEOS_FEATURE_VISUALIZER), "UI off not persisted");

	// Enable several independently through the UI.
	const rageos_feature_t picked[] = {RAGEOS_FEATURE_QUICK_SETTINGS, RAGEOS_FEATURE_IPOD_MODE,
										RAGEOS_FEATURE_MINI_PLAYER};
	for (size_t i = 0; i < sizeof(picked) / sizeof(picked[0]); i++) {
		lv_obj_send_event(feature_switch[picked[i]], LV_EVENT_CLICKED, NULL);
	}
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		bool on = false;
		for (size_t j = 0; j < sizeof(picked) / sizeof(picked[0]); j++) {
			on = on || (i == (int)picked[j]);
		}
		CHECK(rageos_feature_get((rageos_feature_t)i) == on, "UI multi-toggle feature %d wrong", i);
		CHECK(lv_obj_has_state(feature_switch[i], LV_STATE_CHECKED) == on, "UI multi switch %d wrong", i);
	}
	reload_config();
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		bool on = false;
		for (size_t j = 0; j < sizeof(picked) / sizeof(picked[0]); j++) {
			on = on || (i == (int)picked[j]);
		}
		CHECK(rageos_feature_get((rageos_feature_t)i) == on, "UI multi-toggle feature %d not persisted", i);
	}

	// Restore action: clears config and repaints all four switches.
	lv_obj_send_event(restore_row, LV_EVENT_CLICKED, NULL);
	check_all(false, "restore action memory");
	check_switches(false, "restore action switches");
	reload_config();
	check_all(false, "restore action reload");

	lv_obj_t *blank = lv_obj_create(NULL);
	lv_screen_load(blank);
	lv_obj_delete(rageos_screen);
	rageos_screen = NULL;
	lv_display_delete(disp);
	free(fb);
	remove(TEST_CONFIG);
	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
