#ifndef GUI_GBAPLAY_H
#define GUI_GBAPLAY_H

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// The GBA play screen: the 480x320 picture (240x160 upscaled 2x by the
// facade) at the top of the panel, touch controls below and around
// it, and the in-game menu in the middle of the picture. Leaving the
// page stops the game; the menu's rows save/load the single state
// slot and quit. No back swipe here, as in gearboyplay.c.

extern lv_obj_t *gbaplay_screen;

void gbaplay_init(gui_config_t *cfg);

// Starts a game and opens the screen.
void gbaplay_open(const char *rom_path, const char *title);

#endif /* GUI_GBAPLAY_H */
