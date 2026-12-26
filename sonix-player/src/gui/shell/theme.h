#ifndef THEME_H
#define THEME_H

#include <stdbool.h>

#include "lvgl/lvgl.h"

// The handful of colours the whole UI is built from. Three presets (dark,
// light and metro) live in theme.c; everything on screen pulls from the
// active one.
typedef struct {
	lv_color_t screen_bg;	   // page background
	lv_color_t surface;		   // list rows, cards
	lv_color_t surface_pressed; // the same, while a finger is on it
	lv_color_t panel;		   // the player's control block
	lv_color_t cover_bg;	   // behind the artwork, when a track has none
	lv_color_t text_primary;
	lv_color_t text_secondary;
	lv_color_t accent;		   // the blue used for active things
	bool dark;
} theme_palette_t;

// Shared styles. Widgets add these instead of setting colours themselves,
// which is what makes switching themes a one-liner: update the style, LVGL
// repaints everything using it.
extern lv_style_t theme_style_screen;
extern lv_style_t theme_style_panel;
extern lv_style_t theme_style_card;
extern lv_style_t theme_style_card_pressed;
extern lv_style_t theme_style_text;
extern lv_style_t theme_style_text_dim;
extern lv_style_t theme_style_icon;
extern lv_style_t theme_style_switch;
extern lv_style_t theme_style_switch_checked; // image_recolor for monochrome icons

// A plain accent-coloured fill. Anything that has to follow the accent colour
// without the page repainting it adds this instead of setting the colour by
// hand: the sliders' filled part, the pill buttons. A hand-set colour is a
// snapshot -- it keeps whichever accent was live when the page was built, and
// does not follow a later change.
extern lv_style_t theme_style_accent_bg;

// The unfilled part of a slider's track: the secondary text colour at low
// opacity, which reads as a quiet groove on both palettes.
extern lv_style_t theme_style_slider_track;

// Anything that can't be expressed as a style -- an icon recoloured at runtime,
// the blurred artwork behind the controls -- registers a callback here and gets
// called after every switch.
typedef void (*theme_refresh_cb_t)(void);
void theme_register_refresh(theme_refresh_cb_t cb);

// The ring that tells a slider's knob from what is behind it. In the dark
// theme a hairline of black is plenty; in the light one the cards are nearly
// white too, so a white knob needs a real grey outline not to vanish into
// them. Call it when the slider is built and from the page's theme-refresh
// callback -- the colour depends on the theme in force.
void theme_apply_slider_knob(lv_obj_t *slider);

// Builds the shared styles. Call once, before any screen is created.
void theme_init(void);

// Call with the page about to be put on screen. A theme, accent or tint change
// walks only the page the user is looking at; this is what walks a page that
// was hidden when the palette moved, and does nothing when it was not.
void theme_notify_screen_shown(lv_obj_t *screen);

const theme_palette_t *theme(void);
bool theme_is_dark(void);

// The four presets. Metro is the black Metro look (dark = true in its
// palette, accent fixed at #0078D7); dark and light keep their accents.
// SimpleDark is the compile-time dark look with roomy gaps and 24 px tiles.
#define THEME_MODE_DARK 0
#define THEME_MODE_LIGHT 1
#define THEME_MODE_METRO 2
#define THEME_MODE_SIMPLE_DARK 3
#define THEME_MODE_COUNT 4
#define THEME_SIMPLE_DARK_GAP 20

int theme_get_mode(void);
void theme_set_mode(int mode);
bool theme_is_metro(void);

// Automatic light/dark schedule (Appearance): when Dark or Light is the chosen
// base theme, the effective theme is light from 06:30 to 18:30 and dark from
// 18:30 to 06:30. Metro and SimpleDark ignore it, and the base choice stays
// stored in [ui] theme. Pure time/mode calculation for tests, then the live
// helpers.
bool theme_schedule_dark_at(int hour, int minute);
int theme_schedule_mode(int base_mode, bool auto_schedule, int hour, int minute);
bool theme_auto_schedule(void);
void theme_set_auto_schedule(bool on);
void theme_auto_tick(void);

// Corner radii. Metro is flat: every control corner is square, including
// controls that are circles in the other themes (LV_RADIUS_CIRCLE -> 0).
// theme_radius() scales any radius; theme_set_radius() also remembers the
// unthemed radius so existing objects follow a later theme switch.
int theme_radius(int radius);
int theme_circle_radius(void);
void theme_set_radius(lv_obj_t *obj, int radius, lv_style_selector_t selector);

// Switches between dark and light (metro goes to dark) and repaints the UI.
void theme_toggle(void);

// The accent colour, chosen from a fixed set of presets (Appearance > Accent
// colour): 0 blue (default), 1 orange, 2 yellow, 3 green, 4 purple, 5 pink.
// Applies to the dark and light palettes, persists in the config. Metro
// keeps its own #0078D7.
#define THEME_ACCENT_COUNT 6
lv_color_t theme_accent_preset(int index);
int theme_get_accent(void);
void theme_set_accent(int index);

// Picks a specific theme rather than flipping; no-op when already active.
void theme_set_dark(bool dark);

// The dynamic tint (Appearance > Dynamic tint): the neutral colours --
// backgrounds, cards, the status bar -- borrow the accent's hue, the way
// Material You colours a system from one seed. Each colour keeps its brightest
// channel, so a tinted surface stays at the level the preset put it at instead
// of drifting towards the accent's own; text and the monochrome icons are left
// alone entirely. Off by default, persists in the config.
bool theme_dynamic_tint(void);
void theme_set_dynamic_tint(bool on);

// AMOLED black (Appearance): makes the dark themes' page background pure
// #000000. Off by default, persisted in [ui] amoled_black. Light themes are
// unaffected; Metro is already black. Dynamic tint never lifts it off black.
bool theme_amoled_black(void);
void theme_set_amoled_black(bool on);

// Highlight from cover (Appearance, when its switch exists): the accent the
// whole UI wears follows the playing sleeve's derived colour
// (cover_accent_of()) instead of the preset one. Off by default
// ([ui] highlight_from_cover), and a cover with no colour to give -- grey, or
// none at all -- falls back to the normal accent, in every mode including
// Metro. The override itself is session state, not a setting: setting or
// clearing it never writes the config and never repaints the boot logo, and
// it is a no-op (no refresh) while the setting is off or nothing changed, so
// a track change cannot bounce a refresh of its own around the player.
bool theme_highlight_from_cover(void);
void theme_set_highlight_from_cover(bool on);
void theme_set_cover_accent_enabled(bool on); // player's Cover colour switch; session only
void theme_set_cover_accent(uint32_t rgb); // 0xRRGGBB; 0 clears, like theme_clear_cover_accent()
void theme_clear_cover_accent(void);

#endif // THEME_H
