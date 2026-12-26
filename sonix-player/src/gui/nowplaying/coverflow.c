#include "coverflow.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "src/gui/nowplaying/cover.h"
#include "src/gui/nowplaying/coverloader.h"
#include "src/gui/nowplaying/flow.h"
#include "src/gui/nowplaying/sleeves.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/icons.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/shell/scrolltext.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/gui/shell/topbar.h"
#include "src/system/core/config.h"
#include "src/system/playback/device_state.h"
#include "src/system/core/lang.h"
#include "src/system/library/library.h"
#include "src/system/playback/playlist.h"
#include "src/system/core/utils.h"

// ---------------------------------------------------------------------------
// Cover Flow, Sleeves style
//
// A row (or column) of covers on a black floor: the one in the middle faces
// the eye at 256 px, the ones either side stand turned away at 164 px, with
// reflections under them. One opaque RGB565 canvas is drawn in C by flow.c:
// columns into a 32-column scratch, then transposed to rows; only the band the
// covers occupy is invalidated. Side covers come from packed 164 px stand-ins
// in .local/sleeves while the row moves; sharp 256/164 pictures are requested
// around the middle when it slows and settled.
// ---------------------------------------------------------------------------

#define CF_MID_W 256 /* the middle cover's side at rest */
#define CF_SIDE_W FLOW_PACK_SIDE
#define CF_REACH 8
#define CF_AHEAD 6
#define CF_FRAME_MS 16
#define CF_GATHER_MS 60

#define CF_PITCH_NEAR 118
#define CF_PITCH_FAR 86
#define CF_ONE 65536
#define CF_STEP_PX 100
#define CF_DRAG_COMMIT_PX 8
#define CF_FLING_MS 260
#define CF_SETTLE_MS 220
#define CF_FLING_MAX_PLACES 6

#define CF_EDGE_H 56
#define CF_EDGE_COMMIT_PX 12
#define CF_BAR_TOP 2
#define CF_BAR_HIT_W 180
#define CF_BAR_HIT_H 46
#define CF_SHEET_MS 260

#define CF_FLIP_MS 130
#define CF_BACK_W 380
#define CF_BACK_PAD 18
#define CF_BACK_BODY_W (CF_BACK_W - 2 * CF_BACK_PAD)
#define CF_BACK_H_MIN 120
#define CF_BACK_LIST_MAX 400
#define CF_BACK_ROW_H 50
#define CF_BACK_ROWS 64
#define CF_BACK_RADIUS 16

static lv_obj_t *sheet;
static lv_obj_t *viewport;
static lv_obj_t *bar_hit;
static lv_obj_t *title_label;
static lv_obj_t *empty_label;
static lv_obj_t *flow_image;
static lv_image_dsc_t flow_dsc;
static uint16_t *flow_pixels;
static int flow_w, flow_h;
static FlowShape shape;
static int mid_x, mid_y;
static int viewport_h;
static int sheet_h;
static bool sheet_open;
static bool sheet_ready;

static lv_obj_t *back_veil;
static lv_obj_t *back_card;
static lv_obj_t *back_body;
static lv_obj_t *back_title;
static char back_album[256];
static lv_obj_t *back_sub;
static lv_obj_t *back_list;
static library_index_t *back_ix;
static int back_count;
static bool flipped;
static bool flipping;
static int flip_q; // 0..1000

static library_index_t *albums;
static int album_count;
static int32_t scroll;
static int32_t scroll_max;
static int centre;
static char remembered[256];
static bool remembered_loaded;

static bool enabled;
static bool enabled_loaded;
static bool horizontal;
static bool horizontal_loaded;

static bool dragging_drag;
static bool gliding;
static int32_t glide_to;
static uint32_t glide_started, glide_ms;
static uint32_t last_scroll_tick;
static bool cf_dirty;
static bool cf_whole_next;
static bool cf_requests_dirty;
static bool cf_last_fast;
static uint32_t cf_frame_started;
static float cf_drawn_pos;
static bool cf_last_band_valid;
static int cf_last_top, cf_last_bottom;
static uint32_t cf_covers_came_at;
static lv_timer_t *tick_timer;

static void relayout(void);
static void refresh_title(void);
static void sheet_park(void);
static void scroll_anim_cb(void *var, int32_t v);
static void flip_reset(void);
static bool cf_poll_results(void);
static void cf_ensure_timer(void);

// ---------------------------------------------------------------------------
// the setting
// ---------------------------------------------------------------------------

bool coverflow_enabled(void) {
	if (!enabled_loaded) {
		enabled_loaded = true;
		enabled = config_get_int("library", "coverflow", 0) != 0;
	}
	return enabled;
}

void coverflow_set_enabled(bool on) {
	if (coverflow_enabled() == on) {
		return;
	}
	enabled = on;
	config_set_int("library", "coverflow", on ? 1 : 0);
	config_save();
}

bool coverflow_horizontal(void) {
	if (!horizontal_loaded) {
		horizontal_loaded = true;
		horizontal = config_get_int("library", "coverflow_horizontal", 0) != 0;
	}
	return horizontal;
}

void coverflow_set_horizontal(bool on) {
	if (coverflow_horizontal() == on) {
		return;
	}
	horizontal = on;
	config_set_int("library", "coverflow_horizontal", on ? 1 : 0);
	config_save();
	if (!sheet_ready) {
		return;
	}
	if (flipped || flipping) {
		flip_reset();
	}
	cf_last_band_valid = false;
	cf_whole_next = true;
	cf_requests_dirty = true;
	relayout();
}

// ---------------------------------------------------------------------------
// the album rows
// ---------------------------------------------------------------------------

typedef struct {
	char name[192];
	char path[512];
	uint64_t version;
	bool has_path;
} cf_row_t;

#define CF_WINDOW 16
static cf_row_t window_rows[CF_WINDOW];
static int window_first = -1;
static int window_count;
typedef struct {
	int written;
} fill_t;

static bool window_fill_cb(const char *name, const char *path, const char *artist, void *user) {
	(void)artist;
	fill_t *fill = user;
	if (fill->written >= CF_WINDOW) {
		return false;
	}
	cf_row_t *row = &window_rows[fill->written++];
	snprintf(row->name, sizeof(row->name), "%s", name ? name : "");
	row->has_path = path && path[0];
	snprintf(row->path, sizeof(row->path), "%s", row->has_path ? path : "");
	row->version = row->has_path ? sleeves_path_version(row->path) : 0;
	return true;
}

static void window_cover(int index) {
	if (!albums || album_count <= 0) {
		window_first = -1;
		window_count = 0;
		return;
	}
	if (window_first >= 0 && index >= window_first && index < window_first + window_count) {
		return;
	}
	int first = index - CF_WINDOW / 2;
	if (first + CF_WINDOW > album_count) {
		first = album_count - CF_WINDOW;
	}
	if (first < 0) {
		first = 0;
	}
	fill_t fill = {0};
	library_index_window(albums, first, CF_WINDOW, window_fill_cb, &fill);
	window_first = fill.written > 0 ? first : -1;
	window_count = fill.written;
}

static bool album_at(int index, cf_row_t *out) {
	if (index < 0 || index >= album_count) {
		return false;
	}
	if (sleeves_rows_ready() && sleeves_row_count() == album_count) {
		if (sleeves_row_at(index, out->name, sizeof(out->name), out->path, sizeof(out->path), &out->version)) {
			out->has_path = out->path[0] != '\0';
			return true;
		}
	}
	window_cover(index);
	if (window_first < 0 || index < window_first || index >= window_first + window_count) {
		return false;
	}
	*out = window_rows[index - window_first];
	return true;
}

// ---------------------------------------------------------------------------
// loaded sharp pictures
// ---------------------------------------------------------------------------

#define CF_IMG_MAX 40
typedef struct {
	bool used;
	bool resolved;
	char path[512];
	int size;
	cover_image_t img;
	uint32_t last;
} cf_img_t;
static cf_img_t cf_imgs[CF_IMG_MAX];
static uint32_t cf_img_clock;

static cf_img_t *cf_img_lookup(const char *path, int size) {
	for (int i = 0; i < CF_IMG_MAX; i++) {
		if (cf_imgs[i].used && cf_imgs[i].size == size && strcmp(cf_imgs[i].path, path) == 0) {
			cf_imgs[i].last = ++cf_img_clock;
			return &cf_imgs[i];
		}
	}
	return NULL;
}

static void cf_img_store(const char *path, int size, const cover_image_t *img, bool found) {
	cf_img_t *slot = NULL;
	for (int i = 0; i < CF_IMG_MAX; i++) {
		if (cf_imgs[i].used && cf_imgs[i].size == size && strcmp(cf_imgs[i].path, path) == 0) {
			slot = &cf_imgs[i];
			break;
		}
	}
	if (!slot) {
		for (int i = 0; i < CF_IMG_MAX; i++) {
			if (!cf_imgs[i].used) {
				slot = &cf_imgs[i];
				break;
			}
			if (!slot || cf_imgs[i].last < slot->last) {
				slot = &cf_imgs[i];
			}
		}
		if (slot && slot->used) {
			if (slot->img.pixels) {
				cover_free(&slot->img);
			}
			memset(slot, 0, sizeof(*slot));
		}
	}
	if (!slot) {
		return;
	}
	slot->used = true;
	slot->resolved = true;
	snprintf(slot->path, sizeof(slot->path), "%s", path);
	slot->size = size;
	slot->last = ++cf_img_clock;
	if (found && img && img->pixels) {
		slot->img = *img;
		slot->img.dsc.data = slot->img.pixels;
	} else {
		memset(&slot->img, 0, sizeof(slot->img));
	}
}

static void cf_img_clear_all(void) {
	for (int i = 0; i < CF_IMG_MAX; i++) {
		if (cf_imgs[i].used && cf_imgs[i].img.pixels) {
			cover_free(&cf_imgs[i].img);
		}
	}
	memset(cf_imgs, 0, sizeof(cf_imgs));
	cf_img_clock = 0;
}

// ---------------------------------------------------------------------------
// sharp requests
// ---------------------------------------------------------------------------

#define CF_REQ_MAX COVERLOADER_FLOW_COUNT
typedef struct {
	bool used;
	char path[512];
	int size;
	int rank;
} cf_req_t;
static cf_req_t cf_reqs[CF_REQ_MAX];

static void cf_reqs_clear(void) {
	for (int i = 0; i < CF_REQ_MAX; i++) {
		if (cf_reqs[i].used) {
			coverloader_release(COVERLOADER_FLOW_BASE + i);
			cf_reqs[i].used = false;
		}
	}
}

typedef struct {
	char path[512];
	int size;
	int rank;
} cf_want_t;

#define CF_WANT_MAX 64
static cf_want_t cf_wants[CF_WANT_MAX];
static int cf_want_n;

static void want_add(const cf_row_t *row, int size, int rank) {
	if (!row->has_path || cf_want_n >= CF_WANT_MAX) {
		return;
	}
	for (int i = 0; i < cf_want_n; i++) {
		if (cf_wants[i].size == size && strcmp(cf_wants[i].path, row->path) == 0) {
			if (rank < cf_wants[i].rank) {
				cf_wants[i].rank = rank;
			}
			return;
		}
	}
	snprintf(cf_wants[cf_want_n].path, sizeof(cf_wants[cf_want_n].path), "%s", row->path);
	cf_wants[cf_want_n].size = size;
	cf_wants[cf_want_n].rank = rank;
	cf_want_n++;
}

static bool want_has(const char *path, int size) {
	for (int i = 0; i < cf_want_n; i++) {
		if (cf_wants[i].size == size && strcmp(cf_wants[i].path, path) == 0) {
			return true;
		}
	}
	return false;
}

static int cf_distance(int index, int c, int land) {
	int d = abs(index - c);
	if (land >= 0 && abs(index - land) < d) {
		d = abs(index - land);
	}
	return d;
}

static bool cf_fast_motion(void) {
	if (flipped || flipping) {
		return false;
	}
	if (dragging_drag) {
		return lv_tick_elaps(last_scroll_tick) < 120;
	}
	if (gliding) {
		uint32_t spent = lv_tick_elaps(glide_started);
		return spent + 150 < glide_ms;
	}
	return false;
}

static void cf_update_requests(void) {
	int c = centre;
	int land = gliding ? (int)((glide_to + CF_ONE / 2) >> 16) : -1;
	bool fast = cf_fast_motion();
	if (fast) {
		coverloader_set_flow_motion(true);
		sleeves_set_motion(true);
		cf_reqs_clear();
		return;
	}
	coverloader_set_flow_motion(false);
	sleeves_set_motion(false);
	cf_want_n = 0;
	for (int i = c - CF_REACH; i <= c + CF_REACH; i++) {
		cf_row_t row;
		if (i < 0 || i >= album_count || !album_at(i, &row)) {
			continue;
		}
		want_add(&row, CF_SIDE_W, cf_distance(i, c, land) * 4 + 2);
	}
	if (land >= 0) {
		for (int i = land - CF_AHEAD; i <= land + CF_AHEAD; i++) {
			cf_row_t row;
			if (i < 0 || i >= album_count || !album_at(i, &row)) {
				continue;
			}
			want_add(&row, CF_SIDE_W, cf_distance(i, c, land) * 4 + 2);
		}
	}
	bool slow = !fast;
	if (slow) {
		for (int i = c - 1; i <= c + 1; i++) {
			cf_row_t row;
			if (i < 0 || i >= album_count || !album_at(i, &row)) {
				continue;
			}
			want_add(&row, CF_MID_W, cf_distance(i, c, land) * 4);
		}
	}
	// Let go of requests no longer wanted.
	for (int i = 0; i < CF_REQ_MAX; i++) {
		if (cf_reqs[i].used && !want_has(cf_reqs[i].path, cf_reqs[i].size)) {
			coverloader_release(COVERLOADER_FLOW_BASE + i);
			cf_reqs[i].used = false;
		}
	}
	// Ask farthest first, so a newest-first worker would serve the nearest
	// next; the ranks handed over make the worker take the nearest anyway.
	for (int pass = 0; pass < cf_want_n; pass++) {
		int pick = -1;
		for (int i = 0; i < cf_want_n; i++) {
			bool have = false;
			for (int k = 0; k < CF_REQ_MAX; k++) {
				if (cf_reqs[k].used && cf_reqs[k].size == cf_wants[i].size &&
					strcmp(cf_reqs[k].path, cf_wants[i].path) == 0) {
					have = true;
					break;
				}
			}
			if (have) {
				continue;
			}
			cf_img_t *im = cf_img_lookup(cf_wants[i].path, cf_wants[i].size);
			if (im && im->resolved) {
				continue;
			}
			if (pick < 0 || cf_wants[i].rank > cf_wants[pick].rank) {
				pick = i;
			}
		}
		if (pick < 0) {
			break;
		}
		int slot = -1;
		for (int i = 0; i < CF_REQ_MAX; i++) {
			if (!cf_reqs[i].used) {
				slot = i;
				break;
			}
		}
		if (slot < 0) {
			break;
		}
		memcpy(cf_reqs[slot].path, cf_wants[pick].path, sizeof(cf_reqs[slot].path));
		cf_reqs[slot].size = cf_wants[pick].size;
		cf_reqs[slot].rank = cf_wants[pick].rank;
		cf_reqs[slot].used = true;
		coverloader_request_flow(COVERLOADER_FLOW_BASE + slot, cf_reqs[slot].path, cf_reqs[slot].size,
								 cf_reqs[slot].rank);
	}
	// The record under the eye goes first.
	int best = -1, best_rank = 1 << 30;
	for (int i = 0; i < CF_REQ_MAX; i++) {
		if (cf_reqs[i].used && cf_reqs[i].rank < best_rank) {
			best = i;
			best_rank = cf_reqs[i].rank;
		}
	}
	if (best >= 0) {
		coverloader_prioritize(COVERLOADER_FLOW_BASE + best);
	}
}

static int cf_warmed_centre = -1, cf_warmed_land = -1;
static void cf_prefer_warm(void) {
	int c = centre;
	int land = gliding ? (int)((glide_to + CF_ONE / 2) >> 16) : -1;
	if (c == cf_warmed_centre && land == cf_warmed_land) {
		return;
	}
	cf_warmed_centre = c;
	cf_warmed_land = land;
	// push farthest first, so the nearest end up at the head of the queue
	int lo = c - CF_REACH < 0 ? 0 : c - CF_REACH;
	int hi = c + CF_REACH >= album_count ? album_count - 1 : c + CF_REACH;
	for (int i = hi; i >= lo; i--) {
		cf_row_t row;
		if (album_at(i, &row) && row.has_path) {
			coverloader_warm_prefer(row.path);
		}
	}
}

static bool cf_poll_results(void) {
	bool waiting = false, came = false, came_centre = false;
	cf_row_t crow;
	bool have_c = album_at(centre, &crow);
	for (int i = 0; i < CF_REQ_MAX; i++) {
		if (!cf_reqs[i].used) {
			continue;
		}
		cover_image_t image;
		bool finished = false;
		memset(&image, 0, sizeof(image));
		if (coverloader_take(COVERLOADER_FLOW_BASE + i, &image, &finished)) {
			cf_img_store(cf_reqs[i].path, cf_reqs[i].size, &image, true); // takes ownership
			if (have_c && cf_reqs[i].size == CF_MID_W && strcmp(cf_reqs[i].path, crow.path) == 0) {
				came_centre = true;
			}
			cf_reqs[i].used = false;
			coverloader_release(COVERLOADER_FLOW_BASE + i);
			came = true;
		} else if (finished) {
			cf_img_store(cf_reqs[i].path, cf_reqs[i].size, NULL, false);
			cf_reqs[i].used = false;
			coverloader_release(COVERLOADER_FLOW_BASE + i);
			came = true;
		} else {
			waiting = true;
		}
	}
	if (came) {
		cf_requests_dirty = true;
		if (came_centre || !waiting) {
			cf_dirty = true;
		} else if (!cf_covers_came_at) {
			cf_covers_came_at = lv_tick_get() | 1;
		}
	}
	return waiting;
}

static int cf_packed_center = -1;
static void cf_packed_coming(float pos) {
	int next = (int)lroundf(pos);
	if (next == cf_packed_center) {
		return;
	}
	cf_packed_center = next;
	sleeves_prefetch_t wants[2 * CF_REACH + 1];
	int n = 0;
	for (int i = next - CF_REACH; i <= next + CF_REACH; i++) {
		cf_row_t row;
		if (i < 0 || i >= album_count || !album_at(i, &row) || !row.has_path) {
			continue;
		}
		wants[n].album = row.name;
		wants[n].version = row.version;
		n++;
	}
	if (n > 0) {
		sleeves_prefetch(wants, n);
	}
}

static int paint_soft, paint_blank;

static bool cf_flow_get(int index, FlowCover *out, void *user) {
	(void)user;
	memset(out, 0, sizeof(*out));
	cf_row_t row;
	if (!album_at(index, &row) || !row.has_path) {
		paint_blank++;
		return false;
	}
	bool middle = fabsf((float)index - (float)scroll / (float)CF_ONE) < 0.5f;
	cf_img_t *big = middle ? cf_img_lookup(row.path, CF_MID_W) : NULL;
	cf_img_t *small = cf_img_lookup(row.path, CF_SIDE_W);
	cf_img_t *use = NULL;
	if (middle && big && big->resolved && big->img.pixels) {
		use = big;
	} else if (small && small->resolved && small->img.pixels) {
		use = small;
	} else if (big && big->resolved && big->img.pixels) {
		use = big;
	}
	if (use) {
		out->pixels = (const uint16_t *)use->img.pixels;
		out->w = (int)use->img.dsc.header.w;
		out->h = (int)use->img.dsc.header.h;
		out->stride = (int)use->img.dsc.header.stride / 2;
		flow_shares(out->w, out->h, &out->wide, &out->tall);
		return true;
	}
	const uint8_t *packed = NULL;
	int pw = 0, ph = 0;
	if (sleeves_get(row.name, row.version, &packed, &pw, &ph)) {
		out->packed = packed;
		out->w = FLOW_PACK_SIDE;
		out->h = FLOW_PACK_SIDE;
		flow_shares(pw, ph, &out->wide, &out->tall);
		paint_soft++;
		return true;
	}
	paint_blank++;
	return false;
}

// ---------------------------------------------------------------------------
// instrumentation
// ---------------------------------------------------------------------------

static bool cf_stats_on;
static struct {
	bool on;
	uint64_t began_us;
	unsigned frames;
	uint64_t draw_sum, draw_max, gap_sum, gap_max, last_us;
	unsigned gaps_over, blank_frames, blanks, softs;
} cf_stats;

static uint64_t cf_now_us(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static void cf_stats_begin(void) {
	if (!cf_stats_on || cf_stats.on) {
		return;
	}
	memset(&cf_stats, 0, sizeof(cf_stats));
	cf_stats.on = true;
	cf_stats.began_us = cf_now_us();
}

static void cf_stats_end(void) {
	if (!cf_stats.on) {
		return;
	}
	cf_stats.on = false;
	if (cf_stats.frames < 2) {
		return;
	}
	uint64_t spent = cf_now_us() - cf_stats.began_us;
	printf("SONIX_FLOW_MOTION ms=%llu frames=%u fps=%.1f draw_mean_us=%llu draw_max_us=%llu gap_mean_ms=%.1f "
		   "gap_max_ms=%llu gaps_over_33=%u blank_frames=%u blanks=%u soft=%u\n",
		   (unsigned long long)(spent / 1000), cf_stats.frames, spent ? cf_stats.frames * 1e6 / (double)spent : 0.0,
		   (unsigned long long)(cf_stats.draw_sum / cf_stats.frames), (unsigned long long)cf_stats.draw_max,
		   cf_stats.frames > 1 ? cf_stats.gap_sum / 1000.0 / (cf_stats.frames - 1) : 0.0,
		   (unsigned long long)(cf_stats.gap_max / 1000), cf_stats.gaps_over, cf_stats.blank_frames, cf_stats.blanks,
		   cf_stats.softs);
	fflush(stdout);
}

// ---------------------------------------------------------------------------
// the picture
// ---------------------------------------------------------------------------

static void cf_band_for(float pos, float flip, int *top, int *bottom) {
	if (coverflow_horizontal()) {
		flow_band(&shape, flip, top, bottom);
	} else {
		flow_column_band(&shape, pos, album_count, top, bottom);
		if (flip > 0) {
			int extra = shape.cover / 6 + 4;
			*top -= extra;
			*bottom += extra;
		}
	}
	if (*top < 0) {
		*top = 0;
	}
	if (*bottom >= flow_h) {
		*bottom = flow_h - 1;
	}
}

static void cf_paint(void) {
	if (!flow_pixels || !album_count) {
		cf_dirty = false;
		return;
	}
	uint32_t started = lv_tick_get();
	float pos = (float)scroll / (float)CF_ONE;
	float flip = 0.0f;
	if (flipping || flipped) {
		flip = (float)flip_q / 1000.0f;
	}
	bool whole = cf_whole_next;
	cf_whole_next = false;
	uint64_t t0 = cf_now_us();
	if (whole) {
		flow_fill(&shape, flow_pixels);
	}
	paint_soft = paint_blank = 0;
	if (coverflow_horizontal()) {
		flow_draw(&shape, flow_pixels, pos, album_count, flip, cf_flow_get, NULL);
	} else {
		flow_draw_column(&shape, flow_pixels, pos, album_count, flip, cf_flow_get, NULL);
	}
	int top, bottom;
	cf_band_for(pos, flip, &top, &bottom);
	// Clear anything that was drawn outside this frame's band before (a turn
	// is taller, an edge card can move a place), then invalidate the union.
	int inv_top = top, inv_bottom = bottom;
	if (!whole && cf_last_band_valid) {
		if (cf_last_top < top) {
			inv_top = cf_last_top;
			memset(flow_pixels + (size_t)cf_last_top * flow_w, 0, (size_t)(top - cf_last_top) * flow_w * 2);
		}
		if (cf_last_bottom > bottom) {
			inv_bottom = cf_last_bottom;
			memset(flow_pixels + (size_t)(bottom + 1) * flow_w, 0,
				   (size_t)(cf_last_bottom - bottom) * flow_w * 2);
		}
	}
	cf_last_top = top;
	cf_last_bottom = bottom;
	cf_last_band_valid = true;
	cf_packed_coming(pos);
	uint64_t t1 = cf_now_us();
	uint32_t now = lv_tick_get();
	lv_area_t a;
	lv_obj_get_coords(flow_image, &a);
	if (whole) {
		lv_obj_invalidate(flow_image);
	} else {
		int base = a.y1;
		a.y1 = base + inv_top;
		a.y2 = base + inv_bottom;
		lv_obj_invalidate_area(flow_image, &a);
	}
	if (cf_stats.on) {
		uint64_t d = t1 - t0;
		cf_stats.draw_sum += d;
		if (d > cf_stats.draw_max) {
			cf_stats.draw_max = d;
		}
		if (cf_stats.frames) {
			uint64_t gap = t1 - cf_stats.last_us;
			cf_stats.gap_sum += gap;
			if (gap > cf_stats.gap_max) {
				cf_stats.gap_max = gap;
			}
			if (gap > 33000) {
				cf_stats.gaps_over++;
			}
		}
		cf_stats.last_us = t1;
		cf_stats.frames++;
		cf_stats.blanks += paint_blank;
		cf_stats.softs += paint_soft;
		if (paint_blank) {
			cf_stats.blank_frames++;
		}
	}
	cf_drawn_pos = pos;
	cf_dirty = false;
	cf_frame_started = started;
	(void)now;
}

static void cf_update_shape(void) {
	flow_shape(&shape, flow_w, flow_h, CF_MID_W, mid_y);
	shape.floor = 0; // the conventional black background
}

// ---------------------------------------------------------------------------
// the timer: request policy, results, 16 ms frame pacing
// ---------------------------------------------------------------------------

static void cf_poll(void);

static void tick_cb(lv_timer_t *timer) {
	(void)timer;
	if (!sheet_ready) {
		lv_timer_pause(tick_timer);
		return;
	}
	uint32_t now = lv_tick_get();
	bool fast = cf_fast_motion();
	if (fast && !cf_last_fast) {
		cf_stats_begin();
	}
	if (fast != cf_last_fast) {
		cf_last_fast = fast;
		cf_requests_dirty = true;
	}
	cf_poll();
	if (cf_requests_dirty) {
		cf_update_requests();
		cf_prefer_warm();
		cf_requests_dirty = false;
	}
	if (cf_covers_came_at && !fast && now - cf_covers_came_at >= CF_GATHER_MS) {
		cf_covers_came_at = 0;
		cf_dirty = true;
	}
	if (cf_dirty) {
		bool due = fast ? (now - cf_frame_started >= CF_FRAME_MS) : true;
		if (due) {
			cf_paint();
		}
	}
	if (!cf_fast_motion() && !dragging_drag && !gliding && !flipping && !flipped) {
		if (cf_stats.on) {
			cf_stats_end();
		}
	}
	bool waiting = false;
	for (int i = 0; i < CF_REQ_MAX; i++) {
		if (cf_reqs[i].used) {
			waiting = true;
			break;
		}
	}
	if (!cf_dirty && !waiting && !cf_covers_came_at && !dragging_drag && !gliding && !flipping) {
		lv_timer_pause(tick_timer);
	} else {
		lv_timer_set_period(tick_timer, fast ? 4 : (waiting ? 16 : 8));
	}
}

static void cf_ensure_timer(void) {
	if (tick_timer) {
		lv_timer_resume(tick_timer);
		lv_timer_set_period(tick_timer, cf_fast_motion() ? 4 : 8);
	}
}

static void relayout(void) {
	if (!sheet_ready) {
		return;
	}
	int c = (int)((scroll + CF_ONE / 2) >> 16);
	if (c < 0) {
		c = 0;
	}
	if (c >= album_count) {
		c = album_count > 0 ? album_count - 1 : 0;
	}
	if (c != centre) {
		centre = c;
		refresh_title();
	}
	sleeves_set_here(centre);
	cf_requests_dirty = true;
	cf_dirty = true;
	cf_ensure_timer();
}

static void refresh_title(void) {
	cf_row_t row;
	const char *name = album_at(centre, &row) ? row.name : "";
	char shown[256];
	library_album_title(name, shown, sizeof(shown));
	scrolltext_set(title_label, shown);
	if (album_count <= 0) {
		lv_obj_set_hidden(empty_label, false);
	} else {
		lv_obj_set_hidden(empty_label, true);
	}
}

static void cf_poll(void) {
	if (!sheet_ready) {
		return;
	}
	if (sleeves_rows_ready() && sleeves_row_count() == album_count) {
		static int seen_rev = -1;
		int rev = sleeves_rows_revision();
		if (seen_rev != -1 && rev != seen_rev) {
			// an album's artwork changed: drop sharp pictures and ask again
			cf_img_clear_all();
			cf_reqs_clear();
			cf_requests_dirty = true;
			cf_dirty = true;
		}
		seen_rev = rev;
	}
	cf_poll_results();
}

// ---------------------------------------------------------------------------
// the back of the record (track list)
// ---------------------------------------------------------------------------

typedef struct {
	int written;
	char artist[192];
} track_fill_t;

static void track_clicked_cb(lv_event_t *e) {
	if (player_sheet_drag_active() || switcher_back_drag_active()) {
		return;
	}
	int index = (int)(intptr_t)lv_event_get_user_data(e);
	if (!back_ix || index < 0 || index >= back_count) {
		return;
	}
	if (device_state_play_index(library_index_clone(back_ix), index)) {
		playlist_set_album(back_album);
		player_refresh_now_playing();
	}
	sheet_park();
	switch_screen(player_screen);
}

static bool track_fill_cb(const char *name, const char *path, const char *artist, void *user) {
	(void)path;
	track_fill_t *fill = user;
	if (fill->written >= CF_BACK_ROWS) {
		return false;
	}
	if (fill->written == 0 && artist && artist[0]) {
		snprintf(fill->artist, sizeof(fill->artist), "%s", artist);
	}
	int number = ++fill->written;

	lv_obj_t *row = lv_obj_create(back_list);
	lv_obj_remove_style_all(row);
	lv_obj_set_size(row, lv_pct(100), CF_BACK_ROW_H);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(row, 12, 0);
	theme_set_radius(row, 8, 0);
	lv_obj_add_style(row, &theme_style_card_pressed, LV_STATE_PRESSED);
	lv_obj_set_scrollable(row, false);
	lv_obj_set_clickable(row, true);
	lv_obj_add_event_cb(row, track_clicked_cb, LV_EVENT_CLICKED, (void *)(intptr_t)(number - 1));

	lv_obj_t *num = lv_label_create(row);
	lv_obj_set_width(num, 26);
	lv_obj_set_style_text_align(num, LV_TEXT_ALIGN_RIGHT, 0);
	lv_obj_add_style(num, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(num, &font_ui_18, 0);
	lv_label_set_text_fmt(num, "%d", number);

	lv_obj_t *label = lv_label_create(row);
	lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
	lv_obj_set_flex_grow(label, 1);
	lv_obj_set_height(label, lv_font_get_line_height(&font_ui_20));
	lv_obj_set_style_text_color(label, theme()->text_primary, 0);
	lv_obj_set_style_text_font(label, &font_ui_20, 0);
	lv_label_set_text(label, name ? name : "");

	lv_obj_t *sep = lv_obj_create(row);
	lv_obj_remove_style_all(sep);
	lv_obj_set_size(sep, lv_pct(100), 1);
	lv_obj_set_style_bg_color(sep, theme()->text_secondary, 0);
	lv_obj_set_style_bg_opa(sep, LV_OPA_20, 0);
	lv_obj_set_ignore_layout(sep, true);
	lv_obj_align(sep, LV_ALIGN_BOTTOM_MID, 0, 0);
	return true;
}

static void back_close_index(void) {
	if (back_ix) {
		library_index_close(back_ix);
		back_ix = NULL;
	}
	back_count = 0;
}

static void back_fill(const char *album) {
	lv_obj_clean(back_list);
	back_close_index();
	snprintf(back_album, sizeof(back_album), "%s", album ? album : "");
	char shown[sizeof(back_album)];
	library_album_title(back_album, shown, sizeof(shown));
	lv_label_set_text(back_title, shown);
	lv_label_set_text(back_sub, "");
	if (!back_album[0]) {
		return;
	}
	back_ix = library_index_open(LIBRARY_LIST_TRACKS, LIBRARY_FILTER_ALBUM, back_album, LIBRARY_ORDER_DEFAULT, false);
	if (!back_ix) {
		return;
	}
	track_fill_t fill = {0};
	library_index_window(back_ix, 0, CF_BACK_ROWS, track_fill_cb, &fill);
	back_count = library_index_count(back_ix);
	if (fill.artist[0]) {
		lv_label_set_text(back_sub, fill.artist);
	}
	if (fill.written > 0) {
		lv_obj_t *last = lv_obj_get_child(back_list, fill.written - 1);
		if (last) {
			lv_obj_t *sep = lv_obj_get_child(last, -1);
			if (sep) {
				lv_obj_set_hidden(sep, true);
			}
		}
	}
	lv_obj_update_layout(back_body);
	int height = lv_obj_get_height(back_body) + 2 * CF_BACK_PAD;
	if (height < CF_BACK_H_MIN) {
		height = CF_BACK_H_MIN;
	}
	lv_obj_set_height(back_card, height);
	lv_obj_align(back_card, LV_ALIGN_CENTER, 0, 0);
}

static void card_width_cb(void *obj, int32_t v) {
	lv_obj_set_width((lv_obj_t *)obj, v);
	lv_obj_align((lv_obj_t *)obj, LV_ALIGN_CENTER, 0, 0);
}

static void cf_flip_exec(void *var, int32_t v) {
	(void)var;
	flip_q = v;
	cf_dirty = true;
	cf_ensure_timer();
}

static void back_grown_cb(lv_anim_t *a) {
	(void)a;
	flipping = false;
	cf_ensure_timer();
}

static void record_narrowed_cb(lv_anim_t *a) {
	(void)a;
	lv_obj_set_width(back_card, 0);
	lv_obj_align(back_card, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_hidden(back_veil, false);
	lv_obj_move_foreground(back_veil);
	lv_anim_t g;
	lv_anim_init(&g);
	lv_anim_set_var(&g, back_card);
	lv_anim_set_exec_cb(&g, card_width_cb);
	lv_anim_set_values(&g, 0, CF_BACK_W);
	lv_anim_set_duration(&g, CF_FLIP_MS);
	lv_anim_set_completed_cb(&g, back_grown_cb);
	lv_anim_start(&g);
}

static void flip_open(void) {
	cf_row_t row;
	if (flipping || flipped || album_count <= 0 || !album_at(centre, &row)) {
		return;
	}
	flipping = true;
	flipped = true;
	back_fill(row.name);
	cf_ensure_timer();
	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, &flip_q);
	lv_anim_set_exec_cb(&a, cf_flip_exec);
	lv_anim_set_values(&a, 0, 1000);
	lv_anim_set_duration(&a, CF_FLIP_MS);
	lv_anim_set_completed_cb(&a, record_narrowed_cb);
	lv_anim_start(&a);
}

static void record_widened_cb(lv_anim_t *a) {
	(void)a;
	flipping = false;
	flip_q = 0;
	back_close_index();
	cf_dirty = true;
	cf_whole_next = true;
	cf_ensure_timer();
}

static void card_shrunk_cb(lv_anim_t *a) {
	(void)a;
	lv_obj_set_hidden(back_veil, true);
	cf_ensure_timer();
	lv_anim_t a2;
	lv_anim_init(&a2);
	lv_anim_set_var(&a2, &flip_q);
	lv_anim_set_exec_cb(&a2, cf_flip_exec);
	lv_anim_set_values(&a2, 1000, 0);
	lv_anim_set_duration(&a2, CF_FLIP_MS);
	lv_anim_set_completed_cb(&a2, record_widened_cb);
	lv_anim_start(&a2);
}

static void flip_close(bool animate) {
	if (!flipped) {
		return;
	}
	flipped = false;
	lv_anim_delete(back_card, card_width_cb);
	lv_anim_delete(&flip_q, cf_flip_exec);
	if (!animate) {
		lv_obj_set_hidden(back_veil, true);
		flip_q = 0;
		flipping = false;
		back_close_index();
		cf_dirty = true;
		cf_whole_next = true;
		cf_ensure_timer();
		return;
	}
	flipping = true;
	cf_ensure_timer();
	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, back_card);
	lv_anim_set_exec_cb(&a, card_width_cb);
	lv_anim_set_values(&a, lv_obj_get_width(back_card), 0);
	lv_anim_set_duration(&a, CF_FLIP_MS);
	lv_anim_set_completed_cb(&a, card_shrunk_cb);
	lv_anim_start(&a);
}

static void flip_reset(void) {
	lv_anim_delete(back_card, card_width_cb);
	lv_anim_delete(&flip_q, cf_flip_exec);
	lv_obj_set_hidden(back_veil, true);
	flip_q = 0;
	flipped = false;
	flipping = false;
	back_close_index();
}
static void back_veil_clicked_cb(lv_event_t *e) {
	(void)e;
	flip_close(true);
}

// ---------------------------------------------------------------------------
// the sheet
// ---------------------------------------------------------------------------

static void buffers_free(void) {
	cf_reqs_clear();
	cf_img_clear_all();
	if (flow_image) {
		lv_image_set_src(flow_image, NULL);
	}
	if (flow_pixels) {
		big_free(flow_pixels, (size_t)flow_w * flow_h * 2);
		flow_pixels = NULL;
	}
	sleeves_drop_cache();
}

static bool buffers_alloc(void) {
	if (!flow_pixels) {
		flow_pixels = big_alloc((size_t)flow_w * flow_h * 2);
		if (!flow_pixels) {
			return false;
		}
	}
	memset(flow_pixels, 0, (size_t)flow_w * flow_h * 2);
	flow_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	flow_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
	flow_dsc.header.w = (uint32_t)flow_w;
	flow_dsc.header.h = (uint32_t)flow_h;
	flow_dsc.header.stride = (uint32_t)flow_w * 2;
	flow_dsc.data_size = (uint32_t)flow_w * (uint32_t)flow_h * 2;
	flow_dsc.data = (const uint8_t *)flow_pixels;
	lv_image_set_src(flow_image, &flow_dsc);
	return true;
}

static void remember_centre(void) {
	cf_row_t row;
	if (!album_at(centre, &row) || !row.name[0] || strcmp(row.name, remembered) == 0) {
		return;
	}
	snprintf(remembered, sizeof(remembered), "%s", row.name);
	config_set("library", "coverflow_album", remembered);
	config_save();
}

static bool sheet_prepare(void) {
	if (sheet_ready) {
		return true;
	}
	if (!library_is_open()) {
		gui_notify_no_card();
		return false;
	}
	if (!buffers_alloc()) {
		return false;
	}
	albums = library_index_open(LIBRARY_LIST_ALBUMS, LIBRARY_FILTER_NONE, NULL, LIBRARY_ORDER_DEFAULT, false);
	album_count = albums ? library_index_count(albums) : 0;
	scroll_max = album_count > 0 ? (int32_t)(album_count - 1) << 16 : 0;
	window_first = -1;
	window_count = 0;
	scroll = 0;
	centre = 0;
	flip_q = 0;
	flipped = flipping = false;
	cf_last_band_valid = false;
	cf_last_fast = false;
	cf_drawn_pos = 0;
	cf_warmed_centre = cf_warmed_land = -1;
	cf_covers_came_at = 0;
	cf_img_clear_all();
	cf_reqs_clear();
	if (!remembered_loaded) {
		remembered_loaded = true;
		snprintf(remembered, sizeof(remembered), "%s", config_get("library", "coverflow_album", ""));
	}
	int at = remembered[0] ? library_index_find_name(albums, remembered) : -1;
	if (at > 0 && at < album_count) {
		scroll = (int32_t)at << 16;
		centre = at;
	}
	sleeves_set_cache_dir(NULL);
	sleeves_start();
	sleeves_set_here(centre);
	cf_update_shape();
	sheet_ready = true;
	lv_obj_set_hidden(sheet, false);
	lv_obj_move_foreground(sheet);
	topbar_bring_to_front();
	relayout();
	refresh_title();
	cf_whole_next = true;
	cf_update_requests();
	cf_prefer_warm();
	cf_paint();
	lv_timer_resume(tick_timer);
	lv_timer_set_period(tick_timer, 16);
	return true;
}

static void sheet_park(void) {
	lv_anim_delete(sheet, NULL);
	lv_anim_delete(&scroll, scroll_anim_cb);
	sheet_open = false;
	lv_obj_set_y(sheet, sheet_h);
	lv_obj_set_hidden(sheet, true);
	if (!sheet_ready) {
		return;
	}
	flip_reset();
	remember_centre();
	lv_timer_pause(tick_timer);
	buffers_free();
	if (albums) {
		library_index_close(albums);
		albums = NULL;
	}
	album_count = 0;
	window_first = -1;
	window_count = 0;
	gliding = false;
	dragging_drag = false;
	sheet_ready = false;
	cf_dirty = false;
	cf_last_band_valid = false;
	cf_packed_center = -1;
}

static void sheet_anim_y_cb(void *obj, int32_t v) { lv_obj_set_y((lv_obj_t *)obj, v); }
static void sheet_parked_cb(lv_anim_t *a) {
	(void)a;
	if (!sheet_open) {
		sheet_park();
	}
}

static void sheet_slide_to(int y, bool animate) {
	lv_anim_delete(sheet, sheet_anim_y_cb);
	if (!animate) {
		lv_obj_set_y(sheet, y);
		if (!sheet_open) {
			sheet_park();
		}
		return;
	}
	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, sheet);
	lv_anim_set_exec_cb(&a, sheet_anim_y_cb);
	lv_anim_set_values(&a, lv_obj_get_y(sheet), y);
	lv_anim_set_duration(&a, CF_SHEET_MS);
	lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
	lv_anim_set_completed_cb(&a, sheet_parked_cb);
	lv_anim_start(&a);
}

static int drag_from_y;
static bool sheet_dragging;

static bool sheet_drag_begin(void) {
	if (sheet_dragging) {
		return true;
	}
	lv_anim_delete(sheet, sheet_anim_y_cb);
	if (!sheet_open && !sheet_prepare()) {
		return false;
	}
	sheet_dragging = true;
	drag_from_y = sheet_open ? 0 : sheet_h;
	lv_obj_set_y(sheet, drag_from_y);
	return true;
}

static void sheet_drag_update(int dy) {
	if (!sheet_dragging) {
		return;
	}
	int y = drag_from_y + dy;
	if (y < 0) {
		y = 0;
	} else if (y > sheet_h) {
		y = sheet_h;
	}
	lv_obj_set_y(sheet, y);
}

static void sheet_drag_end(void) {
	if (!sheet_dragging) {
		return;
	}
	sheet_dragging = false;
	int y = lv_obj_get_y(sheet);
	int travel = y - drag_from_y;
	bool open = drag_from_y == 0 ? travel < sheet_h / 4 : travel < -sheet_h / 4;
	sheet_open = open;
	sheet_slide_to(open ? 0 : sheet_h, true);
}

void coverflow_open(void) {
	if (sheet_open) {
		return;
	}
	if (!sheet_prepare()) {
		return;
	}
	sheet_open = true;
	lv_obj_set_y(sheet, sheet_h);
	sheet_slide_to(0, true);
}

// ---------------------------------------------------------------------------
// the gesture on the column
// ---------------------------------------------------------------------------

static void scroll_set(int32_t value) {
	if (!sheet_ready) {
		return;
	}
	if (value < 0) {
		value = 0;
	}
	if (value > scroll_max) {
		value = scroll_max;
	}
	if (value == scroll) {
		return;
	}
	scroll = value;
	last_scroll_tick = lv_tick_get();
	int nearest = (int)((scroll + CF_ONE / 2) >> 16);
	if (nearest >= album_count) {
		nearest = album_count > 0 ? album_count - 1 : 0;
	}
	if (nearest != centre) {
		centre = nearest;
		refresh_title();
	}
	relayout();
}

static void scroll_anim_cb(void *var, int32_t v) {
	(void)var;
	scroll_set(v);
}

static void scroll_idle(void) {
	gliding = false;
	relayout();
}

static void scroll_anim_done_cb(lv_anim_t *a) {
	(void)a;
	scroll_idle();
}

static void column_drag_cb(lv_event_t *e) {
	static lv_point_t start;
	static int32_t start_scroll;
	static int32_t last_axis;
	static uint32_t last_tick;
	static int32_t velocity;
	static bool tracking;
	static bool engaged;

	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		return;
	}
	lv_event_code_t code = lv_event_get_code(e);
	bool horiz = coverflow_horizontal();

	if (code == LV_EVENT_PRESSED) {
		lv_indev_get_point(indev, &start);
		lv_anim_delete(NULL, scroll_anim_cb);
		gliding = false;
		start_scroll = scroll;
		last_axis = horiz ? start.x : start.y;
		last_tick = lv_tick_get();
		last_scroll_tick = last_tick;
		velocity = 0;
		tracking = album_count > 0 && !flipped && !flipping;
		engaged = false;
		dragging_drag = false;
		cf_ensure_timer();
		return;
	}
	if (!tracking) {
		return;
	}
	lv_point_t p;
	lv_indev_get_point(indev, &p);
	int along = horiz ? p.x - start.x : p.y - start.y;
	int across = horiz ? p.y - start.y : p.x - start.x;

	if (code == LV_EVENT_PRESSING) {
		if (!engaged) {
			int a_along = along < 0 ? -along : along;
			int a_across = across < 0 ? -across : across;
			if (a_along < CF_DRAG_COMMIT_PX || a_along <= a_across) {
				return;
			}
			engaged = true;
			dragging_drag = true;
			last_scroll_tick = lv_tick_get();
			start_scroll = scroll + (int32_t)(((int64_t)along << 16) / CF_STEP_PX);
		}
		uint32_t now = lv_tick_get();
		uint32_t elapsed = now - last_tick;
		if (elapsed > 0) {
			int32_t axis = horiz ? p.x : p.y;
			int32_t sample = (int32_t)((((int64_t)(axis - last_axis)) << 16) / (int32_t)elapsed);
			velocity += (sample - velocity) / 2;
			last_axis = axis;
			last_tick = now;
		}
		scroll_set(start_scroll - (int32_t)(((int64_t)along << 16) / CF_STEP_PX));
		return;
	}
	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		tracking = false;
		dragging_drag = false;
		if (!engaged) {
			if (code == LV_EVENT_RELEASED && !player_sheet_drag_active() && !switcher_back_drag_active()) {
				lv_area_t a;
				lv_obj_get_coords(flow_image, &a);
				int x0 = a.x1 + mid_x - CF_MID_W / 2, x1 = x0 + CF_MID_W;
				int y0 = a.y1 + mid_y - CF_MID_W / 2, y1 = y0 + CF_MID_W;
				if (p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1) {
					flip_open();
				}
			}
			cf_ensure_timer();
			return;
		}
		engaged = false;
		if (lv_tick_elaps(last_tick) > 80) {
			velocity = 0;
		}
		int32_t coast = (int32_t)(((int64_t)velocity * CF_FLING_MS) / CF_STEP_PX);
		int32_t limit = CF_FLING_MAX_PLACES * CF_ONE;
		if (coast > limit) {
			coast = limit;
		} else if (coast < -limit) {
			coast = -limit;
		}
		int32_t target = scroll - coast;
		int32_t rounded = ((target + CF_ONE / 2) >> 16) << 16;
		if (rounded < 0) {
			rounded = 0;
		}
		if (rounded > scroll_max) {
			rounded = scroll_max;
		}
		int32_t travel = rounded > scroll ? rounded - scroll : scroll - rounded;
		if (travel == 0) {
			scroll_idle();
			return;
		}
		uint32_t ms = CF_SETTLE_MS + (uint32_t)((travel * 40) >> 16);
		if (ms > 700) {
			ms = 700;
		}
		gliding = true;
		glide_to = rounded;
		glide_started = lv_tick_get();
		glide_ms = ms;
		last_scroll_tick = glide_started;
		lv_anim_t a;
		lv_anim_init(&a);
		lv_anim_set_var(&a, &scroll);
		lv_anim_set_exec_cb(&a, scroll_anim_cb);
		lv_anim_set_values(&a, scroll, rounded);
		lv_anim_set_duration(&a, ms);
		lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
		lv_anim_set_completed_cb(&a, scroll_anim_done_cb);
		lv_anim_start(&a);
		cf_ensure_timer();
	}
}

// ---------------------------------------------------------------------------
// the grip at the top
// ---------------------------------------------------------------------------

static void bar_drag_cb(lv_event_t *e) {
	static lv_point_t start;
	static bool tracking;
	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		return;
	}
	lv_event_code_t code = lv_event_get_code(e);
	if (code == LV_EVENT_PRESSED) {
		lv_indev_get_point(indev, &start);
		tracking = !flipping;
		return;
	}
	if (!tracking) {
		return;
	}
	lv_point_t p;
	lv_indev_get_point(indev, &p);
	if (code == LV_EVENT_PRESSING) {
		if (!sheet_dragging) {
			flip_close(false);
			sheet_drag_begin();
		}
		sheet_drag_update(p.y - start.y);
		return;
	}
	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		tracking = false;
		sheet_drag_end();
	}
}

// ---------------------------------------------------------------------------
// the pull that brings the sheet up
// ---------------------------------------------------------------------------

static bool edge_committed;
bool coverflow_is_open(void) { return sheet_open; }
bool coverflow_drag_active(void) { return edge_committed; }

static void edge_committed_clear_cb(void *unused) {
	(void)unused;
	edge_committed = false;
}

static lv_obj_t *held_page;
static bool held_scrollable;
static bool held_chain_ver;

static void page_hold(lv_obj_t *page) {
	held_page = page;
	held_scrollable = lv_obj_is_scrollable(page);
	held_chain_ver = lv_obj_is_scroll_chain_ver(page);
	lv_obj_set_scrollable(page, false);
	lv_obj_set_scroll_chain_ver(page, false);
}

static void page_release(void) {
	if (!held_page) {
		return;
	}
	lv_obj_set_scrollable(held_page, held_scrollable);
	lv_obj_set_scroll_chain_ver(held_page, held_chain_ver);
	held_page = NULL;
}

static void edge_drag_cb(lv_event_t *e) {
	static bool tracking;
	static bool armed;
	static lv_point_t start;
	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		return;
	}
	lv_event_code_t code = lv_event_get_code(e);
	int band = (int)(uintptr_t)lv_event_get_user_data(e);
	if (code == LV_EVENT_PRESSED) {
		page_release();
		lv_indev_get_point(indev, &start);
		tracking = coverflow_enabled() && !sheet_open && start.y >= band;
		armed = false;
		if (tracking) {
			page_hold(lv_event_get_current_target(e));
		}
		return;
	}
	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		page_release();
	}
	if (!tracking) {
		return;
	}
	lv_point_t p;
	lv_indev_get_point(indev, &p);
	int dy = p.y - start.y;
	if (code == LV_EVENT_PRESSING) {
		if (!armed) {
			if (dy >= CF_EDGE_COMMIT_PX) {
				tracking = false;
				page_release();
				return;
			}
			int dx = p.x - start.x;
			int adx = dx < 0 ? -dx : dx;
			if (dy > -CF_EDGE_COMMIT_PX || -dy <= adx) {
				return;
			}
			if (!sheet_drag_begin()) {
				tracking = false;
				page_release();
				return;
			}
			armed = true;
			edge_committed = true;
		}
		sheet_drag_update(dy);
		return;
	}
	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		tracking = false;
		if (armed) {
			armed = false;
			sheet_drag_end();
			lv_async_call(edge_committed_clear_cb, NULL);
		}
	}
}

void coverflow_attach_edge(lv_obj_t *grid, gui_config_t *cfg) {
	if (!grid) {
		return;
	}
	void *band = (void *)(uintptr_t)(cfg->screen_height - CF_EDGE_H);
	lv_obj_add_event_cb(grid, edge_drag_cb, LV_EVENT_PRESSED, band);
	lv_obj_add_event_cb(grid, edge_drag_cb, LV_EVENT_PRESSING, band);
	lv_obj_add_event_cb(grid, edge_drag_cb, LV_EVENT_RELEASED, band);
	lv_obj_add_event_cb(grid, edge_drag_cb, LV_EVENT_PRESS_LOST, band);
}

// ---------------------------------------------------------------------------
// building it
// ---------------------------------------------------------------------------

static void refresh_theme(void) {
	if (title_label) {
		lv_obj_set_style_text_color(title_label, theme()->text_primary, 0);
	}
	if (!sheet_ready) {
		return;
	}
	cf_last_band_valid = false;
	cf_whole_next = true;
	cf_dirty = true;
	cf_ensure_timer();
}

void coverflow_init(gui_config_t *cfg) {
	sheet_h = cfg->screen_height;
	cf_stats_on = getenv("SONIX_FLOW_STATS") != NULL;

	sheet = lv_obj_create(lv_layer_top());
	lv_obj_remove_style_all(sheet);
	lv_obj_add_style(sheet, &theme_style_screen, 0);
	lv_obj_set_size(sheet, cfg->screen_width, cfg->screen_height);
	lv_obj_set_pos(sheet, 0, sheet_h);
	lv_obj_set_scrollable(sheet, false);
	lv_obj_set_hidden(sheet, true);
	lv_obj_set_clickable(sheet, true);
	lv_obj_set_style_bg_color(sheet, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(sheet, LV_OPA_COVER, 0);

	bar_hit = lv_obj_create(sheet);
	lv_obj_remove_style_all(bar_hit);
	lv_obj_set_size(bar_hit, CF_BAR_HIT_W, CF_BAR_HIT_H);
	lv_obj_align(bar_hit, LV_ALIGN_TOP_MID, 0, cfg->top_bar_height + CF_BAR_TOP);
	lv_obj_set_scrollable(bar_hit, false);
	lv_obj_set_clickable(bar_hit, true);
	lv_obj_add_event_cb(bar_hit, bar_drag_cb, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(bar_hit, bar_drag_cb, LV_EVENT_PRESSING, NULL);
	lv_obj_add_event_cb(bar_hit, bar_drag_cb, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(bar_hit, bar_drag_cb, LV_EVENT_PRESS_LOST, NULL);

	lv_obj_t *bar = lv_image_create(bar_hit);
	lv_image_set_src(bar, &icon_control_center_line);
	lv_obj_add_style(bar, &theme_style_icon, 0);
	lv_obj_set_style_image_opa(bar, LV_OPA_60, 0);
	lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);

	int top = cfg->top_bar_height + CF_BAR_TOP + CF_BAR_HIT_H;
	int bottom = 74;
	int height = cfg->screen_height - top - bottom;
	viewport = lv_obj_create(sheet);
	lv_obj_remove_style_all(viewport);
	lv_obj_set_size(viewport, cfg->screen_width, height);
	lv_obj_set_pos(viewport, 0, top);
	lv_obj_set_scrollable(viewport, false);
	lv_obj_set_clickable(viewport, true);
	lv_obj_add_event_cb(viewport, column_drag_cb, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(viewport, column_drag_cb, LV_EVENT_PRESSING, NULL);
	lv_obj_add_event_cb(viewport, column_drag_cb, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(viewport, column_drag_cb, LV_EVENT_PRESS_LOST, NULL);

	flow_w = cfg->screen_width;
	flow_h = height;
	viewport_h = height;
	mid_x = flow_w / 2;
	mid_y = flow_h / 2;

	flow_image = lv_image_create(viewport);
	lv_obj_set_pos(flow_image, 0, 0);
	lv_obj_set_size(flow_image, flow_w, flow_h);
	lv_obj_set_event_bubble(flow_image, true);

	title_label = lv_label_create(sheet);
	lv_obj_set_width(title_label, cfg->screen_width - 2 * cfg->padding);
	lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(title_label, &font_ui_24, 0);
	scrolltext_apply(title_label);
	lv_obj_align(title_label, LV_ALIGN_BOTTOM_MID, 0, -34);

	empty_label = lv_label_create(sheet);
	lv_label_set_long_mode(empty_label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(empty_label, cfg->screen_width - 2 * cfg->padding);
	lv_obj_set_style_text_align(empty_label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_style(empty_label, &theme_style_text_dim, 0);
	lv_label_set_text(empty_label, tr("library_empty_note"));
	lv_obj_align(empty_label, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_hidden(empty_label, true);

	back_veil = lv_obj_create(sheet);
	lv_obj_remove_style_all(back_veil);
	lv_obj_set_size(back_veil, lv_pct(100), lv_pct(100));
	lv_obj_set_style_bg_color(back_veil, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(back_veil, LV_OPA_60, 0);
	lv_obj_set_scrollable(back_veil, false);
	lv_obj_set_clickable(back_veil, true);
	lv_obj_set_hidden(back_veil, true);
	lv_obj_add_event_cb(back_veil, back_veil_clicked_cb, LV_EVENT_CLICKED, NULL);

	back_card = lv_obj_create(back_veil);
	lv_obj_add_style(back_card, &theme_style_card, 0);
	lv_obj_set_size(back_card, CF_BACK_W, CF_BACK_H_MIN);
	theme_set_radius(back_card, CF_BACK_RADIUS, 0);
	lv_obj_set_style_border_width(back_card, 0, 0);
	lv_obj_set_style_outline_width(back_card, 0, 0);
	lv_obj_set_style_shadow_width(back_card, 0, 0);
	lv_obj_set_style_pad_all(back_card, 0, 0);
	lv_obj_align(back_card, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_scrollable(back_card, false);
	lv_obj_set_event_bubble(back_card, false);
	lv_obj_set_clickable(back_card, true);

	back_body = lv_obj_create(back_card);
	lv_obj_remove_style_all(back_body);
	lv_obj_set_width(back_body, CF_BACK_BODY_W);
	lv_obj_set_height(back_body, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(back_body, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(back_body, 0, 0);
	lv_obj_align(back_body, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_scrollable(back_body, false);
	lv_obj_set_event_bubble(back_body, true);

	back_title = lv_label_create(back_body);
	lv_label_set_long_mode(back_title, LV_LABEL_LONG_DOT);
	lv_obj_set_width(back_title, lv_pct(100));
	lv_obj_add_style(back_title, &theme_style_text, 0);
	lv_obj_set_style_text_font(back_title, &font_ui_24_bold, 0);

	back_sub = lv_label_create(back_body);
	lv_label_set_long_mode(back_sub, LV_LABEL_LONG_DOT);
	lv_obj_set_width(back_sub, lv_pct(100));
	lv_obj_add_style(back_sub, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(back_sub, &font_ui_18, 0);
	lv_obj_set_style_pad_top(back_sub, 2, 0);
	lv_obj_set_style_pad_bottom(back_sub, 12, 0);

	back_list = lv_obj_create(back_body);
	lv_obj_remove_style_all(back_list);
	lv_obj_set_width(back_list, lv_pct(100));
	lv_obj_set_height(back_list, LV_SIZE_CONTENT);
	lv_obj_set_style_max_height(back_list, CF_BACK_LIST_MAX, 0);
	lv_obj_set_flex_flow(back_list, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(back_list, 0, 0);
	lv_obj_set_scroll_dir(back_list, LV_DIR_VER);
	lv_obj_set_scrollbar_mode(back_list, LV_SCROLLBAR_MODE_OFF);

	tick_timer = lv_timer_create(tick_cb, 4, NULL);
	lv_timer_pause(tick_timer);

	refresh_theme();
	theme_register_refresh(refresh_theme);
	coverloader_start();
	sleeves_set_cache_dir(NULL);
	sleeves_start();
}
