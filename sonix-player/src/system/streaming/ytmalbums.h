#ifndef YTMALBUMS_H
#define YTMALBUMS_H

#include <stdbool.h>
#include <stddef.h>

#include "src/system/streaming/ytm.h"

// Album favourites, kept on the device.
//
// YouTube Data API v3 has no saved-albums endpoint, so album favourites cannot
// live on the account. This is the local list, stored in an SQLite database
// beside the settings (or at SONIX_YTM_ALBUMS when set) and mirrored in memory
// for the UI. The id (MPREb_...) is the key; the rest is what the lists need to
// draw offline.
//
// A cap because the list stays in memory for the life of the process, as with
// the followed podcasts.

#define YTMALBUMS_MAX 200

// Sets the database path and reloads from disk. NULL or empty derives the path
// from SONIX_YTM_ALBUMS or config_path(); with neither the list stays in memory
// for this session only.
bool ytmalbums_init(const char *path);

int ytmalbums_list(int offset, ytm_album_t *out, int max);
bool ytmalbums_contains(const char *album_id);

// Adds or updates the album. The entry keeps its place when it already exists;
// missing fields of a new record never overwrite the stored ones.
bool ytmalbums_add(const ytm_album_t *album);
bool ytmalbums_remove(const char *album_id);

#endif /* YTMALBUMS_H */
