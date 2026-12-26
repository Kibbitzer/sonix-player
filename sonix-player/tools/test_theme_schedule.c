// Host harness for PLAN.md Rev 36: automatic light/dark theme schedule.
//
// Checks the pure time calculation at the 06:30/18:30 boundaries, Metro
// ignoring the schedule, preservation of the base [ui] theme on boot, and
// turning the schedule off restoring the user's Dark/Light choice.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "lvgl/lvgl.h"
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

#define TEST_ROOT "/tmp/opencode/theme-schedule-test"
#define TEST_CONFIG TEST_ROOT "/device_config.ini"

static int expected_now(int base) {
	time_t now = time(NULL);
	struct tm local;
	localtime_r(&now, &local);
	return theme_schedule_mode(base, true, local.tm_hour, local.tm_min);
}

int main(void) {
	// Pure time calculation: 06:30–18:30 light, 18:30–06:30 dark.
	CHECK(theme_schedule_dark_at(0, 0), "00:00 should be dark");
	CHECK(theme_schedule_dark_at(6, 29), "06:29 should be dark");
	CHECK(!theme_schedule_dark_at(6, 30), "06:30 should be light");
	CHECK(!theme_schedule_dark_at(12, 0), "12:00 should be light");
	CHECK(!theme_schedule_dark_at(18, 29), "18:29 should be light");
	CHECK(theme_schedule_dark_at(18, 30), "18:30 should be dark");
	CHECK(theme_schedule_dark_at(23, 59), "23:59 should be dark");

	// Schedule off preserves the chosen base exactly.
	CHECK(theme_schedule_mode(THEME_MODE_DARK, false, 12, 0) == THEME_MODE_DARK, "off: dark base");
	CHECK(theme_schedule_mode(THEME_MODE_LIGHT, false, 23, 0) == THEME_MODE_LIGHT, "off: light base");
	CHECK(theme_schedule_mode(THEME_MODE_METRO, false, 12, 0) == THEME_MODE_METRO, "off: metro base");

	// Schedule on switches either Dark or Light by time; Metro ignores it.
	for (int base = THEME_MODE_DARK; base <= THEME_MODE_LIGHT; base++) {
		CHECK(theme_schedule_mode(base, true, 6, 30) == THEME_MODE_LIGHT, "on 06:30 base %d", base);
		CHECK(theme_schedule_mode(base, true, 12, 0) == THEME_MODE_LIGHT, "on 12:00 base %d", base);
		CHECK(theme_schedule_mode(base, true, 18, 30) == THEME_MODE_DARK, "on 18:30 base %d", base);
		CHECK(theme_schedule_mode(base, true, 2, 0) == THEME_MODE_DARK, "on 02:00 base %d", base);
	}
	CHECK(theme_schedule_mode(THEME_MODE_METRO, true, 12, 0) == THEME_MODE_METRO, "metro ignores schedule (day)");
	CHECK(theme_schedule_mode(THEME_MODE_METRO, true, 23, 0) == THEME_MODE_METRO, "metro ignores schedule (night)");

	// Boot path: config sets base Dark + schedule on; effective mode follows
	// the local clock while [ui] theme stays the user's base choice.
	lv_init();
	mkdir(TEST_ROOT, 0755);
	remove(TEST_CONFIG);
	FILE *seed = fopen(TEST_CONFIG, "w");
	if (seed) {
		fclose(seed);
	}
	CHECK(config_init(TEST_CONFIG), "config_init failed");
	config_set_int("ui", "theme", THEME_MODE_DARK);
	config_set_bool("ui", "dark_theme", false);
	config_set_bool("ui", "theme_auto_schedule", true);
	config_save();

	theme_init();
	// Palette checks below are for the dark theme; pin it regardless of clock.
	theme_set_auto_schedule(false);
	theme_set_mode(THEME_MODE_DARK);
	CHECK(!theme_amoled_black(), "AMOLED black should default off");
	CHECK(theme()->screen_bg.red == 36 && theme()->screen_bg.green == 36 && theme()->screen_bg.blue == 36,
		  "dark page background changed before AMOLED toggle");
	theme_set_amoled_black(true);
	CHECK(theme_amoled_black(), "AMOLED black did not turn on");
	CHECK(config_get_bool("ui", "amoled_black", false), "AMOLED black not persisted");
	CHECK(theme()->screen_bg.red == 0 && theme()->screen_bg.green == 0 && theme()->screen_bg.blue == 0,
		  "dark page background not pure black with AMOLED on");
	theme_set_dynamic_tint(true);
	CHECK(theme()->screen_bg.red == 0 && theme()->screen_bg.green == 0 && theme()->screen_bg.blue == 0,
		  "dynamic tint lifted AMOLED black");
	theme_set_dynamic_tint(false);
	theme_set_auto_schedule(false);
	theme_set_mode(THEME_MODE_LIGHT);
	CHECK(!(theme()->screen_bg.red == 0 && theme()->screen_bg.green == 0 && theme()->screen_bg.blue == 0),
		  "AMOLED black leaked into the light theme");
	theme_set_mode(THEME_MODE_SIMPLE_DARK);
	CHECK(theme()->screen_bg.red == 0 && theme()->screen_bg.green == 0 && theme()->screen_bg.blue == 0,
		  "SimpleDark page background not pure black with AMOLED on");
	theme_set_mode(THEME_MODE_METRO);
	CHECK(theme()->screen_bg.red == 0 && theme()->screen_bg.green == 0 && theme()->screen_bg.blue == 0,
		  "Metro page background not black");
	theme_set_amoled_black(false);
	theme_set_mode(THEME_MODE_DARK);
	CHECK(theme()->screen_bg.red == 36 && theme()->screen_bg.green == 36 && theme()->screen_bg.blue == 36,
		  "dark page background did not return after AMOLED off");
	theme_set_amoled_black(true);
	theme_set_mode(THEME_MODE_DARK);
	theme_set_auto_schedule(true);
	int expected = expected_now(THEME_MODE_DARK);
	int applied = theme_is_dark() ? THEME_MODE_DARK : THEME_MODE_LIGHT;
	CHECK(applied == expected, "boot effective mode %d, expected %d", applied, expected);
	CHECK(theme_get_mode() == THEME_MODE_DARK, "boot base mode not preserved: %d", theme_get_mode());
	CHECK(config_get_int("ui", "theme", -1) == THEME_MODE_DARK, "boot [ui] theme overwritten");
	CHECK(theme_auto_schedule(), "boot auto schedule not loaded");

	// Turning the schedule off restores the chosen base immediately.
	theme_set_auto_schedule(false);
	CHECK(!theme_auto_schedule(), "auto schedule off did not persist");
	CHECK(theme_is_dark(), "turning auto off did not restore Dark");
	CHECK(config_get_int("ui", "theme", -1) == THEME_MODE_DARK, "base changed when auto off");
	CHECK(!config_get_bool("ui", "theme_auto_schedule", true), "config auto schedule not saved off");

	// Changing the base manually with auto on persists and stays sensible.
	theme_set_auto_schedule(true);
	theme_set_mode(THEME_MODE_LIGHT);
	CHECK(theme_get_mode() == THEME_MODE_LIGHT, "manual Light did not persist");
	CHECK(config_get_int("ui", "theme", -1) == THEME_MODE_LIGHT, "manual Light not in config");
	expected = expected_now(THEME_MODE_LIGHT);
	applied = theme_is_dark() ? THEME_MODE_DARK : THEME_MODE_LIGHT;
	CHECK(applied == expected, "manual Light effective %d, expected %d", applied, expected);

	theme_set_mode(THEME_MODE_METRO);
	CHECK(theme_is_metro(), "Metro not applied");
	CHECK(theme_get_mode() == THEME_MODE_METRO, "Metro base not stored");
	CHECK(config_get_int("ui", "theme", -1) == THEME_MODE_METRO, "Metro not in config");

	theme_auto_tick();
	CHECK(theme_is_metro(), "tick disturbed Metro");

	remove(TEST_CONFIG);
	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
