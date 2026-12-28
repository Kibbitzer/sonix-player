#include "settings.h"

#include <stdio.h>
#include <stdlib.h>

#include "lvgl/lvgl.h"

#include "src/gui/settings/appearance.h"
#include "src/gui/settings/ccsettings.h"
#include "src/gui/shell/confirm.h"
#include "src/gui/settings/devoptions.h"
#include "src/gui/settings/language.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/settings/kblayoutpage.h"
#include "src/gui/shell/keyboard.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/settings/powersettings.h"
#include "src/gui/settings/rageos.h"
#include "src/gui/settings/remap.h"
#include "src/gui/settings/screensaver.h"
#include "src/gui/settings/screensavergrid.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/settings/systempage.h"
#include "src/gui/shell/theme.h"
#include "src/gui/settings/timeset.h"
#include "src/system/core/config.h"
#include "src/system/audio/headset.h"
#include "src/system/core/lang.h"
#include "src/system/device/brightnessschedule.h"
#include "src/system/device/colortemp.h"
#include "src/system/device/power.h"
#include "src/system/device/screenshot.h"
#include "src/system/device/system.h"
#include "src/system/gba/gba.h"

lv_obj_t *settings_screen;

static void clock_clicked_cb(lv_event_t *e) {
	(void)e;
	timeset_show();
}

// In-line remote keys on the headphone cable: play/pause and the two skips.
// Under More, since it is touched when headphones change, not daily.
static lv_obj_t *headset_switch;

static void headset_toggled_cb(lv_event_t *e) {
	(void)e;
	headset_set_controls_enabled(lv_obj_has_state(headset_switch, LV_STATE_CHECKED));
}

// Firmware update lives on the System page; see systempage.c.

// ---------------------------------------------------------------------------
// Screen: the panel brightness, a continuous slider written straight to the
// backlight (power_set_brightness), like the stock player's brightness bar.
// The chosen level is saved and handed to power_init() on the next boot.
// ---------------------------------------------------------------------------

static lv_obj_t *screensettings_screen;
static lv_obj_t *othersettings_screen;
static lv_obj_t *keyboard_screen;
static lv_obj_t *brightness_slider;
static lv_obj_t *brightness_value;
static lv_obj_t *brightness_auto_switch;
static bool brightness_syncing;
static lv_obj_t *color_temp_slider;
static lv_obj_t *color_temp_value;
static lv_obj_t *color_temp_rgb_switch;
static lv_obj_t *color_temp_ch_sliders[3];
static lv_obj_t *color_temp_ch_values[3];
static lv_obj_t *color_temp_ch_cards[3];
static bool color_temp_syncing;
static lv_obj_t *screen_off_value;
static lv_obj_t *screen_off_slider;
static lv_obj_t *doubletap_switch;
static lv_obj_t *screensaver_switch;
static lv_obj_t *screensaver_pills;
static lv_obj_t *screensaver_album_pill;
static lv_obj_t *screensaver_images_pill;
static lv_obj_t *covers_switch;
static lv_obj_t *covers_mode_pills;
static lv_obj_t *covers_mode_charging_pill;
static lv_obj_t *covers_mode_always_pill;
static lv_obj_t *covers_cols_card;
static lv_obj_t *covers_cols_pills;
static lv_obj_t *covers_col_pill[4];
static lv_obj_t *rotate_switch;

static void doubletap_toggle_cb(lv_event_t *e) {
	(void)e;
	bool on = lv_obj_has_state(doubletap_switch, LV_STATE_CHECKED);
	config_set_int("screen", "double_tap_wake", on ? 1 : 0);
	config_save();
	power_set_double_tap_wake(on);
}

// The two pills under the switch, and which of them is lit. Hidden with the
// screensaver off: "album or pictures" means nothing when there is no
// screensaver to show either.
static void screensaver_refresh(void) {
	if (!screensaver_switch) {
		return;
	}
	bool on = screensaver_get_enabled();
	if (on) {
		lv_obj_add_state(screensaver_switch, LV_STATE_CHECKED);
		lv_obj_set_hidden(screensaver_pills, false);
	} else {
		lv_obj_remove_state(screensaver_switch, LV_STATE_CHECKED);
		lv_obj_set_hidden(screensaver_pills, true);
	}
	screensaver_source_t source = screensaver_source();
	settingsrow_pill_active(screensaver_album_pill, source == SCREENSAVER_SOURCE_ALBUM);
	settingsrow_pill_active(screensaver_images_pill, source == SCREENSAVER_SOURCE_IMAGES);
}

static void screensaver_toggle_cb(lv_event_t *e) {
	(void)e;
	// Just the setting: the screensaver belongs to the next wake, not to the
	// moment the switch is flipped.
	screensaver_set_enabled(lv_obj_has_state(screensaver_switch, LV_STATE_CHECKED));
	screensaver_refresh();
}

static void screensaver_source_cb(lv_event_t *e) {
	if (player_sheet_drag_active() || switcher_back_drag_active()) {
		return;
	}
	screensaver_source_t chosen = (screensaver_source_t)(intptr_t)lv_event_get_user_data(e);

	// Pictures is refused rather than accepted-and-blank: the folder is judged
	// now, while the user is looking at the answer, instead of at a wake hours
	// later with nothing to show and no way to tell why.
	if (chosen == SCREENSAVER_SOURCE_IMAGES && !screensaver_has_images()) {
		confirm_notice("settings_no_pictures_to_show", "screensaver_empty_note");
		screensaver_set_source(SCREENSAVER_SOURCE_ALBUM);
		screensaver_refresh();
		return;
	}

	screensaver_set_source(chosen);
	screensaver_refresh();
}

// The cover grid's switch, mode pills and column count. The mode pills and
// columns card go away with the grid off, like the screensaver source pills
// above. Switch off is the "never" mode; while on, the pills choose between
// charger-only (default) and always after the idle wait.
static void covers_refresh(void) {
	if (!covers_switch) {
		return;
	}
	screensavergrid_mode_t mode = screensavergrid_mode();
	bool on = mode != SCREENSAVERGRID_OFF;
	if (on) {
		lv_obj_add_state(covers_switch, LV_STATE_CHECKED);
	} else {
		lv_obj_remove_state(covers_switch, LV_STATE_CHECKED);
	}
	lv_obj_set_hidden(covers_mode_pills, !on);
	lv_obj_set_hidden(covers_cols_card, !on);
	settingsrow_pill_active(covers_mode_charging_pill, mode == SCREENSAVERGRID_CHARGING);
	settingsrow_pill_active(covers_mode_always_pill, mode == SCREENSAVERGRID_ALWAYS);
	int cols = screensavergrid_cols();
	for (int i = 0; i < 4; i++) {
		settingsrow_pill_active(covers_col_pill[i], cols == i + 2);
	}
}

static void covers_toggle_cb(lv_event_t *e) {
	(void)e;
	bool on = lv_obj_has_state(covers_switch, LV_STATE_CHECKED);
	screensavergrid_mode_t mode = screensavergrid_mode();
	if (!on) {
		mode = SCREENSAVERGRID_OFF;
	} else if (mode == SCREENSAVERGRID_OFF) {
		mode = SCREENSAVERGRID_CHARGING;
	}
	screensavergrid_set_mode(mode);
	covers_refresh();
}

static void covers_mode_cb(lv_event_t *e) {
	if (player_sheet_drag_active() || switcher_back_drag_active()) {
		return;
	}
	screensavergrid_set_mode((screensavergrid_mode_t)(intptr_t)lv_event_get_user_data(e));
	covers_refresh();
}

static void covers_cols_cb(lv_event_t *e) {
	if (player_sheet_drag_active() || switcher_back_drag_active()) {
		return;
	}
	screensavergrid_set_cols((int)(intptr_t)lv_event_get_user_data(e));
	covers_refresh();
}

// Rotate screen: the picture turns 180 degrees and the touch panel with it.
// The skip keys do not: the button remap page is where a user who wants them
// the other way round says so.
static void rotate_toggle_cb(lv_event_t *e) {
	(void)e;
	bool on = lv_obj_has_state(rotate_switch, LV_STATE_CHECKED);

	display_set_rotated(on);

	config_set_int("screen", "rotate_180", on ? 1 : 0);
	config_save();

	if (on && !display_rotation_supported()) {
		gui_notify_popup("settings_rotation_unavailable");
	}
}

// GBA landscape: the preference only. The rotation itself happens on
// the GBA play page (display_set_rotation_mode replaces the 180 above
// for as long as a game runs landscape and restores it on leaving);
// this switch just persists it, beside rotate_180 under [screen].
// The switch is the coarse form of the orientation enum: on means
// landscape 270, off means portrait. The emulator settings page
// chooses the exact mode, 270 or 90; this switch reflects either
// as "on" and writes 270.
static lv_obj_t *gba_land_switch;

static void gba_land_toggle_cb(lv_event_t *e) {
	(void)e;
	bool on = lv_obj_has_state(gba_land_switch, LV_STATE_CHECKED);

	gba_orientation_set(on ? GBA_ORIENT_LAND270 : GBA_ORIENT_PORTRAIT);

	if (on && !display_landscape_supported()) {
		gui_notify_popup("settings_rotation_unavailable");
	}
}

// The lowest level offered. The stock player never writes below 5 of its
// Blanking this panel powers its touch controller down with it, so the only
// way back is the power key. Thirty seconds is the default; "never" is there
// for anyone who would rather not be caught out by it.
//
// The setting is written under [power], where it has always lived: it is read
// by power.c, and moving the key would lose everybody's choice.
static const struct {
	int seconds;
	const char *label;
} SCREEN_OFF[] = {
	{0, "power_never"},		 {15, "power_15_seconds"}, {30, "power_30_seconds"},
	{60, "power_1_minute"},	 {120, "power_2_minutes"}, {300, "power_5_minutes"},
};
#define SCREEN_OFF_COUNT ((int)(sizeof(SCREEN_OFF) / sizeof(SCREEN_OFF[0])))
#define SCREEN_OFF_DEFAULT 30

static int screen_off_index(void) {
	int seconds = (int)config_get_int("power", "screen_off_seconds", SCREEN_OFF_DEFAULT);
	for (int i = 0; i < SCREEN_OFF_COUNT; i++) {
		if (SCREEN_OFF[i].seconds == seconds) {
			return i;
		}
	}
	return 2; // the 30 second default
}

void settings_apply_screen_off(void) {
	int seconds = SCREEN_OFF[screen_off_index()].seconds;
	power_set_screen_off_timeout((uint32_t)seconds * 1000);
	power_set_screen_off_enabled(seconds > 0);
}

static void screen_off_changed_cb(lv_event_t *e) {
	(void)e;
	int index = (int)lv_slider_get_value(screen_off_slider);
	config_set_int("power", "screen_off_seconds", SCREEN_OFF[index].seconds);
	config_save();
	settings_apply_screen_off();
	lv_label_set_text(screen_off_value, tr(SCREEN_OFF[index].label));
}

// The dimmest backlight level on the slider: 0 would put the backlight out.
#define BRIGHTNESS_FLOOR 1

static void brightness_show_value(long value, long max) {
	lv_label_set_text_fmt(brightness_value, "%d%%", (int)((value * 100 + max / 2) / max));
}

// Live while dragging: the panel follows the finger. A manual move takes over
// from the schedule: the saved manual level becomes this one and auto turns off,
// so the next tick cannot overwrite the finger.
static void brightness_changed_cb(lv_event_t *e) {
	(void)e;
	if (brightness_syncing) {
		return;
	}
	long value = lv_slider_get_value(brightness_slider);
	brightness_schedule_manual_override(value);
	power_set_brightness(value);
	brightness_show_value(value, lv_slider_get_max_value(brightness_slider));
}

// Persisted once, when the finger lifts -- not on every pixel of the drag.
static void brightness_released_cb(lv_event_t *e) {
	(void)e;
	if (brightness_syncing || brightness_schedule_enabled()) {
		return;
	}
	config_set_int("screen", "brightness", (int)lv_slider_get_value(brightness_slider));
	config_save();
}

static void brightness_auto_refresh(void) {
	if (!brightness_auto_switch) {
		return;
	}
	if (brightness_schedule_enabled()) {
		lv_obj_add_state(brightness_auto_switch, LV_STATE_CHECKED);
	} else {
		lv_obj_remove_state(brightness_auto_switch, LV_STATE_CHECKED);
	}
}

static void brightness_auto_toggle_cb(lv_event_t *e) {
	(void)e;
	brightness_schedule_set_enabled(lv_obj_has_state(brightness_auto_switch, LV_STATE_CHECKED));
}

// P9 screen colour temperature: live preview while dragging, persisted when
// the finger lifts (like the brightness slider). Neutral does no pixel work.
static void color_temp_show_value(int level) {
	const char *text = level < COLORTEMP_NEUTRAL	? tr("screen_color_temp_warm")
					   : level > COLORTEMP_NEUTRAL ? tr("screen_color_temp_cool")
												   : tr("screen_color_temp_neutral");
	lv_label_set_text(color_temp_value, text);
}

static void color_temp_redraw(void) {
	lv_obj_invalidate(lv_screen_active());
	lv_obj_invalidate(lv_layer_top());
	lv_obj_invalidate(lv_layer_sys());
}

static void color_temp_channel_show(int channel) {
	lv_label_set_text_fmt(color_temp_ch_values[channel], "%d", colortemp_get_channel(channel));
	lv_slider_set_value(color_temp_ch_sliders[channel], colortemp_get_channel(channel), LV_ANIM_OFF);
}

// Shows the RGB toggle state and its three sliders; the sliders (and their
// note) are hidden while the toggle is off, when they have no effect.
static void color_temp_rgb_refresh(void) {
	bool on = colortemp_get_rgb_enabled();
	if (on) {
		lv_obj_add_state(color_temp_rgb_switch, LV_STATE_CHECKED);
	} else {
		lv_obj_remove_state(color_temp_rgb_switch, LV_STATE_CHECKED);
	}
	for (int i = 0; i < 3; i++) {
		if (!color_temp_ch_cards[i]) {
			continue;
		}
		lv_obj_set_hidden(color_temp_ch_cards[i], !on);
		color_temp_channel_show(i);
	}
}

static void color_temp_changed_cb(lv_event_t *e) {
	(void)e;
	if (color_temp_syncing) {
		return;
	}
	int level = COLORTEMP_MIN + (int)lv_slider_get_value(color_temp_slider);
	colortemp_set_level(level);
	color_temp_show_value(level);
	color_temp_redraw();
}

static void color_temp_released_cb(lv_event_t *e) {
	(void)e;
	if (color_temp_syncing) {
		return;
	}
	colortemp_set_level(COLORTEMP_MIN + (int)lv_slider_get_value(color_temp_slider));
	colortemp_save();
}

static void color_temp_rgb_toggle_cb(lv_event_t *e) {
	(void)e;
	colortemp_set_rgb_enabled(lv_obj_has_state(color_temp_rgb_switch, LV_STATE_CHECKED));
	colortemp_save();
	color_temp_rgb_refresh();
	color_temp_redraw();
}

static void color_temp_channel_changed_cb(lv_event_t *e) {
	int channel = (int)(intptr_t)lv_event_get_user_data(e);
	if (channel < 0 || channel > 2 || !color_temp_ch_sliders[channel]) {
		return;
	}
	colortemp_set_channel(channel, (int)lv_slider_get_value(color_temp_ch_sliders[channel]));
	lv_label_set_text_fmt(color_temp_ch_values[channel], "%d", colortemp_get_channel(channel));
	color_temp_redraw();
}

static void color_temp_channel_released_cb(lv_event_t *e) {
	int channel = (int)(intptr_t)lv_event_get_user_data(e);
	if (channel < 0 || channel > 2 || !color_temp_ch_sliders[channel]) {
		return;
	}
	colortemp_set_channel(channel, (int)lv_slider_get_value(color_temp_ch_sliders[channel]));
	colortemp_save();
}

// The panel's real range is only known after power_init() has run, which is
// after the GUI is built -- so the slider syncs itself every time the page
// comes up.
static void screensettings_loaded_cb(lv_event_t *e) {
	(void)e;
	long max = power_get_max_brightness();
	if (max <= 0) {
		max = 100;
	}
	lv_slider_set_range(brightness_slider, BRIGHTNESS_FLOOR, (int32_t)max);

	long value = power_get_brightness();
	if (value < BRIGHTNESS_FLOOR) {
		value = max;
	}
	brightness_syncing = true;
	lv_slider_set_value(brightness_slider, (int32_t)value, LV_ANIM_OFF);
	brightness_syncing = false;
	brightness_show_value(value, max);
	brightness_auto_refresh();

	if (color_temp_slider) {
		int color_temp = colortemp_get_level();
		color_temp_syncing = true;
		lv_slider_set_value(color_temp_slider, color_temp - COLORTEMP_MIN, LV_ANIM_OFF);
		color_temp_syncing = false;
		color_temp_show_value(color_temp);
		color_temp_rgb_refresh();
	}

	// The emulator settings page writes the same preference: resync
	// from it (any landscape mode reads as on).
	if (gba_land_switch) {
		if (gba_orientation_get() != GBA_ORIENT_PORTRAIT) {
			lv_obj_add_state(gba_land_switch, LV_STATE_CHECKED);
		} else {
			lv_obj_remove_state(gba_land_switch, LV_STATE_CHECKED);
		}
	}
}

// The slider's fill re-reads the palette after a theme/accent change.
static void refresh_brightness_slider(void) {
	theme_apply_slider_knob(brightness_slider);
	if (brightness_slider) {
		lv_obj_set_style_bg_color(brightness_slider, theme()->accent, LV_PART_INDICATOR);
		lv_obj_set_style_bg_color(brightness_slider, theme()->text_secondary, LV_PART_MAIN);
	}
}

static void build_screen_page(gui_config_t *cfg) {
	screensettings_screen = lv_obj_create(NULL);
	lv_obj_t *container = settingsrow_page(screensettings_screen, cfg, "settings_screen");

	// The brightness card: name up top, the current percent on the right, a
	// full-width slider underneath.
	lv_obj_t *card = lv_obj_create(container);
	lv_obj_set_width(card, lv_pct(100));
	lv_obj_set_height(card, 140);
	lv_obj_add_style(card, &theme_style_card, 0);
	theme_set_radius(card, 12, 0);
	lv_obj_set_style_border_width(card, 0, 0);
	lv_obj_set_style_shadow_width(card, 0, 0);
	lv_obj_set_style_pad_hor(card, 20, 0);
	lv_obj_set_style_pad_ver(card, 14, 0);
	lv_obj_set_scrollable(card, false);

	lv_obj_t *label = lv_label_create(card);
	lv_label_set_text(label, tr("brightness"));
	lv_obj_add_style(label, &theme_style_text, 0);
	lv_obj_set_style_text_font(label, &font_ui_24, 0);
	lv_obj_align(label, LV_ALIGN_TOP_LEFT, 0, 0);

	brightness_value = lv_label_create(card);
	lv_obj_add_style(brightness_value, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(brightness_value, &font_ui_24, 0);
	lv_obj_align(brightness_value, LV_ALIGN_TOP_RIGHT, 0, 0);
	lv_label_set_text(brightness_value, "");

	// The Adwaita slider: thin round trough, accent fill, white knob.
	brightness_slider = lv_slider_create(card);
	lv_obj_set_width(brightness_slider, lv_pct(100));
	lv_obj_set_height(brightness_slider, 10);
	lv_obj_align(brightness_slider, LV_ALIGN_BOTTOM_MID, 0, -14);
	lv_slider_set_range(brightness_slider, BRIGHTNESS_FLOOR, 100);

	theme_set_radius(brightness_slider, LV_RADIUS_CIRCLE, LV_PART_MAIN);
	lv_obj_set_style_bg_color(brightness_slider, theme()->text_secondary, LV_PART_MAIN);
	lv_obj_set_style_bg_opa(brightness_slider, LV_OPA_40, LV_PART_MAIN);

	theme_set_radius(brightness_slider, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(brightness_slider, theme()->accent, LV_PART_INDICATOR);

	theme_set_radius(brightness_slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
	lv_obj_set_style_bg_color(brightness_slider, lv_color_white(), LV_PART_KNOB);
	theme_apply_slider_knob(brightness_slider);
	lv_obj_set_style_pad_all(brightness_slider, 8, LV_PART_KNOB);
	lv_obj_set_style_shadow_width(brightness_slider, 8, LV_PART_KNOB);
	lv_obj_set_style_shadow_opa(brightness_slider, LV_OPA_30, LV_PART_KNOB);
	lv_obj_set_style_shadow_color(brightness_slider, lv_color_black(), LV_PART_KNOB);
	lv_obj_set_style_shadow_offset_y(brightness_slider, 1, LV_PART_KNOB);

	// A slim trough is a hard touch target; let the finger land anywhere in
	// the card's lower half.
	lv_obj_set_ext_click_area(brightness_slider, 24);

	lv_obj_add_event_cb(brightness_slider, brightness_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
	lv_obj_add_event_cb(brightness_slider, brightness_released_cb, LV_EVENT_RELEASED, NULL);

	// Automatic brightness by local time; a manual slider move turns it off.
	settingsrow_toggle(container, "screen_brightness_auto", &brightness_auto_switch, brightness_auto_toggle_cb);
	lv_obj_t *brightness_auto_note = lv_label_create(container);
	lv_label_set_long_mode(brightness_auto_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(brightness_auto_note, lv_pct(100));
	lv_obj_add_style(brightness_auto_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(brightness_auto_note, &font_ui_22, 0);
	lv_label_set_text(brightness_auto_note, tr("screen_brightness_auto_note"));
	brightness_schedule_set_enabled_listener(brightness_auto_refresh);
	brightness_auto_refresh();

	// P9 colour temperature: MIN warm, NEUTRAL centre, MAX cool. The persisted
	// scale is the centre third of the original range, in tenths, so the slider
	// offers finer steps around neutral.
	settingsrow_slider(container, "screen_color_temp", COLORTEMP_MAX - COLORTEMP_MIN + 1, &color_temp_value,
					   &color_temp_slider, color_temp_changed_cb);
	lv_obj_add_event_cb(color_temp_slider, color_temp_released_cb, LV_EVENT_RELEASED, NULL);
	int color_temp = colortemp_get_level();
	lv_slider_set_value(color_temp_slider, color_temp - COLORTEMP_MIN, LV_ANIM_OFF);
	color_temp_show_value(color_temp);
	lv_obj_t *color_temp_note = lv_label_create(container);
	lv_label_set_long_mode(color_temp_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(color_temp_note, lv_pct(100));
	lv_obj_add_style(color_temp_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(color_temp_note, &font_ui_22, 0);
	lv_label_set_text(color_temp_note, tr("screen_color_temp_note"));

	// Optional individual R/G/B adjustment; hidden and ignored while off.
	settingsrow_toggle(container, "screen_color_temp_rgb", &color_temp_rgb_switch, color_temp_rgb_toggle_cb);
	static const char *const RGB_NAMES[3] = {"screen_color_temp_r", "screen_color_temp_g", "screen_color_temp_b"};
	for (int i = 0; i < 3; i++) {
		color_temp_ch_cards[i] =
			settingsrow_slider(container, RGB_NAMES[i], COLORTEMP_CHANNEL_MAX - COLORTEMP_CHANNEL_MIN + 1,
							   &color_temp_ch_values[i], &color_temp_ch_sliders[i], NULL);
		lv_obj_add_event_cb(color_temp_ch_sliders[i], color_temp_channel_changed_cb, LV_EVENT_VALUE_CHANGED,
							(void *)(intptr_t)i);
		lv_obj_add_event_cb(color_temp_ch_sliders[i], color_temp_channel_released_cb, LV_EVENT_RELEASED,
							(void *)(intptr_t)i);
		lv_slider_set_value(color_temp_ch_sliders[i], colortemp_get_channel(i), LV_ANIM_OFF);
		lv_label_set_text_fmt(color_temp_ch_values[i], "%d", colortemp_get_channel(i));
	}
	color_temp_rgb_refresh();

	// How long the panel waits before it goes dark. Straight under the
	// brightness: both are about the panel, and the one that switches it off is
	// the first thing looked for after the one that sets how bright it is.
	settingsrow_slider(container, "power_screen_off", SCREEN_OFF_COUNT, &screen_off_value, &screen_off_slider,
					   screen_off_changed_cb);
	lv_slider_set_value(screen_off_slider, screen_off_index(), LV_ANIM_OFF);
	lv_label_set_text(screen_off_value, tr(SCREEN_OFF[screen_off_index()].label));

	// Double-tap to wake: the touch controller's gesture mode. With the
	// screen off, two taps light it back up -- the way the stock player's
	// option works, through the same sysfs switch.
	// Not on the R1, whose touch controller sleeps with the panel.
	if (power_double_tap_wake_supported()) {
		settingsrow_toggle(container, "settings_double_tap_to_wake", &doubletap_switch, doubletap_toggle_cb);
		if (config_get_int("screen", "double_tap_wake", 0)) {
			lv_obj_add_state(doubletap_switch, LV_STATE_CHECKED);
		}
	}

	// The screensaver: a picture, the track and the time over everything else
	// the moment the panel lights back up. A swipe up puts it away. The pills
	// say where the picture comes from -- the record being played, or the
	// card's own Screensaver folder.
	settingsrow_toggle_pills(container, "screensaver", screensaver_toggle_cb, &screensaver_switch,
							 &screensaver_pills);
	lv_obj_t *screensaver_note = lv_label_create(container);
	lv_label_set_long_mode(screensaver_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(screensaver_note, lv_pct(100));
	lv_obj_add_style(screensaver_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(screensaver_note, &font_ui_22, 0);
	lv_label_set_text(screensaver_note, tr("screensaver_note"));
	screensaver_album_pill =
		settingsrow_pill(screensaver_pills, "screensaver_source_album", SCREENSAVER_SOURCE_ALBUM, screensaver_source_cb);
	screensaver_images_pill =
		settingsrow_pill(screensaver_pills, "screensaver_source_images", SCREENSAVER_SOURCE_IMAGES, screensaver_source_cb);
	screensaver_refresh();

	// The cover grid: its own switch (off = never), the mode pills shown
	// while on (charger-only or always after the idle wait), and how many
	// columns wide it is laid out.
	settingsrow_toggle_pills(container, "screensaver_covers", covers_toggle_cb, &covers_switch, &covers_mode_pills);
	lv_obj_t *covers_note = lv_label_create(container);
	lv_label_set_long_mode(covers_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(covers_note, lv_pct(100));
	lv_obj_add_style(covers_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(covers_note, &font_ui_22, 0);
	lv_label_set_text(covers_note, tr("screensaver_covers_note"));
	covers_mode_charging_pill = settingsrow_pill(covers_mode_pills, "screensaver_covers_mode_charging",
												SCREENSAVERGRID_CHARGING, covers_mode_cb);
	covers_mode_always_pill = settingsrow_pill(covers_mode_pills, "screensaver_covers_mode_always",
											   SCREENSAVERGRID_ALWAYS, covers_mode_cb);
	covers_cols_card = settingsrow_pills(container, "screensaver_covers_cols", &covers_cols_pills);
	for (int i = 0; i < 4; i++) {
		static const char *labels[4] = {"2", "3", "4", "5"};
		covers_col_pill[i] =
			settingsrow_pill_text(covers_cols_pills, labels[i], 2 + i, covers_cols_cb);
	}
	covers_refresh();

	// Upside down, for holding the player the other way up.
	settingsrow_toggle(container, "settings_rotate_screen", &rotate_switch, rotate_toggle_cb);
	if (config_get_int("screen", "rotate_180", 0)) {
		lv_obj_add_state(rotate_switch, LV_STATE_CHECKED);
	}

	// The GBA page sideways. The emulator settings page chooses the
	// exact orientation; either writes the same [screen] preference.
	settingsrow_toggle(container, "settings_gba_landscape", &gba_land_switch, gba_land_toggle_cb);
	if (gba_orientation_get() != GBA_ORIENT_PORTRAIT) {
		lv_obj_add_state(gba_land_switch, LV_STATE_CHECKED);
	}

	lv_obj_add_event_cb(screensettings_screen, screensettings_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	switcher_attach_back_gesture(screensettings_screen);
	theme_register_refresh(refresh_brightness_slider);
	// The pills carry hand-set colours, so a theme change has to repaint them.
	theme_register_refresh(screensaver_refresh);
	theme_register_refresh(covers_refresh);
}

// The developer options row is kept in a global because it appears and
// disappears: it is always in the list, but only visible once unlocked.
static lv_obj_t *devoptions_row;

void settings_refresh_devoptions(void) {
	if (!devoptions_row) {
		return;
	}
	if (systempage_devoptions_unlocked()) {
		lv_obj_set_hidden(devoptions_row, false);
	} else {
		lv_obj_set_hidden(devoptions_row, true);
	}
}

// ---------------------------------------------------------------------------
// More: the things that fit nowhere else
//
// The in-line remote keys and the remapping of the three side buttons: both
// touched rarely enough not to earn a row on the main settings page.
// ---------------------------------------------------------------------------

// Keyboard type, QWERTY or T9, as pills (the same shape used for the clock
// position). The setting applies to every keyboard in the player and takes
// effect immediately via keyboard_refresh_type().
static lv_obj_t *kbtype_buttons[2]; // 0 = QWERTY, 1 = T9

static void refresh_kbtype_buttons(void) {
	int active = config_get_int("other", "keyboard_t9", 0) != 0 ? 1 : 0;
	for (int i = 0; i < 2; i++) {
		if (!kbtype_buttons[i]) {
			continue;
		}
		bool on = i == active;
		lv_obj_set_style_bg_color(kbtype_buttons[i], on ? theme()->accent : theme()->surface_pressed, 0);
		lv_obj_set_style_text_color(lv_obj_get_child(kbtype_buttons[i], 0),
									on ? lv_color_white() : theme()->text_primary, 0);
	}
}

static void kbtype_pick_cb(lv_event_t *e) {
	int t9 = (int)(intptr_t)lv_event_get_user_data(e);
	config_set_int("other", "keyboard_t9", t9);
	config_save();
	keyboard_refresh_type();
	refresh_kbtype_buttons();
}

static lv_obj_t *make_kbtype_pill(lv_obj_t *parent, const char *text, int t9) {
	lv_obj_t *btn = lv_btn_create(parent);
	lv_obj_set_size(btn, LV_SIZE_CONTENT, 64);
	lv_obj_set_style_pad_hor(btn, 22, 0);
	theme_set_radius(btn, LV_RADIUS_CIRCLE, 0); // the Adwaita pill
	lv_obj_set_style_shadow_width(btn, 0, 0);
	lv_obj_set_style_border_width(btn, 0, 0);
	lv_obj_add_event_cb(btn, kbtype_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)t9);

	lv_obj_t *label = lv_label_create(btn);
	lv_label_set_text(label, text);
	lv_obj_set_style_text_font(label, &font_ui_22, 0);
	lv_obj_center(label);
	return btn;
}

// Screenshots, on the keys shown under the switch.
static lv_obj_t *screenshot_switch;

// Volume steps: how far one press of a volume key moves the volume, from
// VOLUME_STEP_MIN to VOLUME_STEP_MAX percent. Position 0 of the slider is the
// smallest step.
static lv_obj_t *volume_step_slider;
static lv_obj_t *volume_step_value;

static int volume_step_setting(void) {
	int step = (int)config_get_int("other", "volume_step", VOLUME_STEP_MIN);
	if (step < VOLUME_STEP_MIN) {
		return VOLUME_STEP_MIN;
	}
	return step > VOLUME_STEP_MAX ? VOLUME_STEP_MAX : step;
}

static void volume_step_changed_cb(lv_event_t *e) {
	(void)e;
	int step = VOLUME_STEP_MIN + (int)lv_slider_get_value(volume_step_slider);
	if (step == volume_step_setting()) {
		return;
	}
	config_set_int("other", "volume_step", step);
	config_save();
	input_set_volume_step(step);
	lv_label_set_text_fmt(volume_step_value, "%d", step);
}

static void screenshot_toggled_cb(lv_event_t *e) {
	(void)e;
	screenshot_set_enabled(lv_obj_has_state(screenshot_switch, LV_STATE_CHECKED));
}

static void build_screenshot_card(lv_obj_t *container);

static void build_other_page(gui_config_t *cfg) {
	othersettings_screen = lv_obj_create(NULL);
	lv_obj_t *container = settingsrow_page(othersettings_screen, cfg, "settings_keys");

	settingsrow_toggle(container, "settings_in_line_remote", &headset_switch, headset_toggled_cb);
	if (headset_controls_enabled()) {
		lv_obj_add_state(headset_switch, LV_STATE_CHECKED);
	}

	settingsrow_add(container, "remap_buttons", NULL, switch_screen_cb, remap_screen);

	settingsrow_slider(container, "settings_volume_steps", VOLUME_STEP_MAX - VOLUME_STEP_MIN + 1, &volume_step_value,
					   &volume_step_slider, volume_step_changed_cb);
	int step = volume_step_setting();
	lv_slider_set_value(volume_step_slider, step - VOLUME_STEP_MIN, LV_ANIM_OFF);
	lv_label_set_text_fmt(volume_step_value, "%d", step);
	input_set_volume_step(step);

	// Screenshots: the option carries the key combination as a fixed subtitle.
	// Without it the switch would enable something without saying how to use it.
	build_screenshot_card(container);

	switcher_attach_back_gesture(othersettings_screen);
}

static void build_keyboard_page(gui_config_t *cfg) {
	keyboard_screen = lv_obj_create(NULL);
	lv_obj_t *container = settingsrow_page(keyboard_screen, cfg, "settings_keyboard");

	// Which alphabets the keyboard can be laid out in, above the shape of the
	// keys: the letters matter more than whether they come ten to a row or
	// three to a key.
	settingsrow_add(container, "keyboard_layout", NULL, switch_screen_cb, kblayoutpage_screen);

	// Keyboard type: the two pills on a card, like the MSEB radius control.
	lv_obj_t *kb_card = lv_obj_create(container);
	lv_obj_set_width(kb_card, lv_pct(100));
	lv_obj_set_height(kb_card, LV_SIZE_CONTENT);
	lv_obj_add_style(kb_card, &theme_style_card, 0);
	theme_set_radius(kb_card, 12, 0);
	lv_obj_set_style_border_width(kb_card, 0, 0);
	lv_obj_set_style_shadow_width(kb_card, 0, 0);
	lv_obj_set_style_pad_all(kb_card, 16, 0);
	lv_obj_set_style_pad_row(kb_card, 12, 0);
	lv_obj_set_scrollable(kb_card, false);
	lv_obj_set_flex_flow(kb_card, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(kb_card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

	lv_obj_t *kb_title = lv_label_create(kb_card);
	lv_label_set_text(kb_title, tr("settings_keyboard_type"));
	lv_obj_add_style(kb_title, &theme_style_text, 0);
	lv_obj_set_style_text_font(kb_title, &font_ui_24, 0);

	lv_obj_t *kb_pills = lv_obj_create(kb_card);
	lv_obj_set_width(kb_pills, lv_pct(100));
	lv_obj_set_height(kb_pills, LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(kb_pills, 0, 0);
	lv_obj_set_style_border_width(kb_pills, 0, 0);
	lv_obj_set_style_pad_all(kb_pills, 0, 0);
	lv_obj_set_style_pad_column(kb_pills, 8, 0);
	lv_obj_set_scrollable(kb_pills, false);
	lv_obj_set_flex_flow(kb_pills, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(kb_pills, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

	kbtype_buttons[0] = make_kbtype_pill(kb_pills, "QWERTY", 0);
	kbtype_buttons[1] = make_kbtype_pill(kb_pills, "T9", 1);
	refresh_kbtype_buttons();
	theme_register_refresh(refresh_kbtype_buttons);

	switcher_attach_back_gesture(keyboard_screen);
}

static void build_screenshot_card(lv_obj_t *container) {
	lv_obj_t *shot_card = settingsrow_toggle(container, "devoptions_enable_screenshots", &screenshot_switch, screenshot_toggled_cb);
	lv_obj_t *shot_name = lv_obj_get_child(shot_card, 0);
	lv_obj_t *shot_toggle = lv_obj_get_child(shot_card, 1);

	lv_obj_t *shot_hint = lv_label_create(shot_card);
	lv_label_set_text(shot_hint, tr("devoptions_screenshot_keys"));
	lv_obj_set_width(shot_hint, lv_pct(100));
	lv_obj_set_style_pad_right(shot_hint, lv_obj_get_style_pad_right(shot_name, LV_PART_MAIN), 0);
	lv_obj_add_style(shot_hint, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(shot_hint, &font_ui_18, 0);

	// Name on top, keys at the bottom, in a column the card grows around: the
	// keys take two lines in a long language or with large text, and a row of
	// fixed height would draw them over the name. The row's own height stays
	// the least it is, and the switch keeps to the middle of it.
	int32_t row_height = lv_obj_get_style_height(shot_card, LV_PART_MAIN);
	lv_obj_set_height(shot_card, LV_SIZE_CONTENT);
	lv_obj_set_style_min_height(shot_card, row_height, 0);
	lv_obj_set_flex_flow(shot_card, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(shot_card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	lv_obj_set_style_pad_row(shot_card, 2, 0);
	lv_obj_set_ignore_layout(shot_toggle, true);

	if (screenshot_enabled()) {
		lv_obj_add_state(screenshot_switch, LV_STATE_CHECKED);
	}
}

void settings_init(gui_config_t *cfg) {
	lv_obj_t *container = settingsrow_page(settings_screen, cfg, "settings");

	build_screen_page(cfg);
	build_other_page(cfg);
	build_keyboard_page(cfg);

	// In groups, like Music: how it looks, how it is driven, the device.
	settingsrow_heading(container, "settings_section_personal");
	settingsrow_add(container, "appearance", NULL, switch_screen_cb, appearance_screen);
	settingsrow_add(container, "settings_screen", NULL, switch_screen_cb, screensettings_screen);
	language_bind_menu_row(settingsrow_add(container, "language", NULL, switch_screen_cb, language_screen));

	settingsrow_heading(container, "settings_section_controls");
	settingsrow_add(container, "settings_keys", NULL, switch_screen_cb, othersettings_screen);
	settingsrow_add(container, "control_centre", NULL, switch_screen_cb, ccsettings_screen);
	settingsrow_add(container, "rageos_features", NULL, switch_screen_cb, rageos_screen);
	settingsrow_add(container, "settings_keyboard", NULL, switch_screen_cb, keyboard_screen);

	settingsrow_heading(container, "settings_section_device");
	settingsrow_add(container, "date_and_time", NULL, clock_clicked_cb, NULL);
	settingsrow_add(container, "power", NULL, switch_screen_cb, powersettings_screen);
	settingsrow_add(container, "system", NULL, switch_screen_cb, systempage_screen);
	// Hidden until the build number in System > Info is tapped five times.
	// Built regardless, so unlocking is a visibility change rather than a
	// rebuild of the page.
	devoptions_row = settingsrow_add(container, "developer_options", NULL, switch_screen_cb, devoptions_screen);
	settings_refresh_devoptions();
}
