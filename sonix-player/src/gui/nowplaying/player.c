#include "player.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "src/gui/library/browser.h"
#include "src/gui/library/audiobookextras.h"
#include "src/gui/nowplaying/chapters.h"
#include "src/gui/nowplaying/cover.h"
#include "src/gui/nowplaying/miniplayer.h"
#include "src/gui/nowplaying/coverloader.h"
#include "src/gui/nowplaying/lyricsearch.h"
#include "src/gui/library/medialist.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/confirm.h"
#include "src/gui/shell/gui.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/popover.h"
#include "src/gui/shell/powermenu.h"
#include "src/gui/shell/quickpanel.h"
#include "src/gui/shell/volume_overlay.h"
#include "src/gui/shell/scrolltext.h"
#include "src/gui/settings/screensaver.h"
#include "src/gui/settings/screensavergrid.h"
#include "src/gui/settings/timeset.h"
#include "src/gui/nowplaying/trackmenu.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/gui/shell/toast.h"
#include "src/gui/shell/topbar.h"
#include "src/system/device/power.h"
#include "src/system/playback/sleeptimer.h"
#include "src/system/gearboy/gearboy.h"
#include "src/system/streaming/radio.h"
#include "src/system/audio/audio.h"
#include "src/system/audio/readahead.h"
#include "src/system/playback/audiobook.h"
#include "src/system/playback/device_state.h"
#include "src/system/remote/airplay.h"
#include "src/system/remote/dlna.h"
#include "src/system/bluetooth/btreceiver.h"
#include "src/system/core/config.h"
#include "src/system/core/lang.h"
#include "src/system/library/library.h"
#include "src/system/library/lrclib.h"
#include "src/system/library/lyrics.h"
#include "src/system/device/led.h"
#include "src/system/playback/playlist.h"
#include "src/system/streaming/podcast.h"
#include "src/system/streaming/podcastcache.h"
#include "src/system/streaming/podcastsubs.h"
#include "src/system/streaming/podcaststate.h"
#include "src/system/streaming/qobuzcache.h"
#include "src/system/streaming/qobuzsync.h"
#include "src/system/streaming/tidalcache.h"
#include "src/system/streaming/tidalsync.h"
#include "src/system/streaming/ytm.h"
#include "src/system/streaming/ytmcache.h"
#include "src/system/streaming/ytmsync.h"
#include "src/system/core/utils.h"
#include "src/system/audio/waveform.h"
#include "src/system/net/wifi.h"

#include "lvgl/src/core/lv_obj_event_private.h"
#include "lvgl/lvgl.h"

lv_obj_t *player_screen;

static lv_obj_t *player_menu;
static lv_obj_t *play_btn;
static lv_obj_t *play_btn_icon;
static lv_obj_t *song_title_label;
static lv_obj_t *song_artist_label;
static lv_obj_t *format_label; // "16/44.1 FLAC", right of the artist line
static lv_obj_t *fav_btn_obj;  // the button it sits on, hidden on a book
static lv_obj_t *controls_row; // transport row: where the ellipsis lives, and the star in Studio
static lv_obj_t *fav_btn_icon; // the star above it

static void update_fav_button(void);
static void update_speed_button(void);
static void update_format_label(const device_state_t *state);
static void update_repeat_button(void);
static const cover_image_t *player_ink_backdrop(void);
static void update_qobuz_badge(void);
static void queue_btn_sync(void);
static void place_source_badges(void);
static int top_right_badge_inset(void);
static lv_obj_t *lyrics_find_btn;
static void cover_tap_cancel(void);
static void alt_art_overlays_hide(bool hide);
static bool alt_lyrics_art_hidden(void);

// The colour the chrome on this page is drawn in: the theme's accent normally,
// and the sleeve's own while the alternative layout is up. Everything else on
// that layout takes its colour from the record -- the pills, the star's disc,
// the shape of the track -- and a blue play button in the middle of it was the
// one thing that still belonged to some other page.
static lv_color_t chrome_accent(void);
static lv_obj_t *progress_slider;
static lv_obj_t *elapsed_label; // start of the track, under the left end of the bar
static lv_obj_t *remaining_label; // end of the track, under the right end
// Where this track sits in the queue, between the two clocks: the row under the
// bar had an empty middle and the question -- how much of this is left -- is the
// same one the clocks answer.
static lv_obj_t *queue_position_label;
static lv_obj_t *repeat_btn_icon;
static lv_obj_t *prev_icon; // static so the over-cover recolor can reach them
static lv_obj_t *next_icon;
static lv_timer_t *progress_slider_timer;

// Runs only while a sleep timer is counting, which is the only time there is
// anything to ask. Paused otherwise, so an option nobody switched on does not
// wake the main loop once a second all night.
static lv_timer_t *sleep_timer;

// Where playback was when the poll last asked, and when that was. The tick is
// lv_tick_get()'s, which is the same clock the timer is driven by.
static lv_timer_t *smooth_timer;
static bool sheet_open; // the player panel is the page on show
static bool sheet_minimized; // closed by the user (back/close/swipe-down), not by menus

// "Always show the status bar" (Settings > Appearance): the bar stays up over
// the player too. Over the picture that runs to the top edge -- Standard and
// Waveform -- it blurs and dims what lies under it as it is drawn, like the
// block behind the controls; Studio, whose whole background is that blurred
// picture already, moves down under it instead, the chevron and the heading
// with it (back_btn_player_below_bar).
static bool bar_always;
static int bar_height; // the status bar's, from the config
static void bar_over_player_update(void);
static double progress_anchor_secs;
static uint32_t progress_anchor_tick;
static bool progress_running;

// The smoothing runs only while there is a bar moving on a sheet that can be
// seen: sixteen wake-ups a second for a panel that is closed or dark are pure
// drain. Asked again by every poll, which is how it comes back after a wake,
// and at every opening and closing of the sheet.
static void smooth_timer_sync(void) {
	if (!smooth_timer) {
		return;
	}
	if (progress_running && sheet_open && power_screen_is_on()) {
		lv_timer_resume(smooth_timer);
	} else {
		lv_timer_pause(smooth_timer);
	}
}

// How often the UI reconciles itself against the playback thread. It polls
// slowly rather than not at all while stopped: the audio thread can report
// STOPPED for a moment in the middle of a track change, and a UI that stopped
// polling on that reading would stay frozen until the next touch.
#define POLL_PERIOD_PLAYING_MS 500
#define POLL_PERIOD_IDLE_MS 2000

// How far past their 56 px the buttons at the two ends of the transport row
// take a tap. Upwards and downwards the 84 px row still clips it; sideways the
// previous and next buttons start about 50 px further in, so 20 reaches
// neither.
#define CORNER_BTN_EXT_CLICK 20

// How often the progress display is carried forward between polls.
//
// The poll asks the playback thread where it is, and half a second is as often
// as that is worth asking. But half a second is also how long the bar and the
// shape of the track stood still before jumping, and a bar that moves twice a
// second reads as a bar that is broken.
//
// So the position between polls is worked out from the clock instead of being
// asked for -- playback runs in real time, so the arithmetic is exact -- and
// the drawing happens only when it would actually differ by a pixel. On a
// four-minute track that is about twice a second for each of the two, out of
// sixteen chances; the rest of the ticks cost a subtraction and a comparison.
#define SMOOTH_PERIOD_MS 60

// How many fast polls to keep running after playback stops, so the queue gets
// its chance to start the next track before the timer relaxes.
#define POLLS_FAST_AFTER_STOP 4

static int polls_since_stop = POLLS_FAST_AFTER_STOP;

// Height the controls block needs for its two lines of text, the bar, the
// clocks and the buttons. Only used as a floor on screens too short to fit a
// full-width square cover on top of it.
#define PLAYER_MENU_MIN_HEIGHT 210

// The controls block as the R3 Pro II has it, 720 - 480. A taller panel (the
// R1's 800) spreads what it has over the rows rather than leaving it empty
// above and below them: a fifth to each end and a fifth to each of the three
// gaps between the four rows.
#define PLAYER_MENU_REF_HEIGHT 240
#define PLAYER_MENU_PAD_VER 10
#define PLAYER_MENU_GAP 12

// Studio keeps only the bar, the clocks and the transport in the controls
// block, pushed to the bottom, with the gaps between them the standard
// arrangement has; the panel with the sleeve takes the rest of the screen
// above them. This is their height at PLAYER_MENU_GAP; a taller panel adds
// what its wider gaps take.
#define STUDIO_CONTROLS_H 172

// Album art: an image on top of a placeholder panel. The panel is always
// there, so the layout doesn't jump between a track that has a cover and one
// that doesn't -- the image is simply hidden in the latter case.
static lv_obj_t *cover_panel;
static lv_obj_t *cover_art_clip; // Alternate cover crop wrapper (rounded corners)
static lv_obj_t *cover_img;
static lv_obj_t *cover_placeholder_icon;
static lv_obj_t *panel_edge; // invisible strip at the top: pulls down the control centre
static lv_obj_t *queue_btn;
static lv_obj_t *queue_btn_icon;
static int player_padding;

// Live mode (internet radio). A stream is not a track: it cannot be paused,
// skipped or seeked, and it has no position and no length. Rather than leave
// controls on screen that would do nothing, the ones that make no sense are
// hidden and the play button becomes a stop button. These are kept so
// apply_live_mode() can reach them.
static lv_obj_t *prev_btn_obj;
static lv_obj_t *next_btn_obj;
static lv_obj_t *more_btn_obj;
static lv_obj_t *more_btn_icon; // ellipsis on a track, chapters on a book
static lv_obj_t *repeat_btn_obj;
static lv_obj_t *speed_btn_obj;	 // stands in the repeat button's place on a book
static lv_obj_t *speed_btn_icon;
static lv_obj_t *below_slider_obj; // the two clocks under the bar
// How far the four source marks keep from the corner of the artwork they
// share. One number, because they replace each other in that corner and a
// difference between them would read as the mark jumping.
#define BADGE_INSET 14
#define LYRICS_FIND_BTN 56

// Where the marks sit over the artwork: in its corner, under the status bar
// when the bar stays up.
static int badge_top(void) { return BADGE_INSET + (bar_always ? bar_height : 0); }

static lv_obj_t *live_badge;	   // live indicator, top right over the artwork
static lv_obj_t *qobuz_badge;	   // the Qobuz mark, in the same corner
static lv_obj_t *tidal_badge;	   // and the Tidal one, over it: only one ever shows
static lv_obj_t *podcast_badge;	   // and the podcast one, third in the same place
static lv_obj_t *ytm_badge;		   // and the YouTube Music one, in the same corner

// The YouTube Music mark shares the line of the back and lyrics buttons on the
// right edge, centred on their centre line instead of sitting above it.
static void ytm_badge_place(void) {
	if (!ytm_badge) {
		return;
	}
	lv_obj_align(ytm_badge, LV_ALIGN_TOP_RIGHT, -top_right_badge_inset(),
				 back_btn_centre_y() - (int32_t)icon_ytm_badge.header.h / 2);
}
static bool live_mode;
static bool live_transport_hidden; // prev/next taken away on a stream
static bool live_custom_nav;	   // on a station from a list, where they change station

// Audiobook mode. A book is one long file, not a queue of songs: previous and
// next have nothing to move to, and what a listener wants from those two
// buttons is to go back ten seconds because they missed a sentence. So the
// transport becomes a pair of ten-second jumps, the overflow menu becomes the
// chapter list, and the star and the repeat mode -- both of which belong to
// the music library and its queue -- go away rather than sit there doing
// something invisible to a book.
static bool audiobook_mode;
// A podcast is not an audiobook, but the two skip buttons are the same. See
// apply_audiobook_mode(): the rest of the book dressing -- chapters, speed,
// book icon -- stays with books only.
static bool podcast_mode;
static bool audiobook_has_chapters;		 // whether the loaded book is marked up
static int audiobook_skip_shown_back;	 // the two jump sizes the buttons are drawn
static int audiobook_skip_shown_forward; // for, so changing the setting repaints
static bool audiobook_mode_valid;   // false until the first apply, so it paints once
static bool audiobook_metro_shown;	// the mode the transport glyphs were last drawn in

static cover_image_t current_cover;	   // pixels currently referenced by cover_img
static cover_image_t current_backdrop; // upside-down blurred copy behind the controls
static cover_image_t held_backdrop;	   // the previous backdrop, kept on screen while the next
									   // decodes and stays until its layer has faded/slid in
static bool backdrop_fx_active;		   // that layer is animating over the held one
static lv_obj_t *backdrop_next;		   // the incoming backdrop's own layer over the controls
static lv_obj_t *backdrop_held;		   // the outgoing backdrop's layer under it (non-Studio)
static lv_obj_t *studio_bg_next;	   // ... and over Studio's full-screen one
static lv_obj_t *cover_next_img;	   // the neighbour sleeve shown beside cover_img on a drag
static lv_obj_t *studio_cover_next;	   // ... and beside studio_cover
static int cover_box_w, cover_box_h;   // the artwork spans the full screen width
static bool swipe_gestures;            // Settings > Music > Now Playing

// ---------------------------------------------------------------------------
// The two arrangements
//
// Standard is sleeve on top, and under it a block with the title, the star, the
// format, a bar and the transport.
//
// Alternative moves the track's own things onto the sleeve -- the title and
// artist in a pill in one bottom corner, the star in a disc in the other -- and
// turns the progress bar into the shape of the track. Everything it draws takes
// its colour from the sleeve rather than from the theme, which is why it only
// looks like anything at all over artwork.
//
// One set of widgets, moved between parents, and not two pages: the title, the
// star and the transport all have behaviour behind them, and a second copy of
// each would be a second place for that behaviour to be wrong.
// ---------------------------------------------------------------------------

// The progress bar: a thin track, and a knob that is a white ring around a
// smaller circle of the accent colour. The ring is a wide white border over an
// accent-coloured body rather than a second object, so it costs nothing and
// follows the knob on its own.
#define PROGRESS_TRACK_HEIGHT 10 // as thick as every other slider
#define PROGRESS_KNOB_GROW 9	 // how far the knob grows past the track
#define PROGRESS_KNOB_RING 5

// How the shape of the track is drawn, and how much room it gets. The bars are
// wide and well apart with rounded ends rather than a comb of hairlines: at
// this size a hairline is one pixel of a colour that is half background, and
// the whole thing reads as noise.
#define WAVE_HEIGHT 64
#define WAVE_BAR_GAP 3
#define WAVE_MIN_BAR 3	  // a silent column is still a mark, not a hole
#define WAVE_PAST_OPA 255 // the part already played
#define WAVE_TODO_OPA 80  // and the part still to come

// How far the pills and the disc sit in from the corner of the sleeve, and how
// big the disc is.
#define ALT_PAD 16
#define ALT_FAV_SIZE 64
#define ALT_PILL_PAD_H 18 // what a pill keeps to the left and right of its text
#define ALT_PILL_PAD_V 8
// How far past its own edges a transport button takes a press in this
// arrangement: into the gaps between them. The star takes the whole of its disc
// instead (apply_layout()).
#define ALT_EXT_CLICK 14
#define FAV_BTN_W 48
#define FAV_BTN_H 44

// What the sleeve's colour becomes once it has to be painted rather than
// thrown.
//
// album_tone is stretched to full strength (cover_tone_stretched), the way
// cover_dominant_tone() answers for Cover Flow, where it is a light behind the
// record and a light that is not strong is not seen. Poured into a solid pill the same number is a poster
// colour -- which is the complaint. So the hue is kept and everything else is
// pinned: the surface keeps a third of its distance from grey and sits at a
// fixed low brightness, the ink on it is always the same white, and the mark
// the waveform draws keeps rather more colour and a fixed high brightness so it
// still reads over a dark blurred sleeve. Two roles, one hue -- every album
// then looks like the same player rather than like a different skin.
#define ALT_SURFACE_SAT 34	// per cent of the distance from grey kept
#define ALT_SURFACE_LUMA 58 // and where it sits on 0..255
#define ALT_MARK_SAT 72
#define ALT_MARK_LUMA 196

// The setting, and whether it is in force right now.
//
// They are two different things because the alternative arrangement is built
// around a file on the card: the shape of the track comes from decoding it, the
// colour from its sleeve, and the pill in the corner from tags. A radio station
// has no length to draw, a stream from a phone has no file to read ahead of,
// and a Qobuz track is a cache entry that will be gone tomorrow. So the setting
// says what the user wants for their music, and `layout_alt_now` says whether
// what is playing is music of that kind. Everything that draws asks the second.
static player_layout_t layout_choice; // the setting, saved in the config
static bool layout_alt_now;		// and whether the current source can use it
static bool layout_studio_now;	// likewise for the third arrangement
static bool layout_metro_now;	// likewise for Metro, the fourth: the Standard
								// arrangement in the Metro dress (black page,
								// no backdrop, MDI transport), taken whenever
								// Metro is the chosen layout, whatever the
								// global theme is -- and never otherwise, so
								// the other arrangements keep their usual
								// look under a Metro theme too.

// Whether the Metro dress is the one in force. Asked wherever the page's look
// depends on it -- backdrop, slider, transport glyphs, the play disc -- so the
// answer follows the layout setting and not theme_is_metro().
static bool metro_layout_now(void) { return layout_choice == PLAYER_LAYOUT_METRO; }

// Waveform and Studio both put their sharp sleeve over one full-screen blurred
// backdrop, asked for at the shape of the screen (see reload_cover_now()).
static bool full_backdrop_now(void) { return layout_studio_now || layout_alt_now; }

// The shape of the track and the sleeve's colour: up with the alternative
// layout, and kept when the words are shown over it.
static bool layout_wave_now;

static uint32_t album_tone; // the sleeve's colour, 0 when there is no sleeve
// The setting that has the Standard and Studio arrangements wear the sleeve's
// colour as their accent too, as Waveform always does.
static bool cover_accent;
// The derived accent last handed to the theme (0 = none handed over), so a
// cover result that changes nothing emits no theme refresh -- see
// cover_highlight_sync().
static uint32_t cover_highlight_given;

static lv_obj_t *song_text_obj; // the title and artist, wherever they live now
static lv_obj_t *song_side_obj; // the star and the format, likewise
static void align_title_with_star(void);
static lv_obj_t *alt_text_col;	// the two pills, stacked at the foot of the sleeve
static lv_obj_t *alt_title_pill;
static lv_obj_t *alt_artist_pill;
static lv_obj_t *alt_fav_circle;
static lv_obj_t *wave_box;
static lv_obj_t *wave_canvas;
static uint8_t *wave_buf;
static int wave_w; // the buffer's width, which is what the painting must use
static uint8_t wave_bars[WAVEFORM_BARS];
// How many columns of this track's shape are known, from the left: all of them
// once it has been worked out, fewer while the worker is still reading the
// file, and the rest are drawn flat until they arrive.
static int wave_ready;
static int wave_drawn = -1; // where the playhead was, in pixels, when it was drawn
static uint32_t wave_drawn_tone = 1;
static int backdrop_w, backdrop_h;	   // size of the controls block it sits behind
// Studio shows the same blurred copy behind the whole screen, so there it is
// asked for at that shape instead: a picture made for the block behind the
// controls is a third of the height and stretching it up is both distorted and
// coarse. `backdrop_is_studio` is the shape the picture on hand was made at.
static int backdrop_studio_h;
static bool backdrop_is_studio;

static double current_total_length = 0; // cached from the last device_state snapshot, so slider math works between polls
static char progress_label_text[32];

// The stretch of the file the progress bar and its two clocks stand for. The
// whole file, except on a book with chapters when Audiobooks -> Show duration
// is set to the chapter: then only the chapter being listened to, so the bar
// starts empty at every chapter and the right clock is the chapter's length.
// `view_length` is 0 while the length of the file is not known.
static double view_start;
static double view_length;

// True while the controls sit on a loaded cover's dark backdrop. The play
// button wears its white disc there (it has to stand out against artwork);
// on the plain no-cover panel it is flat, like prev and next.
static bool chrome_over_cover;

// The foreground tokens of the Now Playing chrome over its blurred backdrop.
// Chosen from the backdrop's effective luminance (see
// cover_image_luminance()): black or white by the greater WCAG contrast.
// `player_ink_active` is false while no backdrop is up, where callers keep
// the theme / light over-cover colours as before.
static bool player_ink_active;
static uint32_t player_ink_rgb;
static lv_color_t player_ink;
static lv_color_t player_ink_secondary;

// While a station connects, stop, previous and next are greyed out and do
// nothing: the connection is on its way, and pulling it down or starting the
// next one in the middle of it is a tap that only makes the wait longer. The
// side keys and the control centre ask radio_is_connecting() themselves.
static bool connecting_shown;

static void apply_connecting(void) {
	bool connecting = radio_is_connecting();
	if (connecting == connecting_shown) {
		return;
	}
	connecting_shown = connecting;
	lv_obj_t *const buttons[] = {play_btn, prev_btn_obj, next_btn_obj};
	for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
		if (!buttons[i]) {
			continue;
		}
		if (connecting) {
			lv_obj_add_state(buttons[i], LV_STATE_DISABLED);
		} else {
			lv_obj_remove_state(buttons[i], LV_STATE_DISABLED);
		}
	}
}

// Switches the transport between a track and a live stream. Cheap and
// idempotent: called from every now-playing refresh, and does nothing at all
// unless the mode actually changed.
static void apply_live_mode(bool live) {
	// Previous and next go away on a stream, playing or stopped: they would
	// start a local track in place of the station. On a station started from a
	// list -- radio.txt, a country, a search, the starred -- they stay and move
	// along that list, and the bearing under the bar says where in it the
	// station is (see update_queue_position()).
	bool custom_nav = live && radio_can_step();
	bool transport_hidden = live && !custom_nav;

	if (live == live_mode && transport_hidden == live_transport_hidden && custom_nav == live_custom_nav &&
		cover_placeholder_icon) {
		return;
	}
	live_mode = live;
	live_transport_hidden = transport_hidden;
	live_custom_nav = custom_nav;

	// A stream has no queue to look at, no length to scrub and no repeat mode
	// that means anything.
	//
	// Repeat/shuffle goes for a reason worth stating: it is not merely useless
	// on a stream, it is misleading. The mode it cycles belongs to the track
	// queue, so a tap there would silently change what happens to the music
	// the radio interrupted.
	lv_obj_t *const hidden_when_live[] = {more_btn_obj, repeat_btn_obj, progress_slider, elapsed_label,
										  remaining_label};
	for (size_t i = 0; i < sizeof(hidden_when_live) / sizeof(hidden_when_live[0]); i++) {
		if (!hidden_when_live[i]) {
			continue;
		}
		if (live) {
			lv_obj_set_hidden(hidden_when_live[i], true);
		} else {
			lv_obj_set_hidden(hidden_when_live[i], false);
		}
	}
	// The row under the bar stays for a station from a list, for its place in
	// the list and nothing else.
	if (below_slider_obj) {
		if (live && !custom_nav) {
			lv_obj_set_hidden(below_slider_obj, true);
		} else {
			lv_obj_set_hidden(below_slider_obj, false);
		}
	}

	// The shape of the track goes with the bar, and comes back only if the
	// alternative layout is the one up -- it is not in the list above because
	// that list has no idea which arrangement is on screen, and unhiding it in
	// the standard one would leave an empty strip under the title.
	if (wave_box) {
		if (live || !layout_wave_now) {
			lv_obj_set_hidden(wave_box, true);
		} else {
			lv_obj_set_hidden(wave_box, false);
		}
	}

	lv_obj_t *const transport[] = {prev_btn_obj, next_btn_obj};
	for (size_t i = 0; i < sizeof(transport) / sizeof(transport[0]); i++) {
		if (!transport[i]) {
			continue;
		}
		if (transport_hidden) {
			lv_obj_set_hidden(transport[i], true);
		} else {
			lv_obj_set_hidden(transport[i], false);
		}
	}

	if (live_badge) {
		if (live) {
			lv_obj_set_hidden(live_badge, false);
			lv_obj_move_foreground(live_badge);
		} else {
			lv_obj_set_hidden(live_badge, true);
		}
	}
	// The marks share one corner and can never go there together: a live
	// stream does not come from Qobuz.
	if (tidal_badge && live) {
		lv_obj_set_hidden(tidal_badge, true);
	}
	if (podcast_badge && live) {
		lv_obj_set_hidden(podcast_badge, true);
	}
	if (qobuz_badge && live) {
		lv_obj_set_hidden(qobuz_badge, true);
	}
	if (ytm_badge && live) {
		lv_obj_set_hidden(ytm_badge, true);
	}

	// A note means "track", a book means a book, and a station with no artwork
	// gets the radio. Coming back off a stream has to restore whichever of the
	// first two is right, not assume the note.
	if (cover_placeholder_icon) {
		lv_image_set_src(cover_placeholder_icon, live ? &icon_radio_player
									: (audiobook_mode ? &icon_book_headphones : &icon_music_note));
	}
	queue_btn_sync();
}

// Dresses the player for a book or for a track. Cheap and idempotent, like
// apply_live_mode(): called from every now-playing refresh and from the poll,
// and does nothing at all unless the answer changed.
static void apply_audiobook_mode(bool book, bool podcast) {
	// Whether this book is marked up decides what the chapter button does, not
	// whether it is there. A folder book's files are its chapters.
	bool chapters = book && (audiobook_chapter_count() > 0 || audiobook_part_count() > 1);

	// Books and podcasts both get the second-jump buttons, but not the same
	// pair of sizes: a book's forward jump steps over a pause, a podcast's
	// over a half-minute sponsor read. They are two separate settings on two
	// separate pages (podcast settings, and Audiobooks -> change controls).
	//
	// Speed carries over too, as a setting of its own. Nothing else does: a
	// podcast has no chapters, is not a single file, and sits in a real queue
	// of episodes. Chapters and the book icon stay with books.
	bool skips = book || podcast;
	int back = podcast && !book ? podcast_skip_back() : audiobook_skip_back();
	int forward = podcast && !book ? podcast_skip_forward() : audiobook_skip_forward();

	// In the unchanged check too: a layout switch to or from Metro changes no
	// skip size, but it changes which glyphs the buttons wear, and standing
	// still here would leave the other mode's icons up.
	bool metro = metro_layout_now();
	if (audiobook_mode_valid && book == audiobook_mode && podcast == podcast_mode &&
		chapters == audiobook_has_chapters && back == audiobook_skip_shown_back &&
		forward == audiobook_skip_shown_forward && metro == audiobook_metro_shown) {
		return;
	}
	audiobook_mode = book;
	podcast_mode = podcast;
	audiobook_has_chapters = chapters;
	audiobook_skip_shown_back = back;
	audiobook_skip_shown_forward = forward;
	audiobook_mode_valid = true;
	audiobook_metro_shown = metro;

	if (prev_icon) {
		lv_image_set_src(prev_icon, !skips                            ? &icon_skip_back
									: back == AUDIOBOOK_SKIP_HUGE ? &icon_prev_60
									: back == AUDIOBOOK_SKIP_LONG ? &icon_prev_30
																  : &icon_prev_10);
	}
	if (next_icon) {
		lv_image_set_src(next_icon, !skips                               ? &icon_skip_forward
									: forward == AUDIOBOOK_SKIP_HUGE ? &icon_next_60
									: forward == AUDIOBOOK_SKIP_LONG ? &icon_next_30
																	 : &icon_next_10);
	}
	// A book has a menu of its own behind the usual glyph: chapters,
	// bookmarks, summary. On a podcast the same button goes straight to the
	// episodes, the only thing wanted from it, rather than to a menu whose one
	// useful entry would always be picked.
	if (more_btn_icon) {
		lv_image_set_src(more_btn_icon, podcast && !book ? &icon_podcast_episodes : &icon_ellipsis_vertical);
	}
	// Metro wears its own transport glyphs (Material Design Icons, see
	// assets/icons/LICENSE-mdi.txt): the same buttons, the same timed jumps,
	// drawn again here so the selection above stays the one place that knows
	// which job each button has. The podcast-episodes glyph is not transport
	// and keeps its own drawing in both modes.
	if (metro) {
		if (prev_icon) {
			lv_image_set_src(prev_icon, !skips                            ? &icon_metro_skip_previous
									  : back == AUDIOBOOK_SKIP_HUGE ? &icon_metro_prev_60
									  : back == AUDIOBOOK_SKIP_LONG ? &icon_metro_prev_30
																	  : &icon_metro_prev_10);
		}
		if (next_icon) {
			lv_image_set_src(next_icon, !skips                               ? &icon_metro_skip_next
									  : forward == AUDIOBOOK_SKIP_HUGE ? &icon_metro_next_60
									  : forward == AUDIOBOOK_SKIP_LONG ? &icon_metro_next_30
																		  : &icon_metro_next_10);
		}
		if (more_btn_icon && !podcast) {
			lv_image_set_src(more_btn_icon, &icon_metro_dots_vertical);
		}
	}

	// The star and the repeat mode are about the music library and its queue.
	// On a book they are not merely useless: starring would write a row into
	// the music favourites for a file the music library does not index, and
	// the repeat mode would silently change what happens to the queue the book
	// interrupted.
	//
	// On a podcast the star stays but means something else: it follows the
	// podcast, putting it under the subscribed feeds -- the same promise the
	// star makes everywhere, "find this again without searching". Repeat still
	// goes: a queue of episodes is not an album, and looping the last twenty
	// instalments is nothing anybody asks for.
	if (fav_btn_obj) {
		if (book) {
			lv_obj_set_hidden(fav_btn_obj, true);
		} else {
			lv_obj_set_hidden(fav_btn_obj, false);
		}
	}
	if (repeat_btn_obj) {
		if (book || podcast) {
			lv_obj_set_hidden(repeat_btn_obj, true);
		} else {
			lv_obj_set_hidden(repeat_btn_obj, false);
		}
	}

	if (speed_btn_obj) {
		if (book || podcast) {
			lv_obj_set_hidden(speed_btn_obj, false);
			update_speed_button();
		} else {
			lv_obj_set_hidden(speed_btn_obj, true);
		}
	}

	// A book with no artwork gets the book and an episode the microphone, not
	// a musical note -- each the glyph its own page uses, drawn at the size
	// this one is, which is why the podcast row's 40 px copy is not the one
	// named here. Only touched when a station is not up: live mode owns this
	// icon while it is on.
	if (cover_placeholder_icon && !live_mode) {
		const lv_image_dsc_t *mark = book ? &icon_book_headphones : podcast ? &icon_podcast_cover : &icon_music_note;
		lv_image_set_src(cover_placeholder_icon, mark);
	}
	queue_btn_sync();
}

// ---------------------------------------------------------------------------
// Stopping on its own: at the end of a chapter, or after a while
//
// Both live here, in the poll that already runs twice a second, because both
// are questions about where playback has got to -- and neither wants a timer
// of its own that could fire while the book is paused, or after it has been
// swapped for a song.
// ---------------------------------------------------------------------------

// Where the chapter being listened to ends, or 0 when the book has no chapters
// or is on its last one. Worked out per poll rather than remembered, so a jump
// to another chapter is picked up without anything having to be told.
static double current_chapter_end(double position) {
	int index = audiobook_chapter_at(position);
	if (index < 0) {
		return 0;
	}
	double start = 0;
	if (!audiobook_chapter(index + 1, NULL, 0, &start)) {
		return 0; // the last chapter ends where the file does
	}
	return start;
}

static void pause_book_at(double seconds) {
	device_state_seek(seconds);
	if (audio_get_status() == AUDIO_STATUS_PLAYING) {
		audiobook_suppress_rewind_once();
		device_state_toggle_play_pause();
	}
	// Written through: stopping on purpose is exactly the moment somebody puts
	// the player down.
	audiobook_note_position(seconds, 0, true);
}

// Runs on every poll while a book is loaded.
//
// Only the chapter boundary: the sleep timers live in sleeptimer.c, where all
// three behave the same way.
static bool audiobook_auto_stop(const device_state_t *state) {
	if (state->status != AUDIO_STATUS_PLAYING || !audiobook_stop_at_chapter_end()) {
		return false;
	}
	double end = current_chapter_end(state->progress_current_secs);
	if (end > 0 && state->progress_current_secs >= end - 0.5) {
		pause_book_at(end);
		return true;
	}
	return false;
}

// The jump both the on-screen buttons and the side keys make. Clamped at both
// ends: asking for -10 s in the first second means the beginning, and running
// off the end of the file would stop the book instead of moving in it.
static void audiobook_seek_by(double delta, const device_state_t *state) {
	double target = state->progress_current_secs + delta;
	if (target < 0) {
		target = 0;
	}
	double length = state->progress_total_secs > 0 ? state->progress_total_secs : current_total_length;
	if (length > 1.0 && target > length - 1.0) {
		target = length - 1.0;
	}

	device_state_seek(target);
	// Written through immediately: a jump is a deliberate move, and the ten
	// second throttle would lose it if the player were switched off next.
	audiobook_note_position(target, length, true);
}

// Applies a playback status to the play/pause button and the progress timer.
// Called both optimistically (right after a button press, before the audio
// thread has caught up) and from update_progress() every poll, which is what
// keeps the UI from going stale if the track stops on its own.
// Which sleep timer, if any, owns what is playing.
//
// Books and podcasts have their own because they are listened to differently: a
// stretch that is right for falling asleep to music is not the one somebody
// chose for a chapter, and a podcast timer set at bedtime should not be counting
// down over an album the next morning. Everything else the transport plays --
// the card, Tidal, Qobuz -- is one thing and gets one timer.
//
// Three sources are none of them, and for the same reason: they do not go
// through the player's transport at all. The radio, the Game Boy and the
// Bluetooth receiver push their sound out through the external path, and there
// is no pause to give them -- stopping a station is a disconnection, stopping
// the emulator is stopping the game, and stopping the receiver is silence in a
// room where somebody else's phone is still playing. Only the radio ever
// reports playing here; the other two are written down so that it stays true if
// they ever start to.
static sleeptimer_kind_t sleeptimer_kind_playing(void) {
	if (radio_is_active() || gearboy_running() || btreceiver_is_active()) {
		return SLEEPTIMER_COUNT;
	}
	if (audiobook_is_playing()) {
		return SLEEPTIMER_AUDIOBOOK;
	}
	char path[512];
	audio_get_current_file(path, sizeof(path));
	if (podcastcache_is_episode(path)) {
		return SLEEPTIMER_PODCAST;
	}
	return SLEEPTIMER_MUSIC;
}

static void apply_playback_status(audio_status_t status) {
	bool playing = (status == AUDIO_STATUS_PLAYING);

	// The glyph is the accent colour, always: play and pause are the same
	// control in two states. Only the disc under it changes (see
	// set_over_cover): white over artwork and in the dark theme, dark in the
	// light theme when there is no cover to stand out against.
	//
	// On a live stream there is no pause -- stopping and starting again does
	// not resume, it reconnects -- so the button says stop while it is on.
	// Stopped, it goes back to play: the station stays loaded, and pressing
	// it opens a fresh connection to the same one.
	if (metro_layout_now()) {
		lv_image_set_src(play_btn_icon, live_mode ? (playing ? &icon_metro_stop : &icon_metro_play)
												  : (playing ? &icon_metro_pause : &icon_metro_play));
	} else {
		lv_image_set_src(play_btn_icon,
						 live_mode ? (playing ? &icon_stop : &icon_play) : (playing ? &icon_pause : &icon_play));
	}
	lv_obj_set_style_image_recolor(play_btn_icon, chrome_accent(), 0);
	lv_obj_set_style_image_recolor_opa(play_btn_icon, LV_OPA_COVER, 0);

	// Keep polling either way, just less often when nothing is playing. The
	// timer must never be paused here: a track change is briefly reported as
	// STOPPED, and a timer paused on that reading leaves nothing running to
	// correct the progress bar and the play/pause icon.
	//
	// Dropping straight to the slow period on STOPPED is wrong too: the end of
	// a track is reported as STOPPED and the queue only advances on the next
	// poll, so the gap between two tracks would become the slow period, seconds
	// of silence reading as a player that stopped instead of going on. Stay on
	// the fast period for a moment after playback stops, which is exactly the
	// window the handover needs.
	if (playing) {
		polls_since_stop = 0;
	} else if (polls_since_stop < POLLS_FAST_AFTER_STOP) {
		polls_since_stop++;
	}

	bool settling = polls_since_stop < POLLS_FAST_AFTER_STOP;
	lv_timer_set_period(progress_slider_timer, (playing || settling) ? POLL_PERIOD_PLAYING_MS : POLL_PERIOD_IDLE_MS);
	lv_timer_resume(progress_slider_timer);

	// The status bar shows the same state, and told here rather than left to
	// wait for its own five-second poll.
	topbar_refresh_playback();

	// Every route into and out of playing comes through here -- the button, the
	// side keys, the end of a track, a remote, the poll putting the screen back
	// in step with the engine -- so it is the one place the sleep timers can be
	// told without being told twice. It is also the one place that knows what
	// is playing well enough to say which of the three it belongs to.
	sleeptimer_note_playing(playing ? sleeptimer_kind_playing() : SLEEPTIMER_COUNT);
	if (sleep_timer) {
		if (sleeptimer_any_running()) {
			lv_timer_resume(sleep_timer);
		} else {
			lv_timer_pause(sleep_timer);
		}
	}
	miniplayer_refresh();
}

// "3/24": which track of the queue is playing.
//
// It reads the queue itself, so it says the same thing whatever filled it --
// tracks off the card, a podcast's episodes, a Tidal or Qobuz album.
//
// The number is the track's place in the LIST, not in the dealt order: under
// shuffle those are two different things, and the list is the one that means
// something. Counting the deal gives a number that climbs by one at every
// track, which reads as a position in an album but is not one, since the
// tracks are picked at random from all over the card. Outside shuffle the two
// orders are the same array and the reading is identical.
//
// Blank rather than "1/1" when there is nothing to be lost in: a single track,
// a book (one long file), a stream (no queue at all), or playback that belongs
// to a phone over DLNA.
bool player_queue_position(int *position, int *count) {
	*position = 0;
	*count = 0;
	if (live_mode) {
		int index;
		int total;
		if (live_custom_nav && radio_list_position(&index, &total)) {
			*position = index + 1;
			*count = total;
			return true;
		}
		return false;
	}
	int total = playlist_count();
	int index = playlist_current_index();
	if (total <= 1 || index < 0 || audiobook_mode || dlna_owns_playback()) {
		return false;
	}
	*position = (int)playlist_current_entry() + 1;
	*count = total;
	return true;
}

static void update_queue_position(void) {
	if (!queue_position_label) {
		return;
	}

	if (live_mode) {
		int index;
		int count;
		if (live_custom_nav && radio_list_position(&index, &count)) {
			lv_label_set_text_fmt(queue_position_label, "%d/%d", index + 1, count);
		} else {
			lv_label_set_text(queue_position_label, "");
		}
		return;
	}

	int count = playlist_count();
	int index = playlist_current_index();
	bool worth_saying = count > 1 && index >= 0 && !audiobook_mode && !dlna_owns_playback();

	if (!worth_saying) {
		lv_label_set_text(queue_position_label, "");
		return;
	}
	lv_label_set_text_fmt(queue_position_label, "%d/%d", (int)playlist_current_entry() + 1, count);
}

// Works out view_start and view_length for playback at `position` in a file
// `total` seconds long. Asked on every poll rather than at a chapter change:
// a seek, a skip or the book simply playing on moves into another chapter, and
// nothing has to be told.
static void view_update(double position, double total) {
	view_start = 0;
	view_length = total > 0 ? total : 0;
	if (view_length <= 0 || !audiobook_mode || !audiobook_has_chapters || !audiobook_duration_per_chapter()) {
		return;
	}
	int index = audiobook_chapter_at(position);
	double start = 0;
	if (index < 0 || !audiobook_chapter(index, NULL, 0, &start)) {
		return;
	}
	double end = total;
	if (!audiobook_chapter(index + 1, NULL, 0, &end) || end > total) {
		end = total; // the last chapter ends where the file does
	}
	if (start < 0 || end - start < 1.0) {
		return; // a mark with nothing after it: the whole file is the better answer
	}
	view_start = start;
	view_length = end - start;
}

// Where `position` sits along the bar, 0 to 1000, the slider's range.
static int view_value(double position) {
	if (view_length <= 0) {
		return 0;
	}
	double fraction = (position - view_start) / view_length;
	if (fraction < 0) {
		fraction = 0;
	}
	if (fraction > 1) {
		fraction = 1;
	}
	return (int)(fraction * 1000);
}

// The other way round: the second of the file that slider value `value` is.
static double view_seconds(int value) { return view_start + view_length * value / 1000.0; }

// Writes the two clocks that sit under the ends of the progress bar: elapsed
// on the left, total length on the right -- both of the file, or both of the
// chapter (see view_start).
static void set_progress_label(double current_secs, double total_secs) {
	view_update(current_secs, total_secs);
	double shown = 0;
	if (view_length > 0) {
		lv_slider_set_value(progress_slider, view_value(current_secs), LV_ANIM_OFF);
		shown = current_secs - view_start;
		if (shown < 0) {
			shown = 0;
		}
	}

	formatDoubleSeconds(shown, progress_label_text, sizeof(progress_label_text));
	lv_label_set_text(elapsed_label, progress_label_text);

	formatDoubleSeconds(view_length, progress_label_text, sizeof(progress_label_text));
	lv_label_set_text(remaining_label, progress_label_text);

	// Written from here because this is the one place that runs on every poll
	// and on every track change, which is exactly when the answer can move.
	update_queue_position();
}

// True while a decode is in flight at the worker.
static bool cover_request_outstanding;

// What the artwork on screen IS, as cover_source_id() reports it, so the next
// track can be asked "the same picture?" before anything is thrown away. 0 when
// it is not known -- the answer has not come back yet, or there is no artwork.
static uint64_t cover_shown_id;

// The id of the picture now being decoded, when it was already known before the
// decode was asked for. Saves hashing the same file twice.
static uint64_t cover_incoming_id;

// Hashing never happens on this thread: it reads the picture out of the file,
// which is the work the loader exists to keep off the interface. So there is a
// question outstanding, and two reasons to have asked it.
static enum {
	COVER_ID_IDLE,
	COVER_ID_NEW_TRACK, // is the next track's picture the one already up?
	COVER_ID_MEASURE,   // what is the picture that just went up?
} cover_id_state;

// How often the loader's answers are looked for while one is outstanding. The
// progress poll comes round only every half second (two seconds when paused),
// and a track change asks twice -- what the picture is, then the picture -- so
// waiting for it added up to a second, or four, on top of the work itself.
// This timer runs only while a question is out and stops itself after.
#define COVER_POLL_MS 30
static lv_timer_t *cover_poll_timer;
static void cover_poll_start(void);
static void prefetch_next_cover(void);
static void cover_fx_cancel_pending(void); // cover slide, below
static void backdrop_fx_finalize(void);	   // backdrop arrival, below
static void backdrop_commit_canonical(void); // ... and its landing, below

// With artwork loaded the controls sit on the always-dark blurred backdrop,
// so the chrome -- titles, clocks, transport glyphs, the chevron -- must be
// light in both themes. Local style props are laid over the theme styles
// while the cover is up, and removed again when it goes, so the plain
// no-cover panel keeps following the theme.
// The picture at the width of the screen, and the note that stands in for it.
//
// One place, because Studio hides both -- the sleeve there is a smaller picture
// of its own over the blurred copy -- and the artwork arrives on a worker, so
// whatever the arrangement did when it was set up would be undone the moment a
// cover landed.
static void cover_show(bool have_cover) {
	if (!cover_img) {
		return;
	}
	bool studio = layout_studio_now;
	bool alt_hidden = alt_lyrics_art_hidden();
	if (have_cover && !studio && !alt_hidden) {
		lv_obj_set_hidden(cover_img, false);
	} else {
		lv_obj_set_hidden(cover_img, true);
	}
	if (!cover_placeholder_icon) {
		return;
	}
	if (!have_cover && !studio && !alt_hidden) {
		lv_obj_set_hidden(cover_placeholder_icon, false);
	} else {
		lv_obj_set_hidden(cover_placeholder_icon, true);
	}
}

// The pair of inks for a backdrop of relative luminance `lum`: black or white
// by the greater WCAG contrast, and the second, dimmer one for supporting
// labels. *rgb is the chosen primary as 0xRRGGBB.
static void ink_pair_for_luminance(float lum, lv_color_t *ink, lv_color_t *secondary, uint32_t *rgb) {
	*rgb = cover_ink_for_luminance(lum);
	*ink = lv_color_hex(*rgb);
	*secondary = lv_color_hex(cover_secondary_ink_for_luminance(lum, *rgb));
}

// Chooses the ink from the backdrop actually on show: black or white by the
// greater WCAG contrast with its effective luminance (post blur, dim and the
// R13 contrast overlay; the overlay's luminance cache is stored in cover.c).
// No backdrop -- Metro layout, placeholder, before the decode -- leaves the
// tokens off, and the page keeps its theme / light over-cover colours.
static void player_ink_select(void) {
	player_ink_active = false;
	player_ink_rgb = 0;
	const cover_image_t *bg = player_ink_backdrop();
	if (!bg) {
		return;
	}
	float lum = cover_image_luminance(bg);
	if (lum < 0.0f) {
		return;
	}
	ink_pair_for_luminance(lum, &player_ink, &player_ink_secondary, &player_ink_rgb);
	player_ink_active = true;
}

static void queue_btn_ink_apply(bool light_chrome) {
	if (!queue_btn_icon) {
		return;
	}
	if (player_ink_active) {
		lv_obj_set_style_image_recolor(queue_btn_icon, player_ink, 0);
		lv_obj_set_style_image_recolor_opa(queue_btn_icon, LV_OPA_COVER, 0);
	} else if (light_chrome) {
		lv_obj_set_style_image_recolor(queue_btn_icon, lv_color_white(), 0);
		lv_obj_set_style_image_recolor_opa(queue_btn_icon, LV_OPA_COVER, 0);
	} else {
		lv_obj_remove_local_style_prop(queue_btn_icon, LV_STYLE_IMAGE_RECOLOR, 0);
		lv_obj_remove_local_style_prop(queue_btn_icon, LV_STYLE_IMAGE_RECOLOR_OPA, 0);
	}
}

static void set_over_cover(bool on) {
	chrome_over_cover = on;
	// Metro layout puts the controls on a black page whether or not a sleeve
	// is up, so the chrome is light there either way. `on` stays as passed --
	// it is what the next call re-asks with -- and this only widens, for this
	// call, what counts as a dark background behind the chrome.
	bool metro = metro_layout_now();
	bool light_chrome = on || metro;
	player_ink_select();
	bool ink = player_ink_active;

	lv_obj_t *const text_objs[] = {song_title_label, elapsed_label, remaining_label};
	lv_obj_t *const dim_objs[] = {song_artist_label, format_label, queue_position_label};
	lv_obj_t *const icon_objs[] = {prev_icon, next_icon};

	for (size_t i = 0; i < sizeof(text_objs) / sizeof(text_objs[0]); i++) {
		if (!text_objs[i] || (layout_alt_now && text_objs[i] == song_title_label)) {
			continue; // the alternative layout's pills own their ink (paint_alt_tint)
		}
		if (ink) {
			lv_obj_set_style_text_color(text_objs[i], player_ink, 0);
		} else if (light_chrome) {
			lv_obj_set_style_text_color(text_objs[i], lv_color_white(), 0);
		} else {
			lv_obj_remove_local_style_prop(text_objs[i], LV_STYLE_TEXT_COLOR, 0);
		}
	}
	for (size_t i = 0; i < sizeof(dim_objs) / sizeof(dim_objs[0]); i++) {
		if (!dim_objs[i] || (layout_alt_now && dim_objs[i] == song_artist_label)) {
			continue;
		}
		if (ink) {
			lv_obj_set_style_text_color(dim_objs[i], player_ink_secondary, 0);
		} else if (light_chrome) {
			lv_obj_set_style_text_color(dim_objs[i], lv_color_make(200, 200, 200), 0);
		} else {
			lv_obj_remove_local_style_prop(dim_objs[i], LV_STYLE_TEXT_COLOR, 0);
		}
	}
	for (size_t i = 0; i < sizeof(icon_objs) / sizeof(icon_objs[0]); i++) {
		if (!icon_objs[i]) {
			continue;
		}
		if (ink) {
			lv_obj_set_style_image_recolor(icon_objs[i], player_ink, 0);
			lv_obj_set_style_image_recolor_opa(icon_objs[i], LV_OPA_COVER, 0);
		} else if (light_chrome) {
			lv_obj_set_style_image_recolor(icon_objs[i], lv_color_white(), 0);
			lv_obj_set_style_image_recolor_opa(icon_objs[i], LV_OPA_COVER, 0);
		} else {
			lv_obj_remove_local_style_prop(icon_objs[i], LV_STYLE_IMAGE_RECOLOR, 0);
			lv_obj_remove_local_style_prop(icon_objs[i], LV_STYLE_IMAGE_RECOLOR_OPA, 0);
		}
	}
	if (more_btn_icon) {
		lv_obj_set_style_image_recolor(more_btn_icon, ink ? player_ink : lv_color_make(150, 150, 150), 0);
		lv_obj_set_style_image_recolor_opa(more_btn_icon, LV_OPA_COVER, 0);
	}
	queue_btn_ink_apply(light_chrome);

	// The disc: the adaptive ink over a backdrop, else white over artwork and
	// in the dark theme, where white reads as the brightest thing on screen.
	// The one case it has to go dark is the
	// light theme with no cover -- a white disc on a near-white panel is
	// invisible. Metro layout is the other dark case: a white disc is exactly
	// the overlay Metro does not draw, so there the disc is the flat grey of
	// the Metro cards (43,43,43 in the Metro palette; the same grey in a
	// dark or light theme, where theme()->surface would be near-white) and
	// the glyph carries the colour. The white chrome text and prev/next
	// recolour above stay: on Metro's black they are right. Square corners
	// in Metro too, restored to the registered circle radius outside it --
	// set directly, as changing the registered radius would lose it.
	if (play_btn) {
		bool white_disc = !metro && (on || theme()->dark);
		lv_color_t disc = ink ? player_ink
							: metro ? lv_color_make(43, 43, 43)
							  : white_disc ? lv_color_white()
										   : theme()->surface_pressed;
		lv_obj_set_style_bg_color(play_btn, disc, 0);
		lv_obj_set_style_bg_opa(play_btn, LV_OPA_COVER, 0);
		lv_obj_set_style_radius(play_btn, metro ? 0 : theme_radius(LV_RADIUS_CIRCLE), 0);
	}
	if (play_btn_icon) {
		lv_obj_set_style_image_recolor(play_btn_icon, chrome_accent(), 0);
		lv_obj_set_style_image_recolor_opa(play_btn_icon, LV_OPA_COVER, 0);
	}
	update_fav_button(); // star and the icons whose inactive colour follows the ink
	update_repeat_button();
	update_speed_button();

	// The floating chevron parks over the artwork's top-left corner; in Metro
	// layout that corner is black even with no sleeve, so it wears the light
	// colour there too.
	back_btn_over_cover(light_chrome);
	back_btn_over_cover_ink(ink ? player_ink_rgb : 0xFFFFFFu);
}

// Told before the loaded track's artwork is freed. The screensaver borrows
// those pixels and can still be up behind a blanked panel when a track
// changes, so it has to let go first.
#define COVER_RELEASE_CBS_MAX 4
static void (*cover_release_cbs[COVER_RELEASE_CBS_MAX])(void);
static int cover_release_cb_count;

void player_set_cover_release_cb(void (*cb)(void)) {
	cover_release_cb_count = 0;
	if (cb && cover_release_cb_count < COVER_RELEASE_CBS_MAX) {
		cover_release_cbs[cover_release_cb_count++] = cb;
	}
}

void player_add_cover_release_cb(void (*cb)(void)) {
	if (!cb) {
		return;
	}
	for (int i = 0; i < cover_release_cb_count; i++) {
		if (cover_release_cbs[i] == cb) {
			return;
		}
	}
	if (cover_release_cb_count < COVER_RELEASE_CBS_MAX) {
		cover_release_cbs[cover_release_cb_count++] = cb;
	}
}

void player_cover_box(int *w, int *h) {
	if (w) {
		*w = cover_box_w;
	}
	if (h) {
		*h = cover_box_h;
	}
}

bool player_cover_copy(int size, cover_image_t *out, uint64_t *id) {
	*id = 0;
	// Only a settled cover: while one is coming, or a track change is still
	// asking whether its picture is the same, what is up may be the last
	// track's.
	if (!current_cover.pixels || cover_request_outstanding || cover_id_state != COVER_ID_IDLE) {
		return false;
	}
	if (!cover_scaled_copy(&current_cover, size, out)) {
		return false;
	}
	*id = cover_shown_id;
	return true;
}

// The path whose artwork is currently up. A live stream refreshes its text
// several times a minute (every new on-air title), and re-decoding the same
// station icon each time would be pointless work on the UI thread.
static char cover_shown_path[512];

static void reload_cover(const char *filepath);

// Shows the placeholder and asks the worker for the album art of `filepath`.
// Nothing is read or decoded here: on the X1600E that work is seconds long,
// and doing it on this thread at every track change -- including the automatic
// one when a song ends -- froze whatever the user was doing at that moment,
// the file browser most of all. The finished pictures are collected by
// apply_cover_result(), from cover_poll_cb() and the progress timer tick.
// Rec. 601 luma, which is what "how bright does this look" means to an eye and
// not to a sum of three channels.
static int luma_of(int r, int g, int b) { return (r * 299 + g * 587 + b * 114) / 1000; }

// The sleeve's colour with its strength cut to `sat` per cent of the distance
// from grey and its brightness moved to `want`. Darkening is a plain ratio, so
// no channel can clip; brightening walks each channel the same fraction of the
// way to white, which keeps the hue where it was.
static lv_color_t tone_shaped(int sat, int want) {
	uint32_t raw = album_tone;
	if (!raw) {
		lv_color_t accent = theme()->accent;
		raw = ((uint32_t)accent.red << 16) | ((uint32_t)accent.green << 8) | accent.blue;
	}
	int r = (int)((raw >> 16) & 0xFF), g = (int)((raw >> 8) & 0xFF), b = (int)(raw & 0xFF);

	int grey = luma_of(r, g, b);
	r = grey + (r - grey) * sat / 100;
	g = grey + (g - grey) * sat / 100;
	b = grey + (b - grey) * sat / 100;

	int luma = luma_of(r, g, b);
	if (luma > want && luma > 0) {
		r = r * want / luma;
		g = g * want / luma;
		b = b * want / luma;
	} else if (luma < want && luma < 255) {
		int step = (want - luma) * 255 / (255 - luma);
		r += (255 - r) * step / 255;
		g += (255 - g) * step / 255;
		b += (255 - b) * step / 255;
	}
	return lv_color_make((uint8_t)r, (uint8_t)g, (uint8_t)b);
}

// What the pills and the disc are filled with, and what the waveform is drawn
// in. Cover Flow throws the same hue under the record in the middle, which is
// what makes the two pages look like they belong to the same player.
static uint32_t tone_pack(lv_color_t c) {
	return ((uint32_t)c.red << 16) | ((uint32_t)c.green << 8) | c.blue;
}

static lv_color_t tone_unpack(uint32_t rgb) {
	return lv_color_make((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb);
}

static lv_color_t alt_surface(void) { return tone_shaped(ALT_SURFACE_SAT, ALT_SURFACE_LUMA); }
static lv_color_t alt_mark(void) {
	// Shared contrast helper: vivid and in the usable luminance band, or the
	// theme accent when the sleeve gave none (grey TONE_MONO).
	lv_color_t shaped = tone_shaped(ALT_MARK_SAT, ALT_MARK_LUMA);
	uint32_t fit = cover_accent_normalize(tone_pack(shaped));
	if (!fit) {
		fit = cover_accent_normalize(tone_pack(theme()->accent));
	}
	return fit ? tone_unpack(fit) : shaped;
}

// The accent the transport, the progress bar and the sung line wear: the
// sleeve's colour in the Waveform arrangement (always), and the theme's accent
// (which follows the sleeve while Cover colour or Highlight from cover is on)
// in the other two. The same shade in all three, light enough to read over the
// dark backdrop every arrangement puts behind a sleeve.
static lv_color_t chrome_accent(void) {
	if (layout_wave_now) {
		return alt_mark();
	}
	return theme()->accent;
}

// The type on that surface. Worked out rather than fixed so that a change to
// ALT_SURFACE_LUMA cannot quietly leave the title unreadable.
static lv_color_t alt_ink(void) {
	uint32_t s = tone_pack(alt_surface());
	return cover_accent_foreground(s) == 0x000000u ? lv_color_hex(0x000000) : lv_color_white();
}

// The progress slider dressed for the layout in force. Metro layout: a white
// track (full opacity on black, where dark/light use the same white at 30%),
// the filled part and the knob in the sleeve's derived accent (the theme's own
// when the sleeve gave none), and the knob a flat vertical bar -- asymmetric
// pads, no ring, no shadow, square radii -- instead of the ringed circle.
// The radii are set directly here, not through theme_set_radius(), whose
// registered circle radius is what the look outside Metro is restored from;
// a theme refresh re-applies the registered radii first and this runs after
// it (from player_refresh_theme() via metro_player_apply()), so the square
// form still has the last word. Outside Metro layout the look the slider was
// built with is restored exactly. Called from paint_transport_tint() (so a
// cover landing in Metro layout cannot repaint it back to the theme accent),
// from player_refresh_theme() via metro_player_apply(), and once at init.
static void metro_slider_apply(void) {
	if (!progress_slider) {
		return;
	}
	if (metro_layout_now()) {
		lv_color_t fill = theme()->accent;
		lv_obj_set_style_bg_color(progress_slider, lv_color_white(), LV_PART_MAIN);
		lv_obj_set_style_bg_opa(progress_slider, LV_OPA_COVER, LV_PART_MAIN);
		lv_obj_set_style_bg_color(progress_slider, fill, LV_PART_INDICATOR);
		lv_obj_set_style_bg_color(progress_slider, fill, LV_PART_KNOB);
		lv_obj_set_style_border_width(progress_slider, 0, LV_PART_KNOB);
		lv_obj_set_style_border_opa(progress_slider, LV_OPA_TRANSP, LV_PART_KNOB);
		lv_obj_set_style_pad_left(progress_slider, 0, LV_PART_KNOB);
		lv_obj_set_style_pad_right(progress_slider, 0, LV_PART_KNOB);
		lv_obj_set_style_pad_top(progress_slider, PROGRESS_KNOB_GROW + 3, LV_PART_KNOB);
		lv_obj_set_style_pad_bottom(progress_slider, PROGRESS_KNOB_GROW + 3, LV_PART_KNOB);
		lv_obj_set_style_shadow_width(progress_slider, 0, LV_PART_KNOB);
		lv_obj_set_style_radius(progress_slider, 0, LV_PART_MAIN);
		lv_obj_set_style_radius(progress_slider, 0, LV_PART_INDICATOR);
		lv_obj_set_style_radius(progress_slider, 0, LV_PART_KNOB);
		return;
	}
	// Over the waveform the slider is drawn as nothing on purpose; restoring
	// the built look there would paint a bar across the track's shape.
	if (wave_box && lv_obj_get_parent(progress_slider) == wave_box) {
		return;
	}
	lv_obj_set_style_bg_color(progress_slider, lv_color_make(255, 255, 255), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(progress_slider, LV_OPA_30, LV_PART_MAIN);
	lv_obj_set_style_bg_color(progress_slider, chrome_accent(), LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(progress_slider, chrome_accent(), LV_PART_KNOB);
	lv_obj_set_style_border_color(progress_slider, lv_color_white(), LV_PART_KNOB);
	lv_obj_set_style_border_opa(progress_slider, LV_OPA_COVER, LV_PART_KNOB);
	lv_obj_set_style_border_width(progress_slider, PROGRESS_KNOB_RING, LV_PART_KNOB);
	lv_obj_set_style_pad_all(progress_slider, PROGRESS_KNOB_GROW, LV_PART_KNOB);
	lv_obj_set_style_shadow_width(progress_slider, 8, LV_PART_KNOB);
	lv_obj_set_style_shadow_opa(progress_slider, LV_OPA_40, LV_PART_KNOB);
	lv_obj_set_style_shadow_color(progress_slider, lv_color_black(), LV_PART_KNOB);
	lv_obj_set_style_shadow_offset_y(progress_slider, 1, LV_PART_KNOB);
	// The registered radii, as theme_radius() has them in the theme in force
	// (square in a Metro theme, the circle otherwise) -- see above.
	int radius = theme_radius(LV_RADIUS_CIRCLE);
	lv_obj_set_style_radius(progress_slider, radius, LV_PART_MAIN);
	lv_obj_set_style_radius(progress_slider, radius, LV_PART_INDICATOR);
	lv_obj_set_style_radius(progress_slider, radius, LV_PART_KNOB);
}

static void lyrics_repaint_lit(void);

// The two glyphs that wear the accent, repainted whenever the accent of the
// moment can have moved: the play/pause disc and the repeat/shuffle mode.
static void paint_transport_tint(void) {
	if (play_btn_icon) {
		lv_obj_set_style_image_recolor(play_btn_icon, chrome_accent(), 0);
		lv_obj_set_style_image_recolor_opa(play_btn_icon, LV_OPA_COVER, 0);
	}
	if (repeat_btn_icon) {
		update_repeat_button();
	}
	update_speed_button();
	// The progress bar, which Waveform hides under the shape of the track.
	// In Metro layout it wears the derived accent and the bar knob instead
	// (see metro_slider_apply(), which also knows how to take them off again).
	if (progress_slider) {
		if (metro_layout_now()) {
			metro_slider_apply();
		} else {
			lv_obj_set_style_bg_color(progress_slider, chrome_accent(), LV_PART_INDICATOR);
			lv_obj_set_style_bg_color(progress_slider, chrome_accent(), LV_PART_KNOB);
		}
	}
	lyrics_repaint_lit(); // the sung line wears it too
}

// Hides the artist's pill when there is no artist. An empty pill is a blank
// lozenge sitting on the sleeve for no reason, and a stream between titles has
// no artist for seconds at a time.
static void alt_pills_sync(void) {
	if (!alt_artist_pill || !song_artist_label) {
		return;
	}
	const char *artist = lv_label_get_text(song_artist_label);
	if (artist && artist[0]) {
		lv_obj_set_hidden(alt_artist_pill, false);
	} else {
		lv_obj_set_hidden(alt_artist_pill, true);
	}
}

// Puts the sleeve's colour on everything the alternative layout tints -- and,
// in the standard layout, takes it off again. That second half is the point:
// these are local style properties on widgets the two arrangements share, so
// leaving them behind painted the standard page in the last sleeve's ink.
static void paint_alt_tint(void) {
	if (!alt_title_pill) {
		return;
	}

	if (!layout_alt_now) {
		if (song_artist_label) {
			lv_obj_remove_local_style_prop(song_artist_label, LV_STYLE_TEXT_OPA, 0);
		}
		// And the title and the artist go back to being whatever the page they
		// are on says they are. Asked of the one function that knows -- the
		// colour depends on whether there is artwork behind them, not on the
		// theme alone, and a second copy of that rule here would be a second
		// place for it to go out of date.
		set_over_cover(chrome_over_cover);
		update_fav_button(); // which owns the star's colour in both arrangements
		paint_transport_tint();
		wave_drawn = -1;
		return;
	}

	lv_color_t surface = alt_surface();
	lv_color_t ink = alt_ink();

	lv_obj_set_style_bg_color(alt_title_pill, surface, 0);
	lv_obj_set_style_bg_color(alt_artist_pill, surface, 0);
	lv_obj_set_style_bg_color(alt_fav_circle, surface, 0);

	if (song_title_label) {
		lv_obj_set_style_text_color(song_title_label, ink, 0);
	}
	if (song_artist_label) {
		lv_obj_set_style_text_color(song_artist_label, ink, 0);
		lv_obj_set_style_text_opa(song_artist_label, LV_OPA_80, 0);
	}
	update_fav_button();
	alt_pills_sync();
	paint_transport_tint();

	wave_drawn = -1; // the bars are the old colour
}

// Whether what is playing is an ordinary file on the card.
//
// Asked of the state and the caches rather than of a flag raised at the start,
// for the reason written at apply_audiobook_mode(): a flag has to be cleared on
// every route by which the track can change, and the first route forgotten
// leaves the player dressed as the wrong thing.
//
// Everything that is not a file on the card is somebody else's audio passing
// through: the radio has no length, Qobuz, Tidal, a podcast and a phone pushing
// over DLNA all play out of a cache folder that is emptied behind them, and
// AirPlay does not go through the decoder at all -- during an AirPlay session
// `current_file` still names whatever local track was loaded last, so it has to
// be asked separately rather than inferred from the path.
//
// An audiobook is the one exception that IS a file on the card. It is left out
// anyway: the page is already dressed as a book -- chapters instead of a queue,
// skips instead of tracks, no star -- and none of what the alternative
// arrangement adds means anything to one. A shape drawn across nine hours of
// speech is a flat stripe, and the nine hours would have to be decoded to find
// that out.
static bool playing_local_file(const device_state_t *state) {
	if (state->live || !state->current_file[0] || audiobook_is_playing()) {
		return false;
	}
	airplay_state_t air;
	airplay_get_state(&air);
	if (air.playing) {
		return false;
	}
	const char *f = state->current_file;
	return !qobuzcache_owns(f) && !tidalcache_owns(f) && !ytmcache_owns(f) && !podcastcache_is_episode(f) &&
		   !dlna_owns_path(f) &&
		   !dlna_owns_playback();
}

// Puts the progress slider over the waveform, or back where it belongs.
//
// The slider is the only thing on the page that knows how to turn a finger into
// a seek -- the waveform is a picture and nothing more -- so the alternative
// layout must not hide it. It moves inside the waveform's box instead,
// stretched over the whole of it so that a press anywhere on the bars is a
// press on the slider, with every part of it drawn as nothing. What is seen is
// the waveform; what is dragged is the slider.
// Leaves the shape of the track, where the panel above it overlaps it, to the
// slider laid over it.
static void cover_panel_hit_test_cb(lv_event_t *e) {
	lv_hit_test_info_t *info = lv_event_get_hit_test_info(e);
	if (!info || !wave_box || lv_obj_is_hidden(wave_box)) {
		return;
	}
	lv_area_t wave;
	lv_obj_get_coords(wave_box, &wave);
	const lv_point_t *p = info->point;
	if (p->x >= wave.x1 && p->x <= wave.x2 && p->y >= wave.y1 && p->y <= wave.y2) {
		info->res = false;
	}
}

static void slider_over_waveform(bool over) {
	if (!progress_slider) {
		return;
	}

	if (over && wave_box) {
		lv_obj_set_parent(progress_slider, wave_box);
		lv_obj_set_size(progress_slider, lv_pct(100), WAVE_HEIGHT);
		lv_obj_align(progress_slider, LV_ALIGN_CENTER, 0, 0);
		lv_obj_set_style_bg_opa(progress_slider, LV_OPA_TRANSP, LV_PART_MAIN);
		lv_obj_set_style_bg_opa(progress_slider, LV_OPA_TRANSP, LV_PART_INDICATOR);
		lv_obj_set_style_opa(progress_slider, LV_OPA_TRANSP, LV_PART_KNOB);
		lv_obj_move_foreground(progress_slider); // over the canvas, which takes no presses anyway
		return;
	}

	if (lv_obj_get_parent(progress_slider) == wave_box) {
		lv_obj_set_parent(progress_slider, player_menu);
		lv_obj_move_to_index(progress_slider, lv_obj_get_index(wave_box) + 1);
	}
	lv_obj_set_size(progress_slider, lv_pct(100), PROGRESS_TRACK_HEIGHT);
	lv_obj_remove_local_style_prop(progress_slider, LV_STYLE_BG_OPA, LV_PART_MAIN);
	lv_obj_set_style_bg_opa(progress_slider, LV_OPA_30, LV_PART_MAIN);
	lv_obj_remove_local_style_prop(progress_slider, LV_STYLE_BG_OPA, LV_PART_INDICATOR);
	lv_obj_remove_local_style_prop(progress_slider, LV_STYLE_OPA, LV_PART_KNOB);
}

// ---------------------------------------------------------------------------
// Studio: the sleeve in the middle, the blurred artwork behind the whole screen
//
// Nothing here is drawn by hand. The sleeve is the picture the page already
// decoded, shown at the size this arrangement wants, and the background is the
// blurred copy the page already makes for behind the controls, asked for at the
// size of the whole screen instead. What this section owns is where they go and
// when.
// ---------------------------------------------------------------------------

#define STUDIO_MARGIN 14	  // what the sleeve keeps to the side edges
#define STUDIO_HEAD_H 78	  // the title, the artist and the ellipsis
#define STUDIO_COVER_GAP 24	  // between the head and the top of the sleeve
#define STUDIO_BADGE_GAP 6	  // between the head and the source mark under the ellipsis
#define STUDIO_QUALITY_GAP 10 // between the sleeve and the line under it
#define STUDIO_QUALITY_H 30
#define STUDIO_BOTTOM 10 // under that line, before the controls begin
#define STUDIO_COVER_MAX_PCT 83

static lv_obj_t *studio_bg;		  // the blurred sleeve, the size of the screen
static lv_obj_t *studio_box;	  // what everything else is laid out on
static lv_obj_t *studio_head;	  // title and artist across the top
static lv_obj_t *studio_text_col; // the two of them, stacked and centred
static lv_obj_t *studio_cover;
static lv_obj_t *studio_empty;		  // the square shown where a track has no artwork
static lv_obj_t *studio_empty_icon;
static lv_obj_t *studio_quality;	  // the icon and the format line under the sleeve
static lv_obj_t *studio_quality_icon;
static bool studio_up;
static int studio_box_w, studio_box_h; // the panel this arrangement is laid out on
static int menu_pad_ver = PLAYER_MENU_PAD_VER; // the controls block's spacing, see PLAYER_MENU_REF_HEIGHT
static int menu_gap = PLAYER_MENU_GAP;
static int studio_cover_size;

// ---------------------------------------------------------------------------
// Lyrics
//
// For a file on the card, a page of words over the sleeve: a finger drawing
// the page in from the right pulls the words in, and drawing it back brings the
// sleeve back. The bar and the buttons stay exactly where they are. The sleeve
// stays too, blurred exactly as the player's backdrop is, and the title and
// artist come up at the top. That blur is made in the background as soon as the
// artwork arrives, so it is there before the first swipe.
//
// Timed lyrics follow the music, the line being sung lit in the accent colour
// and held in the middle of the column, the words moving up under it one line
// at a time; a finger scrolling them takes over for a few seconds, and a tap
// on a line plays from there. The column fades out at its top and bottom
// edges the way a scrolling title does at its ends.
//
// The swipe is there on every file, words or not. On one without, it asks
// whether to look for them on LRCLIB (lrclib.h); what is found is listed to
// pick from (lyricsearch.h), the one picked is saved beside the file, and the
// page comes in with it.
// ---------------------------------------------------------------------------

#define LYRICS_FADE_PX 56
#define LYRICS_LINE_GAP 16
#define LYRICS_DIM_OPA LV_OPA_40
#define LYRICS_USER_HOLD_MS 4000
#define LYRICS_HIGHLIGHT_MIN_CONTRAST 3.0f // WCAG AA large text, keeps dimmed accents readable
#define LYRICS_STEP_MS 320 // one line moving up into the middle
#define LYRICS_SLIDE_MS 220
// The page comes or goes once the finger has carried it this fraction of the
// way; short of it, it goes back.
#define LYRICS_COMMIT_FRACTION 4
#define LYRICS_DRAG_PX 10 // sideways past this, a swipe and not a tap
// Behind the words on a track with no artwork: dark in either theme, since
// the words are white.
#define LYRICS_FULL 1000 // lyrics_progress with the page all the way in

static bool lyrics_wanted;  // pulled in by a swipe
static bool lyrics_allowed; // wanted, and a file on the card playing
static bool lyrics_now;		// on screen: allowed, and the file has words
static lv_obj_t *lyrics_pane; // the page: the column and the note
static lv_obj_t *lyrics_head; // the title and artist at the top while the words are up
static lv_obj_t *lyrics_head_col;
static lv_obj_t *lyrics_head_title;
static lv_obj_t *lyrics_head_artist;
static cover_image_t lyrics_cover_pic; // the sleeve blurred exactly as the player's backdrop is
static unsigned lyrics_bg_generation;

// The words take the player's own stack: its background stays as it is (the
// blurred block behind the controls, or Studio's across the screen), and the
// sleeve over it is swapped for the same picture blurred exactly as that
// background is. Put on in one step when the words start to come in, not faded
// with the finger: a screen-sized blend redrawn on every frame of the swipe is
// what this processor cannot keep up with. Only with a picture to show;
// without one the page keeps its own background, whole, and the words take the
// theme's colours.
static bool lyrics_look_on;
static bool alt_full_up; // Waveform's controls sit on the full-screen backdrop

// The full-screen blurred backdrop both Waveform and Studio draw behind
// everything: Studio's own blurred copy, shared with Waveform, whose sharp
// sleeve stays over it. Hidden outside those two layouts and in Metro.
static void full_backdrop_refresh(void) {
	if (!studio_bg) {
		return;
	}
	const cover_image_t *shown = NULL;
	if (full_backdrop_now() && !metro_layout_now()) {
		if (backdrop_fx_active && held_backdrop.pixels) {
			shown = &held_backdrop;
		} else if (current_backdrop.pixels) {
			shown = &current_backdrop;
		} else if (held_backdrop.pixels) {
			shown = &held_backdrop;
		}
	}
	lv_image_set_src(studio_bg, shown ? &shown->dsc : NULL);
	lv_obj_set_hidden(studio_bg, shown == NULL);
	if (shown) {
		lv_obj_move_background(studio_bg);
	}
}

// Waveform shows the full-screen blurred backdrop with the sleeve itself kept
// sharp on top: the panel and the controls block go clear so it reaches under
// both. Outside that layout the styles are handed back.
static void alt_backdrop_sync(void) {
	if (!cover_panel) {
		return;
	}
	if (!layout_alt_now || layout_studio_now || metro_layout_now()) {
		return;
	}
	alt_full_up = true;
	lv_obj_set_style_bg_opa(cover_panel, LV_OPA_TRANSP, 0);
	lv_obj_set_style_bg_image_src(cover_panel, NULL, 0);
	if (player_menu) {
		lv_obj_set_style_bg_opa(player_menu, LV_OPA_TRANSP, 0);
		lv_obj_set_style_bg_image_opa(player_menu, LV_OPA_TRANSP, 0);
	}
	full_backdrop_refresh();
}

// Hands Waveform's clear panels back when the next arrangement is laid out.
static void alt_take_back(void) {
	if (!alt_full_up) {
		return;
	}
	alt_full_up = false;
	lv_obj_remove_local_style_prop(cover_panel, LV_STYLE_BG_OPA, 0);
	lv_obj_set_style_bg_image_src(cover_panel, NULL, 0);
	if (player_menu) {
		lv_obj_remove_local_style_prop(player_menu, LV_STYLE_BG_OPA, 0);
		lv_obj_remove_local_style_prop(player_menu, LV_STYLE_BG_IMAGE_OPA, 0);
	}
	if (studio_bg) {
		lv_obj_set_hidden(studio_bg, true);
	}
}
static int32_t lyrics_progress; // 0 the sleeve, LYRICS_FULL the words

// Alternative layout with the lyrics page up: the cover art and everything laid
// over it leave the screen instead of sliding aside, so only the full-screen
// backdrop remains behind the words.
static bool alt_lyrics_art_hidden(void) { return player_alt_lyrics_hide(layout_alt_now, lyrics_progress); }

static void alt_art_overlays_hide(bool hide) {
	if (cover_img) {
		lv_obj_set_hidden(cover_img, hide || !current_cover.pixels || layout_studio_now);
	}
	if (cover_placeholder_icon) {
		lv_obj_set_hidden(cover_placeholder_icon, hide || current_cover.pixels || layout_studio_now);
	}
	if (hide && cover_next_img) {
		lv_obj_set_hidden(cover_next_img, true);
	}
	if (alt_text_col) {
		lv_obj_set_hidden(alt_text_col, hide);
	}
	if (alt_fav_circle) {
		lv_obj_set_hidden(alt_fav_circle, hide);
	}
	lv_obj_t *const marks[] = {live_badge, qobuz_badge, tidal_badge, ytm_badge, podcast_badge};
	if (hide) {
		for (size_t i = 0; i < sizeof(marks) / sizeof(marks[0]); i++) {
			if (marks[i]) {
				lv_obj_set_hidden(marks[i], true);
			}
		}
		return;
	}
	if (live_badge) {
		lv_obj_set_hidden(live_badge, !live_mode);
	}
	update_qobuz_badge();
}
// A line tapped: where it plays from, and until when the column waits for the
// player to get there rather than follow the position from before the jump.
static int32_t lyrics_tap_ms = -1;
static uint32_t lyrics_tap_until;
#define LYRICS_TAP_WAIT_MS 2000
static int lyrics_pane_x;		// where the page rests
static lv_obj_t *lyrics_view;
static lv_obj_t *lyrics_note; // "no lyrics", in the middle of the column
static lyrics_t lyrics_cur;
static bool lyrics_loaded;		   // lyrics_cur belongs to lyrics_path, found or not
static char lyrics_path[1024];	   // the file the view is for
static unsigned lyrics_generation; // stale answers from the loader are dropped
static int lyrics_lit = -1;		   // the line drawn as being sung
static uint32_t lyrics_user_until; // no following until then: a finger is reading
static bool lyrics_centred;		   // the lit line is where it belongs
static lv_image_dsc_t lyrics_mask;
static uint8_t *lyrics_mask_pixels;
static int lyrics_view_h;
static int lyrics_font_px = LYRICS_FONT_MEDIUM;
static int lyrics_highlight_pct = LYRICS_HIGHLIGHT_DEFAULT;
static float lyrics_backdrop_lum;
static bool lyrics_backdrop_lum_valid;

static bool lyrics_font_size_valid(int px) {
	return px == LYRICS_FONT_SMALL || px == LYRICS_FONT_MEDIUM || px == LYRICS_FONT_LARGE;
}

static const lv_font_t *lyrics_font(void) {
	switch (lyrics_font_px) {
	case LYRICS_FONT_SMALL:
		return &font_ui_22;
	case LYRICS_FONT_LARGE:
		return &font_ui_32;
	default:
		return &font_ui_26;
	}
}

static float lyrics_luminance_contrast(uint32_t rgb, float bg) {
	float l = cover_relative_luminance(rgb);
	float hi = l > bg ? l : bg;
	float lo = l > bg ? bg : l;
	return (hi + 0.05f) / (lo + 0.05f);
}

static uint32_t lyrics_rgb_mix(uint32_t a, uint32_t b, int t) {
	// t 0..1000, from a towards b
	int ar = (int)((a >> 16) & 0xFF), ag = (int)((a >> 8) & 0xFF), ab = (int)(a & 0xFF);
	int br = (int)((b >> 16) & 0xFF), bg = (int)((b >> 8) & 0xFF), bb = (int)(b & 0xFF);
	int r = ar + (br - ar) * t / 1000;
	int g = ag + (bg - ag) * t / 1000;
	int bl = ab + (bb - ab) * t / 1000;
	return ((uint32_t)(r & 0xFF) << 16) | ((uint32_t)(g & 0xFF) << 8) | (uint32_t)(bl & 0xFF);
}

// The active line's colour: the normal accent at 100%, dimmed below while a
// contrast floor keeps it legible over the backdrop in use.
static lv_color_t lyrics_highlight_color(void) {
	lv_color_t base_color = chrome_accent();
	if (lyrics_highlight_pct >= 100) {
		return base_color;
	}
	uint32_t base = lv_color_to_u32(base_color);
	int pct = lyrics_highlight_pct < 0 ? 0 : lyrics_highlight_pct;
	uint32_t rgb = ((((base >> 16) & 0xFF) * pct / 100) << 16) | ((((base >> 8) & 0xFF) * pct / 100) << 8) |
				   ((base & 0xFF) * pct / 100);
	float bg = lyrics_backdrop_lum_valid ? lyrics_backdrop_lum
										 : cover_relative_luminance(lv_color_to_u32(theme()->screen_bg));
	if (lyrics_luminance_contrast(rgb, bg) < LYRICS_HIGHLIGHT_MIN_CONTRAST) {
		uint32_t target = cover_ink_for_luminance(bg);
		int lo = 0, hi = 1000;
		for (int i = 0; i < 12; i++) {
			int mid = (lo + hi) / 2;
			if (lyrics_luminance_contrast(lyrics_rgb_mix(rgb, target, mid), bg) >=
				LYRICS_HIGHLIGHT_MIN_CONTRAST) {
				hi = mid;
			} else {
				lo = mid + 1;
			}
		}
		rgb = lyrics_rgb_mix(rgb, target, hi);
	}
	return lv_color_hex(rgb);
}

// Timed lines have room above the first and below the last, so either can be
// brought to the middle; untimed ones read from the top.
static void lyrics_pad(void) {
	int around = lyrics_cur.synced ? lyrics_view_h / 2 - 20 : LYRICS_FADE_PX / 2;
	lv_obj_set_style_pad_top(lyrics_view, around, 0);
	lv_obj_set_style_pad_bottom(lyrics_view, lyrics_cur.synced ? around : LYRICS_FADE_PX, 0);
}

// An A8 mask the size of the column, opaque but for a ramp at the top and at
// the bottom. Built again only when the size changes.
static void lyrics_mask_build(int w, int h) {
	if (lyrics_mask_pixels && (int)lyrics_mask.header.w == w && (int)lyrics_mask.header.h == h) {
		return;
	}
	if (lyrics_view) {
		lv_obj_set_style_bitmap_mask_src(lyrics_view, NULL, 0);
	}
	free(lyrics_mask_pixels);
	lyrics_mask_pixels = NULL;
	if (w <= 0 || h <= 2 * LYRICS_FADE_PX) {
		return;
	}
	lyrics_mask_pixels = malloc((size_t)w * (size_t)h);
	if (!lyrics_mask_pixels) {
		return;
	}
	for (int y = 0; y < h; y++) {
		int edge = y < h - 1 - y ? y : h - 1 - y;
		uint8_t a = edge >= LYRICS_FADE_PX ? 255 : (uint8_t)(edge * 255 / LYRICS_FADE_PX);
		memset(lyrics_mask_pixels + (size_t)y * (size_t)w, a, (size_t)w);
	}
	memset(&lyrics_mask, 0, sizeof(lyrics_mask));
	lyrics_mask.header.magic = LV_IMAGE_HEADER_MAGIC;
	lyrics_mask.header.cf = LV_COLOR_FORMAT_A8;
	lyrics_mask.header.w = (uint32_t)w;
	lyrics_mask.header.h = (uint32_t)h;
	lyrics_mask.header.stride = (uint32_t)w;
	lyrics_mask.data = lyrics_mask_pixels;
	lyrics_mask.data_size = (uint32_t)((size_t)w * (size_t)h);
	lv_obj_set_style_bitmap_mask_src(lyrics_view, &lyrics_mask, 0);
}

static void lyrics_note_show(const char *tag) {
	if (!lyrics_note) {
		return;
	}
	if (tag) {
		lv_label_set_text(lyrics_note, tr(tag));
		lv_obj_set_hidden(lyrics_note, false);
	} else {
		lv_obj_set_hidden(lyrics_note, true);
	}
}

// The column's scroll position, for its step animation.
static void lyrics_scroll_exec(void *obj, int32_t y) { lv_obj_scroll_to_y(obj, y, LV_ANIM_OFF); }

// The column's lines, one label each, from lyrics_cur.
static void lyrics_fill(void) {
	if (!lyrics_view) {
		return;
	}
	lv_obj_clean(lyrics_view);
	lyrics_pad();
	lyrics_lit = -1;
	lyrics_user_until = 0;
	lyrics_centred = false;
	lv_anim_delete(lyrics_view, lyrics_scroll_exec);
	lv_obj_scroll_to_y(lyrics_view, 0, LV_ANIM_OFF);

	if (!lyrics_loaded) {
		lyrics_note_show(NULL); // still being read
		return;
	}
	if (lyrics_cur.count == 0) {
		lyrics_note_show("lyrics_none");
		return;
	}
	lyrics_note_show(NULL);

	for (int i = 0; i < lyrics_cur.count; i++) {
		lv_obj_t *line = lv_label_create(lyrics_view);
		lv_label_set_text(line, lyrics_cur.lines[i].text[0] ? lyrics_cur.lines[i].text : " ");
		lv_label_set_long_mode(line, LV_LABEL_LONG_WRAP);
		lv_obj_set_width(line, lv_pct(100));
		lv_obj_set_style_text_align(line, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_style_text_font(line, lyrics_font(), 0);
		lv_obj_set_style_text_opa(line, lyrics_cur.synced ? LYRICS_DIM_OPA : LV_OPA_COVER, 0);
		lv_obj_set_event_bubble(line, true);
		lv_obj_set_clickable(line, false);
	}
}

// Live font size change: every line grows or shrinks together, keeping the
// highlighted/non-highlighted hierarchy.
static void lyrics_apply_font(void) {
	if (!lyrics_view) {
		return;
	}
	const lv_font_t *font = lyrics_font();
	for (uint32_t i = 0; i < lv_obj_get_child_count(lyrics_view); i++) {
		lv_obj_set_style_text_font(lv_obj_get_child(lyrics_view, i), font, 0);
	}
	if (lyrics_note) {
		lv_obj_set_style_text_font(lyrics_note, font, 0);
	}
	lv_obj_update_layout(lyrics_view);
	lyrics_centred = false;
}

typedef struct {
	unsigned generation;
	char path[1024];
	char title[256];
	lyrics_t lyrics;
	bool found;
} lyrics_job_t;

static void lyrics_settle(void);

static void lyrics_arrived(void *user) {
	lyrics_job_t *job = user;
	if (job->generation == lyrics_generation && strcmp(job->path, lyrics_path) == 0) {
		lyrics_free(&lyrics_cur);
		lyrics_cur = job->lyrics; // handed over, found or empty
		lyrics_loaded = true;
		lyrics_fill();
		lyrics_settle();
	} else {
		lyrics_free(&job->lyrics);
	}
	free(job);
}

static void *lyrics_worker(void *arg) {
	lyrics_job_t *job = arg;
	job->found = lyrics_load(job->path, job->title, &job->lyrics);
	if (!gui_post(lyrics_arrived, job)) {
		lyrics_free(&job->lyrics);
		free(job);
	}
	return NULL;
}

// Only a file on the card or a cached YouTube Music track has words to show.
static bool lyrics_source_available(const device_state_t *state) {
	return playing_local_file(state) || ytmcache_owns(state->current_file);
}

static bool lyrics_available(void) {
	device_state_t state;
	device_state_get(&state);
	return lyrics_source_available(&state);
}

// The page is up, or on its way in or out under a finger.
static bool lyrics_on_screen(void) { return lyrics_pane && !lv_obj_is_hidden(lyrics_pane); }

// Words being read are not an idle screen: while the lyrics are up on an open
// player, the idle timer does not blank the panel under them. Asked again
// wherever either half changes; the hold itself ignores a call that changes
// nothing.
static void lyrics_screen_hold_update(void) { power_hold_screen_for_view(sheet_open && lyrics_on_screen()); }

// The words of the file playing are known before any swipe: on a track with
// none the swipe asks to download them, and the page goes away by itself on
// one.
static bool lyrics_has_words(void) { return lyrics_loaded && lyrics_cur.count > 0; }

// The lyrics of the file playing, read on a thread of their own as soon as it
// starts: the tags of a FLAC are read whole, pictures included, and that is
// not the interface's to wait for. Asked again only when the file changes.
static void lyrics_request(const device_state_t *state) {
	if (!state->current_file[0] || !lyrics_source_available(state)) {
		return;
	}
	if (strcmp(state->current_file, lyrics_path) == 0) {
		return;
	}
	snprintf(lyrics_path, sizeof(lyrics_path), "%s", state->current_file);
	lyrics_free(&lyrics_cur);
	lyrics_loaded = false;
	lyrics_generation++;
	lyrics_fill();

	lyrics_job_t *job = calloc(1, sizeof(*job));
	if (!job) {
		return;
	}
	job->generation = lyrics_generation;
	snprintf(job->path, sizeof(job->path), "%s", state->current_file);
	snprintf(job->title, sizeof(job->title), "%s", state->metadata.title);
	pthread_t thread;
	if (pthread_create(&thread, NULL, lyrics_worker, job) == 0) {
		pthread_detach(thread);
	} else {
		free(job);
	}
}

// Brings `label` to the middle of the column, always in the same short time
// whatever the distance, so the words step up like a typewriter's paper.
static void lyrics_centre(lv_obj_t *label) {
	lv_obj_update_layout(lyrics_view);
	lv_area_t line_area;
	lv_area_t view_area;
	lv_obj_get_coords(label, &line_area);
	lv_obj_get_coords(lyrics_view, &view_area);
	int32_t from = lv_obj_get_scroll_y(lyrics_view);
	int32_t to = from + (line_area.y1 + line_area.y2) / 2 - (view_area.y1 + view_area.y2) / 2;
	if (to < 0) {
		to = 0;
	}

	lv_anim_delete(lyrics_view, lyrics_scroll_exec);
	if (to == from) {
		return;
	}
	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, lyrics_view);
	lv_anim_set_exec_cb(&a, lyrics_scroll_exec);
	lv_anim_set_values(&a, from, to);
	lv_anim_set_duration(&a, LYRICS_STEP_MS);
	lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
	lv_anim_start(&a);
}

static void lyrics_paint_line(int index, bool lit) {
	if (!lyrics_view || index < 0 || index >= (int)lv_obj_get_child_count(lyrics_view)) {
		return;
	}
	lv_obj_t *label = lv_obj_get_child(lyrics_view, index);
	// Unlit, the line wears the column's colour (see lyrics_look()).
	if (lit) {
		lv_obj_set_style_text_color(label, lyrics_highlight_color(), 0);
	} else {
		lv_obj_remove_local_style_prop(label, LV_STYLE_TEXT_COLOR, 0);
	}
	lv_obj_set_style_text_opa(label, lit ? LV_OPA_COVER : LYRICS_DIM_OPA, 0);
}

static void lyrics_repaint_lit(void) { lyrics_paint_line(lyrics_lit, true); }

// The line being sung, lit and held in the middle of the column. Once a
// finger has scrolled the words, the column comes back to it a few seconds
// after the finger stops -- or, with the music paused, once it plays again:
// until then the words stay where the finger left them.
static void lyrics_follow(double seconds) {
	if (!lyrics_on_screen() || !lyrics_view || !lyrics_cur.synced || lyrics_cur.count == 0) {
		return;
	}
	int32_t ms = (int32_t)(seconds * 1000.0);
	if (lyrics_tap_ms >= 0) {
		// Until the player reports a position near the tapped line, the one
		// it reports is from before the jump: following it would send the
		// column back there and then forward again.
		if ((int32_t)(lv_tick_get() - lyrics_tap_until) < 0 && LV_ABS(ms - lyrics_tap_ms) > 1500) {
			return;
		}
		lyrics_tap_ms = -1;
	}
	int line = lyrics_line_at(&lyrics_cur, ms);
	if (line != lyrics_lit) {
		lyrics_paint_line(lyrics_lit, false);
		lyrics_lit = line;
		lyrics_paint_line(line, true);
		lyrics_centred = false;
	}

	if (lyrics_centred) {
		return;
	}
	if (lyrics_user_until &&
		((int32_t)(lv_tick_get() - lyrics_user_until) < 0 || audio_get_status() != AUDIO_STATUS_PLAYING)) {
		return;
	}
	lyrics_user_until = 0;
	lyrics_centred = true;
	if (line >= 0 && line < (int)lv_obj_get_child_count(lyrics_view)) {
		lyrics_centre(lv_obj_get_child(lyrics_view, line));
	} else {
		lyrics_centre(lv_obj_get_child(lyrics_view, 0));
	}
}

static void cover_tap_cancel(void);

static void lyrics_scroll_cb(lv_event_t *e) {
	(void)e;
	// A finger, not the column following the music: that scrolls from a timer.
	if (lv_indev_active()) {
		cover_tap_cancel();
		lv_anim_delete(lyrics_view, lyrics_scroll_exec);
		lyrics_user_until = lv_tick_get() + LYRICS_USER_HOLD_MS;
		lyrics_centred = false;
	}
}

// The blurred sleeve the words sit on: the same sleeve the player shows,
// blurred exactly as its backdrop is, over it. NULL while there is none -- and
// always NULL in Metro layout, whose black page shows no blurred copy behind
// anything, the words included: they sit on the black and take the light
// colour (see lyrics_look()).
static const lv_image_dsc_t *lyrics_backdrop(void) {
	if (metro_layout_now()) {
		return NULL;
	}
	return lyrics_cover_pic.pixels ? &lyrics_cover_pic.dsc : NULL;
}

// Keeps the title and artist at the top saying what the row below says.
static void lyrics_head_sync(void) {
	if (!lyrics_head || !song_title_label || !song_artist_label) {
		return;
	}
	scrolltext_set(lyrics_head_title, lv_label_get_text(song_title_label));
	scrolltext_set(lyrics_head_artist, lv_label_get_text(song_artist_label));
}

// The words take the player's own stack: its background stays as it is (the
// blurred block behind the controls, or Studio's across the screen), and the
// sleeve over it is swapped for the same picture blurred exactly as that
// background is. Put on in one step when the words start to come in, not faded
// with the finger: a screen-sized blend redrawn on every frame of the swipe is
// what this processor cannot keep up with. Only with a picture to show;
// without one the page keeps its own background, whole, and the words take the
// theme's colours.
// The backdrop whose luminance picks the chrome ink: the blurred sleeve over
// the player's own backdrop when the words have taken the page over,
// otherwise the controls / Studio backdrop (the held one while an arrival
// still shows it). NULL in Metro layout, which shows no blurred copy.
static const cover_image_t *player_ink_backdrop(void) {
	if (metro_layout_now()) {
		return NULL;
	}
	if (lyrics_look_on && !layout_studio_now && lyrics_cover_pic.pixels) {
		return &lyrics_cover_pic;
	}
	if (backdrop_fx_active && held_backdrop.pixels) {
		return &held_backdrop;
	}
	if (current_backdrop.pixels) {
		return &current_backdrop;
	}
	if (held_backdrop.pixels) {
		return &held_backdrop;
	}
	return NULL;
}

// The inks for the words, when they sit on the blurred sleeve (never Metro's
// black).
static bool lyrics_backdrop_ink(lv_color_t *ink, lv_color_t *secondary, float *lum_out) {
	if (metro_layout_now() || !lyrics_backdrop()) {
		return false;
	}
	float lum = cover_image_luminance(&lyrics_cover_pic);
	if (lum < 0.0f) {
		return false;
	}
	uint32_t rgb;
	ink_pair_for_luminance(lum, ink, secondary, &rgb);
	if (lum_out) {
		*lum_out = lum;
	}
	return true;
}

static void lyrics_look(bool on) {
	lv_obj_t *cover = layout_studio_now ? studio_cover : cover_img;
	if (metro_layout_now()) {
		on = false; // Metro shows no blurred copy
	}
	if (on && !lyrics_cover_pic.pixels) {
		on = false;
	}
	if (cover) {
		if (on) {
			lv_image_set_src(cover, &lyrics_cover_pic.dsc);
		} else if (lyrics_look_on && current_cover.pixels) {
			lv_image_set_src(cover, &current_cover.dsc);
		}
	}
	lyrics_look_on = on;
	// The words follow the backdrop's effective luminance; over Metro
	// layout's black page (no sleeve to blur) they stay white, and over the
	// page's own background where there is neither picture they keep the
	// theme's colours.
	lv_color_t ink, secondary;
	float lum = -1.0f;
	if (!lyrics_backdrop_ink(&ink, &secondary, &lum)) {
		bool on_dark = lyrics_backdrop() != NULL || metro_layout_now();
		ink = on_dark ? lv_color_white() : theme()->text_primary;
		secondary = on_dark ? lv_color_make(200, 200, 200) : theme()->text_secondary;
		lum = on_dark ? 0.0f : cover_relative_luminance(lv_color_to_u32(theme()->screen_bg));
	}
	lyrics_backdrop_lum = lum;
	lyrics_backdrop_lum_valid = true;
	lv_obj_set_style_text_color(lyrics_view, ink, 0);
	lv_obj_set_style_text_color(lyrics_note, ink, 0);
	lv_obj_set_style_text_color(lyrics_head_title, ink, 0);
	lv_obj_set_style_text_color(lyrics_head_artist, secondary, 0);
	lyrics_repaint_lit();
	// The controls on the same surface follow the same ink (this also runs
	// when the words page comes or goes, which changes the background under
	// them from the controls' own block to the full-screen copy and back).
	set_over_cover(chrome_over_cover);
	alt_backdrop_sync();
}

// What travels with the sleeve: it goes out to the left as the words come in.
static void lyrics_shift(lv_obj_t *obj, int32_t x) {
	if (!obj) {
		return;
	}
	if (x == 0) {
		lv_obj_remove_local_style_prop(obj, LV_STYLE_TRANSLATE_X, 0);
	} else {
		lv_obj_set_style_translate_x(obj, x, 0);
	}
}

// The star of the arrangement with the shape of the track, which lives in a
// disc on the sleeve: while the words are up it moves to the head, at the
// right of the names, and back into its disc when they go.
static bool lyrics_star_up;

static void lyrics_star_to_head(bool up) {
	if (up == lyrics_star_up || !fav_btn_obj || !alt_fav_circle) {
		return;
	}
	lyrics_star_up = up;
	if (up) {
		lv_obj_set_parent(fav_btn_obj, lyrics_head);
		lv_obj_align(fav_btn_obj, LV_ALIGN_RIGHT_MID, 0, 0);
	} else {
		lv_obj_set_parent(fav_btn_obj, alt_fav_circle);
		lv_obj_center(fav_btn_obj);
	}
}

// The button at the top right while the words are all the way in: it looks them
// up on LRCLIB again, to pick others in their place. Beside the star or the
// ellipsis where an arrangement keeps one up there, in the corner otherwise.
static lv_obj_t *lyrics_find_icon;
static lv_obj_t *lyrics_find_narrowed; // the names' column, made room in

// Right inset for the source badges: clear of the queue button and of the
// lyrics search button when each is on screen. All badges share one line/corner
// so none of them can sit under a corner button's hit area.
static int top_right_badge_inset(void) {
	int inset = BADGE_INSET;
	if (lyrics_find_btn && !lv_obj_is_hidden(lyrics_find_btn)) {
		int need = STUDIO_MARGIN + LYRICS_FIND_BTN + 4;
		if (need > inset) {
			inset = need;
		}
	}
	if (queue_btn && !lv_obj_is_hidden(queue_btn)) {
		bool lyrics_shown = lyrics_find_btn && !lv_obj_is_hidden(lyrics_find_btn);
		int need = player_queue_btn_inset(player_padding, lyrics_shown) + PLAYER_QUEUE_BTN_SIZE + 4;
		if (need > inset) {
			inset = need;
		}
	}
	return inset;
}

static void place_source_badges(void) {
	int inset = top_right_badge_inset();
	int y = badge_top();
	lv_obj_t *const marks[] = {live_badge, qobuz_badge, tidal_badge, podcast_badge};
	for (size_t i = 0; i < sizeof(marks) / sizeof(marks[0]); i++) {
		if (marks[i]) {
			lv_obj_align(marks[i], LV_ALIGN_TOP_RIGHT, -inset, y);
		}
	}
	ytm_badge_place();
}

// The names at the top give up the button's width on both sides, so a long
// title stays centred and stops short of it.
static void lyrics_find_make_room(lv_obj_t *col) {
	if (col == lyrics_find_narrowed) {
		return;
	}
	if (lyrics_find_narrowed) {
		int32_t w = lv_obj_get_style_width(lyrics_find_narrowed, 0);
		lv_obj_set_width(lyrics_find_narrowed, w + 2 * LYRICS_FIND_BTN);
	}
	if (col) {
		int32_t w = lv_obj_get_style_width(col, 0);
		lv_obj_set_width(col, w - 2 * LYRICS_FIND_BTN);
	}
	lyrics_find_narrowed = col;
}

static void lyrics_find_sync(bool full) {
	if (!lyrics_find_btn) {
		return;
	}
	bool show = full && lyrics_now;
	if (!show) {
		lv_obj_set_hidden(lyrics_find_btn, true);
		lyrics_find_make_room(NULL);
		queue_btn_sync();
		return;
	}
	int width = layout_studio_now ? studio_box_w : cover_box_w;
	int beside = 0;
	if (layout_studio_now && more_btn_obj) {
		beside = lv_obj_get_width(more_btn_obj);
	} else if (layout_alt_now && fav_btn_obj) {
		beside = lv_obj_get_width(fav_btn_obj);
	}
	lv_obj_set_pos(lyrics_find_btn, width - STUDIO_MARGIN - beside - LYRICS_FIND_BTN, back_btn_centre_y() - LYRICS_FIND_BTN / 2);
	lyrics_find_make_room(layout_studio_now ? studio_text_col : layout_alt_now ? lyrics_head_col : NULL);
	// The ink of the names beside it: the backdrop's adaptive ink over the
	// blurred sleeve, white where that gives none, and the theme's own over
	// the page's background.
	lv_color_t find_ink = theme()->text_primary;
	if (lyrics_backdrop()) {
		lv_color_t secondary;
		if (!lyrics_backdrop_ink(&find_ink, &secondary, NULL)) {
			find_ink = lv_color_white();
		}
	}
	lv_obj_set_style_image_recolor(lyrics_find_icon, find_ink, 0);
	lv_obj_set_hidden(lyrics_find_btn, false);
	lv_obj_move_foreground(lyrics_find_btn);
	queue_btn_sync();
}

// Everything the swipe moves, at `progress` of the way from the sleeve (0)
// to the words (LYRICS_FULL). Only positions change from one frame to the
// next; at 0 every style touched is handed back, so the arrangement is
// exactly what it was before the first swipe.
static void lyrics_progress_apply(int32_t progress) {
	if (!lyrics_pane) {
		return;
	}
	if (progress < 0) {
		progress = 0;
	}
	if (progress > LYRICS_FULL) {
		progress = LYRICS_FULL;
	}
	lyrics_progress = progress;
	lyrics_find_sync(progress == LYRICS_FULL);
	bool rest = progress == 0;
	int32_t travel = cover_box_w - lyrics_pane_x;

	if (rest) {
		lv_obj_set_hidden(lyrics_pane, true);
	} else if (lv_obj_is_hidden(lyrics_pane)) {
		lv_obj_set_hidden(lyrics_pane, false);
		lv_obj_move_foreground(lyrics_pane);
	}
	lyrics_screen_hold_update();
	lv_obj_set_x(lyrics_pane, lyrics_pane_x + travel * (LYRICS_FULL - progress) / LYRICS_FULL);
	if (rest || !lyrics_look_on) {
		lyrics_look(!rest);
	}

	int32_t away = -(int32_t)cover_box_w * progress / LYRICS_FULL;
	// While the words are over the sleeve it stays put: it is their background,
	// blurred, not something they push out.
	if (layout_studio_now) {
		lyrics_shift(studio_cover, lyrics_look_on ? 0 : away);
		lyrics_shift(studio_empty, away);
		lyrics_shift(studio_quality, away);
		return;
	}
	if (!layout_alt_now) {
		lyrics_shift(cover_img, lyrics_look_on ? 0 : away);
		lyrics_shift(cover_placeholder_icon, away);
		return; // the names stay in their row below the sleeve
	}

	bool full = progress == LYRICS_FULL;
	// With the shape of the track the cover and its pills are hidden while the
	// words are up, leaving the full-screen backdrop behind them; at rest they
	// come back in place.
	alt_art_overlays_hide(player_alt_lyrics_hide(layout_alt_now, progress));
	lyrics_shift(cover_img, 0);
	lyrics_shift(cover_placeholder_icon, 0);
	lyrics_shift(alt_text_col, 0);
	lyrics_shift(alt_fav_circle, 0);
	lyrics_star_to_head(full);
	if (full) {
		lyrics_head_sync();
		lv_obj_set_hidden(lyrics_head, false);
		lv_obj_move_foreground(lyrics_head);
		if (lyrics_find_btn && !lv_obj_is_hidden(lyrics_find_btn)) {
			lv_obj_move_foreground(lyrics_find_btn);
		}
	} else {
		lv_obj_set_hidden(lyrics_head, true);
	}
}

// While the page moves, the fade at its edges is left off: it is drawn by
// rendering the column into a layer of its own and masking it, which is fine
// once a scroll step and far too much for every frame of a swipe.
static void lyrics_fade(bool on) {
	if (lyrics_view && lyrics_mask_pixels) {
		lv_obj_set_style_bitmap_mask_src(lyrics_view, on ? &lyrics_mask : NULL, 0);
	}
}

static void lyrics_progress_exec(void *obj, int32_t value) {
	(void)obj;
	lyrics_progress_apply(value);
}

static void lyrics_slid_cb(lv_anim_t *a) {
	(void)a;
	lyrics_fade(true);
}

static void lyrics_slide_to(int32_t progress) {
	lv_anim_delete(lyrics_pane, lyrics_progress_exec);
	if (lyrics_progress == progress) {
		lyrics_progress_apply(progress);
		lyrics_fade(true);
		return;
	}
	lyrics_fade(false);
	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, lyrics_pane);
	lv_anim_set_exec_cb(&a, lyrics_progress_exec);
	lv_anim_set_values(&a, lyrics_progress, progress);
	lv_anim_set_duration(&a, LYRICS_SLIDE_MS);
	lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
	lv_anim_set_completed_cb(&a, lyrics_slid_cb);
	lv_anim_start(&a);
}

// The head's place: Studio's, between the chevron and the right edge.
static int lyrics_head_top(void) {
	int head_top = back_btn_centre_y() - STUDIO_HEAD_H / 2;
	return head_top < 2 ? 2 : head_top;
}

// Where the page goes in the arrangement on show: in Studio from under the
// head to above the controls, over the sleeve; with the shape of the track
// from under the head that takes the names; in the standard arrangement from
// under the chevron. Outside Studio the page covers the whole square.
static void lyrics_layout(void) {
	if (!lyrics_pane) {
		return;
	}
	int head_bottom = lyrics_head_top() + STUDIO_HEAD_H + STUDIO_BADGE_GAP;
	int top = layout_alt_now || layout_studio_now ? head_bottom : back_btn_centre_y() + 28;
	int pane_y = 0;
	int x = 0, w = cover_box_w, h = cover_box_h - top;
	if (layout_studio_now) {
		pane_y = top;
		int bottom = studio_box_h - STUDIO_BOTTOM;
		if (layout_wave_now && wave_canvas) {
			bottom -= WAVE_HEIGHT - PROGRESS_TRACK_HEIGHT;
		}
		x = STUDIO_MARGIN;
		w = studio_box_w - 2 * STUDIO_MARGIN;
		h = bottom - top;
	}
	lyrics_pane_x = x;
	int view_x = layout_studio_now ? 0 : STUDIO_MARGIN;
	int view_y = top - pane_y;
	int view_w = w - 2 * view_x;

	// Into the new arrangement with the styles of the old one handed back.
	lv_anim_delete(lyrics_pane, lyrics_progress_exec);
	lyrics_progress_apply(0);
	// apply_layout() has just put the star where this arrangement keeps it,
	// and the head belongs to the one before.
	lyrics_star_up = false;
	if (lyrics_head) {
		lv_obj_set_hidden(lyrics_head, true);
	}

	lv_obj_set_y(lyrics_pane, pane_y);
	lv_obj_set_size(lyrics_pane, w, h + view_y);
	lv_obj_set_pos(lyrics_view, view_x, view_y);
	lv_obj_set_size(lyrics_view, view_w, h);
	lyrics_view_h = h;
	lyrics_pad();
	lyrics_mask_build(view_w, h);
	lv_obj_set_size(lyrics_note, view_w, LV_SIZE_CONTENT);
	lv_obj_set_pos(lyrics_note, view_x, view_y + h / 2 - 20);

	if (lyrics_head) {
		lv_obj_set_pos(lyrics_head, STUDIO_MARGIN, lyrics_head_top());
		lv_obj_set_size(lyrics_head, cover_box_w - 2 * STUDIO_MARGIN, STUDIO_HEAD_H);
	}
	lyrics_progress_apply(lyrics_now ? LYRICS_FULL : 0);
}

// Brings the page up, or puts it away, and remembers it either way: it stays
// up from one track to the next.
static void lyrics_commit(bool on) {
	// The lyrics page shifts the same sleeve the cover slide moves and
	// dresses the same surfaces the backdrop arrival fades over: taking
	// it up (or putting it away) ends any ride in flight first, landed
	// on the canonical pictures, so the two never write the same style
	// property on the same frame.
	if (on) {
		cover_fx_cancel_pending();
	}
	backdrop_fx_finalize();
	lyrics_wanted = on;
	device_state_t state;
	device_state_get(&state);
	lyrics_allowed = on && lyrics_source_available(&state);
	lyrics_now = lyrics_allowed && lyrics_has_words();
	if (lyrics_now) {
		lyrics_slide_to(LYRICS_FULL);
		lyrics_request(&state);
		lyrics_follow(state.progress_current_secs);
	} else {
		lyrics_slide_to(0);
	}
}

// Double tap on the sleeve toggles lyrics when swipe gestures are on. The
// single tap keeps its toggle action but waits out the same 400 ms window as
// LVGL's double click (and the book's bookmark double tap) before acting, so
// the two taps of a double tap never toggle twice. Only a tap on the sleeve
// (or the lyrics page over it) arms this; controls never reach it.
#define COVER_DOUBLE_TAP_MS LV_INDEV_DEF_DOUBLE_CLICK_TIME
#define COVER_DOUBLE_TAP_PX 60

static bool cover_tap_pending; // single toggle waiting for a possible second tap
static uint32_t cover_tap_at;
static lv_point_t cover_tap_point;
static const void *cover_tap_target; // cover surface or lyric line the first tap hit
static lv_timer_t *cover_tap_timer;

static void cover_tap_cancel(void) {
	cover_tap_pending = false;
	cover_tap_at = 0;
	cover_tap_target = NULL;
	if (cover_tap_timer) {
		lv_timer_pause(cover_tap_timer);
	}
}

// Anything the sleeve does not own over it: an overlay opening while a single
// tap waits out the double-tap window must not get a toggle behind it.
static bool cover_tap_overlay_open(void) {
	return quickpanel_is_open() || popover_is_open() || confirm_is_open() || gui_popup_visible() ||
		   gui_modal_visible() || powermenu_is_open() || volume_overlay_is_visible() || screensaver_is_visible() ||
		   screensavergrid_is_visible() || timeset_is_open() || !power_screen_is_on();
}

static void cover_tap_flush(void) {
	if (!cover_tap_pending) {
		return;
	}
	cover_tap_pending = false;
	cover_tap_at = 0;
	cover_tap_target = NULL;
	if (cover_tap_timer) {
		lv_timer_pause(cover_tap_timer);
	}
	if (!cover_tap_overlay_open() && sheet_open && power_screen_is_on() && player_swipe_gestures() && lyrics_pane) {
		lyrics_commit(!lyrics_now);
	}
}

static void cover_tap_timer_cb(lv_timer_t *timer) {
	(void)timer;
	cover_tap_flush();
}

static bool cover_tap_is_double(const lv_point_t *p, const void *target) {
	if (!cover_tap_at || cover_tap_target != target || lv_tick_elaps(cover_tap_at) > COVER_DOUBLE_TAP_MS) {
		return false;
	}
	if (LV_ABS(p->x - cover_tap_point.x) > COVER_DOUBLE_TAP_PX ||
		LV_ABS(p->y - cover_tap_point.y) > COVER_DOUBLE_TAP_PX) {
		return false;
	}
	cover_tap_cancel();
	return true;
}

// A single tap that toggles lyrics: wait out the double-tap window first. If
// the second tap lands soon and near on the same surface, one toggle happens
// at once instead of two.
static void cover_tap_toggle(const lv_point_t *p, const void *target) {
	if (cover_tap_is_double(p, target)) {
		lyrics_commit(!lyrics_now);
		return;
	}
	if (cover_tap_pending) {
		cover_tap_flush();
	} else {
		cover_tap_cancel();
	}
	cover_tap_pending = true;
	cover_tap_at = lv_tick_get();
	cover_tap_point = *p;
	cover_tap_target = target;
	if (!cover_tap_timer) {
		cover_tap_timer = lv_timer_create(cover_tap_timer_cb, COVER_DOUBLE_TAP_MS, NULL);
	}
	lv_timer_reset(cover_tap_timer);
	lv_timer_resume(cover_tap_timer);
}

// A tap on a timed lyric line seeks at once (its existing single-tap action).
// Record it too, keyed by that line's object, so a quick second tap on the
// SAME line closes the page while a tap on a neighbouring line still seeks.
static bool cover_tap_line(const lv_point_t *p, const void *line) {
	if (cover_tap_is_double(p, line)) {
		lyrics_commit(!lyrics_now);
		return true;
	}
	if (cover_tap_pending) {
		cover_tap_flush();
	} else {
		cover_tap_cancel();
	}
	cover_tap_at = lv_tick_get();
	cover_tap_point = *p;
	cover_tap_target = line;
	return false;
}

// The words for the file playing have been read: a page wanted and up stays
// up if there are any and goes if there are none; one wanted and put away for
// a track without words comes back on the first track that has some.
static void lyrics_settle(void) {
	bool now = lyrics_allowed && lyrics_has_words();
	if (now == lyrics_now || !lyrics_pane) {
		return;
	}
	lyrics_now = now;
	lyrics_slide_to(now ? LYRICS_FULL : 0);
	if (now) {
		device_state_t state;
		device_state_get(&state);
		lyrics_follow(state.progress_current_secs);
	}
}

// ---------------------------------------------------------------------------
// Words from LRCLIB, for a file with none
// ---------------------------------------------------------------------------

typedef struct {
	char path[1024];
	char title[256];
	char artist[256];
	char album[256];
	int duration;
	lrclib_result_t result;
	lrclib_record_t *records;
	int count;
} lyrics_fetch_t;

static bool lyrics_fetching; // one search at a time

void player_lyrics_reload(const char *path) {
	device_state_t state;
	device_state_get(&state);
	if (!path || strcmp(state.current_file, path) != 0) {
		return;
	}
	// Read again, from the .lrc now beside the file. Words that were up stay up
	// and change in place; otherwise the page is wanted, and comes in when the
	// words arrive (lyrics_settle()).
	bool up = lyrics_now;
	lyrics_path[0] = '\0';
	lyrics_request(&state);
	if (!up) {
		lyrics_commit(true);
	}
}

static void lyrics_fetched(void *user) {
	lyrics_fetch_t *job = user;
	lyrics_fetching = false;
	toast_busy_end();

	switch (job->result) {
	case LRCLIB_OK: {
		// The list is for the track it was asked about, over the player it was
		// asked from; with either gone it is no longer wanted.
		device_state_t state;
		device_state_get(&state);
		if (sheet_open && strcmp(state.current_file, job->path) == 0) {
			lyricsearch_open(job->path, job->records, job->count);
			job->records = NULL;
		}
		break;
	}
	case LRCLIB_INSTRUMENTAL:
		toast_plain("lyrics_instrumental");
		break;
	case LRCLIB_NOT_FOUND:
		toast_plain("lyrics_not_found");
		break;
	case LRCLIB_NO_TAGS:
		toast_error("lyrics_no_tags");
		break;
	default:
		toast_error("lyrics_download_failed");
		break;
	}
	lrclib_free(job->records, job->count);
	free(job);
}

static void *lyrics_fetch_worker(void *arg) {
	lyrics_fetch_t *job = arg;
	if (ytmcache_owns(job->path)) {
		job->result = lrclib_ytm_search(job->path, &job->records, &job->count);
	} else {
		job->result = lrclib_search(job->title, job->artist, job->album, job->duration, &job->records, &job->count);
	}
	if (!gui_post(lyrics_fetched, job)) {
		lrclib_free(job->records, job->count);
		free(job);
	}
	return NULL;
}

static void lyrics_search_run(void);

// ---------------------------------------------------------------------------
// Wi-Fi switched on for a search
//
// With Wi-Fi off the question offers to switch it on instead of searching; the
// search then starts by itself once the link has an address, for the file that
// was playing when the question was answered.
// ---------------------------------------------------------------------------

#define LYRICS_WIFI_POLL_MS 500
#define LYRICS_WIFI_WAIT_MS 30000

static lv_timer_t *lyrics_wifi_timer;
static uint32_t lyrics_wifi_since;
static char lyrics_wifi_path[1024];

static bool lyrics_wifi_online(void) {
	wifi_status_t wifi;
	wifi_get_status(&wifi);
	return wifi.state == WIFI_STATE_CONNECTED && wifi.ip[0] != '\0';
}

static void lyrics_wifi_wait_end(void) {
	if (lyrics_wifi_timer) {
		lv_timer_delete(lyrics_wifi_timer);
		lyrics_wifi_timer = NULL;
	}
}

static void lyrics_wifi_tick_cb(lv_timer_t *t) {
	(void)t;
	device_state_t state;
	device_state_get(&state);
	// Another track, or Wi-Fi switched off again: the search is no longer wanted.
	if (!wifi_get_enabled() || strcmp(state.current_file, lyrics_wifi_path) != 0) {
		lyrics_wifi_wait_end();
		toast_busy_end();
		return;
	}
	if (lyrics_wifi_online()) {
		lyrics_wifi_wait_end();
		toast_busy_end();
		lyrics_search_run();
		return;
	}
	if (lv_tick_elaps(lyrics_wifi_since) >= LYRICS_WIFI_WAIT_MS) {
		lyrics_wifi_wait_end();
		toast_busy_end();
		toast_error("lyrics_wifi_failed");
	}
}

static void lyrics_enable_wifi_cb(void *user) {
	(void)user;
	device_state_t state;
	device_state_get(&state);
	if (!state.current_file[0] || !lyrics_source_available(&state)) {
		return;
	}
	snprintf(lyrics_wifi_path, sizeof(lyrics_wifi_path), "%s", state.current_file);
	wifi_set_enabled(true);
	lyrics_wifi_since = lv_tick_get();
	if (!lyrics_wifi_timer) {
		lyrics_wifi_timer = lv_timer_create(lyrics_wifi_tick_cb, LYRICS_WIFI_POLL_MS, NULL);
	}
	toast_busy_dismissable("lyrics_wifi_connecting");
}

// Wi-Fi is off and can be switched on: the question offers that in place of
// the search.
static bool lyrics_offer_wifi(void) {
	if (lyrics_wifi_timer) {
		toast_busy_dismissable("lyrics_wifi_connecting");
		return true;
	}
	if (wifi_get_enabled() || !wifi_available()) {
		return false;
	}
	confirm_show("lyrics_download_title", "lyrics_wifi_off_note", "lyrics_enable_wifi", lyrics_enable_wifi_cb, NULL);
	return true;
}

// The file playing looked up on LRCLIB, on a thread of its own; what is found
// is listed to pick from.
static void lyrics_search_start(void) {
	if (!lyrics_fetching && lyrics_offer_wifi()) {
		return;
	}
	lyrics_search_run();
}

static void lyrics_search_run(void) {
	if (lyrics_fetching) {
		toast_busy_dismissable("lyrics_downloading");
		return;
	}
	wifi_status_t wifi;
	wifi_get_status(&wifi);
	if (wifi.state != WIFI_STATE_CONNECTED) {
		toast_error("lyrics_no_wifi");
		return;
	}
	device_state_t state;
	device_state_get(&state);
	if (!state.current_file[0] || !lyrics_source_available(&state)) {
		return;
	}

	lyrics_fetch_t *job = calloc(1, sizeof(*job));
	if (!job) {
		return;
	}
	snprintf(job->path, sizeof(job->path), "%s", state.current_file);
	snprintf(job->title, sizeof(job->title), "%s", state.metadata.title);
	// The track's own performer is who LRCLIB files it under; the album's
	// artist only when the track names none.
	snprintf(job->artist, sizeof(job->artist), "%s", state.metadata.artist[0] ? state.metadata.artist : state.metadata.album_artist);
	snprintf(job->album, sizeof(job->album), "%s", state.metadata.album);
	job->duration = (int)(state.progress_total_secs + 0.5);

	pthread_t thread;
	if (pthread_create(&thread, NULL, lyrics_fetch_worker, job) != 0) {
		free(job);
		return;
	}
	pthread_detach(thread);
	lyrics_fetching = true;
	// A tap puts the spinner away while LRCLIB is asked again after a failure;
	// the list still opens when the answer comes.
	toast_busy_dismissable("lyrics_downloading");
}

// The answer to the question below.
static void lyrics_download_cb(void *user) {
	(void)user;
	lyrics_search_start();
}

// The button over the words: other words for the same file, in their place.
static void lyrics_find_cb(lv_event_t *e) {
	(void)e;
	if (player_sheet_drag_active()) {
		return;
	}
	lyrics_search_start();
}

// A swipe to the words of a file that has none.
static void lyrics_offer_download(void) {
	if (lyrics_fetching) {
		toast_busy_dismissable("lyrics_downloading");
		return;
	}
	if (lyrics_offer_wifi()) {
		return;
	}
	confirm_show("lyrics_download_title", "lyrics_download_note", "lyrics_download", lyrics_download_cb, NULL);
}

// The swipe that pulls the page in (on the sleeve, right to left) or pushes it
// out (on the words, left to right). `opening` is the user data. Sideways
// only: a movement that reads as vertical is the column being scrolled, and
// a swipe the other way on the sleeve is the player being put away.
static bool lyrics_swiped; // the release that ends a swipe is not a tap on a line

static void lyrics_swiped_clear_cb(void *unused) {
	(void)unused;
	lyrics_swiped = false;
}

static void lyrics_drag_cb(lv_event_t *e) {
	static lv_point_t start;
	static bool tracking;
	static bool engaged;
	static bool asking; // no words to pull in: the swipe offers to download them

	bool opening = (bool)(uintptr_t)lv_event_get_user_data(e);
	lv_event_code_t code = lv_event_get_code(e);
	lv_indev_t *indev = lv_indev_active();
	if (!indev || !lyrics_pane) {
		return;
	}
	if (player_swipe_gestures()) {
		return; // horizontal swipes are track changes now; double tap toggles lyrics
	}

	if (code == LV_EVENT_PRESSED) {
		tracking = opening ? !lyrics_now && lyrics_available() && lyrics_loaded : lyrics_now;
		asking = opening && !lyrics_has_words();
		engaged = false;
		lv_indev_get_point(indev, &start);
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
		if (!engaged) {
			if (lv_indev_get_scroll_obj(indev)) {
				tracking = false; // the column is being scrolled
				return;
			}
			if (LV_ABS(dy) >= LYRICS_DRAG_PX && LV_ABS(dy) > LV_ABS(dx)) {
				tracking = false;
				return;
			}
			if (LV_ABS(dx) < LYRICS_DRAG_PX || LV_ABS(dx) < 2 * LV_ABS(dy)) {
				return;
			}
			if ((opening && dx > 0) || (!opening && dx < 0)) {
				tracking = false; // the other way: not this gesture
				return;
			}
			engaged = true;
			cover_tap_cancel();
			lyrics_swiped = true;
			if (asking) {
				return; // the sleeve stays: there is no page to bring
			}
			lv_anim_delete(lyrics_pane, lyrics_progress_exec);
			lyrics_fade(false);
			if (opening) {
				lyrics_progress_apply(1); // up, so the request below finds it on screen
				device_state_t state;
				device_state_get(&state);
				lyrics_request(&state);
				lyrics_follow(state.progress_current_secs);
			}
		}
		if (asking) {
			return;
		}
		int32_t moved = (int32_t)dx * LYRICS_FULL / cover_box_w;
		lyrics_progress_apply(opening ? -moved : LYRICS_FULL - moved);
		return;
	}

	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		tracking = false;
		if (!engaged) {
			return;
		}
		engaged = false;
		bool far = LV_ABS(dx) > cover_box_w / LYRICS_COMMIT_FRACTION;
		if (asking) {
			if (far) {
				lyrics_offer_download();
			}
		} else {
			lyrics_commit(opening ? far : !far);
		}
		// Cleared after this gesture's CLICKED has been seen, as for the sheet.
		lv_async_call(lyrics_swiped_clear_cb, NULL);
	}
}

// A tap on a timed line plays from where it is sung.
static void lyrics_tap_cb(lv_event_t *e) {
	(void)e;
	if (lyrics_swiped || !lyrics_view) {
		return;
	}
	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		return;
	}
	lv_point_t p;
	lv_indev_get_point(indev, &p);
	bool gestures_on = player_swipe_gestures() && lyrics_now;
	if (!lyrics_cur.synced) {
		if (gestures_on) {
			cover_tap_toggle(&p, lyrics_view); // tap off a line toggles the lyrics page
		}
		return;
	}
	uint32_t count = lv_obj_get_child_count(lyrics_view);
	for (uint32_t i = 0; i < count && i < (uint32_t)lyrics_cur.count; i++) {
		lv_area_t area;
		lv_obj_t *line = lv_obj_get_child(lyrics_view, i);
		lv_obj_get_coords(line, &area);
		// The gap between two lines belongs to the one above it.
		if (p.y >= area.y1 && p.y <= area.y2 + LYRICS_LINE_GAP) {
			if (gestures_on && cover_tap_line(&p, line)) {
				return; // second tap of a double tap on the same line closes the page
			}
			int32_t ms = lyrics_cur.lines[i].ms;
			if (ms < 0) {
				return;
			}
			device_state_seek((double)ms / 1000.0);
			// Back to following at once: the finger chose this line.
			lyrics_user_until = 0;
			lyrics_centred = false;
			lyrics_follow((double)ms / 1000.0);
			lyrics_tap_ms = ms;
			lyrics_tap_until = lv_tick_get() + LYRICS_TAP_WAIT_MS;
			return;
		}
	}
	if (gestures_on) {
		cover_tap_toggle(&p, lyrics_view); // tap off a line toggles the lyrics page
	}
}

static void lyrics_build(void) {
	lyrics_pane = lv_obj_create(cover_panel);
	lv_obj_remove_style_all(lyrics_pane);
	lv_obj_set_ignore_layout(lyrics_pane, true);
	lv_obj_set_scrollable(lyrics_pane, false);
	// Presses on the page outside the column go to the sleeve under it.
	lv_obj_set_clickable(lyrics_pane, false);
	lv_obj_set_hidden(lyrics_pane, true);

	lyrics_view = lv_obj_create(lyrics_pane);
	lv_obj_remove_style_all(lyrics_view);
	lv_obj_set_ignore_layout(lyrics_view, true);
	lv_obj_set_flex_flow(lyrics_view, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(lyrics_view, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_row(lyrics_view, LYRICS_LINE_GAP, 0);
	lv_obj_set_style_pad_hor(lyrics_view, 8, 0);
	lv_obj_set_scroll_dir(lyrics_view, LV_DIR_VER);
	lv_obj_set_scrollbar_mode(lyrics_view, LV_SCROLLBAR_MODE_OFF);
	lv_obj_add_event_cb(lyrics_view, lyrics_scroll_cb, LV_EVENT_SCROLL_BEGIN, NULL);
	lv_obj_add_event_cb(lyrics_view, lyrics_tap_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_add_event_cb(lyrics_view, lyrics_drag_cb, LV_EVENT_PRESSED, (void *)(uintptr_t) false);
	lv_obj_add_event_cb(lyrics_view, lyrics_drag_cb, LV_EVENT_PRESSING, (void *)(uintptr_t) false);
	lv_obj_add_event_cb(lyrics_view, lyrics_drag_cb, LV_EVENT_RELEASED, (void *)(uintptr_t) false);
	lv_obj_add_event_cb(lyrics_view, lyrics_drag_cb, LV_EVENT_PRESS_LOST, (void *)(uintptr_t) false);

	lyrics_note = lv_label_create(lyrics_pane);
	lv_obj_set_ignore_layout(lyrics_note, true);
	lv_label_set_long_mode(lyrics_note, LV_LABEL_LONG_WRAP);
	lv_obj_set_style_text_align(lyrics_note, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(lyrics_note, lyrics_font(), 0);
	lv_obj_set_style_text_color(lyrics_note, lv_color_white(), 0);
	lv_obj_set_style_text_opa(lyrics_note, LV_OPA_70, 0);
	lv_obj_set_hidden(lyrics_note, true);

	// The title and artist at the top, Studio's head, over the whole screen and
	// above the sleeve. Copies of the two in the row below, which keeps its
	// place so the controls do not move. Clickable and not bubbling: a tap on
	// this header is not a tap on the sleeve beneath it (no double-tap lyrics).
	lyrics_head = lv_obj_create(player_screen);
	lv_obj_remove_style_all(lyrics_head);
	lv_obj_set_ignore_layout(lyrics_head, true);
	lv_obj_set_scrollable(lyrics_head, false);
	lv_obj_set_clickable(lyrics_head, true);
	lv_obj_set_event_bubble(lyrics_head, false);
	lv_obj_set_hidden(lyrics_head, true);

	lv_obj_t *col = lv_obj_create(lyrics_head);
	lyrics_head_col = col;
	lv_obj_remove_style_all(col);
	lv_obj_set_size(col, cover_box_w - 2 * STUDIO_MARGIN - 2 * 68, LV_SIZE_CONTENT);
	lv_obj_align(col, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_row(col, 4, 0);
	lv_obj_set_scrollable(col, false);
	lv_obj_set_clickable(col, false);

	lyrics_head_title = lv_label_create(col);
	lv_obj_set_width(lyrics_head_title, lv_pct(100));
	lv_obj_set_style_text_align(lyrics_head_title, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(lyrics_head_title, lv_obj_get_style_text_font(song_title_label, 0), 0);
	lv_obj_set_style_text_color(lyrics_head_title, lv_color_white(), 0);
	scrolltext_apply(lyrics_head_title);

	lyrics_head_artist = lv_label_create(col);
	lv_obj_set_width(lyrics_head_artist, lv_pct(100));
	lv_obj_set_style_text_align(lyrics_head_artist, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(lyrics_head_artist, lv_obj_get_style_text_font(song_artist_label, 0), 0);
	lv_obj_set_style_text_color(lyrics_head_artist, lv_color_make(200, 200, 200), 0);
	scrolltext_apply(lyrics_head_artist);

	lyrics_find_btn = lv_btn_create(player_screen);
	lv_obj_set_ignore_layout(lyrics_find_btn, true);
	lv_obj_set_size(lyrics_find_btn, LYRICS_FIND_BTN, LYRICS_FIND_BTN);
	lv_obj_set_style_bg_opa(lyrics_find_btn, LV_OPA_TRANSP, 0);
	lv_obj_set_style_shadow_width(lyrics_find_btn, 0, 0);
	lv_obj_set_style_border_width(lyrics_find_btn, 0, 0);
	lv_obj_set_ext_click_area(lyrics_find_btn, 8);
	lv_obj_add_event_cb(lyrics_find_btn, lyrics_find_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_set_hidden(lyrics_find_btn, true);
	lyrics_find_icon = lv_image_create(lyrics_find_btn);
	lv_image_set_src(lyrics_find_icon, &icon_lyrics_search);
	lv_obj_add_style(lyrics_find_icon, &theme_style_icon, 0);
	lv_obj_set_style_image_recolor_opa(lyrics_find_icon, LV_OPA_COVER, 0);
	lv_obj_center(lyrics_find_icon);

	// The sleeve is where the page is pulled in from.
	lv_obj_add_event_cb(cover_panel, lyrics_drag_cb, LV_EVENT_PRESSED, (void *)(uintptr_t) true);
	lv_obj_add_event_cb(cover_panel, lyrics_drag_cb, LV_EVENT_PRESSING, (void *)(uintptr_t) true);
	lv_obj_add_event_cb(cover_panel, lyrics_drag_cb, LV_EVENT_RELEASED, (void *)(uintptr_t) true);
	lv_obj_add_event_cb(cover_panel, lyrics_drag_cb, LV_EVENT_PRESS_LOST, (void *)(uintptr_t) true);
}

// The sleeve blurred exactly as the player's backdrop is -- same pipeline, same
// radius, same dimming -- so that laid over it the two read as one surface.
// Made off the interface thread from a copy of the sleeve on screen: a few
// hundred milliseconds of this processor, and it has to be ready before the
// words are first pulled in.
typedef struct {
	unsigned generation;
	cover_image_t src;
	cover_image_t out;
} lyrics_bg_job_t;

static void lyrics_bg_arrived(void *user) {
	lyrics_bg_job_t *job = user;
	// Dropped in Metro layout, which shows no blurred copy behind the words:
	// a blur finished after the switch into Metro is freed, not kept.
	if (job->generation == lyrics_bg_generation && job->out.pixels && !metro_layout_now()) {
		cover_free(&lyrics_cover_pic);
		lyrics_cover_pic = job->out;
		lyrics_cover_pic.dsc.data = lyrics_cover_pic.pixels; // struct moved, buffer didn't
		alt_backdrop_sync();
		if (lyrics_progress > 0) {
			lyrics_look(true);
		}
	} else {
		cover_free(&job->out);
	}
	free(job);
}

static void *lyrics_bg_worker(void *arg) {
	lyrics_bg_job_t *job = arg;
	cover_blur_copy(&job->src, &job->out);
	cover_free(&job->src);
	if (!gui_post(lyrics_bg_arrived, job)) {
		cover_free(&job->out);
		free(job);
	}
	return NULL;
}

// Drops the blur that belongs to the sleeve going away: the sleeve goes back
// to its sharp self with it.
static void lyrics_bg_forget(void) {
	lyrics_bg_generation++;
	if (lyrics_look_on) {
		lyrics_look(false);
	}
	cover_free(&lyrics_cover_pic);
	alt_backdrop_sync();
}

// Starts the blur of the sleeve just put up. Not in Metro layout, which puts
// no blurred copy behind anything, the words included.
static void lyrics_bg_prepare(void) {
	if (metro_layout_now() || !current_cover.pixels) {
		return;
	}
	lyrics_bg_job_t *job = calloc(1, sizeof(*job));
	if (!job) {
		return;
	}
	size_t size = current_cover.dsc.data_size;
	job->src = current_cover;
	job->src.pixels = malloc(size);
	if (!job->src.pixels) {
		free(job);
		return;
	}
	memcpy(job->src.pixels, current_cover.pixels, size);
	job->src.dsc.data = job->src.pixels;
	job->generation = lyrics_bg_generation;

	pthread_t thread;
	if (pthread_create(&thread, NULL, lyrics_bg_worker, job) == 0) {
		pthread_detach(thread);
	} else {
		cover_free(&job->src);
		free(job);
	}
}

// Which of the four quality marks belongs to what is playing.
//
// Asked of the stream and not of the library, so a radio station and a track
// still downloading are answered as well as a file that has been indexed.
//
// A podcast gets none of them. The marks rank an encoding against what music
// needs, and an episode is speech at whatever bitrate the publisher chose:
// "lossy" beside it is true and says nothing anyone would act on.
static const lv_image_dsc_t *studio_quality_mark(const device_state_t *state) {
	if (!state->live && podcastcache_is_episode(state->current_file)) {
		return NULL;
	}
	if (audio_get_dsd_multiple() > 0) {
		return &icon_quality_dsd;
	}
	if (state->live || audio_stream_is_lossy()) {
		return &icon_quality_lossy;
	}
	int rate = 0, channels = 0;
	audio_get_stream_info(&rate, &channels);
	int bits = audio_get_stream_bits();
	// CD is 16 bit at 44.1 kHz or below, as in the library lists
	// (library_track_quality); 48 kHz and up is Hi-Res.
	if (rate > 44100 || bits > 16) {
		return &icon_quality_hifi;
	}
	if (rate > 0) {
		return &icon_quality_cd;
	}
	return NULL;
}

// The top of the sleeve, and how large it is.
//
// The sleeve is as large as the narrower of the two constraints allows: the
// width left between the margins, and the height left between the head and the
// line under it, which on this panel is what decides.
//
// Worked out from the numbers rather than from the widgets, so it can be asked
// before the panel has been laid out -- which is where the artwork is ordered
// at the size this arrangement will draw it.
static int studio_cover_geometry(int *top_out) {
	int head_top = back_btn_centre_y() - STUDIO_HEAD_H / 2;
	if (head_top < 2) {
		head_top = 2;
	}

	int top = head_top + STUDIO_HEAD_H + STUDIO_COVER_GAP;
	// Never wider than STUDIO_COVER_MAX_PCT of the panel: where the height
	// allows the full width (the R1), a sleeve from edge to edge crowds the
	// title above it and reads as the standard arrangement.
	int size = studio_box_w * STUDIO_COVER_MAX_PCT / 100;
	int room = studio_box_h - top - STUDIO_QUALITY_GAP - STUDIO_QUALITY_H - STUDIO_BOTTOM;
	if (size > room) {
		size = room;
	}
	if (size < 64) {
		size = 64;
	}
	if (top_out) {
		*top_out = top + (room - size) / 2;
	}
	return size;
}

// The four marks that say where a track comes from -- Qobuz, Tidal, podcast,
// and the red one for a live stream -- share the top right corner of the
// artwork, which in this arrangement is where the ellipsis went. They move
// down under it and keep its right edge, so the two read as one column.
//
// `parent` of NULL leaves them where they are and only re-places them, which
// is what studio_place() wants on a relayout.
static void studio_badges_move(lv_obj_t *parent, int y) {
	lv_obj_t *const marks[] = {live_badge, qobuz_badge, tidal_badge, ytm_badge, podcast_badge};
	for (size_t i = 0; i < sizeof(marks) / sizeof(marks[0]); i++) {
		if (!marks[i]) {
			continue;
		}
		if (parent) {
			lv_obj_set_parent(marks[i], parent);
		}
		lv_obj_align(marks[i], LV_ALIGN_TOP_RIGHT, -STUDIO_MARGIN, y);
	}
}

// Where everything goes.
static void studio_place(void) {
	if (!studio_box) {
		return;
	}

	int screen_w = studio_box_w;
	int head_top = back_btn_centre_y() - STUDIO_HEAD_H / 2;
	if (head_top < 2) {
		head_top = 2;
	}

	int cover_y = 0;
	int size = studio_cover_geometry(&cover_y);
	studio_cover_size = size;

	int cover_x = (screen_w - size) / 2;

	lv_obj_set_pos(studio_head, STUDIO_MARGIN, head_top);
	lv_obj_set_size(studio_head, screen_w - 2 * STUDIO_MARGIN, STUDIO_HEAD_H);

	studio_badges_move(NULL, head_top + STUDIO_HEAD_H + STUDIO_BADGE_GAP);

	lv_obj_set_size(studio_cover, size, size);
	lv_obj_set_pos(studio_cover, cover_x, cover_y);

	// The same square, so a track with no artwork keeps the arrangement rather
	// than leaving a bare screen.
	lv_obj_set_size(studio_empty, size, size);
	lv_obj_set_pos(studio_empty, cover_x, cover_y);

	lv_obj_set_size(studio_quality, size, STUDIO_QUALITY_H);
	lv_obj_set_pos(studio_quality, cover_x, cover_y + size + STUDIO_QUALITY_GAP);

	lyrics_layout();
}

// Points the sleeve and the background at the pictures the page already holds.
static void studio_refresh_cover(void) {
	if (!studio_cover) {
		return;
	}
	bool have = current_cover.pixels != NULL;
	// While the words are over it the sleeve shows their blurred copy.
	const lv_image_dsc_t *sleeve = NULL;
	if (have) {
		sleeve = lyrics_look_on && lyrics_cover_pic.pixels ? &lyrics_cover_pic.dsc : &current_cover.dsc;
	}
	lv_image_set_src(studio_cover, sleeve);
	if (have) {
		lv_obj_set_hidden(studio_cover, false);
	} else {
		lv_obj_set_hidden(studio_cover, true);
	}

	// One of the two squares is always up. Without this a track with no artwork
	// left the arrangement with nothing in it at all: no sleeve, no blurred
	// background behind it, and the page's own colour across the whole screen.
	if (studio_empty) {
		if (have) {
			lv_obj_set_hidden(studio_empty, true);
		} else {
			lv_obj_set_hidden(studio_empty, false);
		}
	}
	if (studio_empty_icon) {
		// The same mark the full-width cover panel stands in with: the note, the
		// headphones for a book, the aerial for a station.
		lv_image_set_src(studio_empty_icon, lv_image_get_src(cover_placeholder_icon));
		lv_obj_set_style_image_recolor(studio_empty_icon, theme()->text_secondary, 0);
	}

	// While the next backdrop decodes, or its layer is still arriving over it,
	// the held previous one is what this surface shows.
	full_backdrop_refresh();
}

// In the standard arrangement the title is lowered until the middle of its
// capitals meets the middle of the star beside it. Only the title moves: the
// star, the format under it and the artist stay where the row puts them, and a
// translation is not layout, so nothing else on the page moves either. The
// middle of the capitals is read from the font, so it holds at either text
// size. In the pills, in Studio, and beside no star (a book), the title is not
// moved.
static void align_title_with_star(void) {
	if (!song_title_label) {
		return;
	}
	int32_t shift = 0;
	if (song_text_obj && song_side_obj && fav_btn_obj && lv_obj_get_parent(song_title_label) == song_text_obj &&
		lv_obj_get_parent(fav_btn_obj) == song_side_obj && !lv_obj_is_hidden(fav_btn_obj) &&
		!lv_obj_is_hidden(song_side_obj)) {
		const lv_font_t *font = lv_obj_get_style_text_font(song_title_label, 0);
		int32_t line = lv_font_get_line_height(font);
		int32_t title_mid = line / 2;
		lv_font_glyph_dsc_t g;
		if (lv_font_get_glyph_dsc(font, &g, 'H', 0) && g.box_h > 0) {
			// A glyph's box is placed box_h + ofs_y above the baseline, which is
			// base_line up from the bottom of the line.
			int32_t cap_top = line - font->base_line - g.box_h - g.ofs_y;
			title_mid = cap_top + g.box_h / 2;
		}
		// Where the row put the title, without the shift already on it.
		lv_area_t title, star;
		lv_obj_get_coords(song_title_label, &title);
		lv_obj_get_coords(fav_btn_obj, &star);
		int32_t title_top = title.y1 - lv_obj_get_style_translate_y(song_title_label, 0) +
							lv_obj_get_style_pad_top(song_title_label, 0);
		shift = (star.y1 + star.y2) / 2 - (title_top + title_mid);
	}
	// Only when it changes: a new translation lays the column out again, and
	// that comes back here.
	if (lv_obj_get_style_translate_y(song_title_label, 0) != shift) {
		lv_obj_set_style_translate_y(song_title_label, shift, 0);
	}
}

static void song_info_layout_cb(lv_event_t *e) {
	(void)e;
	align_title_with_star();
}

// Puts the ellipsis and the star back where every other arrangement keeps them,
// and takes the panel down. Called before each arrangement is laid out, so the
// two that know nothing about Studio find the page as they left it.
static void studio_take_back(void) {
	if (!studio_box) {
		return;
	}
	lv_obj_set_hidden(studio_box, true);
	if (studio_bg) {
		lv_obj_set_hidden(studio_bg, true);
	}
	if (studio_empty) {
		lv_obj_set_hidden(studio_empty, true);
	}

	// The surfaces this arrangement made transparent, and the light chrome that
	// goes with the blurred sleeve. Only put back by the arrangement that took
	// them away: every other path leaves the cover to decide, as it always has.
	if (studio_up) {
		studio_up = false;
		lv_obj_remove_local_style_prop(cover_panel, LV_STYLE_BG_OPA, 0);
		lv_obj_set_height(cover_panel, cover_box_h);
		if (player_menu) {
			lv_obj_remove_local_style_prop(player_menu, LV_STYLE_BG_OPA, 0);
			lv_obj_remove_local_style_prop(player_menu, LV_STYLE_BG_IMAGE_OPA, 0);
			lv_obj_set_flex_align(player_menu, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
			lv_obj_set_style_pad_ver(player_menu, menu_pad_ver, 0);
			lv_obj_set_style_pad_gap(player_menu, menu_gap, 0);
		}
		// The picture at full width comes back, and the note with it when there
		// is no picture. studio_up is already down, so cover_show() agrees.
		cover_show(current_cover.pixels != NULL);
		if (format_label && song_side_obj) {
			lv_obj_set_parent(format_label, song_side_obj);
			lv_obj_set_style_text_align(format_label, LV_TEXT_ALIGN_RIGHT, 0);
		}
		// The marks go back to the corner of the artwork they share with every
		// other arrangement.
		lv_obj_t *const marks[] = {live_badge, qobuz_badge, tidal_badge, ytm_badge, podcast_badge};
		for (size_t i = 0; i < sizeof(marks) / sizeof(marks[0]); i++) {
			if (marks[i]) {
				lv_obj_set_parent(marks[i], cover_panel);
			}
		}
		place_source_badges();
		set_over_cover(current_cover.pixels != NULL);
	}

	if (more_btn_obj && controls_row) {
		lv_obj_set_parent(more_btn_obj, controls_row);
		lv_obj_set_ignore_layout(more_btn_obj, true);
		lv_obj_align(more_btn_obj, LV_ALIGN_RIGHT_MID, 0, 0);
	}
	if (fav_btn_obj) {
		// Laid out by its row again: the next step decides which row that is.
		lv_obj_set_ignore_layout(fav_btn_obj, false);
	}
}

static void studio_put(void) {
	if (!studio_box) {
		return;
	}

	if (song_title_label) {
		lv_obj_set_parent(song_title_label, studio_text_col);
		lv_obj_move_to_index(song_title_label, 0);
		lv_obj_set_width(song_title_label, lv_pct(100));
		lv_obj_set_style_max_width(song_title_label, LV_COORD_MAX, 0);
	}
	if (song_artist_label) {
		lv_obj_set_parent(song_artist_label, studio_text_col);
		lv_obj_move_to_index(song_artist_label, 1);
		lv_obj_set_width(song_artist_label, lv_pct(100));
		lv_obj_set_style_max_width(song_artist_label, LV_COORD_MAX, 0);
	}
	lv_obj_set_hidden(song_text_obj, true);
	if (song_side_obj) {
		lv_obj_set_hidden(song_side_obj, true);
	}

	// The line under the sleeve is the same label the standard arrangement
	// keeps beside the artist -- it already knows how to say "16/44.1 FLAC",
	// "320 kbps MP3" and "DSD256", a station included. Moved, not copied.
	if (format_label) {
		lv_obj_set_parent(format_label, studio_quality);
		lv_obj_set_hidden(format_label, false);
		lv_obj_set_width(format_label, LV_SIZE_CONTENT);
		lv_obj_set_style_text_align(format_label, LV_TEXT_ALIGN_LEFT, 0);
	}

	// The two buttons change places: the ellipsis belongs beside the title it
	// is about, and the star takes the corner of the transport row it left.
	if (more_btn_obj && studio_head) {
		lv_obj_set_parent(more_btn_obj, studio_head);
		lv_obj_set_ignore_layout(more_btn_obj, true);
		lv_obj_align(more_btn_obj, LV_ALIGN_RIGHT_MID, 0, 0);
	}
	if (fav_btn_obj && controls_row) {
		lv_obj_set_parent(fav_btn_obj, controls_row);
		lv_obj_set_ignore_layout(fav_btn_obj, true);
		lv_obj_align(fav_btn_obj, LV_ALIGN_RIGHT_MID, 0, 0);
	}

	// Onto the panel, so they draw over the sleeve rather than under it, and
	// below the ellipsis. studio_place() settles where.
	studio_badges_move(studio_box, 0);

	// The blurred sleeve is the whole background here, so everything that would
	// otherwise cover it gets out of the way: the two panels' own fills, the
	// picture at full width, and the note that stands in for it.
	studio_up = true;
	lv_obj_set_style_bg_opa(cover_panel, LV_OPA_TRANSP, 0);
	// The panel with the sleeve reaches down over the top of the controls
	// block, which in this arrangement holds its rows at the bottom. Grown
	// rather than left to overflow: a band of the screen redrawn below the
	// panel's own area would skip it and cut the sleeve off.
	lv_obj_set_height(cover_panel, studio_box_h);
	if (player_menu) {
		lv_obj_set_flex_align(player_menu, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
		lv_obj_set_style_pad_ver(player_menu, PLAYER_MENU_PAD_VER, 0);
		lv_obj_set_style_pad_gap(player_menu, menu_gap, 0);
		lv_obj_set_style_bg_opa(player_menu, LV_OPA_TRANSP, 0);
		// Its own blurred copy too: it is the same picture at a different crop,
		// and two of them meeting at the controls is a seam across the screen.
		lv_obj_set_style_bg_image_opa(player_menu, LV_OPA_TRANSP, 0);
	}
	cover_show(current_cover.pixels != NULL);

	lv_obj_set_hidden(studio_box, false);
	lv_obj_move_foreground(studio_box);
	if (studio_bg) {
		lv_obj_move_background(studio_bg);
	}
	studio_place();
	studio_refresh_cover();
}

// Alternate layout clips the sleeve to softly rounded corners; every other
// arrangement keeps the original square art.
static void alt_cover_clip_apply(void) {
	if (!cover_art_clip) {
		return;
	}
	bool alt = layout_alt_now && !layout_studio_now;
	int radius = alt ? player_alt_cover_radius(cover_box_w) : 0;
	lv_obj_set_style_radius(cover_art_clip, radius, 0);
	lv_obj_set_style_clip_corner(cover_art_clip, alt, 0);
}

// Moves the pieces between the two arrangements.
//
// Reparenting and not rebuilding: the title label carries its scrolling, the
// star carries what it does when pressed, and copying either of them would be
// copying behaviour.
static void apply_layout(void) {
	if (!alt_title_pill || !song_text_obj) {
		return;
	}

	// Always first: the two arrangements below know nothing about Studio, so
	// they have to find the ellipsis and the star where they left them.
	studio_take_back();
	alt_take_back();
	alt_cover_clip_apply();

	if (layout_alt_now) {
		// A pill each, and not one pill with two lines in it: the title and the
		// album's artist are two different things, a single box around both
		// pads the shorter one out to the length of the longer, and each has to
		// be able to scroll on its own.
		//
		// The labels are a percentage of their parent in the standard layout,
		// and a percentage of a parent that is itself sized by its contents is
		// nothing at all. Here they size themselves -- so each pill ends where
		// its own text ends -- up to what is left of the sleeve once the star's
		// disc and the margins are taken off.
		int room = cover_box_w - 2 * ALT_PAD - ALT_FAV_SIZE - 2 * ALT_PILL_PAD_H - 24;
		if (song_title_label) {
			lv_obj_set_parent(song_title_label, alt_title_pill);
			lv_obj_set_width(song_title_label, LV_SIZE_CONTENT);
			lv_obj_set_style_max_width(song_title_label, room, 0);
		}
		if (song_artist_label) {
			lv_obj_set_parent(song_artist_label, alt_artist_pill);
			lv_obj_set_width(song_artist_label, LV_SIZE_CONTENT);
			lv_obj_set_style_max_width(song_artist_label, room, 0);
		}

		if (fav_btn_obj && alt_fav_circle) {
			lv_obj_set_parent(fav_btn_obj, alt_fav_circle);
			lv_obj_center(fav_btn_obj);
		}
		if (format_label) {
			lv_obj_set_hidden(format_label, true); // the sleeve is not the place for a bitrate
		}
		if (song_side_obj) {
			lv_obj_set_hidden(song_side_obj, true);
		}
		lv_obj_set_hidden(song_text_obj, true); // empty now, and it would still take a row

		lv_obj_set_hidden(alt_text_col, false);
		lv_obj_set_hidden(alt_fav_circle, false);
		// Over the sleeve and not under it: both were built before the picture
		// so that the picture would not have to be rebuilt around them.
		lv_obj_move_foreground(alt_text_col);
		lv_obj_move_foreground(alt_fav_circle);
		if (wave_canvas) {
			lv_obj_set_hidden(wave_box, false);
			lv_obj_move_to_index(wave_box, lv_obj_get_index(progress_slider));
			slider_over_waveform(true);
		}
	} else {
		if (song_title_label) {
			lv_obj_set_parent(song_title_label, song_text_obj);
			lv_obj_move_to_index(song_title_label, 0);
			lv_obj_set_width(song_title_label, lv_pct(100));
			lv_obj_set_style_max_width(song_title_label, LV_COORD_MAX, 0);
		}
		if (song_artist_label) {
			lv_obj_set_parent(song_artist_label, song_text_obj);
			lv_obj_move_to_index(song_artist_label, 1);
			lv_obj_set_width(song_artist_label, lv_pct(100));
			lv_obj_set_style_max_width(song_artist_label, LV_COORD_MAX, 0);
		}
		lv_obj_set_hidden(song_text_obj, false);

		if (fav_btn_obj && song_side_obj) {
			lv_obj_set_parent(fav_btn_obj, song_side_obj);
			lv_obj_move_to_index(fav_btn_obj, 0);
		}
		if (format_label) {
			lv_obj_set_hidden(format_label, false);
		}
		if (song_side_obj) {
			lv_obj_set_hidden(song_side_obj, false);
		}

		lv_obj_set_hidden(alt_text_col, true);
		lv_obj_set_hidden(alt_fav_circle, true);
		if (layout_wave_now && wave_canvas) {
			lv_obj_set_hidden(wave_box, false);
			lv_obj_move_to_index(wave_box, lv_obj_get_index(progress_slider));
			slider_over_waveform(true);
		} else {
			slider_over_waveform(false);
			if (wave_box) {
				lv_obj_set_hidden(wave_box, true);
			}
		}
	}

	// Bigger targets in this arrangement. The star's button is as big as the
	// disc it sits in, which is what a finger aims at; a press beyond the disc
	// could not reach it anyway, since LVGL looks for a child only inside its
	// parent.
	if (fav_btn_obj) {
		lv_obj_set_size(fav_btn_obj, layout_alt_now ? ALT_FAV_SIZE : FAV_BTN_W, layout_alt_now ? ALT_FAV_SIZE : FAV_BTN_H);
	}
	lv_obj_t *const transport[] = {prev_btn_obj, play_btn, next_btn_obj};
	for (size_t i = 0; i < sizeof(transport) / sizeof(transport[0]); i++) {
		if (transport[i]) {
			lv_obj_set_ext_click_area(transport[i], layout_alt_now ? ALT_EXT_CLICK : 0);
		}
	}

	if (layout_studio_now) {
		studio_put();
	} else {
		lyrics_layout(); // studio_put() places the page itself
	}
	align_title_with_star(); // the title may have just left its row, or come back to it

	alt_backdrop_sync();
	paint_alt_tint();
	bar_over_player_update(); // Studio's bar blurs nothing of its own
	cover_show(current_cover.pixels != NULL);
	queue_btn_sync();
}

// Decides which arrangement the thing now playing gets, and moves the pieces
// only if the answer changed.
//
// Called from every now-playing refresh and from the live-mode watch in the
// poll, which is what makes the arrangement follow the source instead of being
// settled once at startup. It has to run on the way out of a stream as well as
// on the way in, or the ordinary progress bar is left behind on top of the
// waveform: the bar's parent, size and transparency are decided here and
// nowhere else.
static void update_layout(const device_state_t *state) {
	// Studio only wants a picture and a name, and takes whatever is playing:
	// a file, a cached Qobuz or Tidal track, a podcast, a book, a station.
	bool local = playing_local_file(state);
	bool lyrics = lyrics_wanted && (local || ytmcache_owns(state->current_file));
	// Metro layout gets the Standard arrangement, full stop: black page, sleeve
	// visible, no blurred backdrop behind anything (see reload_cover()).
	// Waveform draws the track's shape in the sleeve's colour over that
	// backdrop and Studio is a blurred sleeve across the whole screen, so
	// neither has a Metro form -- Metro is its own choice, not a theme effect:
	// Standard, Waveform and Studio all keep their usual look under a Metro
	// global theme, and Metro layout keeps the black page under a dark or
	// light one. layout_metro_now is part of the answer that must change for
	// apply_layout() to run on the way in and out, Standard being the same
	// arrangement on both sides of the switch.
	bool metro = metro_layout_now();
	bool studio = layout_choice == PLAYER_LAYOUT_STUDIO;
	bool wave = layout_choice == PLAYER_LAYOUT_ALTERNATIVE && local;
	bool alt = wave;

	if (studio == layout_studio_now && alt == layout_alt_now && wave == layout_wave_now && lyrics == lyrics_allowed &&
		metro == layout_metro_now && alt_title_pill) {
		return;
	}
	bool was_metro = layout_metro_now;
	layout_metro_now = metro;
	layout_studio_now = studio;
	layout_alt_now = alt;
	layout_wave_now = wave;
	lyrics_allowed = lyrics;
	// Up only with words for this very file; while they are still being read,
	// as they were, so a track change does not take the page down and up again.
	bool same_file = strcmp(state->current_file, lyrics_path) == 0;
	if (!lyrics) {
		lyrics_now = false;
	} else if (same_file && lyrics_loaded) {
		lyrics_now = lyrics_cur.count > 0;
	}
	apply_layout();
	lyrics_request(state);

	// The blurred copy is made at the shape of whatever shows it, so moving in
	// or out of Studio means the one on hand is the wrong shape and the picture
	// is asked for again; moving in or out of Metro layout likewise, Metro
	// asking for no backdrop at all and the way out wanting one rebuilt. Only
	// on a change of arrangement, which is a setting the user has just touched
	// (or a source change that gives Waveform/Studio the page). The loader
	// discards a request still in flight, so asking again here is safe even
	// then; player_refresh_theme() keeps its own guard for the refresh that a
	// landed cover's accent sets off.
	if ((full_backdrop_now() != backdrop_is_studio || metro != was_metro) && cover_shown_path[0]) {
		reload_cover(cover_shown_path);
	}
}

// ---------------------------------------------------------------------------
// the shape of the track
// ---------------------------------------------------------------------------

// Paints the bars into the canvas buffer by hand.
//
// RGB565A8, and written directly rather than through the drawing pipeline: the
// gaps between the bars have to let the blurred sleeve through, an RGB565
// canvas would lay an opaque rectangle over it, and one LVGL object per bar is
// one more thing to lay out on every track change.
//
// The buffer is the colour plane followed by the alpha plane, which is what
// LVGL means by RGB565A8.
//
// Each bar is a capsule rather than a rectangle: `cap` is how far the drawn
// column is pulled in at that horizontal offset, from the circle of diameter
// `solid` that rounds the ends. A silent stretch is then a row of dots rather
// than a row of ticks, which is the shape this player's buttons and pills are
// already drawn in.
// The bars all start at the same place and are all the same width, and two
// callers besides the painter need to know where: one to work out how far along
// the playhead is in pixels, the other to compare that with what is on screen.
static void wave_geometry(int *bar_w, int *left) {
	int w = wave_w;
	int b = w / WAVEFORM_BARS;
	if (b < 1) {
		b = 1;
	}
	*bar_w = b;
	*left = (w - b * WAVEFORM_BARS) / 2;
}

// How far along the strip the playhead is, in pixels of the canvas.
//
// Pixels and not columns: a column is a forty-eighth of the track, so a column
// boundary stands still for several seconds and then jumps. In pixels the
// playhead moves by one every half second or so, and the bar it is inside is
// lit up to the playhead rather than all at once.
//
// Along the same stretch as the bar laid over it (see view_start), so a finger
// on the strip lands where the lit part says it will.
static int wave_played_px(double position) {
	int bar_w, left;
	wave_geometry(&bar_w, &left);
	double fraction = view_length > 0.1 ? view_value(position) / 1000.0 : 0.0;
	return left + (int)(fraction * bar_w * WAVEFORM_BARS);
}

static void wave_paint(int played_px) {
	if (!wave_buf || !wave_canvas) {
		return;
	}

	// The buffer's own width, and never the object's: an object that has not
	// been laid out yet answers with something else, and painting to that
	// number writes past the end of the buffer.
	int w = wave_w;
	int h = WAVE_HEIGHT;
	if (w <= 0) {
		return;
	}

	uint16_t *colour = (uint16_t *)wave_buf;
	uint8_t *alpha = wave_buf + (size_t)w * h * 2;
	memset(alpha, 0, (size_t)w * h);

	lv_color_t tint = alt_mark();
	uint16_t packed = (uint16_t)(((tint.red & 0xF8) << 8) | ((tint.green & 0xFC) << 3) | (tint.blue >> 3));

	int bar_w, left;
	wave_geometry(&bar_w, &left);
	int solid = bar_w - WAVE_BAR_GAP;
	if (solid < 1) {
		solid = 1;
	}
	int middle = h / 2;

	// The tallest a bar may be drawn, with the cap and a pixel of air left over
	// so that a loud passage does not end flat against the top edge -- which is
	// exactly what reads as clipped audio.
	int reach = h / 2 - 1 - solid / 2;
	if (reach < WAVE_MIN_BAR) {
		reach = WAVE_MIN_BAR;
	}

	for (int i = 0; i < WAVEFORM_BARS; i++) {
		int value = i < wave_ready ? wave_bars[i] : 0;
		int half = value * reach / 255;
		if (half < WAVE_MIN_BAR) {
			half = WAVE_MIN_BAR;
		}
		int x0 = left + i * bar_w;
		for (int dx = 0; dx < solid; dx++) {
			int x = x0 + dx;
			if (x < 0 || x >= w) {
				continue;
			}
			// Decided per column of pixels rather than per bar, which is what
			// lets the playhead stand in the middle of a bar.
			uint8_t opa = x < played_px ? WAVE_PAST_OPA : WAVE_TODO_OPA;
			// Doubled coordinates, so that an even-width bar can have its
			// centre between two pixels without any rounding.
			int d2 = 2 * dx - (solid - 1);
			int cap = (solid - (int)utils_isqrt32((uint32_t)(solid * solid - d2 * d2))) / 2;

			for (int y = middle - half + cap; y <= middle + half - cap; y++) {
				if (y < 0 || y >= h) {
					continue;
				}
				size_t at = (size_t)y * w + x;
				colour[at] = packed;
				alpha[at] = opa;
			}
		}
	}

	lv_obj_invalidate(wave_canvas);
}

// Moves the played part of the shape to `seconds`, if that has moved it at all.
//
// The guard is what keeps this cheap enough to call at fifteen frames a second:
// repainting is eighty kilobytes of buffer and an invalidate, and on a track of
// any length the answer changes about twice a second.
static void wave_preview(double seconds) {
	if (!layout_wave_now || !wave_canvas || view_length <= 0.1) {
		return;
	}
	int px = wave_played_px(seconds);
	if (px == wave_drawn) {
		return;
	}
	wave_drawn = px;
	wave_paint(px);
}

// Asks for this track's shape and repaints when either the shape or the
// playhead has moved. Called from the progress poll, so it runs twice a second
// while something is playing and once every two seconds otherwise.
static void wave_refresh(const char *path, double position) {
	if (!layout_wave_now || !wave_canvas) {
		return;
	}

	// Compared with what is on screen as well as counted: while the shape is
	// being worked out the columns already shown are scaled again whenever a
	// louder one arrives.
	int had = wave_ready;
	uint8_t before[WAVEFORM_BARS];
	memcpy(before, wave_bars, sizeof(before));
	if (path && path[0]) {
		wave_ready = waveform_get(path, wave_bars);
	} else {
		wave_ready = 0;
	}
	bool same_shape = wave_ready == had && memcmp(before, wave_bars, (size_t)wave_ready) == 0;

	int px = wave_played_px(position);
	uint32_t tone = album_tone;
	if (px == wave_drawn && same_shape && tone == wave_drawn_tone) {
		return;
	}
	wave_drawn = px;
	wave_drawn_tone = tone;
	wave_paint(px);
}

// The size the sleeve is asked for in the arrangement in force (see
// reload_cover()).
static void cover_request_size(int *w, int *h) {
	*w = layout_studio_now ? studio_cover_geometry(NULL) : cover_box_w;
	*h = layout_studio_now ? *w : cover_box_h;
}

// The next track's cover, made and kept in the cache while this one plays, so
// that skipping to it, or reaching it, finds it ready instead of decoding it
// then. Only with the screen on: with it off nobody sees the cover arrive, and
// the decode would be battery spent on a guess.
static void prefetch_cover_path(const char *path) {
	if (!path || !path[0] || strcmp(path, cover_shown_path) == 0) {
		return;
	}
	int w, h;
	cover_request_size(&w, &h);
	// One decode fills the player cover and the thumbnails; do not queue the
	// same source for warm-up again.
	coverloader_prefetch_player(path, w, h);
}

static void prefetch_next_cover(void) {
	if (!power_screen_is_on() || live_mode) {
		return;
	}
	coverloader_discard_prefetch(); // neighbours of the old track are obsolete
	char next[512];
	if (playlist_peek_auto(next, sizeof(next))) {
		prefetch_cover_path(next);
	}
	// The previous track too: its cover, thumbnails and low-resolution
	// placeholder are ready for a backward swipe or step.
	int count = playlist_count();
	int index = playlist_current_index();
	char prev[512];
	if (count > 1 && index > 0 && playlist_path_at(index - 1, prev, sizeof(prev))) {
		prefetch_cover_path(prev);
	} else if (count > 1 && index == 0 && !device_state_album_chaining() &&
			   !device_state_folder_chaining() && playlist_path_at(count - 1, prev, sizeof(prev))) {
		prefetch_cover_path(prev);
	}
	if (cover_shown_path[0]) {
		coverloader_warm_prefer(cover_shown_path);
	}
}
// The sleeve's colour the alternative layout and the waveform are drawn in:
// the sleeve's accent under the method in force (cover_accent_of(), the same
// extraction the global highlight and the Cover Flow glow wear) when it has
// one, so the method setting moves this too; a grey sleeve has none and
// keeps the page tone stretched, which normalises to 0 and lets
// tone_shaped() fall back to the theme accent. Reworked here rather than
// cached with the picture because the method can change under it.
static void album_tone_recompute(void) {
	uint32_t accent = current_cover.pixels ? cover_accent_of(&current_cover) : 0;
	if (accent) {
		album_tone = accent;
		return;
	}
	uint32_t tone = 0;
	int luma = 0;
	bool light = false;
	if (current_cover.has_tone) {
		tone = current_cover.tone;
	} else if (current_cover.pixels && !cover_page_tone(&current_cover, COVER_PAGE_LIGHT_FROM, &tone, &luma, &light)) {
		tone = 0;
	}
	album_tone = tone ? cover_accent_normalize(cover_tone_stretched(tone)) : 0;
}

// Hands the sleeve's derived accent to the theme (or takes it away), for the
// global highlight. Called only where the cover itself changes --
// apply_cover_result() when one lands, reload_cover() when it goes -- and
// only when the colour actually changed, so a cover landing never bounces a
// redundant refresh_all -> player_refresh_theme -> refresh_cover round trip
// back into itself. The theme keeps the colour (and applies it while either
// [ui] highlight_from_cover or Cover colour is on); a grey sleeve derives none
// and clears.
static void cover_highlight_sync(void) {
	uint32_t accent = current_cover.pixels ? cover_accent_of(&current_cover) : 0;
	if (accent == cover_highlight_given) {
		return;
	}
	cover_highlight_given = accent;
	if (accent) {
		theme_set_cover_accent(accent);
	} else {
		theme_clear_cover_accent();
	}
}

// ---------------------------------------------------------------------------
// Cover slide on a gesture track change (R5.2): pure horizontal slide.
//
// Only the artwork layer moves, and only in X (TRANSLATE_X): cover_img, or
// Studio's own sleeve. No vertical translation, no scale, no fade (opacity)
// at any stage: drag, snapback, slide-out and slide-in. The panel, its
// letters and the controls stay put. A drag follows the finger in X with
// resistance and snaps back below the commit threshold; a committed swipe
// (dir +1 next / -1 previous) slides the old sleeve out to
// -dir * COVER_FX_OUT_PX and the new one in from dir * COVER_FX_IN_PX to 0
// when apply_cover_result() lands it. The placeholder, when there is no
// cover, slides in the same way.
//
// With gestures on, a drag also carries the neighbour sleeve in from the
// far side, proportional to the same displacement: a second artwork layer
// beside the first, clipped by the panel, loaded once per gesture through
// the coverloader's neighbour job and dropped the moment the gesture
// resolves another way. The backdrop pages ride with the sleeves in the
// same displacement and the same frame: the outgoing backdrop layer moves
// by the cover's x and the incoming one sits one backdrop width past it,
// so the two pages are adjacent at every instant -- no static block of the
// old backdrop between the cover's seam and the new backdrop's, and no
// strip of panel colour where a page has moved away. On commit both
// sleeves and both backdrop pages ride to their places in one animation
// (the neighbour to the centre), so when the player's decode lands it
// swaps under a sleeve already centred instead of popping in over a
// placeholder. When no neighbour was ready the sleeve's slide-out holds,
// and the decode's arrival slides the new sleeve in over the two backdrop
// pages in that same single animation and duration: the cover and its
// backdrop never run on separate clocks. Without a neighbour ready and no
// decode in flight everything above is exactly as it was. In Metro layout
// there is no backdrop to animate.
// ---------------------------------------------------------------------------
#define COVER_FX_DRAG_RESIST_NUM 35
#define COVER_FX_DRAG_RESIST_DEN 100
#define COVER_FX_DRAG_MAX 60
#define COVER_FX_SNAP_MS 150
#define COVER_FX_OUT_MS 170
#define COVER_FX_OUT_PX 110
#define COVER_FX_IN_MS 200
#define COVER_FX_IN_PX 100
#define COVER_FX_COMMIT_MS 190 // neighbour already in frame: ride both home

typedef struct {
	lv_obj_t *obj;
	int32_t from_x, to_x;
	lv_obj_t *obj2; // the neighbour sleeve, riding with obj
	int32_t from_x2, to_x2;
	lv_obj_t *obj3; // the neighbour backdrop, riding with them
	int32_t from_x3, to_x3;
	lv_obj_t *obj4; // the outgoing backdrop page, riding the other way
	int32_t from_x4, to_x4;
	unsigned epoch;
	bool active;
	bool hold;	   // slide-out: keep the last frame until the new cover lands
	bool preview;  // obj2/obj3 are the neighbour layers: tidy them away at the end
} cover_fx_anim_t;

static cover_fx_anim_t cover_fx_anim;
static bool cover_fx_pending;
static int cover_fx_pending_dir; // +1 next, -1 previous
static bool cover_fx_expect_refresh;
static unsigned cover_fx_epoch;
static unsigned cover_refresh_seq; // bumped at every refresh_cover()
static bool cover_fx_deferred;
static char cover_fx_deferred_path[512];
static bool cover_fx_preview; // the pending gesture carries a neighbour layer
static bool cover_fx_preview_land_pending; // the decode landed mid-ride: swap at the end of it
static bool cover_fx_preview_promoted;	   // the landed buffers are the neighbour's own, moved, not a second decode
static bool cover_neighbour_promote;	   // reload skipped its decode: the poll promotes the neighbour instead
static int cover_fx_step_dir = 1;	   // direction the prev/next step that changed track went (+1 next)
static int cover_fx_refresh_dir = 1; // ... consumed by the refresh it set off, for its arrival slide
static bool cover_fx_refresh_stepped; // refresh_cover() asked for the load now in flight
static bool cover_fx_load_stepped;	// ... and that load is the one landing (a direct reload is not)

// The neighbour a drag is heading to: loaded once, shown beside the current
// sleeve, freed as soon as the gesture goes snapback, a land swaps it out,
// or the track changes under it. `neighbour_req_epoch` is the generation
// the outstanding take belongs to; anything else arriving is stale.
static cover_image_t neighbour_cover;
static cover_image_t neighbour_backdrop;
static char neighbour_path[512];
static unsigned neighbour_epoch;
static unsigned neighbour_req_epoch;
static int neighbour_dir;
static bool neighbour_active;
static bool neighbour_requested;
static bool neighbour_ready;
static bool neighbour_has_full; // false while only the cached preview rides in
static bool neighbour_cover_full; // the full sleeve decode arrived (not just the cached preview)
static void reload_cover_now(const char *filepath);

// Tells the coverloader to hold list/prefetch/background work while the player
// is changing track, so the new cover/preview is never queued behind them.
static void cover_transition_sync(void) {
	bool busy = cover_fx_pending || cover_fx_anim.active || backdrop_fx_active || cover_request_outstanding;
	coverloader_set_transition(busy);
}

static void cover_fx_flush_reload(void) {
	if (!cover_fx_deferred) {
		return;
	}
	cover_fx_deferred = false;
	char path[512];
	snprintf(path, sizeof(path), "%s", cover_fx_deferred_path);
	cover_fx_deferred_path[0] = '\0';
	reload_cover_now(path);
}

static bool cover_fx_allowed(void) { return !lyrics_now && lyrics_progress == 0; }

static lv_obj_t *cover_fx_art(void) {
	if (layout_studio_now) {
		return studio_cover;
	}
	return cover_img;
}

static lv_obj_t *cover_fx_placeholder(void) {
	if (layout_studio_now) {
		return studio_empty;
	}
	return cover_placeholder_icon;
}

static void cover_fx_reset_obj(lv_obj_t *obj) {
	if (!obj) {
		return;
	}
	lv_obj_remove_local_style_prop(obj, LV_STYLE_TRANSLATE_X, 0);
}

static void cover_fx_reset_all(void) {
	cover_fx_reset_obj(cover_img);
	cover_fx_reset_obj(studio_cover);
	cover_fx_reset_obj(studio_empty);
	cover_fx_reset_obj(cover_placeholder_icon);
	cover_fx_reset_obj(cover_next_img);
	cover_fx_reset_obj(studio_cover_next);
	if (!backdrop_fx_active) { // the backdrop arrival owns those layers while it runs
		cover_fx_reset_obj(backdrop_next);
		cover_fx_reset_obj(backdrop_held);
		cover_fx_reset_obj(studio_bg_next);
		cover_fx_reset_obj(studio_bg);
	}
}

// The neighbour's sleeve and backdrop layers in the arrangement in force.
static lv_obj_t *cover_fx_next_art(void) { return layout_studio_now ? studio_cover_next : cover_next_img; }

static lv_obj_t *cover_fx_next_backdrop(void) { return full_backdrop_now() ? studio_bg_next : backdrop_next; }

// The outgoing backdrop's own page: the full-screen surface itself, or the held
// layer over the controls block (whose background image cannot be translated).
// Both ride by the cover's displacement, like the sleeves.
static lv_obj_t *cover_fx_old_backdrop(void) { return full_backdrop_now() ? studio_bg : backdrop_held; }

static void backdrop_held_hide(void) {
	if (!backdrop_held) {
		return;
	}
	cover_fx_reset_obj(backdrop_held);
	lv_obj_set_hidden(backdrop_held, true);
}

// How far apart the two sleeves ride: the outgoing one's width (Studio's is
// the smaller square it draws).
static int32_t cover_fx_art_spacing(void) {
	lv_obj_t *art = cover_fx_art();
	int32_t w = art ? lv_obj_get_width(art) : 0;
	if (w <= 0) {
		w = layout_studio_now ? studio_cover_size : cover_box_w;
	}
	return w > 0 ? w : cover_box_w;
}

static void backdrop_next_hide(void) {
	lv_obj_t *const layers[] = {backdrop_next, studio_bg_next, backdrop_held};
	for (size_t i = 0; i < sizeof(layers) / sizeof(layers[0]); i++) {
		if (!layers[i]) {
			continue;
		}
		cover_fx_reset_obj(layers[i]);
		lv_obj_set_style_opa(layers[i], LV_OPA_TRANSP, 0);
		lv_obj_set_hidden(layers[i], true);
	}
}

// Puts the neighbour layers away and frees what they showed. Bumping the
// generation first makes any take still in flight stale on arrival, and
// releasing the loader job abandons a decode nobody is waiting for now.
static void neighbour_discard(void) {
	neighbour_epoch++;
	neighbour_active = false;
	neighbour_requested = false;
	neighbour_ready = false;
	neighbour_has_full = false;
	neighbour_cover_full = false;
	neighbour_dir = 0;
	neighbour_path[0] = '\0';
	if (cover_next_img) {
		lv_obj_set_hidden(cover_next_img, true);
	}
	if (studio_cover_next) {
		lv_obj_set_hidden(studio_cover_next, true);
	}
	backdrop_next_hide();
	cover_fx_reset_obj(studio_bg); // Studio's outgoing page rests at 0 with no neighbour out
	coverloader_release_player_neighbour();
	cover_free(&neighbour_cover);
	cover_free(&neighbour_backdrop);
	cover_fx_preview_promoted = false; // the neighbour it named is gone either way
}

// Places the neighbour sleeve and backdrop for outgoing displacement x:
// the sleeve one spacing past the outgoing one, the backdrop one screen
// past it, clipped at the panel edge until the finger carries them in. The
// outgoing backdrop page takes the same x as the outgoing sleeve, so the
// two backdrop pages meet where the two sleeves meet: no static block of
// the old backdrop sits between the cover's seam and the new backdrop.
static void neighbour_place(int32_t x) {
	if (!neighbour_ready || !neighbour_active || backdrop_fx_active) {
		return; // the backdrop arrival owns that layer until it lands
	}
	lv_obj_t *next = cover_fx_next_art();
	if (next && neighbour_cover.pixels) {
		lv_image_set_src(next, &neighbour_cover.dsc);
		if (layout_studio_now) {
			int top = 0;
			int size = studio_cover_geometry(&top);
			lv_obj_set_size(next, size, size);
			lv_obj_set_pos(next, (studio_box_w - size) / 2, top);
			if (studio_empty) {
				lv_obj_move_to_index(next, lv_obj_get_index(studio_empty) + 1);
			}
		} else {
			lv_obj_set_size(next, (int32_t)neighbour_cover.dsc.header.w, (int32_t)neighbour_cover.dsc.header.h);
			lv_obj_center(next);
		}
		lv_obj_set_hidden(next, false);
		lv_obj_set_style_translate_x(next, neighbour_dir * cover_fx_art_spacing() + x, 0);
	}
	lv_obj_t *bd = cover_fx_next_backdrop();
	if (bd && neighbour_backdrop.pixels && !metro_layout_now()) {
		lv_image_set_src(bd, &neighbour_backdrop.dsc);
		lv_obj_set_style_opa(bd, LV_OPA_COVER, 0);
		lv_obj_set_hidden(bd, false);
		lv_obj_set_style_translate_x(bd, neighbour_dir * backdrop_w + x, 0);
	}
	// The outgoing page rides with the outgoing sleeve, same x: the pair
	// of backdrop pages is adjacent exactly like the pair of sleeves. Only
	// when the incoming page is showing too, exactly as commit/snapback
	// gate it: with no neighbour backdrop the outgoing page moving would
	// bare a strip at the trailing edge (Studio's panel colour, the
	// controls block's elsewhere) for nothing to fill.
	lv_obj_t *old = cover_fx_old_backdrop();
	if (old && neighbour_backdrop.pixels && !metro_layout_now()) {
		if (!full_backdrop_now()) {
			const cover_image_t *shown = held_backdrop.pixels ? &held_backdrop
										   : (current_backdrop.pixels ? &current_backdrop : NULL);
			if (shown) {
				lv_image_set_src(old, &shown->dsc);
				lv_obj_set_style_opa(old, LV_OPA_COVER, 0);
				lv_obj_set_hidden(old, false);
			}
		}
		if (current_backdrop.pixels || held_backdrop.pixels) {
			lv_obj_set_style_translate_x(old, x, 0);
		}
	}
}

// Whether the neighbour already holds the full artwork for `path`.
static bool neighbour_has_track(const char *path) {
	return neighbour_ready && neighbour_has_full && neighbour_active && neighbour_cover.pixels && path &&
		   path[0] && strcmp(neighbour_path, path) == 0;
}

// player_screen_prev()'s first decision, shared with the swipe: past the
// first three seconds prev restarts this track rather than leaving it, so
// a backward drag then has no neighbour to preview and its release
// restarts instead of switching. Streams, books and podcasts never get
// here (their prev is a station step or a seek jump, handled elsewhere).
static bool prev_would_restart(void) {
	if (live_mode || audiobook_mode || podcast_mode || radio_is_active()) {
		return false;
	}
	device_state_t state;
	device_state_get(&state);
	return state.progress_current_secs > 3.0;
}

// The track a drag in `dir` would land on, without moving anything --
// exactly the track the released gesture's prev/next step lands on, no
// more: next by the same peek the prefetch uses, previous by the index
// before this one. Where the real step cannot be named by a peek -- prev
// restarting this track (above), or either direction chaining off the
// end of the queue onto the next record or folder (device_state_next /
// _prev via chain_beside, whose target no peek here can name) -- there
// is no neighbour to preview: the drag runs without one rather than
// showing a fake switch to a track the gesture will not land on.
// NULL-ish also at the end of a queue, on a stream, the same track again.
static bool neighbour_resolve(int dir, char *out, size_t out_size) {
	if (live_mode || audiobook_mode || podcast_mode) {
		return false;
	}
	bool ok = false;
	if (dir > 0) {
		bool chaining = device_state_album_chaining() || device_state_folder_chaining();
		if (!(chaining && playlist_at_end())) {
			ok = playlist_peek_auto(out, out_size);
		}
	} else {
		if (prev_would_restart()) {
			return false; // restart current: no fake previous cover
		}
		int count = playlist_count();
		int index = playlist_current_index();
		if (count > 1 && index > 0) {
			ok = playlist_path_at(index - 1, out, out_size);
		} else if (count > 1 && index == 0 && !device_state_album_chaining() &&
				   !device_state_folder_chaining()) {
			// No chain ahead of the first track: playlist_prev() wraps,
			// exactly as this peek does.
			ok = playlist_path_at(count - 1, out, out_size);
		}
	}
	if (!ok || !out[0] || strcmp(out, cover_shown_path) == 0) {
		return false;
	}
	return true;
}

// Asks for the neighbour once per gesture and direction; motion after that
// only repositions it. A direction reversal mid-drag is a new neighbour.
static void neighbour_ensure(int dir) {
	char path[512];
	if (!neighbour_resolve(dir, path, sizeof(path))) {
		if (neighbour_active || neighbour_requested || neighbour_ready) {
			neighbour_discard();
		}
		return;
	}
	if (neighbour_active && neighbour_dir == dir && strcmp(neighbour_path, path) == 0) {
		return; // already asked for, or already showing: never per motion
	}
	neighbour_discard();
	snprintf(neighbour_path, sizeof(neighbour_path), "%s", path);
	neighbour_dir = dir;
	neighbour_active = true;
	neighbour_requested = true;
	neighbour_has_full = false;
	neighbour_cover_full = false;
	neighbour_req_epoch = ++neighbour_epoch;
	int cover_w, cover_h;
	cover_request_size(&cover_w, &cover_h);
	bool metro = metro_layout_now();
	coverloader_request_player_neighbour(path, cover_w, cover_h, metro ? 0 : backdrop_w,
										 metro ? 0 : (full_backdrop_now() ? backdrop_studio_h : backdrop_h));
	cover_poll_start();
}

// Drops a completed neighbour that duplicates the track already on screen
// and is not the layer a gesture is showing.
static bool neighbour_drop_duplicate_shown(void) {
	if (!cover_fx_preview && !cover_request_outstanding && current_cover.pixels && cover_shown_path[0] &&
		strcmp(neighbour_path, cover_shown_path) == 0) {
		neighbour_discard();
		return true;
	}
	return false;
}

// Collects the neighbour decode on the cover poll. A take whose generation
// the session has moved past -- released, reversed, track changed -- is
// freed on the spot instead of being shown.
static void neighbour_poll(void) {
	if (!neighbour_requested) {
		return;
	}
	lv_obj_t *art = cover_fx_art();
	int32_t x = art ? lv_obj_get_style_translate_x(art, 0) : 0;
	if (!neighbour_ready) {
		cover_image_t preview;
		memset(&preview, 0, sizeof(preview));
		if (coverloader_take_player_neighbour_preview(&preview)) {
			if (neighbour_req_epoch != neighbour_epoch || !neighbour_active) {
				cover_free(&preview);
			} else {
				cover_free(&neighbour_cover);
				neighbour_cover = preview;
				neighbour_cover.dsc.data = neighbour_cover.pixels;
				neighbour_has_full = false;
				neighbour_cover_full = false;
				neighbour_ready = true;
				neighbour_place(x);
			}
		}
	}
	cover_image_t cover, backdrop_img;
	memset(&cover, 0, sizeof(cover));
	memset(&backdrop_img, 0, sizeof(backdrop_img)); // a not-found take writes neither
	bool finished = false;
	bool has = coverloader_take_player_neighbour(&cover, &backdrop_img, &finished);
	if (!has && !finished) {
		return;
	}
	if (has && !finished) {
		// The sleeve is ready before its backdrop: show it now, the backdrop
		// joins it on the next collect without holding the drag.
		if (neighbour_req_epoch != neighbour_epoch || !neighbour_active) {
			cover_free(&cover);
			return;
		}
		cover_free(&neighbour_cover);
		neighbour_cover = cover;
		neighbour_cover.dsc.data = neighbour_cover.pixels;
		neighbour_has_full = false;
		neighbour_cover_full = true;
		neighbour_ready = true;
		neighbour_place(x);
		return;
	}
	neighbour_requested = false;
	if (neighbour_req_epoch != neighbour_epoch || !neighbour_active) {
		cover_free(&cover);
		cover_free(&backdrop_img);
		return;
	}
	if (!has) {
		// Backdrop stage for the sleeve already shown, or no artwork at all.
		if (backdrop_img.pixels) {
			cover_free(&neighbour_backdrop);
			neighbour_backdrop = backdrop_img;
			neighbour_backdrop.dsc.data = neighbour_backdrop.pixels;
		}
		if (neighbour_cover.pixels && neighbour_cover_full) {
			// Finished with no backdrop (Metro, or nothing to blur): the
			// full sleeve is complete and may be promoted without a decode.
			neighbour_has_full = true;
			neighbour_ready = true;
			if (!neighbour_drop_duplicate_shown()) {
				neighbour_place(x);
			}
		}
		return;
	}
	cover_free(&neighbour_cover);
	cover_free(&neighbour_backdrop);
	neighbour_cover = cover;
	neighbour_cover.dsc.data = neighbour_cover.pixels;
	neighbour_backdrop = backdrop_img;
	if (neighbour_backdrop.pixels) {
		neighbour_backdrop.dsc.data = neighbour_backdrop.pixels;
	}
	neighbour_has_full = true;
	neighbour_cover_full = true;
	neighbour_ready = true;
	if (!neighbour_drop_duplicate_shown()) {
		neighbour_place(x);
	}
}

static void cover_fx_apply(lv_obj_t *obj, int32_t x) {
	if (!obj) {
		return;
	}
	lv_obj_set_style_translate_x(obj, x, 0);
}

// Full-screen backdrop pages are not translated on every animation frame:
// invalidating the whole screen each tick is what made the track-change slide
// stutter on the device. They stay put and the canonical surface swaps when
// the cover's ride finishes.
static bool cover_fx_full_backdrop_obj(lv_obj_t *obj) {
	return full_backdrop_now() && (obj == studio_bg || obj == studio_bg_next);
}

static void cover_fx_exec(void *var, int32_t v) {
	cover_fx_anim_t *fx = (cover_fx_anim_t *)var;
	if (!fx->obj || fx->epoch != cover_fx_epoch) {
		return;
	}
	cover_fx_apply(fx->obj, fx->from_x + (fx->to_x - fx->from_x) * v / 1000);
	if (fx->obj2) {
		cover_fx_apply(fx->obj2, fx->from_x2 + (fx->to_x2 - fx->from_x2) * v / 1000);
	}
	if (fx->obj3 && !cover_fx_full_backdrop_obj(fx->obj3)) {
		cover_fx_apply(fx->obj3, fx->from_x3 + (fx->to_x3 - fx->from_x3) * v / 1000);
	}
	if (fx->obj4 && !cover_fx_full_backdrop_obj(fx->obj4)) {
		cover_fx_apply(fx->obj4, fx->from_x4 + (fx->to_x4 - fx->from_x4) * v / 1000);
	}
}

// The decode landed: the canonical sleeve/backdrop now show the same
// pictures the neighbour layers are already centred on, so the layers come
// away and their buffers go -- nothing jumps, nothing was swapped mid-frame.
static void cover_fx_preview_swap(void) {
	cover_fx_preview_land_pending = false;
	cover_fx_preview = false;
	backdrop_fx_active = false; // the canonical surfaces take over below
	cover_fx_reset_all();
	if (current_backdrop.pixels) {
		// The staged backdrop may still be decoding: until it arrives the
		// held previous one must stay on screen rather than clearing.
		if (!full_backdrop_now()) {
			lv_obj_set_style_bg_image_src(player_menu, &current_backdrop.dsc, 0);
		} else if (studio_bg) {
			lv_image_set_src(studio_bg, &current_backdrop.dsc);
			lv_obj_set_hidden(studio_bg, false);
		}
		cover_free(&held_backdrop);
	}
	neighbour_discard();
}

static void cover_fx_done(lv_anim_t *a) {
	(void)a;
	cover_fx_anim_t *fx = &cover_fx_anim;
	fx->active = false;
	if (!fx->obj || fx->epoch != cover_fx_epoch) {
		return;
	}
	lv_obj_t *obj = fx->obj;
	lv_obj_t *obj2 = fx->obj2;
	lv_obj_t *obj3 = fx->obj3;
	lv_obj_t *obj4 = fx->obj4;
	bool preview = fx->preview;
	fx->obj = NULL;
	fx->obj2 = NULL;
	fx->obj3 = NULL;
	fx->obj4 = NULL;
	if (fx->hold && cover_fx_preview_land_pending) {
		// Landed while the ride was still running: now it is home, swap.
		if (cover_fx_deferred) {
			cover_fx_flush_reload();
		}
		cover_fx_preview_swap();
		cover_transition_sync();
		return;
	}
	if (fx->hold && cover_fx_pending) {
		// The sleeve keeps its out position while the track changes;
		// nothing pops back into the middle while a same cover id is asked
		// for or the deferred reload waits for the slide to finish.
		if (cover_fx_deferred) {
			cover_fx_flush_reload();
		}
		cover_transition_sync();
		return;
	}
	cover_fx_reset_obj(obj);
	cover_fx_reset_obj(obj2);
	cover_fx_reset_obj(obj3);
	cover_fx_reset_obj(obj4);
	if (preview) {
		cover_fx_preview = false;
		neighbour_discard(); // snapback done: the neighbour goes back off stage
	} else if (backdrop_fx_active) {
		// The arrival slide is home: the canonical surfaces take the new
		// backdrop in this same callback and the pages go away.
		backdrop_fx_active = false;
		backdrop_commit_canonical();
		backdrop_next_hide();
	}
	cover_transition_sync();
}

static void cover_fx_anim_cancel(void) {
	lv_anim_delete(&cover_fx_anim, cover_fx_exec);
	cover_fx_anim.active = false;
	cover_fx_anim.obj = NULL;
	cover_fx_anim.obj2 = NULL;
	cover_fx_anim.obj3 = NULL;
	cover_fx_anim.obj4 = NULL;
	cover_fx_anim.preview = false;
}

static void cover_fx_start3(lv_obj_t *obj, int32_t to_x, lv_obj_t *obj2, int32_t to_x2, lv_obj_t *obj3,
							int32_t to_x3, lv_obj_t *obj4, int32_t to_x4, uint32_t ms, bool preview) {
	if (!obj) {
		return;
	}
	cover_fx_anim_cancel();
	cover_fx_anim.obj = obj;
	cover_fx_anim.from_x = lv_obj_get_style_translate_x(obj, 0);
	cover_fx_anim.to_x = to_x;
	cover_fx_anim.obj2 = obj2;
	cover_fx_anim.from_x2 = obj2 ? lv_obj_get_style_translate_x(obj2, 0) : 0;
	cover_fx_anim.to_x2 = to_x2;
	cover_fx_anim.obj3 = obj3;
	cover_fx_anim.from_x3 = obj3 ? lv_obj_get_style_translate_x(obj3, 0) : 0;
	cover_fx_anim.to_x3 = to_x3;
	cover_fx_anim.obj4 = obj4;
	cover_fx_anim.from_x4 = obj4 ? lv_obj_get_style_translate_x(obj4, 0) : 0;
	cover_fx_anim.to_x4 = to_x4;
	cover_fx_anim.epoch = cover_fx_epoch;
	cover_fx_anim.active = true;
	cover_fx_anim.hold = false;
	cover_fx_anim.preview = preview;

	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, &cover_fx_anim);
	lv_anim_set_exec_cb(&a, cover_fx_exec);
	lv_anim_set_values(&a, 0, 1000);
	lv_anim_set_duration(&a, ms);
	lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
	lv_anim_set_completed_cb(&a, cover_fx_done);
	lv_anim_start(&a);
}

static void cover_fx_start(lv_obj_t *obj, int32_t to_x, uint32_t ms) {
	cover_fx_start3(obj, to_x, NULL, 0, NULL, 0, NULL, 0, ms, false);
}

static void cover_fx_cancel_pending_ex(bool keep_preview) {
	cover_fx_anim_cancel();
	cover_fx_pending = false;
	cover_fx_expect_refresh = false;
	cover_fx_preview_land_pending = false;
	cover_fx_epoch++;
	if (!keep_preview) {
		cover_fx_preview = false;
		if (cover_fx_allowed()) {
			cover_fx_reset_all();
		}
		neighbour_discard();
	}
	if (cover_fx_deferred) {
		cover_fx_flush_reload(); // a newer swipe cannot drop the track's decode
	}
	cover_transition_sync();
}

static void cover_fx_cancel_pending(void) { cover_fx_cancel_pending_ex(false); }

static bool cover_fx_commit(int dir) {
	if (!player_swipe_gestures() || !cover_fx_allowed() || !cover_img) {
		return false;
	}
	backdrop_fx_finalize(); // the committed ride owns the backdrop layers from here
	// A neighbour already riding in for this very direction stays up and
	// becomes the sleeve the ride carries home; anything else goes.
	bool keep = neighbour_ready && neighbour_active && neighbour_dir == dir;
	cover_fx_cancel_pending_ex(keep);
	cover_fx_pending = true;
	cover_fx_pending_dir = dir;
	cover_fx_expect_refresh = true;
	cover_fx_preview = keep;
	if (current_cover.pixels) {
		lv_obj_t *art = cover_fx_art();
		if (art) {
			if (keep) {
				lv_obj_t *bd = cover_fx_next_backdrop();
				bool bd_shown = bd && neighbour_backdrop.pixels && !lv_obj_is_hidden(bd);
				lv_obj_t *old = cover_fx_old_backdrop();
				bool old_shown = bd_shown && old && !metro_layout_now() &&
								 (current_backdrop.pixels || held_backdrop.pixels) &&
								 (full_backdrop_now() || !lv_obj_is_hidden(old));
				cover_fx_start3(art, -dir * cover_fx_art_spacing(), cover_fx_next_art(), 0,
								bd_shown ? bd : NULL, 0, old_shown ? old : NULL,
								-dir * backdrop_w, COVER_FX_COMMIT_MS, true);
			} else {
				cover_fx_start(art, -dir * COVER_FX_OUT_PX, COVER_FX_OUT_MS);
			}
			cover_fx_anim.hold = true;
		}
	}
	cover_transition_sync();
	return true;
}

static void cover_fx_drag(int dx) {
	if (!player_swipe_gestures() || !cover_fx_allowed() || !current_cover.pixels) {
		return;
	}
	lv_obj_t *art = cover_fx_art();
	if (!art) {
		return;
	}
	backdrop_fx_finalize(); // the drag owns the layers from here: land the arrival first
	if (cover_fx_pending || cover_fx_anim.active) {
		cover_fx_cancel_pending();
	}
	int32_t x = (int32_t)dx * COVER_FX_DRAG_RESIST_NUM / COVER_FX_DRAG_RESIST_DEN;
	if (x > COVER_FX_DRAG_MAX) {
		x = COVER_FX_DRAG_MAX;
	} else if (x < -COVER_FX_DRAG_MAX) {
		x = -COVER_FX_DRAG_MAX;
	}
	cover_fx_apply(art, x);
	if (dx != 0) {
		int dir = dx < 0 ? 1 : -1;
		neighbour_ensure(dir);
		if (neighbour_ready) {
			neighbour_place(x);
		}
	}
}

static void cover_fx_snapback(void) {
	if (!cover_fx_allowed() || !current_cover.pixels) {
		if (neighbour_active || neighbour_requested || neighbour_ready) {
			neighbour_discard();
		}
		return;
	}
	lv_obj_t *art = cover_fx_art();
	if (!art) {
		return;
	}
	if (lv_obj_get_style_translate_x(art, 0) == 0) {
		if (neighbour_active || neighbour_requested || neighbour_ready) {
			neighbour_discard();
		}
		return;
	}
	if (!neighbour_ready && (neighbour_active || neighbour_requested)) {
		neighbour_discard(); // never showed: abandon it now, not when it lands
	}
	lv_obj_t *next = neighbour_ready ? cover_fx_next_art() : NULL;
	lv_obj_t *bd = cover_fx_next_backdrop();
	bool bd_shown = next && bd && neighbour_backdrop.pixels && !lv_obj_is_hidden(bd);
	lv_obj_t *old = cover_fx_old_backdrop();
	bool old_shown = bd_shown && old && !metro_layout_now() &&
					 (current_backdrop.pixels || held_backdrop.pixels) &&
					 (full_backdrop_now() || !lv_obj_is_hidden(old));
	cover_fx_start3(art, 0, next, neighbour_dir * cover_fx_art_spacing(), bd_shown ? bd : NULL,
					neighbour_dir * backdrop_w, old_shown ? old : NULL, 0, COVER_FX_SNAP_MS,
					next != NULL);
}

// The arrival slide, shared by a committed swipe's late decode and by a
// button/auto step (no swipe pending): one animation, one duration, one
// easing and one pixel displacement drive the sleeve in from
// dir * COVER_FX_IN_PX and both backdrop pages with it -- the incoming
// page from the same dir * COVER_FX_IN_PX, the outgoing held page under
// it out to -dir * COVER_FX_IN_PX -- so the backdrop's leading edge stays
// on the sleeve's edge at every progress value and both land in the same
// frame. The held backdrop underneath still covers the whole box while
// the incoming page travels, so no strip of panel colour is exposed.
// With no backdrop arrival pending (same picture, no artwork, gestures
// off) it is exactly the old sleeve-only slide. The caller has already
// assigned the new picture to current_backdrop; while the arrival runs the
// canonical surfaces keep showing the held one (backdrop_fx_active), and
// cover_fx_done() commits them at the end of the slide.
static void cover_fx_slide_in(bool has_cover, int dir) {
	const int32_t slide_from = dir * COVER_FX_IN_PX;
	bool arrival = backdrop_fx_active && held_backdrop.pixels && current_backdrop.pixels &&
				   !metro_layout_now();
	cover_fx_reset_all();
	if (cover_fx_preview) {
		cover_fx_preview = false;
		neighbour_discard();
	}
	lv_obj_t *bd = NULL;
	lv_obj_t *bd_old = NULL;
	if (arrival && !full_backdrop_now()) {
		bd = cover_fx_next_backdrop();
		bd_old = cover_fx_old_backdrop();
		if (bd_old && !full_backdrop_now()) {
			lv_image_set_src(bd_old, &held_backdrop.dsc);
			lv_obj_set_style_opa(bd_old, LV_OPA_COVER, 0);
			lv_obj_set_hidden(bd_old, false);
		}
		if (bd_old) {
			cover_fx_apply(bd_old, 0);
		}
		if (bd) {
			lv_image_set_src(bd, &current_backdrop.dsc);
			lv_obj_set_style_opa(bd, LV_OPA_COVER, 0);
			cover_fx_apply(bd, slide_from);
			lv_obj_set_hidden(bd, false);
			if (full_backdrop_now() && studio_bg) {
				lv_obj_move_to_index(bd, lv_obj_get_index(studio_bg) + 1);
			}
		} else { // nowhere to arrive on: land the canonical surfaces now
			bd_old = NULL;
			backdrop_fx_active = false;
			backdrop_commit_canonical();
			backdrop_next_hide();
		}
	}
	lv_obj_t *target = has_cover ? cover_fx_art() : cover_fx_placeholder();
	if (!target) {
		if (arrival) {
			backdrop_fx_active = false;
			backdrop_commit_canonical();
			backdrop_next_hide();
		}
		return;
	}
	cover_fx_apply(target, slide_from);
	cover_fx_start3(target, 0, NULL, 0, bd, 0, bd_old, bd_old ? -slide_from : 0, COVER_FX_IN_MS, false);
}

static void cover_fx_land(bool has_cover) {
	if (!cover_fx_pending) {
		return;
	}
	int dir = cover_fx_pending_dir;
	// The neighbour rode in centred and the decode that just landed is its
	// own picture: swap under it instead of sliding the canonical sleeve in
	// over it (which would pop). Still riding: swap when the ride ends. A
	// promoted neighbour (its buffers moved into current_*) swaps the
	// same way, with nothing left to discard but the layers.
	bool seamless = cover_fx_preview_promoted ||
					(cover_fx_preview && neighbour_ready && neighbour_active && has_cover &&
					 neighbour_cover.pixels && strcmp(neighbour_path, cover_shown_path) == 0);
	if (seamless && cover_fx_anim.active) {
		cover_fx_preview_land_pending = true;
		cover_fx_pending = false;
		cover_fx_expect_refresh = false;
		return;
	}
	cover_fx_pending = false;
	cover_fx_expect_refresh = false;
	cover_fx_anim_cancel();
	cover_fx_epoch++;
	if (!cover_fx_allowed()) {
		if (cover_fx_preview || cover_fx_preview_promoted) {
			cover_fx_preview = false;
			neighbour_discard();
		}
		if (backdrop_fx_active) {
			backdrop_fx_active = false;
			backdrop_commit_canonical();
			backdrop_next_hide();
		}
		return;
	}
	if (seamless) {
		cover_fx_preview_swap();
		return;
	}
	cover_fx_slide_in(has_cover, dir);
}

// Finishes a staged cover/backdrop arrival: a pending swipe lands, and a
// stepped load with a held backdrop still slides even without a swipe.
static void cover_fx_finish_staged(bool has_cover, bool had_held) {
	bool stepped = cover_fx_load_stepped;
	cover_fx_load_stepped = false;
	if (has_cover && cover_fx_pending) {
		cover_fx_land(true);
	} else if (stepped && has_cover && cover_fx_allowed() && had_held && player_swipe_gestures() &&
			   !metro_layout_now() && lyrics_progress == 0) {
		cover_fx_slide_in(true, cover_fx_refresh_dir);
	}
}

// ---------------------------------------------------------------------------
// Backdrop arrival: the incoming blurred backdrop on its own layer,
// sliding in beside the outgoing page. There is no backdrop animation of
// its own any more: the arrival rides the cover animation above (its
// third/fourth objects), so sleeve and backdrop pages share one clock,
// one duration and one easing in drag, commit, snapback and land alike,
// and backdrop_fx_active only marks that the arrival slide owns the
// backdrop layers until cover_fx_done() commits them.
//
// The previous backdrop is kept -- current_backdrop moved into
// held_backdrop -- from the moment its track goes away until the new one
// has arrived beside it, so a track change never flashes to the plain
// panel colour while the decode runs. Only with gestures on, only outside
// Metro layout (which has no backdrop at all), and never under the lyrics
// page, which dresses the same surfaces itself. At the end of the slide
// the canonical surfaces take the new picture, the layers go away and the
// held buffer is freed: two backdrops at most, and only while they overlap.
// ---------------------------------------------------------------------------

// Points both canonical surfaces at the new backdrop and drops the held one.
static void backdrop_commit_canonical(void) {
	if (!metro_layout_now()) {
		lv_obj_set_style_bg_image_src(player_menu, current_backdrop.pixels ? &current_backdrop.dsc : NULL, 0);
	}
	if (full_backdrop_now() && studio_bg) {
		lv_image_set_src(studio_bg, current_backdrop.pixels ? &current_backdrop.dsc : NULL);
		lv_obj_set_hidden(studio_bg, current_backdrop.pixels == NULL);
	}
	cover_fx_reset_obj(studio_bg); // its last ride ends wherever it ended
	backdrop_held_hide();
	cover_free(&held_backdrop);
	set_over_cover(chrome_over_cover); // the ink follows the canonical backdrop now shown
}

// Ends an arrival in place: the canonical surfaces take the incoming
// picture and the layers go away. The takeover point for whoever owns
// these layers next (a drag, a committed ride, the lyrics page): the
// picture does not change, only the slide finishes early, and no other
// animation is writing the layers afterwards.
static void backdrop_fx_finalize(void) {
	if (!backdrop_fx_active) {
		return;
	}
	cover_fx_anim_cancel();
	backdrop_fx_active = false;
	backdrop_commit_canonical();
	backdrop_next_hide();
}

// Stops an arrival in flight without touching the canonical pictures: the
// caller repoints the canonical surfaces (a reload moves the current
// backdrop into held) or clears them (Metro), so the layers only have to
// go away and the sleeve the arrival was carrying home is put back.
static void backdrop_fx_cancel(void) {
	if (!backdrop_fx_active) {
		return;
	}
	lv_obj_t *obj = cover_fx_anim.obj;
	cover_fx_anim_cancel();
	if (obj) {
		cover_fx_reset_obj(obj);
	}
	backdrop_fx_active = false;
	cover_fx_reset_obj(studio_bg);
	backdrop_next_hide();
}

// Throws away what is on screen and asks for the artwork of `filepath`. The
// half of refresh_cover() that runs once it is known that the picture really is
// changing.
static void reload_cover_now(const char *filepath) {
	// Whether the load landing from here may slide in on arrival: only one
	// a refresh_cover() set off (a step, a button, an auto-advance). A
	// direct reload -- a layout crossing re-asking for the same track --
	// lands in place instead, and takes the stepped flag with it either way.
	cover_fx_load_stepped = cover_fx_refresh_stepped;
	cover_fx_refresh_stepped = false;
	for (int i = 0; i < cover_release_cb_count; i++) {
		if (cover_release_cbs[i]) {
			cover_release_cbs[i]();
		}
	}

	// A neighbour sleeve already centred for this very track (a committed
	// swipe whose ride has finished) stays up over the gap; any other
	// neighbour belongs to a gesture that is over and goes away now.
	bool preserve_preview = cover_fx_pending && neighbour_ready && neighbour_active && filepath && filepath[0] &&
							strcmp(neighbour_path, filepath) == 0;
	if (!preserve_preview) {
		neighbour_discard();
	}
	if (backdrop_fx_active) {
		backdrop_fx_cancel(); // the layer goes; the surfaces are repointed below
	}

	// Detach the old pixels before freeing them, so nothing can draw from a
	// buffer that's already gone. The placeholder covers the gap while the
	// worker decodes.
	lv_image_set_src(cover_img, NULL);
	// The blur of the picture going away goes with it, from behind the words
	// too: until the new one is made they are on a plain dark page.
	lyrics_bg_forget();

	// The outgoing backdrop is held on screen while the next one decodes,
	// unless there is nothing to hold or nothing to arrive over it --
	// gestures off, Metro, the lyrics page over the same surfaces -- in
	// which case it goes away as it always did. The held layer (and
	// Studio's surface) are repointed at the moved buffer in this same
	// breath and put back at rest: a layer still carrying a finished
	// ride's displacement must not shift the held picture while it waits.
	bool hold_backdrop = player_swipe_gestures() && !metro_layout_now() && lyrics_progress == 0 &&
						 filepath && filepath[0] && current_backdrop.pixels;
	if (hold_backdrop) {
		cover_free(&held_backdrop);
		held_backdrop = current_backdrop;
		memset(&current_backdrop, 0, sizeof(current_backdrop));
		held_backdrop.dsc.data = held_backdrop.pixels;
		if (!full_backdrop_now()) {
			lv_obj_set_style_bg_image_src(player_menu, &held_backdrop.dsc, 0);
			if (backdrop_held) {
				lv_image_set_src(backdrop_held, &held_backdrop.dsc);
				lv_obj_set_style_opa(backdrop_held, LV_OPA_COVER, 0);
				lv_obj_set_hidden(backdrop_held, false);
			}
			cover_fx_reset_obj(backdrop_held);
		} else {
			cover_fx_reset_obj(studio_bg);
		}
	} else {
		cover_free(&held_backdrop);
		cover_free(&current_backdrop);
		lv_obj_set_style_bg_image_src(player_menu, NULL, 0);
		backdrop_held_hide(); // whatever it pointed at is gone now
		cover_fx_reset_obj(studio_bg);
		if (full_backdrop_now() && studio_bg) {
			lv_image_set_src(studio_bg, NULL); // full-screen surface points at the freed backdrop
		}
	}
	cover_free(&current_cover);
	bar_over_player_update();

	cover_show(false);
	// Studio holds pointers to both of those, so it is told in the same breath:
	// its sleeve and its background come down and the empty square goes up for
	// as long as the decode takes -- unless the neighbour sleeve is the one
	// showing in its place.
	if (layout_studio_now) {
		studio_refresh_cover();
		if (preserve_preview && studio_empty) {
			lv_obj_set_hidden(studio_empty, true);
		}
	} else if (layout_alt_now) {
		full_backdrop_refresh();
	}

	// Backdrop gone: the chrome goes back to following the theme (or Metro
	// layout's black, in set_over_cover()). A reload is outstanding from here
	// on, not only once it is asked for below: clearing the cover accent can
	// set off a theme refresh, whose player_refresh_theme() must see the
	// request as out and not ask for the same cover a second time from
	// inside this one (refresh_cover() would reload it again).
	cover_request_outstanding = true;
	set_over_cover(held_backdrop.pixels != NULL); // a held backdrop is still a backdrop up
	album_tone = 0;
	cover_highlight_sync(); // no sleeve up, so no cover accent either
	paint_alt_tint();

	lv_obj_invalidate(cover_panel);
	lv_obj_invalidate(player_menu);

	if (filepath && filepath[0]) {
		backdrop_is_studio = full_backdrop_now();
		cover_set_backdrop_upright(backdrop_is_studio);

		// The sleeve is asked for at the size the arrangement in force will
		// draw it. A picture that does not match its widget is resampled by
		// LVGL on every frame it is drawn, and every frame is what a sheet
		// being dragged, or the control centre coming down over it, means: in
		// Studio the picture is decoded at the width of the screen and shown
		// at two thirds of it, and that resampling is the interface's core
		// being spent again and again on an answer that never changes.
		int cover_w, cover_h;
		cover_request_size(&cover_w, &cover_h);
		// Metro layout asks for no backdrop: the blur pass and the buffer
		// behind the controls are RAM and time spent on a picture the black
		// page never shows. A 0 size loads the cover alone
		// (cover_load_player_images()).
		bool metro = metro_layout_now();
		// The neighbour for this very track is already decoded and held
		// (a committed swipe whose ride has finished: no cover animation
		// is running now). Do not ask the loader to decode the same path
		// a second time beside it: the poll promotes the neighbour's own
		// buffers instead (apply_cover_result), so at most one cover and
		// one backdrop for this track exist, plus the held previous
		// backdrop while it fades out. Any other case decodes as before.
		if (neighbour_has_track(filepath) && !cover_fx_anim.active) {
			cover_neighbour_promote = true;
		} else {
			cover_neighbour_promote = false; // a real decode supersedes any stale promote
			coverloader_request_player(filepath, cover_w, cover_h, metro ? 0 : backdrop_w,
									   metro ? 0 : (backdrop_is_studio ? backdrop_studio_h : backdrop_h));
		}
		cover_request_outstanding = true;

		// The track changed but its artwork has not decoded yet: slide the
		// placeholder in on the held blurred backdrop now instead of leaving it
		// standing still until the cover lands. A committed swipe has already
		// finished its slide-out, so its pending arrival starts here too; a
		// neighbour that was already decoded for this track skips it.
		if (!cover_neighbour_promote && !preserve_preview && cover_fx_allowed() &&
			(cover_fx_pending || cover_fx_load_stepped)) {
			if (cover_fx_pending) {
				cover_fx_land(false);
			} else {
				cover_fx_slide_in(false, cover_fx_refresh_dir);
			}
		}

		// The collector rides on the progress timer too; make sure it is
		// ticking even when nothing is playing (paused player, theme change).
		lv_timer_resume(progress_slider_timer);
		cover_poll_start();
	} else {
		cover_neighbour_promote = false;
		cover_request_outstanding = false;
		if (cover_fx_pending) {
			cover_fx_land(false);
		}
	}
	cover_transition_sync();
}

// While a swipe's old sleeve is still sliding out, the reload waits for that
// slide to finish so the old picture is not swapped for the placeholder 30 ms
// into it. A rapid second swipe flushes it through cover_fx_cancel_pending().
static void reload_cover(const char *filepath) {
	if (cover_fx_pending && cover_fx_anim.active && cover_fx_anim.hold) {
		snprintf(cover_fx_deferred_path, sizeof(cover_fx_deferred_path), "%s", filepath ? filepath : "");
		cover_fx_deferred = true;
		return;
	}
	reload_cover_now(filepath);
}

// A track change.
//
// The next track of a record carries the record's cover, and so does the next
// file in a folder that keeps its picture beside the music. Decoding it again
// is a second of this processor's time for a picture that does not change, and
// the cover blinking out to the placeholder and back is the part the user sees.
//
// So nothing is thrown away yet: the loader is asked what the new track's
// artwork is -- which it answers by reading the picture, not by decoding it --
// and only an answer that differs from what is on screen costs anything. When
// it does differ the old cover stays up for the one poll that takes, which
// still reads better than a placeholder in the gap.
static void refresh_cover(const char *filepath) {
	if (!cover_img)
		return;

	cover_refresh_seq++;
	cover_fx_refresh_dir = cover_fx_step_dir; // this refresh's arrival, if any, slides this way
	cover_fx_step_dir = 1;
	cover_fx_refresh_stepped = true; // the load this refresh sets off may slide on landing
	if (cover_fx_pending) {
		if (cover_fx_expect_refresh) {
			cover_fx_expect_refresh = false;
		} else {
			cover_fx_cancel_pending(); // a later track change: drop the stale swipe
		}
	}

	snprintf(cover_shown_path, sizeof(cover_shown_path), "%s", filepath ? filepath : "");
	if (filepath && filepath[0]) {
		coverloader_warm_prefer(filepath);
	}
	// Every track change brings a new "next track", including the same-picture
	// case below that never lands a cover. Keep the next cover's id and picture
	// warm so the following change does not wait for an extraction or decode.
	prefetch_next_cover();

	if (cover_shown_id != 0 && current_cover.pixels && filepath && filepath[0]) {
		cover_id_state = COVER_ID_NEW_TRACK;
		coverloader_request_player_id(filepath);
		lv_timer_resume(progress_slider_timer);
		cover_poll_start();
		return;
	}

	cover_id_state = COVER_ID_IDLE;
	cover_incoming_id = 0;
	reload_cover(filepath);
}

// The answer to whichever question was asked, picked up on the progress poll.
static void apply_cover_id_result(void) {
	if (cover_id_state == COVER_ID_IDLE) {
		return;
	}
	uint64_t id = 0;
	bool finished = false;
	coverloader_take_player_id(&id, &finished);
	if (!finished) {
		return;
	}

	if (cover_id_state == COVER_ID_MEASURE) {
		cover_id_state = COVER_ID_IDLE;
		cover_shown_id = id;
		return;
	}

	cover_id_state = COVER_ID_IDLE;

	// The same picture: the cover, the backdrop, the sleeve colour and the
	// chrome all stay exactly as they are. This is the whole point.
	if (id != 0 && id == cover_shown_id) {
		cover_fx_refresh_stepped = false; // no load follows: nothing may slide on a later one
		if (cover_fx_pending) {
			cover_fx_land(true); // same sleeve: bring it back in from the other side
		}
		return;
	}

	// Different, and its id is already known: the decode does not have to be
	// asked what it produced.
	cover_incoming_id = id;
	reload_cover(cover_shown_path);
}

// Shows the cached-thumbnail preview while the full cover/backdrop decode is
// still running. Keeps the request outstanding and leaves the backdrop, tone
// and chrome for the full result.
static void apply_cover_preview(void) {
	if (!cover_request_outstanding || cover_id_state != COVER_ID_IDLE || cover_neighbour_promote ||
		current_cover.pixels) {
		return;
	}
	cover_image_t preview;
	memset(&preview, 0, sizeof(preview));
	if (!coverloader_take_player_preview(&preview)) {
		return;
	}
	current_cover = preview;
	current_cover.dsc.data = current_cover.pixels;
	lv_image_set_src(cover_img, &current_cover.dsc);
	lv_obj_set_size(cover_img, current_cover.dsc.header.w, current_cover.dsc.header.h);
	lv_obj_center(cover_img);
	cover_show(true);
	if (layout_studio_now) {
		studio_refresh_cover();
	} else if (layout_alt_now) {
		full_backdrop_refresh();
	}
	bar_over_player_update();
	lv_obj_invalidate(cover_panel);
	miniplayer_refresh();
}

// Applies the full cover as soon as its decode lands, while the blurred
// backdrop is still being built. The held backdrop stays up underneath.
static void apply_cover_stage(cover_image_t *incoming) {
	cover_shown_id = cover_incoming_id;
	if (cover_shown_id == 0 && cover_shown_path[0]) {
		cover_id_state = COVER_ID_MEASURE;
		coverloader_request_player_id(cover_shown_path);
		cover_poll_start();
	}
	if (current_cover.pixels) {
		lv_image_set_src(cover_img, NULL);
		if (studio_cover) {
			lv_image_set_src(studio_cover, NULL);
		}
		cover_free(&current_cover);
	}
	current_cover = *incoming;
	current_cover.dsc.data = current_cover.pixels;
	lv_image_set_src(cover_img, &current_cover.dsc);
	lv_obj_set_size(cover_img, current_cover.dsc.header.w, current_cover.dsc.header.h);
	lv_obj_center(cover_img);
	cover_show(true);
	set_over_cover(true);
	album_tone_recompute();
	cover_highlight_sync();
	paint_alt_tint();
	lv_obj_invalidate(cover_panel);
	lv_obj_invalidate(player_menu);
	if (layout_studio_now) {
		studio_refresh_cover();
	} else if (layout_alt_now) {
		full_backdrop_refresh();
	}
	bar_over_player_update();
	if (lyrics_progress > 0) {
		lyrics_look(true);
	}
	cover_incoming_id = 0;
	cover_fx_finish_staged(true, held_backdrop.pixels != NULL);
	cover_transition_sync();
	miniplayer_refresh();
}

// Applies the backdrop after its cover is already on screen. No frame-by-frame
// slide: the new backdrop lands in place and the request finishes here.
static void apply_backdrop_stage(cover_image_t *incoming) {
	bool has = incoming && incoming->pixels;
	bool had_held = held_backdrop.pixels != NULL;
	if (current_backdrop.pixels) {
		cover_free(&current_backdrop);
	}
	memset(&current_backdrop, 0, sizeof(current_backdrop));
	if (has) {
		current_backdrop = *incoming;
		current_backdrop.dsc.data = current_backdrop.pixels;
	}
	backdrop_fx_active = false;
	cover_free(&held_backdrop);
	backdrop_next_hide();
	cover_fx_reset_obj(studio_bg);
	if (!metro_layout_now()) {
		lv_obj_set_style_bg_image_src(player_menu, has ? &current_backdrop.dsc : NULL, 0);
	}
	if (full_backdrop_now() && studio_bg) {
		lv_image_set_src(studio_bg, has ? &current_backdrop.dsc : NULL);
		lv_obj_set_hidden(studio_bg, !has);
	}
	set_over_cover(true);
	if (has) {
		lyrics_bg_prepare();
	} else {
		lyrics_bg_forget();
	}
	lv_obj_invalidate(cover_panel);
	lv_obj_invalidate(player_menu);
	bar_over_player_update();
	if (lyrics_progress > 0) {
		lyrics_look(true);
	}
	if (layout_studio_now) {
		studio_refresh_cover();
	} else if (layout_alt_now) {
		full_backdrop_refresh();
	}
	cover_request_outstanding = false;
	cover_incoming_id = 0;
	cover_fx_finish_staged(current_cover.pixels != NULL, had_held);
	cover_transition_sync();
	miniplayer_refresh();
}

// Picks up the worker's finished artwork, if any. Runs on the UI thread from
// the progress timer, so touching widgets here is allowed.
static void apply_cover_result(void) {
	if (!cover_request_outstanding) {
		return;
	}
	apply_cover_preview();

	cover_image_t new_cover, new_backdrop;
	memset(&new_cover, 0, sizeof(new_cover));
	memset(&new_backdrop, 0, sizeof(new_backdrop)); // a not-found take writes neither
	bool finished = false;
	bool has_cover = false;
	bool promoted = false;		// the buffers are the neighbour's own, moved -- no decode result
	bool reused_centred = false; // ...and it was centred for this track: no backdrop arrival
	bool stepped = false;		 // this landing load came from a refresh_cover() step

	if (cover_neighbour_promote) {
		// reload_cover_now() skipped its decode because this neighbour
		// was already decoded for the track: move its buffers instead
		// of decoding the same path a second time beside them.
		cover_neighbour_promote = false;
		finished = true;
		if (neighbour_has_track(cover_shown_path)) {
			reused_centred = cover_fx_preview;
			new_cover = neighbour_cover;
			memset(&neighbour_cover, 0, sizeof(neighbour_cover));
			if (neighbour_backdrop.pixels) {
				new_backdrop = neighbour_backdrop;
				memset(&neighbour_backdrop, 0, sizeof(neighbour_backdrop));
			}
			neighbour_ready = false;
			neighbour_has_full = false;
			neighbour_cover_full = false;
			promoted = true;
			has_cover = true;
			coverloader_release_player(); // no player decode for this track: drop any stale job
		} else {
			// The neighbour went away before the poll: decode for real.
			// Still outstanding -- the poll keeps running for the answer.
			int cover_w, cover_h;
			cover_request_size(&cover_w, &cover_h);
			bool metro = metro_layout_now();
			coverloader_request_player(cover_shown_path, cover_w, cover_h, metro ? 0 : backdrop_w,
									   metro ? 0 : (backdrop_is_studio ? backdrop_studio_h : backdrop_h));
			return;
		}
	} else {
		has_cover = coverloader_take_player(&new_cover, &new_backdrop, &finished);
		if (!has_cover && !finished) {
			return; // still decoding; the placeholder stays up
		}
		// The neighbour landed while the player's own decode was running,
		// so both exist for this track now. Free the duplicate decode and
		// move the neighbour's buffers -- also when the player's cover
		// arrived staged before its own backdrop. A backdrop the neighbour
		// did not bring (Metro-sized neighbour) keeps the decode's.
		if (has_cover && neighbour_has_track(cover_shown_path)) {
			if (finished || neighbour_backdrop.pixels) {
				cover_free(&new_cover);
				reused_centred = cover_fx_preview;
				new_cover = neighbour_cover;
				memset(&neighbour_cover, 0, sizeof(neighbour_cover));
				if (neighbour_backdrop.pixels) {
					cover_free(&new_backdrop);
					new_backdrop = neighbour_backdrop;
					memset(&neighbour_backdrop, 0, sizeof(neighbour_backdrop));
				}
				neighbour_ready = false;
				neighbour_has_full = false;
				neighbour_cover_full = false;
				promoted = true;
				if (!finished) {
					// The neighbour already brought the full pair; the player's
					// remaining backdrop is no longer needed.
					coverloader_release_player();
					finished = true;
				}
			} else if (!cover_fx_preview) {
				// No neighbour backdrop yet and the player still needs its own
				// pending one: drop only the duplicate neighbour cover.
				neighbour_discard();
			}
		}
		if (has_cover && !finished) {
			apply_cover_stage(&new_cover);
			return;
		}
		if (!has_cover && finished && (new_backdrop.pixels || current_cover.pixels)) {
			if (neighbour_has_track(cover_shown_path) && !cover_fx_preview) {
				// The staged cover's own backdrop already landed: the duplicate
				// neighbour pair is not shown and would only live beside it.
				neighbour_discard();
			}
			apply_backdrop_stage(&new_backdrop);
			return;
		}
	}
	cover_request_outstanding = false;
	stepped = cover_fx_load_stepped; // consumed by this landing, whatever it turns out to be
	cover_fx_load_stepped = false;

	if (promoted && reused_centred) {
		cover_fx_preview_promoted = true; // cover_fx_land() swaps, it does not slide in over
	}

	if (has_cover) {
		// What is now on screen, so the next track can be asked whether its
		// artwork is this same picture. Usually known already; when it is not
		// -- the first cover after the player opens, a station's icon -- the
		// loader is asked, because working the id out reads the file and this
		// is the interface thread.
		cover_shown_id = cover_incoming_id;
		if (cover_shown_id == 0 && cover_shown_path[0]) {
			cover_id_state = COVER_ID_MEASURE;
			coverloader_request_player_id(cover_shown_path);
			cover_poll_start();
		}

		if (current_cover.pixels) {
			lv_image_set_src(cover_img, NULL);
			if (studio_cover) {
				lv_image_set_src(studio_cover, NULL);
			}
			cover_free(&current_cover);
		}
		current_cover = new_cover;
		current_cover.dsc.data = current_cover.pixels; // struct moved, buffer didn't

		if (promoted) {
			// The neighbour structs are zeroed (their buffers are the
			// canonical ones now): a layer still riding keeps drawing
			// the same picture from current_cover, any other neighbour
			// layer goes away now -- settled in this same callback, so
			// no frame ever draws from the moved-out struct.
			lv_obj_t *next = cover_fx_next_art();
			if (cover_next_img) {
				lv_obj_set_hidden(cover_next_img, true);
			}
			if (studio_cover_next) {
				lv_obj_set_hidden(studio_cover_next, true);
			}
			if (next && cover_fx_anim.active && cover_fx_anim.obj2 == next) {
				lv_image_set_src(next, &current_cover.dsc);
				lv_obj_set_hidden(next, false);
			}
		}

		lv_image_set_src(cover_img, &current_cover.dsc);
		lv_obj_set_size(cover_img, current_cover.dsc.header.w, current_cover.dsc.header.h);
		lv_obj_center(cover_img);

		cover_show(true);

		if (new_backdrop.pixels) {
			current_backdrop = new_backdrop;
			current_backdrop.dsc.data = current_backdrop.pixels;

			if (promoted) {
				// As for the sleeve above: a backdrop layer still
				// riding is repointed at the canonical buffer (same
				// picture), any other goes away with the neighbour.
				lv_obj_t *bd = cover_fx_next_backdrop();
				if (bd && cover_fx_anim.active && cover_fx_anim.obj3 == bd) {
					lv_image_set_src(bd, &current_backdrop.dsc);
					lv_obj_set_hidden(bd, false);
				} else {
					backdrop_next_hide();
				}
			}

			// A neighbour backdrop already centred for this track needs no
			// arrival: the canonical surfaces take the same picture under
			// it and the held one goes (the cover swap tidies the layers).
			// A promoted neighbour is that case by construction.
			bool neighbour_centred = reused_centred ||
									 (cover_fx_preview && neighbour_ready && neighbour_active &&
									  strcmp(neighbour_path, cover_shown_path) == 0);
			if (neighbour_centred) {
				lv_obj_set_style_bg_image_src(player_menu, &current_backdrop.dsc, 0);
				backdrop_held_hide();
				cover_free(&held_backdrop);
			} else if (held_backdrop.pixels && player_swipe_gestures() && !metro_layout_now() &&
					   lyrics_progress == 0) {
				// The arrival slide owns the backdrop layers from here:
				// no animation starts yet -- cover_fx_land() below (a
				// committed swipe) or the same slide with no morph (a
				// button/auto step) starts it in this same callback, in
				// one animation with the sleeve. Until it commits, the
				// canonical surfaces keep showing the held backdrop.
				// A drag preview on these layers, if any is still up,
				// ended with this decode: cancelling its ride and
				// discarding the neighbour here, before anything writes
				// the layers again, keeps a single owner.
				cover_fx_anim_cancel();
				cover_fx_epoch++;
				if (cover_fx_preview || neighbour_ready || neighbour_active || neighbour_requested) {
					cover_fx_preview = false;
					cover_fx_preview_land_pending = false;
					neighbour_discard();
				}
				backdrop_fx_active = true;
			} else {
				cover_free(&held_backdrop);
				backdrop_held_hide();
				lv_obj_set_style_bg_image_src(player_menu, &current_backdrop.dsc, 0);
			}
		} else {
			cover_free(&held_backdrop);
			backdrop_held_hide();
			if (!full_backdrop_now()) {
				lv_obj_set_style_bg_image_src(player_menu, NULL, 0);
			}
		}

		// The dark backdrop is up: light chrome, in both themes.
		set_over_cover(true);

		// And the sleeve's own colour, which is what the alternative layout is
		// drawn in: its accent under the method in force, falling back to the
		// colour an album's page is painted in (cover_page_tone) on a grey
		// sleeve. See album_tone_recompute().
		album_tone_recompute();
		cover_highlight_sync(); // the landed sleeve's accent, for the global highlight
		paint_alt_tint();

		// The words' background, ready before they are pulled in.
		lyrics_bg_prepare();

		lv_obj_invalidate(cover_panel);
		lv_obj_invalidate(player_menu);
	}
	if (!has_cover) {
		cover_shown_id = 0; // nothing to compare the next track against
		lyrics_bg_forget(); // no picture, nothing to blur
		cover_highlight_sync();
		cover_free(&held_backdrop); // nothing arrives over it: it goes with the track
		if (!full_backdrop_now()) {
			lv_obj_set_style_bg_image_src(player_menu, NULL, 0);
		}
		backdrop_fx_active = false;
		backdrop_next_hide();
	}
	bar_over_player_update();
	if (lyrics_progress > 0) {
		lyrics_look(true); // Studio's backdrop has arrived, or there is none
	}
	cover_incoming_id = 0;

	// Studio draws both of these itself -- the sleeve smaller and the blurred
	// copy across the whole screen -- so it is told here, where they land,
	// rather than asked on a timer.
	if (layout_studio_now) {
		studio_refresh_cover();
	} else if (layout_alt_now) {
		full_backdrop_refresh();
	}
	if (cover_fx_pending) {
		cover_fx_land(has_cover);
	} else if (backdrop_fx_active && has_cover) {
		if (stepped) {
			// No swipe morph to land: a button or auto-advance step. Its
			// arrival slides in with the sleeve, in the step's direction,
			// in the same single animation.
			cover_fx_slide_in(true, cover_fx_refresh_dir);
		} else {
			// Not a step: a layout crossing (or backdrop rebuild) re-asked
			// for this same track by a direct reload, which never captured
			// a direction. Land in place -- no sleeve slide, no stale dir.
			backdrop_fx_active = false;
			backdrop_commit_canonical();
			backdrop_next_hide();
		}
	}
	if (promoted && !cover_fx_preview_land_pending && !backdrop_fx_active) {
		// No gesture land owns the tidy (a button/auto change, or the
		// land above already swapped): the neighbour layers/buffers are
		// canonical or gone, so put the empty neighbour away now. While
		// a backdrop arrival owns its layer the tidy waits (its own
		// takeover already discarded the neighbour in that case).
		neighbour_discard();
	}
	// No artwork: the placeholder is already showing.

	cover_transition_sync();
	miniplayer_refresh();
}

// Collects whatever the loader has answered, quickly, for as long as anything
// is outstanding; then the timer stops until the next question.
static void cover_poll_cb(lv_timer_t *timer) {
	apply_cover_id_result();
	neighbour_poll();
	apply_cover_result();
	cover_transition_sync();
	if (!cover_request_outstanding && cover_id_state == COVER_ID_IDLE && !neighbour_requested) {
		lv_timer_pause(timer);
	}
}

static void cover_poll_start(void) {
	if (!cover_poll_timer) {
		cover_poll_timer = lv_timer_create(cover_poll_cb, COVER_POLL_MS, NULL);
	}
	lv_timer_resume(cover_poll_timer);
}

// The artwork the player has already decoded for the loaded track, lent to
// anything else that wants to draw it (the screensaver). NULL while a track
// has no cover or its decode is still in flight -- never a stale pointer:
// refresh_cover() zeroes both before the buffers are freed.
const lv_image_dsc_t *player_cover_image(void) { return current_cover.pixels ? &current_cover.dsc : NULL; }

const lv_image_dsc_t *player_backdrop_image(void) {
	if (current_backdrop.pixels) {
		return &current_backdrop.dsc;
	}
	return held_backdrop.pixels ? &held_backdrop.dsc : NULL; // still the one on screen while the next decodes
}

bool player_backdrop_ink(uint32_t *rgb) {
	if (rgb) {
		*rgb = player_ink_rgb;
	}
	return player_ink_active;
}

bool player_backdrop_luminance(float *lum) {
	const cover_image_t *bg =
		current_backdrop.pixels ? &current_backdrop : (held_backdrop.pixels ? &held_backdrop : NULL);
	float y = cover_image_luminance(bg);
	if (y < 0.0f) {
		return false;
	}
	if (lum) {
		*lum = y;
	}
	return true;
}

static void update_repeat_button(void);

// Whether the player was last dressed for Metro (see metro_player_apply()).
static bool metro_was;

// Dresses the player for Metro layout, or undresses it, against whatever the
// theme refresh already repainted. Metro layout: the controls block and the
// cover panel go solid black, any blurred background image comes off both
// (and Studio's full-screen one with it -- Studio is not up in Metro layout,
// see update_layout()), the slider takes its Metro form and the transport
// its MDI glyphs. Leaving Metro layout removes the local properties again so
// the panels follow the theme styles (or Studio's own dressing, restored by
// apply_layout()/the backdrop reload on the way out), the slider its built
// look, and the glyphs and backdrop come back through that reload. The cover
// itself is never touched: in Metro layout it stays exactly where it is, on
// black. Called at init, from player_refresh_theme() and from
// player_layout_set(), after those have put their own colours down, so this
// has the last word on the two panels.
static void metro_player_apply(void) {
	bool metro = metro_layout_now();

	if (metro) {
		// Pure black, no arrival to animate: a held backdrop or a layer in
		// flight would only fight the black panels below.
		if (backdrop_fx_active) {
			backdrop_fx_cancel();
		}
		cover_free(&held_backdrop);
		backdrop_next_hide();
	}

	if (player_menu) {
		if (metro) {
			lv_obj_set_style_bg_color(player_menu, lv_color_black(), 0);
			lv_obj_set_style_bg_opa(player_menu, LV_OPA_COVER, 0);
			lv_obj_set_style_bg_image_src(player_menu, NULL, 0);
			lv_obj_set_style_bg_image_opa(player_menu, LV_OPA_TRANSP, 0);
		} else {
			lv_obj_remove_local_style_prop(player_menu, LV_STYLE_BG_COLOR, 0);
			// Studio and Waveform make both panels transparent so the
			// full-screen blurred background shows through; keep those
			// properties.
			if (!full_backdrop_now()) {
				lv_obj_remove_local_style_prop(player_menu, LV_STYLE_BG_OPA, 0);
				lv_obj_remove_local_style_prop(player_menu, LV_STYLE_BG_IMAGE_OPA, 0);
			}
		}
	}
	if (cover_panel) {
		if (metro) {
			lv_obj_set_style_bg_color(cover_panel, lv_color_black(), 0);
			lv_obj_set_style_bg_opa(cover_panel, LV_OPA_COVER, 0);
			if (studio_bg) {
				lv_image_set_src(studio_bg, NULL);
				lv_obj_set_hidden(studio_bg, true);
			}
		} else {
			lv_obj_set_style_bg_color(cover_panel, theme()->cover_bg, 0);
			if (!full_backdrop_now()) {
				lv_obj_remove_local_style_prop(cover_panel, LV_STYLE_BG_OPA, 0);
			}
		}
	}

	metro_slider_apply();
	alt_backdrop_sync();
	set_over_cover(chrome_over_cover); // the play disc for the mode in force

	// The transport glyphs follow the mode. apply_audiobook_mode() stands
	// still when nothing it knows changed, so it is asked here on every theme
	// refresh and layout switch; its Metro check (audiobook_metro_shown) is
	// what makes the switch itself repaint. apply_playback_status() has no
	// such check and also repaints the play disc's glyph colour.
	device_state_t state;
	device_state_get(&state);
	apply_audiobook_mode(!state.live && audiobook_is_playing(),
						 !state.live && podcastcache_is_episode(state.current_file));
	apply_playback_status(audio_get_status());

	metro_was = metro;
}

// Repaints the bits that are coloured by hand, and rebuilds the blurred
// artwork behind the controls -- it is dimmed towards the page background, so
// it has to be regenerated when that background changes.
static void player_refresh_theme(void) {
	if (!cover_panel)
		return;

	if (studio_box) {
		lv_obj_set_style_bg_color(studio_box, theme()->screen_bg, 0);
	}

	lv_obj_set_style_bg_color(cover_panel, theme()->cover_bg, 0);
	lv_obj_set_style_image_recolor(cover_placeholder_icon, theme()->text_secondary, 0);
	// The backdrop over a loaded cover is always the dark treatment -- same
	// look in both themes; only the no-cover panel follows the theme.
	cover_set_backdrop_light(false);
	lv_obj_set_style_bg_color(progress_slider, chrome_accent(), LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(progress_slider, chrome_accent(), LV_PART_KNOB);
	set_over_cover(chrome_over_cover); // repaints the play disc for the new palette
	update_repeat_button();
	update_speed_button();

	device_state_t state;
	device_state_get(&state);
	// The arrangement follows the layout setting and the source (see
	// update_layout()); a theme switch alone no longer forces anything -- in
	// a Metro theme the saved arrangement stays up, and Metro layout stays
	// black here too. update_layout() is still asked, because the source may
	// have changed under a hidden player since it was last asked.
	update_layout(&state);
	// Only with nothing already out: a decode or an id question in flight
	// lands in the new palette by itself, and re-asking here -- from inside
	// the theme refresh that a landed cover's accent just set off -- would
	// throw the cover this refresh is about to keep back onto the loader.
	// Crossing Metro layout either way additionally reloads the cover once:
	// into it to drop the backdrop that is on screen, out of it to rebuild
	// the backdrop the page is about to want again. player_layout_set() asks
	// update_layout() itself, which reloads on the crossing, and updates
	// metro_was through metro_player_apply(), so this is the safety net for
	// a crossing that reached the refresh without it -- and the outstanding
	// check sees a reload update_layout() has just made.
	bool nothing_out = !cover_request_outstanding && cover_id_state == COVER_ID_IDLE;
	if (nothing_out && metro_layout_now() != metro_was && cover_shown_path[0]) {
		reload_cover(cover_shown_path);
	} else if (nothing_out) {
		refresh_cover(state.current_file);
	}
	metro_player_apply(); // black panels in Metro layout, theme panels out; last word
	if (lyrics_pane) {
		lyrics_look(lyrics_look_on); // the words in the new theme's colours
	}
}

// Refreshes the now-playing info (title + artist) from the current
// device state and resets the per-track length cache. Used both when the user
// picks a file and when playback auto-advances to a new track.
static void refresh_now_playing(void) {
	current_total_length = 0; // unknown until the playback thread reports it

	// The library lists carry an accent mark on the playing track (and on the
	// album and artist it belongs to). This is the one place every track
	// change goes through, so it is where they are told.
	medialist_notify_now_playing();
	browser_notify_now_playing();
	trackmenu_notify_now_playing();

	// Wind the progress display back to the start straight away, so the bar
	// never sits at the previous track's position while the new one loads.
	lv_slider_set_value(progress_slider, 0, LV_ANIM_OFF);
	set_progress_label(0, 0);

	device_state_t state;
	device_state_get(&state);

	apply_live_mode(state.live);
	apply_connecting();
	// Before anything is drawn: which arrangement this source gets decides
	// where the title goes and what colour everything is.
	update_layout(&state);
	// Decided from the path every time, as for books: a flag raised at start
	// would have to be cleared on every route by which the track can change,
	// and the first one forgotten leaves the player dressed as a podcast over
	// a song.
	apply_audiobook_mode(!state.live && audiobook_is_playing(),
						 !state.live && podcastcache_is_episode(state.current_file));

	if (state.live) {
		// The station on top, what it says is on air underneath -- the same
		// two lines as a track, carrying the two things a radio knows.
		scrolltext_set(song_title_label, state.metadata.title);
		scrolltext_set(song_artist_label, state.metadata.artist);
		lyrics_head_sync();
		alt_pills_sync();

		update_fav_button();
		update_format_label(&state);

		// The artwork is the station's own icon, downloaded when it started.
		// An empty path simply leaves the radio placeholder up.
		refresh_cover(state.live_cover);
		miniplayer_refresh();
		return;
	}

	const char *file = state.current_file;
	const char *slash = strrchr(file, '/');
	scrolltext_set(song_title_label, state.metadata.title[0] ? state.metadata.title : (slash ? slash + 1 : file));

	// Whose name goes under the title: see metadata_shown_artist().
	const char *artist = metadata_shown_artist(&state.metadata);
	scrolltext_set(song_artist_label, artist);
	lyrics_head_sync();
	alt_pills_sync();

	update_fav_button();
	update_format_label(&state);
	update_qobuz_badge();

	lyrics_request(&state);

	refresh_cover(file);
	miniplayer_refresh();
}

// The parts of the now-playing display a live stream changes while it runs:
// the station name (the stream's own name arrives with the connection), what
// is on air (an ICY title, every few minutes), the bitrate, and the artwork
// once the icon has been downloaded. Deliberately not a full
// refresh_now_playing(): that throws the decoded cover away and asks for it
// again, which for a station whose icon has not changed is work for nothing.
static void refresh_live_texts(const device_state_t *state) {
	scrolltext_set(song_title_label, state->metadata.title);
	scrolltext_set(song_artist_label, state->metadata.artist);
	lyrics_head_sync();
	alt_pills_sync();
	update_fav_button();
	update_format_label(state);

	if (strcmp(cover_shown_path, state->live_cover) != 0) {
		refresh_cover(state->live_cover);
	}
}

// The mirror of the Qobuz favourites has arrived, so the star may need to
// change face. It comes from the qobuzsync worker, hence the bounce onto the
// UI thread.
static void update_fav_button(void);

static void fav_refresh_async(void *user) {
	(void)user;
	update_fav_button();
}

static void qobuz_favorites_changed(void) { gui_post(fav_refresh_async, NULL); }
static void tidal_favorites_changed(void) { gui_post(fav_refresh_async, NULL); }
static void ytm_favorites_changed(void) { gui_post(fav_refresh_async, NULL); }

// The Qobuz id of the loaded track, 0 when what is playing does not come from
// Qobuz. This is the question that splits the star and "add to playlist" in
// two: a user's own file is written to the local database, a Qobuz track to
// the account.
static long current_qobuz_track(void) {
	device_state_t state;
	device_state_get(&state);
	return state.current_file[0] ? qobuzcache_track_id(state.current_file) : 0;
}

// The podcast the playing episode belongs to, plus what following it needs:
// title, author and cover. All from the sidecar written when the episode was
// downloaded -- no network, which listening to an already cached episode may
// well not have.
static bool podcast_current_feed(long long *id_out, podcast_feed_t *feed_out) {
	device_state_t state;
	device_state_get(&state);
	if (state.live || !state.current_file[0]) {
		return false;
	}
	long long id = 0;
	if (!podcastcache_feed_id(state.current_file, &id) || id <= 0) {
		return false;
	}
	if (id_out) {
		*id_out = id;
	}
	if (feed_out) {
		memset(feed_out, 0, sizeof(*feed_out));
		feed_out->id = id;
		// The podcast name is also the episode's album tag: see
		// podcastcache_write_sidecars(), which writes it to both places on
		// purpose.
		snprintf(feed_out->title, sizeof(feed_out->title), "%.*s", (int)sizeof(feed_out->title) - 1,
				 state.metadata.album);
		podcastcache_tag(state.current_file, "feed_author", feed_out->author, sizeof(feed_out->author));
		podcastcache_tag(state.current_file, "feed_image", feed_out->image, sizeof(feed_out->image));
	}
	return true;
}

static bool current_podcast_episode(void) {
	device_state_t state;
	device_state_get(&state);
	return state.current_file[0] && podcastcache_is_episode(state.current_file);
}

// The playing episode's podcast, for callers outside the player (the control
// centre): the same lookup the player uses for its own star, exposed so both
// stars say the same thing.
bool player_current_podcast_feed(long long *id_out, podcast_feed_t *feed_out) {
	return podcast_current_feed(id_out, feed_out);
}

// The same for Tidal. Two separate questions rather than one returning "which
// service": the two caches live in different directories, so a path can answer
// yes to at most one, which makes it impossible by construction for the player
// to believe a track comes from both.
static long current_tidal_track(void) {
	device_state_t state;
	device_state_get(&state);
	return state.current_file[0] ? tidalcache_track_id(state.current_file) : 0;
}

// The same for YouTube Music, whose cache directory is its own as well.
static long current_ytm_track(void) {
	device_state_t state;
	device_state_get(&state);
	return state.current_file[0] ? ytmcache_track_id(state.current_file) : 0;
}

// The Qobuz mark, top right, when what is playing comes from there. Same place
// and same purpose as the live badge for radio: say where the music comes from
// without taking space from anything else.
//
// The question is the star's own -- is the file in the Qobuz cache? -- so
// there is no extra state to keep in step.
static void update_qobuz_badge(void) {
	// The marks share one corner and can never appear together: a track comes
	// from one service only. So which one shows is decided here, rather than
	// leaving each badge to hide itself -- which is how they would eventually
	// have overlapped.
	bool from_qobuz = !live_mode && current_qobuz_track() != 0;
	bool from_tidal = !live_mode && !from_qobuz && current_tidal_track() != 0;
	bool from_ytm = !live_mode && !from_qobuz && !from_tidal && current_ytm_track() != 0;
	bool from_podcast = !live_mode && !from_qobuz && !from_tidal && !from_ytm && current_podcast_episode();

	if (qobuz_badge) {
		if (from_qobuz) {
			lv_obj_set_hidden(qobuz_badge, false);
			lv_obj_move_foreground(qobuz_badge);
		} else {
			lv_obj_set_hidden(qobuz_badge, true);
		}
	}
	if (tidal_badge) {
		if (from_tidal) {
			lv_obj_set_hidden(tidal_badge, false);
			lv_obj_move_foreground(tidal_badge);
		} else {
			lv_obj_set_hidden(tidal_badge, true);
		}
	}
	if (ytm_badge) {
		if (from_ytm) {
			lv_obj_set_hidden(ytm_badge, false);
			lv_obj_move_foreground(ytm_badge);
		} else {
			lv_obj_set_hidden(ytm_badge, true);
		}
	}
	if (podcast_badge) {
		if (from_podcast) {
			lv_obj_set_hidden(podcast_badge, false);
			lv_obj_move_foreground(podcast_badge);
		} else {
			lv_obj_set_hidden(podcast_badge, true);
		}
	}
}

// Repaints the star from the database: filled yellow when the loaded track
// is a favourite, quiet outline otherwise.
static void update_fav_button(void) {
	if (!fav_btn_icon) {
		return;
	}

	// A station is starred in the radio favourites, not the music library:
	// there is no file to put in the database, and the list the star feeds is
	// the one on the Radio page.
	radio_station_t station;
	bool starred = false;
	long qobuz_id = 0;
	long tidal_id = 0;
	long ytm_id = 0;
	long long feed_id = 0;
	if (radio_current_station(&station)) {
		starred = radio_fav_contains(station.uuid);
	} else if (podcast_current_feed(&feed_id, NULL)) {
		// On a podcast the star does not mark a liked track: it follows the
		// podcast, so it turns up in the followed list without searching. The
		// list is on the card, so the answer is immediate and nothing has to
		// be asked of the network.
		starred = podcastsubs_is_followed(feed_id);
	} else if ((qobuz_id = current_qobuz_track()) > 0) {
		// A Qobuz track: the star reports what is on the account, not what is
		// in the local database. Until the mirror arrives it is drawn empty
		// and asked for -- one request per session, not one per song.
		starred = qobuzsync_is_favorite(qobuz_id);
		qobuzsync_favorites_refresh(qobuz_favorites_changed);
	} else if ((tidal_id = current_tidal_track()) > 0) {
		starred = tidalsync_is_favorite(tidal_id);
		tidalsync_favorites_refresh(tidal_favorites_changed);
	} else if ((ytm_id = current_ytm_track()) > 0) {
		starred = ytmsync_is_favorite(ytm_id);
		if (ytm_logged_in()) {
			ytmsync_favorites_refresh(ytm_favorites_changed);
		}
	} else {
		// device_state, not audio_get_current_file(): the star is drawn from
		// one source and toggled from another, and when the two disagreed the
		// star never filled in -- the tap wrote the right track to the
		// database while the drawing looked up a different one.
		device_state_t state;
		device_state_get(&state);
		starred = state.current_file[0] && library_fav_contains(state.current_file);
	}

	// The star's colour is decided here and nowhere else. This function runs
	// last on every track change, so anything that tints the star elsewhere is
	// overwritten.
	//
	// An empty star is drawn in the disc's own ink so that it reads on it; a
	// filled one keeps the yellow, which is the same on every page of the
	// player and is what says "favourite" rather than "here is the album's
	// colour again".
	if (starred) {
		lv_image_set_src(fav_btn_icon, metro_layout_now() ? &icon_metro_star_filled : &icon_star_filled);
		lv_obj_set_style_image_recolor(fav_btn_icon, lv_color_make(246, 211, 45), 0); // Adwaita yellow
	} else {
		lv_image_set_src(fav_btn_icon, metro_layout_now() ? &icon_metro_star : &icon_star);
		lv_color_t outline = layout_alt_now ? alt_ink()
								: player_ink_active ? player_ink
													: lv_color_make(150, 150, 150);
		lv_obj_set_style_image_recolor(fav_btn_icon, outline, 0);
	}
	lv_obj_set_style_image_recolor_opa(fav_btn_icon, LV_OPA_COVER, 0);
}

// The outcome of a Qobuz star, from the qobuzsync worker. Success says
// nothing -- the filled star already did; failure has to be said, because the
// star had filled in optimistically and is about to empty again.
static char fav_error[192];

static void fav_error_async(void *user) {
	(void)user;
	if (fav_error[0]) {
		gui_notify_popup(fav_error);
	}
	update_fav_button();
}

static void qobuz_fav_done(bool ok, const char *error, void *user) {
	(void)user;
	snprintf(fav_error, sizeof(fav_error), "%s", ok ? "" : (error && error[0] ? error : tr("qobuz_favourites_failed")));
	gui_post(fav_error_async, NULL);
}

static void tidal_fav_done(bool ok, const char *error, void *user) {
	(void)user;
	snprintf(fav_error, sizeof(fav_error), "%s", ok ? "" : (error && error[0] ? error : tr("tidal_favourites_failed")));
	gui_post(fav_error_async, NULL);
}

static void ytm_fav_done(bool ok, const char *error, void *user) {
	(void)user;
	snprintf(fav_error, sizeof(fav_error), "%s", ok ? "" : (error && error[0] ? error : tr("ytm_favourites_failed")));
	gui_post(fav_error_async, NULL);
}

static void fav_btn_event_cb(lv_event_t *e) {
	(void)e;

	radio_station_t station;
	if (radio_current_station(&station)) {
		if (radio_fav_contains(station.uuid)) {
			radio_fav_remove(station.uuid);
		} else {
			radio_fav_add(&station);
		}
		update_fav_button();
		return;
	}

	// A podcast: the star follows or unfollows it. Written to the card at
	// once, so switching the player off a moment later does not lose it.
	long long feed_id = 0;
	podcast_feed_t feed;
	if (podcast_current_feed(&feed_id, &feed)) {
		if (podcastsubs_is_followed(feed_id)) {
			podcastsubs_unfollow(feed_id);
		} else {
			podcastsubs_follow(&feed);
		}
		update_fav_button();
		return;
	}

	device_state_t state;
	device_state_get(&state);
	if (!state.current_file[0]) {
		return;
	}

	// A Qobuz track goes into the account's favourites. Saving it in the local
	// database would mean keeping the path of a cache file that will be gone
	// twenty tracks from now, and invisible from any other device.
	long qobuz_id = qobuzcache_track_id(state.current_file);
	if (qobuz_id > 0) {
		bool want = !qobuzsync_is_favorite(qobuz_id);
		qobuzsync_favorite_toggle(qobuz_id, want, qobuz_fav_done, NULL);
		update_fav_button(); // the mirror has already flipped: shows at once
		return;
	}

	long tidal_id = tidalcache_track_id(state.current_file);
	if (tidal_id > 0) {
		bool want = !tidalsync_is_favorite(tidal_id);
		tidalsync_favorite_toggle(tidal_id, want, tidal_fav_done, NULL);
		update_fav_button();
		return;
	}

	long ytm_id = ytmcache_track_id(state.current_file);
	if (ytm_id > 0) {
		if (!ytm_logged_in()) {
			snprintf(fav_error, sizeof(fav_error), "%s", tr("ytm_not_signed_in"));
			gui_post(fav_error_async, NULL);
			return;
		}
		bool want = !ytmsync_is_favorite(ytm_id);
		ytmsync_favorite_toggle(ytm_id, want, ytm_fav_done, NULL);
		update_fav_button();
		return;
	}

	const char *title = state.metadata.title[0] ? state.metadata.title : strrchr(state.current_file, '/') + 1;
	// No notification popup: the star filling in is the whole feedback.
	library_fav_toggle(state.current_file, title, state.metadata.artist);
	update_fav_button();
}

// The format line, the way the stock player writes it: "16/44.1 FLAC".
static void update_format_label(const device_state_t *state) {
	// The mark beside it in Studio, which is the same question asked of the
	// stream rather than of the library. Here because this is where the format
	// line is worked out, and the two say one thing between them.
	if (layout_studio_now && studio_quality_icon) {
		const lv_image_dsc_t *mark = studio_quality_mark(state);
		if (mark) {
			lv_image_set_src(studio_quality_icon, mark);
			lv_obj_set_hidden(studio_quality_icon, false);
		} else {
			lv_obj_set_hidden(studio_quality_icon, true);
		}
	}

	if (!format_label) {
		return;
	}

	if (state->live) {
		// A lossy station is quoted by its bitrate, a lossless one by depth and
		// rate like a track from the card ("16/44.1 FLAC"). The codec is the
		// decoder's, not the directory's claim. Nothing at all until the first
		// frame has been decoded.
		radio_now_t now;
		radio_get_now(&now);
		if (now.bits > 0 && now.sample_rate > 0 && now.codec[0]) {
			lv_label_set_text_fmt(format_label, "%d/%g %s", now.bits, now.sample_rate / 1000.0, now.codec);
		} else if (now.bitrate > 0) {
			lv_label_set_text_fmt(format_label, "%d kbps %s", now.bitrate, now.codec[0] ? now.codec : "MP3");
		} else if (now.codec[0]) {
			lv_label_set_text(format_label, now.codec);
		} else {
			lv_label_set_text(format_label, "");
		}
		return;
	}

	if (state->stream_sample_rate <= 0 || !state->current_file[0]) {
		lv_label_set_text(format_label, "");
		return;
	}

	// Nothing on a podcast. "16/44.1 MP3" is true and useless: an episode is
	// not chosen for its audio quality, there is no better version to buy, and
	// the number takes the line under the title without saying anything worth
	// knowing.
	if (podcastcache_is_episode(state->current_file)) {
		lv_label_set_text(format_label, "");
		return;
	}

	const char *dot = strrchr(state->current_file, '.');
	char kind[8] = "";
	if (dot) {
		size_t k = 0;
		for (const char *c = dot + 1; *c && k < sizeof(kind) - 1; c++) {
			kind[k++] = (char)((*c >= 'a' && *c <= 'z') ? *c - 32 : *c);
		}
		kind[k] = '\0';
	}

	// A DSD track says what it is rather than what carries it: "24/176.4 DSF"
	// is true of a DSD64 file and of a DSD256 one, and tells the listener
	// nothing. How it gets there is not said: DoP is the only way it does.
	int dsd = audio_get_dsd_multiple();
	if (dsd > 0) {
		lv_label_set_text_fmt(format_label, "DSD%d", dsd);
		return;
	}

	// The codec name comes from the decoder, not the extension: an .m4a holds
	// either AAC or ALAC, and those read as two different things under a
	// cover. When the decoder has no name to give -- the libsndfile formats --
	// the extension still serves.
	char codec[16] = "";
	audio_get_stream_codec(codec, sizeof(codec));
	const char *name = codec[0] ? codec : kind;

	// A lossy format has no bit depth of its own: "16/44.1 MP3" describes the
	// PCM leaving the decoder, not the file, and is equally true of a 96 kbps
	// MP3 and a 320 kbps one. What an MP3, an AAC or an Opus is -- exactly as
	// for a radio station -- is its bitrate.
	if (audio_stream_is_lossy()) {
		// The nominal figure first, the one written in the file. It is the
		// only one showable on a Qobuz or Tidal track: the cache file is still
		// growing while it plays, so the bytes-over-seconds average climbed on
		// screen until the download finished and it settled.
		int kbps = audio_get_stream_bitrate_kbps();

		// When the file does not declare one (a variable-bitrate MP3, a silent
		// AAC) the real average stands in -- but only once the download has
		// finished, for the reason just given.
		struct stat st;
		if (kbps <= 0 && !qobuzcache_owns(state->current_file) && !tidalcache_owns(state->current_file) &&
			!ytmcache_owns(state->current_file) && state->progress_total_secs > 0.5 &&
			stat(state->current_file, &st) == 0 && st.st_size > 0) {
			kbps = (int)((double)st.st_size * 8.0 / state->progress_total_secs / 1000.0 + 0.5);
		}

		if (kbps > 0) {
			lv_label_set_text_fmt(format_label, "%d kbps %s", kbps, name);
			return;
		}
		// Neither one: the format name alone beats quoting a bit depth the
		// file does not have.
		lv_label_set_text(format_label, name);
		return;
	}

	int bits = audio_get_stream_bits();
	lv_label_set_text_fmt(format_label, "%d/%g %s", bits > 0 ? bits : 16, state->stream_sample_rate / 1000.0, name);
}

// The speed setting of what is playing: an episode has its own, apart from the
// books'.
static bool speed_is_podcast(void) { return podcast_mode && !audiobook_mode; }

static int speed_current_permille(void) {
	return speed_is_podcast() ? podcast_speed_permille() : audiobook_speed_permille();
}

// The gauge wears the accent colour whenever the book or episode is not at
// normal speed, the way the repeat glyph it stands in for marks a mode that is
// on.
static void update_speed_button(void) {
	if (!speed_btn_icon) {
		return;
	}
	bool normal = speed_current_permille() == AUDIOBOOK_SPEED_NORMAL;
	lv_image_set_src(speed_btn_icon, metro_layout_now() ? &icon_metro_play_speed : &icon_play_speed);
	lv_color_t inactive = player_ink_active ? player_ink : lv_color_make(100, 100, 100);
	lv_obj_set_style_image_recolor(speed_btn_icon, normal ? inactive : chrome_accent(), 0);
	lv_obj_set_style_image_recolor_opa(speed_btn_icon, LV_OPA_COVER, 0);
}

static void speed_pick(void *user) {
	int permille = (int)(intptr_t)user;
	if (speed_is_podcast()) {
		podcast_set_speed_permille(permille);
		permille = podcast_speed_permille();
	} else {
		audiobook_set_speed_permille(permille);
		permille = audiobook_speed_permille();
	}
	// Straight through to the playback thread: it picks the factor up on the
	// next block, so the change is heard within a period rather than at the
	// next track.
	audio_set_speed((double)permille / 1000.0);
	update_speed_button();
}

static void speed_btn_event_cb(lv_event_t *e) {
	static const int CHOICES[] = {500, 750, 1000, 1250, 1500, 1750, 2000};
	static const char *const LABELS[] = {"0.5x", "0.75x", "1.0x", "1.25x", "1.5x", "1.75x", "2.0x"};
	enum { CHOICE_COUNT = sizeof(CHOICES) / sizeof(CHOICES[0]) };

	// Zeroed, not just filled field by field: popover_item_t also has
	// `checked`, and stack garbage in it puts a tick on a random entry -- along
	// with the different row layout a tick brings.
	//
	// The tick belongs here for the same reason it does in the Qobuz quality
	// menu: this is a choice between alternatives, not a list of actions, so
	// the current one has to be visible.
	popover_item_t items[CHOICE_COUNT] = {0};
	int current = speed_current_permille();
	for (int i = 0; i < CHOICE_COUNT; i++) {
		items[i].label = LABELS[i];
		items[i].action = speed_pick;
		items[i].user = (void *)(intptr_t)CHOICES[i];
		items[i].checked = CHOICES[i] == current;
	}
	popover_show(lv_event_get_current_target(e), items, CHOICE_COUNT);
}

// Updates the repeat-mode button's icon and colour to reflect the active mode.
// The icons are the white ARGB bitmaps generated from assets/icons/*.svg;
// recolouring them is what marks the mode as active or not.
static void update_repeat_button(void) {
	// The active mode wears the accent colour of the moment, read each time
	// rather than frozen, so it follows a change of accent.
	lv_color_t active = chrome_accent();
	lv_color_t inactive = player_ink_active ? player_ink : lv_color_make(100, 100, 100);

	const lv_image_dsc_t *icon;
	lv_color_t color;

	// Metro layout draws the same modes with its own glyphs (repeat-once for
	// repeat one, shuffle-variant for shuffle-repeat); the colour logic is
	// shared.
	bool metro = metro_layout_now();
	switch (playlist_get_mode()) {
	case PLAYBACK_MODE_REPEAT_ONE:
		icon = metro ? &icon_metro_repeat_once : &icon_repeat_one;
		color = active;
		break;
	case PLAYBACK_MODE_REPEAT_ALL:
		icon = metro ? &icon_metro_repeat : &icon_repeat_all;
		color = active;
		break;
	case PLAYBACK_MODE_SHUFFLE:
		icon = metro ? &icon_metro_shuffle : &icon_shuffle;
		color = active;
		break;
	case PLAYBACK_MODE_SHUFFLE_REPEAT:
		icon = metro ? &icon_metro_shuffle_variant : &icon_shuffle_repeat;
		color = active;
		break;
	case PLAYBACK_MODE_NORMAL:
	default:
		icon = metro ? &icon_metro_repeat_off : &icon_repeat_off;
		color = inactive;
		break;
	}

	lv_image_set_src(repeat_btn_icon, icon);
	lv_obj_set_style_image_recolor(repeat_btn_icon, color, 0);
	lv_obj_set_style_image_recolor_opa(repeat_btn_icon, LV_OPA_COVER, 0);
}

// Called when the current track finished on its own: advances the folder queue
// per the active playback mode. If a next track starts, refresh the UI to it;
// otherwise playback simply stays stopped (end of folder in normal mode).
static void handle_track_finished(void) {
	// What is playing came from DLNA: the queue belongs to the phone, not to
	// the player. Tell it the track finished and wait for the next URL,
	// instead of drawing from a local queue one entry long.
	if (dlna_owns_playback()) {
		dlna_notify_finished();
		return;
	}

	// "Stop at the end of the episode": the queue is left exactly where it is,
	// which is what the player already does when a queue simply runs out. Asked
	// here and not at a boundary inside the file, because for a podcast the end
	// of the episode IS the end of the track -- there is no chapter to watch
	// for, which is what makes this the cheaper half of the audiobook's version.
	char path[512];
	audio_get_current_file(path, sizeof(path));
	if (podcast_stop_at_episode_end() && podcastcache_is_episode(path)) {
		fprintf(stderr, "player: end of the episode; not starting the next\n");
		refresh_now_playing();
		return;
	}

	if (device_state_advance_auto(NULL, 0)) {
		refresh_now_playing();
	} else {
		// The queue ran out: the track it ended on went into the history.
		trackmenu_notify_now_playing();
	}
}

// A track ended on its own: the next one is started now rather than at the
// next poll, while the PCM held for gapless still has its queue to play.
static void track_end_async(void *user) {
	(void)user;
	if (device_state_take_completion()) {
		handle_track_finished();
	}
}

// Playback thread.
static void track_end_hook(void) { gui_post(track_end_async, NULL); }

// Reads the current device state and reconciles the UI against it. This is the
// single point that keeps the play/pause button and the progress bar from
// going stale once a track finishes on its own.
static void update_progress(void) {
	// Auto-advance or loop the folder when the track has played through.
	if (device_state_take_completion()) {
		handle_track_finished();
	}

	device_state_t state;
	device_state_get(&state);

	// The live source moves under the player: the station's own name comes
	// with the connection, the on-air title arrives later and keeps changing,
	// the artwork lands when its download finishes -- and the whole thing
	// ends by itself when a station drops for good. None of that goes through
	// a track change, so it is followed here.
	{
		static bool was_live;
		static unsigned last_serial;
		unsigned serial = radio_now_serial();

		if (state.live != was_live) {
			was_live = state.live;
			last_serial = serial;
			// In or out of live: the whole display changes hands.
			refresh_now_playing();
			device_state_get(&state);
		} else if (state.live && serial != last_serial) {
			last_serial = serial;
			refresh_live_texts(&state);
		}
	}

	// Asked on every poll and not only at a track change, for the routes that
	// are not one: a phone claiming the output over AirPlay does not change the
	// track -- it takes the DAC away under the one that is loaded -- and the
	// answer here has to follow it. Two string compares and a struct copy,
	// twice a second.
	update_layout(&state);
	// Likewise the transport: radio.txt can be reloaded under a station, which
	// decides whether previous and next are there for it.
	apply_live_mode(state.live);
	apply_connecting();

	// The bar itself is set by set_progress_label() below, which knows
	// whether it stands for the file or for the chapter.
	if (state.progress_total_secs > 0) {
		current_total_length = state.progress_total_secs;
	}

	// The truth the smoothing works from, and the moment it was true. Taken
	// here and not in the smoothing itself, so the two can never drift: every
	// poll puts the interpolation back on the playback thread's own figure.
	progress_anchor_secs = state.progress_current_secs;
	progress_anchor_tick = lv_tick_get();
	progress_running = state.status == AUDIO_STATUS_PLAYING && state.progress_total_secs > 0;
	smooth_timer_sync();

	set_progress_label(state.progress_current_secs, current_total_length);
	wave_refresh(cover_shown_path, state.progress_current_secs);
	if (state.status == AUDIO_STATUS_PLAYING && !state.live) {
		device_state_read_ahead(state.progress_current_secs, state.progress_total_secs);
	}
	lyrics_request(&state);
	lyrics_follow(state.progress_current_secs);
	apply_playback_status(state.status);
	// Asked every poll rather than only on a track change: the answer comes
	// from the audiobook index, which a scan finishing can change under a
	// track that is already playing. Both answers come from the path every
	// time -- a flag raised at start would have to be cleared on every route
	// by which the track can change, and the first one forgotten leaves the
	// player dressed as a podcast over a song.
	apply_audiobook_mode(!state.live && audiobook_is_playing(),
						 !state.live && podcastcache_is_episode(state.current_file));
	update_format_label(&state); // the rate/bits settle shortly after the start

	// The status LED follows playback promptly from here (the battery poll
	// only comes round once a minute). Only writes when the colour changes.
	// A podcast lights purple instead of the sample-rate colour.
	led_update_playback(state.status == AUDIO_STATUS_PLAYING, state.stream_sample_rate,
						!state.live && podcastcache_is_episode(state.current_file),
						!state.live && audio_get_dsd_multiple() > 0);

	// Where the book got to. Not the same thing as "remember track" below and
	// not subject to its switch: that setting is about which track comes back
	// on the next boot, while this is the whole point of a book -- it is
	// remembered per book, it survives listening to something else in between,
	// and turning it off would make the feature meaningless. Throttled inside
	// audiobook_note_position(); forced whenever playback stops or pauses, so
	// a shutdown loses at most a few seconds.
	if (!state.live && audiobook_mode) {
		bool stopped_itself = audiobook_auto_stop(&state);

		static audio_status_t book_last_status = AUDIO_STATUS_STOPPED;
		bool changed = state.status != book_last_status;
		book_last_status = state.status;
		// Not when it has just stopped itself: that path already wrote the
		// position it stopped at, and this snapshot is from before the seek.
		if (!stopped_itself) {
			audiobook_note_position(state.progress_current_secs, state.progress_total_secs,
									changed || state.status != AUDIO_STATUS_PLAYING);
		}
	}

	// Where a podcast episode got to, kept per episode in the same spirit:
	// throttled inside podcaststate_note(), forced when the playback state
	// changes.
	if (!state.live && podcastcache_is_episode(state.current_file)) {
		static audio_status_t episode_last_status = AUDIO_STATUS_STOPPED;
		bool episode_changed = state.status != episode_last_status;
		episode_last_status = state.status;
		podcaststate_note(state.current_file, state.progress_current_secs, state.progress_total_secs,
						  episode_changed);
	}

	// "Remember track". The decision, and the writing, live in device_state.c:
	// the power menu and the automatic shutdown have to do the same thing on
	// their way out, and neither of them comes through here.
	device_state_remember_note();
}

static void play_btn_event_cb(lv_event_t *e) {
	(void)e;

	// A live stream has no position to come back to, so this is a stop, not a
	// pause: the connection goes, the station stays on screen, and pressing
	// play again reconnects to it. Not while it is still connecting.
	if (radio_is_active()) {
		if (radio_is_connecting()) {
			return;
		}
		if (radio_is_playing()) {
			radio_stop();
		} else {
			radio_resume();
		}
		player_refresh_now_playing();
		return;
	}

	audio_status_t new_status = device_state_toggle_play_pause();
	apply_playback_status(new_status); // optimistic UI update; next poll reconciles against the real status
}

// What the on-screen prev/next buttons do. On a book or a podcast they are
// jumps of seconds; on a track they are previous/next, Spotify style -- within
// the first few seconds of a track prev moves to the previous one, later it
// restarts the current one. Public so the control centre can do exactly this:
// the same buttons cannot mean two different things in the two places. (The
// physical side keys stay episode changes on a podcast: see
// player_key_prev/next.)
// Previous and next on a stream. True when the press was the stream's: it
// changed station along the list the station came from, or there was nowhere
// to go, or the station is still connecting (see apply_connecting()), and it
// did nothing. False when no station is loaded and the press is the queue's.
static bool live_step(int step) {
	if (!radio_is_active()) {
		return false;
	}
	if (radio_is_connecting()) {
		return true;
	}
	if (radio_step(step)) {
		refresh_now_playing();
	}
	return true;
}

void player_screen_prev(void) {
	cover_fx_step_dir = -1;
	if (live_step(-1)) {
		cover_fx_step_dir = 1; // connecting/stuck: no refresh consumed the -1; clear it
		return;
	}
	cover_fx_step_dir = 1; // a live step consumed it; the steps below set their own

	device_state_t state;
	device_state_get(&state);

	// On a book these two are not "previous chapter" and "next chapter": they
	// are ten seconds back and ten seconds on, which is what somebody who
	// missed a sentence reaches for. Chapters have their own list.
	if (audiobook_mode || podcast_mode) {
		int back = podcast_mode && !audiobook_mode ? podcast_skip_back() : audiobook_skip_back();
		audiobook_seek_by(-(double)back, &state);
		update_progress();
		return;
	}

	// Past the first three seconds, prev restarts the track instead of leaving
	// it: the same rule every player follows, so a double press is what goes
	// back.
	if (state.progress_current_secs > 3.0) {
		device_state_seek(0); // far enough in -> restart current track
	} else if (device_state_prev(NULL, 0)) {
		cover_fx_step_dir = -1;
		refresh_now_playing(); // near the start -> go to previous track
	} else {
		device_state_seek(0); // no queue -> just restart
	}

	update_progress();
}

void player_screen_next(void) {
	cover_fx_step_dir = 1;
	if (live_step(1)) {
		return;
	}

	if (audiobook_mode || podcast_mode) {
		device_state_t state;
		device_state_get(&state);
		int fwd = podcast_mode && !audiobook_mode ? podcast_skip_forward() : audiobook_skip_forward();
		audiobook_seek_by((double)fwd, &state);
		update_progress();
		return;
	}

	if (device_state_next(NULL, 0)) {
		refresh_now_playing();
	}
	update_progress();
}

static void prev_btn_event_cb(lv_event_t *e) {
	(void)e;
	player_screen_prev();
}

static void next_btn_event_cb(lv_event_t *e) {
	(void)e;
	player_screen_next();
}

// --- hardware transport keys ---
//
// They do exactly what the on-screen buttons do, whichever page is showing:
// the player does not have to be open for the keys on the side of the device
// to work.

void player_key_play_pause(void) {
	apply_playback_status(device_state_toggle_play_pause());
}

void player_key_next(void) {
	if (live_step(1)) {
		return;
	}

	// On a track coming from DLNA, "next" is a question for the phone: the
	// queue is its own.
	if (dlna_owns_playback()) {
		dlna_request_next();
		return;
	}

	// The side keys stay previous/next track on a podcast, deliberately. A
	// book is a single file, so "next track" means nothing there and the keys
	// become jumps. A podcast sits in a real queue of episodes: if the side
	// keys also jumped thirty seconds, there would be no way to reach the next
	// episode without opening the queue. This way both exist -- jumps on
	// screen, episode change under the finger.
	if (audiobook_mode) {
		device_state_t state;
		device_state_get(&state);
		audiobook_seek_by((double)audiobook_skip_forward(), &state);
		update_progress();
		return;
	}

	if (device_state_next(NULL, 0)) {
		refresh_now_playing();
	}
	update_progress();
}

void player_key_prev(void) {
	if (live_step(-1)) {
		return;
	}

	device_state_t state;
	device_state_get(&state);

	if (dlna_owns_playback()) {
		// As elsewhere: within the first few seconds go back to the start,
		// later ask for the previous track -- only here the phone is asked.
		if (state.progress_current_secs > 3.0) {
			device_state_seek(0);
		} else {
			dlna_request_prev();
		}
		return;
	}

	if (audiobook_mode) {
		audiobook_seek_by(-(double)audiobook_skip_back(), &state);
		update_progress();
		return;
	}

	if (state.progress_current_secs > 3.0) {
		device_state_seek(0);
	} else if (device_state_prev(NULL, 0)) {
		refresh_now_playing();
	} else {
		device_state_seek(0);
	}
	update_progress();
}

// The book's menu. A book with no chapters still lists them, and says so when
// asked: a plainer answer than an entry that comes and goes between books.
static void book_chapters_action(void *user) {
	(void)user;
	if (audiobook_has_chapters) {
		chapters_open();
	} else {
		gui_notify_popup("player_this_audiobook_has_no_chapters_2");
	}
}

static void book_add_bookmark_action(void *user) {
	(void)user;
	audiobookextras_add_bookmark();
}

static void book_bookmarks_action(void *user) {
	(void)user;
	audiobookextras_open_current_bookmarks();
}

static void book_summary_action(void *user) {
	(void)user;
	audiobookextras_open_current_summary();
}

// The overflow button: the book's menu on a book, the episode queue on a
// podcast, the track menu on anything else.
static void more_btn_event_cb(lv_event_t *e) {
	cover_tap_cancel();
	if (audiobook_mode) {
		static const popover_item_t BOOK_ITEMS[] = {
			{"chapters", book_chapters_action, NULL},
			{"audiobook_add_bookmark", book_add_bookmark_action, NULL},
			{"bookmarks", book_bookmarks_action, NULL},
			{"audiobook_summary", book_summary_action, NULL},
		};
		popover_show(lv_event_get_current_target(e), BOOK_ITEMS, (int)(sizeof(BOOK_ITEMS) / sizeof(BOOK_ITEMS[0])));
		return;
	}
	// A podcast has no chapters: it has episodes, and the episodes are already
	// the queue. The button goes straight there.
	if (podcast_mode) {
		trackmenu_open_queue();
		return;
	}
	trackmenu_open(lv_event_get_current_target(e));
}

// Steps to the next playback mode: normal, loop the queue, loop the track,
// shuffle once through, shuffle round and round.
static void repeat_btn_event_cb(lv_event_t *e) {
	(void)e;
	playlist_cycle_mode();
	update_repeat_button();
}

static void progress_slider_event_cb(lv_event_t *e) {
	lv_event_code_t code = lv_event_get_code(e);

	if (code == LV_EVENT_PRESSED) {
		lv_timer_pause(progress_slider_timer); // the poll must not fight the finger
		if (smooth_timer) {
			lv_timer_pause(smooth_timer); // nor the smoothing, which would drag it back
		}
	}

	if (code == LV_EVENT_RELEASED) {
		lv_timer_resume(progress_slider_timer);

		int value = lv_slider_get_value(progress_slider);

		double seconds = view_seconds(value);

		device_state_seek(seconds);

		lv_timer_resume(progress_slider_timer);
	}

	if (code == LV_EVENT_VALUE_CHANGED) {
		// While dragging, the left clock previews where the knob would land.
		int value = lv_slider_get_value(progress_slider);

		double seconds = view_seconds(value);

		formatDoubleSeconds(seconds - view_start, progress_label_text, sizeof(progress_label_text));
		lv_label_set_text(elapsed_label, progress_label_text);

		// And so does the waveform, when that is what is being dragged. The
		// poll is paused for the duration of the press, so without this the
		// bars would stand still under the finger and only jump at the release.
		wave_preview(seconds);
	}
}

// The poll: collects finished artwork and reconciles the UI with playback.
// Carries the bar and the shape of the track forward between polls.
//
// Draws nothing unless the picture would change: the slider is told a value
// only when its own scale says a different one, and the waveform only when the
// playhead has crossed into another pixel. Both are compared against what was
// last drawn rather than against what was last computed, so a tick that changes
// nothing costs nothing.
static void smooth_timer_cb(lv_timer_t *timer) {
	(void)timer;
	if (!progress_running || view_length <= 0.1) {
		return;
	}
	// Nothing is drawn for a screen nobody is looking at, or for a page that is
	// not the one on show. Drawing a dark panel is work this device cannot
	// spare and has paid for before.
	if (!sheet_open || !power_screen_is_on()) {
		return;
	}

	double seconds = progress_anchor_secs + (double)lv_tick_elaps(progress_anchor_tick) / 1000.0;
	if (seconds > view_start + view_length) {
		seconds = view_start + view_length; // the poll will say what happens next
	}

	int value = view_value(seconds);
	if (value != lv_slider_get_value(progress_slider)) {
		lv_slider_set_value(progress_slider, value, LV_ANIM_OFF);
	}
	wave_preview(seconds);
	lyrics_follow(seconds);
}

static void progress_slider_timer_cb(lv_timer_t *timer) {
	(void)timer;
	apply_cover_id_result(); // "is the new track's picture the one already up?"
	apply_cover_result();	 // artwork the worker has finished since last tick
	update_progress();
}

// The boot-time restore: the remembered track, paused at its position.
void player_restore_track(const char *filepath, double position) {
	device_state_restore_file(filepath, position);
	player_refresh_now_playing();
}

// The same, with the queue that was saved alongside it.
void player_restore_index(library_index_t *ix, int start_index, const char *const *extra, const int *extra_slots,
						  int extra_count, const char *filepath, double position) {
	device_state_restore_index(ix, start_index, extra, extra_slots, extra_count, filepath, position);
	player_refresh_now_playing();
}

void player_restore_list(const char *const *list, int count, int start_index, bool custom, const char *filepath,
						 double position) {
	device_state_restore_list(list, count, start_index, custom, filepath, position);
	player_refresh_now_playing();
}

// Loads and starts a new file, updating the now-playing info. Also rebuilds
// the folder queue inside device_state, so playback carries on to the
// following tracks when this one finishes.
void player_play_file(const char *filepath) {
	device_state_play_file(filepath); // builds folder queue, loads metadata, starts playback

	player_refresh_now_playing();
}

// audio_pause() rather than device_state_toggle_play_pause(): this is a pause,
// not a toggle, and the toggle would start a stopped radio station playing
// again. The button glyph is corrected here rather than left to the next poll
// because half a second of a pause button over a paused track reads as a
// control that did not take.
player_layout_t player_layout_get(void) { return layout_choice; }

void player_refresh_backdrop(void) {
	if (!cover_panel || metro_layout_now() || !cover_shown_path[0]) {
		return;
	}
	reload_cover(cover_shown_path);
}

bool player_cover_accent(void) { return cover_accent; }

void player_cover_accent_set(bool on) {
	if (on == cover_accent) {
		return;
	}
	cover_accent = on;
	config_set_bool("screen", "cover_accent", on);
	config_save();
	theme_set_cover_accent_enabled(on);
	paint_transport_tint();
}

// How the sleeve's accent is extracted (cover_accent_method_t in cover.h).
// Persisted by cover.c; applied here at once: the accent cached with the
// sleeve on screen is reworked under the new method (cover_accent_of()
// reworks one whose method no longer matches), the theme is handed the new
// colour -- which refreshes the slider, the control centre and every other
// accent wearer -- and the alternative/waveform tint is repainted from it.
void player_cover_accent_method_set(cover_accent_method_t method) {
	if (method == cover_accent_method_get()) {
		return;
	}
	cover_accent_method_set(method);
	album_tone_recompute();
	cover_highlight_sync();
	paint_alt_tint();
}

bool player_swipe_gestures(void) { return swipe_gestures; }

void player_swipe_gestures_set(bool on) {
	if (on == swipe_gestures) {
		return;
	}
	swipe_gestures = on;
	cover_tap_cancel();
	config_set_bool("screen", "player_swipe_gestures", on);
	config_save();
	if (!on) {
		cover_fx_cancel_pending(); // a neighbour layer mid-gesture goes with the setting
		if (backdrop_fx_active) {
			backdrop_fx_cancel();
			backdrop_commit_canonical();
		}
	}
}

int player_lyrics_font_size(void) { return lyrics_font_px; }

void player_lyrics_font_size_set(int px) {
	if (!lyrics_font_size_valid(px)) {
		px = LYRICS_FONT_MEDIUM;
	}
	if (px == lyrics_font_px) {
		return;
	}
	lyrics_font_px = px;
	config_set_int("lyrics", "font_size", px);
	config_save();
	lyrics_apply_font();
}

int player_lyrics_highlight_brightness(void) { return lyrics_highlight_pct; }

void player_lyrics_highlight_brightness_set(int pct) {
	if (pct < 0) {
		pct = 0;
	} else if (pct > 100) {
		pct = 100;
	}
	if (pct == lyrics_highlight_pct) {
		return;
	}
	lyrics_highlight_pct = pct;
	config_set_int("lyrics", "highlight_brightness", pct);
	config_save();
	lyrics_repaint_lit();
}

void player_layout_set(player_layout_t layout) {
	switch (layout) {
	case PLAYER_LAYOUT_STANDARD:
	case PLAYER_LAYOUT_ALTERNATIVE:
	case PLAYER_LAYOUT_STUDIO:
	case PLAYER_LAYOUT_METRO:
		break;
	default:
		layout = PLAYER_LAYOUT_STANDARD; // as the saved value is read in player_init()
		break;
	}
	if (layout == layout_choice) {
		return;
	}
	layout_choice = layout;
	config_set_int("screen", "player_layout_alt", (int)layout);
	config_save();

	// Not apply_layout() directly: choosing Alternative while a radio station
	// is on must not put the alternative arrangement up. What the setting does
	// is change the answer update_layout() will give, so it is asked again.
	// update_layout() also does the backdrop work of a crossing: into Metro
	// it reloads the cover with no backdrop asked for, out of it with one
	// rebuilt (and at Studio's shape when Studio is what is chosen).
	device_state_t state;
	device_state_get(&state);
	update_layout(&state);

	// The Metro dress follows the layout, so it is put on -- or taken off --
	// now, not at the next theme refresh: black panels, slider form, play
	// disc and the MDI glyphs, last word over the repaint update_layout()
	// just did. The repeat, speed and star glyphs are not all reached from
	// metro_player_apply() (a music track's speed button is hidden, and the
	// star is nobody's byproduct), so they are asked for here too. Until the
	// player is built there is nothing to dress.
	if (!cover_panel) {
		return;
	}
	metro_player_apply();
	update_repeat_button();
	update_speed_button();
	update_fav_button();
	if (lyrics_pane) {
		lyrics_look(lyrics_look_on); // the words take Metro's black, or the theme's, at once
	}
}

void player_output_unplugged(const char *what) {
	if (audio_get_status() != AUDIO_STATUS_PLAYING) {
		return;
	}
	printf("player: %s unplugged; pausing\n", what ? what : "the output");
	audio_pause();
	apply_playback_status(AUDIO_STATUS_PAUSED);
}

// A pause and not a stop, and for the same reason as the one above: the point
// of falling asleep to something is finding it where it was in the morning.
static void sleep_timer_cb(lv_timer_t *timer) {
	(void)timer;
	bool expired = false;
	for (int i = 0; i < SLEEPTIMER_COUNT; i++) {
		expired = sleeptimer_expired((sleeptimer_kind_t)i) || expired;
	}
	if (!expired || audio_get_status() != AUDIO_STATUS_PLAYING) {
		return;
	}

	// A book being put down has two things to settle that a track does not: the
	// rewind that the next play would otherwise add -- it is for a sentence
	// somebody interrupted, not for one the player stopped on purpose -- and
	// the position, written through rather than left to the ten second throttle.
	if (audiobook_is_playing()) {
		device_state_t state;
		device_state_get(&state);
		audiobook_suppress_rewind_once();
		audio_pause();
		apply_playback_status(AUDIO_STATUS_PAUSED);
		audiobook_note_position(state.progress_current_secs, 0, true);
		return;
	}

	audio_pause();
	apply_playback_status(AUDIO_STATUS_PAUSED);
}

// The artist line again, after "Use track artist" has been switched. Not a
// whole refresh_now_playing(): nothing else on the page has changed, and that
// would decode the cover and ask for the lyrics all over again.
void player_refresh_artist(void) {
	if (!song_artist_label) {
		return;
	}
	device_state_t state;
	device_state_get(&state);
	if (state.live || !state.current_file[0]) {
		return;
	}
	scrolltext_set(song_artist_label, metadata_shown_artist(&state.metadata));
	lyrics_head_sync();
	alt_pills_sync();
}

// Public face of refresh_now_playing, for callers that started playback
// through device_state themselves (the library lists hand over a whole
// queue rather than a single file).
void player_refresh_now_playing(void) {
	refresh_now_playing();

	// Playback may have been started by something that also set the mode --
	// the favourites shuffle button forces shuffle on its way in -- so the
	// repeat/shuffle glyph is refreshed here too, not only when it is tapped.
	update_repeat_button();

	device_state_t state;
	device_state_get(&state);
	apply_playback_status(state.status);
}


// ---------------------------------------------------------------------------
// the sheet: dragging the player in and out
// ---------------------------------------------------------------------------

// How far across the screen the drag has to get before letting go opens (or
// closes) it rather than snapping back. A third is enough to feel deliberate
// without demanding the whole width.
#define SHEET_COMMIT_FRACTION 3

#define SHEET_ANIM_MS 220

// Sideways movement past this is a drag, not a tap.
#define DRAG_COMMIT_PX 10

static int sheet_width;
static int sheet_height;
static lv_obj_t *sheet_under; // the page the sheet first slid over

// Where the sheet was when the finger went down, and where the finger was.
static int drag_origin_x;
static lv_point_t drag_start_point;
static bool dragging;

// True once a gesture has moved far enough sideways to count as a drag. Read
// by the tap handlers on the pages behind, so that swiping across a menu tile
// does not also select it.
static bool drag_committed;
// The same flag for the player's own swipe gestures (R3.2): set when the
// gesture on the sheet is claimed, cleared one tick after release.
static bool swipe_committed;

static void sheet_anim_x_cb(void *obj, int32_t value) {
	lv_obj_set_x((lv_obj_t *)obj, (int)value);
	// The chevron belongs to the sheet while it moves: ride its edge, and
	// snap back into the page's corner once the sheet is fully away.
	back_btn_translate(value >= sheet_width ? 0 : value);
}

static void sheet_anim_y_cb(void *obj, int32_t value) { lv_obj_set_y((lv_obj_t *)obj, (int)value); }

// Moves the sheet to `x` (0 = fully open, sheet_width = fully out of the way).
static void sheet_move_to(int x, bool animate) {
	if (x < 0) {
		x = 0;
	}
	if (x > sheet_width) {
		x = sheet_width;
	}

	// Never race a slide that is still running. A slide left to finish after a
	// new one has started parks the sheet off screen while everything else
	// believes it is open -- the page underneath showing, no status bar, and no
	// way back to the player.
	lv_anim_delete(player_screen, sheet_anim_x_cb);

	if (!animate) {
		lv_obj_set_x(player_screen, x);
		back_btn_translate(x >= sheet_width ? 0 : x);
		return;
	}

	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, player_screen);
	lv_anim_set_exec_cb(&a, sheet_anim_x_cb);
	lv_anim_set_values(&a, lv_obj_get_x(player_screen), x);
	lv_anim_set_duration(&a, SHEET_ANIM_MS);
	lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
	lv_anim_start(&a);
}

bool player_sheet_is_open(void) { return sheet_open; }

bool player_sheet_is_minimized(void) { return sheet_minimized; }

void player_sheet_minimize(bool animate) {
	sheet_minimized = true;
	player_sheet_close(animate);
}

bool player_sheet_drag_active(void) { return drag_committed || swipe_committed; }

// The status bar over the open player, when it stays up there: blurring the
// cover under it, on nothing in Studio -- the blurred picture behind
// everything is already there -- and in the page's own colours while there is
// no picture at all, where white would be lost on a light theme.
static void bar_over_player_update(void) {
	if (!sheet_open || !bar_always) {
		return;
	}
	topbar_set_hidden(false);
	if (!current_cover.pixels) {
		topbar_set_over_artwork(false, false);
		return;
	}
	topbar_set_over_artwork(true, !layout_studio_now);
}

bool player_statusbar_always(void) { return bar_always; }

void player_set_statusbar_always(bool on) {
	if (on == bar_always) {
		return;
	}
	bar_always = on;
	back_btn_player_below_bar(on);

	// The marks in the artwork's corner, and everything lined up with the
	// chevron, follow it down or back up.
	if (!studio_up) {
		place_source_badges();
	}
	if (layout_studio_now) {
		studio_place();
	}
	lyrics_layout();
	queue_btn_sync();

	if (!on) {
		if (sheet_open) {
			topbar_set_over_artwork(false, false);
			topbar_set_hidden(true);
		}
		return;
	}
	bar_over_player_update();
}

void player_sheet_open(bool animate) {
	// Nothing to show while another mode owns the sound: the sheet is about a
	// track this player is playing, and in Bluetooth receiver mode the track is
	// on somebody else's machine. Refusing to open is the honest answer -- an
	// opened sheet would show the last thing played here, paused, over music
	// that is coming out of the jack right now.
	if (btreceiver_is_active()) {
		return;
	}

	cover_tap_cancel();
	sheet_minimized = false;
	lv_anim_delete(player_screen, sheet_anim_y_cb);
	lv_obj_set_y(player_screen, 0);
	if (!sheet_open) {
		// Remember the opener: leaving the player must always land back here,
		// whatever the pages under the sheet did in the meantime.
		sheet_under = lv_screen_active();
	}
	sheet_open = true;
	miniplayer_refresh();
	smooth_timer_sync();
	back_btn_player_mode(true);
	lyrics_screen_hold_update();

	// Explicitly the bottom-most thing on the top layer: it covers the page it
	// slides over, while the status bar and the floating back button stay drawn
	// above it, exactly where the page underneath put them. Nothing shared is
	// moved or hidden, so nothing shared slides around during the drag.
	lv_obj_set_hidden(player_screen, false);
	lv_obj_move_background(player_screen);

	// Artwork runs to the top edge here, so the bar steps aside. It is hidden
	// rather than moved, which is why nothing slides during the drag. Unless
	// it is to stay up: then it goes over the artwork.
	if (bar_always) {
		bar_over_player_update();
	} else {
		topbar_set_hidden(true);
	}

	sheet_move_to(0, animate);
}

static void sheet_hidden_anim_ready_cb(lv_anim_t *a) {
	(void)a;
	if (!sheet_open) {
		lv_obj_set_hidden(player_screen, true);
	}
	// Whatever page the close landed on, the chevron's visibility is settled
	// once more now that the last animation frame has run -- the fix for the
	// chevron flashing on the main menu for a frame on the way back to it.
	back_btn_sync_visibility();
}

void player_sheet_close(bool animate) {
	bool was_open = sheet_open;
	cover_tap_cancel();
	lv_anim_delete(player_screen, sheet_anim_y_cb);
	lv_obj_set_y(player_screen, 0);
	sheet_open = false;
	miniplayer_refresh();
	smooth_timer_sync();
	back_btn_player_mode(false);
	lyrics_screen_hold_update();
	topbar_set_over_artwork(false, false);
	topbar_set_hidden(false);
	// The tab does not travel with the page: coming back to a player with a
	// panel hanging open is not what leaving it looked like.

	// Back where the player was opened from, always: if anything switched the
	// page underneath while the sheet was up, put the opener back.
	if (was_open && sheet_under && lv_screen_active() != sheet_under) {
		switch_screen_no_history(sheet_under);
	}
	// The page underneath stays loaded while the sheet covers it, so nothing
	// tells it to look at its list again.
	medialist_refresh_visible();

	if (!animate) {
		lv_obj_set_x(player_screen, sheet_width);
		back_btn_translate(0);
		lv_obj_set_hidden(player_screen, true);
		back_btn_sync_visibility();
		return;
	}

	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, player_screen);
	lv_anim_set_exec_cb(&a, sheet_anim_x_cb);
	lv_anim_set_values(&a, lv_obj_get_x(player_screen), sheet_width);
	lv_anim_set_duration(&a, SHEET_ANIM_MS);
	lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
	lv_anim_set_completed_cb(&a, sheet_hidden_anim_ready_cb);
	lv_anim_start(&a);
}

// A downward swipe on the player: let the sheet fall off the bottom edge, then
// hand back to the ordinary close so sheet_under, the top bar and the back
// button are restored exactly as every other way out does.
static void sheet_fall_done_cb(lv_anim_t *a) {
	(void)a;
	lv_obj_set_y(player_screen, 0);
	player_sheet_close(false);
}

static void player_sheet_close_down(void) {
	if (!sheet_open) {
		return;
	}
	sheet_minimized = true;
	lv_anim_delete(player_screen, sheet_anim_x_cb);
	lv_anim_delete(player_screen, sheet_anim_y_cb);
	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, player_screen);
	lv_anim_set_exec_cb(&a, sheet_anim_y_cb);
	lv_anim_set_values(&a, lv_obj_get_y(player_screen), sheet_height);
	lv_anim_set_duration(&a, SHEET_ANIM_MS);
	lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
	lv_anim_set_completed_cb(&a, sheet_fall_done_cb);
	lv_anim_start(&a);
}

// Runs from lv_async_call, one tick after the gesture's own events (RELEASED,
// then CLICKED) have all been delivered: the suppression the flag exists for
// has happened by then, and nothing later may still be blocked by it.
static void drag_committed_clear_cb(void *unused) {
	(void)unused;
	drag_committed = false;
}

static void swipe_committed_clear_cb(void *unused) {
	(void)unused;
	swipe_committed = false;
}

// One handler for both directions. `opening` is passed as the user data: true
// when the drag starts on something behind the sheet, false when it starts on
// the sheet itself.
static void sheet_drag_cb(lv_event_t *e) {
	bool opening = (bool)(uintptr_t)lv_event_get_user_data(e);
	lv_event_code_t code = lv_event_get_code(e);

	if (player_swipe_gestures()) {
		return; // the swipe detector owns the sheet and the swipe-up mini-player restores it
	}

	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		return;
	}

	if (code == LV_EVENT_PRESSED) {
		if (opening == sheet_open) {
			return; // dragging the wrong way for the current state
		}

		lv_indev_get_point(indev, &drag_start_point);
		drag_origin_x = opening ? sheet_width : 0;
		dragging = true;

		drag_committed = false;

		if (opening) {
			// It has to be on screen to be dragged, even if only by a pixel.
			lv_obj_set_hidden(player_screen, false);
			lv_obj_move_background(player_screen);
			lv_obj_set_x(player_screen, sheet_width);
		}
		return;
	}

	if (!dragging) {
		return;
	}

	lv_point_t point;
	lv_indev_get_point(indev, &point);
	int dx = point.x - drag_start_point.x;

	if (code == LV_EVENT_PRESSING) {
		// Vertical scrolling must still work: the moment LVGL is scrolling
		// something this press is a scroll, and once the movement reads as
		// vertical it stays a scroll -- no more sideways shimmy of the page
		// during a fast flick.
		if (!drag_committed) {
			if (lv_indev_get_scroll_obj(indev)) {
				dragging = false;
				return;
			}
			int dy = point.y - drag_start_point.y;
			if (LV_ABS(dy) >= DRAG_COMMIT_PX && LV_ABS(dy) > LV_ABS(dx)) {
				dragging = false;
				return;
			}
			if (LV_ABS(dx) < DRAG_COMMIT_PX || LV_ABS(dx) < 2 * LV_ABS(dy)) {
				return;
			}
			drag_committed = true;
		}

		sheet_move_to(drag_origin_x + dx, false);
		return;
	}

	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		dragging = false;

		int travelled = opening ? -dx : dx;
		bool commit = travelled > (sheet_width / SHEET_COMMIT_FRACTION);

		if (opening) {
			commit ? player_sheet_open(true) : player_sheet_close(true);
		} else {
			commit ? player_sheet_minimize(true) : player_sheet_open(true);
		}

		// The flag must not outlive the gesture. Waiting for the next PRESSED on
		// an attached object is not enough -- the browser list is not one, so
		// every tap on a row after a swipe would be discarded as part of a drag.
		// Deferred rather than cleared here, because the CLICKED event of this
		// same gesture still has to see it.
		lv_async_call(drag_committed_clear_cb, NULL);
	}
}

// The control centre, from the player too.
//
// Every other page pulls it down from the status bar, and this page hides the
// status bar, so there is nothing to pull. This strip stands in for it:
// the same gesture, in the same place, on a piece of the artwork that has
// nothing else to do. The bar comes back for as long as the sheet is up (see
// quickpanel.c), so what the finger lands on afterwards is what it expected.
//
// Vertical dominance is required before it engages: a sideways drag across the
// top of the artwork is somebody putting the player away, not somebody
// reaching for the brightness.
static void panel_edge_drag_cb(lv_event_t *e) {
	static lv_point_t start;
	static bool tracking;
	static bool engaged;

	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		return;
	}

	lv_event_code_t code = lv_event_get_code(e);
	if (code == LV_EVENT_PRESSED) {
		lv_indev_get_point(indev, &start);
		cover_tap_cancel();
		tracking = !quickpanel_is_open();
		engaged = false;
		return;
	}
	if (!tracking) {
		return;
	}

	lv_point_t p;
	lv_indev_get_point(indev, &p);
	int dy = p.y - start.y;
	int dx = p.x - start.x;

	if (code == LV_EVENT_PRESSING) {
		if (!engaged) {
			int adx = dx < 0 ? -dx : dx;
			if (dy < 8 || dy <= adx) {
				return; // still just a press, or a sideways one
			}
			engaged = true;
			quickpanel_drag_begin();
		}
		quickpanel_drag_update(dy);
		return;
	}

	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		tracking = false;
		if (engaged) {
			engaged = false;
			quickpanel_drag_end();
		}
	}
}

void player_sheet_attach_drag(lv_obj_t *obj, bool opening) {
	if (!obj) {
		return;
	}

	lv_obj_set_clickable(obj, true);
	lv_obj_add_event_cb(obj, sheet_drag_cb, LV_EVENT_PRESSED, (void *)(uintptr_t)opening);
	lv_obj_add_event_cb(obj, sheet_drag_cb, LV_EVENT_PRESSING, (void *)(uintptr_t)opening);
	lv_obj_add_event_cb(obj, sheet_drag_cb, LV_EVENT_RELEASED, (void *)(uintptr_t)opening);
	lv_obj_add_event_cb(obj, sheet_drag_cb, LV_EVENT_PRESS_LOST, (void *)(uintptr_t)opening);
}

// ---------------------------------------------------------------------------
// Swipe gestures on the player sheet (R3.2)
//
// A downward swipe puts the player away and shows the mini-player in both
// modes. When swipe gestures are enabled, a horizontal swipe on the player
// changes track and a tap on the cover toggles the lyrics page; with them off
// the legacy horizontal open/close drag is left to the original handlers.
// The detector lives on the screen so it can see the cover, the info area and
// the background, but it refuses presses that start in the transport, the
// progress slider, the scrollable lyrics column and the top panel strip.
// ---------------------------------------------------------------------------

#define PLAYER_SWIPE_DRAG_PX 10
#define PLAYER_SWIPE_COMMIT_PX 60
#define PLAYER_SWIPE_FLING (32 * 1024) // 0.5 px/ms in 16.16

static bool obj_within(lv_obj_t *obj, lv_obj_t *root) {
	for (; obj; obj = lv_obj_get_parent(obj)) {
		if (obj == root) {
			return true;
		}
	}
	return false;
}

static bool gesture_target_blocked(lv_obj_t *target) {
	for (lv_obj_t *o = target; o; o = lv_obj_get_parent(o)) {
		if (o == panel_edge || o == progress_slider || o == lyrics_view || o == controls_row) {
			return true;
		}
		if (lv_obj_check_type(o, &lv_button_class) || lv_obj_check_type(o, &lv_slider_class)) {
			return true;
		}
		if (o == player_screen) {
			break;
		}
	}
	return false;
}

// Lets presses on the plain surfaces bubble to the detector on player_screen.
// Interactive controls are left alone so they keep owning their presses.
static void gesture_bubble_tree(lv_obj_t *obj) {
	if (!obj) {
		return;
	}
	if (obj == panel_edge || obj == progress_slider || obj == controls_row || obj == lyrics_view) {
		return;
	}
	if (lv_obj_check_type(obj, &lv_button_class) || lv_obj_check_type(obj, &lv_slider_class)) {
		return;
	}
	lv_obj_set_event_bubble(obj, true);
	uint32_t count = lv_obj_get_child_count(obj);
	for (uint32_t i = 0; i < count; i++) {
		gesture_bubble_tree(lv_obj_get_child(obj, (int32_t)i));
	}
}

static bool player_swipe_step(int dir) {
	lv_obj_t *btn = dir < 0 ? prev_btn_obj : next_btn_obj;
	if (!btn || lv_obj_has_state(btn, LV_STATE_DISABLED) || lv_obj_is_hidden(btn)) {
		return false;
	}
	if (dir < 0 && prev_would_restart()) {
		// The real prev here restarts this track (player_screen_prev):
		// no switch ride and no neighbour to land on. Bring the dragged
		// sleeve home, then let the prev step do its seek-to-start.
		cover_fx_snapback();
		player_screen_prev();
		return true;
	}
	unsigned seq = cover_refresh_seq;
	bool fx = cover_fx_commit(dir);
	if (dir < 0) {
		player_screen_prev();
	} else {
		player_screen_next();
	}
	if (fx && cover_refresh_seq == seq) {
		cover_fx_cancel_pending(); // no track changed (end of queue, seek instead)
	}
	return true;
}

static void player_swipe_cb(lv_event_t *e) {
	static lv_point_t start;
	static int32_t last_x, last_y;
	static uint32_t last_tick;
	static int32_t vx, vy; // 16.16 px/ms
	static bool tracking, engaged, horiz, on_cover;

	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		return;
	}
	lv_event_code_t code = lv_event_get_code(e);

	if (code == LV_EVENT_PRESSED) {
		lv_obj_t *target = lv_event_get_target(e);
		lv_indev_get_point(indev, &start);
		tracking = sheet_open && !gesture_target_blocked(target);
		on_cover = tracking && obj_within(target, cover_panel);
		engaged = false;
		horiz = false;
		last_x = start.x;
		last_y = start.y;
		last_tick = lv_tick_get();
		vx = 0;
		vy = 0;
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
		if (!engaged) {
			int adx = dx < 0 ? -dx : dx;
			int ady = dy < 0 ? -dy : dy;
			if (lv_indev_get_scroll_obj(indev)) {
				tracking = false;
				return;
			}
			if (adx < PLAYER_SWIPE_DRAG_PX && ady < PLAYER_SWIPE_DRAG_PX) {
				return;
			}
			if (adx >= ady) {
				if (!player_swipe_gestures()) {
					tracking = false; // the legacy cover drag owns horizontal swipes
					return;
				}
				horiz = true;
				engaged = true;
			} else if (dy > 0) {
				horiz = false;
				engaged = true;
			} else {
				tracking = false; // swipe up does nothing
				return;
			}
			cover_tap_cancel();
			swipe_committed = true;
		}
		uint32_t now = lv_tick_get();
		uint32_t elapsed = now - last_tick;
		if (elapsed > 0) {
			int32_t axis = horiz ? p.x : p.y;
			int32_t prev = horiz ? last_x : last_y;
			int32_t sample = (int32_t)((((int64_t)(axis - prev)) << 16) / (int32_t)elapsed);
			if (horiz) {
				vx += (sample - vx) / 2;
			} else {
				vy += (sample - vy) / 2;
			}
			last_tick = now;
		}
		if (horiz) {
			cover_fx_drag(dx);
		}
		last_x = p.x;
		last_y = p.y;
		return;
	}

	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		tracking = false;
		if (!engaged) {
			if (code == LV_EVENT_RELEASED && player_swipe_gestures() && on_cover &&
				!player_sheet_drag_active() && !switcher_back_drag_active()) {
				cover_tap_toggle(&p, cover_panel);
			}
			engaged = false;
			return;
		}
		engaged = false;
		if (lv_tick_elaps(last_tick) > 80) {
			vx = 0;
			vy = 0;
		}
		if (code == LV_EVENT_RELEASED) {
			if (horiz) {
				int adx = dx < 0 ? -dx : dx;
				bool far = adx >= PLAYER_SWIPE_COMMIT_PX;
				bool flung = (dx < 0 && vx <= -PLAYER_SWIPE_FLING) || (dx > 0 && vx >= PLAYER_SWIPE_FLING);
				if ((far || flung) && player_swipe_step(dx < 0 ? 1 : -1)) {
					// the swipe was taken by the transport
				} else {
					cover_fx_snapback();
				}
			} else if (dy > 0) {
				bool far = dy >= PLAYER_SWIPE_COMMIT_PX;
				bool flung = vy >= PLAYER_SWIPE_FLING;
				if (far || flung) {
					player_sheet_close_down();
				}
			}
		} else if (horiz) {
			cover_fx_snapback();
		}
		lv_async_call(swipe_committed_clear_cb, NULL);
	}
}

// The queue button at the top right of the Standard arrangement, mirroring the
// floating back chevron in style, ink and touch area. Hidden in the other
// arrangements, on a live stream and on a book; when the lyrics page is all
// the way in it sits to the left of the lyrics search button.
static void queue_btn_event_cb(lv_event_t *e) {
	(void)e;
	if (player_sheet_drag_active()) {
		return;
	}
	cover_tap_cancel();
	trackmenu_open_queue();
}

static void queue_btn_sync(void) {
	bool standard = !layout_alt_now && !layout_studio_now;
	bool shown = player_queue_btn_visible(standard, live_mode, audiobook_mode);
	if (queue_btn) {
		lv_obj_set_hidden(queue_btn, !shown);
		if (shown) {
			bool lyrics_shown = lyrics_find_btn && !lv_obj_is_hidden(lyrics_find_btn);
			int inset = player_queue_btn_inset(player_padding, lyrics_shown);
			lv_obj_align(queue_btn, LV_ALIGN_TOP_RIGHT, -inset, back_btn_centre_y() - PLAYER_QUEUE_BTN_SIZE / 2);
			lv_obj_move_foreground(queue_btn);
			if (lyrics_shown) {
				lv_obj_move_foreground(lyrics_find_btn);
			}
			queue_btn_ink_apply(chrome_over_cover || metro_layout_now());
		}
	}
	if (!layout_studio_now) {
		place_source_badges();
	}
}

// Builds the player sheet: artwork, controls and the poll that drives them.
void player_init(gui_config_t *cfg) {
	player_padding = (int)cfg->padding;

	// The artwork decodes on the shared worker; make sure it exists before
	// the first track can be started. Safe to call more than once.
	coverloader_start();
	// The next track's picture is not read ahead once the cover side has no
	// use for it.
	readahead_set_picture_known(cover_picture_known);

	int lyrics_px = (int)config_get_int("lyrics", "font_size", LYRICS_FONT_MEDIUM);
	lyrics_font_px = lyrics_font_size_valid(lyrics_px) ? lyrics_px : LYRICS_FONT_MEDIUM;
	int lyrics_pct = (int)config_get_int("lyrics", "highlight_brightness", LYRICS_HIGHLIGHT_DEFAULT);
	lyrics_highlight_pct = lyrics_pct < 0 ? 0 : lyrics_pct > 100 ? 100 : lyrics_pct;

	lv_obj_add_style(player_screen, &theme_style_screen, 0);

	// The player is a panel parked just off the right edge (see player.h).
	sheet_width = (int)cfg->screen_width;
	sheet_height = (int)cfg->screen_height;
	lv_obj_set_size(player_screen, cfg->screen_width, cfg->screen_height);
	lv_obj_set_style_pad_all(player_screen, 0, 0);
	lv_obj_set_style_border_width(player_screen, 0, 0);
	theme_set_radius(player_screen, 0, 0);
	lv_obj_set_scrollable(player_screen, false);
	lv_obj_set_pos(player_screen, sheet_width, 0);
	lv_obj_set_hidden(player_screen, true);


	// Geometry first, because everything else hangs off it: the artwork is a
	// square as wide as the screen, sitting flush at the top (this page hides
	// the status bar), and the controls get whatever height is left. On a panel
	// too short for that, the artwork gives up height rather than the controls.
	int cover_size = (int)cfg->screen_width;
	int menu_height = (int)cfg->screen_height - cover_size;
	if (menu_height < PLAYER_MENU_MIN_HEIGHT) {
		menu_height = PLAYER_MENU_MIN_HEIGHT;
		cover_size = (int)cfg->screen_height - menu_height;
		if (cover_size < 64)
			cover_size = 64;
	}

	cover_box_w = cover_size;
	cover_box_h = cover_size;
	backdrop_w = (int)cfg->screen_width;
	backdrop_h = menu_height;
	backdrop_studio_h = (int)cfg->screen_height;

	// The controls block. Its background is the current track's artwork,
	// flipped and blurred (set per track in refresh_cover); the panel colour is
	// what shows through when there is no artwork.
	player_menu = lv_obj_create(player_screen);
	lv_obj_set_size(player_menu, cfg->screen_width, menu_height);
	lv_obj_align(player_menu, LV_ALIGN_BOTTOM_MID, 0, 0);
	lv_obj_add_style(player_menu, &theme_style_panel, 0);
	lv_obj_set_flex_flow(player_menu, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(player_menu, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_border_width(player_menu, 0, 0);
	theme_set_radius(player_menu, 0, 0);
	lv_obj_set_style_pad_hor(player_menu, cfg->padding, 0);
	int spare = menu_height - PLAYER_MENU_REF_HEIGHT;
	if (spare > 0) {
		menu_pad_ver = PLAYER_MENU_PAD_VER + spare / 5;
		menu_gap = PLAYER_MENU_GAP + spare / 5;
	}
	lv_obj_set_style_pad_ver(player_menu, menu_pad_ver, 0);
	lv_obj_set_style_pad_gap(player_menu, menu_gap, 0);
	lv_obj_set_scrollable(player_menu, false);

	// The backdrop pages: the outgoing one's layer first, then the
	// incoming one's, both behind every control, over the panel's blurred
	// background. Hidden until a track change rides them. A child's
	// coordinates are relative to the parent's content area, so at (0, 0)
	// a layer this size sits pad_left/pad_top inside the panel and leaves
	// a strip of the panel's own colour along the top and left edges --
	// the fixed seam between the cover and the blurred background. Offset
	// by padding and border, the layers pixel-coincide with the panel box
	// and with the canonical background image when at rest.
	int32_t bd_dx = -(lv_obj_get_style_pad_left(player_menu, 0) +
					  lv_obj_get_style_border_width(player_menu, 0));
	int32_t bd_dy = -(lv_obj_get_style_pad_top(player_menu, 0) +
					  lv_obj_get_style_border_width(player_menu, 0));
	backdrop_held = lv_image_create(player_menu);
	lv_obj_set_ignore_layout(backdrop_held, true);
	lv_obj_set_size(backdrop_held, backdrop_w, backdrop_h);
	lv_obj_set_pos(backdrop_held, bd_dx, bd_dy);
	lv_image_set_inner_align(backdrop_held, LV_IMAGE_ALIGN_COVER);
	lv_obj_set_clickable(backdrop_held, false);
	lv_obj_set_hidden(backdrop_held, true);

	backdrop_next = lv_image_create(player_menu);
	lv_obj_set_ignore_layout(backdrop_next, true);
	lv_obj_set_size(backdrop_next, backdrop_w, backdrop_h);
	lv_obj_set_pos(backdrop_next, bd_dx, bd_dy);
	lv_image_set_inner_align(backdrop_next, LV_IMAGE_ALIGN_COVER);
	lv_obj_set_clickable(backdrop_next, false);
	lv_obj_set_style_opa(backdrop_next, LV_OPA_COVER, 0);
	lv_obj_set_hidden(backdrop_next, true);

	// Track info: the text on the left, the star and the format on the right.
	lv_obj_t *song_info = lv_obj_create(player_menu);
	lv_obj_set_size(song_info, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(song_info, 0, 0);
	lv_obj_set_style_border_width(song_info, 0, 0);
	theme_set_radius(song_info, 0, 0);
	lv_obj_set_style_pad_all(song_info, 0, 0);
	lv_obj_set_style_pad_column(song_info, 10, 0);
	lv_obj_set_flex_flow(song_info, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(song_info, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scrollable(song_info, false);
	// Every time the row is laid out (a new text size, the star shown or
	// hidden, the row coming back from another arrangement) the title is lined
	// up with the star again.
	lv_obj_add_event_cb(song_info, song_info_layout_cb, LV_EVENT_LAYOUT_CHANGED, NULL);

	lv_obj_t *song_text = lv_obj_create(song_info);
	song_text_obj = song_text;
	lv_obj_set_height(song_text, LV_SIZE_CONTENT);
	lv_obj_set_flex_grow(song_text, 1);
	lv_obj_set_style_bg_opa(song_text, 0, 0);
	lv_obj_set_style_border_width(song_text, 0, 0);
	lv_obj_set_style_pad_all(song_text, 0, 0);
	lv_obj_set_flex_flow(song_text, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_scrollable(song_text, false);

	// Long titles scroll rather than end in an ellipsis: on a 480 px panel a
	// good half of real album titles do not fit, and the tail is usually the
	// part that tells them apart.
	song_title_label = lv_label_create(song_text);
	lv_label_set_text(song_title_label, tr("player_no_track_loaded"));
	lv_obj_set_width(song_title_label, lv_pct(100));
	lv_obj_add_style(song_title_label, &theme_style_text, 0);
	lv_obj_set_style_text_font(song_title_label, &font_ui_26, 0);
	scrolltext_apply(song_title_label);

	// The artist line -- see refresh_now_playing().
	song_artist_label = lv_label_create(song_text);
	lv_label_set_text(song_artist_label, "");
	lv_obj_set_width(song_artist_label, lv_pct(100));
	lv_obj_add_style(song_artist_label, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(song_artist_label, &font_ui_24, 0);
	scrolltext_apply(song_artist_label);

	// Right side: the favourite star over the stream format.
	lv_obj_t *song_side = lv_obj_create(song_info);
	song_side_obj = song_side;
	lv_obj_set_size(song_side, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(song_side, 0, 0);
	lv_obj_set_style_border_width(song_side, 0, 0);
	lv_obj_set_style_pad_all(song_side, 0, 0);
	lv_obj_set_style_pad_gap(song_side, 2, 0);
	lv_obj_set_flex_flow(song_side, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(song_side, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_scrollable(song_side, false);

	lv_obj_t *fav_btn = lv_btn_create(song_side);
	fav_btn_obj = fav_btn;
	lv_obj_set_size(fav_btn, FAV_BTN_W, FAV_BTN_H);
	lv_obj_set_style_bg_opa(fav_btn, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(fav_btn, 0, 0);
	lv_obj_set_style_shadow_width(fav_btn, 0, 0);
	lv_obj_set_style_pad_all(fav_btn, 0, 0);
	lv_obj_add_event_cb(fav_btn, fav_btn_event_cb, LV_EVENT_CLICKED, NULL);

	fav_btn_icon = lv_image_create(fav_btn);
	lv_obj_center(fav_btn_icon);
	update_fav_button();

	format_label = lv_label_create(song_side);
	lv_label_set_text(format_label, "");
	lv_obj_add_style(format_label, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(format_label, &font_ui_18, 0);

	// The shape of the track, and the slider laid over it that still does the
	// seeking. Two things in the same place rather than one: drawing a
	// waveform is one job and reading a drag is another, and the slider
	// already knows how to do the second.
	wave_box = lv_obj_create(player_menu);
	lv_obj_remove_style_all(wave_box);
	lv_obj_set_size(wave_box, lv_pct(100), WAVE_HEIGHT);
	lv_obj_set_scrollable(wave_box, false);
	lv_obj_set_hidden(wave_box, true);

	{
		wave_w = (int)cfg->screen_width - 2 * cfg->padding;
		if (wave_w < WAVEFORM_BARS) {
			wave_w = WAVEFORM_BARS;
		}
		wave_buf = malloc((size_t)wave_w * WAVE_HEIGHT * 3);
		if (wave_buf) {
			memset(wave_buf, 0, (size_t)wave_w * WAVE_HEIGHT * 3);
			wave_canvas = lv_canvas_create(wave_box);
			lv_canvas_set_buffer(wave_canvas, wave_buf, wave_w, WAVE_HEIGHT, LV_COLOR_FORMAT_RGB565A8);
			lv_obj_set_size(wave_canvas, wave_w, WAVE_HEIGHT);
			lv_obj_align(wave_canvas, LV_ALIGN_CENTER, 0, 0);
			lv_obj_set_clickable(wave_canvas, false);
		} else {
			fprintf(stderr, "player: no room for the waveform; the alternative layout keeps the bar\n");
		}
	}

	// Playback progress, drawn as described at PROGRESS_TRACK_HEIGHT.
	progress_slider = lv_slider_create(player_menu);
	lv_obj_set_width(progress_slider, lv_pct(100));
	lv_obj_set_height(progress_slider, PROGRESS_TRACK_HEIGHT);
	lv_slider_set_range(progress_slider, 0, 1000);

	theme_set_radius(progress_slider, LV_RADIUS_CIRCLE, LV_PART_MAIN);
	lv_obj_set_style_bg_color(progress_slider, lv_color_make(255, 255, 255), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(progress_slider, LV_OPA_30, LV_PART_MAIN);

	theme_set_radius(progress_slider, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(progress_slider, theme()->accent, LV_PART_INDICATOR);

	theme_set_radius(progress_slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
	lv_obj_set_style_bg_color(progress_slider, theme()->accent, LV_PART_KNOB);
	lv_obj_set_style_border_color(progress_slider, lv_color_white(), LV_PART_KNOB);
	lv_obj_set_style_border_opa(progress_slider, LV_OPA_COVER, LV_PART_KNOB);
	lv_obj_set_style_border_width(progress_slider, PROGRESS_KNOB_RING, LV_PART_KNOB);
	lv_obj_set_style_pad_all(progress_slider, PROGRESS_KNOB_GROW, LV_PART_KNOB);
	lv_obj_set_style_shadow_width(progress_slider, 8, LV_PART_KNOB);
	lv_obj_set_style_shadow_opa(progress_slider, LV_OPA_40, LV_PART_KNOB);
	lv_obj_set_style_shadow_color(progress_slider, lv_color_black(), LV_PART_KNOB);
	lv_obj_set_style_shadow_offset_y(progress_slider, 1, LV_PART_KNOB);

	lv_obj_add_event_cb(progress_slider, progress_slider_event_cb, LV_EVENT_ALL, NULL);
	metro_slider_apply(); // the Metro form, if Metro layout is the one saved

	// Polls playback to keep the slider, the clock and the play/pause icon in
	// sync. It runs from here on, slowing down rather than stopping when
	// nothing is playing (see apply_playback_status).
	smooth_timer = lv_timer_create(smooth_timer_cb, SMOOTH_PERIOD_MS, NULL);
	lv_timer_pause(smooth_timer); // the poll starts it when something is playing

	progress_slider_timer = lv_timer_create(progress_slider_timer_cb, POLL_PERIOD_IDLE_MS, NULL);
	audio_set_completion_hook(track_end_hook);
	// Slowed in standby, never stopped: this timer does more than paint --
	// update_progress() calls device_state_take_completion(), the engine that
	// advances the queue when a track ends on its own. Stopping it when the
	// screen goes off (on the grounds that nobody can see the slider) meant no
	// next track ever started with the screen dark, local files included,
	// until the screen came back on and consumed the completion left waiting.
	// The period is still apply_playback_status's to decide (fast while
	// playing, slow when stopped), in the dark too.
	power_slow_in_standby(progress_slider_timer, POLL_PERIOD_PLAYING_MS);

	// The sleep timer's own tick. Slowed in standby and not stopped, because
	// the screen being dark is the normal case for it -- and slowing it costs
	// nothing in accuracy: the countdown is against the clock, so a late tick
	// stops the music late by however late it was, not by a tick.
	sleep_timer = lv_timer_create(sleep_timer_cb, 1000, NULL);
	lv_timer_pause(sleep_timer); // apply_playback_status starts it when there is a stretch to count
	power_slow_in_standby(sleep_timer, 5000);

	cover_tap_timer = lv_timer_create(cover_tap_timer_cb, COVER_DOUBLE_TAP_MS, NULL);
	lv_timer_pause(cover_tap_timer); // one press of the sleeve at a time

	lv_obj_t *below_slider_group = lv_obj_create(player_menu);
	below_slider_obj = below_slider_group;
	lv_obj_set_size(below_slider_group, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(below_slider_group, 0, 0);
	lv_obj_set_style_border_width(below_slider_group, 0, 0);
	theme_set_radius(below_slider_group, 0, 0);
	lv_obj_set_style_pad_all(below_slider_group, 0, 0);
	lv_obj_set_scrollable(below_slider_group, false);

	// Elapsed and total time, tucked under the two ends of the bar.
	elapsed_label = lv_label_create(below_slider_group);
	lv_label_set_text(elapsed_label, "0:00");
	lv_obj_add_style(elapsed_label, &theme_style_text, 0);
	lv_obj_set_style_text_font(elapsed_label, &font_ui_22, 0);
	lv_obj_set_align(elapsed_label, LV_ALIGN_LEFT_MID);

	remaining_label = lv_label_create(below_slider_group);
	lv_label_set_text(remaining_label, "0:00");
	lv_obj_add_style(remaining_label, &theme_style_text, 0);
	lv_obj_set_style_text_font(remaining_label, &font_ui_22, 0);
	lv_obj_set_align(remaining_label, LV_ALIGN_RIGHT_MID);

	// Between them, in the middle the two clocks left empty. Dimmer than they
	// are: it is a bearing, not a reading.
	queue_position_label = lv_label_create(below_slider_group);
	lv_label_set_text(queue_position_label, "");
	lv_obj_add_style(queue_position_label, &theme_style_text_dim, 0);
	// A step below the clocks either side of it, as well as dimmer: it is a
	// bearing and they are the reading, and at the same size the three read as
	// one row of equals.
	lv_obj_set_style_text_font(queue_position_label, &font_ui_18, 0);
	lv_obj_set_align(queue_position_label, LV_ALIGN_CENTER);

	// Transport: prev, play/pause, next -- with the repeat toggle parked on
	// the left, out of the way of the transport controls.
	lv_obj_t *player_controls_buttons = lv_obj_create(player_menu);
	controls_row = player_controls_buttons;
	lv_obj_set_size(player_controls_buttons, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(player_controls_buttons, 0, 0);
	lv_obj_set_style_border_width(player_controls_buttons, 0, 0);
	theme_set_radius(player_controls_buttons, 0, 0);
	lv_obj_set_style_pad_all(player_controls_buttons, 0, 0);
	lv_obj_set_flex_flow(player_controls_buttons, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(player_controls_buttons, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	// Lifted a touch off the screen edge.
	lv_obj_set_style_translate_y(player_controls_buttons, -8, 0);

	// The repeat/shuffle button, kept out of the flex row so the transport
	// stays centred on the screen.
	lv_obj_t *repeat_btn = lv_btn_create(player_controls_buttons);
	repeat_btn_obj = repeat_btn;
	lv_obj_set_ignore_layout(repeat_btn, true);
	lv_obj_set_size(repeat_btn, 56, 56);
	lv_obj_set_style_bg_opa(repeat_btn, 0, 0);
	lv_obj_set_style_shadow_width(repeat_btn, 0, 0);
	lv_obj_add_event_cb(repeat_btn, repeat_btn_event_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_align(repeat_btn, LV_ALIGN_LEFT_MID, 0, 0);
	// The glyph stays 56 px; the area that takes the tap does not, out to the
	// height of the row and short of the previous button.
	lv_obj_set_ext_click_area(repeat_btn, CORNER_BTN_EXT_CLICK);

	repeat_btn_icon = lv_image_create(repeat_btn);
	lv_obj_center(repeat_btn_icon);
	update_repeat_button(); // the icon for the mode already in force

	// The playback-speed gauge, in exactly the same corner: on a book the
	// repeat mode is meaningless and the speed is the thing worth reaching,
	// so one hides and the other appears in its place.
	lv_obj_t *speed_btn = lv_btn_create(player_controls_buttons);
	speed_btn_obj = speed_btn;
	lv_obj_set_ignore_layout(speed_btn, true);
	lv_obj_set_size(speed_btn, 56, 56);
	lv_obj_set_style_bg_opa(speed_btn, 0, 0);
	lv_obj_set_style_shadow_width(speed_btn, 0, 0);
	lv_obj_add_event_cb(speed_btn, speed_btn_event_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_align(speed_btn, LV_ALIGN_LEFT_MID, 0, 0);
	lv_obj_set_ext_click_area(speed_btn, CORNER_BTN_EXT_CLICK);
	lv_obj_set_hidden(speed_btn, true);

	speed_btn_icon = lv_image_create(speed_btn);
	lv_image_set_src(speed_btn_icon, &icon_play_speed);
	lv_obj_add_style(speed_btn_icon, &theme_style_icon, 0);
	lv_obj_center(speed_btn_icon);
	update_speed_button();

	// The overflow menu, mirroring the repeat button on the right: queue and
	// details in an iOS-style popover next to the button.
	lv_obj_t *more_btn = lv_btn_create(player_controls_buttons);
	more_btn_obj = more_btn;
	lv_obj_set_ignore_layout(more_btn, true);
	lv_obj_set_size(more_btn, 56, 56);
	lv_obj_set_style_bg_opa(more_btn, 0, 0);
	lv_obj_set_style_shadow_width(more_btn, 0, 0);
	lv_obj_add_event_cb(more_btn, more_btn_event_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_align(more_btn, LV_ALIGN_RIGHT_MID, 0, 0);
	lv_obj_set_ext_click_area(more_btn, CORNER_BTN_EXT_CLICK);

	lv_obj_t *more_icon = lv_image_create(more_btn);
	more_btn_icon = more_icon;
	lv_image_set_src(more_icon, &icon_ellipsis_vertical);
	lv_obj_add_style(more_icon, &theme_style_icon, 0);
	lv_obj_set_style_image_recolor(more_icon, lv_color_make(150, 150, 150), 0);
	lv_obj_set_style_image_recolor_opa(more_icon, LV_OPA_COVER, 0);
	lv_obj_center(more_icon);

	// No button chrome on prev/next: they sit on top of the blurred artwork,
	// and plain glyphs read better there than filled boxes.
	lv_obj_t *prev_btn = lv_btn_create(player_controls_buttons);
	prev_btn_obj = prev_btn;
	lv_obj_set_size(prev_btn, 76, 76);
	lv_obj_set_style_bg_opa(prev_btn, 0, 0);
	lv_obj_set_style_shadow_width(prev_btn, 0, 0);
	prev_icon = lv_image_create(prev_btn);
	lv_image_set_src(prev_icon, &icon_skip_back);
	lv_obj_add_style(prev_icon, &theme_style_icon, 0);
	lv_obj_center(prev_icon);

	lv_obj_add_event_cb(prev_btn, prev_btn_event_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_set_style_opa(prev_btn, LV_OPA_40, LV_STATE_DISABLED); // see apply_connecting()

	// Play/pause: a white disc, with the glyph carrying the colour.
	play_btn = lv_btn_create(player_controls_buttons);
	lv_obj_set_size(play_btn, 84, 84);
	theme_set_radius(play_btn, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_color(play_btn, lv_color_white(), 0); // repainted by set_over_cover
	lv_obj_set_style_bg_opa(play_btn, LV_OPA_COVER, 0);
	lv_obj_set_style_shadow_width(play_btn, 0, 0);
	lv_obj_add_event_cb(play_btn, play_btn_event_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_set_style_opa(play_btn, LV_OPA_40, LV_STATE_DISABLED);

	play_btn_icon = lv_image_create(play_btn);
	lv_obj_center(play_btn_icon);
	apply_playback_status(AUDIO_STATUS_STOPPED); // start on the play glyph

	lv_obj_t *next_btn = lv_btn_create(player_controls_buttons);
	next_btn_obj = next_btn;
	lv_obj_set_size(next_btn, 76, 76);
	lv_obj_set_style_bg_opa(next_btn, 0, 0);
	lv_obj_set_style_shadow_width(next_btn, 0, 0);
	next_icon = lv_image_create(next_btn);
	lv_image_set_src(next_icon, &icon_skip_forward);
	lv_obj_add_style(next_icon, &theme_style_icon, 0);
	lv_obj_center(next_icon);

	lv_obj_add_event_cb(next_btn, next_btn_event_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_set_style_opa(next_btn, LV_OPA_40, LV_STATE_DISABLED);

	// Album art: a square as wide as the screen, flush against the top edge
	// (this page hides the status bar, see switch_screen). The picture is
	// centre-cropped to fill it rather than letterboxed. Sizes were worked out
	// at the top of this function, before the controls were laid out.
	cover_panel = lv_obj_create(player_screen);
	// Dragging the artwork to the right pushes the player back off screen.
	player_sheet_attach_drag(cover_panel, false);
	// Studio stretches the panel down over the top of the controls, where the
	// taller shape of the track can reach: presses there go to the slider.
	lv_obj_set_adv_hittest(cover_panel, true);
	lv_obj_add_event_cb(cover_panel, cover_panel_hit_test_cb, LV_EVENT_HIT_TEST, NULL);
	lv_obj_set_size(cover_panel, cover_size, cover_size);
	lv_obj_align(cover_panel, LV_ALIGN_TOP_MID, 0, 0);
	lv_obj_set_style_bg_color(cover_panel, theme()->cover_bg, 0);
	lv_obj_set_style_border_width(cover_panel, 0, 0);
	theme_set_radius(cover_panel, 0, 0);
	lv_obj_set_style_pad_all(cover_panel, 0, 0);
	lv_obj_set_scrollable(cover_panel, false);

	// The live badge, top right over the artwork: the one thing that has to be
	// legible at a glance is that this is not a file being played but a
	// broadcast going past. Red because that is what a live indicator is, and
	// deliberately not the accent colour -- it says something about the
	// stream, not about the theme.
	live_badge = lv_label_create(cover_panel);
	lv_label_set_text(live_badge, tr("player_live"));
	lv_obj_set_style_text_font(live_badge, &font_ui_18, 0);
	lv_obj_set_style_text_color(live_badge, lv_color_white(), 0);
	lv_obj_set_style_bg_color(live_badge, lv_color_make(224, 27, 36), 0); // Adwaita red
	lv_obj_set_style_bg_opa(live_badge, LV_OPA_COVER, 0);
	theme_set_radius(live_badge, 6, 0);
	lv_obj_set_style_pad_hor(live_badge, 10, 0);
	lv_obj_set_style_pad_ver(live_badge, 5, 0);
	lv_obj_align(live_badge, LV_ALIGN_TOP_RIGHT, -top_right_badge_inset(), badge_top());
	lv_obj_set_hidden(live_badge, true);

	// The Qobuz mark, in the same corner and for the same reason: say where
	// what is playing comes from. It is the white-outlined image, legible even
	// over a black cover, and is not recoloured (theme_style_icon would turn
	// it into a solid square).
	qobuz_badge = lv_image_create(cover_panel);
	lv_image_set_src(qobuz_badge, &icon_qobuz_badge);
	lv_obj_align(qobuz_badge, LV_ALIGN_TOP_RIGHT, -top_right_badge_inset(), badge_top());
	lv_obj_set_hidden(qobuz_badge, true);

	// Same corner, same size: the marks replace each other instead of sitting
	// side by side, and update_qobuz_badge() decides which.
	tidal_badge = lv_image_create(cover_panel);
	lv_image_set_src(tidal_badge, &icon_tidal_badge);
	lv_obj_align(tidal_badge, LV_ALIGN_TOP_RIGHT, -top_right_badge_inset(), badge_top());
	lv_obj_set_hidden(tidal_badge, true);

	// The YouTube Music mark, on the back/lyrics button line at the right edge.
	ytm_badge = lv_image_create(cover_panel);
	lv_image_set_src(ytm_badge, &icon_ytm_badge);
	ytm_badge_place();
	lv_obj_set_hidden(ytm_badge, true);

	// And the podcast one, same corner and same size as the other two.
	podcast_badge = lv_image_create(cover_panel);
	lv_image_set_src(podcast_badge, &icon_podcast_badge);
	lv_obj_align(podcast_badge, LV_ALIGN_TOP_RIGHT, -top_right_badge_inset(), badge_top());
	lv_obj_set_hidden(podcast_badge, true);

	// Shown while there is no artwork for the current track.
	cover_placeholder_icon = lv_image_create(cover_panel);
	lv_image_set_src(cover_placeholder_icon, &icon_music_note);
	lv_obj_add_style(cover_placeholder_icon, &theme_style_text_dim, 0);
	lv_obj_set_style_image_recolor(cover_placeholder_icon, theme()->text_secondary, 0);
	lv_obj_set_style_image_recolor_opa(cover_placeholder_icon, LV_OPA_COVER, 0);
	lv_obj_center(cover_placeholder_icon);

	// Where the title and the star go in the alternative layout: two pills in
	// one bottom corner of the sleeve and a disc in the other. Built empty and
	// hidden; apply_layout() moves the real labels into them.
	//
	// Children of cover_panel so they sit on the sleeve and travel with it.
	// The column is what keeps the two pills stacked and both left-aligned
	// while each is only as wide as its own words.
	alt_text_col = lv_obj_create(cover_panel);
	lv_obj_remove_style_all(alt_text_col);
	lv_obj_set_size(alt_text_col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
	lv_obj_align(alt_text_col, LV_ALIGN_BOTTOM_LEFT, ALT_PAD, -ALT_PAD);
	lv_obj_set_flex_flow(alt_text_col, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(alt_text_col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
	lv_obj_set_style_pad_row(alt_text_col, 6, 0);
	lv_obj_set_scrollable(alt_text_col, false);
	lv_obj_set_hidden(alt_text_col, true);
	// None of this takes presses. A plain object is clickable the moment it is
	// made, and these lie on the artwork -- which is the surface the player is
	// dragged shut by. Left clickable they swallowed every gesture that began
	// on the title, so putting the player away by pushing it off the right of
	// the screen worked everywhere except on the words naming the track.
	lv_obj_set_clickable(alt_text_col, false);

	for (int i = 0; i < 2; i++) {
		lv_obj_t *pill = lv_obj_create(alt_text_col);
		lv_obj_remove_style_all(pill);
		theme_set_radius(pill, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
		lv_obj_set_style_pad_hor(pill, ALT_PILL_PAD_H, 0);
		lv_obj_set_style_pad_ver(pill, ALT_PILL_PAD_V, 0);
		lv_obj_set_size(pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
		// No shadow. There was one, to keep a pill from disappearing into a
		// patch of sleeve the same colour as itself -- but that was when the
		// fill was the sleeve's colour at full strength. It is now a dark
		// surface of fixed weight, which separates from artwork on its own, and
		// the shadow under it only made the pill look pasted on.
		lv_obj_set_scrollable(pill, false);
		lv_obj_set_clickable(pill, false);
		if (i == 0) {
			alt_title_pill = pill;
		} else {
			alt_artist_pill = pill;
		}
	}

	alt_fav_circle = lv_obj_create(cover_panel);
	lv_obj_remove_style_all(alt_fav_circle);
	lv_obj_set_size(alt_fav_circle, ALT_FAV_SIZE, ALT_FAV_SIZE);
	theme_set_radius(alt_fav_circle, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_opa(alt_fav_circle, LV_OPA_COVER, 0);
	lv_obj_align(alt_fav_circle, LV_ALIGN_BOTTOM_RIGHT, -ALT_PAD, -ALT_PAD);
	lv_obj_set_scrollable(alt_fav_circle, false);
	// Likewise: the star's own button is a child of this and takes its own
	// presses, so the disc around it has no reason to take any.
	lv_obj_set_clickable(alt_fav_circle, false);
	lv_obj_set_hidden(alt_fav_circle, true);

	// Dedicated crop around the sleeve alone: Alternate rounds its corners
	// without clipping the pills, star or source badges drawn over the panel.
	cover_art_clip = lv_obj_create(cover_panel);
	lv_obj_remove_style_all(cover_art_clip);
	lv_obj_set_pos(cover_art_clip, 0, 0);
	lv_obj_set_size(cover_art_clip, cover_size, cover_size);
	lv_obj_set_scrollable(cover_art_clip, false);
	lv_obj_set_clickable(cover_art_clip, false);
	lv_obj_set_style_bg_opa(cover_art_clip, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(cover_art_clip, 0, 0);
	lv_obj_set_style_pad_all(cover_art_clip, 0, 0);
	lv_obj_set_style_radius(cover_art_clip, 0, 0);
	lv_obj_set_style_clip_corner(cover_art_clip, false, 0);

	cover_img = lv_image_create(cover_art_clip);
	lv_obj_center(cover_img);
	lv_obj_set_hidden(cover_img, true);

	// The neighbour sleeve of a swipe drag, beside cover_img: hidden until
	// the neighbour's decode lands (neighbour_place), clipped by the wrapper.
	cover_next_img = lv_image_create(cover_art_clip);
	lv_obj_set_clickable(cover_next_img, false);
	lv_obj_set_hidden(cover_next_img, true);

	// ---------------------------------------------------------------------
	// Studio: the blurred sleeve behind the whole screen, and everything else
	// laid out over it.
	//
	// The background is a child of the page rather than of the artwork, so it
	// reaches under the controls as well; the panel that carries the rest is a
	// child of the artwork, so it travels with the sheet. Nothing on either
	// takes a press: the surface under them is what the player is pushed shut
	// by, and the buttons that do take presses are moved here from elsewhere.
	// ---------------------------------------------------------------------
	studio_bg = lv_image_create(player_screen);
	lv_obj_set_ignore_layout(studio_bg, true);
	lv_obj_set_size(studio_bg, cfg->screen_width, cfg->screen_height);
	lv_obj_set_pos(studio_bg, 0, 0);
	// COVER and not STRETCH: the blurred copy is asked for at the shape of the
	// screen, but between a change of arrangement and the picture that follows
	// it the one on hand is still the old shape, and stretching that is a
	// visibly squashed sleeve.
	lv_image_set_inner_align(studio_bg, LV_IMAGE_ALIGN_COVER);
	lv_obj_set_clickable(studio_bg, false);
	lv_obj_set_hidden(studio_bg, true);
	lv_obj_move_background(studio_bg);

	// The incoming Studio backdrop's layer, just over studio_bg: hidden
	// until a track change rides it in, below everything laid out after.
	studio_bg_next = lv_image_create(player_screen);
	lv_obj_set_ignore_layout(studio_bg_next, true);
	lv_obj_set_size(studio_bg_next, cfg->screen_width, cfg->screen_height);
	lv_obj_set_pos(studio_bg_next, 0, 0);
	lv_image_set_inner_align(studio_bg_next, LV_IMAGE_ALIGN_COVER);
	lv_obj_set_clickable(studio_bg_next, false);
	lv_obj_set_style_opa(studio_bg_next, LV_OPA_TRANSP, 0);
	lv_obj_set_hidden(studio_bg_next, true);
	lv_obj_move_to_index(studio_bg_next, lv_obj_get_index(studio_bg) + 1);

	studio_box_w = cover_size;
	studio_box_h = (int)cfg->screen_height - STUDIO_CONTROLS_H - 2 * (menu_gap - PLAYER_MENU_GAP);
	if (studio_box_h < cover_size) {
		studio_box_h = cover_size;
	}
	studio_box = lv_obj_create(cover_panel);
	lv_obj_remove_style_all(studio_box);
	lv_obj_set_size(studio_box, studio_box_w, studio_box_h);
	lv_obj_set_pos(studio_box, 0, 0);
	lv_obj_set_scrollable(studio_box, false);
	lv_obj_set_clickable(studio_box, false);
	lv_obj_set_hidden(studio_box, true);

	studio_head = lv_obj_create(studio_box);
	lv_obj_remove_style_all(studio_head);
	lv_obj_set_size(studio_head, cover_size - 2 * STUDIO_MARGIN, STUDIO_HEAD_H);
	lv_obj_set_scrollable(studio_head, false);
	lv_obj_set_clickable(studio_head, false);

	// Centred in the head and not filling it: the ellipsis sits at the right
	// edge and the chevron at the left, and the two names have to stop before
	// they reach either -- on both sides, or a long title would be centred
	// against one of them.
	studio_text_col = lv_obj_create(studio_head);
	lv_obj_remove_style_all(studio_text_col);
	lv_obj_set_size(studio_text_col, cover_size - 2 * STUDIO_MARGIN - 2 * 68, LV_SIZE_CONTENT);
	lv_obj_align(studio_text_col, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_flex_flow(studio_text_col, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(studio_text_col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_row(studio_text_col, 4, 0);
	lv_obj_set_style_text_align(studio_text_col, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_scrollable(studio_text_col, false);
	lv_obj_set_clickable(studio_text_col, false);

	// The sleeve at whatever size studio_place() settles on. The picture is
	// decoded at the width of the screen for the standard arrangement, so it is
	// scaled down here rather than decoded twice.
	studio_cover = lv_image_create(studio_box);
	lv_obj_set_ignore_layout(studio_cover, true);
	lv_image_set_inner_align(studio_cover, LV_IMAGE_ALIGN_STRETCH);
	lv_obj_set_clickable(studio_cover, false);

	// The neighbour sleeve of a swipe drag in Studio, at the same square:
	// hidden until its decode lands (neighbour_place).
	studio_cover_next = lv_image_create(studio_box);
	lv_obj_set_ignore_layout(studio_cover_next, true);
	lv_image_set_inner_align(studio_cover_next, LV_IMAGE_ALIGN_STRETCH);
	lv_obj_set_clickable(studio_cover_next, false);
	lv_obj_set_hidden(studio_cover_next, true);

	// What stands in the sleeve's place when the track has no artwork: the same
	// surface and the same mark the full-width cover panel uses, at the size
	// this arrangement gives the sleeve.
	studio_empty = lv_obj_create(studio_box);
	lv_obj_set_ignore_layout(studio_empty, true);
	lv_obj_add_style(studio_empty, &theme_style_panel, 0);
	lv_obj_set_style_border_width(studio_empty, 0, 0);
	theme_set_radius(studio_empty, 8, 0);
	lv_obj_set_scrollable(studio_empty, false);
	lv_obj_set_clickable(studio_empty, false);
	lv_obj_set_hidden(studio_empty, true);

	studio_empty_icon = lv_image_create(studio_empty);
	lv_obj_set_style_image_recolor_opa(studio_empty_icon, LV_OPA_COVER, 0);
	lv_obj_center(studio_empty_icon);
	lv_obj_set_clickable(studio_empty_icon, false);

	studio_quality = lv_obj_create(studio_box);
	lv_obj_remove_style_all(studio_quality);
	lv_obj_set_flex_flow(studio_quality, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(studio_quality, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(studio_quality, 8, 0);
	lv_obj_set_scrollable(studio_quality, false);
	lv_obj_set_clickable(studio_quality, false);

	// No theme_style_icon here: the four quality marks carry their own colours,
	// which is how the track lists draw them, and a recolour to the text colour
	// flattens all four into the same grey glyph.
	studio_quality_icon = lv_image_create(studio_quality);

	lyrics_build();

	// Last, so it is above the artwork: an invisible strip exactly where the
	// status bar would be, owning the pull-down that opens the control centre.
	lv_obj_t *panel_edge_obj = panel_edge = lv_obj_create(player_screen);
	lv_obj_remove_style_all(panel_edge_obj);
	lv_obj_set_size(panel_edge_obj, cfg->screen_width, cfg->top_bar_height);
	lv_obj_set_pos(panel_edge_obj, 0, 0);
	lv_obj_set_scrollable(panel_edge_obj, false);
	lv_obj_set_clickable(panel_edge_obj, true);
	lv_obj_add_event_cb(panel_edge_obj, panel_edge_drag_cb, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(panel_edge_obj, panel_edge_drag_cb, LV_EVENT_PRESSING, NULL);
	lv_obj_add_event_cb(panel_edge_obj, panel_edge_drag_cb, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(panel_edge_obj, panel_edge_drag_cb, LV_EVENT_PRESS_LOST, NULL);
	lv_obj_move_foreground(panel_edge_obj);

	queue_btn = lv_btn_create(player_screen);
	lv_obj_set_ignore_layout(queue_btn, true);
	lv_obj_set_size(queue_btn, PLAYER_QUEUE_BTN_SIZE, PLAYER_QUEUE_BTN_SIZE);
	lv_obj_set_style_bg_opa(queue_btn, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(queue_btn, 0, 0);
	lv_obj_set_style_shadow_width(queue_btn, 0, 0);
	lv_obj_set_style_pad_all(queue_btn, 0, 0);
	lv_obj_set_ext_click_area(queue_btn, 0);
	lv_obj_add_event_cb(queue_btn, queue_btn_event_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_set_hidden(queue_btn, true);
	queue_btn_icon = lv_image_create(queue_btn);
	lv_image_set_src(queue_btn_icon, &icon_list_queue);
	lv_obj_add_style(queue_btn_icon, &theme_style_icon, 0);
	lv_obj_center(queue_btn_icon);
	lv_obj_move_foreground(queue_btn);
	queue_btn_sync();

	lv_obj_add_event_cb(player_screen, player_swipe_cb, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(player_screen, player_swipe_cb, LV_EVENT_PRESSING, NULL);
	lv_obj_add_event_cb(player_screen, player_swipe_cb, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(player_screen, player_swipe_cb, LV_EVENT_PRESS_LOST, NULL);
	gesture_bubble_tree(cover_panel);
	gesture_bubble_tree(player_menu);

	// The backdrop over a loaded cover is always the dark treatment -- same
	// look in both themes; only the no-cover panel follows the theme.
	cover_set_backdrop_light(false);

	// The status bar over the player, as it was left.
	bar_height = (int)cfg->top_bar_height;
	player_set_statusbar_always(config_get_int("screen", "statusbar_always", 0) != 0);

	// Whichever arrangement was left selected, now that every widget it moves
	// exists.
	int saved = (int)config_get_int("screen", "player_layout_alt", 0);
	layout_choice = (saved == (int)PLAYER_LAYOUT_ALTERNATIVE)	? PLAYER_LAYOUT_ALTERNATIVE
					: (saved == (int)PLAYER_LAYOUT_STUDIO)		? PLAYER_LAYOUT_STUDIO
					: (saved == (int)PLAYER_LAYOUT_METRO)		? PLAYER_LAYOUT_METRO
																: PLAYER_LAYOUT_STANDARD;
	// Metro theme means the Metro player; not saved, so another theme keeps
	// the selected layout and a non-Standard choice stands.
	if (theme_is_metro() && layout_choice == PLAYER_LAYOUT_STANDARD) {
		layout_choice = PLAYER_LAYOUT_METRO;
	}
	cover_accent = config_get_bool("screen", "cover_accent", false);
	swipe_gestures = config_get_bool("screen", "player_swipe_gestures", false);
	theme_set_cover_accent_enabled(cover_accent);
	layout_alt_now = false; // apply_layout() below puts the standard one up first
	layout_studio_now = false;
	layout_metro_now = false;
	apply_layout();

	theme_register_refresh(player_refresh_theme);
	metro_player_apply(); // the Metro dress, if Metro layout is the one saved
}


