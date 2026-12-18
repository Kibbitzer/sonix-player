#ifndef SCREENSAVERGRID_H
#define SCREENSAVERGRID_H

#include <stdbool.h>
#include <stdint.h>

#include "src/gui/shell/gui.h"

// The cover grid screensaver: an optional wall of album covers that slides
// slowly and flips single tiles in pseudo-3D. It appears on its own after 10 s
// of input silence while the screen is on, according to the configured mode,
// and goes away on any touch or key. The charger-only mode is the default;
// "always" never holds the screen on, so the normal screen-off and standby
// timeouts still run.
void screensavergrid_init(gui_config_t *cfg);

// The three choices shown in Settings > Screen. "Charging" is the default and
// reproduces the original charger-only behaviour; "always" shows on battery too
// after the same idle wait; "off" disables the grid.
typedef enum {
	SCREENSAVERGRID_OFF = 0,
	SCREENSAVERGRID_CHARGING = 1,
	SCREENSAVERGRID_ALWAYS = 2,
} screensavergrid_mode_t;

// Config-backed mode ("screen"/"screensaver_covers_mode", default charging)
// with fallback to the legacy boolean "screen"/"screensaver_covers" when the
// new key is absent: true maps to charging, false to off.
screensavergrid_mode_t screensavergrid_mode(void);
void screensavergrid_set_mode(screensavergrid_mode_t mode);

// Compatibility wrappers: enabled means any mode other than off; enabling
// from off selects the charger-only mode.
bool screensavergrid_get_enabled(void);
void screensavergrid_set_enabled(bool on);

// Grid width in columns (2..5, clamped; default 3). Used by Settings > Screen.
int screensavergrid_cols(void);
void screensavergrid_set_cols(int cols);

bool screensavergrid_is_visible(void);
void screensavergrid_dismiss(void);

// Called from the power wake hook as the panel goes dark: hide the overlay
// and stop its animation without counting as user activity. Standby/screen-off
// also pauses the tick timer through power_pause_in_standby().
void screensavergrid_on_screen_off(void);

// Test hooks: a deterministic RNG seed, and a charger sensor override for
// stations without /sys entries (the host).
void screensavergrid_set_rng_seed(uint32_t seed);
void screensavergrid_set_charger_hook(bool (*hook)(void));

#endif /* SCREENSAVERGRID_H */
