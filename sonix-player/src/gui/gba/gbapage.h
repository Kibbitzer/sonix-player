#ifndef GUI_GBAPAGE_H
#define GUI_GBAPAGE_H

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// The GBA game list (G1 minimum): whatever .gba files are in
// Games/GBA on the card, named by file. The full G2 page (header
// names, database, touch controls on the play screen) replaces this.

extern lv_obj_t *gbapage_screen;

void gbapage_init(gui_config_t *cfg);

#endif /* GUI_GBAPAGE_H */
