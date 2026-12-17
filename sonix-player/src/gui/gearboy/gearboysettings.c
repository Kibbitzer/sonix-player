#include "gearboysettings.h"

#include "lvgl/lvgl.h"

#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/system/core/config.h"
#include "src/system/core/lang.h"
#include "src/system/device/power.h"
#include "src/system/gba/gba.h"
#include "src/system/gearboy/gearboy.h"

#include <stdint.h>

lv_obj_t *gearboysettings_screen;

// The pill rows: 5 palettes, 4 shaders, 3 orientations. Same shape as the
// MSEB radius and keyboard-type pills, but wrapped over several lines: five
// names do not fit across 480 pixels.
static lv_obj_t *palette_pills[5];
static lv_obj_t *shader_pills[4];
static lv_obj_t *orient_pills[3];
static lv_obj_t *correction_switch;
static lv_obj_t *bootrom_switch;

// Which emulator this opening is for (see the header). Set by the
// caller before switching here; the gear picks by the list page's
// pill, the GBA in-game menu always sets it.
static bool for_gba;
static lv_obj_t *title_label;
static lv_obj_t *palette_card;
static lv_obj_t *orient_card;
static lv_obj_t *correction_card;
static lv_obj_t *bootrom_card;
static lv_obj_t *bootrom_note;

void gearboysettings_set_for_gba(bool gba) { for_gba = gba; }

static const char *const PALETTE_NAMES[5] = {
	"gearboy_palette_original", "gearboy_palette_sharp", "gearboy_palette_bw", "gearboy_palette_autumn", "gearboy_palette_soft",
};
static const char *const ORIENT_NAMES[3] = {
	"gba_orientation_portrait",
	"gba_orientation_land270",
	"gba_orientation_land90",
};

// The four shader slots: Gearboy's names or the GBA names (the grid drawn
// into the 2x upscale, not the 3x). Pixel perfect is shared wording. The tr()
// calls stay explicit here so check-languages.py sees every key.
static const char *shader_label(bool gba, int i) {
	switch (i) {
	case 0:
		return tr("gearboy_shader_pixel");
	case 1:
		return gba ? tr("gba_shader_lcd") : tr("gearboy_shader_gbc");
	case 2:
		return gba ? tr("gba_shader_dot_matrix") : tr("gearboy_shader_gbc_dot");
	case 3:
		return gba ? tr("gba_shader_scanlines") : tr("gearboy_shader_gb_dot");
	default:
		return tr("gearboy_shader_pixel");
	}
}

// Repaints the pills: accent on the selected one, quiet on the rest.
static void refresh_pills(void) {
	int pal = (int)config_get_int("gearboy", "palette", 0);
	int sh = (int)config_get_int(for_gba ? "gba" : "gearboy", "shader", 0);
	if (sh < 0 || sh > 3) {
		sh = 0;
	}
	int orient = (int)gba_orientation_get();
	for (int i = 0; i < 5; i++) {
		if (!palette_pills[i]) {
			continue;
		}
		bool on = i == pal;
		lv_obj_set_style_bg_color(palette_pills[i], on ? theme()->accent : theme()->surface_pressed, 0);
		lv_obj_set_style_text_color(lv_obj_get_child(palette_pills[i], 0), on ? lv_color_white() : theme()->text_primary, 0);
	}
	for (int i = 0; i < 4; i++) {
		if (!shader_pills[i]) {
			continue;
		}
		bool on = i == sh;
		lv_obj_set_style_bg_color(shader_pills[i], on ? theme()->accent : theme()->surface_pressed, 0);
		lv_obj_set_style_text_color(lv_obj_get_child(shader_pills[i], 0), on ? lv_color_white() : theme()->text_primary, 0);
	}
	for (int i = 0; i < 3; i++) {
		if (orient_pills[i]) {
			settingsrow_pill_active(orient_pills[i], i == orient);
		}
	}
}

static void palette_pick_cb(lv_event_t *e) {
	config_set_int("gearboy", "palette", (int)(intptr_t)lv_event_get_user_data(e));
	config_save();
	gearboy_refresh_video_settings();
	refresh_pills();
}

static void shader_pick_cb(lv_event_t *e) {
	config_set_int(for_gba ? "gba" : "gearboy", "shader", (int)(intptr_t)lv_event_get_user_data(e));
	config_save();
	if (for_gba) {
		gba_refresh_video_settings();
	} else {
		gearboy_refresh_video_settings();
	}
	refresh_pills();
}

static void orient_pick_cb(lv_event_t *e) {
	gba_orientation_t orient = (gba_orientation_t)(intptr_t)lv_event_get_user_data(e);
	gba_orientation_set(orient);
	if (orient != GBA_ORIENT_PORTRAIT && !display_landscape_supported()) {
		gui_notify_popup("settings_rotation_unavailable");
	}
	refresh_pills();
}

static void correction_toggle_cb(lv_event_t *e) {
	(void)e;
	config_set_int("gearboy", "gbc_correction", lv_obj_has_state(correction_switch, LV_STATE_CHECKED) ? 1 : 0);
	config_save();
	gearboy_refresh_video_settings();
}

static void bootrom_toggle_cb(lv_event_t *e) {
	(void)e;
	config_set_int("gearboy", "bootrom", lv_obj_has_state(bootrom_switch, LV_STATE_CHECKED) ? 1 : 0);
	config_save();
	// No refresh: the boot ROMs are only consulted when a game starts.
}

static lv_obj_t *make_pill(lv_obj_t *parent, const char *text, lv_event_cb_t cb, int value) {
	lv_obj_t *btn = lv_btn_create(parent);
	lv_obj_set_size(btn, LV_SIZE_CONTENT, 60);
	lv_obj_set_style_pad_hor(btn, 18, 0);
	theme_set_radius(btn, LV_RADIUS_CIRCLE, 0); // the Adwaita pill
	lv_obj_set_style_shadow_width(btn, 0, 0);
	lv_obj_set_style_border_width(btn, 0, 0);
	lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, (void *)(intptr_t)value);

	lv_obj_t *label = lv_label_create(btn);
	lv_label_set_text(label, text);
	lv_obj_set_style_text_font(label, &font_ui_22, 0);
	lv_obj_center(label);
	return btn;
}

// A card with a title and a wrapping row of pills inside.
static lv_obj_t *make_pill_card(lv_obj_t *parent, const char *title_tag) {
	lv_obj_t *card = lv_obj_create(parent);
	lv_obj_set_width(card, lv_pct(100));
	lv_obj_set_height(card, LV_SIZE_CONTENT);
	lv_obj_add_style(card, &theme_style_card, 0);
	theme_set_radius(card, 12, 0);
	lv_obj_set_style_border_width(card, 0, 0);
	lv_obj_set_style_shadow_width(card, 0, 0);
	lv_obj_set_style_pad_all(card, 16, 0);
	lv_obj_set_style_pad_row(card, 12, 0);
	lv_obj_set_scrollable(card, false);
	lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

	lv_obj_t *title = lv_label_create(card);
	lv_label_set_text(title, tr(title_tag));
	lv_obj_add_style(title, &theme_style_text, 0);
	lv_obj_set_style_text_font(title, &font_ui_24, 0);

	lv_obj_t *pills = lv_obj_create(card);
	lv_obj_set_width(pills, lv_pct(100));
	lv_obj_set_height(pills, LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(pills, 0, 0);
	lv_obj_set_style_border_width(pills, 0, 0);
	lv_obj_set_style_pad_all(pills, 0, 0);
	lv_obj_set_style_pad_column(pills, 8, 0);
	lv_obj_set_style_pad_row(pills, 8, 0);
	lv_obj_set_scrollable(pills, false);
	lv_obj_set_flex_flow(pills, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(pills, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	return pills;
}

// Applies the guise picked before switching here: GB-only cards hide
// in GBA mode, the orientation card hides in GB mode, the title and
// the shader names follow, and every pill rereads its config (the
// choices may have moved since the last visit).
static void refresh_page(void) {
	if (palette_card) {
		lv_obj_set_hidden(palette_card, for_gba);
	}
	if (correction_card) {
		lv_obj_set_hidden(correction_card, for_gba);
	}
	if (bootrom_card) {
		lv_obj_set_hidden(bootrom_card, for_gba);
	}
	if (bootrom_note) {
		lv_obj_set_hidden(bootrom_note, for_gba);
	}
	if (orient_card) {
		lv_obj_set_hidden(orient_card, !for_gba);
	}
	if (title_label) {
		lv_label_set_text(title_label, tr(for_gba ? "gba_settings" : "gearboy_settings"));
	}
	for (int i = 0; i < 4; i++) {
		if (shader_pills[i]) {
			lv_label_set_text(lv_obj_get_child(shader_pills[i], 0), shader_label(for_gba, i));
		}
	}
	refresh_pills();
}

static void screen_loaded_cb(lv_event_t *e) {
	(void)e;
	refresh_page();
}

void gearboysettings_init(gui_config_t *cfg) {
	gearboysettings_screen = lv_obj_create(NULL);
	lv_obj_t *container = settingsrow_page(gearboysettings_screen, cfg, "gearboy_settings");
	// The guise swaps the page title on entry.
	title_label = settingsrow_page_title(gearboysettings_screen);

	// Palette: applies to original Game Boy games only, since GBC titles carry
	// their own colours.
	lv_obj_t *pal_pills = make_pill_card(container, "gearboy_palette");
	palette_card = lv_obj_get_parent(pal_pills);
	for (int i = 0; i < 5; i++) {
		palette_pills[i] = make_pill(pal_pills, tr(PALETTE_NAMES[i]), palette_pick_cb, i);
	}

	// Shaders: the real panels' grid, drawn inside the upscale.
	lv_obj_t *sh_pills = make_pill_card(container, "gearboy_shaders");
	for (int i = 0; i < 4; i++) {
		shader_pills[i] = make_pill(sh_pills, shader_label(false, i), shader_pick_cb, i);
	}

	// Orientation (GBA guise only): portrait, or a landscape rotation.
	lv_obj_t *or_pills = make_pill_card(container, "gba_orientation");
	orient_card = lv_obj_get_parent(or_pills);
	for (int i = 0; i < 3; i++) {
		orient_pills[i] = make_pill(or_pills, tr(ORIENT_NAMES[i]), orient_pick_cb, i);
	}

	correction_card = settingsrow_toggle(container, "gearboy_gbc_color_correction", &correction_switch, correction_toggle_cb);
	if (config_get_int("gearboy", "gbc_correction", 1) != 0) {
		lv_obj_add_state(correction_switch, LV_STATE_CHECKED);
	}

	// Boot ROMs: the logo scrolling down at start-up, as on the real machine.
	// The toggle carries its instructions underneath, because without the two
	// files it does nothing and the user has to be told where to put them.
	bootrom_card = settingsrow_toggle(container, "gearboy_show_boot_rom", &bootrom_switch, bootrom_toggle_cb);
	if (config_get_int("gearboy", "bootrom", 0) != 0) {
		lv_obj_add_state(bootrom_switch, LV_STATE_CHECKED);
	}
	bootrom_note = lv_label_create(container);
	lv_label_set_long_mode(bootrom_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(bootrom_note, lv_pct(100));
	lv_obj_add_style(bootrom_note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(bootrom_note, &font_ui_18, 0);
	lv_label_set_text(bootrom_note, tr("gearboy_boot_rom_note"));

	refresh_page();
	theme_register_refresh(refresh_pills);
	lv_obj_add_event_cb(gearboysettings_screen, screen_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	switcher_attach_back_gesture(gearboysettings_screen);
}
