// Host gate for PLAN.md Rev 30 (YouTube Music download, tags, folders).
//
// Searches a real track anonymously, downloads it as OPUS160 and AAC128,
// then checks for each file:
//   (a) metadata_read() fields against the search row, embedded cover bytes.
//   (b) decoder_open()/read/seek on both Ogg Opus and ADTS AAC.
//   (c) ffprobe tags and an attached picture stream (or an ffmpeg-extracted
//       JPEG/PNG when the probe reports no stream).
// Also checks the exact library path, that no sidecars exist, and that a
// repeated enqueue skips instead of duplicating.
//
// Built and run with `make test-ytmdl` from the project root (cwd must be the
// project root so the language and streaming keys paths resolve).

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lvgl/lvgl.h"
#include "src/system/core/config.h"
#include "src/system/core/lang.h"
#include "src/system/decode/aacdec.h"
#include "src/system/decode/decode.h"
#include "src/system/library/albumart.h"
#include "src/system/library/metadata.h"
#include "src/system/streaming/streamkeys.h"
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

#define GATE_ROOT "/tmp/opencode/ytmdl-gate"
#define GATE_CONFIG GATE_ROOT "/device_config.ini"
#define GATE_CACHE GATE_ROOT "/cache"
#define GATE_LIBRARY GATE_ROOT "/library"

static int failures;

#define CHECK(cond, ...)                                                                                               \
	do {                                                                                                               \
		if (!(cond)) {                                                                                                 \
			printf("FAIL: ");                                                                                          \
			printf(__VA_ARGS__);                                                                                       \
			printf("\n");                                                                                              \
			failures++;                                                                                                \
		}                                                                                                              \
	} while (0)

static void note(const char *step) { printf("== %s ==\n", step); fflush(stdout); }

static void ensure_dir(const char *path) {
	char tmp[512];
	snprintf(tmp, sizeof(tmp), "%s", path);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(tmp, 0777);
			*p = '/';
		}
	}
	mkdir(tmp, 0777);
}

static void remove_tree(const char *path) {
	DIR *d = opendir(path);
	if (!d) {
		return;
	}
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
			continue;
		}
		char child[1024];
		if ((size_t)snprintf(child, sizeof(child), "%s/%s", path, e->d_name) >= sizeof(child)) {
			continue;
		}
		struct stat st;
		if (lstat(child, &st) != 0) {
			continue;
		}
		if (S_ISDIR(st.st_mode)) {
			remove_tree(child);
		} else {
			unlink(child);
		}
	}
	closedir(d);
	rmdir(path);
}

static bool jpeg_magic(const uint8_t *d, size_t n) { return d && n >= 2 && d[0] == 0xFF && d[1] == 0xD8; }

static bool png_magic(const uint8_t *d, size_t n) {
	return d && n >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G' && d[4] == 0x0D &&
		   d[5] == 0x0A && d[6] == 0x1A && d[7] == 0x0A;
}

static bool image_ok(const uint8_t *d, size_t n) { return jpeg_magic(d, n) || png_magic(d, n); }

static bool safe_component(const char *s) {
	size_t n = strlen(s);
	if (n == 0 || n > 120 || s[0] == ' ' || s[0] == '.' || s[n - 1] == ' ' || s[n - 1] == '.') {
		return false;
	}
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p < 0x20 || *p == 0x7F || strchr("\\/:*?\"<>|", *p)) {
			return false;
		}
	}
	return true;
}

static const char *state_name(ytmdl_state_t s) {
	switch (s) {
	case YTMDL_IDLE:
		return "IDLE";
	case YTMDL_RUNNING:
		return "RUNNING";
	case YTMDL_DONE:
		return "DONE";
	case YTMDL_FAILED:
		return "FAILED";
	}
	return "?";
}

static bool wait_dl(ytmdl_status_t *out) {
	for (int i = 0; i < 2400; i++) { // up to 240 s
		if (!ytmdl_busy()) {
			ytmdl_status(out);
			return true;
		}
		usleep(100 * 1000);
	}
	ytmdl_status(out);
	return false;
}

// ---------------------------------------------------------------------------
// (c) ffprobe / ffmpeg
// ---------------------------------------------------------------------------

static char *run_capture(const char *cmd, int *exit_code) {
	FILE *f = popen(cmd, "r");
	if (!f) {
		if (exit_code) {
			*exit_code = -1;
		}
		return NULL;
	}
	size_t cap = 4096, used = 0;
	char *buf = malloc(cap);
	if (!buf) {
		pclose(f);
		return NULL;
	}
	for (;;) {
		if (used + 1024 >= cap) {
			cap *= 2;
			char *grown = realloc(buf, cap);
			if (!grown) {
				free(buf);
				pclose(f);
				return NULL;
			}
			buf = grown;
		}
		size_t n = fread(buf + used, 1, cap - used - 1, f);
		used += n;
		if (n == 0) {
			break;
		}
	}
	buf[used] = '\0';
	int st = pclose(f);
	if (exit_code) {
		*exit_code = st == -1 ? -1 : WEXITSTATUS(st);
	}
	return buf;
}

static bool contains_ci(const char *hay, const char *needle) {
	size_t nl = strlen(needle);
	for (const char *p = hay; *p; p++) {
		if (strncasecmp(p, needle, nl) == 0) {
			return true;
		}
	}
	return false;
}

static void probe_file(const char *path, const char *ext, const ytm_track_t *track, int year) {
	char cmd[2400];
	snprintf(cmd, sizeof(cmd),
			 "ffprobe -v error -show_entries "
			 "format=format_name,duration:format_tags=title,artist,album,album_artist,track,disc,date "
			 "-show_streams '%s' 2>&1",
			 path);
	int rc = 0;
	char *out = run_capture(cmd, &rc);
	if (!out) {
		printf("FAIL (c) %s: ffprobe missing or popen failed\n", ext);
		failures++;
		return;
	}
	printf("--- ffprobe (%s) rc=%d ---\n%s--- end ffprobe (%s) ---\n", ext, rc, out, ext);
	CHECK(rc == 0, "(c) ffprobe rc=%d for %s", rc, ext);
	char title[512], artist[512], album[512], year_s[32];
	snprintf(title, sizeof(title), "title=%s", track->title);
	snprintf(artist, sizeof(artist), "artist=%s", track->artist);
	snprintf(album, sizeof(album), "album=%s", track->album);
	snprintf(year_s, sizeof(year_s), "date=%d", year);
	CHECK(contains_ci(out, title), "(c) ffprobe %s missing title %s", ext, track->title);
	CHECK(contains_ci(out, artist), "(c) ffprobe %s missing artist %s", ext, track->artist);
	CHECK(contains_ci(out, album), "(c) ffprobe %s missing album %s", ext, track->album);
	CHECK(contains_ci(out, year_s), "(c) ffprobe %s missing date %d", ext, year);

	bool pic = contains_ci(out, "attached_pic=1") || contains_ci(out, "codec_name=mjpeg") ||
			   contains_ci(out, "codec_name=png");
	printf("CHECK (c) %s attached picture stream: %s\n", ext, pic ? "yes" : "no");
	if (!pic) {
		char ex[1400];
		snprintf(ex, sizeof(ex), "ffmpeg -v error -y -i '%s' -map 0:v:0 -c copy -frames:v 1 '%s/extract-%s.img' 2>&1",
				 path, GATE_ROOT, ext);
		int erc = 0;
		char *eout = run_capture(ex, &erc);
		printf("--- ffmpeg extract (%s) rc=%d ---\n%s--- end ffmpeg extract (%s) ---\n", ext, erc,
			   eout ? eout : "(null)", ext);
		free(eout);
		char img[600];
		snprintf(img, sizeof(img), "%s/extract-%s.img", GATE_ROOT, ext);
		FILE *f = fopen(img, "rb");
		uint8_t magic[8] = {0};
		size_t got = f ? fread(magic, 1, sizeof(magic), f) : 0;
		if (f) {
			fclose(f);
		}
		CHECK(erc == 0 && image_ok(magic, got), "(c) %s cover extraction failed (rc=%d, magic=%zu bytes)", ext,
			  erc, got);
		if (erc == 0 && image_ok(magic, got)) {
			printf("CHECK (c) %s extracted cover valid JPEG/PNG (%zu bytes)\n", ext, got);
		}
	}
	free(out);
}

// ---------------------------------------------------------------------------
// (a) metadata and cover
// ---------------------------------------------------------------------------

static void check_metadata(const char *path, const char *ext, const ytm_track_t *track, int year) {
	song_metadata_t md;
	memset(&md, 0, sizeof(md));
	metadata_read(path, &md);
	printf("META (%s): title=[%s] artist=[%s] album=[%s] album_artist=[%s] track=%d disc=%d year=%d has_tags=%d\n",
		   ext, md.title, md.artist, md.album, md.album_artist, md.track_number, md.disc_number, md.year,
		   md.has_tags);
	CHECK(md.title[0] && strcmp(md.title, track->title) == 0, "(a) %s title mismatch: [%s] vs [%s]", ext,
		  md.title, track->title);
	CHECK(md.artist[0] && strcmp(md.artist, track->artist) == 0, "(a) %s artist mismatch: [%s] vs [%s]", ext,
		  md.artist, track->artist);
	CHECK(md.album[0] && strcmp(md.album, track->album) == 0, "(a) %s album mismatch: [%s] vs [%s]", ext, md.album,
		  track->album);
	CHECK(md.album_artist[0] && strcmp(md.album_artist, track->artist) == 0,
		  "(a) %s album_artist mismatch: [%s] vs [%s]", ext, md.album_artist, track->artist);
	CHECK(md.track_number == track->track_number, "(a) %s track mismatch: %d vs %d", ext, md.track_number,
		  track->track_number);
	CHECK(md.disc_number == 1, "(a) %s disc mismatch: %d vs 1", ext, md.disc_number);
	CHECK(md.year == year && year > 0, "(a) %s year mismatch: %d vs %d", ext, md.year, year);

	albumart_t art;
	memset(&art, 0, sizeof(art));
	bool ok = albumart_load_for_file(path, &art);
	printf("ART (%s): loaded=%d size=%zu magic=%s\n", ext, ok, art.size,
		   jpeg_magic(art.data, art.size) ? "JPEG" : png_magic(art.data, art.size) ? "PNG" : "none");
	CHECK(ok && art.size > 0 && image_ok(art.data, art.size), "(a) %s embedded cover missing/invalid (ok=%d size=%zu)",
		  ext, ok, art.size);
	albumart_free(&art);
}

// ---------------------------------------------------------------------------
// (b) decoder read to EOF and seek
// ---------------------------------------------------------------------------

static void check_decode(const char *path, const char *ext, const ytm_track_t *track) {
	decode_format_t fmt = decode_detect_format(path);
	printf("DECODE (%s): detect=%d aacdec_available=%d\n", ext, (int)fmt,
		   aacdec_available() ? 1 : 0);
	decoder_t *dec = decoder_open(path, fmt);
	CHECK(dec != NULL, "(b) %s decoder_open failed (fmt=%d)", ext, (int)fmt);
	if (!dec) {
		return;
	}
	int ch = decoder_channels(dec);
	int sr = decoder_sample_rate(dec);
	short *buf = malloc((size_t)(ch > 0 ? ch : 2) * 4096 * sizeof(short));
	uint64_t frames = 0;
	if (buf) {
		for (;;) {
			uint64_t n = decoder_read_pcm_frames_s16(dec, 4096, buf);
			if (n == 0) {
				break;
			}
			frames += n;
		}
	}
	double secs = sr > 0 ? (double)frames / (double)sr : 0.0;
	double diff = fabs(secs - (double)track->duration);
	printf("DECODE (%s): sr=%d ch=%d frames=%llu seconds=%.3f track_duration=%d diff=%.3f\n", ext, sr, ch,
		   (unsigned long long)frames, secs, track->duration, diff);
	CHECK(sr > 0 && ch > 0, "(b) %s invalid stream sr=%d ch=%d", ext, sr, ch);
	CHECK(frames > 0, "(b) %s no PCM frames", ext);
	double tol = track->duration * 0.02 + 2.0;
	CHECK(secs > 0 && diff <= tol, "(b) %s duration differs: %.2f vs %d (tol %.2f)", ext, secs, track->duration,
		  tol);

	uint64_t half = frames / 2;
	int seek_ok = decoder_seek_to_frame(dec, half);
	uint64_t got = (seek_ok && buf) ? decoder_read_pcm_frames_s16(dec, 1, buf) : 0;
	printf("DECODE (%s): seek half=%llu ok=%d read=%llu\n", ext, (unsigned long long)half, seek_ok,
		   (unsigned long long)got);
	CHECK(seek_ok != 0, "(b) %s decoder_seek_to_frame(%llu) failed", ext, (unsigned long long)half);
	CHECK(got > 0, "(b) %s read after seek returned 0", ext);

	free(buf);
	decoder_close(dec);
}

// ---------------------------------------------------------------------------
// library tree scan
// ---------------------------------------------------------------------------

typedef struct {
	char paths[64][1024];
	int count;
	bool bad;
} tree_scan_t;

static void scan_dir(const char *dir, tree_scan_t *scan) {
	DIR *d = opendir(dir);
	if (!d) {
		return;
	}
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
			continue;
		}
		char path[1024];
		if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= sizeof(path)) {
			continue;
		}
		struct stat st;
		if (lstat(path, &st) != 0) {
			continue;
		}
		if (S_ISDIR(st.st_mode)) {
			scan_dir(path, scan);
			continue;
		}
		printf("TREE FILE: %s (%ld bytes)\n", path, (long)st.st_size);
		if (scan->count < 64) {
			snprintf(scan->paths[scan->count++], 1024, "%s", path);
		}
		const char *base = strrchr(path, '/');
		base = base ? base + 1 : path;
		const char *dot = strrchr(base, '.');
		const char *deny[] = {".part", ".tags", ".jpg", ".jpeg", ".png", ".tmp"};
		for (size_t i = 0; i < sizeof(deny) / sizeof(deny[0]); i++) {
			size_t bl = strlen(base), dl = strlen(deny[i]);
			if (bl >= dl && strcasecmp(base + bl - dl, deny[i]) == 0) {
				printf("FAIL: forbidden sidecar/temp file in library: %s\n", path);
				failures++;
				scan->bad = true;
			}
		}
		if (base[0] == '.') {
			printf("FAIL: hidden file in library: %s\n", path);
			failures++;
			scan->bad = true;
		}
		if (!dot || (strcasecmp(dot + 1, "opus") != 0 && strcasecmp(dot + 1, "aac") != 0)) {
			printf("FAIL: non-audio file in library: %s\n", path);
			failures++;
			scan->bad = true;
		}
	}
	closedir(d);
}

static bool has_path(const tree_scan_t *scan, const char *path) {
	for (int i = 0; i < scan->count; i++) {
		if (strcmp(scan->paths[i], path) == 0) {
			return true;
		}
	}
	return false;
}

static int run_download(int quality, const char *ext, const ytm_track_t *track, int year, bool allow_retry) {
	ytm_set_quality(quality);
	ytmdl_acknowledge();
	CHECK(ytmdl_enqueue_track(track), "enqueue failed for %s", ext);
	ytmdl_status_t st;
	memset(&st, 0, sizeof(st));
	bool settled = wait_dl(&st);
	printf("DOWNLOAD %s: settled=%d state=%s total=%d done=%d failed=%d last_path=[%s]\n", ext, settled,
		   state_name(st.state), st.total, st.done, st.failed, st.last_path);
	CHECK(settled, "download %s timed out", ext);
	CHECK(st.state == YTMDL_DONE, "download %s state=%s", ext, state_name(st.state));
	CHECK(st.failed == 0, "download %s failed=%d", ext, st.failed);
	CHECK(st.last_path[0] != '\0', "download %s last_path empty", ext);

	char expected[YTMDL_PATH_MAX];
	snprintf(expected, sizeof(expected), "%s/Music/YouTube/%s/%d - %s/%02d - %s.%s", GATE_LIBRARY,
			 track->artist, year, track->album, track->track_number, track->title, ext);
	bool path_ok = strcmp(st.last_path, expected) == 0;
	printf("PATH %s: expected=[%s] got=[%s] ok=%d\n", ext, expected, st.last_path, path_ok);
	CHECK(path_ok, "path mismatch for %s", ext);
	char built[YTMDL_PATH_MAX];
	CHECK(ytmdl_track_path(track, year, ext, built, sizeof(built)) && strcmp(built, expected) == 0,
		  "ytmdl_track_path mismatch for %s: [%s]", ext, built);

	const char *want_suffix = quality == YTM_QUALITY_OPUS160 ? ".opus" : ".aac";
	const char *got_dot = strrchr(st.last_path, '.');
	bool suffix_ok = got_dot && strcasecmp(got_dot, want_suffix) == 0;
	if (!suffix_ok && allow_retry) {
		printf("FAIL: %s download produced wrong suffix [%s] (cache reused other quality?); retrying with cleared cache for evidence\n",
			   ext, st.last_path);
		failures++;
		remove_tree(GATE_CACHE);
		ensure_dir(GATE_CACHE);
		ytm_set_quality(quality);
		ytmdl_acknowledge();
		CHECK(ytmdl_enqueue_track(track), "retry enqueue failed for %s", ext);
		memset(&st, 0, sizeof(st));
		settled = wait_dl(&st);
		printf("DOWNLOAD %s retry: settled=%d state=%s total=%d done=%d failed=%d last_path=[%s]\n", ext,
			   settled, state_name(st.state), st.total, st.done, st.failed, st.last_path);
		CHECK(settled && st.state == YTMDL_DONE && st.failed == 0 && st.last_path[0], "retry failed for %s",
			  ext);
		got_dot = strrchr(st.last_path, '.');
		suffix_ok = got_dot && strcasecmp(got_dot, want_suffix) == 0;
	}
	CHECK(suffix_ok, "download %s extension mismatch: [%s] want %s", ext, st.last_path, want_suffix);

	if (st.last_path[0]) {
		check_metadata(st.last_path, ext, track, year);
		check_decode(st.last_path, ext, track);
		probe_file(st.last_path, ext, track, year);
	}
	return failures;
}

int main(void) {
	setvbuf(stdout, NULL, _IONBF, 0);
	remove_tree(GATE_LIBRARY);
	remove_tree(GATE_CACHE);
	ensure_dir(GATE_ROOT);
	ensure_dir(GATE_CACHE);
	ensure_dir(GATE_LIBRARY);

	note("init");
	config_init(GATE_CONFIG);
	lang_init("usr/resource/sonix/language");
	streamkeys_init();
	ytm_init();
	ytmcache_set_root(GATE_CACHE);
	ytmdl_set_root(GATE_LIBRARY);
	printf("aacdec_available=%d\n", aacdec_available() ? 1 : 0);

	note("search");
	const char *queries[] = {"Never Gonna Give You Up Rick Astley", "Bohemian Rhapsody Queen",
							 "Beat It Michael Jackson"};
	ytm_track_t chosen;
	int year = 0;
	memset(&chosen, 0, sizeof(chosen));
	bool found = false;
	for (size_t qi = 0; qi < sizeof(queries) / sizeof(queries[0]) && !found; qi++) {
		ytm_track_t rows[10];
		memset(rows, 0, sizeof(rows));
		int n = ytm_search_tracks(queries[qi], 0, rows, 10);
		printf("SEARCH [%s]: n=%d err=[%s]\n", queries[qi], n, ytm_last_error());
		for (int i = 0; i < n; i++) {
			printf("ROW %d: id=%ld title=[%s] artist=[%s] album=[%s] album_id=[%s] dur=%d track=%d\n", i,
				   rows[i].id, rows[i].title, rows[i].artist, rows[i].album, rows[i].album_id,
				   rows[i].duration, rows[i].track_number);
		}
		for (int i = 0; i < n && !found; i++) {
			if (!rows[i].id || !rows[i].title[0] || !rows[i].artist[0] || !rows[i].album[0] ||
				!rows[i].album_id[0] || rows[i].duration <= 0 || rows[i].track_number <= 0) {
				continue;
			}
			if (!safe_component(rows[i].title) || !safe_component(rows[i].artist) ||
				!safe_component(rows[i].album)) {
				continue;
			}
			int y = ytm_album_year(rows[i].album_id);
			printf("YEAR for [%s] (%s): %d\n", rows[i].title, rows[i].album_id, y);
			if (y > 0) {
				chosen = rows[i];
				year = y;
				found = true;
			}
		}
	}
	CHECK(found, "no usable YTM search result with album year");
	if (!found) {
		// P4 observable job queue: the completed real downloads are listed and
	// clear-done retires them without touching the library tree.
	ytmdl_job_t jobs[YTMDL_QUEUE_MAX];
	int jn = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	printf("QUEUE: snapshot=%d\n", jn);
	CHECK(jn >= 1, "queue snapshot empty after downloads");
	int cleared = ytmdl_jobs_clear_done();
	CHECK(cleared == jn, "clear-done cleared %d of %d", cleared, jn);
	CHECK(ytmdl_jobs(jobs, YTMDL_QUEUE_MAX) == 0, "queue snapshot not empty after clear");
	CHECK(!ytmdl_job_cancel(999999), "cancel unknown job must fail");
	CHECK(!ytmdl_job_remove(999999), "remove unknown job must fail");

	printf("GATE FAILURES=%d\n", failures);
		return 1;
	}
	printf("CHOSEN: id=%ld title=[%s] artist=[%s] album=[%s] album_id=[%s] dur=%d track=%d year=%d cover=[%s]\n",
		   chosen.id, chosen.title, chosen.artist, chosen.album, chosen.album_id, chosen.duration,
		   chosen.track_number, year, chosen.cover);

	note("download OPUS160");
	run_download(YTM_QUALITY_OPUS160, "opus", &chosen, year, false);
	note("download AAC128");
	run_download(YTM_QUALITY_AAC128, "aac", &chosen, year, true);

	note("repeated enqueue (OPUS160)");
	ytm_set_quality(YTM_QUALITY_OPUS160);
	ytmdl_acknowledge();
	char opus_path[YTMDL_PATH_MAX];
	snprintf(opus_path, sizeof(opus_path), "%s/Music/YouTube/%s/%d - %s/%02d - %s.opus", GATE_LIBRARY,
			 chosen.artist, year, chosen.album, chosen.track_number, chosen.title);
	CHECK(ytmdl_enqueue_track(&chosen), "repeat enqueue failed");
	ytmdl_status_t rep;
	memset(&rep, 0, sizeof(rep));
	bool settled = wait_dl(&rep);
	printf("REPEAT: settled=%d state=%s total=%d done=%d failed=%d last_path=[%s]\n", settled,
		   state_name(rep.state), rep.total, rep.done, rep.failed, rep.last_path);
	CHECK(settled && rep.state == YTMDL_DONE && rep.failed == 0 && rep.done == 1, "repeat enqueue status bad");
	CHECK(strcmp(rep.last_path, opus_path) == 0, "repeat enqueue last_path changed: [%s]", rep.last_path);

	note("library tree");
	tree_scan_t scan;
	memset(&scan, 0, sizeof(scan));
	scan_dir(GATE_LIBRARY, &scan);
	printf("TREE COUNT=%d\n", scan.count);
	char aac_path[YTMDL_PATH_MAX];
	snprintf(aac_path, sizeof(aac_path), "%s/Music/YouTube/%s/%d - %s/%02d - %s.aac", GATE_LIBRARY,
			 chosen.artist, year, chosen.album, chosen.track_number, chosen.title);
	CHECK(has_path(&scan, opus_path), "opus path missing from tree");
	CHECK(has_path(&scan, aac_path), "aac path missing from tree");
	CHECK(scan.count == 2, "expected exactly 2 audio files, found %d", scan.count);
	for (int i = 0; i < scan.count; i++) {
		CHECK(strstr(scan.paths[i], "(2)") == NULL, "duplicate suffix in %s", scan.paths[i]);
	}

	// P4 observable job queue: the completed real downloads are listed and
	// clear-done retires them without touching the library tree.
	ytmdl_job_t jobs[YTMDL_QUEUE_MAX];
	int jn = ytmdl_jobs(jobs, YTMDL_QUEUE_MAX);
	printf("QUEUE: snapshot=%d\n", jn);
	CHECK(jn >= 1, "queue snapshot empty after downloads");
	int cleared = ytmdl_jobs_clear_done();
	CHECK(cleared == jn, "clear-done cleared %d of %d", cleared, jn);
	CHECK(ytmdl_jobs(jobs, YTMDL_QUEUE_MAX) == 0, "queue snapshot not empty after clear");
	CHECK(!ytmdl_job_cancel(999999), "cancel unknown job must fail");
	CHECK(!ytmdl_job_remove(999999), "remove unknown job must fail");

	printf("GATE FAILURES=%d\n", failures);
	return failures == 0 ? 0 : 1;
}
