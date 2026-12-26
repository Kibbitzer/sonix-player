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
#include "src/gui/shell/rageos_ui.h"
#include "src/gui/library/music.h"
#include "src/gui/settings/rageos.h"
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

static const char *const home_screen_keys[MAIN_MENU_COUNT] = {
	"music", "streaming", "wireless", "audiobooks", "settings", "more",
};

static grid_entry_t home_entry(int item, bool metro) {
	// Music and Audiobooks both open with the card out or at a computer, and
	// say so on their own page.
	switch (item) {
	case HOME_MUSIC:
		return (grid_entry_t){"music", metro ? &icon_menu_metro_music : &icon_menu_music, &music_screen, NULL,
							  metro, !metro, NULL, "home_sub_music"};
	case HOME_STREAMING:
		return (grid_entry_t){"streaming", metro ? &icon_menu_metro_streaming : &icon_menu_streaming,
							  &streaming_screen, NULL, metro, !metro, NULL, "home_sub_streaming"};
	case HOME_WIRELESS:
		return (grid_entry_t){"wireless", metro ? &icon_menu_metro_wireless : &icon_menu_wireless,
							  &wireless_screen, NULL, metro, !metro, NULL, "home_sub_wireless"};
	case HOME_AUDIOBOOKS:
		return (grid_entry_t){"audiobooks", metro ? &icon_menu_metro_audiobooks : &icon_menu_audiobooks,
							  &audiobooks_screen, NULL, metro, !metro, NULL, "home_sub_audiobooks"};
	case HOME_SETTINGS:
		return (grid_entry_t){"settings", metro ? &icon_menu_metro_settings : &icon_menu_settings,
							  &settings_screen, NULL, metro, !metro, NULL, "home_sub_settings"};
	default:
		// The door to the More page, which holds the DAC and anything else
		// that does not fit. The main menu has exactly six tiles, and one of
		// them has to be able to keep growing.
		return (grid_entry_t){"more", metro ? &icon_menu_metro_more : &icon_menu_more, &morepage_screen, NULL,
							  metro, !metro, NULL, "home_sub_more"};
	}
}

static int home_screen_key_index(const char *key, size_t len) {
	for (int i = 0; i < MAIN_MENU_COUNT; i++) {
		if (strlen(home_screen_keys[i]) == len && strncmp(key, home_screen_keys[i], len) == 0) {
			return i;
		}
	}
	if (len == 8 && strncmp(key, "networks", len) == 0) {
		return HOME_WIRELESS;
	}
	return -1;
}

static void fill_entries(grid_entry_t entries[MAIN_MENU_COUNT]) {
	bool metro = icon_theme == ICON_THEME_METRO;
	int order[MAIN_MENU_COUNT] = {HOME_MUSIC, HOME_STREAMING, HOME_WIRELESS, HOME_AUDIOBOOKS, HOME_MORE,
								  HOME_SETTINGS};
	if (rageos_feature_get(RAGEOS_FEATURE_HOME_SCREEN)) {
		// Rage-os home screen order: Settings before More, and an optional
		// [home] tiles list reorders the six built-in tiles. Unknown or
		// duplicated names are ignored and missing ones are appended.
		order[0] = HOME_MUSIC;
		order[1] = HOME_STREAMING;
		order[2] = HOME_WIRELESS;
		order[3] = HOME_AUDIOBOOKS;
		order[4] = HOME_SETTINGS;
		order[5] = HOME_MORE;
		const char *saved = config_get("home", "tiles", NULL);
		if (saved && saved[0]) {
			bool seen[MAIN_MENU_COUNT] = {false};
			int out = 0;
			int custom[MAIN_MENU_COUNT];
			const char *p = saved;
			while (*p && out < MAIN_MENU_COUNT) {
				const char *end = strchr(p, ',');
				size_t len = end ? (size_t)(end - p) : strlen(p);
				while (len > 0 && (*p == ' ' || *p == '\t')) {
					p++;
					len--;
				}
				while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) {
					len--;
				}
				int item = home_screen_key_index(p, len);
				if (item >= 0 && !seen[item]) {
					seen[item] = true;
					custom[out++] = item;
				}
				if (!end) {
					break;
				}
				p = end + 1;
			}
			for (int i = 0; i < MAIN_MENU_COUNT; i++) {
				if (!seen[order[i]]) {
					custom[out++] = order[i];
				}
			}
			for (int i = 0; i < MAIN_MENU_COUNT; i++) {
				order[i] = custom[i];
			}
		}
	}
	for (int i = 0; i < MAIN_MENU_COUNT; i++) {
		entries[i] = home_entry(order[i], metro);
	}
}

static bool rage_home_ui(void) {
	return rageos_feature_get(RAGEOS_FEATURE_HOME_SCREEN) && theme_get_mode() != THEME_MODE_SIMPLE_DARK &&
		   !gridpage_text_menu();
}

static void rebuild_menu(void) {
	if (!main_menu_grid || !main_menu_cfg) {
		return;
	}
	grid_entry_t entries[MAIN_MENU_COUNT];
	fill_entries(entries);
	gridpage_set_entries(main_menu_grid, main_menu_cfg, entries, MAIN_MENU_COUNT, 2, 3, false);
	if (main_menu_screen) {
		topbar_tint_on_screen(main_menu_screen, rage_home_ui(), RAGEOS_COLOR_BG, RAGEOS_COLOR_TEXT);
	}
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
	topbar_tint_on_screen(main_menu_screen, rage_home_ui(), RAGEOS_COLOR_BG, RAGEOS_COLOR_TEXT);
}
