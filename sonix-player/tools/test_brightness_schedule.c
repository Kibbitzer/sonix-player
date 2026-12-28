// Host harness for PLAN.md Rev 40: automatic brightness by local time.
//
// Checks the pure 24-hour curve at every breakpoint and interpolation, raw
// mapping/clamping, boot application, manual base preservation, toggle
// restore and manual slider override (auto turns off).

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "lvgl/lvgl.h"
#include "src/system/core/config.h"
#include "src/system/device/brightnessschedule.h"
#include "src/system/device/power.h"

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

#define TEST_ROOT "/tmp/opencode/brightness-schedule-test"
#define TEST_CONFIG TEST_ROOT "/device_config.ini"

static int listener_calls;

static void on_enabled_changed(void) { listener_calls++; }

static long expected_raw_now(void) {
	time_t now = time(NULL);
	struct tm local;
	localtime_r(&now, &local);
	return brightness_schedule_raw_at(local.tm_hour, local.tm_min, power_get_max_brightness());
}

int main(void) {
	// Pure curve: breakpoints and interpolations.
	CHECK(brightness_schedule_percent(6, 0) == 1, "06:00 expected 1");
	CHECK(brightness_schedule_percent(6, 45) == 40, "06:45 expected 40");
	CHECK(brightness_schedule_percent(8, 0) == 100, "08:00 expected 100");
	CHECK(brightness_schedule_percent(12, 0) == 100, "12:00 expected 100");
	CHECK(brightness_schedule_percent(15, 0) == 100, "15:00 expected 100");
	CHECK(brightness_schedule_percent(19, 0) == 15, "19:00 expected 15");
	CHECK(brightness_schedule_percent(0, 0) == 9, "midnight expected 9");
	CHECK(brightness_schedule_percent(3, 0) == 5, "03:00 expected 5");
	CHECK(brightness_schedule_percent(5, 59) == 1, "05:59 expected 1");
	CHECK(brightness_schedule_percent(6, 22) == 20, "06:22 expected 20");
	CHECK(brightness_schedule_percent(6, 23) == 21, "06:23 expected 21");
	CHECK(brightness_schedule_percent(7, 0) == 52, "07:00 expected 52");
	CHECK(brightness_schedule_percent(7, 30) == 76, "07:30 expected 76");
	CHECK(brightness_schedule_percent(16, 0) == 79, "16:00 expected 79");
	CHECK(brightness_schedule_percent(17, 0) == 57, "17:00 expected 57");
	CHECK(brightness_schedule_percent(18, 0) == 36, "18:00 expected 36");
	CHECK(brightness_schedule_percent(18, 59) == 15, "18:59 expected 15");
	CHECK(brightness_schedule_percent(22, 0) == 11, "22:00 expected 11");

	int min_pct = 100, max_pct = 0;
	for (int h = 0; h < 24; h++) {
		for (int m = 0; m < 60; m++) {
			int p = brightness_schedule_percent(h, m);
			if (p < min_pct) {
				min_pct = p;
			}
			if (p > max_pct) {
				max_pct = p;
			}
		}
	}
	CHECK(min_pct >= 1, "curve went below 1%% (%d)", min_pct);
	CHECK(max_pct == 100, "curve never reached 100%% (%d)", max_pct);

	// Raw mapping and clamping.
	CHECK(brightness_schedule_raw(1, 255) == 3, "raw 1%% of 255");
	CHECK(brightness_schedule_raw(15, 255) == 38, "raw 15%% of 255");
	CHECK(brightness_schedule_raw(40, 255) == 102, "raw 40%% of 255");
	CHECK(brightness_schedule_raw(100, 255) == 255, "raw 100%% of 255");
	CHECK(brightness_schedule_raw(0, 255) == 3, "raw 0%% clamps to 1%%");
	CHECK(brightness_schedule_raw(1, 10) == 1, "raw minimum 1");
	CHECK(brightness_schedule_raw(100, 1) == 1, "raw max 1");
	CHECK(brightness_schedule_raw_at(19, 0, 100) == 15, "raw at 19:00");
	CHECK(brightness_schedule_raw_at(6, 0, 100) == 1, "raw at 06:00");
	CHECK(brightness_schedule_raw_at(8, 0, 100) == 100, "raw at 08:00");

	lv_init();
	mkdir(TEST_ROOT, 0755);
	remove(TEST_CONFIG);
	FILE *seed = fopen(TEST_CONFIG, "w");
	if (seed) {
		fclose(seed);
	}
	CHECK(config_init(TEST_CONFIG), "config_init failed");

	config_set_int("screen", "brightness", 80);
	config_set_bool("screen", "brightness_auto", false);
	config_save();

	power_config_t power_cfg = {
		.brightness_path = NULL,
		.max_brightness_path = NULL,
		.blank_path = NULL,
		.power_state_path = NULL,
		.brightness = 80,
		.screen_off_enabled = false,
		.screen_off_timeout_ms = 60000,
	};
	power_init(&power_cfg, NULL);
	CHECK(power_get_max_brightness() == 100, "host max brightness %ld", power_get_max_brightness());
	CHECK(power_get_brightness() == 80, "power_init manual brightness %ld", power_get_brightness());

	brightness_schedule_set_enabled_listener(on_enabled_changed);
	listener_calls = 0;
	brightness_schedule_init();
	CHECK(!brightness_schedule_enabled(), "default auto should be off");
	CHECK(power_get_brightness() == 80, "init with auto off changed manual");
	CHECK(listener_calls > 0, "init did not notify listener");

	// Turning auto on applies the schedule now, keeps [screen] brightness.
	long expected = expected_raw_now();
	CHECK(brightness_schedule_set_enabled != NULL, "sanity");
	brightness_schedule_set_enabled(true);
	CHECK(brightness_schedule_enabled(), "auto did not turn on");
	CHECK(config_get_bool("screen", "brightness_auto", false), "auto not persisted on");
	CHECK(power_get_brightness() == expected, "auto brightness %ld expected %ld", power_get_brightness(), expected);
	CHECK(config_get_int("screen", "brightness", -1) == 80, "manual brightness overwritten by auto on");

	brightness_schedule_tick();
	CHECK(power_get_brightness() == expected, "tick changed brightness");

	// Turning auto off restores the saved manual brightness immediately.
	brightness_schedule_set_enabled(false);
	CHECK(!brightness_schedule_enabled(), "auto did not turn off");
	CHECK(!config_get_bool("screen", "brightness_auto", true), "auto not persisted off");
	CHECK(power_get_brightness() == 80, "manual brightness not restored: %ld", power_get_brightness());

	// A manual slider move while auto is on disables auto and keeps the new value.
	brightness_schedule_set_enabled(true);
	int calls_before = listener_calls;
	brightness_schedule_manual_override(55);
	power_set_brightness(55);
	config_set_int("screen", "brightness", 55);
	config_save();
	CHECK(!brightness_schedule_enabled(), "manual override did not disable auto");
	CHECK(!config_get_bool("screen", "brightness_auto", true), "manual override not saved");
	CHECK(listener_calls > calls_before, "manual override did not notify listener");
	CHECK(power_get_brightness() == 55, "manual override value lost: %ld", power_get_brightness());

	brightness_schedule_set_enabled(true);
	CHECK(power_get_brightness() == expected_raw_now(), "auto did not reapply after manual");
	brightness_schedule_set_enabled(false);
	CHECK(power_get_brightness() == 55, "manual value 55 not restored: %ld", power_get_brightness());

	// Boot path: auto on in config, manual base preserved, applied at init.
	config_set_int("screen", "brightness", 80);
	config_set_bool("screen", "brightness_auto", true);
	config_save();
	power_set_brightness(80);
	brightness_schedule_init();
	CHECK(brightness_schedule_enabled(), "boot auto not enabled");
	CHECK(power_get_brightness() == expected_raw_now(), "boot auto brightness not applied");
	CHECK(config_get_int("screen", "brightness", -1) == 80, "boot auto overwrote manual config");
	CHECK(config_get_bool("screen", "brightness_auto", false), "boot auto config cleared");
	brightness_schedule_set_enabled(false);
	CHECK(power_get_brightness() == 80, "boot disable did not restore manual: %ld", power_get_brightness());

	// Boot with no saved manual brightness: the adopted level is preserved.
	remove(TEST_CONFIG);
	FILE *fresh = fopen(TEST_CONFIG, "w");
	if (fresh) {
		fclose(fresh);
	}
	config_init(TEST_CONFIG);
	config_set_bool("screen", "brightness_auto", true);
	power_config_t power_cfg2 = {
		.brightness_path = NULL,
		.max_brightness_path = NULL,
		.blank_path = NULL,
		.power_state_path = NULL,
		.brightness = -1,
		.screen_off_enabled = false,
		.screen_off_timeout_ms = 60000,
	};
	power_init(&power_cfg2, NULL);
	long adopted = power_get_brightness();
	brightness_schedule_init();
	CHECK(brightness_schedule_enabled(), "auto not enabled with adopted manual");
	CHECK(power_get_brightness() == expected_raw_now(), "auto not applied with adopted manual");
	brightness_schedule_set_enabled(false);
	CHECK(power_get_brightness() == adopted, "adopted manual %ld not restored: %ld", adopted, power_get_brightness());

	remove(TEST_CONFIG);
	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
