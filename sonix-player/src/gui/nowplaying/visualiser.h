#ifndef SONIX_VISUALISER_H
#define SONIX_VISUALISER_H

#include <stdbool.h>

#include "src/gui/shell/gui.h"

// Rage-os Visualiser feature toggle (off by default).
bool visualiser_enabled(void);
void visualiser_open(gui_config_t *cfg);

#endif // SONIX_VISUALISER_H
