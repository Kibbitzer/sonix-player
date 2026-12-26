#ifndef SONIX_IPODMODE_H
#define SONIX_IPODMODE_H

#include <stdbool.h>

#include "src/gui/shell/gui.h"

bool ipod_mode_enabled(void);
void ipod_mode_open(gui_config_t *cfg);
void ipod_mode_release_artwork(void);

#endif
