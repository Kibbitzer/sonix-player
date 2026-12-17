#ifndef GUI_GBAPLAY_H
#define GUI_GBAPLAY_H

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// The GBA play screen (G1 minimum): the 480x320 picture and nothing
// else. Tapping the picture pauses/resumes; leaving the page (back
// gesture or back button) stops the game. Touch controls and the
// in-game menu are G2 (see src/gui/gba/README.md).

extern lv_obj_t *gbaplay_screen;

void gbaplay_init(gui_config_t *cfg);

// Starts a game and opens the screen.
void gbaplay_open(const char *rom_path, const char *title);

#endif /* GUI_GBAPLAY_H */
