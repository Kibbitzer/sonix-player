#include "gridpage.h"

#include "src/gui/nowplaying/miniplayer.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl/lvgl.h"

#include "src/gui/nowplaying/coverflow.h"
#include "src/gui/nowplaying/cover.h"
#include "src/gui/nowplaying/coverloader.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/settings/rageos.h"
#include "src/gui/shell/main_menu.h"
#include "src/gui/shell/rageos_ui.h"
#include "src/gui/shell/motion.h"
#include "src/gui/shell/pulldown.h"
#include "src/gui/shell/scrolltext.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/theme.h"
#include "src/system/core/config.h"
#include "src/system/core/lang.h"
#include "src/system/device/power.h"
#include "src/system/device/usb.h"

#define GRID_GAP 14
#define TILE_RADIUS 12 // Adwaita card radius
#define SIMPLE_DARK_TILE_RADIUS 24
#define SIMPLE_DARK_CAPTION_INSET 6
#define SIMPLE_DARK_SUBMENU_ICON_HEIGHT 86
#define TILE_PADDING 8

// Reuse the same drag guards as every tile tap, so a swipe across the text
// menu is never taken for a click.
static bool not_a_tap(void) {
	return player_sheet_drag_active() || switcher_back_drag_active() || coverflow_drag_active() || pulldown_active();
}

static void unavailable_cb(lv_event_t *e) {
	if (not_a_tap()) {
		return; // this was a swipe across the tile, not a tap on it
	}

	const char *label = lv_event_get_user_data(e);
	char message[160];

	// tr() on the way in as well: what is stored on the tile is the tag, and
	// the message has to name the tile the way the tile does.
	lv_snprintf(message, sizeof(message), tr("grid_not_yet_available"), tr(label));
	gui_notify_popup(message);
}

static void action_cb(lv_event_t *e) {
	if (not_a_tap()) {
		return; // a swipe, not a tap
	}

	void (*action)(void) = (void (*)(void))lv_event_get_user_data(e);
	action();
}

// The two children add_tile() puts on every tile, in the order it makes them.
// Child 0 is the icon's container, which stretches over the space above the
// caption and centres the image in it; child 1 is the caption itself.
// A text-menu line has the word at child 0 and the subtitle at child 1.
#define TILE_ICON_CHILD 0
#define TILE_LABEL_CHILD 1
#define TILE_TEXT_WORD_CHILD 0
#define TILE_TEXT_SUB_CHILD 1
#define TILE_TEXT_LABEL_CHILD TILE_TEXT_WORD_CHILD

static lv_obj_t *tile_icon(lv_obj_t *tile) {
	lv_obj_t *box = lv_obj_get_child(tile, TILE_ICON_CHILD);
	return box ? lv_obj_get_child(box, 0) : NULL;
}

// Metro tile colours, applied by position within the grid. Flat fills only:
// no texture, shadow or gradient, which is what keeps a tile cheap to draw.
static const lv_color_t METRO_TILE_COLORS[] = {
	LV_COLOR_MAKE(0x00, 0x78, 0xD7), // blue
	LV_COLOR_MAKE(0x00, 0xB2, 0x94), // green
	LV_COLOR_MAKE(0xF7, 0x63, 0x0C), // orange
	LV_COLOR_MAKE(0x87, 0x64, 0xB8), // purple
	LV_COLOR_MAKE(0x00, 0xAB, 0xA9), // teal
	LV_COLOR_MAKE(0xE8, 0x11, 0x23), // red
	LV_COLOR_MAKE(0xD8, 0x00, 0x73), // magenta
	LV_COLOR_MAKE(0x49, 0x82, 0x05), // lime
};
#define METRO_TILE_COLOR_COUNT (sizeof(METRO_TILE_COLORS) / sizeof(METRO_TILE_COLORS[0]))

// SimpleDark's compile-time icon set: the supplied coloured gradient glyphs
// replace the original/metro artwork while the theme is selected. Each row
// names both icon-style sources, so SimpleDark keeps its own artwork whether
// the Main menu icons setting is Original or Metro.
static const struct {
	const lv_image_dsc_t *original;
	const lv_image_dsc_t *metro;
	const lv_image_dsc_t *simple;
} simple_icons[] = {
	{&icon_menu_music, &icon_menu_metro_music, &icon_home_music},
	{&icon_menu_streaming, &icon_menu_metro_streaming, &icon_simpledark_streaming},
	{&icon_menu_wireless, &icon_menu_metro_wireless, &icon_home_wireless},
	{&icon_menu_audiobooks, &icon_menu_metro_audiobooks, &icon_home_audiobooks},
	{&icon_menu_more, &icon_menu_metro_more, &icon_home_more},
	{&icon_menu_settings, &icon_menu_metro_settings, &icon_home_settings},
	{&icon_menu_all, &icon_menu_metro_all, &icon_simpledark_all_tracks},
	{&icon_menu_album, &icon_menu_metro_album, &icon_simpledark_albums},
	{&icon_menu_artist, &icon_menu_metro_artist, &icon_simpledark_artists},
	{&icon_menu_album_artist, &icon_menu_metro_album_artist, &icon_simpledark_album_artists},
	{&icon_menu_genre, &icon_menu_metro_genre, &icon_simpledark_genres},
	{&icon_menu_year, &icon_menu_metro_year, &icon_simpledark_years},
	{&icon_menu_favourites, &icon_menu_metro_favourites, &icon_simpledark_favourites},
	{&icon_menu_most_played, &icon_menu_metro_most_played, &icon_simpledark_most_played},
	{&icon_menu_playlist, &icon_menu_metro_playlist, &icon_simpledark_playlists},
	{&icon_menu_explorer, &icon_menu_metro_explorer, &icon_simpledark_browse},
	{&icon_menu_wifi_settings, &icon_menu_metro_wifi_settings, &icon_simpledark_wi_fi},
	{&icon_menu_bluetooth, &icon_menu_metro_bluetooth, &icon_simpledark_bluetooth},
	{&icon_menu_airplay, &icon_menu_metro_airplay, &icon_simpledark_airplay},
	{&icon_menu_wifi_transfer, &icon_menu_metro_wifi_transfer, &icon_simpledark_transfer},
	{&icon_menu_sonixlink, &icon_menu_metro_sonixlink, &icon_simpledark_sonixlink},
	{&icon_menu_dlna, &icon_menu_metro_dlna, &icon_simpledark_dlna},
	{&icon_menu_audiobook_library, &icon_menu_metro_audiobook_library, &icon_simpledark_library},
	{&icon_menu_audiobook_series, &icon_menu_metro_audiobook_series, &icon_simpledark_series},
	{&icon_menu_audiobook_author, &icon_menu_metro_audiobook_author, &icon_simpledark_authors},
	{&icon_menu_audiobook_continue, &icon_menu_metro_audiobook_continue, &icon_simpledark_continue},
	{&icon_menu_dac, &icon_menu_metro_dac, &icon_simpledark_dac},
	{&icon_menu_books, &icon_menu_metro_books, &icon_simpledark_books},
	{&icon_menu_gearboy, &icon_menu_metro_gearboy, &icon_simpledark_gearboy},
	{&icon_menu_file_explorer, &icon_menu_metro_file_explorer, &icon_simpledark_file_manager},
	{&icon_menu_flappy_bird, &icon_menu_metro_flappy_bird, &icon_simpledark_flappy_bird},
	{&icon_menu_metronome, &icon_menu_metro_metronome, &icon_simpledark_metronome},
	{&icon_menu_tidal, &icon_menu_metro_tidal, &icon_simpledark_tidal},
	{&icon_menu_qobuz, &icon_menu_metro_qobuz, &icon_simpledark_qobuz},
	{&icon_menu_radio, &icon_menu_metro_radio, &icon_simpledark_radio},
	{&icon_menu_podcast, &icon_menu_metro_podcast, &icon_simpledark_podcasts},
};

static bool simple_dark_mode(void) { return theme_get_mode() == THEME_MODE_SIMPLE_DARK; }

static int grid_gap_now(void) { return simple_dark_mode() ? THEME_SIMPLE_DARK_GAP : GRID_GAP; }

static int grid_padding_now(const gui_config_t *cfg) {
	return simple_dark_mode() ? THEME_SIMPLE_DARK_GAP : cfg->padding;
}

// Divide whole pixels between the tracks so SimpleDark has the same gap on
// both edges even when the grid's available size is not evenly divisible.
static int track_extent(int available, int tracks, int gap, int index, bool simple) {
	int total = available - (tracks - 1) * gap;
	return simple ? total * (index + 1) / tracks - total * index / tracks : total / tracks;
}

static const lv_image_dsc_t *simple_icon_for(const lv_image_dsc_t *art) {
	if (!art) {
		return NULL;
	}
	for (size_t i = 0; i < sizeof(simple_icons) / sizeof(simple_icons[0]); i++) {
		if (simple_icons[i].original == art || simple_icons[i].metro == art) {
			return simple_icons[i].simple;
		}
	}
	return NULL;
}

// What paint_tile() needs to repaint a tile later is its index, whether it
// is a not-yet-available tile, whether its icon is a monochrome bitmap to
// recolour (grid_entry_t.mono_icon) and whether its colours must be kept
// (grid_entry_t.keep_color). The tile button carries no other user data, so
// all of it rides there: index + 1 in the low bits, the flags in the top bits
// (0 remaining means "unset", painted by position in the grid).
#define TILE_FLAG_BIT(bit) ((uintptr_t)1 << (sizeof(uintptr_t) * 8 - (bit)))
#define TILE_UNAVAILABLE_FLAG TILE_FLAG_BIT(1)
#define TILE_MONO_FLAG TILE_FLAG_BIT(2)
#define TILE_KEEP_COLOR_FLAG TILE_FLAG_BIT(3)
#define TILE_TEXT_FLAG TILE_FLAG_BIT(4)
#define TILE_FLAGS_MASK (TILE_UNAVAILABLE_FLAG | TILE_MONO_FLAG | TILE_KEEP_COLOR_FLAG | TILE_TEXT_FLAG)

// Whether tiled pages are drawn as lines of text (Appearance > Text menu).
// Stored as [ui] text_menu.
static int text_menu_cached = -1;

bool gridpage_text_menu(void) {
	if (text_menu_cached < 0) {
		text_menu_cached = config_get_bool("ui", "text_menu", false) ? 1 : 0;
	}
	return text_menu_cached != 0;
}

// (Re)paints one tile for the theme in force. Colours are set explicitly in
// both modes -- surface/surface_pressed outside metro, the tile colour
// (pressed keeps it, so the tile does not flash grey under a finger) inside
// it -- so the same call walks a tile back from metro to dark/light when the
// refresh callback runs on a switch.
static bool grid_is_rage_home(lv_obj_t *grid);
static bool rage_home_wanted(lv_obj_t *grid);

static void paint_tile(lv_obj_t *tile, int index, bool unavailable, bool mono_icon, bool keep_color, bool text) {
	if (text) {
		lv_obj_t *sub = lv_obj_get_child(tile, TILE_TEXT_SUB_CHILD);
		lv_obj_set_style_bg_opa(tile, LV_OPA_TRANSP, 0);
		lv_obj_set_style_bg_opa(tile, LV_OPA_TRANSP, LV_STATE_PRESSED);
		lv_obj_set_style_text_color(tile, unavailable ? theme()->text_secondary : theme()->text_primary, 0);
		lv_obj_set_style_text_color(tile, theme()->accent, LV_STATE_PRESSED);
		if (sub) {
			lv_obj_set_style_text_color(sub, theme()->text_secondary, 0);
		}
		return;
	}
	if (grid_is_rage_home(lv_obj_get_parent(tile))) {
		lv_obj_t *icon = tile_icon(tile);
		lv_obj_set_style_radius(tile, RAGEOS_TILE_RADIUS, 0);
		lv_obj_set_style_bg_color(tile, RAGEOS_COLOR_CARD, 0);
		lv_obj_set_style_bg_color(tile, RAGEOS_COLOR_CARD_PRESS, LV_STATE_PRESSED);
		bool recolor = mono_icon && !keep_color;
		lv_obj_set_style_image_recolor(icon, RAGEOS_COLOR_ACCENT, 0);
		lv_obj_set_style_image_recolor_opa(icon, recolor ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
		lv_obj_set_style_text_color(lv_obj_get_child(tile, TILE_LABEL_CHILD), RAGEOS_COLOR_TEXT, 0);
		lv_obj_t *sub = lv_obj_get_child(tile, 2);
		if (sub) {
			lv_obj_set_style_text_color(sub, RAGEOS_COLOR_SUBTEXT, 0);
		}
		return;
	}
	bool metro = theme_is_metro();

	lv_color_t bg = theme()->surface;
	lv_color_t pressed = theme()->surface_pressed;
	lv_color_t fg = unavailable ? theme()->text_secondary : theme()->text_primary;
	if (metro) {
		lv_color_t colour = METRO_TILE_COLORS[index % (int)METRO_TILE_COLOR_COUNT];
		bg = colour;
		pressed = colour;
		fg = unavailable ? theme()->text_secondary : lv_color_white();
	}

	theme_set_radius(tile, simple_dark_mode() ? SIMPLE_DARK_TILE_RADIUS : TILE_RADIUS, 0);
	lv_obj_set_style_bg_color(tile, bg, 0);
	lv_obj_set_style_bg_color(tile, pressed, LV_STATE_PRESSED);

	// The glyph is recoloured white on metro so it reads on any tile colour.
	// Outside metro a monochrome bitmap (mono_icon) has no colours to keep, so
	// it takes the caption's colour instead -- white on the light surface
	// would vanish; other artwork keeps its own colours (recolour fully off).
	// keep_color keeps multicolour artwork intact on metro too.
	lv_obj_t *icon = tile_icon(tile);
	bool recolor = !keep_color && (metro || mono_icon);
	lv_obj_set_style_image_recolor(icon, metro ? lv_color_white() : fg, 0);
	lv_obj_set_style_image_recolor_opa(icon, recolor ? LV_OPA_COVER : LV_OPA_TRANSP, 0);

	lv_obj_set_style_text_color(lv_obj_get_child(tile, TILE_LABEL_CHILD), fg, 0);
}

// Every grid gridpage_build() made, so a theme or icon-style switch can
// repaint tiles on pages that are not on screen. Grids are built once at
// startup and never deleted, so the list only grows by a handful of entries.
// Each keeps a copy of its current entries for re-selecting icons by style;
// callers often pass an automatic array from their init function.
// One end of a word's flight between its line and a heading.
typedef struct {
	int32_t x, y;	// top left of the line, on the screen
	int32_t scale; // of the heading's face, 256 at full size
	int32_t opa;
} fly_end_t;

typedef struct {
	lv_obj_t *grid;
	grid_entry_t *entries;
	int count;
	gui_config_t *cfg;
	int columns;
	int rows;
	bool clear_corner_buttons;
	// Text menu state.
	lv_obj_t *head; // the giant heading, on the grid's screen
	lv_obj_t *title; // the page title this file hid, or NULL
	int pad;		 // the grid's own padding, for the way back to tiles
	int top;		 // where the grid starts on its page as tiles
	bool scrolls;	 // whether it scrolled as tiles
	bool is_text;
	bool simple;	 // layout built in SimpleDark's roomy geometry
	bool rage_home;	 // Home is drawn as Rage-os cards (Home screen toggle)
	// The word of this page that grew into a heading, for the way back: where
	// that heading stood, in which face (see fly_end_t).
	lv_obj_t *back_tile;
	fly_end_t back_from;
	const lv_font_t *back_font;
} tile_grid_t;

static tile_grid_t *tile_grids;
static int tile_grid_count;
static int tile_grid_capacity;

// Which artwork an entry shows in the current Main menu icons style, and the
// matching recolour flags. Multicolour originals keep their colours on metro
// tiles; Metro glyphs are white monochrome bitmaps recoloured by paint_tile().
static const lv_image_dsc_t *entry_icon(const grid_entry_t *entry, bool *mono_icon, bool *keep_color) {
	if (simple_dark_mode()) {
		const lv_image_dsc_t *simple = simple_icon_for(entry->icon);
		if (simple) {
			*mono_icon = false;
			*keep_color = true;
			return simple;
		}
	}
	if (entry->metro_icon && main_menu_icon_theme() == ICON_THEME_METRO) {
		*mono_icon = true;
		*keep_color = false;
		return entry->metro_icon;
	}
	*mono_icon = entry->mono_icon;
	*keep_color = entry->keep_color || entry->metro_icon != NULL;
	return entry->icon;
}

static uintptr_t tile_mark(int index, bool unavailable, bool mono_icon, bool keep_color) {
	uintptr_t mark = (uintptr_t)(index + 1);
	if (unavailable) {
		mark |= TILE_UNAVAILABLE_FLAG;
	}
	if (mono_icon) {
		mark |= TILE_MONO_FLAG;
	}
	if (keep_color) {
		mark |= TILE_KEEP_COLOR_FLAG;
	}
	return mark;
}

static tile_grid_t *grid_slot(lv_obj_t *grid) {
	for (int i = 0; i < tile_grid_count; i++) {
		if (tile_grids[i].grid == grid) {
			return &tile_grids[i];
		}
	}
	if (tile_grid_count == tile_grid_capacity) {
		int wanted = tile_grid_capacity ? tile_grid_capacity * 2 : 8;
		tile_grid_t *grown = realloc(tile_grids, (size_t)wanted * sizeof(*grown));
		if (!grown) {
			fprintf(stderr, "gridpage: out of memory for tile grid %d\n", tile_grid_count + 1);
			return NULL;
		}
		tile_grids = grown;
		tile_grid_capacity = wanted;
	}
	tile_grid_t *slot = &tile_grids[tile_grid_count++];
	memset(slot, 0, sizeof(*slot));
	slot->grid = grid;
	return slot;
}

static tile_grid_t *tile_info(lv_obj_t *grid) {
	for (int i = 0; i < tile_grid_count; i++) {
		if (tile_grids[i].grid == grid) {
			return &tile_grids[i];
		}
	}
	return NULL;
}

// The Rage-os home card look is opt-in with [rageos] home_screen and only
// replaces the main menu tiles; SimpleDark keeps its own geometry/artwork.
static bool rage_home_wanted(lv_obj_t *grid) {
	return grid && main_menu_screen && lv_obj_get_parent(grid) == main_menu_screen &&
		   rageos_feature_get(RAGEOS_FEATURE_HOME_SCREEN) && !simple_dark_mode() && !gridpage_text_menu();
}

static bool grid_is_rage_home(lv_obj_t *grid) {
	tile_grid_t *t = tile_info(grid);
	return t && t->rage_home;
}

// SimpleDark's artwork is 128 px, which is right for the main menu on 480w but
// too large for a section tile or a 320 px screen. Fit it inside the tile's
// content box without clipping; other themes use the bitmaps at native size.
static void tile_fit_simple_icon(lv_obj_t *tile, lv_obj_t *icon, const lv_image_dsc_t *art, bool compact) {
	if (!tile || !icon || !art || art->header.w == 0 || !simple_dark_mode()) {
		if (icon && !(tile && grid_is_rage_home(lv_obj_get_parent(tile)))) {
			lv_image_set_scale(icon, LV_SCALE_NONE);
		}
		return;
	}
	int tw = lv_obj_get_width(tile);
	int th = lv_obj_get_height(tile);
	if (tw <= 0) {
		tw = (int)lv_obj_get_style_width(tile, 0);
	}
	if (th <= 0) {
		th = (int)lv_obj_get_style_height(tile, 0);
	}
	if (tw <= 0 || th <= 0) {
		return; // unassigned size; keep native size
	}
	int cap = compact ? SIMPLE_DARK_SUBMENU_ICON_HEIGHT : 128;
	int line_h = lv_font_get_line_height(&font_ui_24_bold);
	int max_w = tw - 2 * TILE_PADDING;
	int max_h = th - 2 * TILE_PADDING - 8 - 2 * line_h;
	int target = cap;
	if (max_w > 0 && max_w < target) {
		target = max_w;
	}
	if (max_h > 0 && max_h < target) {
		target = max_h;
	}
	if (target < 1) {
		target = 1;
	}
	lv_image_set_scale(icon, (uint32_t)(256 * target / art->header.w));
}

// ---------------------------------------------------------------------------
// The text menu
//
// Every tile becomes a line of large lower-case type with, in small capitals
// under it, what the page behind it holds; the page's name stands behind the
// list as a giant faded heading. Pages arrive word by word and leave by letting
// every word but the tapped one go.
// ---------------------------------------------------------------------------

#define TEXT_WORD_PX 46
#define TEXT_HEAD_PX 132
#define TEXT_LEFT 22
#define TEXT_GROW_MS 435
#define TEXT_SHRINK_MS 300

// Lower or upper case of UTF-8 text, for the scripts the menus are written in
// (Latin with its accents, Cyrillic, Greek left alone).
static void text_case(char *dst, size_t cap, const char *src, bool upper) {
	size_t o = 0;
	const unsigned char *p = (const unsigned char *)src;
	while (*p && o + 4 < cap) {
		uint32_t c;
		int n;
		if (*p < 0x80) {
			c = *p;
			n = 1;
		} else if ((*p & 0xE0) == 0xC0 && p[1]) {
			c = ((uint32_t)(*p & 0x1F) << 6) | (p[1] & 0x3F);
			n = 2;
		} else {
			// Three bytes and more: copied as they are.
			n = (*p & 0xF0) == 0xE0 ? 3 : (*p & 0xF8) == 0xF0 ? 4 : 1;
			for (int i = 0; i < n && p[i]; i++) {
				dst[o++] = (char)p[i];
			}
			p += n;
			continue;
		}
		p += n;
		if (upper) {
			if (c >= 'a' && c <= 'z') c -= 32;
			else if (c >= 0xE0 && c <= 0xFE && c != 0xF7) c -= 32;
			else if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) c &= ~1u;
			else if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) c = (c & 1) ? c : c - 1;
			else if (c >= 0x430 && c <= 0x44F) c -= 32;
			else if (c >= 0x450 && c <= 0x45F) c -= 80;
		} else {
			if (c >= 'A' && c <= 'Z') c += 32;
			else if (c >= 0xC0 && c <= 0xDE && c != 0xD7) c += 32;
			else if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) c |= 1;
			else if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) c = (c & 1) ? c + 1 : c;
			else if (c >= 0x410 && c <= 0x42F) c += 32;
			else if (c >= 0x400 && c <= 0x40F) c += 80;
		}
		if (c < 0x80) {
			dst[o++] = (char)c;
		} else {
			dst[o++] = (char)(0xC0 | (c >> 6));
			dst[o++] = (char)(0x80 | (c & 0x3F));
		}
	}
	dst[o] = 0;
}

static lv_font_t *text_word_font;
static lv_font_t *text_head_font;
static int text_font_family = -1;
static int text_font_weight = -1;
static bool text_font_hooked;

static void fly_land(void);
static void text_apply_fonts(tile_grid_t *t);

// Sets a text-menu label and applies the light horizontal scroll.
static void text_set_scrolling(lv_obj_t *label, const char *text) {
	if (!label) {
		return;
	}
	if (!text) {
		text = "";
	}
	if (strcmp(lv_label_get_text(label), text) != 0) {
		lv_label_set_text(label, text);
	}
	scrolltext_auto(label);
}

static void text_fonts_changed(void) {
	if (!text_word_font && !text_head_font) {
		return;
	}
	int family = fonts_family();
	int weight = fonts_weight();
	if (family == text_font_family && weight == text_font_weight) {
		return;
	}
	fly_land();
	lv_font_t *old_word = text_word_font;
	lv_font_t *old_head = text_head_font;
	text_word_font = fonts_preview_open(TEXT_WORD_PX);
	text_head_font = fonts_preview_open(TEXT_HEAD_PX);
	text_font_family = family;
	text_font_weight = weight;
	for (int g = 0; g < tile_grid_count; g++) {
		if (tile_grids[g].is_text) {
			text_apply_fonts(&tile_grids[g]);
		}
	}
	fonts_preview_close(old_word);
	fonts_preview_close(old_head);
}

static void text_fonts(void) {
	if (!text_font_hooked) {
		text_font_hooked = true;
		fonts_register_change(text_fonts_changed);
	}
	if (!text_word_font || !text_head_font) {
		if (text_word_font) {
			fonts_preview_close(text_word_font);
		}
		if (text_head_font) {
			fonts_preview_close(text_head_font);
		}
		text_word_font = fonts_preview_open(TEXT_WORD_PX);
		text_head_font = fonts_preview_open(TEXT_HEAD_PX);
		text_font_family = fonts_family();
		text_font_weight = fonts_weight();
	}
}

static const lv_font_t *text_word_face(void) {
	return text_word_font ? text_word_font : &font_ui_32;
}

static const lv_font_t *text_head_face(void) {
	return text_head_font ? text_head_font : &font_ui_72;
}

static void text_apply_fonts(tile_grid_t *t) {
	const lv_font_t *wf = text_word_face();
	const lv_font_t *hf = text_head_face();
	if (t->head) {
		lv_obj_set_style_text_font(t->head, hf, 0);
		lv_obj_set_height(t->head, lv_font_get_line_height(hf));
		scrolltext_auto(t->head);
	}
	uint32_t n = lv_obj_get_child_count(t->grid);
	for (uint32_t i = 0; i < n; i++) {
		lv_obj_t *line = lv_obj_get_child(t->grid, (int32_t)i);
		lv_obj_t *word = lv_obj_get_child(line, TILE_TEXT_WORD_CHILD);
		lv_obj_t *sub = lv_obj_get_child(line, TILE_TEXT_SUB_CHILD);
		if (word) {
			lv_obj_set_style_text_font(word, wf, 0);
			lv_obj_set_height(word, lv_font_get_line_height(wf));
			scrolltext_auto(word);
		}
		if (sub) {
			lv_obj_set_style_text_font(sub, &font_ui_14, 0);
			lv_obj_set_height(sub, lv_font_get_line_height(&font_ui_14));
			lv_obj_set_style_translate_y(sub, -lv_font_get_line_height(wf) / 7, 0);
		}
	}
}

static void text_x_cb(void *obj, int32_t v) { lv_obj_set_style_translate_x((lv_obj_t *)obj, v, 0); }
static void text_y_cb(void *obj, int32_t v) { lv_obj_set_style_translate_y((lv_obj_t *)obj, v, 0); }
static void text_opa_cb(void *obj, int32_t v) { lv_obj_set_style_text_opa((lv_obj_t *)obj, (lv_opa_t)v, 0); }

// A subtitle that is fading in on its own takes the line's opacity back when it
// is done.
static void text_sub_done_cb(lv_anim_t *a) {
	lv_obj_t *obj = a->var;
	if (obj && gui_obj_alive(obj)) {
		lv_obj_remove_local_style_prop(obj, LV_STYLE_TEXT_OPA, 0);
	}
}

static void text_rest(lv_obj_t *obj) {
	lv_anim_delete(obj, text_x_cb);
	lv_anim_delete(obj, text_y_cb);
	lv_anim_delete(obj, text_opa_cb);
	lv_obj_set_style_translate_x(obj, 0, 0);
	lv_obj_set_style_translate_y(obj, 0, 0);
	lv_obj_set_style_text_opa(obj, LV_OPA_COVER, 0);
}

static void text_anim(lv_obj_t *obj, lv_anim_exec_xcb_t cb, int32_t from, int32_t to, uint32_t delay, uint32_t ms,
					  lv_anim_path_cb_t path) {
	lv_anim_delete(obj, cb);
	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, obj);
	lv_anim_set_exec_cb(&a, cb);
	lv_anim_set_values(&a, from, to);
	lv_anim_set_delay(&a, delay);
	lv_anim_set_duration(&a, ms ? ms : 1);
	lv_anim_set_path_cb(&a, path);
	lv_anim_set_early_apply(&a, false);
	lv_anim_start(&a);
}

// --- A word on its way to being a heading, and back ---------------------------
//
// The word that was touched grows into the heading of the page it opens, and
// shrinks back into its line on the way back. One label on the top layer, in
// the heading's own face, drawn smaller until it lands.
static lv_obj_t *fly;
static lv_obj_t *fly_stands_for;
static bool fly_for_hidden; // put away with the hidden flag (a heading) or by its opacity (a word)
static fly_end_t fly_a, fly_b;

static void fly_cb(void *var, int32_t v) {
	lv_obj_t *obj = var;
	int32_t s = fly_a.scale + (fly_b.scale - fly_a.scale) * v / 1024;
	lv_obj_set_style_translate_x(obj, fly_a.x + (fly_b.x - fly_a.x) * v / 1024, 0);
	lv_obj_set_style_translate_y(obj, fly_a.y + (fly_b.y - fly_a.y) * v / 1024, 0);
	lv_obj_set_style_transform_scale(obj, s, 0);
	lv_obj_set_style_text_opa(obj, (lv_opa_t)(fly_a.opa + (fly_b.opa - fly_a.opa) * v / 1024), 0);
}

static void fly_land(void) {
	if (fly_stands_for && gui_obj_alive(fly_stands_for)) {
		if (fly_for_hidden) {
			lv_obj_set_hidden(fly_stands_for, false);
		} else {
			lv_obj_remove_local_style_prop(fly_stands_for, LV_STYLE_TEXT_OPA, 0);
		}
	}
	fly_stands_for = NULL;
	if (fly) {
		if (gui_obj_alive(fly)) {
			lv_anim_delete(fly, fly_cb);
			lv_obj_delete(fly);
		}
		fly = NULL;
	}
}

static void fly_done_cb(lv_anim_t *a) {
	(void)a;
	fly_land();
}

static void fly_start(const char *text, const lv_font_t *font, lv_color_t color, fly_end_t from, fly_end_t to,
					  uint32_t ms, lv_obj_t *stands_for, bool by_hiding) {
	fly_land();
	fly = lv_label_create(lv_layer_top());
	lv_obj_set_clickable(fly, false);
	lv_obj_set_pos(fly, 0, 0);
	lv_obj_set_style_text_font(fly, font, 0);
	lv_obj_set_style_text_color(fly, color, 0);
	lv_obj_set_style_transform_pivot_x(fly, 0, 0);
	lv_obj_set_style_transform_pivot_y(fly, 0, 0);
	lv_label_set_text(fly, text);
	lv_obj_move_to_index(fly, 0); // under the status bar and the chevron
	fly_a = from;
	fly_b = to;
	fly_stands_for = stands_for;
	fly_for_hidden = by_hiding;
	if (stands_for) {
		if (by_hiding) {
			lv_obj_set_hidden(stands_for, true);
		} else {
			lv_obj_set_style_text_opa(stands_for, LV_OPA_TRANSP, 0);
		}
	}
	fly_cb(fly, 0);
	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, fly);
	lv_anim_set_exec_cb(&a, fly_cb);
	lv_anim_set_values(&a, 0, 1024);
	lv_anim_set_duration(&a, ms);
	lv_anim_set_path_cb(&a, motion_path_quad_out);
	lv_anim_set_completed_cb(&a, fly_done_cb);
	lv_anim_start(&a);
}

// The word that has just been touched, until the page it opens has asked for
// it (or has turned out not to be a page at all).
static struct {
	bool waiting;
	char text[160];
	int32_t x, y;
	tile_grid_t *slot;
	lv_obj_t *tile;
} text_touched;

static void text_fly_to(lv_obj_t *head, int opa) {
	if (!text_touched.waiting) {
		return;
	}
	text_touched.waiting = false;
	if (!head || lv_obj_is_hidden(head) || !text_word_font) {
		return;
	}
	const lv_font_t *font = lv_obj_get_style_text_font(head, 0);
	lv_obj_update_layout(lv_obj_get_screen(head));
	lv_area_t at;
	lv_obj_get_coords(head, &at);
	int32_t small = 256 * lv_font_get_line_height(text_word_font) / LV_MAX(lv_font_get_line_height(font), 1);
	fly_end_t from = {text_touched.x, text_touched.y, LV_MIN(small, 256), 255};
	fly_end_t to = {at.x1, at.y1, 256, opa};
	tile_grid_t *t = text_touched.slot;
	if (t) {
		t->back_tile = text_touched.tile;
		t->back_from = to;
		t->back_font = font;
	}
	fly_start(lv_label_get_text(head), font, theme()->text_primary, from, to, TEXT_GROW_MS, head, true);
}

// Everything of a text page back where it rests, whatever was moving.
static void text_settle(tile_grid_t *t) {
	if (t->head && gui_obj_alive(t->head)) {
		text_rest(t->head);
	}
	uint32_t n = lv_obj_get_child_count(t->grid);
	for (uint32_t i = 0; i < n; i++) {
		lv_obj_t *tile = lv_obj_get_child(t->grid, (int32_t)i);
		text_rest(tile);
		lv_obj_t *sub = lv_obj_get_child(tile, TILE_TEXT_SUB_CHILD);
		if (sub) {
			lv_anim_delete(sub, text_opa_cb);
			lv_obj_remove_local_style_prop(sub, LV_STYLE_TEXT_OPA, 0);
		}
	}
}

// What the page behind a line holds, as a line of capitals: the names of its
// own entries, when it is a tiled page, or its tile labels when it has none.
static void text_append_upper(char *out, size_t cap, size_t *used, const char *text) {
	if (!text || !text[0] || *used >= cap) {
		return;
	}
	char up[96];
	text_case(up, sizeof(up), text, true);
	if (!up[0]) {
		return;
	}
	int wrote = snprintf(out + *used, cap - *used, "%s%s", *used ? "  " : "", up);
	if (wrote < 0 || (size_t)wrote >= cap - *used) {
		return;
	}
	*used += (size_t)wrote;
}

static void text_subtitle(lv_obj_t *line, char *out, size_t cap) {
	out[0] = 0;
	lv_obj_t *word = lv_obj_get_child(line, TILE_TEXT_WORD_CHILD);
	lv_obj_t **target = word ? lv_obj_get_user_data(word) : NULL;
	if (!target || !*target) {
		return;
	}
	tile_grid_t *dest = NULL;
	for (int g = 0; g < tile_grid_count; g++) {
		if (tile_grids[g].grid && lv_obj_get_parent(tile_grids[g].grid) == *target) {
			dest = &tile_grids[g];
			break;
		}
	}
	if (!dest) {
		return;
	}
	size_t used = 0;
	if (dest->entries && dest->count > 0) {
		int n = dest->count < 6 ? dest->count : 6;
		for (int i = 0; i < n; i++) {
			const char *tag = dest->entries[i].label;
			if (tag) {
				text_append_upper(out, cap, &used, tr(tag));
			}
		}
		return;
	}
	uint32_t n = lv_obj_get_child_count(dest->grid);
	for (uint32_t i = 0; i < n && i < 6; i++) {
		lv_obj_t *tile = lv_obj_get_child(dest->grid, (int32_t)i);
		if (!tile) {
			continue;
		}
		uintptr_t mark = (uintptr_t)lv_obj_get_user_data(tile);
		lv_obj_t *label = lv_obj_get_child(tile, (mark & TILE_TEXT_FLAG) ? TILE_TEXT_WORD_CHILD : TILE_LABEL_CHILD);
		if (label) {
			text_append_upper(out, cap, &used, lv_label_get_text(label));
		}
	}
}

static void text_line_subtitle(lv_obj_t *line) {
	lv_obj_t *sub = lv_obj_get_child(line, TILE_TEXT_SUB_CHILD);
	if (!sub) {
		return;
	}
	uintptr_t mark = (uintptr_t)lv_obj_get_user_data(line);
	char buf[160];
	if (mark & TILE_UNAVAILABLE_FLAG) {
		buf[0] = 0;
	} else {
		text_subtitle(line, buf, sizeof(buf));
	}
	text_set_scrolling(sub, buf);
	if (buf[0]) {
		lv_obj_set_hidden(sub, false);
	} else {
		lv_obj_set_hidden(sub, true);
	}
}

static tile_grid_t *text_grid_on(lv_obj_t *screen) {
	for (int i = 0; i < tile_grid_count; i++) {
		tile_grid_t *t = &tile_grids[i];
		if (t->is_text && lv_obj_get_parent(t->grid) == screen && !lv_obj_is_hidden(t->grid)) {
			return t;
		}
	}
	return NULL;
}

// The words of a page arriving one after another from the right.
static void text_arrive_in_turn(tile_grid_t *t) {
	uint32_t n = lv_obj_get_child_count(t->grid);
	if (t->head && gui_obj_alive(t->head)) {
		lv_obj_set_style_text_opa(t->head, LV_OPA_TRANSP, 0);
		text_anim(t->head, text_opa_cb, 0, 255, 0, 220, motion_path_quad_out);
	}
	for (uint32_t i = 0; i < n; i++) {
		lv_obj_t *tile = lv_obj_get_child(t->grid, (int32_t)i);
		lv_obj_set_style_translate_x(tile, 36, 0);
		lv_obj_set_style_text_opa(tile, LV_OPA_TRANSP, 0);
		text_anim(tile, text_x_cb, 36, 0, i * 20, 220, motion_path_quad_out);
		text_anim(tile, text_opa_cb, 0, 255, i * 20, 220, motion_path_quad_out);
	}
}

// A tap in the text menu: the other words go first, then the tap is passed on
// to what the tile does. `text_replay` marks that second, real click.
static lv_timer_t *text_leave_timer;
static lv_obj_t *text_leave_tile;
static bool text_replay;

static void text_leave_cb(lv_timer_t *timer) {
	(void)timer;
	text_leave_timer = NULL; // one shot
	lv_obj_t *tile = text_leave_tile;
	text_leave_tile = NULL;
	if (!tile || !gui_obj_alive(tile)) {
		text_touched.waiting = false;
		return;
	}
	lv_obj_t *grid = lv_obj_get_parent(tile);
	lv_obj_t *screen = lv_obj_get_parent(grid);
	if (lv_screen_active() != screen) {
		text_touched.waiting = false;
		return;
	}
	text_replay = true;
	lv_obj_send_event(tile, LV_EVENT_CLICKED, NULL);
	text_replay = false;
	text_touched.waiting = false; // a page that wanted the word has taken it
	// A tile that did not leave the page (a toast, a dialog): the words return.
	tile_grid_t *t = tile_info(grid);
	if (t && gui_obj_alive(grid) && lv_screen_active() == screen) {
		text_settle(t);
	}
}

static void text_click_cb(lv_event_t *e) {
	if (text_replay || !gridpage_text_menu() || !motion_enabled()) {
		return; // straight on to the tile's own callback
	}
	lv_obj_t *tile = lv_event_get_current_target(e);
	lv_event_stop_processing(e);
	if (not_a_tap() || text_leave_timer) {
		return;
	}
	lv_obj_t *grid = lv_obj_get_parent(tile);
	tile_grid_t *t = tile_info(grid);
	// On the first page the other words are simply gone; on a page with a
	// heading they and the heading thin out first.
	uint32_t leave = t && t->head ? 133 : 0;
	uint32_t n = lv_obj_get_child_count(grid);
	for (uint32_t i = 0; i < n; i++) {
		lv_obj_t *other = lv_obj_get_child(grid, (int32_t)i);
		if (other == tile) {
			continue;
		}
		if (leave) {
			text_anim(other, text_opa_cb, 255, 0, 0, leave, lv_anim_path_linear);
		} else {
			lv_obj_set_style_text_opa(other, LV_OPA_TRANSP, 0);
		}
	}
	if (t && t->head) {
		text_anim(t->head, text_opa_cb, 255, 0, 0, 83, lv_anim_path_linear);
	}
	lv_obj_t *sub = lv_obj_get_child(tile, TILE_TEXT_SUB_CHILD);
	if (sub) {
		lv_obj_set_style_text_opa(sub, LV_OPA_TRANSP, 0);
	}
	lv_obj_t *word = lv_obj_get_child(tile, TILE_TEXT_WORD_CHILD);
	text_touched.waiting = false;
	if (word) {
		lv_area_t at;
		lv_obj_get_coords(word, &at);
		snprintf(text_touched.text, sizeof(text_touched.text), "%s", lv_label_get_text(word));
		text_touched.x = at.x1;
		text_touched.y = at.y1;
		text_touched.slot = t;
		text_touched.tile = tile;
		text_touched.waiting = true;
	}
	text_leave_tile = tile;
	text_leave_timer = lv_timer_create(text_leave_cb, leave ? leave : 34, NULL);
	lv_timer_set_repeat_count(text_leave_timer, 1);
}

// ---------------------------------------------------------------------------
// Home text-menu backdrop: a few small album sleeves drifting right to left
// in the upper right corner, faded well down so the menu stays in front.
//
// Only the main menu uses this, and only while its text layout is on. The
// album list and the small pictures come through the cover loader's own
// worker, as the screensaver grid does; with no albums, or no artwork, the
// layer is dropped and its timer stays paused.
// ---------------------------------------------------------------------------

#define HOME_CAROUSEL_TILES COVERLOADER_HOME_COUNT
#define HOME_CAROUSEL_TICK_MS 50
#define HOME_CAROUSEL_MAX_OPA LV_OPA_30
#define HOME_CAROUSEL_SAMPLE 12

typedef struct {
	lv_obj_t *img;
	cover_image_t cover;
	bool has_cover;
	bool pending;
	int32_t x_milli;
	int32_t y;
	int32_t speed_milli;
} home_cover_t;

static lv_obj_t *home_carousel;
static lv_obj_t *home_carousel_grid;
static lv_timer_t *home_carousel_timer;
static home_cover_t home_covers[HOME_CAROUSEL_TILES];
static char home_album_paths[HOME_CAROUSEL_SAMPLE][COVERLOADER_ALBUM_PATH_LEN];
static int home_album_count;
static bool home_albums_ready;
static bool home_tiles_ready;
static int home_next_album;
static int home_cover_size;
static int home_band_w;
static int home_band_h;
static uint32_t home_last_tick;

static void home_carousel_place(home_cover_t *c) {
	if (!c->img) {
		return;
	}
	if (!c->has_cover) {
		lv_obj_set_hidden(c->img, true);
		return;
	}
	int32_t x = c->x_milli / 1000;
	int32_t opa = HOME_CAROUSEL_MAX_OPA;
	int32_t fade_in = home_band_w * 35 / 100;
	if (fade_in < 24) {
		fade_in = 24;
	}
	int32_t fade_out = home_band_w * 30 / 100;
	if (fade_out < 24) {
		fade_out = 24;
	}
	if (x > home_band_w - fade_in) {
		int32_t left = home_band_w - x;
		if (left < 0) {
			left = 0;
		}
		opa = HOME_CAROUSEL_MAX_OPA * left / fade_in;
	}
	int32_t visible = x + home_cover_size;
	if (visible < fade_out) {
		if (visible < 0) {
			visible = 0;
		}
		int32_t out_opa = HOME_CAROUSEL_MAX_OPA * visible / fade_out;
		if (out_opa < opa) {
			opa = out_opa;
		}
	}
	if (opa < 0) {
		opa = 0;
	}
	lv_obj_set_hidden(c->img, opa == 0);
	lv_obj_set_pos(c->img, x, c->y);
	lv_obj_set_style_image_opa(c->img, (lv_opa_t)opa, 0);
}

static void home_carousel_clear(void) {
	for (int i = 0; i < HOME_CAROUSEL_TILES; i++) {
		coverloader_release(COVERLOADER_HOME_BASE + i);
		if (home_covers[i].img && gui_obj_alive(home_covers[i].img)) {
			lv_image_set_src(home_covers[i].img, NULL);
		}
	}
	if (home_carousel && gui_obj_alive(home_carousel)) {
		lv_obj_delete(home_carousel);
	}
	home_carousel = NULL;
	for (int i = 0; i < HOME_CAROUSEL_TILES; i++) {
		cover_free(&home_covers[i].cover);
		memset(&home_covers[i], 0, sizeof(home_covers[i]));
	}
	home_album_count = 0;
	home_albums_ready = false;
	home_tiles_ready = false;
	home_next_album = 0;
}

static void home_carousel_hide(void) {
	if (home_carousel_timer) {
		lv_timer_pause(home_carousel_timer);
	}
	home_carousel_clear();
	home_carousel_grid = NULL;
}

static void home_carousel_build(gui_config_t *cfg) {
	home_cover_size = cfg->screen_width <= 360 ? 52 : 72;
	home_band_w = cfg->screen_width * 48 / 100;
	if (home_band_w < home_cover_size + 24) {
		home_band_w = home_cover_size + 24;
	}
	if (home_band_w > cfg->screen_width) {
		home_band_w = cfg->screen_width;
	}
	home_band_h = home_cover_size + 22;

	home_carousel = lv_obj_create(main_menu_screen);
	lv_obj_remove_style_all(home_carousel);
	lv_obj_set_size(home_carousel, home_band_w, home_band_h);
	lv_obj_set_pos(home_carousel, cfg->screen_width - home_band_w, cfg->top_bar_height + 6);
	lv_obj_set_style_bg_opa(home_carousel, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(home_carousel, 0, 0);
	lv_obj_set_style_pad_all(home_carousel, 0, 0);
	lv_obj_set_scrollable(home_carousel, false);
	lv_obj_set_clickable(home_carousel, false);
	lv_obj_set_ignore_layout(home_carousel, true);
	lv_obj_set_overflow_visible(home_carousel, false);

	for (int i = 0; i < HOME_CAROUSEL_TILES; i++) {
		home_cover_t *c = &home_covers[i];
		c->img = lv_image_create(home_carousel);
		lv_obj_set_size(c->img, home_cover_size, home_cover_size);
		lv_image_set_inner_align(c->img, LV_IMAGE_ALIGN_CENTER);
		lv_obj_set_clickable(c->img, false);
		lv_obj_set_ignore_layout(c->img, true);
		lv_obj_set_style_clip_corner(c->img, true, 0);
		theme_set_radius(c->img, 6, 0);
		lv_obj_set_style_image_opa(c->img, LV_OPA_TRANSP, 0);
		lv_obj_set_hidden(c->img, true);
	}
}

static void home_carousel_tick_cb(lv_timer_t *timer) {
	(void)timer;
	if (!home_carousel) {
		return;
	}
	if (lv_screen_active() != main_menu_screen || !gridpage_text_menu() || !motion_enabled() || !power_screen_is_on()) {
		home_carousel_hide();
		return;
	}
	if (home_carousel_grid && gui_obj_alive(home_carousel_grid)) {
		tile_grid_t *tg = tile_info(home_carousel_grid);
		int want = (tg ? tg->pad : 0) + miniplayer_inset_h();
		if (lv_obj_get_style_pad_bottom(home_carousel_grid, LV_PART_MAIN) != want) {
			lv_obj_set_style_pad_bottom(home_carousel_grid, want, 0);
		}
	}

	uint32_t now = lv_tick_get();
	uint32_t dt = now - home_last_tick;
	home_last_tick = now;
	if (dt > 200) {
		dt = 200;
	}

	if (!home_albums_ready) {
		int count = 0;
		bool finished = false;
		if (!coverloader_take_album_paths(home_album_paths, HOME_CAROUSEL_SAMPLE, &count, &finished) || !finished) {
			return;
		}
		if (count < 0) {
			count = 0;
		}
		if (count > HOME_CAROUSEL_SAMPLE) {
			count = HOME_CAROUSEL_SAMPLE;
		}
		home_album_count = count;
		home_albums_ready = true;
		if (count == 0) {
			home_carousel_hide();
			return;
		}
		int active = count < HOME_CAROUSEL_TILES ? count : HOME_CAROUSEL_TILES;
		home_next_album = active;
		int32_t span = (home_band_w + home_cover_size) * 1000;
		for (int i = 0; i < active; i++) {
			home_cover_t *c = &home_covers[i];
			c->x_milli = home_band_w * 1000 - (int32_t)((int64_t)span * i / active);
			int32_t max_y = home_band_h - home_cover_size;
			c->y = max_y > 0 ? (i * 7) % (max_y + 1) : 0;
			c->speed_milli = 12 + (i % 3) * 3;
			c->pending = true;
			coverloader_request(COVERLOADER_HOME_BASE + i, home_album_paths[i], home_cover_size);
		}
		home_tiles_ready = true;
		return;
	}
	if (!home_tiles_ready) {
		return;
	}

	for (int i = 0; i < HOME_CAROUSEL_TILES; i++) {
		home_cover_t *c = &home_covers[i];
		if (!c->pending) {
			continue;
		}
		cover_image_t image;
		memset(&image, 0, sizeof(image));
		bool finished = false;
		if (coverloader_take(COVERLOADER_HOME_BASE + i, &image, &finished)) {
			c->pending = false;
			cover_free(&c->cover);
			c->cover = image;
			c->has_cover = true;
			if (c->img) {
				lv_image_set_src(c->img, &c->cover.dsc);
				lv_obj_set_hidden(c->img, false);
			}
			home_carousel_place(c);
		} else if (finished) {
			c->pending = false;
			if (home_next_album < home_album_count) {
				int album = home_next_album++;
				c->pending = true;
				coverloader_request(COVERLOADER_HOME_BASE + i, home_album_paths[album], home_cover_size);
			}
		}
	}

	bool any_pending = false;
	bool any_cover = false;
	for (int i = 0; i < HOME_CAROUSEL_TILES; i++) {
		any_pending = any_pending || home_covers[i].pending;
		any_cover = any_cover || home_covers[i].has_cover;
	}
	if (!any_pending && !any_cover) {
		home_carousel_hide();
		return;
	}

	if (dt == 0) {
		return;
	}
	int32_t span = (home_band_w + home_cover_size) * 1000;
	for (int i = 0; i < HOME_CAROUSEL_TILES; i++) {
		home_cover_t *c = &home_covers[i];
		if (!c->has_cover) {
			continue;
		}
		c->x_milli -= c->speed_milli * (int32_t)dt;
		if (c->x_milli < -(int32_t)home_cover_size * 1000) {
			c->x_milli += span;
		}
		home_carousel_place(c);
	}
}

static void home_carousel_show(lv_obj_t *grid, gui_config_t *cfg) {
	if (!gridpage_text_menu() || !motion_enabled()) {
		home_carousel_hide();
		return;
	}
	if (!cfg || !main_menu_screen || lv_screen_active() != main_menu_screen || !power_screen_is_on()) {
		return;
	}
	home_carousel_grid = grid;
	if (!home_carousel_timer) {
		home_carousel_timer = lv_timer_create(home_carousel_tick_cb, HOME_CAROUSEL_TICK_MS, NULL);
		power_pause_in_standby(home_carousel_timer);
		lv_timer_pause(home_carousel_timer);
	}
	if (home_carousel) {
		lv_timer_resume(home_carousel_timer);
		return;
	}
	home_carousel_clear();
	home_carousel_build(cfg);
	home_last_tick = lv_tick_get();
	lv_timer_resume(home_carousel_timer);
	coverloader_request_album_paths();
}

// The grid as a whole, as text or as tiles: its padding, its scrolling, and
// the giant heading on its page with the page's usual heading put away.
static void shape_grid(lv_obj_t *grid) {
	tile_grid_t *t = tile_info(grid);
	if (!t) {
		return;
	}
	lv_obj_t *screen = lv_obj_get_parent(grid);
	bool home = screen && screen == main_menu_screen;
	bool text = gridpage_text_menu();
	if (!text) {
		if (!t->is_text) {
			return;
		}
		t->is_text = false;
		lv_obj_set_style_pad_all(grid, t->rage_home ? RAGEOS_HOME_PAD : grid_padding_now(t->cfg), 0);
		lv_obj_set_style_pad_gap(grid, t->rage_home ? RAGEOS_HOME_GAP : grid_gap_now(), 0);
		lv_obj_set_scrollable(grid, t->scrolls);
		if (t->scrolls) {
			lv_obj_set_scroll_dir(grid, LV_DIR_VER);
			lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_ACTIVE);
		}
		if (home) {
			home_carousel_hide();
		}
		if (t->head) {
			if (gui_obj_alive(t->head)) {
				lv_obj_delete(t->head);
			}
			t->head = NULL;
		}
		if (t->title) {
			if (gui_obj_alive(t->title)) {
				lv_obj_set_hidden(t->title, false);
			}
			t->title = NULL;
		}
		return;
	}
	lv_obj_t *title = screen ? settingsrow_title_of(screen) : NULL;
	text_fonts();
	if (!t->is_text) {
		t->is_text = true;
		t->scrolls = lv_obj_is_scrollable(grid);
	}
	lv_obj_set_style_pad_all(grid, t->pad, 0);
	lv_obj_set_style_pad_left(grid, TEXT_LEFT, 0);
	lv_obj_set_style_pad_top(grid, 6, 0);
	lv_obj_set_style_pad_gap(grid, 0, 0);
	lv_obj_set_scrollable(grid, true);
	lv_obj_set_scroll_dir(grid, LV_DIR_VER);
	lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_OFF);
	if (home) {
		lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
		lv_obj_set_style_pad_bottom(grid, t->pad + miniplayer_inset_h(), 0);
	}
	if (!title) {
		if (t->title) {
			if (gui_obj_alive(t->title)) {
				lv_obj_set_hidden(t->title, false);
			}
			t->title = NULL;
		}
		if (t->head) {
			if (gui_obj_alive(t->head)) {
				lv_obj_delete(t->head);
			}
			t->head = NULL;
		}
		if (home) {
			home_carousel_show(grid, t->cfg);
		}
		return;
	}
	if (t->title && t->title != title) {
		if (gui_obj_alive(t->title)) {
			lv_obj_set_hidden(t->title, false);
		}
		t->title = NULL;
	}
	if (t->title == title) {
		if (!lv_obj_is_hidden(title)) {
			lv_obj_set_hidden(title, true);
		}
	} else if (!t->title && !lv_obj_is_hidden(title)) {
		lv_obj_set_hidden(title, true);
		t->title = title;
	}
	if (!t->head) {
		t->head = lv_label_create(screen);
		lv_obj_set_ignore_layout(t->head, true);
		lv_obj_set_clickable(t->head, false);
		lv_obj_move_to_index(t->head, 0);
	}
	char buf[200];
	text_case(buf, sizeof(buf), lv_label_get_text(title), false);
	text_set_scrolling(t->head, buf);
	const lv_font_t *font = text_head_face();
	lv_obj_set_style_text_font(t->head, font, 0);
	const theme_palette_t *p = theme();
	lv_obj_set_style_text_color(t->head, lv_color_mix(p->text_primary, p->screen_bg, p->dark ? 96 : 136), 0);
	int32_t left = lv_obj_get_x(title) > 0 ? lv_obj_get_x(title) - 8 : 70;
	int32_t sw = lv_obj_get_width(screen) > 0 ? lv_obj_get_width(screen)
											  : (t->cfg ? (int32_t)t->cfg->screen_width : 360);
	int32_t width = sw - left;
	if (width < 1) {
		width = 1;
	}
	lv_obj_set_size(t->head, width, lv_font_get_line_height(font));
	lv_obj_set_pos(t->head, left, lv_obj_get_y(title) - 6);
}

static void text_loaded_cb(lv_event_t *e) {
	tile_grid_t *t = tile_info(lv_event_get_user_data(e));
	if (!t || !t->is_text) {
		return;
	}
	shape_grid(t->grid);
	uint32_t n = lv_obj_get_child_count(t->grid);
	for (uint32_t i = 0; i < n; i++) {
		text_line_subtitle(lv_obj_get_child(t->grid, (int32_t)i));
	}
}

static void text_unloaded_cb(lv_event_t *e) {
	if (text_leave_timer) {
		lv_timer_delete(text_leave_timer);
		text_leave_timer = NULL;
	}
	text_leave_tile = NULL;
	text_touched.waiting = false;
	lv_obj_t *grid = lv_event_get_user_data(e);
	if (grid && lv_obj_get_parent(grid) == main_menu_screen) {
		home_carousel_hide();
	}
	tile_grid_t *t = tile_info(grid);
	if (t && t->is_text) {
		text_settle(t);
	}
}

bool gridpage_text_enter(lv_obj_t *screen, int dir) {
	if (!gridpage_text_menu()) {
		text_touched.waiting = false;
		return false;
	}
	tile_grid_t *t = text_grid_on(screen);
	if (!t) {
		return false;
	}
	shape_grid(t->grid); // the page's heading exists by now
	uint32_t n = lv_obj_get_child_count(t->grid);
	for (uint32_t i = 0; i < n; i++) {
		text_line_subtitle(lv_obj_get_child(t->grid, (int32_t)i)); // and so do the pages behind
	}
	text_settle(t);
	if (dir == 0 || !motion_enabled()) {
		text_touched.waiting = false;
		return true;
	}
	if (dir > 0) {
		// A step in. The heading is the word that was touched, grown; without
		// one it simply shows a moment after the page. The lines come in as
		// one, a little from the right and a little closed up.
		lv_obj_scroll_to_y(t->grid, 0, LV_ANIM_OFF);
		bool grown = text_touched.waiting && t->head;
		if (grown) {
			text_fly_to(t->head, 56);
		} else if (t->head) {
			lv_obj_set_style_text_opa(t->head, LV_OPA_TRANSP, 0);
			text_anim(t->head, text_opa_cb, 0, 255, 138, 135, motion_path_quad_out);
		}
		text_touched.waiting = false;
		uint32_t ms = grown ? 385 : 418;
		for (uint32_t i = 0; i < n; i++) {
			lv_obj_t *tile = lv_obj_get_child(t->grid, (int32_t)i);
			int32_t closed = -(lv_obj_get_y(tile) * 21 / 100);
			lv_obj_set_style_translate_x(tile, 31, 0);
			lv_obj_set_style_translate_y(tile, closed, 0);
			lv_obj_set_style_text_opa(tile, LV_OPA_TRANSP, 0);
			text_anim(tile, text_x_cb, 31, 0, 0, ms, motion_path_quad_out);
			text_anim(tile, text_y_cb, closed, 0, 0, ms, motion_path_quad_out);
			if (grown) {
				text_anim(tile, text_opa_cb, 153, 255, 17, 132, lv_anim_path_linear);
			} else {
				text_anim(tile, text_opa_cb, 0, 255, 24, 284, motion_path_smooth);
			}
		}
		return true;
	}
	// A step back. The heading that was this page's word shrinks into its line
	// again; the other words are there the moment it lands, and what stands
	// under each of them follows.
	text_touched.waiting = false;
	lv_obj_t *tile = t->back_tile;
	bool known = false;
	for (uint32_t i = 0; i < n && tile; i++) {
		known = known || lv_obj_get_child(t->grid, (int32_t)i) == tile;
	}
	lv_obj_t *word = known ? lv_obj_get_child(tile, TILE_TEXT_WORD_CHILD) : NULL;
	bool face_ok = t->back_font == &font_ui_72 || (text_head_font && t->back_font == text_head_font);
	t->back_tile = NULL;
	if (!word || !face_ok || !text_word_font) {
		text_arrive_in_turn(t);
		return true;
	}
	lv_obj_update_layout(screen);
	lv_area_t at;
	lv_obj_get_coords(word, &at);
	int32_t small = 256 * lv_font_get_line_height(text_word_font) / LV_MAX(lv_font_get_line_height(t->back_font), 1);
	fly_end_t to = {at.x1, at.y1, LV_MIN(small, 256), 255};
	fly_start(lv_label_get_text(word), t->back_font, theme()->text_primary, t->back_from, to, TEXT_SHRINK_MS, word,
			  false);
	if (t->head) {
		lv_obj_set_style_text_opa(t->head, LV_OPA_TRANSP, 0);
		text_anim(t->head, text_opa_cb, 0, 255, 138, 135, motion_path_quad_out);
	}
	for (uint32_t i = 0; i < n; i++) {
		lv_obj_t *other = lv_obj_get_child(t->grid, (int32_t)i);
		lv_obj_set_style_text_opa(other, LV_OPA_TRANSP, 0);
		text_anim(other, text_opa_cb, 0, 255, TEXT_SHRINK_MS - 17, 50, lv_anim_path_linear);
		lv_obj_t *sub = lv_obj_get_child(other, TILE_TEXT_SUB_CHILD);
		if (sub && !lv_obj_is_hidden(sub)) {
			lv_obj_set_style_text_opa(sub, LV_OPA_TRANSP, 0);
			lv_anim_t a;
			lv_anim_init(&a);
			lv_anim_set_var(&a, sub);
			lv_anim_set_exec_cb(&a, text_opa_cb);
			lv_anim_set_values(&a, 0, 255);
			lv_anim_set_delay(&a, 326);
			lv_anim_set_duration(&a, 220);
			lv_anim_set_path_cb(&a, motion_path_quad_out);
			lv_anim_set_completed_cb(&a, text_sub_done_cb);
			lv_anim_start(&a);
		}
	}
	return true;
}

static void tiles_refresh_cb(void);

static void register_tile_grid(lv_obj_t *grid) {
	if (!grid) {
		return;
	}
	int before = tile_grid_count;
	if (!grid_slot(grid)) {
		return;
	}
	if (before == 0 && tile_grid_count == 1) {
		theme_register_refresh(tiles_refresh_cb);
	}
}

static void tiles_refresh_cb(void) {
	bool simple = simple_dark_mode();
	for (int g = 0; g < tile_grid_count; g++) {
		tile_grid_t *slot = &tile_grids[g];
		bool rage = rage_home_wanted(slot->grid);
		if (slot->grid && !slot->is_text && (slot->simple != simple || slot->rage_home != rage)) {
			gridpage_set_entries(slot->grid, slot->cfg, slot->entries, slot->count, slot->columns, slot->rows,
								 slot->clear_corner_buttons);
		}
	}
	for (int g = 0; g < tile_grid_count; g++) {
		lv_obj_t *grid = tile_grids[g].grid;
		if (!grid) {
			continue;
		}
		int count = (int)lv_obj_get_child_count(grid);
		for (int i = 0; i < count; i++) {
			lv_obj_t *tile = lv_obj_get_child(grid, i);
			uintptr_t mark = (uintptr_t)lv_obj_get_user_data(tile);
			int index = i;
			bool unavailable = false;
			bool mono_icon = false;
			bool keep_color = false;
			bool text = false;
			if (mark) {
				index = (int)(mark & ~TILE_FLAGS_MASK) - 1;
				unavailable = (mark & TILE_UNAVAILABLE_FLAG) != 0;
				mono_icon = (mark & TILE_MONO_FLAG) != 0;
				keep_color = (mark & TILE_KEEP_COLOR_FLAG) != 0;
				text = (mark & TILE_TEXT_FLAG) != 0;
			}
			paint_tile(tile, index, unavailable, mono_icon, keep_color, text);
		}
	}
	for (int g = 0; g < tile_grid_count; g++) {
		if (tile_grids[g].is_text && tile_grids[g].grid) {
			shape_grid(tile_grids[g].grid);
		}
	}
}

void gridpage_refresh_icon_style(void) {
	if (gridpage_text_menu()) {
		return;
	}
	for (int g = 0; g < tile_grid_count; g++) {
		tile_grid_t *slot = &tile_grids[g];
		if (!slot->grid || !slot->entries) {
			continue;
		}
		int child_count = (int)lv_obj_get_child_count(slot->grid);
		int count = slot->count < child_count ? slot->count : child_count;
		for (int i = 0; i < count; i++) {
			lv_obj_t *tile = lv_obj_get_child(slot->grid, i);
			const grid_entry_t *entry = &slot->entries[i];
			bool mono_icon = false;
			bool keep_color = false;
			const lv_image_dsc_t *icon = entry_icon(entry, &mono_icon, &keep_color);
			lv_obj_t *img = tile_icon(tile);
			lv_image_set_src(img, icon);
			tile_fit_simple_icon(tile, img, icon, slot->clear_corner_buttons);
			bool unavailable = !entry->target && !entry->action;
			lv_obj_set_user_data(tile, (void *)tile_mark(i, unavailable, mono_icon, keep_color));
			paint_tile(tile, i, unavailable, mono_icon, keep_color, false);
		}
	}
}

void gridpage_set_tile(lv_obj_t *grid, int index, const lv_image_dsc_t *icon, const char *label) {
	if (!grid || index < 0 || index >= (int)lv_obj_get_child_count(grid)) {
		return;
	}
	lv_obj_t *tile = lv_obj_get_child(grid, index);
	if (!tile) {
		return;
	}
	if ((uintptr_t)lv_obj_get_user_data(tile) & TILE_TEXT_FLAG) {
		lv_obj_t *word = lv_obj_get_child(tile, TILE_TEXT_WORD_CHILD);
		if (label && word) {
			char buf[160];
			text_case(buf, sizeof(buf), tr(label), false);
			text_set_scrolling(word, buf);
		}
		text_line_subtitle(tile);
		return;
	}
	if (icon) {
		const lv_image_dsc_t *source = icon;
		if (simple_dark_mode()) {
			const lv_image_dsc_t *simple = simple_icon_for(icon);
			if (simple) {
				source = simple;
			}
		}
		lv_obj_t *img = tile_icon(tile);
		lv_image_set_src(img, source);
		tile_grid_t *slot = tile_info(grid);
		tile_fit_simple_icon(tile, img, source, slot && slot->clear_corner_buttons);
	}
	if (label) {
		lv_label_set_text(lv_obj_get_child(tile, TILE_LABEL_CHILD), tr(label));
	}
}

static void add_tile(lv_obj_t *grid, const grid_entry_t *entry, int index, int width, int height) {
	bool rage = grid_is_rage_home(grid);
	lv_obj_t *tile = lv_btn_create(grid);
	lv_obj_set_size(tile, width, height);
	lv_obj_add_style(tile, &theme_style_card, 0);
	lv_obj_add_style(tile, &theme_style_card_pressed, LV_STATE_PRESSED);
	lv_obj_set_style_shadow_width(tile, 0, 0);
	lv_obj_set_style_pad_all(tile, rage ? RAGEOS_TILE_PAD : 8, 0);

	// Presses bubble up to the grid so a swipe can start on a tile: the whole
	// page has to be draggable, not just the gaps between the tiles.
	lv_obj_set_event_bubble(tile, true);

	// Column layout: the icon container grows over all the space above the
	// caption, so the caption always sits at the bottom of the tile whatever
	// the icon's size and however many lines the label wraps to.
	lv_obj_set_flex_flow(tile, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(tile, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	lv_obj_set_style_pad_gap(tile, 8, 0);
	lv_obj_set_scrollable(tile, false);

	// The icon container has no style of its own: it only carries the artwork
	// and centres it in the space left above the caption. Not clickable, so a
	// tap on the picture still reaches the tile button.
	lv_obj_t *icon_box = lv_obj_create(tile);
	lv_obj_remove_style_all(icon_box);
	lv_obj_set_width(icon_box, lv_pct(100));
	lv_obj_set_flex_grow(icon_box, 1);
	lv_obj_set_clickable(icon_box, false);
	lv_obj_set_scrollable(icon_box, false);

	// Tile artwork keeps its own colours off metro, so unlike the interface
	// glyphs it is not run through the theme's recolour -- unless the entry
	// is flagged mono_icon or a Metro glyph is selected, in which case
	// paint_tile() recolours it (see grid_entry_t.mono_icon / metro_icon).
	bool mono_icon = false;
	bool keep_color = false;
	const lv_image_dsc_t *source = entry_icon(entry, &mono_icon, &keep_color);
	lv_obj_t *icon = lv_image_create(icon_box);
	lv_image_set_src(icon, source);
	lv_obj_center(icon);

	if (rage) {
		lv_obj_set_ignore_layout(icon_box, true);
		lv_obj_set_size(icon_box, RAGEOS_TILE_ICON + 8, RAGEOS_TILE_ICON + 8);
		lv_obj_set_pos(icon_box, RAGEOS_TILE_PAD, RAGEOS_TILE_PAD);
		lv_obj_center(icon);
		if (source && source->header.w > 0) {
			lv_image_set_scale(icon, (uint32_t)(256 * RAGEOS_TILE_ICON / source->header.w));
		}
	}

	// The caption wraps rather than running out of the tile: a translated label
	// such as "Album-Interpreten" does not fit on one line. Anchored to the
	// tile's bottom-left, independent of the artwork.
	lv_obj_t *label = lv_label_create(tile);
	lv_label_set_text(label, tr(entry->label));
	lv_obj_add_style(label, &theme_style_text, 0);
	lv_obj_set_style_text_font(label, &font_ui_24_bold, 0);
	lv_obj_set_width(label, lv_pct(100));
	lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
	if (simple_dark_mode()) {
		lv_obj_set_style_pad_left(label, SIMPLE_DARK_CAPTION_INSET, 0);
	}
	if (rage) {
		lv_obj_set_ignore_layout(label, true);
		lv_obj_set_width(label, width - 2 * RAGEOS_TILE_PAD);
		lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
		lv_obj_align(label, LV_ALIGN_BOTTOM_LEFT, RAGEOS_TILE_PAD, -(RAGEOS_TILE_SUB_H + 4));
		lv_obj_t *sub = lv_label_create(tile);
		lv_label_set_text(sub, entry->subtitle ? tr(entry->subtitle) : "");
		lv_obj_set_style_text_font(sub, &font_ui_18, 0);
		lv_obj_set_style_text_color(sub, RAGEOS_COLOR_SUBTEXT, 0);
		lv_obj_set_width(sub, width - 2 * RAGEOS_TILE_PAD);
		lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
		lv_obj_set_height(sub, RAGEOS_TILE_SUB_H);
		lv_obj_set_ignore_layout(sub, true);
		lv_obj_align(sub, LV_ALIGN_BOTTOM_LEFT, RAGEOS_TILE_PAD, -4);
	}

	bool unavailable = !entry->target && !entry->action;
	if (entry->target) {
		lv_obj_add_event_cb(tile, switch_screen_cb, LV_EVENT_CLICKED, *entry->target);
	} else if (entry->action) {
		lv_obj_add_event_cb(tile, action_cb, LV_EVENT_CLICKED, (void *)entry->action);
	} else {
		lv_obj_add_event_cb(tile, unavailable_cb, LV_EVENT_CLICKED, (void *)entry->label);
		lv_obj_set_style_opa(icon, LV_OPA_40, 0);
		lv_obj_add_style(label, &theme_style_text_dim, 0);
	}

	tile_fit_simple_icon(tile, icon, source, tile_info(grid) && tile_info(grid)->clear_corner_buttons);
	lv_obj_set_user_data(tile, (void *)tile_mark(index, unavailable, mono_icon, keep_color));
	paint_tile(tile, index, unavailable, mono_icon, keep_color, false);
}

static void add_text_line(lv_obj_t *grid, const grid_entry_t *entry, int index) {
	lv_obj_t *line = lv_btn_create(grid);
	lv_obj_set_width(line, lv_pct(100));
	lv_obj_set_height(line, LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(line, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(line, 0, 0);
	lv_obj_set_style_shadow_width(line, 0, 0);
	lv_obj_set_style_radius(line, 0, 0);
	lv_obj_set_style_pad_all(line, 0, 0);
	lv_obj_set_event_bubble(line, true);
	lv_obj_set_flex_flow(line, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(line, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	lv_obj_set_style_pad_gap(line, 0, 0);
	lv_obj_set_scrollable(line, false);

	const lv_font_t *font = text_word_face();
	int line_h = lv_font_get_line_height(font);

	lv_obj_t *word = lv_label_create(line);
	lv_obj_set_style_text_font(word, font, 0);
	lv_obj_set_width(word, lv_pct(100));
	lv_obj_set_height(word, line_h);

	lv_obj_t *sub = lv_label_create(line);
	lv_obj_set_style_text_font(sub, &font_ui_14, 0);
	lv_obj_set_style_text_color(sub, theme()->text_secondary, 0);
	lv_obj_set_style_text_letter_space(sub, 1, 0);
	lv_obj_set_style_translate_y(sub, -line_h / 7, 0);
	lv_obj_set_style_pad_left(sub, 4, 0);
	lv_obj_set_width(sub, lv_pct(100));
	lv_obj_set_height(sub, lv_font_get_line_height(&font_ui_14));
	lv_obj_set_user_data(word, (void *)entry->target);

	char buf[160];
	text_case(buf, sizeof(buf), tr(entry->label), false);
	text_set_scrolling(word, buf);

	bool unavailable = !entry->target && !entry->action;
	lv_obj_set_user_data(line, (void *)(tile_mark(index, unavailable, false, false) | TILE_TEXT_FLAG));
	text_line_subtitle(line);

	// Ahead of what the line does: in the text menu the page leaves first.
	lv_obj_add_event_cb(line, text_click_cb, LV_EVENT_CLICKED, NULL);
	if (entry->target) {
		lv_obj_add_event_cb(line, switch_screen_cb, LV_EVENT_CLICKED, *entry->target);
	} else if (entry->action) {
		lv_obj_add_event_cb(line, action_cb, LV_EVENT_CLICKED, (void *)entry->action);
	} else {
		lv_obj_add_event_cb(line, unavailable_cb, LV_EVENT_CLICKED, (void *)entry->label);
	}
	paint_tile(line, index, unavailable, false, false, true);
}

void gridpage_set_text_menu(bool on) {
	text_menu_cached = on ? 1 : 0;
	config_set_bool("ui", "text_menu", on);
	config_save();
	for (int g = 0; g < tile_grid_count; g++) {
		tile_grid_t *slot = &tile_grids[g];
		if (!slot->grid || !slot->cfg) {
			continue;
		}
		int count = slot->count;
		grid_entry_t *copy = NULL;
		if (count > 0 && slot->entries) {
			copy = malloc((size_t)count * sizeof(*copy));
			if (!copy) {
				continue;
			}
			memcpy(copy, slot->entries, (size_t)count * sizeof(*copy));
		} else {
			count = 0;
		}
		lv_obj_t *grid = slot->grid;
		gui_config_t *cfg = slot->cfg;
		int columns = slot->columns;
		int rows = slot->rows;
		bool clear = slot->clear_corner_buttons;
		gridpage_set_entries(grid, cfg, copy, count, columns, rows, clear);
		free(copy);
	}
}

void gridpage_set_entries(lv_obj_t *grid, gui_config_t *cfg, const grid_entry_t *entries, int count, int columns,
						  int rows, bool clear_corner_buttons) {
	if (!grid) {
		return;
	}
	tile_grid_t *slot = grid_slot(grid);
	if (slot && slot->is_text) {
		text_settle(slot);
	}
	lv_obj_clean(grid);

	if (slot) {
		grid_entry_t *copy = NULL;
		if (count > 0 && entries) {
			copy = malloc((size_t)count * sizeof(*copy));
			if (copy) {
				memcpy(copy, entries, (size_t)count * sizeof(*copy));
			}
		}
		free(slot->entries);
		slot->entries = copy;
		slot->count = copy ? count : 0;
		slot->cfg = cfg;
		slot->columns = columns;
		slot->rows = rows;
		slot->clear_corner_buttons = clear_corner_buttons;
		slot->simple = simple_dark_mode();
		slot->rage_home = rage_home_wanted(grid);
		lv_obj_t *parent_screen = lv_obj_get_parent(grid);
		if (parent_screen) {
			if (slot->rage_home) {
				lv_obj_set_style_bg_color(parent_screen, RAGEOS_COLOR_BG, 0);
			} else {
				lv_obj_remove_local_style_prop(parent_screen, LV_STYLE_BG_COLOR, 0);
			}
		}
	}

	// The caller may have handed us slot->entries itself (tiles_refresh_cb);
	// that array was just freed above, so build from the copy now in the slot.
	const grid_entry_t *list = slot ? slot->entries : entries;
	int list_count = slot ? slot->count : count;

	bool simple = simple_dark_mode();
	bool rage_home = slot && slot->rage_home;
	int gap = rage_home ? RAGEOS_HOME_GAP : simple ? THEME_SIMPLE_DARK_GAP : GRID_GAP;
	int padding = rage_home ? RAGEOS_HOME_PAD : simple ? THEME_SIMPLE_DARK_GAP : cfg->padding;
	int top = clear_corner_buttons ? settingsrow_content_top(cfg) : cfg->top_bar_height;
	int usable_w = cfg->screen_width - (2 * padding);
	int usable_h = (cfg->screen_height - top) - (2 * padding);
	if (rage_home) {
		usable_h -= RAGEOS_HOME_BOTTOM;
	} else if (lv_obj_get_parent(grid) == main_menu_screen) {
		usable_h -= miniplayer_inset_h();
	}
	if (slot) {
		slot->pad = cfg->padding;
		slot->top = top;
	}

	if (gridpage_text_menu()) {
		text_fonts();
		lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_COLUMN);
		lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
		for (int i = 0; i < list_count; i++) {
			add_text_line(grid, &list[i], i);
		}
		shape_grid(grid);
		return;
	}
	lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
	lv_obj_set_style_pad_all(grid, padding, 0);
	lv_obj_set_style_pad_gap(grid, gap, 0);

	int tile_w = (usable_w - (columns - 1) * gap) / columns;
	int tile_h = (usable_h - (rows - 1) * gap) / rows;
	if (rage_home && cfg->screen_width >= 480) {
		int cap = cfg->screen_height >= 800 ? RAGEOS_TILE_H_R1 : RAGEOS_TILE_H_R3;
		if (tile_h > cap) {
			tile_h = cap;
		}
	}

	for (int i = 0; i < list_count; i++) {
		int w = simple ? track_extent(usable_w, columns, gap, i % columns, true) : tile_w;
		int h = simple ? track_extent(usable_h, rows, gap, (i / columns) % rows, true) : tile_h;
		add_tile(grid, &list[i], i, w, h);
	}
	shape_grid(grid);
}

lv_obj_t *gridpage_build(lv_obj_t *screen, gui_config_t *cfg, const grid_entry_t *entries, int count, int columns,
						 int rows, bool clear_corner_buttons) {
	lv_obj_add_style(screen, &theme_style_screen, 0);

	int top = clear_corner_buttons ? settingsrow_content_top(cfg) : cfg->top_bar_height;

	lv_obj_t *grid = lv_obj_create(screen);
	lv_obj_set_size(grid, lv_pct(100), cfg->screen_height - top);
	lv_obj_align(grid, LV_ALIGN_TOP_LEFT, 0, top);
	lv_obj_set_style_bg_opa(grid, 0, 0);
	lv_obj_set_style_border_width(grid, 0, 0);
	theme_set_radius(grid, 0, 0);
	lv_obj_set_style_pad_all(grid, cfg->padding, 0);
	lv_obj_set_style_pad_gap(grid, GRID_GAP, 0);
	lv_obj_set_scrollable(grid, false);

	lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
	// START on the main axis, not CENTER: the tile size is computed for a full
	// `columns` x `rows` grid, so a page with fewer entries reads as that grid
	// with empty places. Centring would drift an odd tile into the middle of
	// its row, giving that page a shape no other one has.
	lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);

	register_tile_grid(grid);
	lv_obj_add_event_cb(screen, text_loaded_cb, LV_EVENT_SCREEN_LOADED, grid);
	lv_obj_add_event_cb(screen, text_unloaded_cb, LV_EVENT_SCREEN_UNLOADED, grid);
	gridpage_set_entries(grid, cfg, entries, count, columns, rows, clear_corner_buttons);

	// The player can be pulled in from any tiled page.
	player_sheet_attach_drag(grid, true);
	// Presses die here (the tiles bubble only one level up), so the grid must
	// carry the swipe-back drag itself, like the lists do.
	switcher_attach_back_gesture(grid);

	// Handed back for the same reason: a caller that wants a gesture of its own
	// on the page has to put it on this object, because nothing below it
	// bubbles any further.
	return grid;
}

int home_miniplayer_ease_step(int from, int to, int elapsed_ms, int duration_ms) {
	if (duration_ms <= 0) {
		return to;
	}
	if (elapsed_ms <= 0) {
		return from;
	}
	if (elapsed_ms >= duration_ms) {
		return to;
	}
	int64_t t = (int64_t)elapsed_ms * 1024 / duration_ms;
	int64_t curved = t * t * (3 * 1024 - 2 * t) / (1024 * 1024);
	return from + (int)((int64_t)(to - from) * curved / 1024);
}

void gridpage_home_inset_apply(void) {
	if (!main_menu_screen) {
		return;
	}
	int inset = miniplayer_inset_h();
	for (int g = 0; g < tile_grid_count; g++) {
		tile_grid_t *t = &tile_grids[g];
		if (!t->grid || !t->cfg || lv_obj_get_parent(t->grid) != main_menu_screen) {
			continue;
		}
		if (t->is_text) {
			lv_obj_set_style_pad_bottom(t->grid, t->pad + inset, 0);
			continue;
		}
		bool simple = t->simple;
		bool rage_home = t->rage_home;
		if (rage_home) {
			// The Rage-os Home reserves its own bottom band; the mini-player
			// lives inside it and never changes tile geometry.
			continue;
		}
		int gap = simple ? THEME_SIMPLE_DARK_GAP : GRID_GAP;
		int padding = simple ? THEME_SIMPLE_DARK_GAP : t->cfg->padding;
		int top = t->clear_corner_buttons ? settingsrow_content_top(t->cfg) : t->cfg->top_bar_height;
		int usable_w = t->cfg->screen_width - (2 * padding);
		int usable_h = (t->cfg->screen_height - top) - (2 * padding) - inset;
		if (usable_h < 1) {
			usable_h = 1;
		}
		int tile_w = (usable_w - (t->columns - 1) * gap) / t->columns;
		int tile_h = (usable_h - (t->rows - 1) * gap) / t->rows;
		int count = (int)lv_obj_get_child_count(t->grid);
		for (int i = 0; i < count; i++) {
			lv_obj_t *tile = lv_obj_get_child(t->grid, i);
			int w = simple ? track_extent(usable_w, t->columns, gap, i % t->columns, true) : tile_w;
			int h = simple ? track_extent(usable_h, t->rows, gap, (i / t->columns) % t->rows, true) : tile_h;
			lv_obj_set_size(tile, w, h);
			if (simple) {
				lv_obj_t *img = tile_icon(tile);
				if (img) {
					tile_fit_simple_icon(tile, img, lv_image_get_src(img), t->clear_corner_buttons);
				}
			}
		}
	}
}

void gridpage_set_scrolling(lv_obj_t *grid) {
	if (!grid) {
		return;
	}
	lv_obj_set_scrollable(grid, true);
	lv_obj_set_scroll_dir(grid, LV_DIR_VER);
	lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_ACTIVE);
	// The text menu remembers whether the page scrolled before it took over,
	// and may have looked before this call: it has to know it does now.
	tile_grid_t *tg = tile_info(grid);
	if (tg) {
		tg->scrolls = true;
	}
	// No give past either end, so the page does not bounce under a pull from
	// the bottom edge, which belongs to the album carousel
	// (coverflow_attach_edge).
	lv_obj_set_scroll_elastic(grid, false);
	miniplayer_attach_scroll(grid);
}

// How long the scrollbar stays up when a page that scrolls is shown: long
// enough to be seen, short enough not to sit over the tiles.
#define SCROLL_HINT_MS 1500

static lv_timer_t *scroll_hint_timer;
static lv_obj_t *scroll_hint_grid;

static void scroll_hint_end_cb(lv_timer_t *timer) {
	(void)timer;
	scroll_hint_timer = NULL; // a repeat count of one deletes the timer after this call
	if (scroll_hint_grid) {
		lv_obj_set_scrollbar_mode(scroll_hint_grid, LV_SCROLLBAR_MODE_ACTIVE);
		scroll_hint_grid = NULL;
	}
}

void gridpage_hint_scroll(lv_obj_t *grid) {
	if (!grid || gridpage_text_menu() || !lv_obj_is_scrollable(grid)) {
		return;
	}
	// The page's real size: on its first showing nothing has laid it out yet.
	lv_obj_update_layout(grid);
	if (lv_obj_get_scroll_top(grid) + lv_obj_get_scroll_bottom(grid) <= 0) {
		return; // everything fits, nothing to hint at
	}
	if (scroll_hint_timer) {
		lv_timer_delete(scroll_hint_timer);
		scroll_hint_timer = NULL;
		if (scroll_hint_grid && scroll_hint_grid != grid) {
			lv_obj_set_scrollbar_mode(scroll_hint_grid, LV_SCROLLBAR_MODE_ACTIVE);
		}
	}
	scroll_hint_grid = grid;
	lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_ON);
	scroll_hint_timer = lv_timer_create(scroll_hint_end_cb, SCROLL_HINT_MS, NULL);
	lv_timer_set_repeat_count(scroll_hint_timer, 1);
}

// What the empty panel was built with, so it can go back to saying "scan"
// after it has said "no card", and the check that waits for the card.
typedef struct {
	const lv_image_dsc_t *icon;
	const char *text;
	lv_timer_t *card_timer;
	void (*card_back)(void);
} empty_panel_t;

// How often a panel saying "no card" looks for the card again.
#define CARD_CHECK_MS 1000

lv_obj_t *gridpage_empty_panel(lv_obj_t *screen, gui_config_t *cfg, const lv_image_dsc_t *icon, const char *text,
							   lv_event_cb_t scan_cb) {
	int top = settingsrow_content_top(cfg);

	lv_obj_t *panel = lv_obj_create(screen);
	lv_obj_remove_style_all(panel);
	lv_obj_set_size(panel, lv_pct(100), cfg->screen_height - top);
	lv_obj_align(panel, LV_ALIGN_TOP_LEFT, 0, top);
	lv_obj_set_style_pad_hor(panel, cfg->padding * 2, 0);
	lv_obj_set_style_pad_bottom(panel, cfg->padding * 2, 0);
	lv_obj_set_style_pad_row(panel, 22, 0);
	lv_obj_set_scrollable(panel, false);
	lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_hidden(panel, true);

	lv_obj_t *picture = lv_image_create(panel);
	lv_image_set_src(picture, icon);
	lv_obj_add_style(picture, &theme_style_icon, 0);
	lv_obj_set_style_image_recolor_opa(picture, LV_OPA_COVER, 0);

	lv_obj_t *label = lv_label_create(panel);
	lv_label_set_text(label, tr(text));
	lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(label, lv_pct(100));
	lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_style(label, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(label, &font_ui_24, 0);

	lv_obj_t *button = lv_btn_create(panel);
	lv_obj_set_size(button, 240, 68);
	lv_obj_add_style(button, &theme_style_card_pressed, LV_STATE_PRESSED);
	lv_obj_set_style_bg_color(button, theme()->accent, 0);
	lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
	theme_set_radius(button, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_shadow_width(button, 0, 0);
	lv_obj_add_event_cb(button, scan_cb, LV_EVENT_CLICKED, NULL);

	lv_obj_t *button_label = lv_label_create(button);
	lv_label_set_text(button_label, tr("scan"));
	lv_obj_set_style_text_font(button_label, &font_ui_24, 0);
	lv_obj_set_style_text_color(button_label, lv_color_white(), 0);
	lv_obj_center(button_label);

	empty_panel_t *state = calloc(1, sizeof(*state));
	if (state) {
		state->icon = icon;
		state->text = text;
	}
	lv_obj_set_user_data(panel, state);

	return panel;
}

// The panel's picture, line and button, in the order gridpage_empty_panel()
// creates them.
static void empty_panel_say(lv_obj_t *panel, const lv_image_dsc_t *icon, const char *text, bool button) {
	lv_image_set_src(lv_obj_get_child(panel, 0), icon);
	lv_label_set_text(lv_obj_get_child(panel, 1), tr(text));
	lv_obj_set_hidden(lv_obj_get_child(panel, 2), !button);
}

static void stop_card_check(empty_panel_t *state) {
	if (state && state->card_timer) {
		lv_timer_pause(state->card_timer);
	}
}

static void card_check_cb(lv_timer_t *timer) {
	lv_obj_t *panel = lv_timer_get_user_data(timer);
	empty_panel_t *state = lv_obj_get_user_data(panel);
	// Only while the panel is up on the page on show; a page left behind looks
	// again when it is opened.
	if (!state || lv_obj_is_hidden(panel) || lv_obj_get_screen(panel) != lv_screen_active()) {
		lv_timer_pause(timer);
		return;
	}
	if (gui_card_available()) {
		lv_timer_pause(timer);
		if (state->card_back) {
			state->card_back();
		}
	}
}

void gridpage_show_no_card(lv_obj_t *grid, lv_obj_t *panel, void (*card_back)(void)) {
	if (grid) {
		lv_obj_set_hidden(grid, true);
	}
	if (!panel) {
		return;
	}
	empty_panel_say(panel, &icon_sd_card, usb_storage_active() ? "usb_storage_shared" : "sd_card_missing", false);
	lv_obj_set_hidden(panel, false);

	empty_panel_t *state = lv_obj_get_user_data(panel);
	if (!state) {
		return;
	}
	state->card_back = card_back;
	if (!state->card_timer) {
		state->card_timer = lv_timer_create(card_check_cb, CARD_CHECK_MS, panel);
	}
	lv_timer_resume(state->card_timer);
}

void gridpage_show_empty(lv_obj_t *grid, lv_obj_t *panel, bool empty) {
	if (grid) {
		if (empty) {
			lv_obj_set_hidden(grid, true);
		} else {
			lv_obj_set_hidden(grid, false);
		}
	}
	if (panel) {
		empty_panel_t *state = lv_obj_get_user_data(panel);
		stop_card_check(state);
		if (state) {
			empty_panel_say(panel, state->icon, state->text, true);
		}
		if (empty) {
			// The accent may have changed since the panel was built.
			lv_obj_set_style_bg_color(lv_obj_get_child(panel, 2), theme()->accent, 0);
			lv_obj_set_hidden(panel, false);
		} else {
			lv_obj_set_hidden(panel, true);
		}
	}
}
