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
	ytm_track_t c;
	memset(&c, 0, sizeof(c));
	c.id = 1003;
	snprintf(c.title, sizeof(c.title), "Track C");
	snprintf(c.artist, sizeof(c.artist), "Artist C");
	snprintf(c.cover, sizeof(c.cover), "https://example/c.jpg");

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

	CHECK(!ytmdl_album_pending("none"), "unknown album pending");

	// Duplicate conflict helper (used by the scheduler's pending filter).
	ytmdl_job_t ja, jb;
	memset(&ja, 0, sizeof(ja));
	memset(&jb, 0, sizeof(jb));
	ja.kind = YTMDL_KIND_TRACK;
	jb.kind = YTMDL_KIND_TRACK;
	ja.track_id = 77;
	jb.track_id = 77;
	CHECK(ytmdl_job_conflicts(&ja, &jb), "same track id should conflict");
	jb.track_id = 78;
	CHECK(!ytmdl_job_conflicts(&ja, &jb), "different track id must not conflict");
	memset(&ja, 0, sizeof(ja));
	memset(&jb, 0, sizeof(jb));
	ja.kind = YTMDL_KIND_ALBUM;
	jb.kind = YTMDL_KIND_ALBUM;
	snprintf(ja.key, sizeof(ja.key), "ALB1");
	snprintf(jb.key, sizeof(jb.key), "ALB1");
	CHECK(ytmdl_job_conflicts(&ja, &jb), "same album key should conflict");
	snprintf(jb.key, sizeof(jb.key), "ALB2");
	CHECK(!ytmdl_job_conflicts(&ja, &jb), "different album key must not conflict");
	jb.kind = YTMDL_KIND_PLAYLIST;
	CHECK(!ytmdl_job_conflicts(&ja, &jb), "different job kind must not conflict");

	// Deterministic queue states with the host hold hook: dedup album, cancel
	// queued job (total decrements), remove queued job, cancel running job.
	setenv("YTMDL_TEST_HOLD_MS", "250", 1);
	CHECK(ytmdl_enqueue_album_named("ALB1", "Album One", "Artist One", "cover-one"), "enqueue album");
	CHECK(!ytmdl_enqueue_album_named("ALB1", "Album One", "Artist One", "cover-one"), "duplicate album accepted");
	CHECK(ytmdl_album_pending("ALB1"), "album not pending after enqueue");
	CHECK(ytmdl_enqueue_track(&a), "enqueue A behind album");
	usleep(30 * 1000);
	n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	CHECK(n == 2, "album+track snapshot count %d", n);
	long long album_id = 0, track_a_id = 0;
	for (int i = 0; i < n; i++) {
		if (jobs[i].kind == YTMDL_KIND_ALBUM) {
			album_id = jobs[i].id;
			CHECK(strcmp(jobs[i].title, "Album One") == 0, "album title [%s]", jobs[i].title);
			CHECK(jobs[i].state == YTMDL_JOB_RUNNING || jobs[i].state == YTMDL_JOB_QUEUED, "album state %d",
				  (int)jobs[i].state);
		} else if (jobs[i].kind == YTMDL_KIND_TRACK) {
			track_a_id = jobs[i].id;
			CHECK(jobs[i].state == YTMDL_JOB_QUEUED, "track A state %d", (int)jobs[i].state);
		}
	}
	CHECK(album_id > 0 && track_a_id > 0, "job ids missing %lld/%lld", album_id, track_a_id);
	ytmdl_status_t qst;
	ytmdl_status(&qst);
	CHECK(qst.total == 2, "status total before queued cancel %d", qst.total);
	CHECK(ytmdl_job_cancel(track_a_id), "cancel queued track A");
	ytmdl_status(&qst);
	CHECK(qst.total == 1, "queued cancel did not decrement total: %d", qst.total);
	n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	CHECK(n == 2, "stopped record should remain listed: %d", n);
	for (int i = 0; i < n; i++) {
		if (jobs[i].id == track_a_id) {
			CHECK(jobs[i].state == YTMDL_JOB_STOPPED, "cancelled queued state %d", (int)jobs[i].state);
		}
	}
	wait_idle();
	n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	for (int i = 0; i < n; i++) {
		if (jobs[i].id == album_id) {
			CHECK(jobs[i].state == YTMDL_JOB_FAILED, "album state after no-card run %d", (int)jobs[i].state);
			CHECK(strcmp(jobs[i].title, "Album One") == 0, "album title overwritten [%s]", jobs[i].title);
		}
	}
	CHECK(!ytmdl_album_pending("ALB1"), "album still pending after failure");
	CHECK(ytmdl_jobs_clear_done() == 2, "clear album/stopped records");

	// Remove a queued job and check the total drops; retry must not grow the
	// total again for a job already counted.
	setenv("YTMDL_TEST_HOLD_MS", "250", 1);
	CHECK(ytmdl_enqueue_track(&a), "enqueue A hold");
	CHECK(ytmdl_enqueue_track(&b), "enqueue B behind A");
	usleep(30 * 1000);
	n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	long long id_a = 0, id_b = 0;
	for (int i = 0; i < n; i++) {
		if (jobs[i].track_id == a.id) id_a = jobs[i].id;
		if (jobs[i].track_id == b.id) id_b = jobs[i].id;
	}
	CHECK(id_a > 0 && id_b > 0, "held job ids missing");
	ytmdl_status(&qst);
	CHECK(qst.total == 2, "status total before remove %d", qst.total);
	CHECK(ytmdl_job_remove(id_b), "remove queued B");
	ytmdl_status(&qst);
	CHECK(qst.total == 1, "queued remove did not decrement total: %d", qst.total);
	CHECK(ytmdl_job_cancel(id_a), "cancel running A");
	wait_idle();
	n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	CHECK(n == 1, "removed queued job still listed: %d", n);
	if (n == 1) {
		CHECK(jobs[0].id == id_a && jobs[0].state == YTMDL_JOB_STOPPED, "running cancel state %d",
			  (int)jobs[0].state);
	}
	ytmdl_status(&qst);
	CHECK(qst.total == 1, "running cancel total %d", qst.total);
	CHECK(ytmdl_job_retry(id_a), "retry stopped running A");
	wait_idle();
	ytmdl_status(&qst);
	CHECK(qst.total == 1, "retry incremented total: %d", qst.total);
	CHECK(ytmdl_jobs_clear_done() == 1, "clear retried record");

	// Retry a stopped-queued job while another job is active (restart=false):
	// the retry must re-add its contribution so done/failed never exceed total.
	setenv("YTMDL_TEST_HOLD_MS", "250", 1);
	CHECK(ytmdl_enqueue_track(&a), "enqueue A for retry-active test");
	CHECK(ytmdl_enqueue_track(&b), "enqueue B queued for retry-active test");
	usleep(30 * 1000);
	n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	long long ra = 0, rb = 0;
	for (int i = 0; i < n; i++) {
		if (jobs[i].track_id == a.id) ra = jobs[i].id;
		if (jobs[i].track_id == b.id) rb = jobs[i].id;
	}
	CHECK(ra > 0 && rb > 0, "retry-active ids missing");
	CHECK(ytmdl_job_cancel(rb), "cancel B queued");
	CHECK(ytmdl_job_retry(rb), "retry B while A active");
	wait_idle();
	ytmdl_status(&qst);
	CHECK(qst.total == 2, "retry-active total %d expected 2", qst.total);
	CHECK(qst.done + qst.failed <= qst.total, "retry-active counts exceed total %d/%d/%d", qst.done, qst.failed,
		  qst.total);
	CHECK(ytmdl_jobs_clear_done() == 2, "clear retry-active records");

	// Remove a running track and a running album job; both disappear after
	// the worker finishes and the removed job no longer holds a total entry.
	setenv("YTMDL_TEST_HOLD_MS", "250", 1);
	CHECK(ytmdl_enqueue_track(&a), "enqueue A running remove");
	CHECK(ytmdl_enqueue_album_named("ALBR", "Album R", "Artist R", ""), "enqueue album running remove");
	usleep(30 * 1000);
	n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	long long rem_a = 0, rem_alb = 0;
	for (int i = 0; i < n; i++) {
		if (jobs[i].kind == YTMDL_KIND_TRACK && jobs[i].track_id == a.id) rem_a = jobs[i].id;
		if (jobs[i].kind == YTMDL_KIND_ALBUM) rem_alb = jobs[i].id;
	}
	CHECK(rem_a > 0 && rem_alb > 0, "running remove ids missing");
	CHECK(ytmdl_job_remove(rem_a), "remove running track");
	CHECK(ytmdl_job_remove(rem_alb), "remove running album");
	wait_idle();
	CHECK(ytmdl_jobs(jobs, YTMDL_QUEUE_MAX) == 0, "removed running jobs still listed");
	ytmdl_status(&qst);
	CHECK(qst.total == 0, "removed running jobs left total %d", qst.total);
	unsetenv("YTMDL_TEST_HOLD_MS");

	// Sequence 1: a fresh-batch retry (restart=true) must not leave stale
	// contributions on other live failed jobs; a later retry while another job
	// is active must still count both jobs, never undercount the total.
	unsetenv("YTMDL_TEST_HOLD_MS");
	CHECK(ytmdl_enqueue_track(&a), "seq1 enqueue A");
	wait_idle();
	CHECK(ytmdl_enqueue_track(&b), "seq1 enqueue B");
	wait_idle();
	n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	long long seq1_a = 0, seq1_b = 0;
	for (int i = 0; i < n; i++) {
		if (jobs[i].track_id == a.id) seq1_a = jobs[i].id;
		if (jobs[i].track_id == b.id) seq1_b = jobs[i].id;
	}
	CHECK(seq1_a > 0 && seq1_b > 0, "seq1 ids missing");
	setenv("YTMDL_TEST_HOLD_MS", "250", 1);
	CHECK(ytmdl_job_retry(seq1_b), "seq1 restart retry B");
	ytmdl_status(&qst);
	CHECK(qst.total == 1 && qst.failed == 0 && qst.done == 0, "seq1 restart status %d/%d/%d", qst.total,
		  qst.failed, qst.done);
	wait_idle();
	ytmdl_status(&qst);
	CHECK(qst.total == 1 && qst.failed == 1, "seq1 B failed status %d/%d", qst.total, qst.failed);
	CHECK(ytmdl_enqueue_track(&c), "seq1 enqueue C");
	usleep(30 * 1000);
	CHECK(ytmdl_job_retry(seq1_a), "seq1 active retry A");
	ytmdl_status(&qst);
	CHECK(qst.total == 2, "seq1 active retry total %d expected 2", qst.total);
	wait_idle();
	ytmdl_status(&qst);
	CHECK(qst.total == 2 && qst.failed == 2 && qst.done == 0, "seq1 final counts %d/%d/%d", qst.total,
		  qst.failed, qst.done);
	CHECK(qst.done + qst.failed <= qst.total, "seq1 invariant %d/%d/%d", qst.done, qst.failed, qst.total);
	CHECK(ytmdl_jobs_clear_done() >= 2, "seq1 clear records");
	unsetenv("YTMDL_TEST_HOLD_MS");

	// Sequence 2: a failed album retried while another job is active
	// (restart=false) must drop its stale failure and finish DONE after the
	// retried collection succeeds.
	setenv("YTMDL_TEST_HOLD_MS", "500", 1);
	CHECK(ytmdl_enqueue_album_named("ALBSEQ2", "Seq2 Album", "Seq2 Artist", ""), "seq2 enqueue album");
	CHECK(ytmdl_enqueue_track(&c), "seq2 enqueue C");
	long long seq2_alb = 0, seq2_c = 0;
	bool seq2_ready = false;
	for (int tries = 0; tries < 400 && !seq2_ready; tries++) {
		n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
		ytmdl_job_state_t alb_state = YTMDL_JOB_QUEUED;
		ytmdl_job_state_t c_state = YTMDL_JOB_QUEUED;
		seq2_alb = seq2_c = 0;
		for (int i = 0; i < n; i++) {
			if (jobs[i].kind == YTMDL_KIND_ALBUM && strcmp(jobs[i].key, "ALBSEQ2") == 0) {
				seq2_alb = jobs[i].id;
				alb_state = jobs[i].state;
			} else if (jobs[i].kind == YTMDL_KIND_TRACK && jobs[i].track_id == c.id) {
				seq2_c = jobs[i].id;
				c_state = jobs[i].state;
			}
		}
		if (seq2_alb > 0 && seq2_c > 0 && alb_state == YTMDL_JOB_FAILED &&
			c_state == YTMDL_JOB_RUNNING) {
			seq2_ready = true;
			break;
		}
		usleep(5 * 1000);
	}
	CHECK(seq2_ready, "seq2 album failed/active C not reached");
	setenv("YTMDL_TEST_FAKE_TRACKS", "1", 1);
	setenv("YTMDL_TEST_FORCE_OK", "1", 1);
	ytmdl_set_root("/tmp/opencode/ytmdl-fake-root");
	CHECK(ytmdl_job_retry(seq2_alb), "seq2 active retry album");
	ytmdl_status(&qst);
	CHECK(qst.total == 2, "seq2 retry total %d expected 2", qst.total);
	CHECK(qst.failed == 0, "seq2 retry kept stale failure %d", qst.failed);
	wait_idle();
	ytmdl_status(&qst);
	CHECK(qst.total == 2 && qst.done == 2 && qst.failed == 0, "seq2 final counts %d/%d/%d", qst.total,
		  qst.done, qst.failed);
	CHECK(qst.state == YTMDL_DONE, "seq2 retried album left batch state %d", (int)qst.state);
	CHECK(ytmdl_jobs_clear_done() >= 2, "seq2 clear records");
	unsetenv("YTMDL_TEST_FAKE_TRACKS");
	unsetenv("YTMDL_TEST_FORCE_OK");
	unsetenv("YTMDL_TEST_HOLD_MS");

	// Sequence 3: removing a running partial collection drops its counted
	// work together, so done/failed never exceed total.
	setenv("YTMDL_TEST_FAKE_TRACKS", "2", 1);
	setenv("YTMDL_TEST_FORCE_OK", "1", 1);
	setenv("YTMDL_TEST_TRACK_HOLD_MS", "300", 1);
	ytmdl_set_root("/tmp/opencode/ytmdl-fake-root");
	CHECK(ytmdl_enqueue_album_named("ALBSEQ3", "Seq3 Album", "Seq3 Artist", ""), "seq3 enqueue album");
	long long seq3_alb = 0;
	bool seq3_partial = false;
	for (int tries = 0; tries < 400 && !seq3_partial; tries++) {
		n = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
		for (int i = 0; i < n; i++) {
			if (jobs[i].kind == YTMDL_KIND_ALBUM && strcmp(jobs[i].key, "ALBSEQ3") == 0 &&
				jobs[i].state == YTMDL_JOB_RUNNING && jobs[i].done == 1) {
				seq3_alb = jobs[i].id;
				seq3_partial = true;
			}
		}
		if (!seq3_partial) {
			usleep(5 * 1000);
		}
	}
	CHECK(seq3_partial, "seq3 partial collection not reached");
	ytmdl_status(&qst);
	CHECK(qst.total == 1 && qst.done == 1, "seq3 pre-remove %d/%d", qst.total, qst.done);
	CHECK(ytmdl_job_remove(seq3_alb), "seq3 remove running collection");
	ytmdl_status(&qst);
	CHECK(qst.done + qst.failed <= qst.total, "seq3 invariant %d/%d/%d", qst.done, qst.failed, qst.total);
	CHECK(qst.total == 0 && qst.done == 0 && qst.failed == 0, "seq3 post-remove %d/%d/%d", qst.total,
		  qst.done, qst.failed);
	wait_idle();
	CHECK(ytmdl_jobs(jobs, YTMDL_QUEUE_MAX) == 0, "seq3 removed collection still listed");
	ytmdl_status(&qst);
	CHECK(qst.total == 0 && qst.done == 0 && qst.failed == 0, "seq3 final %d/%d/%d", qst.total, qst.done,
		  qst.failed);
	unsetenv("YTMDL_TEST_FAKE_TRACKS");
	unsetenv("YTMDL_TEST_FORCE_OK");
	unsetenv("YTMDL_TEST_TRACK_HOLD_MS");
	ytmdl_set_root(NULL);

	printf("test_ytmdl_queue: %d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
