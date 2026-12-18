#ifndef GEARBOYSETTINGS_H
#define GEARBOYSETTINGS_H

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// The emulator settings: Game Boy palette, shader (the real panel's pixel
// grid), GBC colour correction, boot ROM at startup -- or, in GBA mode, the
// GBA shader and display orientation. Opened from the emulator page's gear
// icon and from the in-game menus' settings entries; changes take effect at
// once, including mid-game, except boot ROMs which apply from the next game.
extern lv_obj_t *gearboysettings_screen;

// One page, two guises: Gearboy (palette/shader/colour correction/boot
// ROM) or GBA (shader/orientation). The caller picks by setting this
// flag before switching here -- the emulator page's gear (by its
// selected pill) and the GBA in-game menu (always GBA). The page
// reapplies its cards and title on every entry.
void gearboysettings_set_for_gba(bool gba);

void gearboysettings_init(gui_config_t *cfg);

#endif /* GEARBOYSETTINGS_H */
