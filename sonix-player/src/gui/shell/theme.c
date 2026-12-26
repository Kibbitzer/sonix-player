#include "theme.h"

#include "src/gui/nowplaying/cover.h"
#include "src/system/device/bootlogo.h"
#include "src/system/core/config.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

lv_style_t theme_style_screen;
lv_style_t theme_style_panel;
lv_style_t theme_style_card;
lv_style_t theme_style_card_pressed;
lv_style_t theme_style_text;
lv_style_t theme_style_text_dim;
lv_style_t theme_style_icon;
lv_style_t theme_style_switch;		   // switch track, off state
lv_style_t theme_style_switch_checked; // switch indicator, on state
lv_style_t theme_style_accent_bg;	   // anything that must follow the accent
lv_style_t theme_style_slider_track;   // a slider's unfilled part

// GNOME Adwaita (libadwaita) colours, dark variant: window #242424, cards
// #303030 (white at 8%% over the window), accent blue #3584e4. Secondary text
// is white at 55%%, flattened against the card colour.
static theme_palette_t palette_dark = {
	.screen_bg = LV_COLOR_MAKE(36, 36, 36),
	.surface = LV_COLOR_MAKE(48, 48, 48),
	.surface_pressed = LV_COLOR_MAKE(64, 64, 64),
	.panel = LV_COLOR_MAKE(30, 30, 30),
	.cover_bg = LV_COLOR_MAKE(30, 30, 30),
	.text_primary = LV_COLOR_MAKE(255, 255, 255),
	.text_secondary = LV_COLOR_MAKE(160, 160, 160),
	.accent = LV_COLOR_MAKE(53, 132, 228),
	.dark = true,
};

// Adwaita light: window #fafafa, cards white, pressed = black at 8%%, text
// black at 80%%. The accent is the same #3584e4 in both variants.
static theme_palette_t palette_light = {
	// The window is pushed further from white than stock Adwaita's #fafafa:
	// on this panel white cards on a #fafafa window are indistinguishable, so
	// the window is a light grey and the pressed state a step deeper.
	.screen_bg = LV_COLOR_MAKE(236, 237, 240),
	.surface = LV_COLOR_MAKE(255, 255, 255),
	.surface_pressed = LV_COLOR_MAKE(221, 223, 228),
	.panel = LV_COLOR_MAKE(255, 255, 255),
	.cover_bg = LV_COLOR_MAKE(224, 226, 230),
	.text_primary = LV_COLOR_MAKE(50, 50, 50),
	.text_secondary = LV_COLOR_MAKE(115, 115, 115),
	.accent = LV_COLOR_MAKE(53, 132, 228),
	.dark = false,
};

// SimpleDark reuses the dark palette above at compile time; its character is
// in the spacious grid gap (THEME_SIMPLE_DARK_GAP) and tile radius (gridpage)
// rather than a separate set of colours.

// Metro: Windows/Metro dark. Black canvas, dark-gray app chrome and bars
// (#1D1D1D), slightly lighter cards/control boxes (#2B2B2B) and a lighter
// pressed step (#3A3A3A). Accent blue #0078D7. `dark` stays true so every
// dark-only affordance (knob rings, status bar) treats it as a dark theme.
// Both the accent and the palette are fixed: theme_set_accent() and the
// dynamic tint only drive the dark/light palettes.
static theme_palette_t palette_metro = {
	.screen_bg = LV_COLOR_MAKE(0, 0, 0),
	.surface = LV_COLOR_MAKE(43, 43, 43),
	.surface_pressed = LV_COLOR_MAKE(58, 58, 58),
	.panel = LV_COLOR_MAKE(29, 29, 29),
	.cover_bg = LV_COLOR_MAKE(29, 29, 29),
	.text_primary = LV_COLOR_MAKE(255, 255, 255),
	.text_secondary = LV_COLOR_MAKE(176, 176, 176),
	.accent = LV_COLOR_MAKE(0, 120, 215),
	.dark = true,
};

// Which preset the user chose (THEME_MODE_*), kept apart from `active` because
// with the dynamic tint on `active` points at a derived copy rather than at
// any preset. This is the base preference persisted in [ui] theme; the
// automatic schedule may make the effective mode differ without losing it.
static int theme_mode = THEME_MODE_DARK;
// The preset currently applied: theme_mode, or the scheduled dark/light
// variant while auto_schedule is on and the base is not Metro.
static int active_mode = THEME_MODE_DARK;
static bool auto_schedule;

// The dynamic tint: the neutral colours -- backgrounds, cards, the status bar
// -- borrow the accent's hue, the way Material You colours a system from one
// seed. Off by default, remembered in the config.
static bool dynamic_tint;
// AMOLED black: the dark themes' page background becomes pure #000000.
static bool amoled_black;

// The tinted copy of whichever preset is chosen. Rebuilt on every theme,
// accent or tint change; `active` points here while the tint is on.
static theme_palette_t tinted;
// Copy carrying the AMOLED page background, when the active palette is not
// already black and must not be mutated in place.
static theme_palette_t amoled_palette;

static theme_palette_t *active = &palette_dark;

static int theme_effective_mode_now(void);

// Highlight from cover: while either that setting or the player's Cover colour
// switch is on and the player has handed over a sleeve's derived accent,
// `active` points at a copy of the chosen preset wearing that accent instead of
// its own (see rebuild_active). The copy is session state only -- never
// persisted, never shown to the boot logo.
static bool highlight_from_cover;
static bool cover_accent_enabled;
static bool cover_accent_valid;
static uint32_t cover_accent_rgb;
static theme_palette_t accent_overridden;

// The accent presets, Adwaita's named accents, ordered as requested: blue
// (the default), then warm to cool -- orange, yellow, green, purple, pink.
static const lv_color_t ACCENT_COLORS[THEME_ACCENT_COUNT] = {
	LV_COLOR_MAKE(53, 132, 228), // blue (#3584e4, the default)
	LV_COLOR_MAKE(255, 120, 0),  // orange (#ff7800)
	LV_COLOR_MAKE(229, 165, 10), // yellow (#e5a50a)
	LV_COLOR_MAKE(46, 194, 126), // green (#2ec27e)
	LV_COLOR_MAKE(145, 65, 172), // purple (#9141ac)
	LV_COLOR_MAKE(213, 97, 153), // pink (#d56199)
};
static int accent_index;

lv_color_t theme_accent_preset(int index) {
	if (index < 0 || index >= THEME_ACCENT_COUNT) {
		index = 0;
	}
	return ACCENT_COLORS[index];
}

int theme_get_accent(void) { return accent_index; }

// Callers asking to be called back after a theme or accent change. The list
// grows on demand and has no fixed limit: a dropped registration shows up only
// as a page that keeps the colours it was built with, which is invisible until
// somebody changes the accent. A failed allocation is logged for the same
// reason.
static theme_refresh_cb_t *refresh_cbs;
static int refresh_cb_count;
static int refresh_cb_capacity;

// How much of the accent's own saturation a neutral borrows. Dark surfaces
// take more before the hue stops reading as a shade and starts reading as a
// colour; the light ones are nearly white, where the same amount would turn
// the page pastel.
#define TINT_STRENGTH_DARK 0.30f
#define TINT_STRENGTH_LIGHT 0.15f

// Gives a neutral the accent's hue while keeping exactly how light it is: the
// brightest channel of the result is the brightest channel of the input. The
// colour is never pulled towards the accent's own brightness, which is what
// would turn a dark background light under a pale accent; the two channels
// below the brightest do come down, so a tinted surface is fractionally darker
// than the plain one, and that is what the two strengths above are set from.
static lv_color_t tint_with(lv_color_t c, lv_color_t accent, float strength) {
	uint8_t amax = accent.red > accent.green ? accent.red : accent.green;
	if (accent.blue > amax) {
		amax = accent.blue;
	}
	uint8_t amin = accent.red < accent.green ? accent.red : accent.green;
	if (accent.blue < amin) {
		amin = accent.blue;
	}
	uint8_t cmax = c.red > c.green ? c.red : c.green;
	if (c.blue > cmax) {
		cmax = c.blue;
	}
	if (amax == amin || cmax == 0) {
		return c; // a grey accent has no hue to lend, and black takes none
	}

	// The accent's shape: 1 on its brightest channel, 0 on its darkest. Applied
	// to the neutral's own brightness it reproduces that hue at the neutral's
	// level, at a fraction of the accent's saturation.
	float span = (float)(amax - amin);
	float sat = span / (float)amax * strength;
	float shape[3] = {
		((float)accent.red - (float)amin) / span,
		((float)accent.green - (float)amin) / span,
		((float)accent.blue - (float)amin) / span,
	};

	uint8_t out[3];
	for (int i = 0; i < 3; i++) {
		out[i] = (uint8_t)((float)cmax * (1.0f - sat * (1.0f - shape[i])) + 0.5f);
	}
	return lv_color_make(out[0], out[1], out[2]);
}

// The cover override in force, if any: the setting on, an accent handed over,
// and a colour that is a colour. Read fresh wherever the palette is rebuilt,
// so every mode -- Metro included, whose preset accent is otherwise fixed --
// falls back to its own accent the moment there is nothing to override with.
static bool cover_override_active(lv_color_t *out) {
	if ((!highlight_from_cover && !cover_accent_enabled) || !cover_accent_valid || !cover_accent_rgb) {
		return false;
	}
	if (out) {
		*out = lv_color_make((uint8_t)(cover_accent_rgb >> 16), (uint8_t)(cover_accent_rgb >> 8),
							 (uint8_t)cover_accent_rgb);
	}
	return true;
}

// Keeps the page background pure black on dark themes when AMOLED black is
// on, after the tint and accent override have had their say.
static void apply_amoled(void) {
	if (!amoled_black || !active->dark) {
		return;
	}
	if (active->screen_bg.red == 0 && active->screen_bg.green == 0 && active->screen_bg.blue == 0) {
		return; // Metro already is black
	}
	amoled_palette = *active;
	amoled_palette.screen_bg = lv_color_black();
	active = &amoled_palette;
}

// Points `active` at the chosen preset, or at a tinted copy of it.
static void rebuild_active(void) {
	theme_palette_t *base = active_mode == THEME_MODE_LIGHT ? &palette_light
								: active_mode == THEME_MODE_METRO ? &palette_metro
																: &palette_dark; // Dark and SimpleDark

	lv_color_t override;
	bool ov = cover_override_active(&override);

	if (!dynamic_tint || active_mode == THEME_MODE_METRO) {
		if (!ov) {
			active = base;
			apply_amoled();
			return;
		}
		accent_overridden = *base;
		accent_overridden.accent = override;
		active = &accent_overridden;
		apply_amoled();
		return;
	}

	// The tint follows whichever accent is in force, the cover's included.
	lv_color_t eff = ov ? override : base->accent;
	float strength = base->dark ? TINT_STRENGTH_DARK : TINT_STRENGTH_LIGHT;
	tinted = *base;
	tinted.accent = eff;
	tinted.screen_bg = tint_with(base->screen_bg, eff, strength);
	tinted.surface = tint_with(base->surface, eff, strength);
	tinted.surface_pressed = tint_with(base->surface_pressed, eff, strength);
	tinted.panel = tint_with(base->panel, eff, strength);
	tinted.cover_bg = tint_with(base->cover_bg, eff, strength);
	// Text keeps the plain colours: the monochrome icons are recoloured with
	// text_primary, and they are meant to come through the tint untouched.
	active = &tinted;
	apply_amoled();
}

// Pushes the active palette into the shared styles.
static void apply_palette(void) {
	lv_style_set_bg_color(&theme_style_screen, active->screen_bg);

	lv_style_set_bg_color(&theme_style_panel, active->panel);

	lv_style_set_bg_color(&theme_style_card, active->surface);
	lv_style_set_text_color(&theme_style_card, active->text_primary);

	lv_style_set_bg_color(&theme_style_card_pressed, active->surface_pressed);

	lv_style_set_text_color(&theme_style_text, active->text_primary);
	lv_style_set_text_color(&theme_style_text_dim, active->text_secondary);

	lv_style_set_image_recolor(&theme_style_icon, active->text_primary);

	lv_style_set_bg_color(&theme_style_switch, active->surface_pressed);
	lv_style_set_bg_color(&theme_style_switch_checked, active->accent);

	lv_style_set_bg_color(&theme_style_accent_bg, active->accent);
	lv_style_set_bg_color(&theme_style_slider_track, active->text_secondary);
	lv_style_set_radius(&theme_style_slider_track, theme_radius(LV_RADIUS_CIRCLE));
}

void theme_init(void) {
	lv_style_init(&theme_style_screen);
	lv_style_set_bg_opa(&theme_style_screen, LV_OPA_COVER);

	lv_style_init(&theme_style_panel);
	lv_style_set_bg_opa(&theme_style_panel, LV_OPA_COVER);

	lv_style_init(&theme_style_card);
	lv_style_set_bg_opa(&theme_style_card, LV_OPA_COVER);

	lv_style_init(&theme_style_card_pressed);
	lv_style_set_bg_opa(&theme_style_card_pressed, LV_OPA_COVER);
	// The default theme grows a pressed button by a few pixels; on a list of
	// cards that reads as the row jumping out of the list, so pin it flat.
	lv_style_set_transform_width(&theme_style_card_pressed, 0);
	lv_style_set_transform_height(&theme_style_card_pressed, 0);

	lv_style_init(&theme_style_text);
	lv_style_init(&theme_style_text_dim);

	lv_style_init(&theme_style_icon);
	lv_style_set_image_recolor_opa(&theme_style_icon, LV_OPA_COVER);

	lv_style_init(&theme_style_switch);
	lv_style_set_bg_opa(&theme_style_switch, LV_OPA_COVER);
	lv_style_init(&theme_style_switch_checked);
	lv_style_set_bg_opa(&theme_style_switch_checked, LV_OPA_COVER);

	lv_style_init(&theme_style_accent_bg);
	lv_style_set_bg_opa(&theme_style_accent_bg, LV_OPA_COVER);
	lv_style_init(&theme_style_slider_track);
	lv_style_set_bg_opa(&theme_style_slider_track, LV_OPA_40);
	lv_style_set_radius(&theme_style_slider_track, theme_radius(LV_RADIUS_CIRCLE));

	// Whatever was chosen last time. Dark is the default for a first boot.
	// The mode key supersedes the old dark_theme bool, which is still read
	// (and kept in sync on every switch) for configs predating metro and for
	// the charge screen, which reads it before this runs.
	long saved_mode = config_get_int("ui", "theme", -1);
	if (saved_mode >= 0 && saved_mode < THEME_MODE_COUNT) {
		theme_mode = (int)saved_mode;
	} else {
		theme_mode = config_get_bool("ui", "dark_theme", true) ? THEME_MODE_DARK : THEME_MODE_LIGHT;
	}

	// The accent as it was left; the dark/light palettes carry the same one
	// (metro keeps its fixed blue above).
	accent_index = (int)config_get_int("ui", "accent", 0);
	if (accent_index < 0 || accent_index >= THEME_ACCENT_COUNT) {
		accent_index = 0;
	}
	palette_dark.accent = ACCENT_COLORS[accent_index];
	palette_light.accent = ACCENT_COLORS[accent_index];

	dynamic_tint = config_get_bool("ui", "dynamic_tint", false);
	amoled_black = config_get_bool("ui", "amoled_black", false);
	highlight_from_cover = config_get_bool("ui", "highlight_from_cover", false);
	auto_schedule = config_get_bool("ui", "theme_auto_schedule", false);

	active_mode = theme_effective_mode_now();
	rebuild_active();
	apply_palette();

	// The marker on the flash may be missing or older than these settings.
	bootlogo_follow(active->dark, accent_index);
}

void theme_apply_slider_knob(lv_obj_t *slider) {
	if (!slider) {
		return;
	}
	bool dark = theme()->dark;
	lv_obj_set_style_border_color(slider, dark ? lv_color_black() : lv_color_make(120, 120, 120), LV_PART_KNOB);
	lv_obj_set_style_border_opa(slider, dark ? LV_OPA_10 : LV_OPA_COVER, LV_PART_KNOB);
	lv_obj_set_style_border_width(slider, dark ? 1 : 2, LV_PART_KNOB);
}

void theme_register_refresh(theme_refresh_cb_t cb) {
	if (!cb) {
		return;
	}

	if (refresh_cb_count == refresh_cb_capacity) {
		int wanted = refresh_cb_capacity ? refresh_cb_capacity * 2 : 16;
		theme_refresh_cb_t *grown = realloc(refresh_cbs, (size_t)wanted * sizeof(*grown));
		if (!grown) {
			// A device that cannot find a few dozen bytes has bigger problems,
			// but a registration must never be lost unnoticed.
			fprintf(stderr, "theme: out of memory for refresh callback number %d\n",
					refresh_cb_count + 1);
			return;
		}
		refresh_cbs = grown;
		refresh_cb_capacity = wanted;
	}

	refresh_cbs[refresh_cb_count++] = cb;
}

const theme_palette_t *theme(void) { return active; }

static void refresh_all(void);

bool theme_is_dark(void) { return active->dark; }

int theme_get_mode(void) { return theme_mode; }

bool theme_is_metro(void) { return active_mode == THEME_MODE_METRO; }

int theme_radius(int radius) { return theme_is_metro() ? 0 : radius; }

int theme_circle_radius(void) { return theme_radius(LV_RADIUS_CIRCLE); }

// Objects built with radii, so a theme switch can flatten (metro) or restore
// (dark/light) every corner that is already on screen. Each entry keeps the
// unthemed radius; LV_EVENT_DELETE removes entries before LVGL frees an object.
typedef struct {
	lv_obj_t *obj;
	lv_style_selector_t selector;
	int radius;
} radius_entry_t;

static radius_entry_t *radius_entries;
static int radius_entry_count;
static int radius_entry_capacity;

static void radius_obj_deleted_cb(lv_event_t *e) {
	lv_obj_t *obj = lv_event_get_target(e);
	int out = 0;
	for (int i = 0; i < radius_entry_count; i++) {
		if (radius_entries[i].obj == obj) {
			continue;
		}
		radius_entries[out++] = radius_entries[i];
	}
	radius_entry_count = out;
}

void theme_set_radius(lv_obj_t *obj, int radius, lv_style_selector_t selector) {
	if (!obj) {
		return;
	}
	int found = -1;
	bool has_obj = false;
	for (int i = 0; i < radius_entry_count; i++) {
		if (radius_entries[i].obj == obj) {
			has_obj = true;
			if (radius_entries[i].selector == selector) {
				found = i;
				break;
			}
		}
	}
	if (found >= 0) {
		radius_entries[found].radius = radius;
	} else if (radius != 0) {
		if (radius_entry_count == radius_entry_capacity) {
			int wanted = radius_entry_capacity ? radius_entry_capacity * 2 : 128;
			radius_entry_t *grown = realloc(radius_entries, (size_t)wanted * sizeof(*grown));
			if (!grown) {
				lv_obj_set_style_radius(obj, theme_radius(radius), selector);
				return;
			}
			radius_entries = grown;
			radius_entry_capacity = wanted;
		}
		if (!has_obj) {
			lv_obj_add_event_cb(obj, radius_obj_deleted_cb, LV_EVENT_DELETE, NULL);
		}
		radius_entries[radius_entry_count++] =
			(radius_entry_t){.obj = obj, .selector = selector, .radius = radius};
	}
	lv_obj_set_style_radius(obj, theme_radius(radius), selector);
}

static void refresh_radii(void) {
	for (int i = 0; i < radius_entry_count; i++) {
		radius_entry_t *entry = &radius_entries[i];
		lv_obj_set_style_radius(entry->obj, theme_radius(entry->radius), entry->selector);
	}
}

bool theme_schedule_dark_at(int hour, int minute) {
	int minutes = hour * 60 + minute;
	return minutes < (6 * 60 + 30) || minutes >= (18 * 60 + 30);
}

int theme_schedule_mode(int base_mode, bool auto_schedule_on, int hour, int minute) {
	if (base_mode < 0 || base_mode >= THEME_MODE_COUNT) {
		base_mode = THEME_MODE_DARK;
	}
	if (!auto_schedule_on || base_mode == THEME_MODE_METRO || base_mode == THEME_MODE_SIMPLE_DARK) {
		return base_mode;
	}
	return theme_schedule_dark_at(hour, minute) ? THEME_MODE_DARK : THEME_MODE_LIGHT;
}

// The effective mode at the local wall-clock time. localtime_r keeps it safe
// across suspend and matches the clock the user sees.
static int theme_effective_mode_now(void) {
	if (!auto_schedule || theme_mode == THEME_MODE_METRO || theme_mode == THEME_MODE_SIMPLE_DARK) {
		return theme_mode;
	}
	time_t now = time(NULL);
	struct tm local;
	if (!localtime_r(&now, &local)) {
		return theme_mode;
	}
	return theme_schedule_mode(theme_mode, auto_schedule, local.tm_hour, local.tm_min);
}

// Recomputes the scheduled effective mode and repaints only when it moved.
static bool theme_sync_schedule(void) {
	int wanted = theme_effective_mode_now();
	if (wanted == active_mode) {
		return false;
	}
	active_mode = wanted;
	rebuild_active();
	apply_palette();

	config_set_bool("ui", "dark_theme", active->dark);
	config_save();

	bootlogo_follow(active->dark, accent_index);
	refresh_all();
	return true;
}

bool theme_auto_schedule(void) { return auto_schedule; }

void theme_set_auto_schedule(bool on) {
	if (auto_schedule == on) {
		return;
	}
	auto_schedule = on;
	config_set_bool("ui", "theme_auto_schedule", on);
	if (!theme_sync_schedule()) {
		config_save();
	}
}

void theme_auto_tick(void) { (void)theme_sync_schedule(); }

void theme_set_mode(int mode) {
	if (mode < 0 || mode >= THEME_MODE_COUNT) {
		mode = THEME_MODE_DARK;
	}
	if (theme_mode == mode) {
		return;
	}
	theme_mode = mode;
	active_mode = theme_effective_mode_now();
	rebuild_active();
	apply_palette();

	config_set_int("ui", "theme", mode);
	config_set_bool("ui", "dark_theme", active->dark);
	config_save();

	bootlogo_follow(active->dark, accent_index);

	refresh_all();
}

void theme_set_dark(bool dark) {
	theme_set_mode(dark ? THEME_MODE_DARK : THEME_MODE_LIGHT);
}

// Which palette the pages on screen were last walked for.
//
// lv_obj_report_style_change(NULL) walks every object of every screen and
// refreshes each one against its whole subtree. The pages here are built at
// startup and stay built, so that is the entire interface -- thousands of
// objects -- for a change that moves nothing but colours, and it takes far
// longer than a frame: the finger is still on the switch when it starts.
//
// A colour is read out of the style at draw time, so the page in front of the
// user is the only one that has to be walked at the moment of the change. The
// pages behind it are walked the first time they are shown again, which is
// where a redraw was going to happen anyway.
static unsigned palette_generation = 1;

static struct screen_generation {
	lv_obj_t *screen;
	unsigned generation;
} *screen_gens;
static int screen_gen_count;
static int screen_gen_capacity;

// True when `screen` still carries an older palette than the one in force, and
// records it as walked for this one. A screen this has never seen is taken as
// current: it was built from the styles as they stand.
//
// An allocation that fails costs a walk per page change rather than a page
// with the wrong colours, which is why the failure is silent here.
static bool screen_is_stale(lv_obj_t *screen) {
	for (int i = 0; i < screen_gen_count; i++) {
		if (screen_gens[i].screen != screen) {
			continue;
		}
		if (screen_gens[i].generation == palette_generation) {
			return false;
		}
		screen_gens[i].generation = palette_generation;
		return true;
	}

	if (screen_gen_count == screen_gen_capacity) {
		int wanted = screen_gen_capacity ? screen_gen_capacity * 2 : 32;
		struct screen_generation *grown = realloc(screen_gens, (size_t)wanted * sizeof(*grown));
		if (!grown) {
			return true;
		}
		screen_gens = grown;
		screen_gen_capacity = wanted;
	}

	screen_gens[screen_gen_count].screen = screen;
	screen_gens[screen_gen_count].generation = palette_generation;
	screen_gen_count++;
	return false;
}

// One tree, refreshed against the styles it carries. LV_STYLE_PROP_ANY takes
// the object's own properties and recurses into its children.
static void refresh_tree(lv_obj_t *obj) {
	if (obj) {
		lv_obj_refresh_style(obj, LV_PART_ANY, LV_STYLE_PROP_ANY);
	}
}

void theme_notify_screen_shown(lv_obj_t *screen) {
	if (screen && screen_is_stale(screen)) {
		refresh_tree(screen);
	}
}

// Repaints after a palette change: the page on screen and the three layers the
// status bar, the player sheet and the popups live on, then the callbacks,
// which catch what cannot be expressed as a shared style -- an icon recoloured
// at runtime, the blurred artwork behind the controls. Those run for every
// page, on screen or not, and cost about as much as one frame in total.
static bool refreshing_all;

// A refresh callback that changes the palette again -- the player's theme
// refresh asks for its cover, and a cover result hands its accent back here
// -- must not walk the whole interface a second time from inside the first
// walk: the outer walk is already repainting against the new styles, and a
// nested one is how a track change turns into a refresh loop. The palette is
// still rebuilt and pushed into the styles by the caller; only the walk is
// dropped.
static void refresh_all(void) {
	if (refreshing_all) {
		return;
	}
	refreshing_all = true;
	palette_generation++;

	refresh_radii();

	lv_obj_t *screen = lv_screen_active();
	screen_is_stale(screen);
	refresh_tree(screen);
	refresh_tree(lv_layer_top());
	refresh_tree(lv_layer_sys());
	refresh_tree(lv_layer_bottom());

	for (int i = 0; i < refresh_cb_count; i++) {
		refresh_cbs[i]();
	}
	refreshing_all = false;
}

void theme_toggle(void) {
	// Dark <-> light as before; metro has no opposite, so it lands on dark.
	theme_set_mode(theme_mode == THEME_MODE_DARK ? THEME_MODE_LIGHT : THEME_MODE_DARK);
}

void theme_set_accent(int index) {
	if (index < 0 || index >= THEME_ACCENT_COUNT) {
		index = 0;
	}
	accent_index = index;
	palette_dark.accent = ACCENT_COLORS[index];
	palette_light.accent = ACCENT_COLORS[index];
	rebuild_active(); // the tint is drawn from the accent, so it moves with it
	apply_palette();

	config_set_int("ui", "accent", index);
	config_save();

	bootlogo_follow(active->dark, accent_index);

	refresh_all();
}

bool theme_highlight_from_cover(void) { return highlight_from_cover; }

void theme_set_highlight_from_cover(bool on) {
	if (highlight_from_cover == on) {
		return;
	}
	highlight_from_cover = on;
	rebuild_active();
	apply_palette();

	config_set_bool("ui", "highlight_from_cover", on);
	config_save();

	refresh_all();
}

// The player's Cover colour switch: lets the same handed-over accent drive the
// palette while it is on. Session state only, like the accent itself.
void theme_set_cover_accent_enabled(bool on) {
	if (cover_accent_enabled == on) {
		return;
	}
	cover_accent_enabled = on;
	if (!cover_accent_valid || !cover_accent_rgb) {
		return;
	}
	rebuild_active();
	apply_palette();
	refresh_all();
}

// Hands the palette a sleeve's accent, or takes it away. Deliberately the
// one place that does neither of the persisting things a setting change
// does -- no config_save(), no bootlogo_follow() -- because this moves with
// every track: writing it to the card and repainting a logo nobody is
// looking at, per song, is cost with nothing behind it. An unchanged colour
// (or clearing what is already clear) emits no refresh at all, and while the
// setting is off the colour is only remembered, so switching it on applies
// the sleeve already up instead of waiting for the next track.
void theme_set_cover_accent(uint32_t rgb) {
	// Shared contrast helper: a dark/dull handover is normalised, and a truly
	// grey one becomes 0 so the active theme falls back to its own accent.
	rgb = cover_accent_normalize(rgb);
	if (rgb && cover_accent_valid && cover_accent_rgb == rgb) {
		return;
	}
	if (!rgb && !cover_accent_valid) {
		return;
	}
	cover_accent_valid = rgb != 0;
	cover_accent_rgb = rgb;
	if (!highlight_from_cover && !cover_accent_enabled) {
		return;
	}
	rebuild_active();
	apply_palette();
	refresh_all();
}

void theme_clear_cover_accent(void) { theme_set_cover_accent(0); }

bool theme_dynamic_tint(void) { return dynamic_tint; }

void theme_set_dynamic_tint(bool on) {
	if (dynamic_tint == on) {
		return;
	}
	dynamic_tint = on;
	rebuild_active();
	apply_palette();

	config_set_bool("ui", "dynamic_tint", on);
	config_save();

	refresh_all();
}

bool theme_amoled_black(void) { return amoled_black; }

void theme_set_amoled_black(bool on) {
	if (amoled_black == on) {
		return;
	}
	amoled_black = on;
	rebuild_active();
	apply_palette();

	config_set_bool("ui", "amoled_black", on);
	config_save();

	refresh_all();
}
