#include "rageos.h"

#include "lvgl/lvgl.h"

#include "src/gui/fonts/fonts.h"
#include "src/gui/nowplaying/miniplayer.h"
#include "src/gui/shell/main_menu.h"
#include "src/gui/shell/morepage.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/system/core/config.h"

lv_obj_t *rageos_screen;

static const char *const feature_keys[RAGEOS_FEATURE_COUNT] = {
	[RAGEOS_FEATURE_VISUALIZER] = "visualizer",
	[RAGEOS_FEATURE_QUICK_SETTINGS] = "quick_settings",
	[RAGEOS_FEATURE_IPOD_MODE] = "ipod_mode",
	[RAGEOS_FEATURE_MINI_PLAYER] = "mini_player",
};

static const char *const feature_labels[RAGEOS_FEATURE_COUNT] = {
	[RAGEOS_FEATURE_VISUALIZER] = "rageos_visualizer",
	[RAGEOS_FEATURE_QUICK_SETTINGS] = "rageos_quick_settings",
	[RAGEOS_FEATURE_IPOD_MODE] = "rageos_ipod_mode",
	[RAGEOS_FEATURE_MINI_PLAYER] = "rageos_mini_player",
};

static lv_obj_t *feature_switch[RAGEOS_FEATURE_COUNT];
static lv_obj_t *restore_row;

static bool valid_feature(rageos_feature_t feature) { return feature >= 0 && feature < RAGEOS_FEATURE_COUNT; }

const char *rageos_feature_config_key(rageos_feature_t feature) {
	return valid_feature(feature) ? feature_keys[feature] : NULL;
}

bool rageos_feature_get(rageos_feature_t feature) {
	const char *key = rageos_feature_config_key(feature);
	return key && config_get_bool(RAGEOS_CONFIG_SECTION, key, false);
}

void rageos_feature_set(rageos_feature_t feature, bool enabled) {
	const char *key = rageos_feature_config_key(feature);
	if (!key) {
		return;
	}
	if (config_get_bool(RAGEOS_CONFIG_SECTION, key, false) == enabled) {
		return;
	}
	config_set_bool(RAGEOS_CONFIG_SECTION, key, enabled);
	config_save();
}

void rageos_restore_defaults(void) {
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		config_set_bool(RAGEOS_CONFIG_SECTION, feature_keys[i], false);
	}
	// Legacy home-screen selector from the old Rage-os home; the Metro home is
	// the only home now, so retire the stored key as well.
	config_set_bool(RAGEOS_CONFIG_SECTION, "home_screen", false);
	config_save();
}

static void refresh_switches(void) {
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		if (!feature_switch[i]) {
			continue;
		}
		if (rageos_feature_get((rageos_feature_t)i)) {
			lv_obj_add_state(feature_switch[i], LV_STATE_CHECKED);
		} else {
			lv_obj_remove_state(feature_switch[i], LV_STATE_CHECKED);
		}
	}
}

static void refresh_runtime(void) {
	main_menu_refresh();
	morepage_refresh();
	miniplayer_refresh();
}

static void feature_toggle_cb(lv_event_t *e) {
	lv_obj_t *sw = lv_event_get_target(e);
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		if (feature_switch[i] == sw) {
			rageos_feature_set((rageos_feature_t)i, lv_obj_has_state(sw, LV_STATE_CHECKED));
			refresh_runtime();
			return;
		}
	}
}

static void restore_cb(lv_event_t *e) {
	(void)e;
	rageos_restore_defaults();
	refresh_switches();
	refresh_runtime();
}

void rageos_init(gui_config_t *cfg) {
	lv_obj_t *container = settingsrow_page(rageos_screen, cfg, "rageos_features");
	for (int i = 0; i < RAGEOS_FEATURE_COUNT; i++) {
		settingsrow_toggle(container, feature_labels[i], &feature_switch[i], feature_toggle_cb);
	}
	restore_row = settingsrow_action(container, "rageos_restore_defaults", restore_cb, NULL);
	refresh_switches();
	switcher_attach_back_gesture(rageos_screen);
}
