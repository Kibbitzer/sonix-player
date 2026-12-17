#include "morepage.h"

#include "lvgl/lvgl.h"

#include "src/gui/audio/dacpage.h"
#include "src/gui/audio/metronomepage.h"
#include "src/gui/ebook/ebookpage.h"
#include "src/gui/flappybird/flappybird.h"
#include "src/gui/library/filespage.h"
#include "src/gui/gearboy/gearboypage.h"
#include "src/gui/gba/gbapage.h"
#include "src/gui/shell/gridpage.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/settingsrow.h"

lv_obj_t *morepage_screen;

void morepage_init(gui_config_t *cfg) {
	const grid_entry_t entries[] = {
		{"dac", &icon_menu_dac, &dacpage_screen, NULL, false, false, &icon_menu_metro_dac},
#if GB_CORE
		// The Game Boy emulator. Present only when the binary was built with
		// GB=1 (see the Makefile).
		{"gearboy", &icon_menu_gearboy, &gearboypage_screen, NULL, false, false, &icon_menu_metro_gearboy},
#endif
#if GBA_CORE
		// The Game Boy Advance emulator, on its own switch (default on):
		// GBA_CORE=0 drops this tile and the gpSP objects, GB/GBC stay.
		// The gearboy icon stands in until GBA gets its own.
		{"gba", &icon_menu_gearboy, &gbapage_screen, NULL, false, false, &icon_menu_metro_gearboy},
#endif
		// An action rather than a screen: the shelf reads the Ebook folder again
		// every time it is opened, so a book copied onto the card turns up
		// without a restart.
		{"books", &icon_menu_books, NULL, ebookpage_open, false, false, &icon_menu_metro_books},
		// An action for the same reason the shelf is one: the listing is read
		// when the page is entered, so a card that changed under the player
		// shows what is on it now.
		{"file_explorer", &icon_menu_file_explorer, NULL, filespage_open, false, false,
		 &icon_menu_metro_file_explorer},
		// An action: the artwork is read from the resource tree on the way in.
		{"flappy_bird", &icon_menu_flappy_bird, NULL, flappybird_open, false, false,
		 &icon_menu_metro_flappy_bird},
		{"metronome", &icon_menu_metronome, &metronomepage_screen, NULL, false, false,
		 &icon_menu_metro_metronome},
	};

	// Two columns by three rows, like the Music and Wireless pages, so a tile
	// here is exactly the size of a tile there. The grid is laid out as full
	// even with fewer entries, so the only tile sits where it would with six --
	// top left -- instead of floating in the middle of a page of its own.
	// With the GBA tile there are seven, one past the 2x3 grid, so the
	// grid scrolls (as the Music page's does) rather than clipping it.
	lv_obj_t *grid = gridpage_build(morepage_screen, cfg, entries,
									(int)(sizeof(entries) / sizeof(entries[0])), 2, 3, true);
	gridpage_set_scrolling(grid);

	settingsrow_title(morepage_screen, cfg, "more");
}
