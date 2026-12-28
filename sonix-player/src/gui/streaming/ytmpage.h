#ifndef YTMPAGE_H
#define YTMPAGE_H

#include <stdbool.h>
#include <stdint.h>

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// The YouTube Music pages: the main one, login, search and the results list (a single
// list, reused for tracks, albums, artists and playlists).
void ytmpage_init(gui_config_t *cfg);

// The main page, for the streaming grid.
extern lv_obj_t *ytm_screen;

// Opens the track list of a YouTube Music album from outside: the player's "show album"
// when what is playing came from YouTube Music. False when it cannot be done (missing
// id). Needs no sign-in: album pages are public.
bool ytmpage_open_album(const char *album_id, const char *title);

// Searches YouTube Music for `query` ("artist title") and plays the first
// track it finds, followed by YouTube Music's mix for it; the player opens when
// the music starts. Needs no sign-in. False when there is nothing to search for.
bool ytmpage_play_search(const char *query);

// The list page, for callers that need to know where back leads.
extern lv_obj_t *ytm_list_screen;

// "Can this file be played right now?", for the queue. ytmpage_init()
// registers it itself with device_state_add_prepare_cb(); it is declared here
// because it is defined elsewhere in the file than where it is registered.
bool ytmpage_prepare_track(const char *path);

// Album saved-state cache: the saved-file count is scanned only when the
// album's queue record changes (done/failed/stopped/cleared/removed), never on
// the one-second status timer.
static inline uint32_t ytm_album_job_sig(bool has_job, long long id, int state) {
	if (!has_job) {
		return 0;
	}
	uint32_t h = 2166136261u;
	h ^= (uint32_t)(id ^ (id >> 32));
	h *= 16777619u;
	h ^= (uint32_t)state;
	h *= 16777619u;
	return h ? h : 1u;
}

static inline bool ytm_album_saved_cache_needs_scan(uint32_t *last_sig, uint32_t sig) {
	if (!last_sig || *last_sig == sig) {
		return false;
	}
	*last_sig = sig;
	return true;
}

#endif /* YTMPAGE_H */
