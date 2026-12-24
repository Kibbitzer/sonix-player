#ifndef YTMDL_H
#define YTMDL_H

#include <stdbool.h>
#include <stddef.h>

#include "src/system/streaming/ytm.h"

// YouTube Music downloads to the card, in the library tree:
//
//   <sd_root>/Music/YouTube/<Artist>/<Year> - <Album>/<NN> - <Title>.<ext>
//
// Tags and cover are embedded in the audio file (Ogg/Opus comments or an
// ID3v2.4 tag), never written as sidecars. The library scanner is not called
// here: the next scan/detect-changes indexes the new files.
//
// Files are first written to a hidden .<name>.part in the destination folder
// and renamed when complete. A downloaded file is reused from ytmcache.h
// (Range fetch, remux, growfile and the shared streamturn) and copied out of
// that cache; the extension is the real cached suffix, so the manifest wins
// over the configured quality.
//
// Up to YTMDL_QUEUE_MAX jobs wait in a fixed queue, served by one detached
// worker thread (256 KB stack, low priority). Album and playlist jobs are
// expanded page by page inside that worker so the caller never blocks.

#define YTMDL_QUEUE_MAX 256
#define YTMDL_PATH_MAX 1024

typedef enum {
	YTMDL_IDLE = 0,
	YTMDL_RUNNING,
	YTMDL_DONE,
	YTMDL_FAILED,
} ytmdl_state_t;

typedef struct {
	ytmdl_state_t state;
	int queued; // jobs still waiting (a collection counts as one)
	int total;	// tracks accepted, including expanded collection tracks
	int done;
	int failed;
	char current[YTM_TITLE_MAX];
	char last_path[YTMDL_PATH_MAX];
} ytmdl_status_t;

// Destination card root. NULL or empty uses storage_sd_root().
void ytmdl_set_root(const char *sd_root);

// Queue one track, or the tracks of an album/playlist (paged inside the
// worker). False when the queue is full or there is no card.
bool ytmdl_enqueue_track(const ytm_track_t *track);
bool ytmdl_enqueue_album(const char *album_id);
bool ytmdl_enqueue_playlist(const char *playlist_id);

// Rebuilds the track from a YouTube Music cache file and its sidecar: the id
// from the file name, the tags and album id from the sidecar (through
// metadata_read), the duration when this session still remembers it. Used by
// the player menu to queue the track that is playing. False when `path` is
// not a cache track.
bool ytmdl_track_from_path(const char *path, ytm_track_t *out);

// True while the track is waiting in the download queue or being written.
bool ytmdl_track_pending(long track_id);

// True when a finished copy of the track is already in the library tree,
// found by the artist/album/title names the downloader would write. Reads the
// card only; no network.
bool ytmdl_track_saved(const ytm_track_t *track);

void ytmdl_status(ytmdl_status_t *out);

// Back to YTMDL_IDLE after a finished, failed or stopped batch was reported.
void ytmdl_acknowledge(void);

bool ytmdl_busy(void);

// FAT32-safe component: forbidden and control characters become '_', leading
// and trailing spaces/dots are trimmed, output is cut at 120 bytes on a UTF-8
// boundary, and empty becomes `fallback`.
void ytmdl_sanitize(const char *src, const char *fallback, char *out, size_t size);

// Builds the destination path for `track` with the given year and extension.
// year 0 omits "Year - "; track number 0 omits "NN - ". False when there is no
// card or the path does not fit.
bool ytmdl_track_path(const ytm_track_t *track, int year, const char *ext, char *out, size_t size);

#endif /* YTMDL_H */
