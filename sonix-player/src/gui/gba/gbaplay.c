#include "gbaplay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl/lvgl.h"

#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/system/core/lang.h"
#include "src/system/gba/gba.h"

lv_obj_t *gbaplay_screen;

static lv_obj_t *game_image;
static lv_obj_t *veil_label;
static lv_timer_t *poll_timer;
static lv_image_dsc_t game_dsc;
static char pending_rom[512];
static char pending_title[GBA_TITLE_MAX];
static uint32_t last_frame;

static void tap_pause_cb(lv_event_t *e) {
	(void)e;
	if (gba_running()) {
		gba_set_paused(!gba_paused());
	}
}

// Same poll shape as gearboyplay.c, stripped to the picture: redraw
// only on a new frame, veil until the first one exists. The upscale
// itself happens in gba_present(), on this thread.
static void poll_cb(lv_timer_t *timer) {
	(void)timer;

	const uint16_t *pixels = gba_screen();
	uint32_t frames = gba_frame_count();
	if (!gba_running() || !pixels || frames == 0) {
		lv_obj_set_hidden(game_image, true);
		lv_label_set_text(veil_label,
						  gba_failed() ? tr("gearboy_start_failed")
									   : tr("gearboy_starting_the_game"));
		lv_obj_set_hidden(veil_label, false);
		return;
	}

	lv_obj_set_hidden(veil_label, true);
	if (game_dsc.data == NULL) {
		game_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
		game_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
		game_dsc.header.w = GBA_SCREEN_W;
		game_dsc.header.h = GBA_SCREEN_H;
		game_dsc.header.stride = GBA_SCREEN_W * 2;
		game_dsc.data_size = (uint32_t)GBA_SCREEN_W * GBA_SCREEN_H * 2;
		game_dsc.data = (const uint8_t *)pixels;
		lv_image_set_src(game_image, &game_dsc);
	}
	lv_obj_set_hidden(game_image, false);

	if (frames != last_frame) {
		last_frame = frames;
		if (gba_present()) {
			lv_obj_invalidate(game_image);
		}
	}
}

static void screen_loaded_cb(lv_event_t *e) {
	(void)e;
	if (pending_rom[0]) {
		gba_start(pending_rom, pending_title);
		pending_rom[0] = '\0';
	}
	last_frame = 0;
	lv_timer_resume(poll_timer);
	lv_timer_ready(poll_timer);
}

static void screen_unloaded_cb(lv_event_t *e) {
	(void)e;
	lv_timer_pause(poll_timer);

	// The image stops pointing at the frame buffer BEFORE gba_stop()
	// frees it (see gearboyplay.c).
	lv_image_set_src(game_image, NULL);
	game_dsc.data = NULL;
	gba_set_keys(0);
	gba_stop();
	last_frame = 0;
}

void gbaplay_open(const char *rom_path, const char *title) {
	if (!rom_path || !rom_path[0]) {
		return;
	}
	snprintf(pending_rom, sizeof(pending_rom), "%s", rom_path);
	snprintf(pending_title, sizeof(pending_title), "%s", title ? title : "");
	switch_screen(gbaplay_screen);
}

void gbaplay_init(gui_config_t *cfg) {
	lv_obj_add_style(gbaplay_screen, &theme_style_screen, 0);
	lv_obj_set_style_bg_color(gbaplay_screen, lv_color_black(), 0);
	lv_obj_set_scrollable(gbaplay_screen, false);
	settingsrow_title(gbaplay_screen, cfg, "gba");

	game_image = lv_image_create(gbaplay_screen);
	lv_obj_set_size(game_image, GBA_SCREEN_W, GBA_SCREEN_H);
	lv_obj_align(game_image, LV_ALIGN_CENTER, 0, 0);
	lv_obj_add_event_cb(game_image, tap_pause_cb, LV_EVENT_CLICKED, NULL);

	veil_label = lv_label_create(gbaplay_screen);
	lv_label_set_text(veil_label, tr("gearboy_starting_the_game"));
	lv_label_set_long_mode(veil_label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(veil_label, lv_pct(80));
	lv_obj_set_style_text_align(veil_label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(veil_label, &font_ui_20, 0);
	lv_obj_add_style(veil_label, &theme_style_text_dim, 0);
	lv_obj_align(veil_label, LV_ALIGN_CENTER, 0, 0);

	poll_timer = lv_timer_create(poll_cb, 16, NULL);
	lv_timer_pause(poll_timer);

	lv_obj_add_event_cb(gbaplay_screen, screen_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	lv_obj_add_event_cb(gbaplay_screen, screen_unloaded_cb, LV_EVENT_SCREEN_UNLOADED, NULL);
}
