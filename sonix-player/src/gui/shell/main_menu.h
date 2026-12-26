#ifndef MAIN_MENU_H
#define MAIN_MENU_H

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

extern lv_obj_t *main_menu_screen;

// Settings -> Appearance -> Main menu icons, stored as [ui] icon_theme.
// Metro is the default, preserving the monochrome Material Design look;
// Original selects the multicolour menu_*.png artwork.
#define ICON_THEME_ORIGINAL 0
#define ICON_THEME_METRO 1
#define ICON_THEME_COUNT 2

int main_menu_icon_theme(void);
void main_menu_set_icon_theme(int theme);

// Non-grid pictures that also switch between the multicolour PNGs and the
// Metro glyphs (the DAC, SonixLink and receiver page stand-ins) register here
// to be repainted when the setting changes.
typedef void (*icon_theme_refresh_cb_t)(void);
void main_menu_register_icon_refresh(icon_theme_refresh_cb_t cb);

void main_menu_init(gui_config_t *cfg);
void main_menu_refresh(void);

#endif
