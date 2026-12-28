// Host harness for PLAN.md P4: observable ytmdl job queue snapshot and
// cancel/remove/retry/clear operations, offline (no card root -> fast failure).

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lvgl/lvgl.h"
#include "src/system/core/config.h"
#include "src/system/streaming/ytm.h"
#include "src/system/streaming/ytmcache.h"
#include "src/system/streaming/ytmdl.h"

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
void display_wake_begin(void *disp) { (void)disp; }
void display_wake_end(void *disp) { (void)disp; }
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
			fprintf(stderr, "FAIL: ");                                                                                 \
			fprintf(stderr, __VA_ARGS__);                                                                              \
			fprintf(stderr, "\n");                                                                                     \
			failures++;                                                                                                \
		}                                                                                                              \
	} while (0)

static void wait_idle(void) {
	for (int i = 0; i < 200 && ytmdl_busy(); i++) {
		usleep(10 * 1000);
	}
}

int main(void) {
	ytmcache_set_root(NULL);
	ytmdl_set_root(NULL);
	ytmdl_acknowledge();

	ytm_track_t a, b;
	memset(&a, 0, sizeof(a));
	memset(&b, 0, sizeof(b));
	a.id = 1001;
	snprintf(a.title, sizeof(a.title), "Track A");
	snprintf(a.artist, sizeof(a.artist), "Artist A");
	snprintf(a.cover, sizeof(a.cover), "https://example/a.jpg");
	b.id = 1002;
	snprintf(b.title, sizeof(b.title), "Track B");
	snprintf(b.artist, sizeof(b.artist), "Artist B");
	snprintf(b.cover, sizeof(b.cover), "https://example/b.jpg");

	CHECK(ytmdl_enqueue_track(&a), "enqueue A");
	wait_idle();

	ytmdl_job_t jobs[YTMDL_QUEUE_MAX];
	int n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	CHECK(n == 1, "snapshot count %d", n);
	if (n == 1) {
		CHECK(jobs[0].id > 0, "job id %lld", jobs[0].id);
		CHECK(jobs[0].kind == YTMDL_KIND_TRACK, "job kind %d", (int)jobs[0].kind);
		CHECK(jobs[0].state == YTMDL_JOB_FAILED, "job state %d", (int)jobs[0].state);
		CHECK(jobs[0].track_id == 1001, "job track id %ld", jobs[0].track_id);
		CHECK(strcmp(jobs[0].title, "Track A") == 0, "job title [%s]", jobs[0].title);
		CHECK(strcmp(jobs[0].artist, "Artist A") == 0, "job artist [%s]", jobs[0].artist);
		CHECK(strcmp(jobs[0].cover, "https://example/a.jpg") == 0, "job cover [%s]", jobs[0].cover);
		long long first = jobs[0].id;

		CHECK(ytmdl_jobs_clear_done() == 1, "clear done count");
		CHECK(ytmdl_jobs(jobs, YTMDL_QUEUE_MAX) == 0, "jobs not cleared");
		CHECK(!ytmdl_job_cancel(first), "cancel finished job must fail");
		CHECK(!ytmdl_job_remove(first), "remove cleared job must fail");
	}

	CHECK(ytmdl_enqueue_track(&a), "enqueue A again");
	CHECK(ytmdl_enqueue_track(&b), "enqueue B");
	wait_idle();
	n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	CHECK(n == 2, "snapshot count two: %d", n);
	if (n == 2) {
		CHECK(strcmp(jobs[0].title, "Track A") == 0 && strcmp(jobs[1].title, "Track B") == 0,
			  "jobs not oldest first: [%s]/[%s]", jobs[0].title, jobs[1].title);
		long long id_b = jobs[1].id;
		CHECK(ytmdl_job_remove(id_b), "remove failed job B");
		CHECK(ytmdl_jobs(jobs, YTMDL_QUEUE_MAX) == 1, "job B still listed");
		long long id_a = jobs[0].id;
		CHECK(ytmdl_job_retry(id_a), "retry failed job A");
		wait_idle();
		CHECK(ytmdl_jobs(jobs, YTMDL_QUEUE_MAX) == 1, "retry count");
		CHECK(jobs[0].id == id_a && jobs[0].state == YTMDL_JOB_FAILED, "retry state %d", (int)jobs[0].state);
		CHECK(ytmdl_jobs_clear_done() == 1, "clear after retry");
		CHECK(ytmdl_jobs(jobs, YTMDL_QUEUE_MAX) == 0, "clear after retry left jobs");
	}

	// Duplicate pending prevention is covered by the queue API when two album
	// jobs with the same key are submitted before the worker takes them; use
	// the pending query for a clean, non-network expectation.
	CHECK(!ytmdl_album_pending("none"), "unknown album pending");

	printf("test_ytmdl_queue: %d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
