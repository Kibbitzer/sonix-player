#include "gearboypage.h"

#include "src/gui/gba/gbapage.h"
#include "src/gui/gba/gbaplay.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl/lvgl.h"

#include "src/gui/fonts/fonts.h"
#include "src/gui/gearboy/gearboyplay.h"
#include "src/gui/gearboy/gearboysettings.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/system/core/lang.h"
#include "src/system/gearboy/gbdb.h"

lv_obj_t *gearboypage_screen;

static lv_obj_t *list_box;
static lv_obj_t *status_label;
static lv_obj_t *btn_gb;
static lv_obj_t *btn_gbc;
static lv_obj_t *btn_gba;

// Which pill is selected. ROMs live in separate folders (Games/GB,
// Games/GBC, Games/GBA) for different machines, so they are shown as
// separate lists rather than one list needing a subtitle on every
// entry. The GBA pill (and its scanner, gbapage_scan) exists only in
// a GBA_CORE build; without it this page is exactly the GB|GBC one.
enum { VIEW_GB = 0, VIEW_GBC = 1, VIEW_GBA = 2 };
static int view;

static const char *sd_root;

#if GBA_CORE
// The GBA list, scanned apart from the GB/GBC one: its own array,
// its own synchronous header scan (gbapage.c), no CRC pass.
static gbarom_t gba_roms[GBA_PAGE_MAX_ROMS];
static int gba_rom_count;
#endif

// The list the rows are showing. Rows carry the index, not the pointer, so the
// array can be freed and rebuilt without a surviving row dangling.
static gbrom_t *roms;
static int rom_count;

// Bumped on every scan. The thread carries the generation it started with and
// compares it on return: if the page was closed and reopened meanwhile, its
// result is stale and gets dropped instead of overwriting the newer one.
static uint32_t scan_generation;
static bool scanning;

typedef struct {
	uint32_t generation;
	gbrom_t *list;
	int count;
} scan_result_t;

static void open_rom_cb(lv_event_t *e) {
	// The release of a back swipe lands on whichever row is under the finger:
	// without this, swiping back from here would launch a game.
	if (switcher_back_drag_active() || player_sheet_drag_active()) {
		return;
	}

	int index = (int)(intptr_t)lv_event_get_user_data(e);
#if GBA_CORE
	if (view == VIEW_GBA) {
		if (index < 0 || index >= gba_rom_count) {
			return;
		}
		gbaplay_open(gba_roms[index].path, gba_roms[index].name);
		return;
	}
#endif
	if (index < 0 || index >= rom_count || !roms) {
		return;
	}
	gearboyplay_open(roms[index].path, roms[index].name);
}

// settingsrow_action() is the canonical row of this interface: same height,
// radius, font and pressed state, and no chevron, because tapping it starts a
// game rather than opening a page.
//
// The name is not a UI label, it comes from the cartridge database. tr() passes
// it through unchanged, since a missing key returns the string it was given.
static void add_row(int index) {
#if GBA_CORE
	if (view == VIEW_GBA) {
		settingsrow_action(list_box, gba_roms[index].name, open_rom_cb, (void *)(intptr_t)index);
		return;
	}
#endif
	settingsrow_action(list_box, roms[index].name, open_rom_cb, (void *)(intptr_t)index);
}

static void refresh_view_buttons(void) {
	lv_obj_t *const buttons[] = {btn_gb, btn_gbc, btn_gba};
	const int views[] = {VIEW_GB, VIEW_GBC, VIEW_GBA};

	for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
		if (!buttons[i]) {
			continue;
		}
		bool on = views[i] == view;
		lv_obj_set_style_bg_color(buttons[i], on ? theme()->accent : theme()->surface_pressed, 0);
		lv_obj_set_style_text_color(lv_obj_get_child(buttons[i], 0), on ? lv_color_white() : theme()->text_primary, 0);
	}
}

static void rebuild_rows(void) {
	lv_obj_clean(list_box);

	int shown = 0;
#if GBA_CORE
	if (view == VIEW_GBA) {
		for (int i = 0; i < gba_rom_count; i++) {
			add_row(i);
			shown++;
		}
	} else
#endif
		for (int i = 0; i < rom_count; i++) {
			if (roms[i].color == (view == VIEW_GBC)) {
				add_row(i);
				shown++;
			}
		}

	if (shown > 0) {
		lv_obj_set_hidden(status_label, true);
		return;
	}

#if GBA_CORE
	if (view == VIEW_GBA) {
		lv_label_set_text(status_label, tr("gba_empty_note"));
	} else
#endif
	{
		lv_label_set_text(status_label, view == VIEW_GBC ? tr("gearboy_empty_note") : tr("gearboy_empty_gb_note"));
	}
	lv_obj_set_hidden(status_label, false);
}

static void pick_view_cb(lv_event_t *e) {
	if (switcher_back_drag_active() || player_sheet_drag_active()) {
		return;
	}
	view = (int)(intptr_t)lv_event_get_user_data(e);
#if GBA_CORE
	if (view == VIEW_GBA) {
		// The header scan is one small read per candidate: resync
		// the GBA list on every switch to its pill.
		gba_rom_count = gbapage_scan(gba_roms, GBA_PAGE_MAX_ROMS, sd_root);
	}
#endif
	refresh_view_buttons();
	rebuild_rows();
	lv_obj_scroll_to_y(list_box, 0, LV_ANIM_OFF);
}

static lv_obj_t *make_view_choice(lv_obj_t *parent, const char *text, int which) {
	lv_obj_t *btn = lv_btn_create(parent);
	lv_obj_set_size(btn, LV_SIZE_CONTENT, 56);
	lv_obj_set_style_pad_hor(btn, 26, 0);
	theme_set_radius(btn, LV_RADIUS_CIRCLE, 0); // Adwaita pill button
	lv_obj_set_style_shadow_width(btn, 0, 0);
	lv_obj_set_style_border_width(btn, 0, 0);
	lv_obj_add_event_cb(btn, pick_view_cb, LV_EVENT_CLICKED, (void *)(intptr_t)which);

	// "GB" and "GBC" arrive as tags ("gearboy_gb"/"gearboy_gbc") and go through
	// tr(): each language maps them to the right capitalization, so the pills
	// never show up lowercase.
	lv_obj_t *label = lv_label_create(btn);
	lv_label_set_text(label, tr(text));
	lv_obj_set_style_text_font(label, &font_ui_24, 0);
	lv_obj_center(label);

	return btn;
}

// ---------------------------------------------------------------------------
// the scan
// ---------------------------------------------------------------------------
//
// On its own thread because the first pass reads every ROM end to end to
// compute its CRC32: eight megabytes of cartridge takes well over a second on
// this card, and doing it on the UI thread freezes the page. Later passes are
// answered from the cache and read nothing, but they take the same path.

static void scan_done_cb(void *user) {
	scan_result_t *res = user;

	if (res->generation != scan_generation) {
		// Stale: the page was closed and reopened while the thread worked.
		free(res->list);
		free(res);
		return;
	}

	free(roms);
	roms = res->list;
	rom_count = res->count;
	scanning = false;

	rebuild_rows();
	free(res);
}

static void *scan_thread(void *arg) {
	uint32_t generation = (uint32_t)(uintptr_t)arg;

	gbrom_t *list = NULL;
	int count = gbdb_scan(&list, NULL, NULL);
	if (count < 0) {
		count = 0;
	}

	scan_result_t *res = malloc(sizeof(*res));
	if (!res) {
		free(list);
		return NULL;
	}
	res->generation = generation;
	res->list = list;
	res->count = count;

	gui_post(scan_done_cb, res);
	return NULL;
}

static void start_scan(void) {
	if (scanning) {
		return;
	}
	scanning = true;
	scan_generation++;

	lv_label_set_text(status_label, tr("gearboy_looking_for_games"));
	lv_obj_set_hidden(status_label, false);

	pthread_t t;
	if (pthread_create(&t, NULL, scan_thread, (void *)(uintptr_t)scan_generation) != 0) {
		scanning = false;
		lv_label_set_text(status_label, tr("gearboy_search_failed"));
		return;
	}
	pthread_detach(t);
}

static void screen_loaded_cb(lv_event_t *e) {
	(void)e;
	refresh_view_buttons();
	lv_obj_scroll_to_y(list_box, 0, LV_ANIM_OFF);
	// Rescan on every entry: the card may have been removed, reinserted or
	// filled elsewhere. With a warm cache it costs one directory read.
	start_scan();
#if GBA_CORE
	if (view == VIEW_GBA) {
		gba_rom_count = gbapage_scan(gba_roms, GBA_PAGE_MAX_ROMS, sd_root);
		rebuild_rows();
	}
#endif
}

// The top-right gear, like the one on the Music page: opens the
// emulator settings in the guise of the selected pill.
static void open_settings_cb(lv_event_t *e) {
	(void)e;
#if GBA_CORE
	gearboysettings_set_for_gba(view == VIEW_GBA);
#else
	gearboysettings_set_for_gba(false);
#endif
	switch_screen(gearboysettings_screen);
}

void gearboypage_init(gui_config_t *cfg) {
	sd_root = cfg->sd_root_path;

	lv_obj_add_style(gearboypage_screen, &theme_style_screen, 0);
	lv_obj_t *page_title = settingsrow_title(gearboypage_screen, cfg, "gearboy");
	settingsrow_title_corner_slots(page_title, cfg, 1);

	{
		lv_obj_t *button = lv_btn_create(gearboypage_screen);
		lv_obj_set_size(button, 56, 56);
		lv_obj_set_style_bg_opa(button, LV_OPA_TRANSP, 0);
		lv_obj_set_style_border_width(button, 0, 0);
		lv_obj_set_style_shadow_width(button, 0, 0);
		lv_obj_set_style_pad_all(button, 0, 0);
		lv_obj_align(button, LV_ALIGN_TOP_RIGHT, -cfg->padding, cfg->padding + cfg->top_bar_height);
		lv_obj_add_event_cb(button, open_settings_cb, LV_EVENT_CLICKED, NULL);

		lv_obj_t *icon = lv_image_create(button);
		lv_image_set_src(icon, &icon_music_settings);
		lv_obj_add_style(icon, &theme_style_icon, 0);
		lv_obj_center(icon);
	}

	int content_top = settingsrow_content_top(cfg);

	// The pills stay put while only the list below them scrolls. Same
	// construction as the Audiobooks page: a fixed column holding the chooser
	// row and, under it, the list.
	lv_obj_t *container = lv_obj_create(gearboypage_screen);
	lv_obj_set_size(container, lv_pct(100), cfg->screen_height - content_top);
	lv_obj_align(container, LV_ALIGN_TOP_LEFT, 0, content_top);
	lv_obj_set_style_bg_opa(container, 0, 0);
	lv_obj_set_style_border_width(container, 0, 0);
	theme_set_radius(container, 0, 0);
	lv_obj_set_style_pad_hor(container, cfg->padding, 0);
	lv_obj_set_style_pad_ver(container, 0, 0);
	lv_obj_set_style_pad_gap(container, 12, 0);
	lv_obj_set_scrollable(container, false);
	lv_obj_set_flex_flow(container, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(container, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	switcher_attach_back_gesture(container);

	lv_obj_t *chooser = lv_obj_create(container);
	lv_obj_set_size(chooser, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(chooser, 0, 0);
	lv_obj_set_style_border_width(chooser, 0, 0);
	lv_obj_set_style_pad_all(chooser, 0, 0);
	lv_obj_set_style_pad_gap(chooser, 10, 0);
	lv_obj_set_scrollable(chooser, false);
	lv_obj_set_flex_flow(chooser, LV_FLEX_FLOW_ROW);

	btn_gb = make_view_choice(chooser, "gearboy_gb", VIEW_GB);
	btn_gbc = make_view_choice(chooser, "gearboy_gbc", VIEW_GBC);
#if GBA_CORE
	btn_gba = make_view_choice(chooser, "gearboy_gba", VIEW_GBA);
#endif

	list_box = lv_obj_create(container);
	lv_obj_set_width(list_box, lv_pct(100));
	lv_obj_set_flex_grow(list_box, 1);
	lv_obj_set_style_bg_opa(list_box, 0, 0);
	lv_obj_set_style_border_width(list_box, 0, 0);
	theme_set_radius(list_box, 0, 0);
	lv_obj_set_style_pad_all(list_box, 0, 0);
	lv_obj_set_style_pad_bottom(list_box, cfg->padding, 0);
	lv_obj_set_style_pad_gap(list_box, 10, 0);
	lv_obj_set_flex_flow(list_box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(list_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scroll_dir(list_box, LV_DIR_VER);
	switcher_attach_back_gesture(list_box);

	status_label = lv_label_create(gearboypage_screen);
	lv_label_set_text(status_label, "");
	lv_label_set_long_mode(status_label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(status_label, lv_pct(80));
	lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(status_label, &font_ui_20, 0);
	lv_obj_add_style(status_label, &theme_style_text_dim, 0);
	lv_obj_center(status_label);

	refresh_view_buttons();
	theme_register_refresh(refresh_view_buttons);

	lv_obj_add_event_cb(gearboypage_screen, screen_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	switcher_attach_back_gesture(gearboypage_screen);
}
