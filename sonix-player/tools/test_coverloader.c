// Host harness for coverloader scheduling: list-window priority, duplicate
// source coalescing, epoch discard on scroll jumps, and a pending request kept
// when a stale in-flight decode is released and asked for again.

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "src/gui/nowplaying/coverloader.c"

// Symbols normally in main.o, which the harness replaces.
bool display_rotation_supported(void) { return false; }
bool display_landscape_supported(void) { return false; }
lv_display_rotation_t display_get_rotation_mode(void) { return LV_DISPLAY_ROTATION_0; }
void display_set_rotation_mode(lv_display_rotation_t mode) { (void)mode; }
bool display_get_rotated(void) { return false; }
void display_set_rotated(bool rotated) { (void)rotated; }
void panel_touch_enable(bool enabled) { (void)enabled; }
const char *panel_touch_device(void) { return NULL; }
uint16_t *display_capture_frame(int *out_w, int *out_h) {
	(void)out_w;
	(void)out_h;
	return NULL;
}
void display_wake_begin(lv_display_t *disp) { (void)disp; }
void display_wake_end(lv_display_t *disp) { (void)disp; }
bool display_set_visualiser_presentation(bool on) {
	(void)on;
	return false;
}

static int failures;
static int checks;

#define CHECK(cond, ...)                                                                                               \
	do {                                                                                                               \
		checks++;                                                                                                      \
		if (!(cond)) {                                                                                                 \
			if (failures < 40) {                                                                                       \
				fprintf(stderr, "FAIL: ");                                                                             \
				fprintf(stderr, __VA_ARGS__);                                                                          \
				fprintf(stderr, "\n");                                                                                 \
			}                                                                                                          \
			failures++;                                                                                                \
		}                                                                                                              \
	} while (0)

static void reset_state(void) {
	pthread_mutex_lock(&lock);
	memset(slots, 0, sizeof(slots));
	memset(prefetch_jobs, 0, sizeof(prefetch_jobs));
	memset(&album_job, 0, sizeof(album_job));
	memset(&player_job, 0, sizeof(player_job));
	memset(&neighbour_job, 0, sizeof(neighbour_job));
	memset(&saver_job, 0, sizeof(saver_job));
	memset(&player_id_job, 0, sizeof(player_id_job));
	id_on_worker = false;
	priority_slot = -1;
	flow_fast_motion = false;
	transition_active = false;
	warm.n_prefer = 0;
	pthread_mutex_unlock(&lock);
}

int main(void) {
	// List window visible rows (order 0..) beat neighbours, ordinary slots,
	// and ordinary slots keep their lower-index order.
	reset_state();
	pthread_mutex_lock(&lock);
	slot_request_locked(5, "/music/a.mp3", 72, true, false, 0);
	slot_request_locked(1, "/music/b.mp3", 72, true, false, 0);
	slot_request_locked(9, "/music/c.mp3", 72, true, true, 1);
	slot_request_locked(3, "/music/d.mp3", 72, true, true, 0);
	CHECK(next_pending() == 3, "visible order 0 did not win");
	slots[3].pending = false;
	slots[3].running = true;
	slots[3].running_generation = slots[3].generation;
	CHECK(next_pending() == 9, "neighbour order 1 did not come second");
	slots[9].pending = false;
	slots[9].running = true;
	slots[9].running_generation = slots[9].generation;
	CHECK(next_pending() == 1, "ordinary slots did not fall back to lowest index");
	pthread_mutex_unlock(&lock);

	// Two pending slots for the same source/size: only the best-ranked one is
	// picked now; the other remains pending and loads from the fresh cache.
	reset_state();
	pthread_mutex_lock(&lock);
	slot_request_locked(2, "/same.mp3", 72, true, true, 1);
	slot_request_locked(6, "/same.mp3", 72, true, true, 0);
	CHECK(next_pending() == 6, "duplicate source preferred higher slot index");
	slots[6].pending = false;
	slots[6].running = true;
	slots[6].running_generation = slots[6].generation;
	CHECK(next_pending() == 2, "duplicate source vanished after first job started");
	pthread_mutex_unlock(&lock);

	// Epoch jump: slots from the old window are discarded; slots still in the
	// new window keep their generation and pending work.
	reset_state();
	const int old_slots[] = {0, 1};
	const char *old_paths[] = {"/music/old-a.mp3", "/music/old-b.mp3"};
	coverloader_request_list_window(old_slots, old_paths, 72, 2);
	const int new_slots[] = {2};
	const char *new_paths[] = {"/music/new.mp3"};
	coverloader_request_list_window(new_slots, new_paths, 72, 1);
	pthread_mutex_lock(&lock);
	CHECK(!slots[0].pending && !slots[0].list_window, "old slot 0 survived window jump");
	CHECK(!slots[1].pending && !slots[1].list_window, "old slot 1 survived window jump");
	CHECK(slots[2].pending && slots[2].list_window && slots[2].list_order == 0, "new window slot not requested");
	uint32_t gen = slots[2].generation;
	pthread_mutex_unlock(&lock);
	coverloader_request_list_window(new_slots, new_paths, 72, 1);
	pthread_mutex_lock(&lock);
	CHECK(slots[2].generation == gen && slots[2].pending, "same window restarted an identical request");
	pthread_mutex_unlock(&lock);

	// Release followed by the same request while the old decode still runs:
	// the old generation will be dropped, so the new request must stay pending.
	reset_state();
	coverloader_request_preview(0, "/music/retry.mp3", 72);
	pthread_mutex_lock(&lock);
	CHECK(slots[0].pending, "initial slot request not pending");
	slots[0].pending = false;
	slots[0].running = true;
	slots[0].running_generation = slots[0].generation;
	uint32_t old_gen = slots[0].generation;
	discard(&slots[0]);
	CHECK(slots[0].running && slots[0].generation == old_gen + 1 && !slots[0].pending,
		  "discard did not bump running slot generation");
	slot_request_locked(0, "/music/retry.mp3", 72, true, false, 0);
	CHECK(slots[0].pending, "same request lost pending while stale decode runs");
	slots[0].running = false; // old worker finishes and sees a stale generation
	CHECK(next_pending() == 0, "retry request was not left for the worker");
	pthread_mutex_unlock(&lock);

	// Current in-flight decode for the same source still answers a duplicate
	// request without scheduling another pass.
	reset_state();
	coverloader_request_preview(1, "/music/live.mp3", 72);
	pthread_mutex_lock(&lock);
	slots[1].pending = false;
	slots[1].running = true;
	slots[1].running_generation = slots[1].generation;
	uint32_t live_gen = slots[1].generation;
	slot_request_locked(1, "/music/live.mp3", 72, true, false, 0);
	CHECK(!slots[1].pending && slots[1].generation == live_gen, "live duplicate restarted running slot");
	pthread_mutex_unlock(&lock);

	// Preview phase runs for every visible list row before any sharp load, so
	// one slow decode never holds back the other rows' placeholders.
	reset_state();
	pthread_mutex_lock(&lock);
	slot_request_locked(3, "/music/preview-a.mp3", 72, true, true, 0);
	slot_request_locked(4, "/music/preview-b.mp3", 72, true, true, 1);
	CHECK(next_pending() == 3, "first row preview did not run first");
	CHECK(slots[3].preview_phase && slots[4].preview_phase, "list rows did not start in preview phase");
	slots[3].pending = false;
	slots[3].preview_phase = false;
	slots[3].pending = true;
	CHECK(next_pending() == 4, "second row preview waited behind the first row's sharp load");
	slots[4].pending = false;
	slots[4].running = true;
	slots[4].running_generation = slots[4].generation;
	CHECK(next_pending() == 3, "sharp load did not run after previews");
	pthread_mutex_unlock(&lock);

	// Scheduler priority (the worker's real picker): prefetch is served before
	// pending album/list/saver/warm work, while player/neighbour artwork still
	// goes first. A stale list-window sharp load cannot starve the neighbour
	// cover, and warm-up is the last resort.
	reset_state();
	pthread_mutex_lock(&lock);
	slot_request_locked(0, "/music/stale-list.mp3", 72, false, true, 0);
	album_job.pending = true;
	CHECK(next_pending() == 0, "stale list row not pending");
	pthread_mutex_unlock(&lock);
	coverloader_prefetch_player("/music/next-track.mp3", 360, 360);
	pthread_mutex_lock(&lock);
	CHECK(next_prefetch_locked() >= 0, "prefetch not available while list slots pend");
	CHECK(next_pending() == 0, "list slot disappeared unexpectedly");
	int pick_slot = -2;
	CHECK(worker_pick_locked(&pick_slot) == WORKER_PREFETCH && pick_slot == -1,
		  "worker did not pick prefetch before album/list work");
	player_job.pending = true;
	CHECK(worker_pick_locked(&pick_slot) == WORKER_PLAYER, "player artwork lost priority to prefetch");
	player_job.pending = false;
	neighbour_job.pending = true;
	CHECK(worker_pick_locked(&pick_slot) == WORKER_NEIGHBOUR, "neighbour artwork lost priority to prefetch");
	neighbour_job.pending = false;
	int pf = next_prefetch_locked();
	prefetch_jobs[pf].pending = false;
	prefetch_jobs[pf].running = true;
	CHECK(worker_pick_locked(&pick_slot) == WORKER_ALBUM && pick_slot == -1,
		  "album grid did not run after prefetch and before list slots");
	album_job.pending = false;
	CHECK(worker_pick_locked(&pick_slot) == WORKER_SLOT && pick_slot == 0,
		  "list slot did not follow album work");
	slots[0].pending = false;
	slots[0].running = true;
	saver_job.pending = true;
	CHECK(worker_pick_locked(&pick_slot) == WORKER_SAVER && pick_slot == -1,
		  "screensaver did not wait for list slots");
	saver_job.pending = false;
	flow_fast_motion = true;
	CHECK(worker_pick_locked(&pick_slot) == WORKER_FLOW_IDLE, "fast Cover Flow did not hold warm-up");
	flow_fast_motion = false;
	CHECK(worker_pick_locked(&pick_slot) == WORKER_WARM && pick_slot == -1, "warm-up was not the last resort");
	pthread_mutex_unlock(&lock);

	// Neighbour prefetch: one job per source, deduplicated while pending or
	// running, only two neighbours kept, and discard bumps generation/clears
	// pending work.
	reset_state();
	coverloader_prefetch_player("/music/pf-a.mp3", 360, 360);
	pthread_mutex_lock(&lock);
	CHECK(prefetch_jobs[0].pending && !prefetch_jobs[0].running, "prefetch a not queued");
	CHECK(strcmp(prefetch_jobs[0].path, "/music/pf-a.mp3") == 0, "prefetch a path wrong");
	uint32_t pf_gen = prefetch_jobs[0].generation;
	pthread_mutex_unlock(&lock);
	coverloader_prefetch_player("/music/pf-a.mp3", 360, 360);
	pthread_mutex_lock(&lock);
	CHECK(prefetch_jobs[0].generation == pf_gen && prefetch_jobs[0].pending, "duplicate prefetch re-queued");
	CHECK(prefetch_jobs[1].path[0] == '\0', "duplicate prefetch used a second slot");
	prefetch_jobs[0].pending = false;
	prefetch_jobs[0].running = true;
	pthread_mutex_unlock(&lock);
	coverloader_prefetch_player("/music/pf-a.mp3", 360, 360);
	pthread_mutex_lock(&lock);
	CHECK(!prefetch_jobs[0].pending && prefetch_jobs[0].generation == pf_gen,
		  "prefetch re-queued while same source was running");
	prefetch_jobs[0].running = false;
	prefetch_jobs[0].path[0] = '\0';
	pthread_mutex_unlock(&lock);

	reset_state();
	coverloader_prefetch_player("/music/pf-a.mp3", 360, 360);
	coverloader_prefetch_player("/music/pf-b.mp3", 360, 360);
	coverloader_prefetch_player("/music/pf-c.mp3", 360, 360);
	pthread_mutex_lock(&lock);
	int have_a = 0, have_b = 0, have_c = 0;
	for (int i = 0; i < PREFETCH_MAX; i++) {
		if (strcmp(prefetch_jobs[i].path, "/music/pf-a.mp3") == 0) {
			have_a++;
		}
		if (strcmp(prefetch_jobs[i].path, "/music/pf-b.mp3") == 0) {
			have_b++;
		}
		if (strcmp(prefetch_jobs[i].path, "/music/pf-c.mp3") == 0) {
			have_c++;
		}
	}
	CHECK(have_b == 1 && have_c == 1 && have_a == 0, "prefetch kept more than the two newest neighbours");
	uint32_t discard_gen = prefetch_jobs[0].generation;
	pthread_mutex_unlock(&lock);
	coverloader_discard_prefetch();
	pthread_mutex_lock(&lock);
	CHECK(prefetch_jobs[0].generation == discard_gen + 1 && !prefetch_jobs[0].pending &&
			  prefetch_jobs[0].path[0] == '\0',
		  "discard did not drop idle prefetch with generation bump");
	pthread_mutex_unlock(&lock);

	printf("%d checks, %d failure(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
