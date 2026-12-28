#include "main_menu.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/gui/library/audiobooks.h"
#include "src/gui/shell/gridpage.h"
#include "src/gui/shell/gui.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/morepage.h"
#include "src/gui/library/music.h"
#include "src/gui/settings/settings.h"
#include "src/gui/streaming/streaming.h"
#include "src/gui/wireless/wireless.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/gui/shell/topbar.h"
#include "src/system/core/config.h"

#include "lvgl/lvgl.h"

#define MAIN_MENU_COUNT 6

lv_obj_t *main_menu_screen;

static lv_obj_t *main_menu_grid;
static gui_config_t *main_menu_cfg;
static int icon_theme = ICON_THEME_METRO;

enum {
	HOME_MUSIC = 0,
	HOME_STREAMING,
	HOME_WIRELESS,
	HOME_AUDIOBOOKS,
	HOME_SETTINGS,
	HOME_MORE,
};

static grid_entry_t home_entry(int item, bool metro) {
	// Music and Audiobooks both open with the card out or at a computer, and
	// say so on their own page.
	switch (item) {
	case HOME_MUSIC:
		return (grid_entry_t){"music", metro ? &icon_menu_metro_music : &icon_menu_music, &music_screen, NULL,
							  metro, !metro, NULL};
	case HOME_STREAMING:
		return (grid_entry_t){"streaming", metro ? &icon_menu_metro_streaming : &icon_menu_streaming,
							  &streaming_screen, NULL, metro, !metro, NULL};
	case HOME_WIRELESS:
		return (grid_entry_t){"wireless", metro ? &icon_menu_metro_wireless : &icon_menu_wireless,
							  &wireless_screen, NULL, metro, !metro, NULL};
	case HOME_AUDIOBOOKS:
		return (grid_entry_t){"audiobooks", metro ? &icon_menu_metro_audiobooks : &icon_menu_audiobooks,
							  &audiobooks_screen, NULL, metro, !metro, NULL};
	case HOME_SETTINGS:
		return (grid_entry_t){"settings", metro ? &icon_menu_metro_settings : &icon_menu_settings,
							  &settings_screen, NULL, metro, !metro, NULL};
	default:
		// The door to the More page, which holds the DAC and anything else
		// that does not fit. The main menu has exactly six tiles, and one of
		// them has to be able to keep growing.
		return (grid_entry_t){"more", metro ? &icon_menu_metro_more : &icon_menu_more, &morepage_screen, NULL,
							  metro, !metro, NULL};
	}
}

static void fill_entries(grid_entry_t entries[MAIN_MENU_COUNT]) {
	bool metro = icon_theme == ICON_THEME_METRO;
	// Metro home, always: the fixed six-tile order, with no Rage-os home cards,
	// order or [home] tiles override.
	static const int order[MAIN_MENU_COUNT] = {HOME_MUSIC, HOME_STREAMING, HOME_WIRELESS, HOME_AUDIOBOOKS,
											   HOME_MORE, HOME_SETTINGS};
	for (int i = 0; i < MAIN_MENU_COUNT; i++) {
		entries[i] = home_entry(order[i], metro);
	}
}

static void rebuild_menu(void) {
	if (!main_menu_grid || !main_menu_cfg) {
		return;
	}
	grid_entry_t entries[MAIN_MENU_COUNT];
	fill_entries(entries);
	gridpage_set_entries(main_menu_grid, main_menu_cfg, entries, MAIN_MENU_COUNT, 2, 3, false);
}

void main_menu_refresh(void) { rebuild_menu(); }

static icon_theme_refresh_cb_t *icon_refresh_cbs;
static int icon_refresh_cb_count;
static int icon_refresh_cb_capacity;

void main_menu_register_icon_refresh(icon_theme_refresh_cb_t cb) {
	if (!cb) {
		return;
	}
	if (icon_refresh_cb_count == icon_refresh_cb_capacity) {
		int wanted = icon_refresh_cb_capacity ? icon_refresh_cb_capacity * 2 : 8;
		icon_theme_refresh_cb_t *grown = realloc(icon_refresh_cbs, (size_t)wanted * sizeof(*grown));
		if (!grown) {
			fprintf(stderr, "main_menu: out of memory for icon refresh callback %d\n",
					icon_refresh_cb_count + 1);
			return;
		}
		icon_refresh_cbs = grown;
		icon_refresh_cb_capacity = wanted;
	}
	icon_refresh_cbs[icon_refresh_cb_count++] = cb;
}

int main_menu_icon_theme(void) { return icon_theme; }

void main_menu_set_icon_theme(int theme) {
	if (theme < 0 || theme >= ICON_THEME_COUNT) {
		return;
	}
	bool changed = theme != icon_theme;
	icon_theme = theme;
	config_set_int("ui", "icon_theme", theme);
	config_save();
	if (changed) {
		rebuild_menu();
		gridpage_refresh_icon_style();
		for (int i = 0; i < icon_refresh_cb_count; i++) {
			icon_refresh_cbs[i]();
		}
	}
}

void main_menu_init(gui_config_t *cfg) {
	main_menu_cfg = cfg;
	long saved = config_get_int("ui", "icon_theme", ICON_THEME_METRO);
	if (saved < 0 || saved >= ICON_THEME_COUNT) {
		saved = ICON_THEME_METRO;
	}
	icon_theme = (int)saved;

	grid_entry_t entries[MAIN_MENU_COUNT];
	fill_entries(entries);
	main_menu_grid = gridpage_build(main_menu_screen, cfg, entries, MAIN_MENU_COUNT, 2, 3, false);
}
