#ifndef TAGEDIT_H
#define TAGEDIT_H

#include <stdbool.h>

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

extern lv_obj_t *tagedit_screen;
void tagedit_init(gui_config_t *cfg);
void tagedit_open(const char *path);

#endif
