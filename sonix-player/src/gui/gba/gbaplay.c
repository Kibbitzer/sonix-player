#include "gbaplay.h"

// LVGL 9.2 made lv_timer_t opaque. There is a lv_timer_set_period() but no
// getter, and both places here have to read the period before changing it.
#include "lvgl/src/misc/lv_timer_private.h"

#include <stdio.h>
#include <string.h>

#include "lvgl/lvgl.h"

#include "src/gba/gbacore.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/gearboy/gearboysettings.h"
#include "src/gui/shell/gui.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/powermenu.h"
#include "src/gui/shell/quickpanel.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/gui/shell/topbar.h"
#include "src/gui/shell/volume_overlay.h"
#include "src/system/core/config.h"
#include "src/system/core/lang.h"
#include "src/system/device/power.h"
#include "src/system/gba/gba.h"
#include "src/system/gearboy/gbinput.h"

lv_obj_t *gbaplay_screen;

// ---------------------------------------------------------------------------
// the layout
// ---------------------------------------------------------------------------
//
// Portrait: the panel is 480 wide, 720 (R3 Pro II) or 800 (R1) tall,
// one layout for both -- picture at the top, controls anchored to the
// bottom edge, so the R1's extra rows are spare between them.
// Landscape (display rotation 270 or 90, see main.c): the logical screen is
// 800x480 (R1) or 720x480 (R3 Pro II). The picture is the native
// 480x320 framebuffer at its real size, centred across the top
// (y = 0) -- LVGL centres a smaller image inside its object, so the
// object must be the real size, not a stretched 720x480. The freed
// strips below and beside it carry the controls: D-pad bottom-left,
// A/B bottom-right, L/R (smaller) in the top side strips, Select/
// Start bottom centre, menu zone in the middle of the picture.
// layout_compute() turns the current logical resolution into the
// rectangles below; build_children() draws them and build_zones()
// reads the same ones, so drawing and touch cannot drift apart.

#define GAME_W GBA_SCREEN_W // 480, the framebuffer (image source)
#define GAME_H GBA_SCREEN_H // 320

// Select/Start pills (width differs in landscape, see layout_compute).
#define PILL_W 150
#define PILL_H 52
#define PILL_GAP 40

#define LR_W 150
#define LR_H 44
// Landscape L/R: smaller, so each pill fits the side strip beside the
// centred 480-wide picture (120 px on the narrowest panel, 720 wide)
// without overlapping it.
#define LR_W_LAND 100
#define LR_H_LAND 36

// The D-pad: a square split into nine cells, corners giving two
// directions at once (as in gearboyplay.c).
#define DPAD_SIZE 220
#define DPAD_CELL (DPAD_SIZE / 3)

#define BTN_SIZE 110

// The in-game menu zone: the middle of the picture, where no hand rests
// while playing (as in gearboyplay.c).
#define MENU_W 160
#define MENU_H 120

// How long the menu stays deaf after opening (see gearboyplay.c).
#define MENU_DEAF_MS 350

#define POLL_MS 16
#define GAME_REFRESH_MS 16

static uint32_t saved_refresh_ms;

static void refresh_period_set(uint32_t ms) {
	lv_display_t *disp = lv_display_get_default();
	lv_timer_t *timer = disp ? lv_display_get_refr_timer(disp) : NULL;
	if (!timer) {
		return;
	}
	if (!saved_refresh_ms) {
		saved_refresh_ms = timer->period;
	}
	lv_timer_set_period(timer, ms);
}

static void refresh_period_restore(void) {
	lv_display_t *disp = lv_display_get_default();
	lv_timer_t *timer = disp ? lv_display_get_refr_timer(disp) : NULL;
	if (!timer || !saved_refresh_ms) {
		return;
	}
	lv_timer_set_period(timer, saved_refresh_ms);
	saved_refresh_ms = 0;
}

// The layout rectangles, computed by layout_compute() from the
// logical resolution. Portrait derivations (bottom-anchored):
// pill_y = panel_h - 76, b_y = pill_y - 126, a_y = b_y - 142,
// dpad_y0 = b_y - 126. Landscape derivations are in layout_compute().
static int panel_w;
static int panel_h;
static int game_x, game_y, game_w, game_h; // the picture object
static int pill_y, pill_x0, pill_w;
static int b_y, b_x;
static int a_y, a_x;
static int dpad_x, dpad_y0;
static int lr_y, l_x, r_x, lr_w, lr_h;
static int menu_x, menu_y;

// Preference ([screen] gba_orientation via gba_orientation_get(),
// default portrait) and the mode actually on screen. They differ
// while a system overlay has forced portrait behind it.
static gba_orientation_t orient_pref;
static bool land_on;

// True while the shared emulator settings page was entered FROM THE
// GAME (see gearboyplay.c): unloading must not stop the emulator,
// and coming back rereads the orientation and resumes.
static bool visiting_settings;

typedef enum { VEIL_STARTING, VEIL_FAILED, VEIL_GONE } veil_state_t;
static veil_state_t veil_state;

// The logical resolution layout_compute() derives from, read once.
static void logical_size(int *w, int *h) {
	lv_display_t *disp = lv_display_get_default();
	*w = disp ? (int)lv_display_get_horizontal_resolution(disp) : GAME_W;
	*h = disp ? (int)lv_display_get_vertical_resolution(disp) : panel_h;
}

static void layout_compute(void) {
	logical_size(&panel_w, &panel_h);

	if (land_on) {
		// Native-size picture across the top (y = 0): LVGL centres
		// the 480x320 image inside its object, so a 720x480 object
		// would leave the real picture at y = 80. Object == image
		// here, unstretched; the strips below/beside it are free.
		game_w = GAME_W;
		game_h = GAME_H;
		game_x = (panel_w - game_w) / 2;
		game_y = 0;
		dpad_x = 16;
		dpad_y0 = panel_h - 16 - DPAD_SIZE;
		a_x = panel_w - 16 - BTN_SIZE;
		a_y = panel_h - 16 - BTN_SIZE - 142;
		b_x = panel_w - 16 - BTN_SIZE - 52;
		b_y = panel_h - 16 - BTN_SIZE;
		lr_w = LR_W_LAND;
		lr_h = LR_H_LAND;
		l_x = 16;
		r_x = panel_w - 16 - lr_w;
		lr_y = 16;
		pill_w = 120;
		// +16: clear the D-pad's right edge (16 + 220) on the
		// narrowest panel, where centred pills would start at 220
		// and lose their first 16 px to the D-pad zones.
		pill_x0 = panel_w / 2 - pill_w - PILL_GAP / 2 + 16;
		pill_y = panel_h - 16 - PILL_H;
		menu_x = game_x + (game_w - MENU_W) / 2;
		menu_y = game_y + (game_h - MENU_H) / 2;
	} else {
		game_w = GAME_W;
		game_h = GAME_H;
		game_x = 0;
		game_y = 0;
		pill_y = panel_h - 76;
		pill_w = PILL_W;
		pill_x0 = (GAME_W - 2 * PILL_W - PILL_GAP) / 2;
		b_y = pill_y - 126;
		a_y = b_y - 142;
		dpad_y0 = b_y - 126;
		dpad_x = 20;
		b_x = 300;
		a_x = 352;
		lr_w = LR_W;
		lr_h = LR_H;
		l_x = 16;
		r_x = GAME_W - 16 - lr_w;
		lr_y = GAME_H + 8;
		menu_x = (GAME_W - MENU_W) / 2;
		menu_y = (GAME_H - MENU_H) / 2;
	}
}

static lv_obj_t *game_image;
static lv_obj_t *pause_veil;
static lv_obj_t *veil_label;
static lv_obj_t *controls_bg;
static lv_timer_t *poll_timer;
static lv_image_dsc_t game_dsc;
static uint32_t last_frame;

static lv_obj_t *menu_layer;
static uint32_t menu_opened_ms;
// True only when this page paused the game for a system overlay
// (control centre, power menu, modal). The single owner of that pause:
// whoever paused resumes, and a menu pause is never released here.
static bool overlay_paused;
static lv_obj_t *badge;
static lv_obj_t *badge_icon;
static lv_timer_t *badge_timer;
static bool waiting_for_state;
static uint16_t fallback_keys;

static char pending_rom[512];
static char pending_title[GBA_TITLE_MAX];

static void menu_open(void);
static void menu_close_and_resume(void);

// ---------------------------------------------------------------------------
// the touch zones, the same geometry as the drawing
// ---------------------------------------------------------------------------
// Fifteen zones: 8 D-pad cells + A/B/L/R + Select/Start + menu. That is
// the reader's cap (MAX_ZONES 16 in gbinput.c) with one to spare.

static const uint16_t DPAD_KEYS[3][3] = {
	{GBA_KEY_UP | GBA_KEY_LEFT, GBA_KEY_UP, GBA_KEY_UP | GBA_KEY_RIGHT},
	{GBA_KEY_LEFT, 0, GBA_KEY_RIGHT},
	{GBA_KEY_DOWN | GBA_KEY_LEFT, GBA_KEY_DOWN, GBA_KEY_DOWN | GBA_KEY_RIGHT},
};

static int build_zones(gbinput_zone_t *out, int max) {
	int n = 0;
	for (int row = 0; row < 3; row++) {
		for (int col = 0; col < 3; col++) {
			if (!DPAD_KEYS[row][col] || n >= max) {
				continue;
			}
			out[n].x = dpad_x + col * DPAD_CELL;
			out[n].y = dpad_y0 + row * DPAD_CELL;
			out[n].w = DPAD_CELL;
			out[n].h = DPAD_CELL;
			out[n].keys = DPAD_KEYS[row][col];
			n++;
		}
	}

	if (n < max) {
		out[n++] = (gbinput_zone_t){b_x, b_y, BTN_SIZE, BTN_SIZE, GBA_KEY_B};
	}
	if (n < max) {
		out[n++] = (gbinput_zone_t){a_x, a_y, BTN_SIZE, BTN_SIZE, GBA_KEY_A};
	}
	if (n < max) {
		out[n++] = (gbinput_zone_t){menu_x, menu_y, MENU_W, MENU_H, GBINPUT_KEY_MENU};
	}
	if (n < max) {
		out[n++] = (gbinput_zone_t){l_x, lr_y, lr_w, lr_h, GBA_KEY_L};
	}
	if (n < max) {
		out[n++] = (gbinput_zone_t){r_x, lr_y, lr_w, lr_h, GBA_KEY_R};
	}
	if (n < max) {
		out[n++] = (gbinput_zone_t){pill_x0, pill_y, pill_w, PILL_H, GBA_KEY_SELECT};
	}
	if (n < max) {
		out[n++] = (gbinput_zone_t){pill_x0 + pill_w + PILL_GAP, pill_y, pill_w, PILL_H, GBA_KEY_START};
	}

	return n;
}

static void menu_on_gui_thread(void *unused) {
	(void)unused;
	menu_open();
}

static void menu_requested(void) { gui_post(menu_on_gui_thread, NULL); }

static void grab_glass(void) {
	gbinput_zone_t zones[16];
	int n = build_zones(zones, 16);
	if (!gbinput_start_with_keys(zones, n, menu_requested, gba_set_keys)) {
		fprintf(stderr, "gbaplay: single-finger controls (multitouch not available)\n");
	}
}

// ---------------------------------------------------------------------------
// the one-finger fallback (simulator, or no evdev node taken)
// ---------------------------------------------------------------------------

static void fallback_apply(void) {
	if (!gbinput_active()) {
		gba_set_keys(fallback_keys);
	}
}

static void key_event_cb(lv_event_t *e) {
	uint16_t bit = (uint16_t)(uintptr_t)lv_event_get_user_data(e);
	lv_event_code_t code = lv_event_get_code(e);

	if (code == LV_EVENT_PRESSED) {
		fallback_keys |= bit;
	} else {
		fallback_keys &= (uint16_t)~bit;
	}
	fallback_apply();
}

static lv_obj_t *pressable(lv_obj_t *parent, int x, int y, int w, int h, uint16_t keys) {
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_remove_style_all(o);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_size(o, w, h);
	lv_obj_set_clickable(o, true);
	lv_obj_set_scrollable(o, false);
	lv_obj_add_event_cb(o, key_event_cb, LV_EVENT_PRESSED, (void *)(uintptr_t)keys);
	lv_obj_add_event_cb(o, key_event_cb, LV_EVENT_RELEASED, (void *)(uintptr_t)keys);
	lv_obj_add_event_cb(o, key_event_cb, LV_EVENT_PRESS_LOST, (void *)(uintptr_t)keys);
	return o;
}

// ---------------------------------------------------------------------------
// the drawing
// ---------------------------------------------------------------------------

static void build_dpad(lv_obj_t *parent, int x0, int y0, lv_opa_t opa) {
	lv_color_t body = lv_color_make(58, 58, 62);
	int cx = x0 + DPAD_SIZE / 2;
	int cy = y0 + DPAD_SIZE / 2;

	lv_obj_t *v = lv_obj_create(parent);
	lv_obj_remove_style_all(v);
	lv_obj_set_size(v, DPAD_CELL, DPAD_SIZE);
	lv_obj_set_pos(v, cx - DPAD_CELL / 2, y0);
	lv_obj_set_style_bg_color(v, body, 0);
	lv_obj_set_style_bg_opa(v, opa, 0);
	theme_set_radius(v, 16, 0);

	lv_obj_t *h = lv_obj_create(parent);
	lv_obj_remove_style_all(h);
	lv_obj_set_size(h, DPAD_SIZE, DPAD_CELL);
	lv_obj_set_pos(h, x0, cy - DPAD_CELL / 2);
	lv_obj_set_style_bg_color(h, body, 0);
	lv_obj_set_style_bg_opa(h, opa, 0);
	theme_set_radius(h, 16, 0);

	const int hub = 38;
	lv_obj_t *dot = lv_obj_create(parent);
	lv_obj_remove_style_all(dot);
	lv_obj_set_size(dot, hub, hub);
	lv_obj_set_pos(dot, cx - hub / 2, cy - hub / 2);
	lv_obj_set_style_bg_color(dot, lv_color_make(38, 38, 42), 0);
	lv_obj_set_style_bg_opa(dot, opa, 0);
	theme_set_radius(dot, LV_RADIUS_CIRCLE, 0);
}

static void build_button(lv_obj_t *parent, int x, int y, const char *label, uint16_t key, lv_opa_t opa) {
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, BTN_SIZE, BTN_SIZE);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_style_bg_color(o, lv_color_make(150, 32, 74), 0);
	lv_obj_set_style_bg_opa(o, opa, 0);
	theme_set_radius(o, LV_RADIUS_CIRCLE, 0);

	lv_obj_t *text = lv_label_create(o);
	lv_label_set_text(text, label);
	lv_obj_set_style_text_font(text, &font_ui_36_bold, 0);
	lv_obj_set_style_text_color(text, lv_color_white(), 0);
	lv_obj_center(text);

	pressable(parent, x, y, BTN_SIZE, BTN_SIZE, key);
}

static void build_pill(lv_obj_t *parent, int x, int y, int w, int h, const char *label, uint16_t key,
					   lv_opa_t opa) {
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, w, h);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_style_bg_color(o, lv_color_make(58, 58, 62), 0);
	lv_obj_set_style_bg_opa(o, opa, 0);
	theme_set_radius(o, LV_RADIUS_CIRCLE, 0);

	lv_obj_t *text = lv_label_create(o);
	lv_label_set_text(text, label);
	lv_obj_set_style_text_font(text, &font_ui_18, 0);
	lv_obj_set_style_text_color(text, lv_color_make(190, 190, 195), 0);
	lv_obj_center(text);

	pressable(parent, x, y, w, h, key);
}

// ---------------------------------------------------------------------------
// the in-game menu: resume, save state, load state, quit. Paused while
// open; closing it however it happens MUST resume (see gearboyplay.c).
// ---------------------------------------------------------------------------

static bool menu_still_deaf(void) { return (lv_tick_get() - menu_opened_ms) < MENU_DEAF_MS; }

// System sheets that can cover the game while it runs: the control
// centre, the power menu (long-press power) and the modal notice. The
// volume overlay is not one: it is a brief level readout, and changing
// the level mid-game is the point of it (volume_overlay.c).
static bool overlay_open(void) {
	return quickpanel_is_open() || powermenu_is_open() || gui_modal_visible();
}

static bool menu_is_open(void) {
	return menu_layer && !lv_obj_is_hidden(menu_layer);
}

// Landscape is wanted while the preference is on and no system
// overlay (quickpanel, power menu, modal -- fixed portrait sheets)
// is up. The in-game menu does NOT force portrait: it rebuilds in
// whatever mode is on. Leaving the page always restores portrait.
static bool land_wanted(void) {
	return orient_pref != GBA_ORIENT_PORTRAIT && !menu_is_open() && !overlay_open();
}

// The persisted 180 preference, as a rotation mode for portrait.
static lv_display_rotation_t portrait_mode(void) {
	return config_get_int("screen", "rotate_180", 0) && display_rotation_supported() ? LV_DISPLAY_ROTATION_180
																						 : LV_DISPLAY_ROTATION_0;
}

static void build_children(void);

// Switches portrait <-> landscape: pause and glass off around the
// rebuild (the caller re-grabs and resumes where it always did; a
// pause this swap did not cause is kept), turn the display, throw
// the children away and build the new layout. badge_timer dies with
// its badge, before the clean. No key -- fallback, zones or physical
// shoulders -- survives the swap.
static void apply_mode(bool land) {
	// A 270 -> 90 flip with no portrait between (orientation edited
	// while landscape was up) must rebuild too, not just arm.
	lv_display_rotation_t want_rot = land ? (orient_pref == GBA_ORIENT_LAND90 ? LV_DISPLAY_ROTATION_90
																				 : LV_DISPLAY_ROTATION_270)
										   : portrait_mode();
	if (land == land_on && display_get_rotation_mode() == want_rot) {
		gba_set_shader_portrait(!land_on);
		gba_set_keys_armed(land_on && !menu_is_open() && !overlay_open());
		return;
	}

	bool was_paused = gba_paused();
	gbinput_stop();
	fallback_keys = 0;
	gba_set_keys_armed(false);
	gba_set_phys_keys(0);
	gba_set_keys(0);
	gba_set_paused(true);

	land_on = land;
	display_set_rotation_mode(want_rot);
	gba_set_shader_portrait(!land);

	if (badge_timer) {
		lv_timer_delete(badge_timer);
		badge_timer = NULL;
	}
	lv_obj_clean(gbaplay_screen);
	badge = NULL;
	badge_icon = NULL;
	menu_layer = NULL;
	game_image = NULL;
	pause_veil = NULL;
	veil_label = NULL;
	controls_bg = NULL;
	veil_state = VEIL_STARTING;

	layout_compute();
	build_children();

	if (!was_paused) {
		gba_set_paused(false);
	}
	gba_set_keys_armed(land_on && !menu_is_open() && !overlay_open());

	printf("gbaplay: %s mode\n", land ? "landscape" : "portrait");
}

static void menu_open(void) {
	if (!menu_layer || !lv_obj_is_hidden(menu_layer)) {
		return;
	}
	overlay_paused = false; // the menu owns the pause from here on
	gba_set_keys_armed(false);
	gba_set_paused(true);
	gbinput_stop();
	fallback_keys = 0;

	menu_opened_ms = lv_tick_get();
	lv_obj_set_hidden(menu_layer, false);
	lv_obj_move_foreground(menu_layer);
}

static void menu_close_and_resume(void) {
	if (!menu_layer) {
		return;
	}
	lv_obj_set_hidden(menu_layer, true);
	if (overlay_open()) {
		// A system sheet is up: stay paused, the overlay poll owns
		// the resume and hands the glass back when it closes.
		overlay_paused = true;
		return;
	}
	apply_mode(land_wanted());
	grab_glass();
	gba_set_paused(false);
}

#define BADGE_SHOWN_MS 1400

static void badge_hide_cb(lv_timer_t *timer) {
	(void)timer;
	if (badge) {
		lv_obj_set_hidden(badge, true);
	}
	lv_timer_pause(badge_timer);
}

static void badge_show(const lv_image_dsc_t *icon) {
	if (!badge) {
		return;
	}
	lv_obj_set_style_bg_color(badge, theme()->screen_bg, 0);
	lv_image_set_src(badge_icon, icon);
	lv_obj_set_style_image_recolor(badge_icon, theme()->text_primary, 0);
	lv_obj_set_style_image_recolor_opa(badge_icon, LV_OPA_COVER, 0);

	lv_obj_set_hidden(badge, false);
	lv_obj_move_foreground(badge);

	lv_timer_reset(badge_timer);
	lv_timer_resume(badge_timer);
}

static void menu_dismiss_cb(lv_event_t *e) {
	(void)e;
	if (menu_still_deaf()) {
		return;
	}
	menu_close_and_resume();
}

static void menu_savestate_cb(lv_event_t *e) {
	(void)e;
	if (menu_still_deaf()) {
		return;
	}
	lv_obj_set_hidden(menu_layer, true);
	waiting_for_state = true;
	gba_request_savestate();
}

static void menu_loadstate_cb(lv_event_t *e) {
	(void)e;
	if (menu_still_deaf()) {
		return;
	}
	lv_obj_set_hidden(menu_layer, true);
	waiting_for_state = true;
	gba_request_loadstate();
}

static void menu_exit_cb(lv_event_t *e) {
	(void)e;
	if (menu_still_deaf()) {
		return;
	}
	lv_obj_set_hidden(menu_layer, true);
	back_btn_cb(NULL);
}

// The shared emulator settings page, in its GBA guise (shader +
// orientation; the GB-only cards hide there). The game stays PAUSED
// and alive: visiting_settings keeps screen_unloaded from stopping
// it, and returning resumes where it was (see gearboyplay.c).
static void menu_settings_cb(lv_event_t *e) {
	(void)e;
	if (menu_still_deaf()) {
		return;
	}
	lv_obj_set_hidden(menu_layer, true);
	gearboysettings_set_for_gba(true);
	visiting_settings = true;
	switch_screen(gearboysettings_screen);
}

static lv_obj_t *menu_row(lv_obj_t *parent, const char *text, lv_event_cb_t cb) {
	lv_obj_t *row = lv_btn_create(parent);
	lv_obj_set_size(row, lv_pct(100), 76);
	lv_obj_add_style(row, &theme_style_card, 0);
	lv_obj_add_style(row, &theme_style_card_pressed, LV_STATE_PRESSED);
	theme_set_radius(row, 12, 0);
	lv_obj_set_style_border_width(row, 0, 0);
	lv_obj_set_style_shadow_width(row, 0, 0);
	lv_obj_set_style_pad_hor(row, 20, 0);
	lv_obj_set_scrollable(row, false);
	lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, NULL);

	lv_obj_t *label = lv_label_create(row);
	lv_label_set_text(label, tr(text));
	lv_obj_add_style(label, &theme_style_text, 0);
	lv_obj_set_style_text_font(label, &font_ui_24, 0);
	lv_obj_center(label);

	return row;
}

static void build_menu(void) {
	menu_layer = lv_obj_create(gbaplay_screen);
	lv_obj_remove_style_all(menu_layer);
	lv_obj_set_size(menu_layer, panel_w, panel_h);
	lv_obj_set_pos(menu_layer, 0, 0);
	lv_obj_set_style_bg_color(menu_layer, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(menu_layer, LV_OPA_60, 0);
	lv_obj_set_clickable(menu_layer, true);
	lv_obj_set_scrollable(menu_layer, false);
	lv_obj_set_hidden(menu_layer, true);
	lv_obj_add_event_cb(menu_layer, menu_dismiss_cb, LV_EVENT_CLICKED, NULL);

	lv_obj_t *card = lv_obj_create(menu_layer);
	lv_obj_set_size(card, 360, LV_SIZE_CONTENT);
	lv_obj_center(card);
	lv_obj_add_style(card, &theme_style_screen, 0);
	lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
	theme_set_radius(card, 18, 0);
	lv_obj_set_style_border_width(card, 0, 0);
	lv_obj_set_style_shadow_width(card, 0, 0);
	lv_obj_set_style_pad_all(card, 16, 0);
	lv_obj_set_style_pad_gap(card, 10, 0);
	lv_obj_set_scrollable(card, false);
	lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

	menu_row(card, "gba_resume_the_game", menu_dismiss_cb);
	menu_row(card, "gearboy_create_save_state", menu_savestate_cb);
	menu_row(card, "gearboy_load_save_state", menu_loadstate_cb);
	menu_row(card, "settings", menu_settings_cb);
	menu_row(card, "gearboy_quit_the_game", menu_exit_cb);
}

#define BADGE_SIZE 56

static void build_badge(void) {
	badge = lv_obj_create(gbaplay_screen);
	lv_obj_remove_style_all(badge);
	lv_obj_set_size(badge, BADGE_SIZE, BADGE_SIZE);
	lv_obj_align(badge, LV_ALIGN_TOP_RIGHT, -14, 14);
	lv_obj_set_style_bg_color(badge, theme()->screen_bg, 0);
	lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
	theme_set_radius(badge, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_scrollable(badge, false);
	lv_obj_set_clickable(badge, false);
	lv_obj_set_hidden(badge, true);

	badge_icon = lv_image_create(badge);
	lv_image_set_src(badge_icon, &icon_save_state);
	lv_obj_center(badge_icon);

	badge_timer = lv_timer_create(badge_hide_cb, BADGE_SHOWN_MS, NULL);
	lv_timer_pause(badge_timer);
}

static void menu_zone_cb(lv_event_t *e) {
	(void)e;
	menu_open();
}

// ---------------------------------------------------------------------------
// the tick
// ---------------------------------------------------------------------------

static void set_veil(veil_state_t want) {
	if (veil_state == want) {
		return;
	}
	veil_state = want;

	if (want == VEIL_GONE) {
		lv_obj_set_hidden(pause_veil, true);
		lv_obj_set_hidden(game_image, false);
		return;
	}

	lv_obj_set_hidden(game_image, true);
	lv_obj_set_hidden(pause_veil, false);
	lv_label_set_text(veil_label,
					  want == VEIL_FAILED ? tr("gearboy_start_failed") : tr("gearboy_starting_the_game"));
}

static void report_state_result(void) {
	int result = gba_take_state_result();
	if (result == 0) {
		return;
	}

	if (waiting_for_state) {
		waiting_for_state = false;
		if (overlay_open()) {
			overlay_paused = true;
		} else {
			apply_mode(land_wanted());
			grab_glass();
			gba_set_paused(false);
		}
	}

	switch (result) {
	case 1:
		badge_show(&icon_save_state);
		break;
	case 2:
		badge_show(&icon_load_state);
		break;
	case -1:
		gui_notify_popup("gearboy_state_save_failed");
		break;
	case -2:
		gui_notify_popup("gearboy_no_saved_state");
		break;
	default:
		break;
	}
}

// Same poll shape as gearboyplay.c: redraw only on a new frame, veil
// until the first exists. The 2x upscale happens in gba_present(), on
// this thread, out of the emulation thread's double buffer, so the
// emulation thread is never blocked by the UI.
static void poll_cb(lv_timer_t *timer) {
	(void)timer;

	report_state_result();

	// Auto-pause for system overlays, single owner: only this page's
	// overlay pause is released here, never a menu pause. The menu
	// being open (or a state request in flight) means someone else
	// owns the pause, so the overlay poll leaves it alone.
	if (gba_running() && !gba_failed()) {
		if (!overlay_paused && !menu_is_open() && !waiting_for_state && overlay_open()) {
			apply_mode(false); // system sheets read in portrait
			gbinput_stop();
			fallback_keys = 0;
			gba_set_paused(true);
			overlay_paused = true;
		} else if (overlay_paused && !overlay_open() && !menu_is_open() && !waiting_for_state) {
			overlay_paused = false;
			apply_mode(land_wanted());
			grab_glass();
			gba_set_paused(false);
		}
	}

	const uint16_t *pixels = gba_screen();
	uint32_t frames = gba_frame_count();
	if (!gba_running() || !pixels || frames == 0) {
		if (waiting_for_state && !gba_running()) {
			waiting_for_state = false;
		}
		set_veil(gba_failed() ? VEIL_FAILED : VEIL_STARTING);
		return;
	}

	if (game_dsc.data == NULL) {
		game_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
		game_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
		game_dsc.header.w = GAME_W;
		game_dsc.header.h = GAME_H;
		game_dsc.header.stride = GAME_W * 2;
		game_dsc.data_size = (uint32_t)GAME_W * GAME_H * 2;
		game_dsc.data = (const uint8_t *)pixels;
		lv_image_set_src(game_image, &game_dsc);
	}
	set_veil(VEIL_GONE);

	if (frames != last_frame) {
		last_frame = frames;
		if (gba_present()) {
			lv_obj_invalidate(game_image);
		}
	}
}

// ---------------------------------------------------------------------------
// entering and leaving
// ---------------------------------------------------------------------------

static void screen_loaded_cb(lv_event_t *e) {
	(void)e;

	topbar_set_hidden(true);
	back_btn_force_hidden(true);
	volume_overlay_allow_outside_player(true);

	if (pending_rom[0]) {
		gba_start(pending_rom, pending_title);
		pending_rom[0] = '\0';
	}

	// Coming back from settings: the orientation may have changed
	// there, so the preference is reread (it is not cached across the
	// visit), and the game left paused resumes where it was.
	bool was_visiting = visiting_settings;
	visiting_settings = false;
	if (was_visiting) {
		orient_pref = gba_orientation_get();
	}

	apply_mode(land_wanted());
	grab_glass();

	if (was_visiting && gba_running() && gba_paused()) {
		gba_set_paused(false);
	}

	overlay_paused = false;
	last_frame = 0;
	veil_state = VEIL_GONE;
	set_veil(VEIL_STARTING);
	lv_timer_resume(poll_timer);
	lv_timer_ready(poll_timer);
	refresh_period_set(GAME_REFRESH_MS);
}

static void screen_unloaded_cb(lv_event_t *e) {
	(void)e;

	lv_timer_pause(poll_timer);

	if (menu_layer) {
		lv_obj_set_hidden(menu_layer, true);
	}
	waiting_for_state = false;
	overlay_paused = false;
	if (badge) {
		lv_obj_set_hidden(badge, true);
		lv_timer_pause(badge_timer);
	}

	apply_mode(false); // leaving the page always restores portrait
	gbinput_stop();
	fallback_keys = 0;

	lv_image_set_src(game_image, NULL);
	game_dsc.data = NULL;
	veil_state = VEIL_GONE;
	set_veil(VEIL_STARTING);

	// On the way to settings the game is NOT stopped: it stays paused
	// with the core alive and the ROM loaded (see gearboyplay.c).
	// The image was detached above regardless; it reattaches itself
	// on the first frame after the return.
	if (!visiting_settings) {
		gba_stop();
	}

	refresh_period_restore();

	volume_overlay_allow_outside_player(false);
	back_btn_force_hidden(false);
	topbar_set_hidden(false);
}

void gbaplay_open(const char *rom_path, const char *title) {
	if (!rom_path || !rom_path[0]) {
		return;
	}
	snprintf(pending_rom, sizeof(pending_rom), "%s", rom_path);
	snprintf(pending_title, sizeof(pending_title), "%s", title ? title : "");
	switch_screen(gbaplay_screen);
}

static void refresh_theme(void) {
	if (controls_bg) {
		lv_obj_set_style_bg_color(controls_bg, theme()->screen_bg, 0);
	}
}

static lv_obj_t *strip_bg(lv_obj_t *parent, int y, int h) {
	lv_obj_t *o = lv_obj_create(parent);
	lv_obj_remove_style_all(o);
	lv_obj_set_pos(o, 0, y);
	lv_obj_set_size(o, GAME_W, h);
	lv_obj_set_style_bg_color(o, theme()->screen_bg, 0);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	return o;
}

// Everything on the page below the screen itself, built from the
// layout_compute() rectangles. Rebuilt whole on a mode swap
// (apply_mode cleans the screen first). Portrait controls are
// opaque on the theme strip; landscape ones are translucent
// overlays on the picture.
static void build_children(void) {
	lv_opa_t opa = land_on ? LV_OPA_60 : LV_OPA_COVER;

	// Below the picture the controls take the theme background rather
	// than leaving a black band on the light theme (as in gearboyplay.c).
	controls_bg = land_on ? NULL : strip_bg(gbaplay_screen, GAME_H, panel_h - GAME_H);

	pause_veil = lv_obj_create(gbaplay_screen);
	lv_obj_remove_style_all(pause_veil);
	lv_obj_set_pos(pause_veil, game_x, game_y);
	lv_obj_set_size(pause_veil, game_w, game_h);
	lv_obj_set_style_bg_color(pause_veil, lv_color_make(24, 24, 26), 0);
	lv_obj_set_style_bg_opa(pause_veil, LV_OPA_COVER, 0);

	veil_label = lv_label_create(pause_veil);
	lv_label_set_text(veil_label, tr("gearboy_starting_the_game"));
	lv_label_set_long_mode(veil_label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(veil_label, game_w - 64);
	lv_obj_set_style_text_align(veil_label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(veil_label, &font_ui_18, 0);
	lv_obj_set_style_text_color(veil_label, lv_color_make(150, 150, 155), 0);
	lv_obj_center(veil_label);

	game_image = lv_image_create(gbaplay_screen);
	lv_obj_set_pos(game_image, game_x, game_y);
	lv_obj_set_size(game_image, game_w, game_h);
	lv_obj_set_hidden(game_image, true);
	if (game_dsc.data) {
		lv_image_set_src(game_image, &game_dsc);
	}

	// The centre of the picture opens the menu. Invisible: on the device
	// with gbinput active this object receives nothing, so it never
	// fires twice (same arrangement as gearboyplay.c).
	{
		lv_obj_t *zone = lv_obj_create(gbaplay_screen);
		lv_obj_remove_style_all(zone);
		lv_obj_set_pos(zone, menu_x, menu_y);
		lv_obj_set_size(zone, MENU_W, MENU_H);
		lv_obj_set_clickable(zone, true);
		lv_obj_set_scrollable(zone, false);
		lv_obj_add_event_cb(zone, menu_zone_cb, LV_EVENT_CLICKED, NULL);
	}

	build_dpad(gbaplay_screen, dpad_x, dpad_y0, opa);

	// The eight D-pad touch cells, on top of the drawing.
	{
		gbinput_zone_t zones[16];
		int n = build_zones(zones, 16);
		for (int i = 0; i < n; i++) {
			if (zones[i].keys &
				(GBA_KEY_A | GBA_KEY_B | GBA_KEY_L | GBA_KEY_R | GBA_KEY_SELECT | GBA_KEY_START |
				 GBINPUT_KEY_MENU)) {
				continue;
			}
			pressable(gbaplay_screen, zones[i].x, zones[i].y, zones[i].w, zones[i].h, zones[i].keys);
		}
	}

	// The legends printed on the machine, not translated.
	build_button(gbaplay_screen, b_x, b_y, "B", GBA_KEY_B, opa);
	build_button(gbaplay_screen, a_x, a_y, "A", GBA_KEY_A, opa);
	build_pill(gbaplay_screen, l_x, lr_y, lr_w, lr_h, "L", GBA_KEY_L, opa);
	build_pill(gbaplay_screen, r_x, lr_y, lr_w, lr_h, "R", GBA_KEY_R, opa);
	build_pill(gbaplay_screen, pill_x0, pill_y, pill_w, PILL_H, "SELECT", GBA_KEY_SELECT, opa);
	build_pill(gbaplay_screen, pill_x0 + pill_w + PILL_GAP, pill_y, pill_w, PILL_H, "START", GBA_KEY_START, opa);

	build_menu();
	build_badge();
}

void gbaplay_init(gui_config_t *cfg) {
	orient_pref = gba_orientation_get();
	layout_compute();

	// gbinput maps raw touches onto the PHYSICAL panel, then transposes
	// for the rotation itself (gbinput.c): the original, unrotated
	// resolution, never the logical one. Set before the first grab.
	lv_display_t *disp = lv_display_get_default();
	int glass_w = disp ? (int)lv_display_get_original_horizontal_resolution(disp) : (int)cfg->screen_width;
	int glass_h = disp ? (int)lv_display_get_original_vertical_resolution(disp) : panel_h;
	gbinput_set_glass(glass_w, glass_h);
	printf("gbaplay: layout %ux%u, glass %dx%d, picture %dx%d at (%d,%d) %dx%d, orientation %d\n",
		   (unsigned)cfg->screen_width, (unsigned)cfg->screen_height, glass_w, glass_h, GAME_W, GAME_H, game_x,
		   game_y, game_w, game_h, (int)orient_pref);

	lv_obj_add_style(gbaplay_screen, &theme_style_screen, 0);
	lv_obj_set_style_bg_color(gbaplay_screen, lv_color_black(), 0);
	lv_obj_set_scrollable(gbaplay_screen, false);

	build_children();

	poll_timer = lv_timer_create(poll_cb, POLL_MS, NULL);
	lv_timer_pause(poll_timer);
	power_pause_in_standby(poll_timer); // no upscaling against a dark panel

	lv_obj_add_event_cb(gbaplay_screen, screen_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	lv_obj_add_event_cb(gbaplay_screen, screen_unloaded_cb, LV_EVENT_SCREEN_UNLOADED, NULL);
	theme_register_refresh(refresh_theme);

	// No back swipe: while playing, a finger moving right means "run
	// right", not "leave". The way out is the menu (gui.c keeps this
	// screen out of the back-swipe list, as it does gearboyplay).
}
