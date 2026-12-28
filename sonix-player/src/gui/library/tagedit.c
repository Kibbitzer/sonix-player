#include "tagedit.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/confirm.h"
#include "src/gui/shell/keyboard.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/gui/shell/toast.h"
#include "src/system/core/lang.h"
#include "src/system/core/utils.h"
#include "src/system/device/system.h"
#include "src/system/library/jpeginfo.h"
#include "src/system/library/library.h"
#include "src/system/library/metadata.h"
#include "src/system/tagmanager/tagwrite.h"

lv_obj_t *tagedit_screen;

enum { TF_TITLE = 0, TF_ARTIST, TF_ALBUM, TF_YEAR, TF_GENRE, TF_TRACK, TF_DISC, TF_COUNT };

static const struct {
	const char *label;
	tagwrite_field_t kind;
} FIELDS[TF_COUNT] = {
	[TF_TITLE] = {"tag_field_title", TAGWRITE_TITLE},
	[TF_ARTIST] = {"tag_field_artist", TAGWRITE_ARTIST},
	[TF_ALBUM] = {"tag_field_album", TAGWRITE_ALBUM},
	[TF_YEAR] = {"tag_field_year", TAGWRITE_YEAR},
	[TF_GENRE] = {"tag_field_genre", TAGWRITE_GENRE},
	[TF_TRACK] = {"tag_field_track", TAGWRITE_TRACK},
	[TF_DISC] = {"tag_field_disc", TAGWRITE_DISC},
};

static lv_obj_t *field_btn[TF_COUNT];
static lv_obj_t *value_field;
static lv_obj_t *path_label;
static keyboard_t *keyboard;
static char edit_path[1024];
static int field_index;

typedef struct {
	char path[1024];
	bool cover;
	tagwrite_field_t field;
	char *value;
	tagwrite_result_t result;
	bool missing_cover;
} tagedit_job_t;

static bool tagedit_working;
static char pending_path[1024];
static bool pending_cover;
static tagwrite_field_t pending_field;
static char *pending_value;

static void pending_value_clear(void) {
	free(pending_value);
	pending_value = NULL;
}

// Finds cover.jpg/folder.jpg/front.jpg beside the track and embeds it. Runs
// off the interface thread; *missing says no usable picture was found.
static tagwrite_result_t embed_folder_cover(const char *path, bool *missing) {
	*missing = false;
	char dir[1024];
	snprintf(dir, sizeof(dir), "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) {
		*slash = 0;
		if (!dir[0]) {
			snprintf(dir, sizeof(dir), "/");
		}
	} else {
		snprintf(dir, sizeof(dir), ".");
	}
	static const char *names[] = {"cover.jpg", "Cover.jpg", "folder.jpg", "Folder.jpg", "front.jpg", "cover.jpeg"};
	char image_path[1200] = "";
	jpeg_info_t info;
	bool found = false;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		snprintf(image_path, sizeof(image_path), "%s/%s", dir, names[i]);
		if (jpeg_info_read(image_path, &info) && !info.progressive && info.width > 0 && info.height > 0 &&
			info.width <= 4096 && info.height <= 4096) {
			found = true;
			break;
		}
	}
	if (!found) {
		*missing = true;
		return TAGWRITE_UNSUPPORTED;
	}
	FILE *f = fopen(image_path, "rb");
	if (!f) {
		*missing = true;
		return TAGWRITE_IO;
	}
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		*missing = true;
		return TAGWRITE_IO;
	}
	long size = ftell(f);
	if (size <= 0 || size > 2 * 1024 * 1024 || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		*missing = true;
		return TAGWRITE_IO;
	}
	uint8_t *jpeg = malloc((size_t)size);
	if (!jpeg || fread(jpeg, 1, (size_t)size, f) != (size_t)size) {
		free(jpeg);
		fclose(f);
		*missing = true;
		return TAGWRITE_IO;
	}
	fclose(f);
	tagwrite_result_t result = tagwrite_cover(path, jpeg, (size_t)size, info.width, info.height);
	free(jpeg);
	return result;
}

static void load_field_value(void) {
	char value[256] = "";
	song_metadata_t meta;
	memset(&meta, 0, sizeof(meta));
	metadata_read(edit_path, &meta);
	switch (field_index) {
	case TF_TITLE: snprintf(value, sizeof(value), "%s", meta.title); break;
	case TF_ARTIST: snprintf(value, sizeof(value), "%s", meta.artist); break;
	case TF_ALBUM: snprintf(value, sizeof(value), "%s", meta.album); break;
	case TF_YEAR:
		if (meta.year > 0) snprintf(value, sizeof(value), "%d", meta.year);
		break;
	case TF_GENRE: snprintf(value, sizeof(value), "%s", meta.genre); break;
	case TF_TRACK:
		if (meta.track_number > 0) snprintf(value, sizeof(value), "%d", meta.track_number);
		break;
	case TF_DISC:
		if (meta.disc_number > 0) snprintf(value, sizeof(value), "%d", meta.disc_number);
		break;
	}
	lv_textarea_set_text(value_field, value);
	for (int i = 0; i < TF_COUNT; i++) {
		settingsrow_pill_active(field_btn[i], i == field_index);
	}
}

static void field_pick_cb(lv_event_t *e) {
	if (switcher_back_drag_active()) {
		return;
	}
	field_index = (int)(intptr_t)lv_event_get_user_data(e);
	load_field_value();
}

static void tagedit_done_cb(void *arg) {
	tagedit_job_t *job = arg;
	tagedit_working = false;
	toast_busy_end();
	if (job->result == TAGWRITE_OK) {
		toast_success(job->cover ? "tag_cover_saved" : "tag_saved");
		// Retagging is picked up by the normal detect-changes scan; ask for
		// one now so the library list and covers refresh without a reboot.
		const char *root = storage_sd_root();
		if (root && root[0] && library_is_open()) {
			library_check_now(root);
		}
	} else if (job->missing_cover) {
		toast_error("tag_cover_missing");
	} else if (!job->cover && job->result == TAGWRITE_INVALID) {
		toast_error("tag_invalid");
	} else {
		toast_error("tag_failed");
	}
	free(job->value);
	free(job);
}

static void *tagedit_worker(void *arg) {
	tagedit_job_t *job = arg;
	thread_be_low_priority("tag write");
	if (job->cover) {
		job->result = embed_folder_cover(job->path, &job->missing_cover);
	} else {
		job->result = tagwrite_set(job->path, job->field, job->value);
	}
	while (!gui_post(tagedit_done_cb, job)) {
		usleep(50 * 1000);
	}
	return NULL;
}

static void tagedit_confirmed(void *user) {
	(void)user;
	if (tagedit_working) {
		return;
	}
	tagedit_job_t *job = calloc(1, sizeof(*job));
	if (!job) {
		toast_error("tag_failed");
		return;
	}
	snprintf(job->path, sizeof(job->path), "%s", pending_path);
	job->cover = pending_cover;
	job->field = pending_field;
	if (!job->cover) {
		job->value = pending_value;
		pending_value = NULL;
		if (!job->value) {
			free(job);
			toast_error("tag_failed");
			return;
		}
	}
	tagedit_working = true;
	toast_busy("loading");
	pthread_t thread;
	if (pthread_create(&thread, NULL, tagedit_worker, job) != 0) {
		tagedit_working = false;
		toast_busy_end();
		free(job->value);
		free(job);
		toast_error("tag_failed");
		return;
	}
	pthread_detach(thread);
}

static void save_cb(lv_event_t *e) {
	(void)e;
	if (tagedit_working || switcher_back_drag_active()) {
		return;
	}
	const char *value = lv_textarea_get_text(value_field);
	char *copy = strdup(value ? value : "");
	if (!copy) {
		toast_error("tag_failed");
		return;
	}
	pending_value_clear();
	pending_value = copy;
	snprintf(pending_path, sizeof(pending_path), "%s", edit_path);
	pending_field = FIELDS[field_index].kind;
	pending_cover = false;
	confirm_show("tag_edit_title", "tag_edit_confirm", "tag_edit_save", tagedit_confirmed, NULL);
}

static void cover_cb(lv_event_t *e) {
	(void)e;
	if (tagedit_working || switcher_back_drag_active()) {
		return;
	}
	pending_value_clear();
	snprintf(pending_path, sizeof(pending_path), "%s", edit_path);
	pending_field = TAGWRITE_TITLE;
	pending_cover = true;
	confirm_show("tag_edit_title", "tag_cover_confirm", "tag_edit_cover", tagedit_confirmed, NULL);
}

void tagedit_init(gui_config_t *cfg) {
	tagedit_screen = lv_obj_create(NULL);
	lv_obj_add_style(tagedit_screen, &theme_style_screen, 0);
	settingsrow_title(tagedit_screen, cfg, "tag_edit_title");
	int top = settingsrow_content_top(cfg);
	int kb_h = cfg->screen_height >= 720 ? 300 : 250;

	path_label = lv_label_create(tagedit_screen);
	lv_obj_set_width(path_label, cfg->screen_width - 2 * cfg->padding);
	lv_label_set_long_mode(path_label, LV_LABEL_LONG_DOT);
	lv_obj_set_style_text_font(path_label, &font_ui_16, 0);
	lv_obj_add_style(path_label, &theme_style_text_dim, 0);
	lv_obj_align(path_label, LV_ALIGN_TOP_LEFT, cfg->padding, top);

	lv_obj_t *pills = lv_obj_create(tagedit_screen);
	lv_obj_set_width(pills, cfg->screen_width - 2 * cfg->padding);
	lv_obj_set_height(pills, LV_SIZE_CONTENT);
	lv_obj_align(pills, LV_ALIGN_TOP_LEFT, cfg->padding, top + 28);
	lv_obj_set_style_bg_opa(pills, 0, 0);
	lv_obj_set_style_border_width(pills, 0, 0);
	lv_obj_set_style_pad_all(pills, 0, 0);
	lv_obj_set_style_pad_gap(pills, 8, 0);
	lv_obj_set_scrollable(pills, false);
	lv_obj_set_flex_flow(pills, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(pills, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
	for (int i = 0; i < TF_COUNT; i++) {
		lv_obj_t *btn = lv_btn_create(pills);
		lv_obj_set_size(btn, LV_SIZE_CONTENT, 42);
		lv_obj_set_style_pad_hor(btn, 14, 0);
		lv_obj_set_style_shadow_width(btn, 0, 0);
		lv_obj_set_style_border_width(btn, 0, 0);
		theme_set_radius(btn, LV_RADIUS_CIRCLE, 0);
		lv_obj_add_event_cb(btn, field_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
		lv_obj_t *lbl = lv_label_create(btn);
		lv_label_set_text(lbl, tr(FIELDS[i].label));
		lv_obj_set_style_text_font(lbl, &font_ui_18, 0);
		lv_obj_center(lbl);
		field_btn[i] = btn;
	}

	value_field = lv_textarea_create(tagedit_screen);
	lv_textarea_set_one_line(value_field, true);
	lv_obj_set_size(value_field, cfg->screen_width - 2 * cfg->padding, 62);
	lv_obj_set_scrollbar_mode(value_field, LV_SCROLLBAR_MODE_OFF);
	lv_obj_set_style_pad_all(value_field, 14, 0);
	lv_obj_set_style_text_font(value_field, &font_ui_24, 0);
	lv_obj_add_style(value_field, &theme_style_card, 0);
	theme_set_radius(value_field, 12, 0);
	lv_obj_set_style_border_width(value_field, 0, 0);
	lv_obj_set_style_shadow_width(value_field, 0, 0);
	lv_obj_align_to(value_field, pills, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 12);

	int action_w = (cfg->screen_width - 3 * cfg->padding) / 2;
	lv_obj_t *save = lv_btn_create(tagedit_screen);
	lv_obj_set_size(save, action_w, 52);
	lv_obj_add_style(save, &theme_style_card, 0);
	lv_obj_add_style(save, &theme_style_accent_bg, 0);
	lv_obj_add_style(save, &theme_style_card_pressed, LV_STATE_PRESSED);
	theme_set_radius(save, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_border_width(save, 0, 0);
	lv_obj_set_style_shadow_width(save, 0, 0);
	lv_obj_add_event_cb(save, save_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_align(save, LV_ALIGN_BOTTOM_LEFT, cfg->padding, -(kb_h + cfg->padding + 12));
	lv_obj_t *save_lbl = lv_label_create(save);
	lv_label_set_text(save_lbl, tr("tag_edit_save"));
	lv_obj_set_style_text_color(save_lbl, lv_color_white(), 0);
	lv_obj_set_style_text_font(save_lbl, &font_ui_24, 0);
	lv_obj_center(save_lbl);

	lv_obj_t *cover = lv_btn_create(tagedit_screen);
	lv_obj_set_size(cover, action_w, 52);
	lv_obj_add_style(cover, &theme_style_card, 0);
	lv_obj_add_style(cover, &theme_style_card_pressed, LV_STATE_PRESSED);
	theme_set_radius(cover, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_border_width(cover, 0, 0);
	lv_obj_set_style_shadow_width(cover, 0, 0);
	lv_obj_add_event_cb(cover, cover_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_align(cover, LV_ALIGN_BOTTOM_RIGHT, -cfg->padding, -(kb_h + cfg->padding + 12));
	lv_obj_t *cover_lbl = lv_label_create(cover);
	lv_label_set_text(cover_lbl, tr("tag_edit_cover"));
	lv_obj_set_style_text_font(cover_lbl, &font_ui_18, 0);
	lv_obj_center(cover_lbl);

	keyboard = keyboard_create(tagedit_screen, cfg->screen_width, kb_h, value_field, NULL, NULL, NULL, NULL);

	field_index = TF_TITLE;
	switcher_attach_back_gesture(tagedit_screen);
}

void tagedit_open(const char *path) {
	if (!tagedit_screen || !path || !path[0]) {
		return;
	}
	pending_value_clear();
	pending_cover = false;
	snprintf(edit_path, sizeof(edit_path), "%s", path);
	const char *slash = strrchr(edit_path, '/');
	lv_label_set_text(path_label, slash ? slash + 1 : edit_path);
	field_index = TF_TITLE;
	load_field_value();
	switch_screen(tagedit_screen);
	keyboard_reset(keyboard);
	keyboard_set_field(keyboard, value_field);
}
