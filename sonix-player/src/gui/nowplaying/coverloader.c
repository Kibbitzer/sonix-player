#include "coverloader.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "src/system/device/power.h"
#include "src/system/core/utils.h"
#include "src/system/library/library.h"

// One slot's worth of state. `generation` is what makes abandoning safe: the
// worker records the generation it started with and throws its result away if
// the slot has been asked for something else in the meantime.
typedef struct {
	char path[512];
	int size;
	// Above zero: the picture is made from the player's cover at this size
	// (cover_load_shared) rather than as a list thumbnail.
	int share_w, share_h;
	// Above zero: build the quickpanel's album-art card background at this
	// size from that shared cover instead of returning a square thumbnail.
	int art_w, art_h;

	uint32_t generation; // bumped by every request and every release
	uint32_t running_generation; // generation the in-flight decode started with
	bool pending;		 // asked for, not started
	bool running;		 // the worker is on it now
	bool flow;			 // Cover Flow's sharp request pool
	int rank;			 // lower is picked first
	bool list_window; // part of the active medialist window batch
	int list_order;	  // 0.. top-to-bottom, then neighbours

	bool done;	// a result is waiting to be collected
	bool found; // ... and whether that result is a picture or "no artwork"
	bool want_preview;
	bool preview_phase; // this pass only looks for a cached preview; sharp load follows
	bool preview_done;
	cover_image_t preview;
	cover_image_t image;
} slot_t;

static slot_t slots[COVERLOADER_SLOTS];

// One file, two pictures out of a single decode: the player's cover and its
// blurred backdrop, or the screensaver's photograph and the blurred block over
// its lower part. Same shape and same generation discipline as the slots; the
// only difference between the two is which loader turns the file into the pair.
typedef struct {
	char path[512];
	int first_w, first_h;
	int second_w, second_h;

	uint32_t generation;
	bool pending;
	bool running;

	bool done;
	bool found;
	bool cover_done;  // the first image is ready before the backdrop
	bool cover_taken; // ... and has already been handed over
	cover_image_t first;
	cover_image_t second;
	// The player's quick preview: a cached thumbnail scaled to the cover box,
	// handed over while the full decode and backdrop are still being made.
	bool preview_done;
	cover_image_t preview;
} dual_job_t;

typedef bool (*dual_loader_t)(const char *path, int w, int h, cover_image_t *first_out, int second_w,
							  int second_h, cover_image_t *second_out);

// The "what is it" job: the same newest-wins discipline as the others, with
// one number for an answer instead of two pictures.
//
// It has a thread of its own (id_worker). The player keeps the last track's
// cover up until this answer comes, so that a record's next track does not
// blink to the placeholder and back; behind a decode already running on the
// other thread -- the next track's cover being made ahead, a list thumbnail --
// the answer took as long as that decode, and the last track's cover stayed
// over the new track's title for all of it.
typedef struct {
	char path[512];
	uint32_t generation;
	bool pending;
	bool running;
	bool done;
	uint64_t id;
} id_job_t;

static id_job_t player_id_job;

// The next/previous track's cover and thumbnails, made in one decode and kept
// in the cache. Only the two neighbours are kept; a newer request replaces the
// oldest waiting one. Generation cancels work discarded before it ran.
#define PREFETCH_MAX 2
static struct {
	char path[512];
	int w, h;
	uint32_t generation;
	bool pending;
	bool running;
} prefetch_jobs[PREFETCH_MAX];
static const int prefetch_preview_sizes[] = {210, 164, 256, 72, 134, 64};

static dual_job_t player_job;
static dual_job_t neighbour_job;
static dual_job_t saver_job;

// The cover grid's album list: one bounded sample of album representative
// tracks, collected in one piece. The paths stay in the job until taken, so
// nothing is allocated per album or freed on the worker side.
typedef struct {
	bool pending;
	bool running;
	bool done;
	uint32_t generation;
	int count;
	char paths[COVERLOADER_ALBUM_PATHS_MAX][COVERLOADER_ALBUM_PATH_LEN];
} album_job_t;

static album_job_t album_job;

// Background warm-up of every album's common thumbnails. The walk itself runs
// on the worker, one album at a time and only when no visible/player job is
// waiting. Preferred paths (the playing track, its neighbours, visible rows)
// go before the walk.
#define WARM_PREFER_MAX 16
static const int warm_sizes[] = {256, 210, 164, 134, 72, 64};
static struct {
	bool started;
	char prefer[WARM_PREFER_MAX][512];
	int n_prefer;
} warm;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wakeup = PTHREAD_COND_INITIALIZER;
static pthread_cond_t id_wakeup = PTHREAD_COND_INITIALIZER;
// Only when id_worker could not be started: the worker answers the questions
// itself, first of all its jobs.
static bool id_on_worker;
static bool started;
// The slot coverflow has put in front of the others, or -1. Read while
// picking the next job, so a scroll only ever costs one call.
static int priority_slot = -1;
static bool flow_fast_motion;
static bool transition_active;

// Light timing trace, off unless SONIX_COVER_TRACE is set in the environment.
// Events are written on the thread that did the work; only for diagnosis.
static void cover_trace(const char *event, const char *path) {
	static int enabled = -1;
	if (enabled < 0) {
		enabled = getenv("SONIX_COVER_TRACE") != NULL;
	}
	if (!enabled) {
		return;
	}
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	const char *base = path ? strrchr(path, '/') : NULL;
	fprintf(stderr, "[cover %ld.%03ld] %s %s\n", (long)ts.tv_sec, ts.tv_nsec / 1000000, event,
			base ? base + 1 : (path ? path : ""));
}

static int slot_rank(const slot_t *slot, int i) {
	if (slot->flow) {
		return slot->rank;
	}
	if (slot->list_window) {
		// Visible list rows: the decode-free preview pass for every row first
		// (top to bottom, then neighbours), then their sharp loads, ahead of
		// ordinary slots, prefetch, saver and background warm.
		return 1000 + (slot->preview_phase ? 0 : 100) + slot->list_order;
	}
	return 1000000 + i;
}

// Whether another pending slot with a better rank already asks for the same
// source and size: coalesces duplicate references (same album picture) so only
// one decode runs; the later slot then loads from the fresh cache.
static bool slot_duplicate_behind(int i, int rank) {
	for (int j = 0; j < COVERLOADER_SLOTS; j++) {
		if (j == i || !slots[j].pending || slots[j].running) {
			continue;
		}
		if (slots[j].flow && flow_fast_motion) {
			continue;
		}
		if (slots[j].size != slots[i].size || strcmp(slots[j].path, slots[i].path) != 0) {
			continue;
		}
		int other = slot_rank(&slots[j], j);
		if (other < rank || (other == rank && j < i)) {
			return true;
		}
	}
	return false;
}

// Picks up the next slot waiting to be decoded. Called with the lock held.
static int next_pending(void) {
	// What is on screen goes first: coverflow marks the record nearest the
	// middle, and a scroll queues every place it passes.
	if (priority_slot >= 0 && priority_slot < COVERLOADER_SLOTS && slots[priority_slot].pending &&
		!slots[priority_slot].running && !(slots[priority_slot].flow && flow_fast_motion)) {
		return priority_slot;
	}
	int best = -1, best_rank = INT_MAX;
	for (int i = 0; i < COVERLOADER_SLOTS; i++) {
		if (!slots[i].pending || slots[i].running) {
			continue;
		}
		if (slots[i].flow && flow_fast_motion) {
			continue; // the row is moving fast: sharp covers wait
		}
		int rank = slot_rank(&slots[i], i);
		if (best >= 0 && (rank > best_rank || (rank == best_rank && i >= best))) {
			continue;
		}
		if (slot_duplicate_behind(i, rank)) {
			continue;
		}
		best = i;
		best_rank = rank;
	}
	return best;
}

// Whether any job the user can see is waiting. Called with the lock held.
static bool urgent_pending_locked(void) {
	if (next_pending() >= 0) {
		return true;
	}
	if (id_on_worker && player_id_job.pending && !player_id_job.running) {
		return true;
	}
	if ((player_job.pending && !player_job.running) || (neighbour_job.pending && !neighbour_job.running) ||
		(album_job.pending && !album_job.running) || (saver_job.pending && !saver_job.running)) {
		return true;
	}
	for (int i = 0; i < PREFETCH_MAX; i++) {
		if (prefetch_jobs[i].pending && !prefetch_jobs[i].running) {
			return true;
		}
	}
	return false;
}

// Runs one dual job. Called with the lock held; drops it for the decode and
// returns WITHOUT it, so the caller must not unlock again. Unlocking a mutex
// this thread no longer owns is undefined behaviour, and on glibc it clears
// the futex word: whatever the other thread was holding is released under it,
// and from that moment the mutex excludes nothing.
static void run_dual_job(dual_job_t *job, dual_loader_t load) {
	char path[sizeof(job->path)];
	memcpy(path, job->path, sizeof(path));
	int fw = job->first_w, fh = job->first_h;
	int sw = job->second_w, sh = job->second_h;
	uint32_t generation = job->generation;

	job->pending = false;
	job->running = true;
	pthread_mutex_unlock(&lock);

	// The player's cover can show a cached thumbnail immediately while the
	// full picture and its backdrop decode. Published under the lock only if
	// this request is still the current one.
	if ((job == &player_job || job == &neighbour_job) && fw > 0 && fh > 0) {
		cover_image_t preview;
		int side = fw > fh ? fw : fh;
		if (cover_load_player_preview(path, side, &preview)) {
			pthread_mutex_lock(&lock);
			if (job->generation == generation) {
				if (job->preview.pixels) {
					cover_free(&job->preview);
				}
				job->preview = preview;
				job->preview.dsc.data = job->preview.pixels;
				job->preview_done = true;
				cover_trace("preview_ready", path);
			} else {
				cover_free(&preview);
			}
			pthread_mutex_unlock(&lock);
		}
	}

	cover_image_t first, second;
	memset(&first, 0, sizeof(first));
	memset(&second, 0, sizeof(second));
	bool found;

	if (job == &player_job || job == &neighbour_job) {
		// The sleeve is handed over as soon as its own decode is done; the
		// backdrop is built from the cached cover in a second step so its blur
		// never holds the cover's slide.
		found = load(path, fw, fh, &first, 0, 0, NULL);

		pthread_mutex_lock(&lock);
		if (job->generation != generation) {
			job->running = false;
			cover_free(&first);
			pthread_mutex_unlock(&lock);
			return;
		}
		job->first = first;
		job->found = found;
		job->cover_done = true;
		cover_trace("cover_ready", path);
		if (!found || sw <= 0 || sh <= 0) {
			job->done = true;
			job->running = false;
			pthread_mutex_unlock(&lock);
			return;
		}
		pthread_mutex_unlock(&lock);

		cover_image_t cached_cover;
		memset(&cached_cover, 0, sizeof(cached_cover));
		load(path, fw, fh, &cached_cover, sw, sh, &second);
		cover_free(&cached_cover);

		pthread_mutex_lock(&lock);
		job->running = false;
		if (job->generation != generation) {
			cover_free(&second);
		} else {
			job->second = second;
			job->done = true;
			cover_trace("backdrop_ready", path);
		}
		pthread_mutex_unlock(&lock);
		return;
	}

	found = load(path, fw, fh, &first, sw, sh, &second);

	pthread_mutex_lock(&lock);
	job->running = false;

	if (job->generation != generation) {
		// Another track (or another picture) was asked for while this one
		// decoded. Nobody wants it. Freed whatever the verdict was: the loaders
		// fill the second image even when they report failure, so gating this on
		// `found` would leak a full-screen buffer per coverless track.
		cover_free(&first);
		cover_free(&second);
	} else {
		job->done = true;
		job->found = found;
		job->first = first;
		job->second = second;
		if (found) {
			job->first.dsc.data = job->first.pixels;
			if (job->second.pixels) {
				job->second.dsc.data = job->second.pixels;
			}
		}
	}
	pthread_mutex_unlock(&lock);
}

// Next/previous cover prefetch waiting for the worker. Kept separate so the
// worker can run it ahead of stale list-window sharp decodes.
static int next_prefetch_locked(void) {
	for (int i = 0; i < PREFETCH_MAX; i++) {
		if (prefetch_jobs[i].pending && !prefetch_jobs[i].running) {
			return i;
		}
	}
	return -1;
}

enum { WORKER_ID, WORKER_PLAYER, WORKER_NEIGHBOUR, WORKER_TRANSITION, WORKER_PREFETCH, WORKER_ALBUM,
	   WORKER_SLOT, WORKER_SAVER, WORKER_FLOW_IDLE, WORKER_WARM };

// The worker's job order, with the lock held. Kept as one function so the
// host harness can assert the real priority order: player artwork, then
// neighbour, then next/previous prefetch, then the album grid, list slots,
// screensaver and warm-up last. Prefetch ahead of stale list slots is the P6
// fix: a hidden list page must not starve the neighbour cover.
static int worker_pick_locked(int *slot_out) {
	*slot_out = -1;
	if (id_on_worker && player_id_job.pending && !player_id_job.running) {
		return WORKER_ID;
	}
	if (player_job.pending && !player_job.running) {
		return WORKER_PLAYER;
	}
	if (neighbour_job.pending && !neighbour_job.running) {
		return WORKER_NEIGHBOUR;
	}
	if (transition_active) {
		return WORKER_TRANSITION;
	}
	if (next_prefetch_locked() >= 0) {
		return WORKER_PREFETCH;
	}
	if (album_job.pending && !album_job.running) {
		return WORKER_ALBUM;
	}
	int index = next_pending();
	if (index >= 0) {
		*slot_out = index;
		return WORKER_SLOT;
	}
	if (saver_job.pending && !saver_job.running) {
		return WORKER_SAVER;
	}
	if (flow_fast_motion) {
		return WORKER_FLOW_IDLE;
	}
	return WORKER_WARM;
}

// Answers the question waiting in player_id_job. Called without the lock.
static void answer_id(void) {
	pthread_mutex_lock(&lock);
	if (!player_id_job.pending || player_id_job.running) {
		pthread_mutex_unlock(&lock);
		return;
	}
	char path[sizeof(player_id_job.path)];
	memcpy(path, player_id_job.path, sizeof(path));
	uint32_t generation = player_id_job.generation;
	player_id_job.pending = false;
	player_id_job.running = true;
	pthread_mutex_unlock(&lock);

	uint64_t id = cover_source_id(path);

	pthread_mutex_lock(&lock);
	player_id_job.running = false;
	if (player_id_job.generation == generation) {
		player_id_job.id = id;
		player_id_job.done = true;
	}
	pthread_mutex_unlock(&lock);
}

typedef struct {
	char (*paths)[COVERLOADER_ALBUM_PATH_LEN];
	int count;
	int seen;
	uint32_t rng;
} album_collect_t;

// Reservoir sampling over every album row: the grid gets a bounded sample from
// the whole library rather than only the first page of it. The walk cannot
// stop early if it wants a uniform sample, but copying one path per row is
// cheap next to the database query itself.
static bool album_collect_cb(const char *name, const char *path, const char *artist, void *user) {
	(void)name;
	(void)artist;
	album_collect_t *c = user;
	if (!path || !path[0]) {
		return true;
	}
	if (c->count < COVERLOADER_ALBUM_PATHS_MAX) {
		snprintf(c->paths[c->count], COVERLOADER_ALBUM_PATH_LEN, "%s", path);
		c->count++;
	} else {
		c->rng = c->rng * 1664525u + 1013904223u;
		uint32_t j = c->rng % (uint32_t)(c->seen + 1);
		if (j < COVERLOADER_ALBUM_PATHS_MAX) {
			snprintf(c->paths[j], COVERLOADER_ALBUM_PATH_LEN, "%s", path);
		}
	}
	c->seen++;
	return true;
}

// Same contract as run_dual_job: called with lock held, drops it for the
// library walk and returns with it held by nobody, like every job here.
static void run_album_job(void) {
	uint32_t generation = album_job.generation;
	album_job.pending = false;
	album_job.running = true;
	pthread_mutex_unlock(&lock);

	char (*tmp)[COVERLOADER_ALBUM_PATH_LEN] = malloc((size_t)COVERLOADER_ALBUM_PATHS_MAX * COVERLOADER_ALBUM_PATH_LEN);
	int count = 0;
	if (tmp) {
		album_collect_t c = {.paths = tmp, .rng = 1u};
		library_for_each(LIBRARY_LIST_ALBUMS, LIBRARY_FILTER_NONE, NULL, album_collect_cb, &c);
		count = c.count;
	}

	pthread_mutex_lock(&lock);
	album_job.running = false;
	if (album_job.generation == generation) {
		if (tmp && count > 0) {
			memcpy(album_job.paths, tmp, (size_t)count * COVERLOADER_ALBUM_PATH_LEN);
		}
		album_job.count = tmp ? count : 0;
		album_job.done = true;
	}
	pthread_mutex_unlock(&lock);
	free(tmp);
}

// One album's worth of background warm-up. Runs on the worker with the lock
// dropped; returns true when it did work (or has more to do), false when the
// walk is finished or the library is not open yet.
static library_index_t *warm_ix;
static unsigned warm_revision;
static int warm_index;
static bool warm_done;

typedef struct {
	char path[512];
	bool found;
} warm_row_t;

static bool warm_row_cb(const char *name, const char *path, const char *artist, void *user) {
	(void)name;
	(void)artist;
	warm_row_t *row = user;
	if (path && path[0]) {
		snprintf(row->path, sizeof(row->path), "%s", path);
		row->found = true;
	}
	return false;
}

static bool warm_step(void) {
	if (!warm.started || !library_is_open()) {
		return false;
	}
	unsigned rev = library_revision(LIBRARY_LIST_ALBUMS);
	if (!warm_ix || rev != warm_revision) {
		if (warm_ix) {
			library_index_close(warm_ix);
			warm_ix = NULL;
		}
		warm_ix = library_index_open(LIBRARY_LIST_ALBUMS, LIBRARY_FILTER_NONE, NULL, LIBRARY_ORDER_DEFAULT, false);
		warm_revision = rev;
		warm_index = 0;
		warm_done = false;
		if (!warm_ix) {
			return false;
		}
	}
	// Preferred paths first: the playing track, its neighbours, visible rows.
	char path[512] = "";
	pthread_mutex_lock(&lock);
	if (warm.n_prefer > 0) {
		snprintf(path, sizeof(path), "%s", warm.prefer[0]);
		memmove(warm.prefer[0], warm.prefer[1], (size_t)(warm.n_prefer - 1) * sizeof(warm.prefer[0]));
		warm.n_prefer--;
	}
	pthread_mutex_unlock(&lock);
	if (path[0]) {
		cover_thumb_warm(path, warm_sizes, (int)(sizeof(warm_sizes) / sizeof(warm_sizes[0])));
		return true;
	}
	if (warm_done) {
		return false;
	}
	int count = library_index_count(warm_ix);
	if (warm_index >= count) {
		warm_done = true;
		return false;
	}
	warm_row_t row;
	memset(&row, 0, sizeof(row));
	int got = library_index_window(warm_ix, warm_index, 1, warm_row_cb, &row);
	warm_index++;
	if (got <= 0) {
		// The library changed under the handle: reopen on the next step.
		library_index_close(warm_ix);
		warm_ix = NULL;
		return true;
	}
	if (row.found) {
		cover_thumb_warm(row.path, warm_sizes, (int)(sizeof(warm_sizes) / sizeof(warm_sizes[0])));
	}
	return true;
}

static void *worker(void *arg) {
	(void)arg;

	// One core, so it stays below the interface -- but how far below depends on
	// whether anybody is looking. See the note above the loop.
	thread_be_low_priority("coverloader");
	bool warm_ready = false;

	for (;;) {
		// Where in the background this thread sits, decided again before every
		// job.
		//
		// SCHED_IDLE gets almost nothing from a core the interface is keeping
		// busy, so pictures only arrive once the finger stops; a plain nice
		// value gives it enough to keep up with a scroll.
		//
		// That share is not free with the screen off, where the only thing this
		// thread can be racing is playback -- and over Bluetooth playback is the
		// one stream with no clock behind it: a block written late is a block
		// lost, and after two seconds without progress the link is taken for
		// gone. A picture for a screen nobody can see is not worth that, so with
		// the screen off the thread goes back to the bottom of the pile.
		thread_set_background_level(power_screen_is_on());

		pthread_mutex_lock(&lock);

		while (!urgent_pending_locked() && !warm_ready) {
			if (warm.started) {
				// Warm-up is still to do (or the library may have changed):
				// wake periodically to check, but stay asleep otherwise.
				struct timespec ts;
				clock_gettime(CLOCK_REALTIME, &ts);
				ts.tv_sec += 1;
				pthread_cond_timedwait(&wakeup, &lock, &ts);
				break;
			}
			pthread_cond_wait(&wakeup, &lock);
		}
		warm_ready = false;

		int pick_slot = -1;
		int pick = worker_pick_locked(&pick_slot);
		if (pick == WORKER_ID) {
			pthread_mutex_unlock(&lock);
			answer_id();
			continue;
		}
		if (pick == WORKER_PLAYER) {
			run_dual_job(&player_job, cover_load_player_images); // returns unlocked
			continue;
		}
		if (pick == WORKER_NEIGHBOUR) {
			run_dual_job(&neighbour_job, cover_load_player_images); // returns unlocked
			continue;
		}
		if (pick == WORKER_TRANSITION) {
			// Track change in progress: hold list, prefetch and background work
			// until the player has its preview/cover.
			pthread_cond_wait(&wakeup, &lock);
			pthread_mutex_unlock(&lock);
			continue;
		}
		if (pick == WORKER_PREFETCH) {
			int pj = next_prefetch_locked();
			char path[sizeof(prefetch_jobs[pj].path)];
			memcpy(path, prefetch_jobs[pj].path, sizeof(path));
			int w = prefetch_jobs[pj].w, h = prefetch_jobs[pj].h;
			uint32_t generation = prefetch_jobs[pj].generation;
			prefetch_jobs[pj].pending = false;
			prefetch_jobs[pj].running = true;
			pthread_mutex_unlock(&lock);
			cover_trace("prefetch_start", path);
			cover_prefetch_player(path, w, h, prefetch_preview_sizes,
								  (int)(sizeof(prefetch_preview_sizes) / sizeof(prefetch_preview_sizes[0])));
			cover_trace("prefetch_done", path);
			pthread_mutex_lock(&lock);
			if (prefetch_jobs[pj].generation == generation) {
				prefetch_jobs[pj].running = false;
			}
			pthread_mutex_unlock(&lock);
			continue;
		}
		if (pick == WORKER_ALBUM) {
			// The cover grid's list of albums: a single walk, then the grid's own
			// tile thumbnails below it.
			run_album_job();
			continue;
		}
		if (pick == WORKER_SAVER) {
			// It is a picture for a screen that is off, and nothing on screen
			// is waiting for it.
			run_dual_job(&saver_job, cover_load_screensaver_images); // returns unlocked
			continue;
		}
		if (pick == WORKER_FLOW_IDLE) {
			// Nothing visible is waiting: Cover Flow moving fast wants the card
			// for its own frames.
			pthread_mutex_unlock(&lock);
			usleep(20000);
			continue;
		}
		if (pick == WORKER_WARM) {
			// Nothing visible is waiting: warm one album in the background.
			pthread_mutex_unlock(&lock);
			if (warm_step()) {
				warm_ready = true;
			}
			continue;
		}

		int index = pick_slot; // WORKER_SLOT
		// Copy what the job needs, then let go of the lock: the decode is the
		// slow part and the interface must not wait behind it for anything.
		slot_t *slot = &slots[index];
		char path[sizeof(slot->path)];
		memcpy(path, slot->path, sizeof(path));
		int size = slot->size;
		int share_w = slot->share_w, share_h = slot->share_h;
		int art_w = slot->art_w, art_h = slot->art_h;
		bool preview_phase = slot->preview_phase;
		uint32_t generation = slot->generation;

		slot->pending = false;
		slot->running = true;
		slot->running_generation = slot->generation;
		pthread_mutex_unlock(&lock);

		cover_image_t image;
		bool found = false;
		memset(&image, 0, sizeof(image));
		if (art_w > 0 && art_h > 0) {
			cover_image_t shared;
			int src_size = art_w > art_h ? art_w : art_h;
			bool have = cover_load_shared(path, share_w > 0 ? share_w : src_size,
										  share_h > 0 ? share_h : src_size, src_size, &shared);
			if (have) {
				found = cover_build_art_card(&shared, art_w, art_h, &image);
				cover_free(&shared);
			}
		} else if (share_w > 0) {
			found = cover_load_shared(path, share_w, share_h, size, &image);
		} else if (preview_phase) {
			// Cheap pass first for every visible row: an exact cached image
			// finishes the row, else publish a scaled preview and requeue the
			// sharp load behind the other rows' previews.
			if (cover_thumb_cached(path, size, &image)) {
				found = true;
			} else {
				cover_image_t preview;
				memset(&preview, 0, sizeof(preview));
				bool has_preview = cover_thumb_preview_source(path, size, &preview);
				pthread_mutex_lock(&lock);
				slot->running = false;
				if (slot->generation != generation) {
					if (has_preview) {
						cover_free(&preview);
					}
					pthread_mutex_unlock(&lock);
					continue;
				}
				if (has_preview) {
					if (slot->preview.pixels) {
						cover_free(&slot->preview);
					}
					slot->preview = preview;
					slot->preview.dsc.data = slot->preview.pixels;
					slot->preview_done = true;
				}
				slot->preview_phase = false;
				slot->pending = true;
				pthread_mutex_unlock(&lock);
				continue;
			}
		} else {
			found = cover_thumb_load(path, false, size, &image);
		}

		pthread_mutex_lock(&lock);
		slot->running = false;

		if (slot->generation != generation) {
			// The row moved on during the decode. Nobody wants this.
			if (found) {
				cover_free(&image);
			}
		} else {
			slot->done = true;
			slot->found = found;
			slot->preview_phase = false;
			slot->image = image;
			if (found) {
				// The descriptor points into its own pixel buffer, which has
				// not moved; only the struct describing it was copied.
				slot->image.dsc.data = slot->image.pixels;
			}
		}
		pthread_mutex_unlock(&lock);
	}

	return NULL;
}

// Answers the player's "what is it" questions, and nothing else, so none waits
// behind a decode. It reads a picture and hashes it -- or finds the answer in
// the cache's table -- which is a fraction of what decoding one costs; what it
// shares with the decodes (the cache, the mapped pictures) is already locked
// for the sonixlink threads that read the same files.
static void *id_worker(void *arg) {
	(void)arg;
	thread_be_low_priority("coverid");

	for (;;) {
		thread_set_background_level(power_screen_is_on()); // as in worker()

		pthread_mutex_lock(&lock);
		while (!(player_id_job.pending && !player_id_job.running)) {
			pthread_cond_wait(&id_wakeup, &lock);
		}
		pthread_mutex_unlock(&lock);
		answer_id();
	}

	return NULL;
}

void coverloader_start(void) {
	pthread_mutex_lock(&lock);

	if (started) {
		pthread_mutex_unlock(&lock);
		return;
	}
	started = true;
	warm.started = true;
	pthread_mutex_unlock(&lock);

	pthread_t thread;
	if (pthread_create(&thread, NULL, worker, NULL) != 0) {
		fprintf(stderr, "coverloader: could not start the worker; artwork will not load\n");
		started = false;
		return;
	}
	pthread_detach(thread);

	if (pthread_create(&thread, NULL, id_worker, NULL) != 0) {
		// The questions then go to the worker after all (see worker()).
		fprintf(stderr, "coverloader: could not start the id thread; the worker answers instead\n");
		pthread_mutex_lock(&lock);
		id_on_worker = true;
		pthread_cond_signal(&wakeup); // a question may be waiting already
		pthread_mutex_unlock(&lock);
		return;
	}
	pthread_detach(thread);
}

// Drops whatever the slot is holding. Called with the lock held.
static void discard(slot_t *slot) {
	slot->generation++;
	slot->pending = false;
	slot->art_w = 0;
	slot->art_h = 0;
	slot->want_preview = false;
	slot->preview_phase = false;
	slot->list_window = false;
	slot->list_order = 0;

	if (slot->done && slot->found) {
		cover_free(&slot->image);
	}
	if (slot->preview.pixels) {
		cover_free(&slot->preview);
	}
	slot->preview_done = false;
	memset(&slot->preview, 0, sizeof(slot->preview));
	slot->done = false;
	slot->found = false;
	memset(&slot->image, 0, sizeof(slot->image));
}

static void slot_request_locked(int slot_index, const char *path, int size, bool preview, bool list_window, int order) {
	if (slot_index < 0 || slot_index >= COVERLOADER_SLOTS || !path || !path[0]) {
		return;
	}
	slot_t *slot = &slots[slot_index];
	bool same = strcmp(slot->path, path) == 0 && slot->size == size && slot->share_w == 0 && slot->share_h == 0 &&
				slot->art_w == 0 && slot->art_h == 0 && !slot->flow && slot->want_preview == preview &&
				(!slot->running || slot->running_generation == slot->generation);
	if (same && !preview && (slot->done || slot->preview_done)) {
		same = false; // a plain request asks for a fresh answer, not the old one
	}
	if (!same) {
		discard(slot);
		snprintf(slot->path, sizeof(slot->path), "%s", path);
		slot->size = size;
		slot->share_w = 0;
		slot->share_h = 0;
		slot->art_w = 0;
		slot->art_h = 0;
		slot->flow = false;
		slot->rank = 0;
		slot->want_preview = preview;
		slot->preview_phase = preview;
		slot->pending = true;
	} else if (!slot->pending && !slot->running && !slot->done && !slot->preview_done) {
		slot->pending = true;
	}
	// A request already pending, running, previewed or finished for the same
	// source and size is never restarted; only its batch position moves.
	slot->list_window = list_window;
	slot->list_order = order;
}

static void slot_request(int slot_index, const char *path, int size, bool preview) {
	if (slot_index < 0 || slot_index >= COVERLOADER_SLOTS || !path) {
		return;
	}

	pthread_mutex_lock(&lock);
	slot_request_locked(slot_index, path, size, preview, false, 0);
	pthread_cond_signal(&wakeup);
	pthread_mutex_unlock(&lock);
}

void coverloader_request(int slot_index, const char *path, int size) {
	slot_request(slot_index, path, size, false);
}

void coverloader_request_preview(int slot_index, const char *path, int size) {
	slot_request(slot_index, path, size, true);
}

void coverloader_request_list_window(const int *slot_ids, const char *const *paths, int size, int count) {
	if (count < 0) {
		return;
	}
	pthread_mutex_lock(&lock);
	bool keep[COVERLOADER_SLOTS];
	memset(keep, 0, sizeof(keep));
	for (int i = 0; i < count; i++) {
		if (!slot_ids || !paths || !paths[i]) {
			continue;
		}
		int slot = slot_ids[i];
		if (slot < 0 || slot >= COVERLOADER_SLOTS) {
			continue;
		}
		keep[slot] = true;
		slot_request_locked(slot, paths[i], size, true, true, i);
	}
	for (int i = 0; i < COVERLOADER_SLOTS; i++) {
		if (slots[i].list_window && !keep[i]) {
			discard(&slots[i]); // the scroll jumped past these rows
		}
	}
	pthread_cond_signal(&wakeup);
	pthread_mutex_unlock(&lock);
}

void coverloader_set_transition(bool active) {
	pthread_mutex_lock(&lock);
	if (transition_active != active) {
		transition_active = active;
		pthread_cond_signal(&wakeup);
	}
	pthread_mutex_unlock(&lock);
}

bool coverloader_take_preview(int slot_index, cover_image_t *out) {
	if (!out || slot_index < 0 || slot_index >= COVERLOADER_SLOTS) {
		return false;
	}
	pthread_mutex_lock(&lock);
	slot_t *slot = &slots[slot_index];
	if (!slot->preview_done || !slot->preview.pixels) {
		pthread_mutex_unlock(&lock);
		return false;
	}
	*out = slot->preview;
	out->dsc.data = out->pixels;
	memset(&slot->preview, 0, sizeof(slot->preview));
	slot->preview_done = false;
	pthread_mutex_unlock(&lock);
	return true;
}

void coverloader_request_flow(int slot_index, const char *path, int size, int rank) {
	if (slot_index < 0 || slot_index >= COVERLOADER_SLOTS || !path) {
		return;
	}
	pthread_mutex_lock(&lock);
	slot_t *slot = &slots[slot_index];
	discard(slot);
	snprintf(slot->path, sizeof(slot->path), "%s", path);
	slot->size = size;
	slot->share_w = 0;
	slot->share_h = 0;
	slot->art_w = 0;
	slot->art_h = 0;
	slot->flow = true;
	slot->rank = rank;
	slot->pending = true;
	pthread_cond_signal(&wakeup);
	pthread_mutex_unlock(&lock);
}

void coverloader_set_flow_motion(bool fast) {
	pthread_mutex_lock(&lock);
	if (flow_fast_motion != fast) {
		flow_fast_motion = fast;
		pthread_cond_signal(&wakeup);
	}
	pthread_mutex_unlock(&lock);
}

void coverloader_prioritize(int slot_index) {
	if (slot_index < 0 || slot_index >= COVERLOADER_SLOTS) {
		return;
	}
	pthread_mutex_lock(&lock);
	priority_slot = slot_index;
	pthread_mutex_unlock(&lock);
}

void coverloader_request_shared(int slot_index, const char *path, int size, int player_w, int player_h) {
	if (slot_index < 0 || slot_index >= COVERLOADER_SLOTS || !path) {
		return;
	}

	pthread_mutex_lock(&lock);

	slot_t *slot = &slots[slot_index];
	discard(slot);

	snprintf(slot->path, sizeof(slot->path), "%s", path);
	slot->size = size;
	slot->share_w = player_w;
	slot->share_h = player_h;
	slot->art_w = 0;
	slot->art_h = 0;
	slot->flow = false;
	slot->rank = 0;
	slot->pending = true;

	pthread_cond_signal(&wakeup);
	pthread_mutex_unlock(&lock);
}

void coverloader_request_quickpanel_art(int slot_index, const char *path, int player_w, int player_h, int out_w,
										int out_h) {
	if (slot_index < 0 || slot_index >= COVERLOADER_SLOTS || !path || out_w < 2 || out_h < 2) {
		return;
	}

	pthread_mutex_lock(&lock);

	slot_t *slot = &slots[slot_index];
	discard(slot);

	snprintf(slot->path, sizeof(slot->path), "%s", path);
	slot->size = 0;
	slot->share_w = player_w;
	slot->share_h = player_h;
	slot->art_w = out_w;
	slot->art_h = out_h;
	slot->flow = false;
	slot->rank = 0;
	slot->pending = true;

	pthread_cond_signal(&wakeup);
	pthread_mutex_unlock(&lock);
}

void coverloader_release(int slot_index) {
	if (slot_index < 0 || slot_index >= COVERLOADER_SLOTS) {
		return;
	}

	pthread_mutex_lock(&lock);
	discard(&slots[slot_index]);
	pthread_mutex_unlock(&lock);
}

bool coverloader_take(int slot_index, cover_image_t *out, bool *finished) {
	if (finished) {
		*finished = false;
	}

	if (slot_index < 0 || slot_index >= COVERLOADER_SLOTS || !out) {
		return false;
	}

	pthread_mutex_lock(&lock);
	slot_t *slot = &slots[slot_index];

	if (!slot->done) {
		pthread_mutex_unlock(&lock);
		return false;
	}

	if (finished) {
		*finished = true;
	}

	bool found = slot->found;
	if (found) {
		*out = slot->image;
		out->dsc.data = out->pixels;
	}

	// Handed over: the slot keeps nothing, so releasing it later cannot free
	// pixels the caller is drawing from.
	if (slot->preview.pixels) {
		cover_free(&slot->preview);
	}
	slot->preview_done = false;
	memset(&slot->preview, 0, sizeof(slot->preview));
	slot->done = false;
	slot->found = false;
	memset(&slot->image, 0, sizeof(slot->image));

	pthread_mutex_unlock(&lock);
	return found;
}

// Called with the lock held: forgets whatever the job holds.
static void dual_discard(dual_job_t *job) {
	job->generation++;
	job->pending = false;

	// Not gated on `found` or `done`: a staged cover can be waiting before the
	// backdrop, and the loaders fill the second image even on failure.
	cover_free(&job->first);
	cover_free(&job->second);
	if (job->preview.pixels) {
		cover_free(&job->preview);
	}
	job->done = false;
	job->found = false;
	job->cover_done = false;
	job->cover_taken = false;
	job->preview_done = false;
	memset(&job->first, 0, sizeof(job->first));
	memset(&job->second, 0, sizeof(job->second));
}

static void dual_request(dual_job_t *job, const char *path, int first_w, int first_h, int second_w,
						 int second_h) {
	if (!path) {
		return;
	}

	pthread_mutex_lock(&lock);
	dual_discard(job);

	snprintf(job->path, sizeof(job->path), "%s", path);
	job->first_w = first_w;
	job->first_h = first_h;
	job->second_w = second_w;
	job->second_h = second_h;
	job->pending = true;
	cover_trace(job == &player_job ? "player_request" : (job == &neighbour_job ? "neighbour_request" : "job_request"), job->path);

	pthread_cond_signal(&wakeup);
	pthread_mutex_unlock(&lock);
}

static bool dual_take(dual_job_t *job, cover_image_t *first, cover_image_t *second, bool *finished) {
	if (finished) {
		*finished = false;
	}
	if (!first || !second) {
		return false;
	}

	pthread_mutex_lock(&lock);

	if (!job->done) {
		pthread_mutex_unlock(&lock);
		return false;
	}

	if (finished) {
		*finished = true;
	}

	bool found = job->found;
	if (found) {
		*first = job->first;
		first->dsc.data = first->pixels;
		*second = job->second;
		if (second->pixels) {
			second->dsc.data = second->pixels;
		}
	}


	// Handed over: the job keeps nothing. Freed rather than merely zeroed when
	// nothing was handed over, the same way dual_discard() does it -- a job that
	// reported failure can still have filled the second image, which at
	// full-screen size is most of a megabyte per track.
	if (!found) {
		cover_free(&job->first);
		cover_free(&job->second);
	}
	if (job->preview.pixels) {
		cover_free(&job->preview);
	}
	job->preview_done = false;
	job->done = false;
	job->found = false;
	memset(&job->first, 0, sizeof(job->first));
	memset(&job->second, 0, sizeof(job->second));

	pthread_mutex_unlock(&lock);
	return found;
}

// Staged take for the player and its neighbour: the cover (or the news that
// there is none) arrives as soon as it is decoded, with `finished` false while
// the backdrop is still being built. The following call hands over the
// backdrop alone with `finished` true; when both were ready together the same
// call returns the pair. Returns whether the cover was handed over this time.
static bool dual_take_staged(dual_job_t *job, cover_image_t *cover, cover_image_t *backdrop, bool *finished) {
	if (finished) {
		*finished = false;
	}
	if (!cover || !backdrop) {
		return false;
	}

	pthread_mutex_lock(&lock);

	if (job->cover_done && !job->cover_taken) {
		bool found = job->found;
		if (found && job->first.pixels) {
			*cover = job->first;
			cover->dsc.data = cover->pixels;
			memset(&job->first, 0, sizeof(job->first));
		} else {
			found = false;
		}
		job->cover_done = false;
		job->cover_taken = true;
		if (job->done) {
			if (job->second.pixels) {
				*backdrop = job->second;
				backdrop->dsc.data = backdrop->pixels;
				memset(&job->second, 0, sizeof(job->second));
			}
			if (job->preview.pixels) {
				cover_free(&job->preview);
			}
			job->preview_done = false;
			job->done = false;
			job->found = false;
			job->cover_taken = false;
			if (finished) {
				*finished = true;
			}
		}
		pthread_mutex_unlock(&lock);
		return found;
	}

	if (job->done && job->cover_taken) {
		bool found = job->found;
		if (found && job->second.pixels) {
			*backdrop = job->second;
			backdrop->dsc.data = backdrop->pixels;
			memset(&job->second, 0, sizeof(job->second));
		}
		if (job->preview.pixels) {
			cover_free(&job->preview);
		}
		job->preview_done = false;
		job->done = false;
		job->found = false;
		job->cover_done = false;
		job->cover_taken = false;
		if (finished) {
			*finished = true;
		}
		pthread_mutex_unlock(&lock);
		return false;
	}

	pthread_mutex_unlock(&lock);
	return false;
}

void coverloader_request_player(const char *path, int cover_w, int cover_h, int backdrop_w, int backdrop_h) {
	dual_request(&player_job, path, cover_w, cover_h, backdrop_w, backdrop_h);
}

void coverloader_release_player(void) {
	pthread_mutex_lock(&lock);
	dual_discard(&player_job);
	pthread_mutex_unlock(&lock);
}

bool coverloader_take_player(cover_image_t *cover, cover_image_t *backdrop, bool *finished) {
	return dual_take_staged(&player_job, cover, backdrop, finished);
}

bool coverloader_take_player_preview(cover_image_t *out) {
	if (!out) {
		return false;
	}
	pthread_mutex_lock(&lock);
	if (!player_job.preview_done || !player_job.preview.pixels) {
		pthread_mutex_unlock(&lock);
		return false;
	}
	*out = player_job.preview;
	out->dsc.data = out->pixels;
	memset(&player_job.preview, 0, sizeof(player_job.preview));
	player_job.preview_done = false;
	cover_trace("preview_take", player_job.path);
	pthread_mutex_unlock(&lock);
	return true;
}

void coverloader_request_player_id(const char *path) {
	pthread_mutex_lock(&lock);
	player_id_job.generation++;
	player_id_job.done = false;
	player_id_job.id = 0;
	snprintf(player_id_job.path, sizeof(player_id_job.path), "%s", path ? path : "");
	player_id_job.pending = true;
	pthread_cond_signal(id_on_worker ? &wakeup : &id_wakeup);
	pthread_mutex_unlock(&lock);
}

bool coverloader_take_player_id(uint64_t *id, bool *finished) {
	if (finished) {
		*finished = false;
	}
	pthread_mutex_lock(&lock);
	bool done = player_id_job.done;
	if (done) {
		if (id) {
			*id = player_id_job.id;
		}
		player_id_job.done = false;
		if (finished) {
			*finished = true;
		}
	}
	pthread_mutex_unlock(&lock);
	return done;
}

void coverloader_prefetch_player(const char *path, int cover_w, int cover_h) {
	if (!path || !path[0] || cover_w <= 0 || cover_h <= 0) {
		return;
	}
	pthread_mutex_lock(&lock);
	int slot = -1;
	for (int i = 0; i < PREFETCH_MAX; i++) {
		if (prefetch_jobs[i].path[0] && strcmp(prefetch_jobs[i].path, path) == 0) {
			slot = i;
			break;
		}
	}
	if (slot >= 0) {
		// Same source already queued or being made: no duplicate decode.
		if (prefetch_jobs[slot].pending || prefetch_jobs[slot].running) {
			pthread_mutex_unlock(&lock);
			return;
		}
		prefetch_jobs[slot].generation++;
		prefetch_jobs[slot].w = cover_w;
		prefetch_jobs[slot].h = cover_h;
		prefetch_jobs[slot].pending = true;
		cover_trace("prefetch_queue", path);
		pthread_cond_signal(&wakeup);
		pthread_mutex_unlock(&lock);
		return;
	}
	for (int i = 0; i < PREFETCH_MAX; i++) {
		if (!prefetch_jobs[i].path[0] && !prefetch_jobs[i].running) {
			slot = i;
			break;
		}
	}
	if (slot < 0) {
		// Only the two neighbours exist: drop the oldest non-running guess for
		// the new one without moving a slot the worker may still be on.
		for (int i = 0; i < PREFETCH_MAX; i++) {
			if (!prefetch_jobs[i].running) {
				slot = i;
				break;
			}
		}
		if (slot < 0) {
			slot = 0;
		}
	}
	prefetch_jobs[slot].generation++;
	snprintf(prefetch_jobs[slot].path, sizeof(prefetch_jobs[slot].path), "%s", path);
	prefetch_jobs[slot].w = cover_w;
	prefetch_jobs[slot].h = cover_h;
	prefetch_jobs[slot].pending = true;
	prefetch_jobs[slot].running = false;
	cover_trace("prefetch_queue", path);
	pthread_cond_signal(&wakeup);
	pthread_mutex_unlock(&lock);
}

void coverloader_discard_prefetch(void) {
	pthread_mutex_lock(&lock);
	for (int i = 0; i < PREFETCH_MAX; i++) {
		prefetch_jobs[i].generation++;
		prefetch_jobs[i].pending = false;
		prefetch_jobs[i].running = false;
		prefetch_jobs[i].path[0] = '\0';
	}
	pthread_mutex_unlock(&lock);
}

void coverloader_warm_prefer(const char *path) {
	if (!path || !path[0]) {
		return;
	}
	pthread_mutex_lock(&lock);
	for (int i = 0; i < warm.n_prefer; i++) {
		if (strcmp(warm.prefer[i], path) == 0) {
			pthread_mutex_unlock(&lock);
			return;
		}
	}
	if (warm.n_prefer == WARM_PREFER_MAX) {
		warm.n_prefer--;
	}
	memmove(warm.prefer[1], warm.prefer[0], (size_t)warm.n_prefer * sizeof(warm.prefer[0]));
	snprintf(warm.prefer[0], sizeof(warm.prefer[0]), "%s", path);
	warm.n_prefer++;
	pthread_cond_signal(&wakeup);
	pthread_mutex_unlock(&lock);
}

void coverloader_request_player_neighbour(const char *path, int cover_w, int cover_h, int backdrop_w,
										  int backdrop_h) {
	dual_request(&neighbour_job, path, cover_w, cover_h, backdrop_w, backdrop_h);
}

bool coverloader_take_player_neighbour(cover_image_t *cover, cover_image_t *backdrop, bool *finished) {
	return dual_take_staged(&neighbour_job, cover, backdrop, finished);
}

bool coverloader_take_player_neighbour_preview(cover_image_t *out) {
	if (!out) {
		return false;
	}
	pthread_mutex_lock(&lock);
	if (!neighbour_job.preview_done || !neighbour_job.preview.pixels) {
		pthread_mutex_unlock(&lock);
		return false;
	}
	*out = neighbour_job.preview;
	out->dsc.data = out->pixels;
	memset(&neighbour_job.preview, 0, sizeof(neighbour_job.preview));
	neighbour_job.preview_done = false;
	pthread_mutex_unlock(&lock);
	return true;
}

void coverloader_release_player_neighbour(void) {
	pthread_mutex_lock(&lock);
	dual_discard(&neighbour_job);
	pthread_mutex_unlock(&lock);
}

void coverloader_request_screensaver(const char *path, int w, int h, int strip_w, int strip_h) {
	dual_request(&saver_job, path, w, h, strip_w, strip_h);
}

bool coverloader_take_screensaver(cover_image_t *image, cover_image_t *strip, bool *finished) {
	return dual_take(&saver_job, image, strip, finished);
}

void coverloader_release_screensaver(void) {
	pthread_mutex_lock(&lock);
	dual_discard(&saver_job);
	pthread_mutex_unlock(&lock);
}

void coverloader_request_album_paths(void) {
	pthread_mutex_lock(&lock);
	album_job.generation++;
	album_job.done = false;
	album_job.count = 0;
	album_job.pending = true;
	pthread_cond_signal(&wakeup);
	pthread_mutex_unlock(&lock);
}

bool coverloader_take_album_paths(char out[][COVERLOADER_ALBUM_PATH_LEN], int max_paths, int *count, bool *finished) {
	if (finished) {
		*finished = false;
	}
	if (!out || max_paths <= 0) {
		return false;
	}
	pthread_mutex_lock(&lock);
	if (!album_job.done) {
		pthread_mutex_unlock(&lock);
		return false;
	}
	int n = album_job.count;
	if (n > max_paths) {
		n = max_paths;
	}
	if (n > COVERLOADER_ALBUM_PATHS_MAX) {
		n = COVERLOADER_ALBUM_PATHS_MAX;
	}
	for (int i = 0; i < n; i++) {
		memcpy(out[i], album_job.paths[i], COVERLOADER_ALBUM_PATH_LEN);
	}
	if (count) {
		*count = n;
	}
	if (finished) {
		*finished = true;
	}
	album_job.done = false;
	pthread_mutex_unlock(&lock);
	return true;
}
