#include "ytmdl.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "src/system/core/utils.h"
#include "src/system/device/system.h"
#include "src/system/net/http.h"
#include "src/system/library/metadata.h"
#include "src/system/streaming/ytmcache.h"
#include "src/system/streaming/ytmtags.h"

#define NAME_MAX_BYTES 120
#define FETCH_TIMEOUT_SECS 20
#define COVER_MAX_BYTES (4u * 1024u * 1024u)
#define COPY_CHUNK 32768
#define COLLECTION_PAGE 25
#define YEAR_CACHE_MAX 32

typedef enum {
	JOB_TRACK = 0,
	JOB_ALBUM,
	JOB_PLAYLIST,
} job_kind_t;

typedef struct {
	long long id;
	job_kind_t kind;
	ytm_track_t track;
	char id_text[YTM_ID_MAX];
	char title[YTM_TITLE_MAX];
	char artist[YTM_NAME_MAX];
	char cover[YTM_COVER_MAX];
	long track_id;
	ytmdl_job_state_t state;
	int done;
	int total;
	int failed;
	bool in_batch; // counted in the current status batch
	bool live;
	bool removed;
	bool cancel;
	char error[128];
} job_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static job_t jobs[YTMDL_QUEUE_MAX];
static int job_count;
static int ready_q[YTMDL_QUEUE_MAX];
static int q_head, q_tail, q_count;
static int active_slot = -1;
static long long next_job_id = 1;
static bool worker_active;
static char root_dir[512];
static ytmdl_state_t state = YTMDL_IDLE;
static int total_count, done_count, failed_count;
static char current_title[YTM_TITLE_MAX];
static char last_path[YTMDL_PATH_MAX];
static long active_track_id;

// Status counters are always derived from the live jobs in the current batch.
// Keeping the job records authoritative avoids stale increments across
// cancel, remove, retry and new batches.
static void ensure_job_total_locked(job_t *j) {
	if (j->total < j->done + j->failed) {
		j->total = j->done + j->failed;
	}
}

static void recompute_counts_locked(void) {
	int total = 0, done = 0, failed = 0;
	for (int i = 0; i < YTMDL_QUEUE_MAX; i++) {
		job_t *j = &jobs[i];
		if (!j->live || j->removed || !j->in_batch) {
			continue;
		}
		ensure_job_total_locked(j);
		total += j->total;
		done += j->done;
		failed += j->failed;
	}
	total_count = total;
	done_count = done;
	failed_count = failed;
}

static void start_batch_locked(void) {
	for (int i = 0; i < YTMDL_QUEUE_MAX; i++) {
		jobs[i].in_batch = false;
	}
	current_title[0] = '\0';
	last_path[0] = '\0';
}

// album id -> year, so a twelve-track album costs one browse.
static struct {
	char id[YTM_ID_MAX];
	int year;
} year_cache[YEAR_CACHE_MAX];
static int year_next;
static pthread_mutex_t year_lock = PTHREAD_MUTEX_INITIALIZER;

void ytmdl_set_root(const char *sd_root) {
	const char *in = sd_root && *sd_root ? sd_root : storage_sd_root();
	pthread_mutex_lock(&lock);
	snprintf(root_dir, sizeof(root_dir), "%s", in ? in : "");
	pthread_mutex_unlock(&lock);
}

static void root_snapshot(char *out, size_t size) {
	pthread_mutex_lock(&lock);
	snprintf(out, size, "%s", root_dir);
	pthread_mutex_unlock(&lock);
}

// ---------------------------------------------------------------------------
// sanitising and paths
// ---------------------------------------------------------------------------

static size_t utf8_len(const unsigned char *p) {
	unsigned char c = p[0];
	size_t len;
	if (c < 0x80) {
		return 1;
	}
	if ((c & 0xE0) == 0xC0) {
		len = 2;
	} else if ((c & 0xF0) == 0xE0) {
		len = 3;
	} else if ((c & 0xF8) == 0xF0) {
		len = 4;
	} else {
		return 1;
	}
	for (size_t i = 1; i < len; i++) {
		if ((p[i] & 0xC0) != 0x80) {
			return 1;
		}
	}
	return len;
}

void ytmdl_sanitize(const char *src, const char *fallback, char *out, size_t size) {
	if (!out || size == 0) {
		return;
	}
	size_t cap = size - 1 < NAME_MAX_BYTES ? size - 1 : NAME_MAX_BYTES;
	size_t n = 0;
	const unsigned char *p = (const unsigned char *)(src ? src : "");
	while (*p && n < cap) {
		unsigned char c = *p;
		if (c < 0x20 || c == 0x7F || strchr("\\/:*?\"<>|", c)) {
			out[n++] = '_';
			p++;
			continue;
		}
		size_t len = utf8_len(p);
		if (n + len > cap) {
			break;
		}
		for (size_t i = 0; i < len; i++) {
			if (!p[i]) {
				len = i;
				break;
			}
		}
		if (len == 0) {
			break;
		}
		memcpy(out + n, p, len);
		n += len;
		p += len;
	}
	out[n] = '\0';
	while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '.')) {
		out[--n] = '\0';
	}
	size_t lead = 0;
	while (out[lead] == ' ' || out[lead] == '.') {
		lead++;
	}
	if (lead) {
		memmove(out, out + lead, n - lead + 1);
		n -= lead;
	}
	if (!out[0]) {
		snprintf(out, size, "%s", fallback ? fallback : "");
	}
}

static bool build_track_path(const char *root, const ytm_track_t *track, int year, const char *ext, char *out,
							 size_t size) {
	if (!root || !root[0] || !track || !out || size == 0) {
		return false;
	}
	char artist[NAME_MAX_BYTES + 1], album[NAME_MAX_BYTES + 1], title[NAME_MAX_BYTES + 1];
	ytmdl_sanitize(track->artist, "Unknown Artist", artist, sizeof(artist));
	ytmdl_sanitize(track->album, "Unknown Album", album, sizeof(album));
	ytmdl_sanitize(track->title, "Unknown Title", title, sizeof(title));

	char ext_clean[16];
	size_t el = 0;
	const char *e = ext ? ext : "";
	while (e[el] && el < 8 && isalnum((unsigned char)e[el])) {
		ext_clean[el] = e[el];
		el++;
	}
	ext_clean[el] = '\0';
	if (!ext_clean[0]) {
		snprintf(ext_clean, sizeof(ext_clean), "aac");
	}

	char album_dir[NAME_MAX_BYTES + 32];
	if (year > 0) {
		snprintf(album_dir, sizeof(album_dir), "%d - %s", year, album);
	} else {
		snprintf(album_dir, sizeof(album_dir), "%s", album);
	}
	char file[NAME_MAX_BYTES + 48];
	if (track->track_number > 0) {
		snprintf(file, sizeof(file), "%02d - %s.%s", track->track_number, title, ext_clean);
	} else {
		snprintf(file, sizeof(file), "%s.%s", title, ext_clean);
	}
	int n = snprintf(out, size, "%s/Music/YouTube/%s/%s/%s", root, artist, album_dir, file);
	return n > 0 && (size_t)n < size;
}

bool ytmdl_track_path(const ytm_track_t *track, int year, const char *ext, char *out, size_t size) {
	char root[512];
	root_snapshot(root, sizeof(root));
	return build_track_path(root, track, year, ext, out, size);
}

static bool ensure_dirs(const char *dir) {
	if (!dir || !*dir) {
		return false;
	}
	char path[YTMDL_PATH_MAX];
	int n = snprintf(path, sizeof(path), "%s", dir);
	if (n <= 0 || (size_t)n >= sizeof(path)) {
		return false;
	}
	for (char *p = path + 1; *p; p++) {
		if (*p != '/') {
			continue;
		}
		*p = '\0';
		if (mkdir(path, 0777) != 0 && errno != EEXIST) {
			return false;
		}
		*p = '/';
	}
	if (mkdir(path, 0777) != 0 && errno != EEXIST) {
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// moving the cached file out
// ---------------------------------------------------------------------------

static bool copy_file(const char *src, const char *dst) {
	FILE *in = fopen(src, "rb");
	FILE *out = in ? fopen(dst, "wb") : NULL;
	if (!in || !out) {
		if (in) {
			fclose(in);
		}
		if (out) {
			fclose(out);
			remove(dst);
		}
		return false;
	}
	uint8_t *buf = malloc(COPY_CHUNK);
	bool ok = buf != NULL;
	while (ok) {
		size_t n = fread(buf, 1, COPY_CHUNK, in);
		if (n && fwrite(buf, 1, n, out) != n) {
			ok = false;
		}
		if (n < COPY_CHUNK) {
			if (ferror(in)) {
				ok = false;
			}
			break;
		}
	}
	free(buf);
	if (fclose(in) != 0) {
		ok = false;
	}
	if (fclose(out) != 0) {
		ok = false;
	}
	if (!ok) {
		remove(dst);
	}
	return ok;
}

static int choose_destination(const char *base, const char *ytm_id, char *out, size_t size) {
	// 0 = new path in out, 1 = same track already there (skip), -1 = no slot.
	const char *slash = strrchr(base, '/');
	const char *dot = strrchr(base, '.');
	if (!dot || (slash && dot < slash)) {
		return -1;
	}
	size_t stem_len = (size_t)(dot - base);
	const char *ext = dot + 1;
	for (int n = 1; n <= 9; n++) {
		char candidate[YTMDL_PATH_MAX + 16];
		int written;
		if (n == 1) {
			written = snprintf(candidate, sizeof(candidate), "%.*s.%s", (int)stem_len, base, ext);
		} else {
			written = snprintf(candidate, sizeof(candidate), "%.*s (%d).%s", (int)stem_len, base, n, ext);
		}
		if (written <= 0 || (size_t)written >= sizeof(candidate)) {
			return -1;
		}
		struct stat st;
		if (stat(candidate, &st) != 0) {
			if (snprintf(out, size, "%s", candidate) >= (int)size) {
				return -1;
			}
			return 0;
		}
		char have[YTM_ID_MAX * 2] = "";
		if (ytmtags_read_id(candidate, have, sizeof(have)) && have[0] && strcmp(have, ytm_id) == 0) {
			if (snprintf(out, size, "%s", candidate) >= (int)size) {
				return -1;
			}
			return 1;
		}
	}
	return -1;
}

// ---------------------------------------------------------------------------
// tags and cover
// ---------------------------------------------------------------------------

static const char *fallback_field(const char *value, const char *fallback) {
	return value && value[0] ? value : fallback;
}

static bool image_magic(const uint8_t *d, size_t n) {
	if (d && n >= 2 && d[0] == 0xFF && d[1] == 0xD8) {
		return true;
	}
	return d && n >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G' && d[4] == 0x0D &&
		   d[5] == 0x0A && d[6] == 0x1A && d[7] == 0x0A;
}

static uint8_t *read_whole(const char *path, size_t *out_len) {
	*out_len = 0;
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > (off_t)COVER_MAX_BYTES) {
		return NULL;
	}
	FILE *f = fopen(path, "rb");
	if (!f) {
		return NULL;
	}
	size_t len = (size_t)st.st_size;
	uint8_t *buf = malloc(len);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	if (fread(buf, 1, len, f) != len) {
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	*out_len = len;
	return buf;
}

static void track_cover(const char *cache_path, const ytm_track_t *track, uint8_t **out, size_t *out_len) {
	*out = NULL;
	*out_len = 0;
	const char *slash = strrchr(cache_path, '/');
	const char *dot = strrchr(cache_path, '.');
	if (dot && (!slash || dot > slash)) {
		char cover[560];
		int n = snprintf(cover, sizeof(cover), "%.*s.jpg", (int)(dot - cache_path), cache_path);
		if (n > 0 && (size_t)n < sizeof(cover)) {
			size_t len = 0;
			uint8_t *data = read_whole(cover, &len);
			if (data && image_magic(data, len)) {
				*out = data;
				*out_len = len;
				return;
			}
			free(data);
		}
	}
	if (!track->cover[0]) {
		return;
	}
	char *body = NULL;
	size_t len = 0;
	if (!http_get(track->cover, &body, &len, COVER_MAX_BYTES, FETCH_TIMEOUT_SECS) || !body || len == 0) {
		free(body);
		return;
	}
	if (!image_magic((const uint8_t *)body, len)) {
		free(body);
		return;
	}
	*out = (uint8_t *)body;
	*out_len = len;
}

// ---------------------------------------------------------------------------
// year lookup, cached per album
// ---------------------------------------------------------------------------

static int album_year(const char *album_id) {
	if (!album_id || !*album_id) {
		return 0;
	}
	pthread_mutex_lock(&year_lock);
	for (int i = 0; i < YEAR_CACHE_MAX; i++) {
		if (year_cache[i].id[0] && strcmp(year_cache[i].id, album_id) == 0) {
			int y = year_cache[i].year;
			pthread_mutex_unlock(&year_lock);
			return y;
		}
	}
	pthread_mutex_unlock(&year_lock);

	int year = ytm_album_year(album_id);

	pthread_mutex_lock(&year_lock);
	snprintf(year_cache[year_next].id, sizeof(year_cache[year_next].id), "%s", album_id);
	year_cache[year_next].year = year;
	year_next = (year_next + 1) % YEAR_CACHE_MAX;
	pthread_mutex_unlock(&year_lock);
	return year;
}

// ---------------------------------------------------------------------------
// one track
// ---------------------------------------------------------------------------

static bool do_track(const ytm_track_t *track, const char *root, char *saved_path, size_t saved_size) {
	if (!root[0]) {
		fprintf(stderr, "ytmdl: no card\n");
		return false;
	}
	char album_id[YTM_ID_MAX];
	snprintf(album_id, sizeof(album_id), "%s", track->album_id);
	if (!album_id[0]) {
		ytm_track_album_id(track->id, album_id, sizeof(album_id));
	}
	int year = album_year(album_id);

	ytm_stream_t *stream = malloc(sizeof(*stream));
	if (!stream) {
		return false;
	}
	if (!ytm_track_stream(track->id, stream)) {
		const char *why = ytm_last_error();
		fprintf(stderr, "ytmdl: stream %ld: %s\n", track->id, why && why[0] ? why : "failed");
		free(stream);
		return false;
	}
	char stream_mime[64];
	snprintf(stream_mime, sizeof(stream_mime), "%s", stream->mime);
	char cache_out[512];
	bool started = ytmcache_start(track->id, stream, track->duration, cache_out, sizeof(cache_out));
	free(stream);
	if (!started) {
		const char *why = ytmcache_last_error();
		fprintf(stderr, "ytmdl: cache %ld: %s\n", track->id, why && why[0] ? why : "failed");
		return false;
	}
	ytmcache_wait_idle();

	char cache_path[512];
	if (!ytmcache_has(track->id, stream_mime, cache_path, sizeof(cache_path)) &&
		!ytmcache_find(track->id, cache_path, sizeof(cache_path))) {
		const char *why = ytmcache_last_error();
		fprintf(stderr, "ytmdl: cache %ld incomplete%s%s\n", track->id, why && why[0] ? ": " : "",
				why && why[0] ? why : "");
		return false;
	}

	const char *slash = strrchr(cache_path, '/');
	const char *dot = strrchr(cache_path, '.');
	if (!dot || (slash && dot < slash) || !dot[1]) {
		fprintf(stderr, "ytmdl: cache path without extension: %s\n", cache_path);
		return false;
	}
	const char *ext = dot + 1;

	char dest[YTMDL_PATH_MAX];
	if (!build_track_path(root, track, year, ext, dest, sizeof(dest))) {
		fprintf(stderr, "ytmdl: destination path too long\n");
		return false;
	}

	char id_key[YTM_ID_MAX + 16];
	if (!ytm_key_for(track->id, id_key, sizeof(id_key))) {
		snprintf(id_key, sizeof(id_key), "%ld", track->id);
	}

	char chosen[YTMDL_PATH_MAX];
	int collision = choose_destination(dest, id_key, chosen, sizeof(chosen));
	if (collision == 1) {
		snprintf(saved_path, saved_size, "%s", chosen);
		return true; // already there, same ytm_id
	}
	if (collision != 0) {
		fprintf(stderr, "ytmdl: no free name for %s\n", dest);
		return false;
	}

	const char *dest_slash = strrchr(chosen, '/');
	if (!dest_slash) {
		return false;
	}
	char dir[YTMDL_PATH_MAX];
	int dn = snprintf(dir, sizeof(dir), "%.*s", (int)(dest_slash - chosen), chosen);
	if (dn <= 0 || (size_t)dn >= sizeof(dir) || !ensure_dirs(dir)) {
		fprintf(stderr, "ytmdl: cannot make %s\n", dir);
		return false;
	}
	char part[YTMDL_PATH_MAX + 16];
	int pn = snprintf(part, sizeof(part), "%.*s/.%s.part", (int)(dest_slash - chosen), chosen, dest_slash + 1);
	if (pn <= 0 || (size_t)pn >= sizeof(part)) {
		return false;
	}
	if (!copy_file(cache_path, part)) {
		fprintf(stderr, "ytmdl: copy %s failed\n", cache_path);
		return false;
	}

	uint8_t *cover = NULL;
	size_t cover_len = 0;
	track_cover(cache_path, track, &cover, &cover_len);

	ytmtags_t tags = {
		.title = fallback_field(track->title, "Unknown Title"),
		.artist = fallback_field(track->artist, "Unknown Artist"),
		.album = fallback_field(track->album, "Unknown Album"),
		.album_artist = fallback_field(track->artist, "Unknown Artist"),
		.ytm_id = id_key,
		.track = track->track_number,
		.disc = 1,
		.year = year,
		.cover = cover,
		.cover_len = cover_len,
	};

	bool ok = true;
	if (strcmp(ext, "opus") == 0) {
		ok = ytmtags_write_ogg(part, &tags);
	} else if (strcmp(ext, "aac") == 0) {
		ok = ytmtags_write_id3(part, &tags);
	}
	// .m4a (raw fallback) and any other suffix are left untouched.
	free(cover);
	if (!ok) {
		fprintf(stderr, "ytmdl: tag %s failed\n", part);
		remove(part);
		return false;
	}
	if (rename(part, chosen) != 0) {
		fprintf(stderr, "ytmdl: rename %s failed: %s\n", chosen, strerror(errno));
		remove(part);
		return false;
	}
	snprintf(saved_path, saved_size, "%s", chosen);
	return true;
}

static void execute_track(int slot, const ytm_track_t *track, const char *root) {
	pthread_mutex_lock(&lock);
	active_track_id = track->id;
	snprintf(current_title, sizeof(current_title), "%s",
			 track->title[0] ? track->title : "Unknown Title");
	bool already_cancelled = slot >= 0 && jobs[slot].live && jobs[slot].cancel;
	if (slot >= 0 && jobs[slot].live && jobs[slot].total <= 0) {
		jobs[slot].total = 1;
	}
	pthread_mutex_unlock(&lock);

	char saved[YTMDL_PATH_MAX] = "";
	bool ok = false;
	if (!already_cancelled) {
#ifdef HOST_BUILD
		if (getenv("YTMDL_TEST_FORCE_OK")) {
			ok = true;
		} else
#endif
		{
			ok = do_track(track, root, saved, sizeof(saved));
		}
	}

	pthread_mutex_lock(&lock);
	bool cancelled = already_cancelled || (slot >= 0 && jobs[slot].live && jobs[slot].cancel);
	if (slot >= 0 && jobs[slot].live) {
		job_t *j = &jobs[slot];
		if (j->kind == JOB_TRACK && j->total <= 0) {
			j->total = 1;
		}
		if (cancelled) {
			j->state = YTMDL_JOB_STOPPED;
		} else if (ok) {
			j->done++;
			if (j->kind == JOB_TRACK) {
				j->state = YTMDL_JOB_DONE;
			}
		} else if (j->kind == JOB_TRACK) {
			j->failed++;
			j->state = YTMDL_JOB_FAILED;
			if (j->error[0] == '\0') {
				snprintf(j->error, sizeof(j->error), "download_failed");
			}
		} else {
			j->failed++;
			if (j->error[0] == '\0') {
				snprintf(j->error, sizeof(j->error), "download_failed");
			}
		}
		ensure_job_total_locked(j);
	}
	if (ok && saved[0]) {
		snprintf(last_path, sizeof(last_path), "%s", saved);
	}
	active_track_id = 0;
	if (slot >= 0 && jobs[slot].live && jobs[slot].state != YTMDL_JOB_RUNNING) {
		current_title[0] = '\0';
	}
	recompute_counts_locked();
	pthread_mutex_unlock(&lock);
}

static void run_collection(int slot, job_kind_t kind, const char *id, const char *root) {
	if (!root[0]) {
		pthread_mutex_lock(&lock);
		if (slot >= 0 && jobs[slot].live) {
			job_t *j = &jobs[slot];
			j->failed++;
			ensure_job_total_locked(j);
			j->state = YTMDL_JOB_FAILED;
			snprintf(j->error, sizeof(j->error), "no card");
		}
		recompute_counts_locked();
		pthread_mutex_unlock(&lock);
		return;
	}
	ytm_track_t *tracks = malloc(COLLECTION_PAGE * sizeof(*tracks));
	if (!tracks) {
		pthread_mutex_lock(&lock);
		if (slot >= 0 && jobs[slot].live) {
			job_t *j = &jobs[slot];
			j->failed++;
			ensure_job_total_locked(j);
			j->state = YTMDL_JOB_FAILED;
			snprintf(j->error, sizeof(j->error), "out of memory");
		}
		recompute_counts_locked();
		pthread_mutex_unlock(&lock);
		return;
	}
	pthread_mutex_lock(&lock);
	if (slot >= 0 && jobs[slot].live) {
		// The placeholder becomes its expanded tracks.
		jobs[slot].total = 0;
		jobs[slot].done = 0;
		jobs[slot].failed = 0;
	}
	recompute_counts_locked();
	pthread_mutex_unlock(&lock);

	int offset = 0;
	bool stopped = false;
	bool page_error = false;
	for (;;) {
		pthread_mutex_lock(&lock);
		if (slot >= 0 && jobs[slot].live && jobs[slot].cancel) {
			stopped = true;
			pthread_mutex_unlock(&lock);
			break;
		}
		pthread_mutex_unlock(&lock);
		int n;
#ifdef HOST_BUILD
		const char *fake_tracks = getenv("YTMDL_TEST_FAKE_TRACKS");
		int fake_count = fake_tracks ? atoi(fake_tracks) : 0;
		if (fake_count > 0) {
			n = 0;
			for (int i = 0; i < COLLECTION_PAGE && offset + i < fake_count; i++) {
				ytm_track_t *t = &tracks[n++];
				memset(t, 0, sizeof(*t));
				t->id = 900000 + offset + i;
				snprintf(t->title, sizeof(t->title), "Fake %d", offset + i + 1);
				snprintf(t->artist, sizeof(t->artist), "Fake Artist");
				snprintf(t->album, sizeof(t->album), "Fake Album");
				snprintf(t->album_id, sizeof(t->album_id), "%s", id);
				t->duration = 1;
				t->track_number = offset + i + 1;
				t->streamable = true;
			}
		} else
#endif
		{
			n = kind == JOB_ALBUM ? ytm_album_tracks(id, offset, tracks, COLLECTION_PAGE)
								  : ytm_playlist_tracks(id, offset, tracks, COLLECTION_PAGE);
		}
		if (n < 0) {
			const char *why = ytm_last_error();
			fprintf(stderr, "ytmdl: list %s: %s\n", id, why && why[0] ? why : "failed");
			pthread_mutex_lock(&lock);
			if (slot >= 0 && jobs[slot].live) {
				job_t *j = &jobs[slot];
				j->failed++;
				ensure_job_total_locked(j);
				j->state = YTMDL_JOB_FAILED;
				snprintf(j->error, sizeof(j->error), "%s",
						 why && why[0] ? why : "download_failed");
			}
			recompute_counts_locked();
			pthread_mutex_unlock(&lock);
			page_error = true;
			break;
		}
		if (n == 0) {
			break;
		}
		for (int i = 0; i < n; i++) {
			pthread_mutex_lock(&lock);
			bool cancelled = slot >= 0 && jobs[slot].live && jobs[slot].cancel;
			if (!cancelled && slot >= 0 && jobs[slot].live) {
				job_t *j = &jobs[slot];
				j->total++;
				// Keep the collection's own title (album/playlist name);
				// only borrow the first track's metadata if it had none.
				if (j->title[0] == '\0') {
					snprintf(j->title, sizeof(j->title), "%s", tracks[i].title);
				}
				if (j->artist[0] == '\0') {
					snprintf(j->artist, sizeof(j->artist), "%s", tracks[i].artist);
				}
				if (j->cover[0] == '\0') {
					snprintf(j->cover, sizeof(j->cover), "%s", tracks[i].cover);
				}
			}
			recompute_counts_locked();
			pthread_mutex_unlock(&lock);
			if (cancelled) {
				stopped = true;
				break;
			}
			execute_track(slot, &tracks[i], root);
#ifdef HOST_BUILD
			const char *track_hold = getenv("YTMDL_TEST_TRACK_HOLD_MS");
			if (track_hold && atoi(track_hold) > 0) {
				usleep((useconds_t)atoi(track_hold) * 1000u);
			}
#endif
		}
		if (stopped) {
			break;
		}
		offset += n;
		if (n < COLLECTION_PAGE) {
			break;
		}
	}
	if (stopped) {
		pthread_mutex_lock(&lock);
		if (slot >= 0 && jobs[slot].live) {
			jobs[slot].state = YTMDL_JOB_STOPPED;
		}
		recompute_counts_locked();
		pthread_mutex_unlock(&lock);
	} else if (page_error) {
		pthread_mutex_lock(&lock);
		if (slot >= 0 && jobs[slot].live) {
			jobs[slot].state = YTMDL_JOB_FAILED;
		}
		recompute_counts_locked();
		pthread_mutex_unlock(&lock);
	} else {
		pthread_mutex_lock(&lock);
		if (slot >= 0 && jobs[slot].live && jobs[slot].state == YTMDL_JOB_RUNNING) {
			jobs[slot].state = jobs[slot].failed > 0 ? YTMDL_JOB_FAILED : YTMDL_JOB_DONE;
		}
		recompute_counts_locked();
		pthread_mutex_unlock(&lock);
	}
	free(tracks);
}

static void *worker_main(void *arg);

static bool spawn_worker_locked(void) {
	if (worker_active) {
		return true;
	}
	worker_active = true;
	pthread_t thread;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&attr, 256 * 1024);
	int rc = pthread_create(&thread, &attr, worker_main, NULL);
	pthread_attr_destroy(&attr);
	if (rc != 0) {
		worker_active = false;
		return false;
	}
	return true;
}

static void *worker_main(void *arg) {
	(void)arg;
	thread_be_low_priority("ytm download");
	for (;;) {
		int slot = -1;
		job_kind_t kind = JOB_TRACK;
		ytm_track_t track;
		memset(&track, 0, sizeof(track));
		char id_text[YTM_ID_MAX] = "";
		char root[512];
		pthread_mutex_lock(&lock);
		if (q_count == 0) {
			worker_active = false;
			active_slot = -1;
			active_track_id = 0;
			recompute_counts_locked();
			state = failed_count > 0 ? YTMDL_FAILED : YTMDL_DONE;
			pthread_mutex_unlock(&lock);
			break;
		}
		slot = ready_q[q_head];
		q_head = (q_head + 1) % YTMDL_QUEUE_MAX;
		q_count--;
		active_slot = slot;
		job_t *j = &jobs[slot];
		j->state = YTMDL_JOB_RUNNING;
		kind = j->kind;
		snprintf(id_text, sizeof(id_text), "%s", j->id_text);
		if (kind == JOB_TRACK) {
			track = j->track;
			j->total = 1;
			active_track_id = track.id;
			snprintf(current_title, sizeof(current_title), "%s",
					 j->title[0] ? j->title : (track.title[0] ? track.title : "Unknown Title"));
		} else {
			active_track_id = 0;
			const char *shown = j->title[0] ? j->title : (j->artist[0] ? j->artist : id_text);
			snprintf(current_title, sizeof(current_title), "%s", shown);
		}
		snprintf(root, sizeof(root), "%s", root_dir);
		pthread_mutex_unlock(&lock);

#ifdef HOST_BUILD
		const char *hold = getenv("YTMDL_TEST_HOLD_MS");
		if (hold && atoi(hold) > 0) {
			usleep((useconds_t)atoi(hold) * 1000u);
		}
#endif
		if (kind == JOB_TRACK) {
			execute_track(slot, &track, root);
		} else {
			run_collection(slot, kind, id_text, root);
		}

		pthread_mutex_lock(&lock);
		if (slot >= 0 && jobs[slot].live) {
			if (jobs[slot].removed) {
				jobs[slot].live = false;
				job_count--;
			} else if (jobs[slot].state == YTMDL_JOB_RUNNING) {
				job_t *j = &jobs[slot];
				j->failed++;
				ensure_job_total_locked(j);
				j->state = YTMDL_JOB_FAILED;
			}
		}
		active_slot = -1;
		active_track_id = 0;
		current_title[0] = '\0';
		recompute_counts_locked();
		if (q_count == 0) {
			worker_active = false;
			state = failed_count > 0 ? YTMDL_FAILED : YTMDL_DONE;
		}
		pthread_mutex_unlock(&lock);
	}
	return NULL;
}

static int find_slot_locked(long long id) {
	for (int i = 0; i < YTMDL_QUEUE_MAX; i++) {
		if (jobs[i].live && !jobs[i].removed && jobs[i].id == id) {
			return i;
		}
	}
	return -1;
}

static bool queue_remove_locked(int slot) {
	for (int i = 0; i < q_count; i++) {
		int at = (q_head + i) % YTMDL_QUEUE_MAX;
		if (ready_q[at] == slot) {
			for (int j = i; j < q_count - 1; j++) {
				int cur = (q_head + j) % YTMDL_QUEUE_MAX;
				int nxt = (q_head + j + 1) % YTMDL_QUEUE_MAX;
				ready_q[cur] = ready_q[nxt];
			}
			q_count--;
			q_tail = (q_head + q_count) % YTMDL_QUEUE_MAX;
			return true;
		}
	}
	return false;
}

bool ytmdl_job_conflicts(const ytmdl_job_t *a, const ytmdl_job_t *b) {
	if (!a || !b || a->kind != b->kind) {
		return false;
	}
	if (a->kind == YTMDL_KIND_TRACK) {
		return a->track_id > 0 && a->track_id == b->track_id;
	}
	return a->key[0] && strcmp(a->key, b->key) == 0;
}

static bool pending_duplicate_locked(const job_t *want) {
	ytmdl_job_t cand;
	memset(&cand, 0, sizeof(cand));
	cand.kind = want->kind == JOB_TRACK ? YTMDL_KIND_TRACK
				: want->kind == JOB_ALBUM ? YTMDL_KIND_ALBUM
										  : YTMDL_KIND_PLAYLIST;
	cand.track_id = want->track.id;
	snprintf(cand.key, sizeof(cand.key), "%s", want->id_text);
	for (int i = 0; i < YTMDL_QUEUE_MAX; i++) {
		if (!jobs[i].live || jobs[i].removed) {
			continue;
		}
		if (jobs[i].state != YTMDL_JOB_QUEUED && jobs[i].state != YTMDL_JOB_RUNNING) {
			continue;
		}
		ytmdl_job_t have;
		memset(&have, 0, sizeof(have));
		have.kind = jobs[i].kind == JOB_TRACK ? YTMDL_KIND_TRACK
					: jobs[i].kind == JOB_ALBUM ? YTMDL_KIND_ALBUM
												: YTMDL_KIND_PLAYLIST;
		have.track_id = jobs[i].track.id;
		snprintf(have.key, sizeof(have.key), "%s", jobs[i].id_text);
		if (ytmdl_job_conflicts(&have, &cand)) {
			return true;
		}
	}
	return false;
}

static bool enqueue_job_locked(job_t *job) {
	if (q_count >= YTMDL_QUEUE_MAX) {
		return false;
	}
	if (pending_duplicate_locked(job)) {
		return false;
	}
	int slot = -1;
	for (int i = 0; i < YTMDL_QUEUE_MAX; i++) {
		if (!jobs[i].live) {
			slot = i;
			break;
		}
	}
	if (slot < 0) {
		return false;
	}
	if (q_count == 0 && !worker_active) {
		start_batch_locked();
	}
	memset(&jobs[slot], 0, sizeof(jobs[slot]));
	job->id = next_job_id++;
	job->state = YTMDL_JOB_QUEUED;
	job->live = true;
	jobs[slot] = *job;
	job_count++;
	jobs[slot].in_batch = true;
	jobs[slot].total = 1;
	jobs[slot].done = 0;
	jobs[slot].failed = 0;
	ready_q[q_tail] = slot;
	q_tail = (q_tail + 1) % YTMDL_QUEUE_MAX;
	q_count++;
	recompute_counts_locked();
	state = YTMDL_RUNNING;
	if (!spawn_worker_locked()) {
		jobs[slot].live = false;
		job_count--;
		q_count--;
		q_tail = (q_tail + YTMDL_QUEUE_MAX - 1) % YTMDL_QUEUE_MAX;
		recompute_counts_locked();
		state = YTMDL_FAILED;
		return false;
	}
	return true;
}

bool ytmdl_track_pending(long track_id) {
	if (track_id <= 0) {
		return false;
	}
	pthread_mutex_lock(&lock);
	bool pending = active_track_id == track_id;
	for (int i = 0; i < q_count && !pending; i++) {
		const job_t *j = &jobs[ready_q[(q_head + i) % YTMDL_QUEUE_MAX]];
		if (j->live && j->kind == JOB_TRACK && j->track.id == track_id) {
			pending = true;
		}
	}
	for (int i = 0; i < YTMDL_QUEUE_MAX && !pending; i++) {
		if (jobs[i].live && jobs[i].kind == JOB_TRACK && jobs[i].track.id == track_id &&
			(jobs[i].state == YTMDL_JOB_QUEUED || jobs[i].state == YTMDL_JOB_RUNNING)) {
			pending = true;
		}
	}
	pthread_mutex_unlock(&lock);
	return pending;
}

bool ytmdl_enqueue_track(const ytm_track_t *track) {
	if (!track) {
		return false;
	}
	job_t job;
	memset(&job, 0, sizeof(job));
	job.kind = JOB_TRACK;
	job.track = *track;
	job.track_id = track->id;
	snprintf(job.title, sizeof(job.title), "%s", track->title);
	snprintf(job.artist, sizeof(job.artist), "%s", track->artist);
	snprintf(job.cover, sizeof(job.cover), "%s", track->cover);
	pthread_mutex_lock(&lock);
	bool ok = enqueue_job_locked(&job);
	pthread_mutex_unlock(&lock);
	return ok;
}

static bool enqueue_collection(job_kind_t kind, const char *id, const char *title, const char *artist,
							   const char *cover) {
	if (!id || !id[0]) {
		return false;
	}
	job_t job;
	memset(&job, 0, sizeof(job));
	job.kind = kind;
	snprintf(job.id_text, sizeof(job.id_text), "%s", id);
	if (title) {
		snprintf(job.title, sizeof(job.title), "%s", title);
	}
	if (artist) {
		snprintf(job.artist, sizeof(job.artist), "%s", artist);
	}
	if (cover) {
		snprintf(job.cover, sizeof(job.cover), "%s", cover);
	}
	pthread_mutex_lock(&lock);
	bool ok = enqueue_job_locked(&job);
	pthread_mutex_unlock(&lock);
	return ok;
}

bool ytmdl_enqueue_album(const char *album_id) { return enqueue_collection(JOB_ALBUM, album_id, NULL, NULL, NULL); }

bool ytmdl_enqueue_album_named(const char *album_id, const char *title, const char *artist, const char *cover) {
	return enqueue_collection(JOB_ALBUM, album_id, title, artist, cover);
}

bool ytmdl_enqueue_playlist(const char *playlist_id) {
	return enqueue_collection(JOB_PLAYLIST, playlist_id, NULL, NULL, NULL);
}

bool ytmdl_album_pending(const char *album_id) {
	if (!album_id || !album_id[0]) {
		return false;
	}
	pthread_mutex_lock(&lock);
	bool pending = false;
	for (int i = 0; i < YTMDL_QUEUE_MAX && !pending; i++) {
		if (jobs[i].live && !jobs[i].removed && jobs[i].kind == JOB_ALBUM &&
			strcmp(jobs[i].id_text, album_id) == 0 &&
			(jobs[i].state == YTMDL_JOB_QUEUED || jobs[i].state == YTMDL_JOB_RUNNING)) {
			pending = true;
		}
	}
	pthread_mutex_unlock(&lock);
	return pending;
}

int ytmdl_jobs(ytmdl_job_t *out, int max) {
	if (!out || max <= 0) {
		return 0;
	}
	ytmdl_job_t tmp[YTMDL_QUEUE_MAX];
	int n = 0;
	pthread_mutex_lock(&lock);
	for (int i = 0; i < YTMDL_QUEUE_MAX && n < max && n < YTMDL_QUEUE_MAX; i++) {
		if (!jobs[i].live || jobs[i].removed) {
			continue;
		}
		ytmdl_job_t *o = &tmp[n++];
		memset(o, 0, sizeof(*o));
		o->id = jobs[i].id;
		o->kind = jobs[i].kind == JOB_TRACK ? YTMDL_KIND_TRACK
				   : jobs[i].kind == JOB_ALBUM ? YTMDL_KIND_ALBUM
											   : YTMDL_KIND_PLAYLIST;
		o->state = jobs[i].state;
		o->track_id = jobs[i].track_id;
		o->done = jobs[i].done;
		o->total = jobs[i].total;
		snprintf(o->key, sizeof(o->key), "%s", jobs[i].id_text);
		snprintf(o->title, sizeof(o->title), "%s", jobs[i].title);
		snprintf(o->artist, sizeof(o->artist), "%s", jobs[i].artist);
		snprintf(o->cover, sizeof(o->cover), "%s", jobs[i].cover);
		snprintf(o->error, sizeof(o->error), "%s", jobs[i].error);
		if (o->title[0] == '\0' && jobs[i].kind == JOB_TRACK) {
			snprintf(o->title, sizeof(o->title), "%s", jobs[i].track.title);
		}
	}
	pthread_mutex_unlock(&lock);
	for (int i = 1; i < n; i++) {
		ytmdl_job_t key = tmp[i];
		int j = i - 1;
		while (j >= 0 && tmp[j].id > key.id) {
			tmp[j + 1] = tmp[j];
			j--;
		}
		tmp[j + 1] = key;
	}
	for (int i = 0; i < n; i++) {
		out[i] = tmp[i];
	}
	return n;
}

static void abandon_job_download_locked(const job_t *j) {
	if (!j || !j->live) {
		return;
	}
	if (active_slot >= 0 && jobs[active_slot].live && jobs[active_slot].id == j->id && active_track_id > 0 &&
		ytmcache_downloading_id() == active_track_id) {
		ytmcache_abandon_all();
	}
}

bool ytmdl_job_cancel(long long id) {
	pthread_mutex_lock(&lock);
	int slot = find_slot_locked(id);
	if (slot < 0) {
		pthread_mutex_unlock(&lock);
		return false;
	}
	job_t *j = &jobs[slot];
	if (j->state == YTMDL_JOB_QUEUED) {
		queue_remove_locked(slot);
		j->state = YTMDL_JOB_STOPPED;
		j->cancel = true;
		j->total = 0;
		j->done = 0;
		j->failed = 0;
		recompute_counts_locked();
		if (q_count == 0 && !worker_active) {
			state = failed_count > 0 ? YTMDL_FAILED : YTMDL_DONE;
		}
	} else if (j->state == YTMDL_JOB_RUNNING) {
		j->cancel = true;
		abandon_job_download_locked(j);
		recompute_counts_locked();
	} else {
		pthread_mutex_unlock(&lock);
		return false;
	}
	pthread_mutex_unlock(&lock);
	return true;
}

bool ytmdl_job_remove(long long id) {
	pthread_mutex_lock(&lock);
	int slot = find_slot_locked(id);
	if (slot < 0) {
		pthread_mutex_unlock(&lock);
		return false;
	}
	job_t *j = &jobs[slot];
	if (j->state == YTMDL_JOB_RUNNING) {
		j->cancel = true;
		abandon_job_download_locked(j);
		j->removed = true;
	} else {
		if (j->state == YTMDL_JOB_QUEUED) {
			queue_remove_locked(slot);
		}
		j->live = false;
		job_count--;
	}
	recompute_counts_locked();
	pthread_mutex_unlock(&lock);
	return true;
}

bool ytmdl_job_retry(long long id) {
	pthread_mutex_lock(&lock);
	int slot = find_slot_locked(id);
	if (slot < 0) {
		pthread_mutex_unlock(&lock);
		return false;
	}
	job_t *j = &jobs[slot];
	if (j->state != YTMDL_JOB_FAILED && j->state != YTMDL_JOB_STOPPED) {
		pthread_mutex_unlock(&lock);
		return false;
	}
	if (q_count >= YTMDL_QUEUE_MAX) {
		pthread_mutex_unlock(&lock);
		return false;
	}
	if (q_count == 0 && !worker_active) {
		start_batch_locked();
	}
	j->state = YTMDL_JOB_QUEUED;
	j->cancel = false;
	j->removed = false;
	j->in_batch = true;
	j->done = 0;
	j->total = 1;
	j->failed = 0;
	j->error[0] = '\0';
	ready_q[q_tail] = slot;
	q_tail = (q_tail + 1) % YTMDL_QUEUE_MAX;
	q_count++;
	recompute_counts_locked();
	state = YTMDL_RUNNING;
	bool ok = spawn_worker_locked();
	if (!ok) {
		j->state = YTMDL_JOB_FAILED;
		j->failed = 1;
		ensure_job_total_locked(j);
		q_count--;
		q_tail = (q_tail + YTMDL_QUEUE_MAX - 1) % YTMDL_QUEUE_MAX;
		recompute_counts_locked();
		state = YTMDL_FAILED;
	}
	pthread_mutex_unlock(&lock);
	return ok;
}

int ytmdl_jobs_clear_done(void) {
	int removed = 0;
	pthread_mutex_lock(&lock);
	for (int i = 0; i < YTMDL_QUEUE_MAX; i++) {
		if (!jobs[i].live || jobs[i].removed) {
			continue;
		}
		if (jobs[i].state == YTMDL_JOB_DONE || jobs[i].state == YTMDL_JOB_FAILED ||
			jobs[i].state == YTMDL_JOB_STOPPED) {
			jobs[i].live = false;
			job_count--;
			removed++;
		}
	}
	recompute_counts_locked();
	pthread_mutex_unlock(&lock);
	return removed;
}

bool ytmdl_track_from_path(const char *path, ytm_track_t *out) {
	if (!path || !path[0] || !out) {
		return false;
	}
	long id = ytmcache_track_id(path);
	if (id <= 0) {
		return false;
	}
	memset(out, 0, sizeof(*out));
	out->id = id;
	out->streamable = true;

	song_metadata_t meta;
	metadata_read(path, &meta);
	size_t n = strnlen(meta.title, sizeof(out->title) - 1);
	memcpy(out->title, meta.title, n);
	out->title[n] = '\0';
	n = strnlen(meta.artist, sizeof(out->artist) - 1);
	memcpy(out->artist, meta.artist, n);
	out->artist[n] = '\0';
	n = strnlen(meta.album, sizeof(out->album) - 1);
	memcpy(out->album, meta.album, n);
	out->album[n] = '\0';
	out->track_number = meta.track_number;
	out->duration = ytmcache_duration_secs(path);
	ytmcache_album_id(path, out->album_id, sizeof(out->album_id));
	return true;
}

bool ytmdl_track_saved(const ytm_track_t *track) {
	if (!track || track->id <= 0) {
		return false;
	}
	char root[512];
	root_snapshot(root, sizeof(root));
	if (!root[0]) {
		return false;
	}
	char artist[NAME_MAX_BYTES + 1], album[NAME_MAX_BYTES + 1], title[NAME_MAX_BYTES + 1];
	ytmdl_sanitize(track->artist, "Unknown Artist", artist, sizeof(artist));
	ytmdl_sanitize(track->album, "Unknown Album", album, sizeof(album));
	ytmdl_sanitize(track->title, "Unknown Title", title, sizeof(title));

	char base[768];
	int bn = snprintf(base, sizeof(base), "%s/Music/YouTube/%s", root, artist);
	if (bn <= 0 || (size_t)bn >= sizeof(base)) {
		return false;
	}
	DIR *artist_dir = opendir(base);
	if (!artist_dir) {
		return false;
	}
	bool found = false;
	struct dirent *album_ent;
	while (!found && (album_ent = readdir(artist_dir)) != NULL) {
		if (album_ent->d_name[0] == '.') {
			continue;
		}
		bool album_ok = strcmp(album_ent->d_name, album) == 0;
		if (!album_ok) {
			const char *sep = strstr(album_ent->d_name, " - ");
			album_ok = sep && strcmp(sep + 3, album) == 0;
		}
		if (!album_ok) {
			continue;
		}
		char album_dir[YTMDL_PATH_MAX];
		int an = snprintf(album_dir, sizeof(album_dir), "%s/%s", base, album_ent->d_name);
		if (an <= 0 || (size_t)an >= sizeof(album_dir)) {
			continue;
		}
		DIR *tracks_dir = opendir(album_dir);
		if (!tracks_dir) {
			continue;
		}
		struct dirent *track_ent;
		while (!found && (track_ent = readdir(tracks_dir)) != NULL) {
			if (track_ent->d_name[0] == '.') {
				continue;
			}
			const char *dot = strrchr(track_ent->d_name, '.');
			if (!dot || dot == track_ent->d_name) {
				continue;
			}
			size_t stem_len = (size_t)(dot - track_ent->d_name);
			char stem[NAME_MAX_BYTES + 32];
			if (stem_len >= sizeof(stem)) {
				continue;
			}
			memcpy(stem, track_ent->d_name, stem_len);
			stem[stem_len] = '\0';
			const char *name = stem;
			if (strlen(name) > 5 && isdigit((unsigned char)name[0]) && isdigit((unsigned char)name[1]) &&
				name[2] == ' ' && name[3] == '-' && name[4] == ' ') {
				name += 5;
			}
			if (strcmp(name, title) == 0) {
				found = true;
			}
		}
		closedir(tracks_dir);
	}
	closedir(artist_dir);
	return found;
}

void ytmdl_status(ytmdl_status_t *out) {
	if (!out) {
		return;
	}
	pthread_mutex_lock(&lock);
	recompute_counts_locked();
	out->state = state;
	out->queued = q_count;
	out->total = total_count;
	out->done = done_count;
	out->failed = failed_count;
	snprintf(out->current, sizeof(out->current), "%s", current_title);
	snprintf(out->last_path, sizeof(out->last_path), "%s", last_path);
	pthread_mutex_unlock(&lock);
}

void ytmdl_acknowledge(void) {
	pthread_mutex_lock(&lock);
	if (state != YTMDL_RUNNING) {
		state = YTMDL_IDLE;
	}
	pthread_mutex_unlock(&lock);
}

bool ytmdl_busy(void) {
	pthread_mutex_lock(&lock);
	bool busy = state == YTMDL_RUNNING || worker_active;
	pthread_mutex_unlock(&lock);
	return busy;
}
