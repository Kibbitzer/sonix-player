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

// The Nintendo logo every GBA header carries at 0x04..0x9F, byte for byte
// the table the vendored core checks (src/gba/core/cpu.cc gba_header_logo).
// A file without it is not a cartridge the core will run, so it is kept
// out of the list instead of failing on the play page.
static const unsigned char gba_header_logo[156] = {
	0x24, 0xFF, 0xAE, 0x51, 0x69, 0x9A, 0xA2, 0x21, 0x3D, 0x84, 0x82, 0x0A,
	0x84, 0xE4, 0x09, 0xAD, 0x11, 0x24, 0x8B, 0x98, 0xC0, 0x81, 0x7F, 0x21,
	0xA3, 0x52, 0xBE, 0x19, 0x93, 0x09, 0xCE, 0x20, 0x10, 0x46, 0x4A, 0x4A,
	0xF8, 0x27, 0x31, 0xEC, 0x58, 0xC7, 0xE8, 0x33, 0x82, 0xE3, 0xCE, 0xBF,
	0x85, 0xF4, 0xDF, 0x94, 0xCE, 0x4B, 0x09, 0xC1, 0x94, 0x56, 0x8A, 0xC0,
	0x13, 0x72, 0xA7, 0xFC, 0x9F, 0x84, 0x4D, 0x73, 0xA3, 0xCA, 0x9A, 0x61,
	0x58, 0x97, 0xA3, 0x27, 0xFC, 0x03, 0x98, 0x76, 0x23, 0x1D, 0xC7, 0x61,
	0x03, 0x04, 0xAE, 0x56, 0xBF, 0x38, 0x84, 0x00, 0x40, 0xA7, 0x0E, 0xFD,
	0xFF, 0x52, 0xFE, 0x03, 0x6F, 0x95, 0x30, 0xF1, 0x97, 0xFB, 0xC0, 0x85,
	0x60, 0xD6, 0x80, 0x25, 0xA9, 0x63, 0xBE, 0x03, 0x01, 0x4E, 0x38, 0xE2,
	0xF9, 0xA2, 0x34, 0xFF, 0xBB, 0x3E, 0x03, 0x44, 0x78, 0x00, 0x90, 0xCB,
	0x88, 0x11, 0x3A, 0x94, 0x65, 0xC0, 0x7C, 0x63, 0x87, 0xF0, 0x3C, 0xAF,
	0xD6, 0x25, 0xE4, 0x8B, 0x38, 0x0A, 0xAC, 0x72, 0x21, 0xD4, 0xF8, 0x07,
};

// Copies a display name into `dst`: at most dst_size-1 bytes, never
// splitting a UTF-8 sequence (a cut landing on a continuation byte
// backs up to its lead byte), leading and trailing spaces trimmed.
// Bytes >= 0x80 pass through, so UTF-8 names survive.
static void copy_name(char *dst, size_t dst_size, const unsigned char *src, size_t len) {
	while (len > 0 && src[0] == ' ') {
		src++;
		len--;
	}
	while (len > 0 && src[len - 1] == ' ') {
		len--;
	}
	size_t n = len < dst_size - 1 ? len : dst_size - 1;
	while (n > 0 && n < len && (src[n] & 0xC0) == 0x80) {
		n--;
	}
	while (n > 0 && src[n - 1] == ' ') {
		n--;
	}
	memcpy(dst, src, n);
	dst[n] = '\0';
}

// Validates the first 256 bytes as a GBA header (logo at 0x04, fixed
// 0x96 at 0xB2) and copies the header title (0xA0, 12 bytes) to `name`,
// control bytes blanked to spaces. The name stays empty when the
// header carries no title: the caller falls back to the file name.
// False: not a cartridge. Reading only the header keeps the scan
// instant, unlike gbdb's whole-ROM CRC.
static bool rom_header(const char *path, char *name, size_t name_size) {
	unsigned char hdr[256];
	FILE *f = fopen(path, "rb");
	if (!f) {
		return false;
	}
	size_t got = fread(hdr, 1, sizeof(hdr), f);
	fclose(f);
	if (got < sizeof(hdr) || memcmp(hdr + 0x04, gba_header_logo, sizeof(gba_header_logo)) != 0 ||
		hdr[0xB2] != 0x96) {
		return false;
	}
	unsigned char title[12];
	size_t len = 0;
	while (len < sizeof(title) && hdr[0xA0 + len] != '\0') {
		unsigned char c = hdr[0xA0 + len];
		title[len++] = (c < 0x20 || c == 0x7F) ? ' ' : c;
	}
	copy_name(name, name_size, title, len);
	return true;
}

// The file name as a display name: extension dropped, '_' and '.'
// blanked to spaces, control bytes likewise.
static void clean_file_name(char *dst, size_t dst_size, const char *file_name) {
	unsigned char clean[256];
	size_t len = strlen(file_name) - 4; // ".gba" checked by has_gba_ext
	if (len >= sizeof(clean)) {
		len = sizeof(clean) - 1;
	}
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)file_name[i];
		clean[i] = (c == '_' || c == '.' || c < 0x20 || c == 0x7F) ? ' ' : c;
	}
	copy_name(dst, dst_size, clean, len);
}

static int rom_cmp(const void *a, const void *b) {
	return strcmp(((const gbarom_t *)a)->name, ((const gbarom_t *)b)->name);
}

// Lists Games/GBA under the card root. Synchronous: each candidate
// costs one 256-byte header read, nothing like gbdb's CRC pass. Files
// that fail the header check are skipped, never listed, never opened.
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
				if (stat(r->path, &st) != 0 || !S_ISREG(st.st_mode) ||
					st.st_size < GBA_PAGE_MIN_SIZE || st.st_size > GBA_PAGE_MAX_SIZE) {
					continue;
				}
				// Header title first, cleaned file name when the header
				// carries none. No cartridge database ships for GBA, so
				// there is no CRC lookup (and no scan thread) between them.
				r->name[0] = '\0';
				if (!rom_header(r->path, r->name, sizeof(r->name))) {
					continue; // not a valid cartridge: not listed
				}
				if (!r->name[0]) {
					clean_file_name(r->name, sizeof(r->name), de->d_name);
				}
				rom_count++;
			}
			closedir(d);
		}
	}

	qsort(roms, (size_t)rom_count, sizeof(roms[0]), rom_cmp);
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
