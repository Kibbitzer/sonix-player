#ifndef SCREENSAVERGRID_H
#define SCREENSAVERGRID_H

#include <stdbool.h>
#include <stdint.h>

#include "src/gui/shell/gui.h"

// The cover grid screensaver: an optional wall of album covers that slides
// slowly and flips single tiles in pseudo-3D. It appears on its own only while
// the charger is connected and the screen has been idle, and goes away on any
// touch or key. Off unless [screen] screensaver_covers says otherwise.
void screensavergrid_init(gui_config_t *cfg);

// Config-backed on/off ("screen"/"screensaver_covers", default off) and the
// grid's width in columns (2..5, clamped; default 3). Used by Settings > Display.
bool screensavergrid_get_enabled(void);
void screensavergrid_set_enabled(bool on);
int screensavergrid_cols(void);
void screensavergrid_set_cols(int cols);

bool screensavergrid_is_visible(void);
void screensavergrid_dismiss(void);

// Test hooks: a deterministic RNG seed, and a charger sensor override for
// stations without /sys entries (the host).
void screensavergrid_set_rng_seed(uint32_t seed);
void screensavergrid_set_charger_hook(bool (*hook)(void));

#endif /* SCREENSAVERGRID_H */
