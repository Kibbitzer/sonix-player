#include "miniplayer.h"

#include <string.h>

#include "lvgl/lvgl.h"

#include "src/gui/flappybird/flappybird.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/gearboy/gearboyplay.h"
#include "src/gui/library/medialist.h"
#include "src/gui/library/imageview.h"
#include "src/gui/library/textview.h"
#include "src/gui/ebook/ebookreader.h"
#include "src/gui/nowplaying/cover.h"
#include "src/gui/shell/volume_overlay.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/settings/rageos.h"
#include "src/gui/settings/language.h"
#include "src/gui/settings/screensaver.h"
#include "src/gui/settings/screensavergrid.h"
#include "src/gui/settings/timeset.h"
#include "src/gui/shell/confirm.h"
#include "src/gui/shell/gridpage.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/main_menu.h"
#include "src/gui/shell/motion.h"
#include "src/gui/shell/popover.h"
#include "src/gui/shell/powermenu.h"
#include "src/gui/shell/quickpanel.h"
#include "src/gui/shell/theme.h"
#include "src/gui/streaming/ytmpage.h"
#include "src/system/gearboy/gearboy.h"
#include "src/system/gba/gba.h"
#include "src/system/device/power.h"
#include "src/system/playback/device_state.h"
#include "src/system/streaming/radio.h"
#include "src/system/streaming/ytmcache.h"

#define MINI_HEIGHT 72
#define MINI_ANIM_MS 180
#define MINI_EASE_TICK_MS 16
#define MINI_TICK_MS 200
#define MINI_MAX_SCROLLS 192

typedef struct {
	lv_obj_t *obj;
	int base;
	int applied;
} scroll_inset_t;

static lv_obj_t *panel;
static lv_obj_t *bg;
static lv_obj_t *veil;
static lv_obj_t *title_label;
static lv_obj_t *play_btn;
static lv_obj_t *play_icon;
static lv_timer_t *tick_timer;
static lv_timer_t *home_ease_timer;
static int screen_w, screen_h, margin;
static int target_y;
static int home_inset;
static int home_ease_from, home_ease_to;
static int panel_ease_from, panel_ease_to;
static uint32_t home_ease_started;
static bool home_ease_active;
static bool visible;
static bool has_track;
static bool has_backdrop;
static char shown_title[320];
static const lv_image_dsc_t *shown_glyph;
static const lv_image_dsc_t *shown_backdrop;
static uint32_t backdrop_fg;
static bool colours_dirty;
static lv_obj_t *layout_home_screen;

static scroll_inset_t scrolls[MINI_MAX_SCROLLS];
static int scroll_count;

static void miniplayer_apply_insets(void) {
	int inset = miniplayer_inset_h();
	for (int i = 0; i < scroll_count; i++) {
		int want = scrolls[i].base + inset;
		if (scrolls[i].applied == want) {
			continue;
		}
		lv_obj_set_style_pad_bottom(scrolls[i].obj, want, 0);
		scrolls[i].applied = want;
	}
}

bool miniplayer_enabled(void) { return rageos_feature_get(RAGEOS_FEATURE_MINI_PLAYER); }

int miniplayer_inset_h(void) {
	if (!miniplayer_enabled()) {
		return 0;
	}
	return home_inset;
}

static bool onboarding_open(void) {
	// "Needed" only means the question was never answered. On the simulator
	// there is no RTC so the clock is never set, and on a device without backup
	// power it can stay unset for the whole session: using those flags here
	// would hide the bar forever, even after the panels were dismissed. The
	// clock panel is the only setup page that can be up while a track plays
	// (it also opens from Settings), so check whether it is actually on screen.
	return timeset_is_open();
}

static bool blocked(void) {
	if (player_sheet_is_open() || !power_screen_is_on()) {
		return true;
	}
	if (quickpanel_is_open() || popover_is_open() || confirm_is_open() || gui_popup_visible() ||
		gui_modal_visible() || powermenu_is_open() || volume_overlay_is_visible()) {
		return true;
	}
	if (screensaver_is_visible() || screensavergrid_is_visible() || gearboy_running() || gba_running()) {
		return true;
	}
	if (onboarding_open()) {
		return true;
	}
	lv_obj_t *active = lv_screen_active();
	// The bar belongs on the track lists and on Home -- album, playlist and
	// artist tracks all live on medialist_tracks_screen. The music menu, name
	// lists, the artist's album list, the playlist browser and every other
	// page keep it hidden. YouTube Music keeps its own lists on ytm_list_screen
	// and its home on ytm_screen, so those are the track lists for a YTM track.
	if (active == medialist_tracks_screen || active == main_menu_screen) {
		return false;
	}
	if (active == ytm_list_screen || active == ytm_screen) {
		device_state_t state;
		device_state_get(&state);
		return !(state.current_file[0] && ytmcache_owns(state.current_file));
	}
	return true;
}

// Average colour of the RGB565 backdrop, sampled sparsely. Used only to pick a
// legible veil and ink pair; keeps the GUI thread off a full pixel walk.
static uint32_t backdrop_average_rgb(const lv_image_dsc_t *dsc) {
	if (!dsc || !dsc->data || dsc->header.cf != LV_COLOR_FORMAT_RGB565 || dsc->header.w == 0 ||
		dsc->header.h == 0) {
		return 0;
	}
	int w = (int)dsc->header.w;
	int h = (int)dsc->header.h;
	int stride = (int)dsc->header.stride / 2;
	int step_x = w > 16 ? w / 16 : 1;
	int step_y = h > 16 ? h / 16 : 1;
	const uint16_t *px = (const uint16_t *)dsc->data;
	uint32_t r = 0, g = 0, b = 0, n = 0;
	for (int y = 0; y < h; y += step_y) {
		for (int x = 0; x < w; x += step_x) {
			uint16_t p = px[(size_t)y * (size_t)stride + (size_t)x];
			r += (uint32_t)(((p >> 11) & 0x1F) * 255 / 31);
			g += (uint32_t)(((p >> 5) & 0x3F) * 255 / 63);
			b += (uint32_t)((p & 0x1F) * 255 / 31);
			n++;
		}
	}
	if (!n) {
		return 0;
	}
	return ((r / n) << 16) | ((g / n) << 8) | (b / n);
}

static void apply_panel_colours(void) {
	if (!panel) {
		return;
	}
	lv_obj_set_style_bg_color(panel, theme()->surface, 0);
	lv_color_t fg;
	if (has_backdrop) {
		fg = backdrop_fg == 0x000000u ? lv_color_black() : lv_color_white();
		lv_color_t veil_col = backdrop_fg == 0x000000u ? lv_color_white() : lv_color_black();
		lv_obj_set_style_bg_color(veil, veil_col, 0);
		lv_obj_set_style_bg_opa(veil, LV_OPA_60, 0);
	} else {
		fg = theme()->text_primary;
		lv_obj_set_style_bg_opa(veil, LV_OPA_TRANSP, 0);
	}
	if (title_label) {
		lv_obj_set_style_text_color(title_label, fg, 0);
	}
	if (play_icon) {
		lv_obj_set_style_image_recolor(play_icon, has_backdrop ? fg : theme()->accent, 0);
		lv_obj_set_style_image_recolor_opa(play_icon, LV_OPA_COVER, 0);
	}
}

static void home_layout_sync(bool force) {
	lv_obj_t *active = lv_screen_active();
	if (active != main_menu_screen) {
		layout_home_screen = NULL;
		return;
	}
	if (!force && layout_home_screen == active) {
		return;
	}
	layout_home_screen = active;
	main_menu_refresh();
}

static void home_ease_apply(int inset, int panel_y, bool panel_hidden) {
	home_inset = inset;
	if (panel) {
		lv_obj_set_y(panel, panel_y);
		lv_obj_set_hidden(panel, panel_hidden);
	}
	gridpage_home_inset_apply();
	miniplayer_apply_insets();
}

static void home_ease_finish(void) {
	home_ease_active = false;
	if (home_ease_timer) {
		lv_timer_pause(home_ease_timer);
	}
	home_ease_apply(home_ease_to, panel_ease_to, !visible);
}

static void home_ease_tick_cb(lv_timer_t *timer) {
	(void)timer;
	if (!home_ease_active) {
		if (home_ease_timer) {
			lv_timer_pause(home_ease_timer);
		}
		return;
	}
	uint32_t elapsed = lv_tick_elaps(home_ease_started);
	if (elapsed >= MINI_ANIM_MS) {
		home_ease_finish();
		return;
	}
	int inset = home_miniplayer_ease_step(home_ease_from, home_ease_to, (int)elapsed, MINI_ANIM_MS);
	int y = home_miniplayer_ease_step(panel_ease_from, panel_ease_to, (int)elapsed, MINI_ANIM_MS);
	home_inset = inset;
	if (panel) {
		lv_obj_set_y(panel, y);
	}
	gridpage_home_inset_apply();
	miniplayer_apply_insets();
}

static void home_ease_start(int inset_to, int panel_to) {
	bool snap = !motion_enabled() || !power_screen_is_on();
	home_ease_to = inset_to;
	panel_ease_to = panel_to;
	if (snap) {
		home_ease_active = false;
		if (home_ease_timer) {
			lv_timer_pause(home_ease_timer);
		}
		home_ease_apply(inset_to, panel_to, !visible);
		return;
	}
	home_ease_from = home_inset;
	panel_ease_from = panel ? lv_obj_get_y(panel) : screen_h;
	home_ease_started = lv_tick_get();
	home_ease_active = true;
	if (!home_ease_timer) {
		home_ease_timer = lv_timer_create(home_ease_tick_cb, MINI_EASE_TICK_MS, NULL);
	}
	lv_timer_resume(home_ease_timer);
	lv_timer_set_period(home_ease_timer, MINI_EASE_TICK_MS);
}

static void hide_panel(void) {
	if (!panel || !visible) {
		return;
	}
	visible = false;
	home_ease_start(0, screen_h);
}

static void show_panel(void) {
	if (!panel || visible) {
		return;
	}
	visible = true;
	lv_obj_set_hidden(panel, false);
	if (!home_ease_active) {
		lv_obj_set_y(panel, screen_h);
	}
	// The bar is the oldest child of the top layer, so any full-screen overlay
	// created after it (a first-boot panel, a veil left showing, a modal) would
	// cover it even though visible is true. Raise it above them on every show.
	lv_obj_move_foreground(panel);
	home_ease_start(MINI_HEIGHT, target_y);
}

void miniplayer_cover_release(void) {
	shown_backdrop = NULL;
	if (bg) {
		lv_image_set_src(bg, NULL);
		lv_obj_set_hidden(bg, true);
	}
	if (veil) {
		lv_obj_set_hidden(veil, true);
	}
	has_backdrop = false;
	colours_dirty = true;
}

void miniplayer_refresh(void) {
	if (!panel) {
		return;
	}

	device_state_t state;
	device_state_get(&state);
	has_track = state.live || state.current_file[0] != 0;
	if (tick_timer) {
		bool paused = lv_timer_get_paused(tick_timer);
		if (has_track && paused) {
			lv_timer_resume(tick_timer);
		} else if (!has_track && !paused) {
			lv_timer_pause(tick_timer);
		}
	}

	bool show = false;
	if (has_track && miniplayer_enabled() && !blocked() &&
		(player_sheet_is_minimized() || lv_screen_active() == main_menu_screen)) {
		show = true;
	}

	if (show) {
		const char *title;
		if (state.live) {
			title = state.metadata.title;
		} else {
			const char *slash = strrchr(state.current_file, '/');
			title = state.metadata.title[0] ? state.metadata.title : (slash ? slash + 1 : state.current_file);
		}
		if (!title) {
			title = "";
		}
		// The bar is one line: a newline in the tag would still break it, so
		// flatten control breaks before handing the text to the label.
		char next_title[sizeof(shown_title)];
		size_t n = 0;
		for (const char *p = title; *p && n < sizeof(next_title) - 1; p++) {
			char c = *p;
			next_title[n++] = (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
		}
		next_title[n] = '\0';
		if (strcmp(next_title, shown_title) != 0) {
			memcpy(shown_title, next_title, n + 1);
			lv_label_set_text(title_label, shown_title);
		}

		bool metro = main_menu_icon_theme() == ICON_THEME_METRO;
		const lv_image_dsc_t *glyph;
		if (state.live && state.status == AUDIO_STATUS_PLAYING) {
			glyph = metro ? &icon_metro_stop : &icon_stop;
		} else if (state.status == AUDIO_STATUS_PLAYING) {
			glyph = metro ? &icon_metro_pause : &icon_pause;
		} else {
			glyph = metro ? &icon_metro_play : &icon_play;
		}
		if (glyph != shown_glyph) {
			shown_glyph = glyph;
			lv_image_set_src(play_icon, glyph);
		}
		bool connecting = state.live && radio_is_connecting();
		if (lv_obj_has_state(play_btn, LV_STATE_DISABLED) != connecting) {
			if (connecting) {
				lv_obj_add_state(play_btn, LV_STATE_DISABLED);
			} else {
				lv_obj_remove_state(play_btn, LV_STATE_DISABLED);
			}
		}

		const lv_image_dsc_t *backdrop = player_backdrop_image();
		if (backdrop != shown_backdrop) {
			shown_backdrop = backdrop;
			has_backdrop = backdrop != NULL;
			if (backdrop) {
				backdrop_fg = cover_accent_foreground(backdrop_average_rgb(backdrop));
			}
			lv_image_set_src(bg, backdrop);
			lv_obj_set_hidden(bg, !has_backdrop);
			lv_obj_set_hidden(veil, !has_backdrop);
			colours_dirty = true;
		}
		if (colours_dirty) {
			colours_dirty = false;
			apply_panel_colours();
		}
		show_panel();
	} else {
		hide_panel();
	}
	home_layout_sync(false);
}

static void scroll_deleted_cb(lv_event_t *e) {
	lv_obj_t *obj = (lv_obj_t *)lv_event_get_current_target(e);
	for (int i = 0; i < scroll_count; i++) {
		if (scrolls[i].obj != obj) {
			continue;
		}
		for (int j = i; j < scroll_count - 1; j++) {
			scrolls[j] = scrolls[j + 1];
		}
		scroll_count--;
		return;
	}
}

void miniplayer_attach_scroll(lv_obj_t *obj) {
	if (!obj) {
		return;
	}
	for (int i = 0; i < scroll_count; i++) {
		if (scrolls[i].obj == obj) {
			return;
		}
	}
	if (scroll_count >= MINI_MAX_SCROLLS) {
		return;
	}
	scroll_inset_t *s = &scrolls[scroll_count++];
	s->obj = obj;
	s->base = lv_obj_get_style_pad_bottom(obj, LV_PART_MAIN);
	s->applied = s->base;
	lv_obj_add_event_cb(obj, scroll_deleted_cb, LV_EVENT_DELETE, NULL);
	miniplayer_apply_insets();
}

void miniplayer_scroll_set_base(lv_obj_t *obj, int base) {
	if (!obj) {
		return;
	}
	for (int i = 0; i < scroll_count; i++) {
		if (scrolls[i].obj == obj) {
			scrolls[i].base = base;
			miniplayer_apply_insets();
			return;
		}
	}
}

bool miniplayer_is_visible(void) { return visible && miniplayer_enabled(); }

static void visibility_tick_cb(lv_timer_t *timer) {
	(void)timer;
	if (has_track) {
		miniplayer_refresh();
	}
}

static void panel_press_cb(lv_event_t *e);

static void play_clicked_cb(lv_event_t *e) {
	lv_event_stop_bubbling(e);
	player_key_play_pause();
	miniplayer_refresh();
}

static void miniplayer_theme_refresh(void) {
	colours_dirty = true;
	miniplayer_refresh();
}

void miniplayer_init(gui_config_t *cfg) {
	screen_w = (int)cfg->screen_width;
	screen_h = (int)cfg->screen_height;
	margin = cfg->padding > 0 ? cfg->padding : 12;
	target_y = screen_h - MINI_HEIGHT;

	panel = lv_obj_create(lv_layer_top());
	lv_obj_set_size(panel, screen_w, MINI_HEIGHT);
	lv_obj_set_pos(panel, 0, screen_h);
	lv_obj_set_style_bg_color(panel, theme()->surface, 0);
	lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(panel, 0, 0);
	lv_obj_set_style_shadow_width(panel, 0, 0);
	lv_obj_set_style_pad_all(panel, 0, 0);
	lv_obj_set_style_clip_corner(panel, true, 0);
	lv_obj_set_style_radius(panel, 0, 0);
	lv_obj_set_scrollable(panel, false);
	lv_obj_set_clickable(panel, true);
	lv_obj_set_hidden(panel, true);

	bg = lv_image_create(panel);
	lv_obj_set_size(bg, lv_pct(100), lv_pct(100));
	lv_obj_center(bg);
	lv_image_set_inner_align(bg, LV_IMAGE_ALIGN_COVER);
	lv_obj_set_clickable(bg, false);
	lv_obj_set_hidden(bg, true);

	veil = lv_obj_create(panel);
	lv_obj_set_size(veil, lv_pct(100), lv_pct(100));
	lv_obj_center(veil);
	lv_obj_set_style_bg_color(veil, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(veil, LV_OPA_60, 0);
	lv_obj_set_style_border_width(veil, 0, 0);
	lv_obj_set_style_shadow_width(veil, 0, 0);
	lv_obj_set_style_pad_all(veil, 0, 0);
	theme_set_radius(veil, 0, 0);
	lv_obj_set_scrollable(veil, false);
	lv_obj_set_clickable(veil, false);
	lv_obj_set_hidden(veil, true);

	int btn_size = MINI_HEIGHT - 12;
	play_btn = lv_btn_create(panel);
	lv_obj_set_size(play_btn, btn_size, btn_size);
	lv_obj_align(play_btn, LV_ALIGN_RIGHT_MID, -margin, 0);
	lv_obj_set_style_bg_opa(play_btn, 0, 0);
	lv_obj_set_style_border_width(play_btn, 0, 0);
	lv_obj_set_style_shadow_width(play_btn, 0, 0);
	lv_obj_set_style_pad_all(play_btn, 0, 0);
	theme_set_radius(play_btn, LV_RADIUS_CIRCLE, 0);
	lv_obj_add_event_cb(play_btn, play_clicked_cb, LV_EVENT_CLICKED, NULL);

	play_icon = lv_image_create(play_btn);
	lv_image_set_src(play_icon, &icon_play);
	lv_obj_center(play_icon);

	title_label = lv_label_create(panel);
	lv_obj_set_width(title_label, screen_w - margin * 2 - btn_size - margin * 2 - 8);
	lv_label_set_long_mode(title_label, LV_LABEL_LONG_DOT);
	lv_obj_set_style_text_font(title_label, &font_ui_22, 0);
	// One line, always. LV_LABEL_LONG_DOT wraps before it truncates, and with
	// the height left to content a long title grows to two lines.
	lv_obj_set_height(title_label, lv_font_get_line_height(&font_ui_22));
	lv_obj_set_style_text_color(title_label, theme()->text_primary, 0);
	lv_obj_align(title_label, LV_ALIGN_LEFT_MID, margin, 0);

	lv_obj_add_event_cb(panel, panel_press_cb, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(panel, panel_press_cb, LV_EVENT_PRESSING, NULL);
	lv_obj_add_event_cb(panel, panel_press_cb, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(panel, panel_press_cb, LV_EVENT_PRESS_LOST, NULL);

	tick_timer = lv_timer_create(visibility_tick_cb, MINI_TICK_MS, NULL);
	lv_timer_pause(tick_timer);

	colours_dirty = true;
	theme_register_refresh(miniplayer_theme_refresh);
	player_add_cover_release_cb(miniplayer_cover_release);
}

// Tap reopens the player; an upward swipe does the same. Tracking on the panel
// itself rather than a CLICKED handler avoids a swipe also firing the tap.
static void panel_press_cb(lv_event_t *e) {
	static lv_point_t start;
	static bool tracking;
	static bool swiped;
	lv_event_code_t code = lv_event_get_code(e);
	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		return;
	}
	if (code == LV_EVENT_PRESSED) {
		lv_indev_get_point(indev, &start);
		tracking = true;
		swiped = false;
		return;
	}
	if (!tracking) {
		return;
	}
	lv_point_t p;
	lv_indev_get_point(indev, &p);
	int dx = p.x - start.x;
	int dy = p.y - start.y;
	if (code == LV_EVENT_PRESSING) {
		if (dy < -10 && -dy > (dx < 0 ? -dx : dx)) {
			swiped = true;
		}
		return;
	}
	if (code == LV_EVENT_RELEASED) {
		tracking = false;
		bool open = (!swiped && dx > -10 && dx < 10 && dy > -10 && dy < 10) || (swiped && dy <= -40);
		if (open) {
			player_sheet_open(true);
		}
		return;
	}
	if (code == LV_EVENT_PRESS_LOST) {
		tracking = false;
	}
}
