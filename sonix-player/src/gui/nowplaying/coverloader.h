#ifndef COVERLOADER_H
#define COVERLOADER_H

#include <stdbool.h>

#include "src/gui/nowplaying/cover.h"

// Artwork loading, off the UI thread.
//
// Decoding a cover takes anything from a fraction of a second to several on
// this hardware, so it must never happen on the interface thread: LVGL would
// sit there until the JPEG came back, and scrolling only makes it worse
// because every newly visible row queues another decode.
//
// Requests go to a worker thread, the interface carries on drawing, and the
// finished picture is collected on the next timer tick.
//
// Requests are addressed by slot rather than by handle. A list has a fixed
// number of rows, each row is one slot, and asking a slot for something new
// abandons whatever it was waiting for -- which is exactly what scrolling does.

// Browser rows use slots 0..9; the library index pages (medialist.c) use
// 12..23 for the name lists and 24..35 for the track lists; the search page
// takes 36..59 -- its twelve track hits and twelve album hits; the audiobook
// list takes 60..71 for its twelve rows; one artist's records take 72..83; the
// album carousel takes 84..89; and the cover at the head of an album's tracks
// takes 90; the podcasts on the card take 91..102 for their twelve rows, 103
// for the cover at the head of one of them and 104..107 for the episodes being
// listened to; the control centre's now-playing cover takes 108; and the cover
// grid screensaver takes 109..172, one slot per grid cell; the extra rows a
// column grid adds past the first dozen take 173..188 on the name lists and
// 189..204 on one artist's records; the playlists' grid takes 205..216; the
// main-menu text backdrop takes 217..221; and the iPod CoverFlow takes 222..230
// -- so the pools never trample each other's requests.
#define COVERLOADER_SLOTS 279
// Sleeves/Cover Flow sharp requests: 48 slots used as a pool by the carousel, ranked
// nearest-first. They never block the player's own artwork and pause on fast motion.
#define COVERLOADER_FLOW_BASE 231
#define COVERLOADER_FLOW_COUNT 48
#define COVERLOADER_IPOD_BASE 222
#define COVERLOADER_IPOD_COUNT 9
#define COVERLOADER_QUICKPANEL 108
#define COVERLOADER_GRID_BASE 109
#define COVERLOADER_GRID_COUNT 64
#define COVERLOADER_NAMES_EXTRA_BASE 173
#define COVERLOADER_NAMES_EXTRA_COUNT 16
#define COVERLOADER_ARTIST_ALBUMS_EXTRA_BASE 189
#define COVERLOADER_ARTIST_ALBUMS_EXTRA_COUNT 16
#define COVERLOADER_PLAYLISTS_BASE 205
#define COVERLOADER_PLAYLISTS_COUNT 12
#define COVERLOADER_HOME_BASE 217
#define COVERLOADER_HOME_COUNT 5
#define COVERLOADER_SEARCH_BASE 36
#define COVERLOADER_SEARCH_COUNT 24
#define COVERLOADER_AUDIOBOOKS_BASE 60

// The album carousel's six places take 84..89 -- five that can be seen and one
// that is always just off an edge, because the column scrolls through the
// positions in between and not only from one record to the next. It asks for
// bigger pictures than any list does -- 210 px against the lists' 72 -- but
// never more than six at a time, and only while its page is the one on screen.
// The cover grid at two columns asks for the same size, so the two share one
// thumbnail per album on the card.
#define COVERLOADER_COVERFLOW_BASE 84
#define COVERLOADER_COVERFLOW_SIZE 210

// The big cover above an album's tracks, when the album page is laid out with
// one (Music > Library). One picture, the size of most of the
// screen's width.
#define COVERLOADER_ALBUM_HEAD 90

// Starts the worker. Safe to call more than once.
void coverloader_start(void);

// Asks for the artwork of `path` at `size` pixels, for `slot`. Returns
// immediately. Any earlier request on this slot is abandoned.
void coverloader_request(int slot, const char *path, int size);

// One batch for the rows of a list window, already ordered: visible rows from
// top to bottom first, then the neighbours around them. A new call starts an
// epoch: pending requests of the previous window that are not in this one are
// abandoned, and repeated sources are coalesced by the worker. Entries that
// already have a pending or finished result for the same source/size stay put.
void coverloader_request_list_window(const int *slots, const char *const *paths, int size, int count);

// Pauses list, background and warm jobs while the player changes track, so the
// transition's own artwork preview/cover is never behind them. Player,
// neighbour and the id question still run.
void coverloader_set_transition(bool active);

// The same, but a low-resolution cached thumbnail (if one exists) is handed
// over first through coverloader_take_preview() while the sharp picture is
// made; the final answer still arrives through coverloader_take().
void coverloader_request_preview(int slot, const char *path, int size);

// Collects a cached low-resolution preview for a request_preview() slot, if
// one was found. The final picture still comes through coverloader_take().
bool coverloader_take_preview(int slot, cover_image_t *out);

// Cover Flow's own pool of sharp requests: `rank` is the draw priority (0 is
// the album under the eye, larger numbers are further away). The worker takes
// the lowest rank first, and never while fast motion is in progress.
void coverloader_request_flow(int slot, const char *path, int size, int rank);
void coverloader_set_flow_motion(bool fast);

// Marks a slot as the one the user is looking at: the worker picks it before
// any other slot waiting. Coverflow asks for the record nearest the middle, so
// the sleeve under the eye arrives before the ones being scrolled past. A
// preference only: an idle slot is simply ignored.
void coverloader_prioritize(int slot);

// Puts `path` at the front of the background warm-up queue: the playing track,
// its neighbours, or a row the user is looking at. The walk over every album
// still runs behind it, one album at a time, only when no visible job waits.
void coverloader_warm_prefer(const char *path);

// The same, with the picture made from the player's own cover of the file at
// player_w x player_h and scaled to `size` (cover_load_shared): the player's
// table of covers serves it, and is filled by it. What an album's head asks
// with.
void coverloader_request_shared(int slot, const char *path, int size, int player_w, int player_h);

// The quickpanel's album-art card background at out_w x out_h, built on the
// worker from the player's shared cover of `path` (one decode, no duplicate;
// cover_build_art_card). Collected with coverloader_take().
void coverloader_request_quickpanel_art(int slot, const char *path, int player_w, int player_h, int out_w,
										int out_h);

// Forgets the slot: anything pending is abandoned and anything already decoded
// for it is freed.
void coverloader_release(int slot);

// Collects a finished image. Returns false while the worker is still busy, or
// if there was no artwork. `found` says which of the two it was, so a caller
// can stop asking.
bool coverloader_take(int slot, cover_image_t *out, bool *finished);

// ---------------------------------------------------------------------------
// The player's artwork -- the big cover and its blurred backdrop.
//
// A track change means megabytes read off the card, a full JPEG decode and two
// blur passes, which on the X1600E is seconds of work -- and track changes also
// happen on their own when a song ends, so it can never be done on the UI
// thread.
//
// One job, newest wins: asking again abandons whatever was in flight.
// ---------------------------------------------------------------------------

// Asks for the playing track's cover (cover_w x cover_h, CONTAIN) and blurred
// backdrop (backdrop_w x backdrop_h). A backdrop size of 0 asks for none:
// the cover still loads and the backdrop comes back empty (Metro). Returns
// immediately.
void coverloader_request_player(const char *path, int cover_w, int cover_h, int backdrop_w, int backdrop_h);
// Abandons the player request in flight and frees anything already decoded
// for it (a neighbour promotion already supplied the pair).
void coverloader_release_player(void);

// Collects the staged result. The cover (or the news that there is none) comes
// first with `finished` false while the backdrop is still being built; the
// following call returns the backdrop alone with `finished` true. If both were
// ready together they arrive in one call. `finished` goes true exactly once per
// request; the return value says whether the cover was handed over this time.
// The backdrop can be empty even when the cover is not.
bool coverloader_take_player(cover_image_t *cover, cover_image_t *backdrop, bool *finished);

// Collects the quick preview made from a cached thumbnail while the full
// player cover/backdrop are still decoding. Does not finish the request: the
// full pair still arrives through coverloader_take_player().
bool coverloader_take_player_preview(cover_image_t *out);

// Asks only WHAT the artwork of `path` is, without decoding any of it: the
// answer is cover_source_id()'s number, and the player compares it with the one
// it already has on screen. A track whose picture is the one already up costs
// this and nothing else -- no decode, no resample, no blur,
// and a cover that does not blink.
//
// Its own job, not a mode of the one above: the two are asked in sequence for
// the same track, and a job that could be either would have the second request
// cancel the first.
void coverloader_request_player_id(const char *path);

// Collects that answer. `finished` goes true exactly once per request; `id` is
// 0 when the track has no artwork at all.
bool coverloader_take_player_id(uint64_t *id, bool *finished);

// Makes the player's cover of `path` at cover_w x cover_h and derives its
// thumbnails in one decode (cover_prefetch_player()), for the track likely to
// come next. Nothing comes back. After visible list rows, before saver/warm: a
// newer request replaces the oldest idle slot, and the same source is deduped.
void coverloader_prefetch_player(const char *path, int cover_w, int cover_h);

// Drops pending next/previous prefetch guesses (a track change makes them
// obsolete). A decode already in flight finishes into the cache and is kept.
void coverloader_discard_prefetch(void);

// The neighbour a swipe is heading to (next or previous track): its cover
// and blurred backdrop, asked for once when a horizontal drag engages and
// collected while the finger is still down, so the incoming sleeve and its
// backdrop can ride in beside the outgoing one. Its own job, like the
// player's: behind the player's own artwork in priority, ahead of every
// list thumbnail, newest request wins and a release abandons the rest.
void coverloader_request_player_neighbour(const char *path, int cover_w, int cover_h, int backdrop_w, int backdrop_h);
// Same staged take as coverloader_take_player(): cover first, backdrop after.
bool coverloader_take_player_neighbour(cover_image_t *cover, cover_image_t *backdrop, bool *finished);
bool coverloader_take_player_neighbour_preview(cover_image_t *out);
void coverloader_release_player_neighbour(void);

// ---------------------------------------------------------------------------
// The screensaver's photograph -- the full-screen picture and the blurred block
// over its lower part.
//
// Same job, same reason. The wake hook runs with the panel still blank and the
// interface thread waiting, so nothing may be decoded there: the picture is
// asked for while the screen is dark and collected at the wake, leaving the
// wake itself a pointer swap.
// ---------------------------------------------------------------------------

// Asks for `path` at w x h and its blurred strip at strip_w x strip_h. Returns
// immediately; any earlier screensaver request is abandoned.
void coverloader_request_screensaver(const char *path, int w, int h, int strip_w, int strip_h);

// Collects the finished pair. `finished` goes true exactly once per request.
bool coverloader_take_screensaver(cover_image_t *image, cover_image_t *strip, bool *finished);

// Abandons anything in flight and frees anything already decoded for it.
void coverloader_release_screensaver(void);

// ---------------------------------------------------------------------------
// The album paths the cover grid layers over the screen.
//
// Enumerating a large library walks the album table and takes long enough to
// stall the interface, so it happens on the worker too. A bounded sample is
// kept (reservoir sampling over every album), which is all the tile pool can
// show at once anyway. The caller owns the result and copies it out.
// ---------------------------------------------------------------------------
#define COVERLOADER_ALBUM_PATHS_MAX 96
#define COVERLOADER_ALBUM_PATH_LEN 512

// Asks the worker for a bounded sample of album representative tracks. Returns
// immediately; any earlier request is abandoned.
void coverloader_request_album_paths(void);

// Collects a finished list. Returns false while the worker is still busy; on
// true, *count is the number of paths (0..max_paths) copied to out.
bool coverloader_take_album_paths(char out[][COVERLOADER_ALBUM_PATH_LEN], int max_paths, int *count, bool *finished);

#endif /* COVERLOADER_H */
