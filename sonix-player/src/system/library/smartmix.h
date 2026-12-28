#ifndef SMARTMIX_H
#define SMARTMIX_H

#include <stdbool.h>
#include <stddef.h>

// Offline Smart Mix: deterministic 10..30-track local mix around a seed track
// using only the library index (same genre/artist/album/year first, then the
// rest of the library), deduplicated and capped for large libraries.

#define SMARTMIX_PATH_MAX 512
#define SMARTMIX_WANT_DEFAULT 20
#define SMARTMIX_WANT_MIN 10
#define SMARTMIX_WANT_MAX 30
#define SMARTMIX_MAX SMARTMIX_WANT_MAX
#define SMARTMIX_POOL_MAX 1024

// Builds up to `want` paths (clamped to 10..30) into out (each SMARTMIX_PATH_MAX
// bytes), excluding the seed path. `seed` selects the deterministic shuffle.
// Returns the number of tracks written (0 when the library has no other track).
int smartmix_build(const char *seed_path, int want, unsigned seed, char out[][SMARTMIX_PATH_MAX], int max_out);

// Same, with an optional cancellation check polled while reading the index.
// Returns 0 when cancelled.
typedef bool (*smartmix_cancel_fn)(void *user);
int smartmix_build_cancellable(const char *seed_path, int want, unsigned seed, char out[][SMARTMIX_PATH_MAX],
							   int max_out, smartmix_cancel_fn cancelled, void *cancel_user);

// Deterministic Fisher-Yates over a path array; exposed for host tests.
void smartmix_shuffle(char (*paths)[SMARTMIX_PATH_MAX], int count, unsigned seed);

// Smart Mix job state machine. Cancel and commit race through a single CAS from
// WORKING: cancel before commit wins and blocks the save; commit first makes a
// later cancel a no-op so the save is reported instead of silently hidden.
enum { SMARTMIX_STATE_WORKING, SMARTMIX_STATE_CANCELLED, SMARTMIX_STATE_COMMITTING };
bool smartmix_state_cancel(int *state);
bool smartmix_state_begin_commit(int *state);
bool smartmix_state_cancelled(const int *state);

#endif
