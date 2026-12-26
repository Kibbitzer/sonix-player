#include "morepage.h"

#include "lvgl/lvgl.h"

#include "src/gui/audio/dacpage.h"
#include "src/gui/audio/metronomepage.h"
#include "src/gui/ebook/ebookpage.h"
#include "src/gui/flappybird/flappybird.h"
#include "src/gui/library/filespage.h"
#include "src/gui/gearboy/gearboypage.h"
#include "src/gui/nowplaying/ipodmode.h"
#include "src/gui/settings/rageos.h"
#include "src/gui/shell/gridpage.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/settingsrow.h"

lv_obj_t *morepage_screen;

static gui_config_t *grid_cfg;
static lv_obj_t *morepage_grid;

static void open_ipod(void) { ipod_mode_open(grid_cfg); }

static int build_entries(grid_entry_t entries[8]) {
	int count = 0;
	entries[count++] = (grid_entry_t){"dac", &icon_menu_dac, &dacpage_screen, NULL, false, false,
									   &icon_menu_metro_dac};
	if (rageos_feature_get(RAGEOS_FEATURE_IPOD_MODE)) {
		entries[count++] = (grid_entry_t){"ipod", &icon_ipod, NULL, open_ipod, false, false, NULL};
	}
#if GB_CORE
	// The Game Boy emulator. Present only when the binary was built with
	// GB=1 (see the Makefile).
	entries[count++] =
		(grid_entry_t){"gearboy", &icon_menu_gearboy, &gearboypage_screen, NULL, false, false,
					   &icon_menu_metro_gearboy};
#endif
	// An action rather than a screen: the shelf reads the Ebook folder again
	// every time it is opened, so a book copied onto the card turns up
	// without a restart.
	entries[count++] = (grid_entry_t){"books", &icon_menu_books, NULL, ebookpage_open, false, false,
									  &icon_menu_metro_books};
	// An action for the same reason the shelf is one: the listing is read
	// when the page is entered, so a card that changed under the player
	// shows what is on it now.
	entries[count++] = (grid_entry_t){"file_explorer", &icon_menu_file_explorer, NULL, filespage_open, false,
									  false, &icon_menu_metro_file_explorer};
	// An action: the artwork is read from the resource tree on the way in.
	entries[count++] = (grid_entry_t){"flappy_bird", &icon_menu_flappy_bird, NULL, flappybird_open, false, false,
									  &icon_menu_metro_flappy_bird};
	entries[count++] = (grid_entry_t){"metronome", &icon_menu_metronome, &metronomepage_screen, NULL, false, false,
									  &icon_menu_metro_metronome};
	return count;
}

void morepage_refresh(void) {
	if (!morepage_grid || !grid_cfg) {
		return;
	}
	grid_entry_t entries[8];
	int count = build_entries(entries);
	gridpage_set_entries(morepage_grid, grid_cfg, entries, count, 2, 3, true);
}

void morepage_init(gui_config_t *cfg) {
	grid_cfg = cfg;
	grid_entry_t entries[8];
	int count = build_entries(entries);

	// Two columns by three rows, like the Music and Wireless pages, so a tile
	// here is exactly the size of a tile there. The grid is laid out as full
	// even with fewer entries, so the only tile sits where it would with six --
	// top left -- instead of floating in the middle of a page of its own.
	// GBA lives inside the Gearboy tile now (its GB|GBC|GBA pills).
	morepage_grid = gridpage_build(morepage_screen, cfg, entries, count, 2, 3, true);
	gridpage_set_scrolling(morepage_grid);

	settingsrow_title(morepage_screen, cfg, "more");
}
