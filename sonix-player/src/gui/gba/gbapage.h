#ifndef GUI_GBAPAGE_H
#define GUI_GBAPAGE_H

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// The GBA game list: valid .gba cartridges in Games/GBA on the card,
// named by their header title (file name when the header has none),
// sorted by that name, rescanned on every entry.

extern lv_obj_t *gbapage_screen;

void gbapage_init(gui_config_t *cfg);

#endif /* GUI_GBAPAGE_H */
