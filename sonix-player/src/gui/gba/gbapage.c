#include "gbapage.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "lvgl/lvgl.h"

#include "src/gui/fonts/fonts.h"
#include "src/gui/gba/gbaplay.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/system/core/lang.h"

lv_obj_t *gbapage_screen;

static lv_obj_t *list_box;
static lv_obj_t *status_label;
static const char *sd_root;

// ROMs found by the last scan. Rows carry the index, so the array can
// be rebuilt without a row dangling. Capped: a G1 list, not a library.
#define GBA_PAGE_MAX_ROMS 128
#define GBA_PAGE_MIN_SIZE 256
#define GBA_PAGE_MAX_SIZE (32 * 1024 * 1024)

typedef struct {
	char path[512];
	char name[128];
} gbarom_t;

static gbarom_t roms[GBA_PAGE_MAX_ROMS];
static int rom_count;

static void open_rom_cb(lv_event_t *e) {
	// The release of a back swipe lands on whichever row is under the
	// finger: without this, swiping back from here would launch a game
	// (same guard as gearboypage.c).
	if (switcher_back_drag_active() || player_sheet_drag_active()) {
		return;
	}
	int index = (int)(intptr_t)lv_event_get_user_data(e);
	if (index < 0 || index >= rom_count) {
		return;
	}
	gbaplay_open(roms[index].path, roms[index].name);
}

static bool has_gba_ext(const char *name) {
	size_t n = strlen(name);
	return n > 4 && strcasecmp(name + n - 4, ".gba") == 0;
}

// Lists Games/GBA under the card root. Synchronous and name-only
// (no CRC pass like gbdb): at G1 scale there is nothing to wait for,
// and G2 replaces this scan with the real one.
static void rescan(void) {
	rom_count = 0;
	lv_obj_clean(list_box);

	if (sd_root && sd_root[0]) {
		char dir[640];
		snprintf(dir, sizeof(dir), "%s/Games/GBA", sd_root);
		DIR *d = opendir(dir);
		if (d) {
			struct dirent *de;
			while (rom_count < GBA_PAGE_MAX_ROMS && (de = readdir(d)) != NULL) {
				if (!has_gba_ext(de->d_name)) {
					continue;
				}
				gbarom_t *r = &roms[rom_count];
				snprintf(r->path, sizeof(r->path), "%.*s/%.*s",
						 (int)sizeof(r->path) / 2 - 2, dir,
						 (int)sizeof(r->path) / 2 - 2, de->d_name);
				struct stat st;
				if (stat(r->path, &st) != 0 || st.st_size < GBA_PAGE_MIN_SIZE ||
					st.st_size > GBA_PAGE_MAX_SIZE) {
					continue;
				}
				// The display name is the file name without ".gba".
				size_t len = strlen(de->d_name) - 4;
				if (len >= sizeof(r->name)) {
					len = sizeof(r->name) - 1;
				}
				memcpy(r->name, de->d_name, len);
				r->name[len] = '\0';
				rom_count++;
			}
			closedir(d);
		}
	}

	for (int i = 0; i < rom_count; i++) {
		settingsrow_action(list_box, roms[i].name, open_rom_cb, (void *)(intptr_t)i);
	}
	lv_obj_set_hidden(status_label, rom_count > 0);
}

static void screen_loaded_cb(lv_event_t *e) {
	(void)e;
	lv_obj_scroll_to_y(list_box, 0, LV_ANIM_OFF);
	// Rescan on every entry: the card may have changed since the last visit.
	rescan();
}

void gbapage_init(gui_config_t *cfg) {
	sd_root = cfg->sd_root_path;

	lv_obj_add_style(gbapage_screen, &theme_style_screen, 0);
	settingsrow_title(gbapage_screen, cfg, "gba");

	int content_top = settingsrow_content_top(cfg);

	list_box = lv_obj_create(gbapage_screen);
	lv_obj_set_size(list_box, lv_pct(100), cfg->screen_height - content_top);
	lv_obj_align(list_box, LV_ALIGN_TOP_LEFT, 0, content_top);
	lv_obj_set_style_bg_opa(list_box, 0, 0);
	lv_obj_set_style_border_width(list_box, 0, 0);
	theme_set_radius(list_box, 0, 0);
	lv_obj_set_style_pad_all(list_box, cfg->padding, 0);
	lv_obj_set_style_pad_gap(list_box, 10, 0);
	lv_obj_set_flex_flow(list_box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(list_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scroll_dir(list_box, LV_DIR_VER);
	switcher_attach_back_gesture(list_box);

	status_label = lv_label_create(gbapage_screen);
	lv_label_set_text(status_label, tr("gba_empty_note"));
	lv_label_set_long_mode(status_label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(status_label, lv_pct(80));
	lv_obj_set_style_text_align(status_label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(status_label, &font_ui_20, 0);
	lv_obj_add_style(status_label, &theme_style_text_dim, 0);
	lv_obj_center(status_label);

	lv_obj_add_event_cb(gbapage_screen, screen_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
}
