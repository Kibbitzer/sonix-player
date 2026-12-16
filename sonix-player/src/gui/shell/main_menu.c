#include "main_menu.h"

#include <stdint.h>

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

#include "lvgl/lvgl.h"

lv_obj_t *main_menu_screen;

void main_menu_init(gui_config_t *cfg) {
	// Music and Audiobooks both open with the card out or at a computer, and
	// say so on their own page.
	// White monochrome Metro glyphs (mono_icon): gridpage recolours them
	// white on the coloured metro tile, and to the theme's text colour off
	// metro. The multicolour menu_* PNGs remain for the section grids.
	const grid_entry_t entries[] = {
		{"music", &icon_menu_metro_music, &music_screen, NULL, true},
		{"streaming", &icon_menu_metro_streaming, &streaming_screen, NULL, true},
		{"wireless", &icon_menu_metro_wireless, &wireless_screen, NULL, true},
		{"audiobooks", &icon_menu_metro_audiobooks, &audiobooks_screen, NULL, true},
		// The door to the More page, which holds the DAC and anything else
		// that does not fit. The main menu has exactly six tiles, and one of
		// them has to be able to keep growing.
		{"more", &icon_menu_metro_more, &morepage_screen, NULL, true},
		{"settings", &icon_menu_metro_settings, &settings_screen, NULL, true},
	};

	gridpage_build(main_menu_screen, cfg, entries, (int)(sizeof(entries) / sizeof(entries[0])), 2, 3, false);
}
