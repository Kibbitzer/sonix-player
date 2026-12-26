#ifndef SLEEVES_H
#define SLEEVES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "src/gui/nowplaying/flow.h"

// Packed 164 px side covers for Cover Flow, and the background album-row
// reader. Each album's 164 px thumbnail is packed to a quarter of a RGB565
// square (4x4 blocks, two colours and two bits a pixel, column-major), written
// to <root>/.local/sleeves with one index entry in <root>/.local/sleeves-index.
// A frame reads the covers it needs from a bounded 32-record RAM cache, so a
// side cover can change on every frame without touching the decoder.

#define SLEEVES_SIDE FLOW_PACK_SIDE
#define SLEEVES_RECORD (8 + FLOW_PACK_BYTES)
#define SLEEVES_CACHE 32

typedef struct {
	const char *album;
	uint64_t version;
} sleeves_prefetch_t;

// One 20-album window read from the library. Kept here so the window
// collection can be exercised without a card: every accepted row has its own
// slot, never overwriting the one before it.
#define SLEEVES_WINDOW 20
typedef struct {
	char name[192];
	char path[512];
} sleeves_window_row_t;
typedef struct {
	sleeves_window_row_t rows[SLEEVES_WINDOW];
	int written;
} sleeves_window_t;
void sleeves_window_reset(sleeves_window_t *w);
bool sleeves_window_add(sleeves_window_t *w, const char *name, const char *path);

// Starts the nice-10 background worker (row reader + packer). Safe to call
// more than once.
void sleeves_start(void);

// Sets the card root (the same base as cover_set_cache_dir). NULL reads the
// base back from cover_cache_root().
void sleeves_set_cache_dir(const char *root);

// Tells the worker whether Cover Flow is under way: the row reader and packer
// pause while it is, so the frame keeps the card and the processor.
void sleeves_set_motion(bool fast);

// Where the row is now: the packer starts its next pass from here.
void sleeves_set_here(int index);

// Album rows read by the background reader, 20 at a time, for every album;
// pauses on fast motion. `revision` changes whenever the set of rows or any
// row's artwork version changes.
bool sleeves_rows_ready(void);
int sleeves_rows_revision(void);
int sleeves_row_count(void);
bool sleeves_row_at(int index, char *name, size_t name_size, char *path, size_t path_size, uint64_t *version);

// A stamp that changes when the album's source or its folder cover files do.
uint64_t sleeves_path_version(const char *path);

// Packs pixels (w x h RGB565, stride in pixels) under `album`, versioned by
// `version`, and writes it to the cache. Used by the packer and the tests.
bool sleeves_put(const char *album, uint64_t version, const uint16_t *pixels, int w, int h, int stride);

// A packed cover for `album` if the index holds exactly `version` (and the
// record header matches the album). The pointer lives in the bounded LRU
// until evicted by later draws. / `w`,`h` are the picture's own shape (164).
bool sleeves_get(const char *album, uint64_t version, const uint8_t **packed, int *w, int *h);

// True when the index has any place for `album` (any version).
bool sleeves_has(const char *album);

// Asks the kernel to read these albums' packed records ahead; contiguous
// records in the file are asked for as one range.
void sleeves_prefetch(const sleeves_prefetch_t *wants, int n);

// Drops the RAM records (the files and index stay).
void sleeves_drop_cache(void);

#endif /* SLEEVES_H */
