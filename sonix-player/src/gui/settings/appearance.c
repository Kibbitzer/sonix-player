#include "appearance.h"

#include <stdint.h>

#include "lvgl/lvgl.h"

#include "src/gui/fonts/fonts.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/settings/bootlogopage.h"
#include "src/gui/shell/corners.h"
#include "src/gui/shell/gridpage.h"
#include "src/gui/shell/main_menu.h"
#include "src/gui/shell/motion.h"
#include "src/gui/shell/quickpanel.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/gui/shell/topbar.h"
#include "src/system/core/config.h"
#include "src/system/core/lang.h"

lv_obj_t *appearance_screen;

static lv_obj_t *btn_dark;
static lv_obj_t *btn_light;
static lv_obj_t *btn_metro;
static lv_obj_t *btn_simple_dark;
static lv_obj_t *btn_clock[4]; // left / centre / right / hidden
static lv_obj_t *btn_accent[THEME_ACCENT_COUNT]; // the coloured circles
static lv_obj_t *theme_auto_toggle;
static lv_obj_t *tint_toggle;
static lv_obj_t *amoled_toggle;
static lv_obj_t *quickpanel_art_toggle;
static lv_obj_t *battery_percent_toggle;
static lv_obj_t *statusbar_always_toggle;
static lv_obj_t *rounded_corners_toggle;
static lv_obj_t *text_menu_toggle;
static lv_obj_t *smooth_animations_toggle;
static lv_obj_t *text_size_pill[FONTS_TEXT_SIZE_COUNT]; // small / normal / large
static lv_obj_t *font_family_pill[FONTS_FAMILY_COUNT];
static lv_obj_t *font_weight_pill[FONTS_WEIGHT_COUNT];
static lv_obj_t *icon_theme_pill[ICON_THEME_COUNT];
// The status bar draws the battery either way; this setting is only about the
// number beside it, and is on by default.
static void battery_percent_cb(lv_event_t *e) {
	(void)e;
	bool shown = lv_obj_has_state(battery_percent_toggle, LV_STATE_CHECKED);
	topbar_set_battery_percent(shown);
	config_set_int("screen", "battery_percent", shown ? 1 : 0);
	config_save();
}

static void statusbar_always_cb(lv_event_t *e) {
	(void)e;
	bool on = lv_obj_has_state(statusbar_always_toggle, LV_STATE_CHECKED);
	player_set_statusbar_always(on);
	config_set_int("screen", "statusbar_always", on ? 1 : 0);
	config_save();
}

static void rounded_corners_cb(lv_event_t *e) {
	(void)e;
	corners_set_enabled(lv_obj_has_state(rounded_corners_toggle, LV_STATE_CHECKED));
}

// The accent's hue spread over the backgrounds and cards. theme_set_dynamic_tint
// repaints the interface itself, including this page.
static void dynamic_tint_cb(lv_event_t *e) {
	(void)e;
	theme_set_dynamic_tint(lv_obj_has_state(tint_toggle, LV_STATE_CHECKED));
}

static void amoled_black_cb(lv_event_t *e) {
	(void)e;
	theme_set_amoled_black(lv_obj_has_state(amoled_toggle, LV_STATE_CHECKED));
}

static void theme_auto_cb(lv_event_t *e) {
	(void)e;
	theme_set_auto_schedule(lv_obj_has_state(theme_auto_toggle, LV_STATE_CHECKED));
}

static void quickpanel_art_cb(lv_event_t *e) {
	(void)e;
	quickpanel_art_card_set(lv_obj_has_state(quickpanel_art_toggle, LV_STATE_CHECKED));
}

static void text_menu_cb(lv_event_t *e) {
	(void)e;
	gridpage_set_text_menu(lv_obj_has_state(text_menu_toggle, LV_STATE_CHECKED));
}

static void smooth_animations_cb(lv_event_t *e) {
	(void)e;
	motion_set_enabled(lv_obj_has_state(smooth_animations_toggle, LV_STATE_CHECKED));
}

static void refresh_text_size_pills(void) {
	int active = fonts_text_size();
	for (int i = 0; i < FONTS_TEXT_SIZE_COUNT; i++) {
		settingsrow_pill_active(text_size_pill[i], i == active);
	}
}

// Applied at once, on every page: see fonts_set_text_size().
static void text_size_cb(lv_event_t *e) {
	if (switcher_back_drag_active()) {
		return;
	}
	int size = (int)(intptr_t)lv_event_get_user_data(e);
	if (!fonts_set_text_size(size)) {
		return;
	}
	config_set_int("ui", "text_size", size);
	config_save();
	refresh_text_size_pills();
}

static void refresh_font_family_pills(void) {
	int active = fonts_family();
	for (int i = 0; i < FONTS_FAMILY_COUNT; i++) {
		settingsrow_pill_active(font_family_pill[i], i == active);
	}
}

static void font_family_cb(lv_event_t *e) {
	if (switcher_back_drag_active()) {
		return;
	}
	int family = (int)(intptr_t)lv_event_get_user_data(e);
	if (!fonts_set_family(family)) {
		return;
	}
	config_set_int("ui", "font_family", family);
	config_save();
	refresh_font_family_pills();
}

static void refresh_font_weight_pills(void) {
	int active = fonts_weight();
	for (int i = 0; i < FONTS_WEIGHT_COUNT; i++) {
		settingsrow_pill_active(font_weight_pill[i], i == active);
	}
}

static void font_weight_cb(lv_event_t *e) {
	if (switcher_back_drag_active()) {
		return;
	}
	int weight = (int)(intptr_t)lv_event_get_user_data(e);
	if (!fonts_set_weight(weight)) {
		return;
	}
	config_set_int("ui", "font_weight", weight);
	config_save();
	refresh_font_weight_pills();
}

static void refresh_icon_theme_pills(void) {
	int active = main_menu_icon_theme();
	for (int i = 0; i < ICON_THEME_COUNT; i++) {
		settingsrow_pill_active(icon_theme_pill[i], i == active);
	}
}

static void icon_theme_cb(lv_event_t *e) {
	int theme = (int)(intptr_t)lv_event_get_user_data(e);
	main_menu_set_icon_theme(theme);
	refresh_icon_theme_pills();
}

// Paints the three choices: the active one is the filled accent button, the
// others quiet neutrals, like libadwaita's suggested-action beside a regular
// button.
static void refresh_buttons(void) {
	lv_obj_t *btns[THEME_MODE_COUNT] = {btn_dark, btn_light, btn_metro, btn_simple_dark};
	int active = theme_get_mode();

	for (int i = 0; i < THEME_MODE_COUNT; i++) {
		if (!btns[i]) {
			continue;
		}
		bool on = i == active;
		lv_obj_set_style_bg_color(btns[i], on ? theme()->accent : theme()->surface_pressed, 0);
		lv_obj_set_style_text_color(lv_obj_get_child(btns[i], 0),
									on ? lv_color_white() : theme()->text_primary, 0);
	}
}

// The active circle wears a ring in the text colour; the rest sit flat.
static void refresh_accent_buttons(void) {
	int active_accent = theme_get_accent();
	for (int i = 0; i < THEME_ACCENT_COUNT; i++) {
		if (!btn_accent[i]) {
			continue;
		}
		lv_obj_set_style_bg_color(btn_accent[i], theme_accent_preset(i), 0);
		if (i == active_accent) {
			lv_obj_set_style_border_width(btn_accent[i], 3, 0);
			lv_obj_set_style_border_color(btn_accent[i], theme()->text_primary, 0);
			lv_obj_set_style_border_opa(btn_accent[i], LV_OPA_COVER, 0);
		} else {
			lv_obj_set_style_border_width(btn_accent[i], 0, 0);
		}
	}
}

static void accent_pick_cb(lv_event_t *e) {
	int index = (int)(intptr_t)lv_event_get_user_data(e);
	theme_set_accent(index);
	refresh_accent_buttons();
}

static lv_obj_t *make_accent_circle(lv_obj_t *parent, int index) {
	lv_obj_t *btn = lv_btn_create(parent);
	lv_obj_set_size(btn, 48, 48);
	theme_set_radius(btn, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_shadow_width(btn, 0, 0);
	lv_obj_set_style_bg_color(btn, theme_accent_preset(index), 0);
	lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
	lv_obj_add_event_cb(btn, accent_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
	return btn;
}

// Paints the clock-position pills the same way: accent on the active one.
static void refresh_clock_buttons(void) {
	int active = (int)config_get_int("screen", "clock_pos", TOPBAR_CLOCK_CENTER);
	for (int i = 0; i < 4; i++) {
		if (!btn_clock[i]) {
			continue;
		}
		if (i == active) {
			lv_obj_set_style_bg_color(btn_clock[i], theme()->accent, 0);
			lv_obj_set_style_text_color(lv_obj_get_child(btn_clock[i], 0), lv_color_white(), 0);
		} else {
			lv_obj_set_style_bg_color(btn_clock[i], theme()->surface_pressed, 0);
			lv_obj_set_style_text_color(lv_obj_get_child(btn_clock[i], 0), theme()->text_primary, 0);
		}
	}
}

static void clock_pos_cb(lv_event_t *e) {
	int pos = (int)(intptr_t)lv_event_get_user_data(e);
	config_set_int("screen", "clock_pos", pos);
	config_save();
	topbar_set_clock_position(pos);
	refresh_clock_buttons();
}

static lv_obj_t *make_clock_choice(lv_obj_t *parent, const char *text, int pos) {
	lv_obj_t *btn = lv_btn_create(parent);
	lv_obj_set_size(btn, LV_SIZE_CONTENT, 64);
	lv_obj_set_style_pad_hor(btn, 14, 0);
	theme_set_radius(btn, LV_RADIUS_CIRCLE, 0); // Adwaita pill button
	lv_obj_set_style_shadow_width(btn, 0, 0);
	lv_obj_set_style_border_width(btn, 0, 0);
	lv_obj_add_event_cb(btn, clock_pos_cb, LV_EVENT_CLICKED, (void *)(intptr_t)pos);

	lv_obj_t *label = lv_label_create(btn);
	lv_label_set_text(label, tr(text));
	lv_obj_set_style_text_font(label, &font_ui_24, 0);
	lv_obj_center(label);

	return btn;
}

static void pick_cb(lv_event_t *e) {
	int mode = (int)(intptr_t)lv_event_get_user_data(e);
	theme_set_mode(mode);
	if (mode == THEME_MODE_METRO) {
		player_layout_set(PLAYER_LAYOUT_METRO); // Metro theme carries the Metro player
	}
	refresh_buttons();
}

static lv_obj_t *make_choice(lv_obj_t *parent, const char *text, int mode) {
	lv_obj_t *btn = lv_btn_create(parent);
	lv_obj_set_size(btn, LV_SIZE_CONTENT, 64);
	lv_obj_set_style_pad_hor(btn, 22, 0);
	theme_set_radius(btn, LV_RADIUS_CIRCLE, 0); // Adwaita pill button
	lv_obj_set_style_shadow_width(btn, 0, 0);
	lv_obj_set_style_border_width(btn, 0, 0);
	lv_obj_add_event_cb(btn, pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)mode);

	lv_obj_t *label = lv_label_create(btn);
	lv_label_set_text(label, tr(text));
	lv_obj_set_style_text_font(label, &font_ui_24, 0);
	lv_obj_center(label);

	return btn;
}

void appearance_init(gui_config_t *cfg) {
	lv_obj_t *container = settingsrow_page(appearance_screen, cfg, "appearance");

	// One tall card: the option's name on top, the two choices under it.
	lv_obj_t *card = lv_obj_create(container);
	lv_obj_set_width(card, lv_pct(100));
	lv_obj_set_height(card, LV_SIZE_CONTENT);
	lv_obj_add_style(card, &theme_style_card, 0);
	theme_set_radius(card, 12, 0);
	lv_obj_set_style_border_width(card, 0, 0);
	lv_obj_set_style_shadow_width(card, 0, 0);
	lv_obj_set_style_pad_all(card, 20, 0);
	lv_obj_set_style_pad_gap(card, 18, 0);
	lv_obj_set_scrollable(card, false);
	lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

	lv_obj_t *name = lv_label_create(card);
	lv_label_set_text(name, tr("appearance_theme"));
	lv_obj_add_style(name, &theme_style_text, 0);
	lv_obj_set_style_text_font(name, &font_ui_24, 0);

	lv_obj_t *row = lv_obj_create(card);
	lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(row, 0, 0);
	lv_obj_set_style_border_width(row, 0, 0);
	lv_obj_set_style_pad_all(row, 0, 0);
	lv_obj_set_style_pad_gap(row, 10, 0);
	lv_obj_set_scrollable(row, false);
	// Wrapped, not a single line: three pills of translated words do not fit
	// across 480 pixels in every language (see the clock row below).
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);

	btn_dark = make_choice(row, "appearance_dark", THEME_MODE_DARK);
	btn_light = make_choice(row, "appearance_light", THEME_MODE_LIGHT);
	// "Metro" and "SimpleDark" are proper names, passed literally: tr() returns
	// them unchanged when no language file has the key, so the shipped assets
	// need none.
	btn_metro = make_choice(row, "Metro", THEME_MODE_METRO);
	btn_simple_dark = make_choice(row, "SimpleDark", THEME_MODE_SIMPLE_DARK);

	// Automatic light/dark by local time, keeping Dark or Light as the base
	// choice; Metro ignores it.
	settingsrow_toggle(container, "appearance_theme_schedule", &theme_auto_toggle, theme_auto_cb);
	if (theme_auto_schedule()) {
		lv_obj_add_state(theme_auto_toggle, LV_STATE_CHECKED);
	}
	lv_obj_t *theme_auto_note = lv_label_create(container);
	lv_label_set_long_mode(theme_auto_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(theme_auto_note, lv_pct(100));
	lv_obj_add_style(theme_auto_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(theme_auto_note, &font_ui_22, 0);
	lv_label_set_text(theme_auto_note, tr("appearance_theme_schedule_note"));

	// A second card: where the clock sits in the status bar.
	lv_obj_t *clock_card = lv_obj_create(container);
	lv_obj_set_width(clock_card, lv_pct(100));
	lv_obj_set_height(clock_card, LV_SIZE_CONTENT);
	lv_obj_add_style(clock_card, &theme_style_card, 0);
	theme_set_radius(clock_card, 12, 0);
	lv_obj_set_style_border_width(clock_card, 0, 0);
	lv_obj_set_style_shadow_width(clock_card, 0, 0);
	lv_obj_set_style_pad_all(clock_card, 20, 0);
	lv_obj_set_style_pad_gap(clock_card, 18, 0);
	lv_obj_set_scrollable(clock_card, false);
	lv_obj_set_event_bubble(clock_card, true);
	lv_obj_set_flex_flow(clock_card, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(clock_card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

	lv_obj_t *clock_name = lv_label_create(clock_card);
	lv_label_set_text(clock_name, tr("appearance_clock_position"));
	lv_obj_add_style(clock_name, &theme_style_text, 0);
	lv_obj_set_style_text_font(clock_name, &font_ui_24, 0);

	lv_obj_t *clock_row = lv_obj_create(clock_card);
	lv_obj_set_size(clock_row, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(clock_row, 0, 0);
	lv_obj_set_style_border_width(clock_row, 0, 0);
	lv_obj_set_style_pad_all(clock_row, 0, 0);
	lv_obj_set_style_pad_gap(clock_row, 10, 0);
	lv_obj_set_scrollable(clock_row, false);
	// Wrapped, not a single line: four pills of translated words do not fit
	// across 480 pixels in every language, and one that does not fit is drawn
	// off the card rather than shrunk.
	lv_obj_set_flex_flow(clock_row, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(clock_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);

	btn_clock[TOPBAR_CLOCK_LEFT] = make_clock_choice(clock_row, "left", TOPBAR_CLOCK_LEFT);
	btn_clock[TOPBAR_CLOCK_CENTER] = make_clock_choice(clock_row, "centre", TOPBAR_CLOCK_CENTER);
	btn_clock[TOPBAR_CLOCK_RIGHT] = make_clock_choice(clock_row, "right", TOPBAR_CLOCK_RIGHT);
	btn_clock[TOPBAR_CLOCK_HIDDEN] = make_clock_choice(clock_row, "hide", TOPBAR_CLOCK_HIDDEN);

	// A third card: the accent colour, as a row of coloured circles.
	lv_obj_t *accent_card = lv_obj_create(container);
	lv_obj_set_width(accent_card, lv_pct(100));
	lv_obj_set_height(accent_card, LV_SIZE_CONTENT);
	lv_obj_add_style(accent_card, &theme_style_card, 0);
	theme_set_radius(accent_card, 12, 0);
	lv_obj_set_style_border_width(accent_card, 0, 0);
	lv_obj_set_style_shadow_width(accent_card, 0, 0);
	lv_obj_set_style_pad_all(accent_card, 20, 0);
	lv_obj_set_style_pad_gap(accent_card, 18, 0);
	lv_obj_set_scrollable(accent_card, false);
	lv_obj_set_event_bubble(accent_card, true);
	lv_obj_set_flex_flow(accent_card, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(accent_card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

	lv_obj_t *accent_name = lv_label_create(accent_card);
	lv_label_set_text(accent_name, tr("appearance_accent_colour"));
	lv_obj_add_style(accent_name, &theme_style_text, 0);
	lv_obj_set_style_text_font(accent_name, &font_ui_24, 0);

	lv_obj_t *accent_row = lv_obj_create(accent_card);
	lv_obj_set_size(accent_row, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(accent_row, 0, 0);
	lv_obj_set_style_border_width(accent_row, 0, 0);
	lv_obj_set_style_pad_all(accent_row, 0, 0);
	lv_obj_set_style_pad_gap(accent_row, 14, 0);
	lv_obj_set_scrollable(accent_row, false);
	lv_obj_set_flex_flow(accent_row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(accent_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

	for (int i = 0; i < THEME_ACCENT_COUNT; i++) {
		btn_accent[i] = make_accent_circle(accent_row, i);
	}

	// Straight under the accent, because it is what the tint is made from: the
	// same hue carried across the backgrounds, the cards and the status bar.
	settingsrow_toggle(container, "appearance_dynamic_tint", &tint_toggle, dynamic_tint_cb);
	if (theme_dynamic_tint()) {
		lv_obj_add_state(tint_toggle, LV_STATE_CHECKED);
	}

	lv_obj_t *tint_note = lv_label_create(container);
	lv_label_set_long_mode(tint_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(tint_note, lv_pct(100));
	lv_obj_add_style(tint_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(tint_note, &font_ui_22, 0);
	lv_label_set_text(tint_note, tr("appearance_dynamic_tint_note"));

	// Pure black page background on the dark themes, for AMOLED panels.
	settingsrow_toggle(container, "appearance_amoled_black", &amoled_toggle, amoled_black_cb);
	if (theme_amoled_black()) {
		lv_obj_add_state(amoled_toggle, LV_STATE_CHECKED);
	}
	lv_obj_t *amoled_note = lv_label_create(container);
	lv_label_set_long_mode(amoled_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(amoled_note, lv_pct(100));
	lv_obj_add_style(amoled_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(amoled_note, &font_ui_22, 0);
	lv_label_set_text(amoled_note, tr("appearance_amoled_black_note"));

	// The control centre's now-playing card, optionally filled with the sleeve:
	// blurred luminance-toned gradient on the left, original art on the right,
	// larger text with local black/white contrast.
	settingsrow_toggle(container, "appearance_quickpanel_art", &quickpanel_art_toggle, quickpanel_art_cb);
	if (quickpanel_art_card_enabled()) {
		lv_obj_add_state(quickpanel_art_toggle, LV_STATE_CHECKED);
	}
	lv_obj_t *quickpanel_art_note = lv_label_create(container);
	lv_label_set_long_mode(quickpanel_art_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(quickpanel_art_note, lv_pct(100));
	lv_obj_add_style(quickpanel_art_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(quickpanel_art_note, &font_ui_22, 0);
	lv_label_set_text(quickpanel_art_note, tr("appearance_quickpanel_art_note"));

	// The picture shown while the player boots, which follows the theme and
	// the accent unless one of the user's own is chosen.
	settingsrow_add(container, "bootlogo", NULL, switch_screen_cb, bootlogopage_screen);

	// How big the small text on every page is: the secondary lines, notes,
	// clocks and counters. See fonts.c for which sizes grow and by how much.
	lv_obj_t *text_size_pills;
	settingsrow_pills(container, "appearance_text_size", &text_size_pills);
	text_size_pill[FONTS_TEXT_SMALL] =
		settingsrow_pill(text_size_pills, "appearance_text_small", FONTS_TEXT_SMALL, text_size_cb);
	text_size_pill[FONTS_TEXT_NORMAL] =
		settingsrow_pill(text_size_pills, "appearance_text_normal", FONTS_TEXT_NORMAL, text_size_cb);
	text_size_pill[FONTS_TEXT_LARGE] =
		settingsrow_pill(text_size_pills, "appearance_text_large", FONTS_TEXT_LARGE, text_size_cb);

	// The interface typeface. Default is the shipped MiSans faces; Inter,
	// Roboto, Roboto Condensed, IBM Plex Sans and IBM Plex Sans Condensed are
	// bundled open-licence families; Segoe uses optional user-provided files
	// and falls back to default when absent.
	lv_obj_t *font_pills;
	settingsrow_pills(container, "appearance_font_family", &font_pills);
	font_family_pill[FONTS_FAMILY_DEFAULT] =
		settingsrow_pill(font_pills, "appearance_font_default", FONTS_FAMILY_DEFAULT, font_family_cb);
	font_family_pill[FONTS_FAMILY_INTER] =
		settingsrow_pill(font_pills, "appearance_font_inter", FONTS_FAMILY_INTER, font_family_cb);
	font_family_pill[FONTS_FAMILY_ROBOTO] =
		settingsrow_pill(font_pills, "appearance_font_roboto", FONTS_FAMILY_ROBOTO, font_family_cb);
	font_family_pill[FONTS_FAMILY_ROBOTO_CONDENSED] =
		settingsrow_pill(font_pills, "appearance_font_roboto_condensed", FONTS_FAMILY_ROBOTO_CONDENSED,
						 font_family_cb);
	font_family_pill[FONTS_FAMILY_IBM_PLEX_SANS] =
		settingsrow_pill(font_pills, "appearance_font_ibm_plex_sans", FONTS_FAMILY_IBM_PLEX_SANS, font_family_cb);
	font_family_pill[FONTS_FAMILY_IBM_PLEX_SANS_CONDENSED] =
		settingsrow_pill(font_pills, "appearance_font_ibm_plex_sans_condensed", FONTS_FAMILY_IBM_PLEX_SANS_CONDENSED,
						 font_family_cb);
	font_family_pill[FONTS_FAMILY_SEGOE] =
		settingsrow_pill(font_pills, "appearance_font_segoe", FONTS_FAMILY_SEGOE, font_family_cb);

	// Regular, Medium, SemiBold or Bold weight for the whole interface, where
	// the family has the weight file; the fallback map in fonts.h applies
	// when it does not.
	lv_obj_t *font_weight_pills;
	settingsrow_pills(container, "appearance_font_weight", &font_weight_pills);
	font_weight_pill[FONTS_WEIGHT_REGULAR] =
		settingsrow_pill(font_weight_pills, "appearance_font_regular", FONTS_WEIGHT_REGULAR, font_weight_cb);
	font_weight_pill[FONTS_WEIGHT_MEDIUM] =
		settingsrow_pill(font_weight_pills, "appearance_font_medium", FONTS_WEIGHT_MEDIUM, font_weight_cb);
	font_weight_pill[FONTS_WEIGHT_SEMIBOLD] =
		settingsrow_pill(font_weight_pills, "appearance_font_semibold", FONTS_WEIGHT_SEMIBOLD, font_weight_cb);
	font_weight_pill[FONTS_WEIGHT_BOLD] =
		settingsrow_pill(font_weight_pills, "appearance_font_bold", FONTS_WEIGHT_BOLD, font_weight_cb);

	// Main menu artwork: multicolour original PNGs or the Metro glyphs.
	lv_obj_t *icon_pills;
	settingsrow_pills(container, "appearance_icon_theme", &icon_pills);
	icon_theme_pill[ICON_THEME_ORIGINAL] =
		settingsrow_pill(icon_pills, "appearance_icon_original", ICON_THEME_ORIGINAL, icon_theme_cb);
	icon_theme_pill[ICON_THEME_METRO] =
		settingsrow_pill(icon_pills, "appearance_icon_metro", ICON_THEME_METRO, icon_theme_cb);

	// Tiled pages as lines of text rather than tiles.
	settingsrow_toggle(container, "appearance_menu_text_mode", &text_menu_toggle, text_menu_cb);
	if (gridpage_text_menu()) {
		lv_obj_add_state(text_menu_toggle, LV_STATE_CHECKED);
	}
	lv_obj_t *text_menu_note = lv_label_create(container);
	lv_label_set_long_mode(text_menu_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(text_menu_note, lv_pct(100));
	lv_obj_add_style(text_menu_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(text_menu_note, &font_ui_22, 0);
	lv_label_set_text(text_menu_note, tr("appearance_menu_text_mode_note"));

	// Page transitions when moving between pages.
	settingsrow_toggle(container, "appearance_smooth_animations", &smooth_animations_toggle, smooth_animations_cb);
	if (motion_enabled()) {
		lv_obj_add_state(smooth_animations_toggle, LV_STATE_CHECKED);
	}
	lv_obj_t *smooth_animations_note = lv_label_create(container);
	lv_label_set_long_mode(smooth_animations_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(smooth_animations_note, lv_pct(100));
	lv_obj_add_style(smooth_animations_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(smooth_animations_note, &font_ui_22, 0);
	lv_label_set_text(smooth_animations_note, tr("appearance_smooth_animations_note"));

	// A fifth card, and a plain switch: whether the status
	// bar prints the charge as a number as well as drawing it.
	settingsrow_toggle(container, "appearance_battery_percentage", &battery_percent_toggle, battery_percent_cb);
	if (config_get_int("screen", "battery_percent", 1) != 0) {
		lv_obj_add_state(battery_percent_toggle, LV_STATE_CHECKED);
	}

	// The bar up in the player too, where it otherwise steps aside for the
	// artwork.
	settingsrow_toggle(container, "appearance_statusbar_always", &statusbar_always_toggle, statusbar_always_cb);
	if (player_statusbar_always()) {
		lv_obj_add_state(statusbar_always_toggle, LV_STATE_CHECKED);
	}
	lv_obj_t *statusbar_note = lv_label_create(container);
	lv_label_set_long_mode(statusbar_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(statusbar_note, lv_pct(100));
	lv_obj_add_style(statusbar_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(statusbar_note, &font_ui_22, 0);
	lv_label_set_text(statusbar_note, tr("appearance_statusbar_always_note"));

	// Rounds off the four corners of the screen, over every page and overlay.
	settingsrow_toggle(container, "appearance_rounded_corners", &rounded_corners_toggle, rounded_corners_cb);
	if (corners_enabled()) {
		lv_obj_add_state(rounded_corners_toggle, LV_STATE_CHECKED);
	}

	refresh_buttons();
	refresh_clock_buttons();
	refresh_accent_buttons();
	refresh_text_size_pills();
	refresh_font_family_pills();
	refresh_font_weight_pills();
	refresh_icon_theme_pills();
	theme_register_refresh(refresh_buttons);
	theme_register_refresh(refresh_text_size_pills);
	theme_register_refresh(refresh_font_family_pills);
	theme_register_refresh(refresh_font_weight_pills);
	theme_register_refresh(refresh_icon_theme_pills);
	theme_register_refresh(refresh_clock_buttons);
	theme_register_refresh(refresh_accent_buttons);
}
