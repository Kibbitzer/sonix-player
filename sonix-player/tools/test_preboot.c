// Host harness for PLAN.md Rev52 Fase 3: pre-boot Sonix OS/Rockbox selector.
// Covers .rockbox detection, persisted last choice, timeout fallback,
// navigation, key mapping, key device name matching, touch hit testing,
// touch axis range fallback and timeout activity reset.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lvgl/lvgl.h"

#include "src/system/device/preboot.c"
#include "src/system/core/config.h"

// Symbols normally in main.o, which the harness leaves out.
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

#define TEST_ROOT "/tmp/opencode/preboot-test"
#define TEST_CONFIG TEST_ROOT "/device_config.ini"
#define TEST_SD TEST_ROOT "/sd"

static void seed_config(const char *text) {
	FILE *f = fopen(TEST_CONFIG, "w");
	if (f) {
		fputs(text, f);
		fclose(f);
	}
	CHECK(config_init(TEST_CONFIG), "config_init failed");
}

int main(void) {
	mkdir(TEST_ROOT, 0755);
	remove(TEST_CONFIG);
	mkdir(TEST_SD, 0755);
	char rbdir[256];
	snprintf(rbdir, sizeof(rbdir), "%s/.rockbox", TEST_SD);
	rmdir(rbdir);

	// Detection: only a real .rockbox directory counts.
	CHECK(!preboot_rockbox_available(TEST_SD), "missing .rockbox reported available");
	CHECK(!preboot_rockbox_available(NULL), "NULL root reported available");
	CHECK(!preboot_rockbox_available(""), "empty root reported available");
	CHECK(mkdir(rbdir, 0755) == 0, "cannot create .rockbox test dir");
	CHECK(preboot_rockbox_available(TEST_SD), "existing .rockbox not detected");
	char path[300];
	snprintf(path, sizeof(path), "%s/.rockbox-file", TEST_SD);
	FILE *f = fopen(path, "w");
	if (f) {
		fclose(f);
	}
	char root2[256];
	snprintf(root2, sizeof(root2), "%s/.rockbox-file", TEST_SD);
	CHECK(!preboot_rockbox_available(root2), "regular file .rockbox reported available");
	remove(path);
	rmdir(rbdir);

	// Persistence and default fallback.
	remove(TEST_CONFIG);
	f = fopen(TEST_CONFIG, "w");
	if (f) {
		fclose(f);
	}
	CHECK(config_init(TEST_CONFIG), "config_init empty failed");
	CHECK(preboot_last_choice_get() == PREBOOT_SONIX_OS, "missing choice not Sonix OS");
	CHECK(strcmp(preboot_choice_name(PREBOOT_SONIX_OS), "sonix") == 0, "Sonix choice name");
	CHECK(strcmp(preboot_choice_name(PREBOOT_ROCKBOX), "rockbox") == 0, "Rockbox choice name");
	CHECK(preboot_choice_from_name("rockbox") == PREBOOT_ROCKBOX, "rockbox parse");
	CHECK(preboot_choice_from_name("sonix") == PREBOOT_SONIX_OS, "sonix parse");
	CHECK(preboot_choice_from_name("bogus") == PREBOOT_SONIX_OS, "bogus parse fallback");
	CHECK(preboot_choice_from_name(NULL) == PREBOOT_SONIX_OS, "NULL parse fallback");

	preboot_last_choice_set(PREBOOT_ROCKBOX);
	CHECK(preboot_last_choice_get() == PREBOOT_ROCKBOX, "Rockbox choice did not persist in memory");
	CHECK(config_init(TEST_CONFIG), "config reload failed");
	CHECK(preboot_last_choice_get() == PREBOOT_ROCKBOX, "Rockbox choice did not persist on disk");
	preboot_last_choice_set(PREBOOT_SONIX_OS);
	CHECK(config_init(TEST_CONFIG), "config reload failed");
	CHECK(preboot_last_choice_get() == PREBOOT_SONIX_OS, "Sonix choice did not persist on disk");
	seed_config("[preboot]\nlast_choice=invalid\n");
	CHECK(preboot_last_choice_get() == PREBOOT_SONIX_OS, "invalid saved choice not Sonix OS");

	// Timeout fallback: last saved, else Sonix OS.
	CHECK(preboot_timeout_choice(PREBOOT_SONIX_OS) == PREBOOT_SONIX_OS, "timeout Sonix");
	CHECK(preboot_timeout_choice(PREBOOT_ROCKBOX) == PREBOOT_ROCKBOX, "timeout Rockbox");
	CHECK(preboot_timeout_choice((preboot_choice_t)99) == PREBOOT_SONIX_OS, "invalid timeout choice");
	preboot_state_t state;
	preboot_state_init(&state, PREBOOT_SONIX_OS, 1000);
	CHECK(state.selection == PREBOOT_SONIX_OS, "initial timeout selection not Sonix");
	CHECK(!state.confirmed, "state starts confirmed");
	CHECK(!preboot_state_expired(&state, 5999), "expired before 5s");
	CHECK(preboot_state_expired(&state, 6000), "not expired at 5s");
	CHECK(preboot_state_timeout_choice(&state) == PREBOOT_SONIX_OS, "default timeout not Sonix");
	preboot_state_init(&state, PREBOOT_ROCKBOX, 1000);
	CHECK(state.selection == PREBOOT_ROCKBOX, "last saved selection not restored");
	CHECK(preboot_state_timeout_choice(&state) == PREBOOT_ROCKBOX, "last choice timeout not Rockbox");

	// Navigation: Volume+/- wraps between the two options; any action resets 5s.
	CHECK(preboot_navigate(PREBOOT_SONIX_OS, true) == PREBOOT_ROCKBOX, "up from Sonix");
	CHECK(preboot_navigate(PREBOOT_ROCKBOX, true) == PREBOOT_SONIX_OS, "up wraps");
	CHECK(preboot_navigate(PREBOOT_SONIX_OS, false) == PREBOOT_ROCKBOX, "down from Sonix");
	CHECK(preboot_navigate(PREBOOT_ROCKBOX, false) == PREBOOT_SONIX_OS, "down wraps");
	preboot_state_init(&state, PREBOOT_ROCKBOX, 1000);
	CHECK(!preboot_state_key(&state, PREBOOT_ACTION_UP, 4000), "navigate confirmed early");
	CHECK(state.selection == PREBOOT_SONIX_OS, "navigate did not move selection");
	CHECK(state.deadline_ms == 9000, "navigation did not reset timeout (%u)", state.deadline_ms);
	CHECK(state.last_saved == PREBOOT_ROCKBOX, "navigation changed last saved");
	// Timeout still chooses last saved, not the navigated selection.
	CHECK(preboot_state_timeout_choice(&state) == PREBOOT_ROCKBOX, "timeout followed moved selection");
	CHECK(!preboot_state_expired(&state, 8999), "expired before reset deadline");
	CHECK(preboot_state_expired(&state, 9000), "not expired at reset deadline");
	CHECK(preboot_state_key(&state, PREBOOT_ACTION_CONFIRM, 5000), "confirm not reported");
	CHECK(state.confirmed && state.selection == PREBOOT_SONIX_OS, "confirm did not lock selection");
	CHECK(!preboot_state_expired(&state, 99999), "confirmed state expired");
	CHECK(preboot_state_key(&state, PREBOOT_ACTION_UP, 6000), "confirmed state changed");

	// Key mapping: volume navigates, Play/Pause or Power confirms.
	CHECK(preboot_action_from_event(EV_KEY, KEY_VOLUMEUP, 1) == PREBOOT_ACTION_UP, "volume+ mapping");
	CHECK(preboot_action_from_event(EV_KEY, KEY_VOLUMEDOWN, 1) == PREBOOT_ACTION_DOWN, "volume- mapping");
	CHECK(preboot_action_from_event(EV_KEY, KEY_VOLUMEUP, 0) == PREBOOT_ACTION_NONE, "volume+ release mapped");
	CHECK(preboot_action_from_event(EV_KEY, KEY_VOLUMEDOWN, 2) == PREBOOT_ACTION_NONE, "volume- repeat mapped");
	CHECK(preboot_action_from_event(EV_KEY, KEY_UP, 1) == PREBOOT_ACTION_UP, "up arrow mapping");
	CHECK(preboot_action_from_event(EV_KEY, KEY_DOWN, 1) == PREBOOT_ACTION_DOWN, "down arrow mapping");
	CHECK(preboot_action_from_event(EV_KEY, KEY_PLAYPAUSE, 1) == PREBOOT_ACTION_CONFIRM, "play/pause mapping");
	CHECK(preboot_action_from_event(EV_KEY, KEY_PLAYPAUSE, 0) == PREBOOT_ACTION_NONE, "play/pause release mapped");
	CHECK(preboot_action_from_event(EV_KEY, KEY_POWER, 1) == PREBOOT_ACTION_CONFIRM, "power mapping");
	CHECK(preboot_action_from_event(EV_KEY, KEY_POWER, 0) == PREBOOT_ACTION_NONE, "power release mapped");
	CHECK(preboot_action_from_event(EV_KEY, KEY_ENTER, 1) == PREBOOT_ACTION_CONFIRM, "enter mapping");
	CHECK(preboot_action_from_event(EV_SYN, SYN_REPORT, 0) == PREBOOT_ACTION_NONE, "sync mapped");
	CHECK(preboot_action_from_event(EV_KEY, KEY_NEXTSONG, 1) == PREBOOT_ACTION_NONE, "other key mapped");

	// Normal boot: Vol+/Vol- move selection, Vol+ never confirms, Play/Pause selects.
	preboot_state_init(&state, PREBOOT_SONIX_OS, 1000);
	preboot_action_t act = preboot_action_from_event(EV_KEY, KEY_VOLUMEDOWN, 1);
	CHECK(!preboot_state_key(&state, act, 2000), "VolDown confirmed");
	CHECK(state.selection == PREBOOT_ROCKBOX, "VolDown did not move selector down");
	act = preboot_action_from_event(EV_KEY, KEY_VOLUMEUP, 1);
	CHECK(!preboot_state_key(&state, act, 3000), "VolUp confirmed");
	CHECK(state.selection == PREBOOT_SONIX_OS, "VolUp did not move selector up");
	CHECK(!preboot_state_key(&state, act, 4000), "VolUp confirmed on wrap");
	CHECK(state.selection == PREBOOT_ROCKBOX, "VolUp did not wrap selector up");
	act = preboot_action_from_event(EV_KEY, KEY_PLAYPAUSE, 1);
	CHECK(!state.confirmed, "confirmed before Play/Pause");
	CHECK(preboot_state_key(&state, act, 5000), "Play/Pause did not confirm");
	CHECK(state.confirmed && state.selection == PREBOOT_ROCKBOX, "Play/Pause confirmed wrong row");
	preboot_state_init(&state, PREBOOT_SONIX_OS, 1000);
	act = preboot_action_from_event(EV_KEY, KEY_POWER, 1);
	CHECK(preboot_state_key(&state, act, 2000), "Power did not confirm");

	// Touch rows at both shipped panel sizes.
	CHECK(preboot_touch_choice(0, 800) == -1, "title row touched");
	CHECK(preboot_touch_choice(280, 800) == PREBOOT_SONIX_OS, "480x800 Sonix row");
	CHECK(preboot_touch_choice(520, 800) == PREBOOT_ROCKBOX, "480x800 Rockbox row");
	CHECK(preboot_touch_choice(224, 640) == PREBOOT_SONIX_OS, "320x640 Sonix row");
	CHECK(preboot_touch_choice(416, 640) == PREBOOT_ROCKBOX, "320x640 Rockbox row");
	CHECK(preboot_touch_choice(0, 0) == -1, "zero height touch");

	// Touch axis range: undeclared or invalid declared falls back to 0..size-1.
	int lo, hi;
	preboot_touch_axis_range(480, false, 0, 0, &lo, &hi);
	CHECK(lo == 0 && hi == 479, "undeclared 480 default range %d..%d", lo, hi);
	preboot_touch_axis_range(320, false, 10, 20, &lo, &hi);
	CHECK(lo == 0 && hi == 319, "undeclared 320 ignores declared values %d..%d", lo, hi);
	preboot_touch_axis_range(480, true, 12, 467, &lo, &hi);
	CHECK(lo == 12 && hi == 467, "declared valid override %d..%d", lo, hi);
	preboot_touch_axis_range(320, true, 0, 319, &lo, &hi);
	CHECK(lo == 0 && hi == 319, "declared full-range override %d..%d", lo, hi);
	preboot_touch_axis_range(480, true, 479, 479, &lo, &hi);
	CHECK(lo == 0 && hi == 479, "declared equal max/min not fallback %d..%d", lo, hi);
	preboot_touch_axis_range(320, true, 300, 100, &lo, &hi);
	CHECK(lo == 0 && hi == 319, "declared inverted not fallback %d..%d", lo, hi);

	// Touch coordinates: raw MT pixels (no ABS_X/Y range) on both panels.
	CHECK(preboot_touch_coord(279, 0, 479, 480) == 279, "R1 raw X pixel");
	CHECK(preboot_touch_coord(280, 0, 799, 800) == 280, "R1 raw Y pixel");
	CHECK(preboot_touch_coord(240, 0, 479, 480) == 240, "R3PII raw X pixel");
	CHECK(preboot_touch_coord(520, 0, 719, 720) == 520, "R3PII raw Y pixel");
	CHECK(preboot_touch_coord(999, 0, 479, 480) == 479, "X clamps high");
	CHECK(preboot_touch_coord(-5, 0, 799, 800) == 0, "Y clamps low");
	CHECK(preboot_touch_coord(100, 0, 0, 480) == 0, "bad range fallback");
	CHECK(preboot_touch_coord(100, 0, 479, 1) == 0, "single pixel fallback");

	// Key device name matching: exact-match allowlist only.
	CHECK(preboot_input_is_key_device("md-gpio-keys"), "md-gpio-keys is key device");
	CHECK(preboot_input_is_key_device("jz adc keyboard"), "jz adc keyboard is key device");
	CHECK(!preboot_input_is_key_device(NULL), "NULL is not key device");
	CHECK(!preboot_input_is_key_device(""), "empty name is not key device");
	CHECK(!preboot_input_is_key_device("gpio-keys"), "short name is not key device");
	CHECK(!preboot_input_is_key_device("MD-GPIO-KEYS"), "uppercase is not key device");
	CHECK(!preboot_input_is_key_device("md-gpio-keys "), "trailing space is not key device");
	CHECK(!preboot_input_is_key_device("jz-adc-keyboard"), "dashed adc name is not key device");
	CHECK(!preboot_input_is_key_device("jz adc  keyboard"), "double-space adc name is not key device");
	CHECK(!preboot_input_is_key_device("PowerButton"), "power button is not key device");

	// Key device capability classification: any menu key bit qualifies.
	unsigned long bits[(KEY_MAX + 1 + 8 * sizeof(long) - 1) / (8 * sizeof(long))];
	memset(bits, 0, sizeof(bits));
	CHECK(!preboot_input_key_bits_usable(bits), "empty key bits usable");
	bits[KEY_POWER / (8 * sizeof(long))] |= 1UL << (KEY_POWER % (8 * sizeof(long)));
	CHECK(preboot_input_key_bits_usable(bits), "power bits not usable");
	memset(bits, 0, sizeof(bits));
	bits[KEY_PLAYPAUSE / (8 * sizeof(long))] |= 1UL << (KEY_PLAYPAUSE % (8 * sizeof(long)));
	CHECK(preboot_input_key_bits_usable(bits), "play/pause bits not usable");
	memset(bits, 0, sizeof(bits));
	bits[KEY_VOLUMEUP / (8 * sizeof(long))] |= 1UL << (KEY_VOLUMEUP % (8 * sizeof(long)));
	bits[KEY_VOLUMEDOWN / (8 * sizeof(long))] |= 1UL << (KEY_VOLUMEDOWN % (8 * sizeof(long)));
	CHECK(preboot_input_key_bits_usable(bits), "volume bits not usable");
	memset(bits, 0, sizeof(bits));
	bits[BTN_TOUCH / (8 * sizeof(long))] |= 1UL << (BTN_TOUCH % (8 * sizeof(long)));
	bits[KEY_NEXTSONG / (8 * sizeof(long))] |= 1UL << (KEY_NEXTSONG % (8 * sizeof(long)));
	CHECK(!preboot_input_key_bits_usable(bits), "touch/media bits reported usable");

	// Rockbox launch path helpers: source/destination and LD_LIBRARY_PATH.
	char src[128], dst[64], ld[160];
	CHECK(preboot_launch_binary_paths("/mnt/sd_0", "rockbox.r1", src, sizeof(src), dst, sizeof(dst)),
		  "launch paths r1");
	CHECK(strcmp(src, "/mnt/sd_0/.rockbox/rockbox.r1") == 0, "launch source %s", src);
	CHECK(strcmp(dst, "/tmp/rockbox.r1") == 0, "launch destination %s", dst);
	CHECK(preboot_launch_binary_paths("/mnt/sd_0", "rockbox.r3proii", src, sizeof(src), dst, sizeof(dst)),
		  "launch paths r3proii");
	CHECK(strcmp(src, "/mnt/sd_0/.rockbox/rockbox.r3proii") == 0, "R3 launch source %s", src);
	CHECK(strcmp(dst, "/tmp/rockbox.r3proii") == 0, "R3 launch destination %s", dst);
	CHECK(!preboot_launch_binary_paths(NULL, "rockbox.r1", src, sizeof(src), dst, sizeof(dst)), "NULL root paths");
	CHECK(!preboot_launch_binary_paths("", "rockbox.r1", src, sizeof(src), dst, sizeof(dst)), "empty root paths");
	CHECK(!preboot_launch_binary_paths("/mnt/sd_0", NULL, src, sizeof(src), dst, sizeof(dst)), "NULL name paths");
	CHECK(!preboot_launch_binary_paths("/mnt/sd_0", "", src, sizeof(src), dst, sizeof(dst)), "empty name paths");
	CHECK(!preboot_launch_binary_paths("/mnt/sd_0", "rockbox.r1", src, 5, dst, sizeof(dst)), "short source buffer");
	CHECK(!preboot_launch_binary_paths("/mnt/sd_0", "rockbox.r1", src, sizeof(src), dst, 3), "short dest buffer");
	CHECK(preboot_launch_ld_path("/mnt/sd_0", ld, sizeof(ld)), "launch ld path");
	CHECK(strcmp(ld, "LD_LIBRARY_PATH=/mnt/sd_0/.rockbox") == 0, "ld path %s", ld);
	CHECK(!preboot_launch_ld_path(NULL, ld, sizeof(ld)), "NULL root ld path");
	CHECK(!preboot_launch_ld_path("", ld, sizeof(ld)), "empty root ld path");
	CHECK(!preboot_launch_ld_path("/mnt/sd_0", ld, 8), "short ld buffer");

	// Host no-op entry point.
	preboot_run_if_wanted();

	printf("test_preboot: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
