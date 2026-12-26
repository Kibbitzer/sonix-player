#ifndef RAGEOS_H
#define RAGEOS_H

#include <stdbool.h>

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// Optional Rage-os features ported selectively into Sonix OS. Each feature has
// its own persisted toggle, default off, so an untouched device behaves
// exactly like the original Sonix OS. The toggles live in
// /usr/data/device_config.ini under [rageos].
#define RAGEOS_CONFIG_SECTION "rageos"

typedef enum {
	RAGEOS_FEATURE_VISUALIZER = 0,
	RAGEOS_FEATURE_HOME_SCREEN,
	RAGEOS_FEATURE_QUICK_SETTINGS,
	RAGEOS_FEATURE_IPOD_MODE,
	RAGEOS_FEATURE_MINI_PLAYER,
	RAGEOS_FEATURE_COUNT
} rageos_feature_t;

// Settings > Rage-os features page. Created with the other settings screens.
extern lv_obj_t *rageos_screen;
void rageos_init(gui_config_t *cfg);

// Stable feature flags for the later selective ports. Unknown feature values
// read as false and setting them is a no-op.
bool rageos_feature_get(rageos_feature_t feature);
void rageos_feature_set(rageos_feature_t feature, bool enabled);

// The config key used for `feature` under [rageos], or NULL for an invalid id.
const char *rageos_feature_config_key(rageos_feature_t feature);

// "Restaurar padrões Sonix OS": turns all five toggles off, saves, and returns
// the player to the original Sonix OS behaviour.
void rageos_restore_defaults(void);

#endif /* RAGEOS_H */
