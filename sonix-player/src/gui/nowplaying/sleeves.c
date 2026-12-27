#include "sleeves.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "src/gui/nowplaying/cover.h"
#include "src/system/core/utils.h"
#include "src/system/library/library.h"

#define SLEEVES_MAGIC 0x31784453564C53ULL
#define SLEEVES_SCHEMA 1
#define SLEEVES_BATCH 32

typedef struct {
	uint64_t magic;
	uint32_t schema;
	uint32_t side;
} sl_head_t;

typedef struct {
	uint64_t album;
	uint64_t version;
} sl_entry_t;

typedef struct {
	uint64_t album;
	int place;
} sl_map_t;

typedef struct {
	int place;
	uint64_t album, version;
} sl_pending_t;

static pthread_mutex_t sl_lock = PTHREAD_MUTEX_INITIALIZER;
static bool sl_started;

static char sl_root[512];
static char sl_file[600], sl_index[600];
static int sl_fd = -1, sl_ifd = -1;
static bool sl_opened;

static sl_entry_t *sl_entries;
static int sl_count, sl_cap;

static sl_map_t *sl_map;
static int sl_map_n;
static bool sl_map_dirty;

static sl_pending_t sl_pending[SLEEVES_BATCH];
static int sl_pending_n;

static struct {
	uint8_t *record;
	int place;
	unsigned drawn;
} sl_lru[SLEEVES_CACHE];
static unsigned sl_clock;

static bool sl_fast_motion;
static int sl_here;

static struct {
	char name[192];
	char path[512];
	uint64_t version;
} *sl_rows;
static int sl_rows_n;
static volatile bool sl_rows_ready;
static volatile int sl_rows_gen;
static volatile int sl_rows_count;
static volatile int sl_rows_current_gen;
static volatile int sl_rows_rev;

static uint64_t sl_fnv(uint64_t h, const char *s) {
	for (; *s; s++) {
		h ^= (uint8_t)*s;
		h *= 1099511628211ULL;
	}
	return h;
}
static uint64_t sl_album_hash(const char *album) {
	if (!album || !album[0]) {
		return 0;
	}
	uint64_t h = sl_fnv(1469598103934665603ULL, album);
	return h ? h : 1;
}

uint64_t sleeves_path_version(const char *path) {
	if (!path || !path[0]) {
		return 0;
	}
	uint64_t h = cover_art_stamp(path);
	return h ? h : 1;
}

static void sl_flush_locked(void) {
	if (sl_pending_n == 0 || sl_ifd < 0 || sl_fd < 0) {
		sl_pending_n = 0;
		return;
	}
	/* Every entry was written to the index as its record landed; this only
	 * pushes the file's dirty pages down every batch of records. */
	fdatasync(sl_fd);
	fdatasync(sl_ifd);
	sl_pending_n = 0;
}
static void sl_close_locked(void) {
	sl_flush_locked();
	for (int i = 0; i < SLEEVES_CACHE; i++) {
		free(sl_lru[i].record);
		sl_lru[i].record = NULL;
		sl_lru[i].drawn = 0;
		sl_lru[i].place = -1;
	}
	sl_clock = 0;
	if (sl_fd >= 0) {
		close(sl_fd);
	}
	if (sl_ifd >= 0) {
		close(sl_ifd);
	}
	sl_fd = sl_ifd = -1;
	free(sl_entries);
	sl_entries = NULL;
	sl_count = sl_cap = 0;
	free(sl_map);
	sl_map = NULL;
	sl_map_n = 0;
	sl_map_dirty = false;
	sl_opened = false;
}

static void sl_add_entry_locked(uint64_t album, uint64_t version, int *out_place) {
	if (sl_count == sl_cap) {
		int cap = sl_cap ? sl_cap * 2 : 256;
		sl_entry_t *grown = realloc(sl_entries, (size_t)cap * sizeof(*grown));
		if (!grown) {
			*out_place = -1;
			return;
		}
		memset(grown + sl_cap, 0, (size_t)(cap - sl_cap) * sizeof(*grown));
		sl_entries = grown;
		sl_cap = cap;
	}
	*out_place = sl_count;
	sl_entries[sl_count++] = (sl_entry_t){album, version};
	sl_map_dirty = true;
}

static void sl_ensure_open_locked(void) {
	if (sl_opened) {
		return;
	}
	if (!sl_root[0]) {
		cover_cache_root(sl_root, sizeof(sl_root));
		if (!sl_root[0]) {
			return;
		}
	}
	char parent[600];
	if (snprintf(parent, sizeof(parent), "%s/.local", sl_root) < (int)sizeof(parent)) {
		mkdir(parent, 0755);
	}
	if (snprintf(sl_file, sizeof(sl_file), "%s/.local/sleeves", sl_root) >= (int)sizeof(sl_file) ||
		snprintf(sl_index, sizeof(sl_index), "%s/.local/sleeves-index", sl_root) >= (int)sizeof(sl_index)) {
		return;
	}
	sl_ifd = open(sl_index, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (sl_ifd < 0) {
		return;
	}
	sl_fd = open(sl_file, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (sl_fd < 0) {
		close(sl_ifd);
		sl_ifd = -1;
		return;
	}
	sl_head_t head = {SLEEVES_MAGIC, SLEEVES_SCHEMA, SLEEVES_SIDE};
	sl_head_t got;
	struct stat ist, rst;
	bool valid = fstat(sl_ifd, &ist) == 0 && fstat(sl_fd, &rst) == 0 && ist.st_size >= (off_t)sizeof(sl_head_t) &&
				 pread(sl_ifd, &got, sizeof(got), 0) == (ssize_t)sizeof(got) && got.magic == head.magic &&
				 got.schema == head.schema && got.side == head.side;
	if (!valid) {
		ftruncate(sl_ifd, 0);
		ftruncate(sl_fd, 0);
		pwrite(sl_ifd, &head, sizeof(head), 0);
		sl_opened = true;
		return;
	}
	long n = (long)((ist.st_size - (off_t)sizeof(sl_head_t)) / (off_t)sizeof(sl_entry_t));
	long m = (long)(rst.st_size / SLEEVES_RECORD);
	if (m < n) {
		n = m;
	}
	if (n > 0 && n < 1000000) {
		sl_entry_t *ent = malloc((size_t)n * sizeof(*ent));
		if (ent && pread(sl_ifd, ent, (size_t)n * sizeof(*ent), sizeof(sl_head_t)) == (ssize_t)((size_t)n * sizeof(*ent))) {
			sl_entries = ent;
			sl_count = sl_cap = (int)n;
			sl_map_dirty = true;
		} else {
			free(ent);
		}
	}
	sl_opened = true;
}

static int sl_map_cmp(const void *a, const void *b) {
	const sl_map_t *x = a, *y = b;
	if (x->album != y->album) {
		return x->album < y->album ? -1 : 1;
	}
	return x->place < y->place ? -1 : x->place > y->place ? 1 : 0;
}

static void sl_map_build_locked(void) {
	if (!sl_map_dirty) {
		return;
	}
	free(sl_map);
	sl_map = NULL;
	sl_map_n = 0;
	sl_map_dirty = false;
	int n = 0;
	for (int i = 0; i < sl_count; i++) {
		if (sl_entries[i].album) {
			n++;
		}
	}
	if (n == 0) {
		return;
	}
	sl_map = malloc((size_t)n * sizeof(*sl_map));
	if (!sl_map) {
		return;
	}
	for (int i = 0; i < sl_count; i++) {
		if (sl_entries[i].album) {
			sl_map[sl_map_n++] = (sl_map_t){sl_entries[i].album, i};
		}
	}
	/* sort by album then place (qsort: a library of a thousand albums) */
	int out = 0;
	qsort(sl_map, (size_t)sl_map_n, sizeof(*sl_map), sl_map_cmp);
	while (sl_map_n > 0 && sl_map[sl_map_n - 1].album == 0) {
		sl_map_n--;
	}
	/* keep the highest place for each album */
	for (int i = 0; i < sl_map_n; i++) {
		if (out && sl_map[out - 1].album == sl_map[i].album) {
			sl_map[out - 1] = sl_map[i];
		} else {
			sl_map[out++] = sl_map[i];
		}
	}
	sl_map_n = out;
}

static int sl_map_find_locked(uint64_t album) {
	if (!album) {
		return -1;
	}
	sl_map_build_locked();
	int lo = 0, hi = sl_map_n - 1;
	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		if (sl_map[mid].album == album) {
			return sl_map[mid].place;
		}
		if (sl_map[mid].album < album) {
			lo = mid + 1;
		} else {
			hi = mid - 1;
		}
	}
	return -1;
}

void sleeves_set_cache_dir(const char *root) {
	pthread_mutex_lock(&sl_lock);
	sl_close_locked();
	if (root) {
		snprintf(sl_root, sizeof(sl_root), "%s", root);
	} else {
		sl_root[0] = '\0';
	}
	pthread_mutex_unlock(&sl_lock);
}

void sleeves_drop_cache(void) {
	pthread_mutex_lock(&sl_lock);
	for (int i = 0; i < SLEEVES_CACHE; i++) {
		sl_lru[i].drawn = 0;
	}
	sl_clock = 0;
	pthread_mutex_unlock(&sl_lock);
}

void sleeves_set_motion(bool fast) {
	__atomic_store_n(&sl_fast_motion, fast, __ATOMIC_RELEASE);
}

void sleeves_set_here(int index) {
	__atomic_store_n(&sl_here, index < 0 ? 0 : index, __ATOMIC_RELEASE);
}

bool sleeves_put(const char *album, uint64_t version, const uint16_t *pixels, int w, int h, int stride) {
	if (!album || !album[0] || !pixels || w <= 0 || h <= 0 || stride <= 0) {
		return false;
	}
	uint64_t hash = sl_album_hash(album);
	if (!hash) {
		return false;
	}
	uint16_t *stretched = NULL;
	const uint16_t *src = pixels;
	int sstride = stride;
	if (w != FLOW_PACK_SIDE || h != FLOW_PACK_SIDE) {
		stretched = malloc((size_t)FLOW_PACK_SIDE * FLOW_PACK_SIDE * 2);
		if (!stretched) {
			return false;
		}
		flow_stretch(pixels, w, h, stride, stretched);
		src = stretched;
		sstride = FLOW_PACK_SIDE;
	}
	uint8_t *record = malloc(SLEEVES_RECORD);
	if (!record) {
		free(stretched);
		return false;
	}
	memcpy(record, &hash, 8);
	flow_pack(src, sstride, record + 8);
	free(stretched);

	pthread_mutex_lock(&sl_lock);
	sl_ensure_open_locked();
	if (!sl_opened || sl_fd < 0) {
		pthread_mutex_unlock(&sl_lock);
		free(record);
		return false;
	}
	int place = sl_map_find_locked(hash);
	if (place >= 0) {
		/* entry exists: only rewrite when the version actually changed */
		if (sl_entries[place].version == version) {
			/* still verify the record header so a cut-short write is repaired */
			uint64_t hdr = 0;
			if (pread(sl_fd, &hdr, 8, (off_t)place * SLEEVES_RECORD) == 8 && hdr == hash) {
				pthread_mutex_unlock(&sl_lock);
				free(record);
				return true;
			}
		}
	} else {
		sl_add_entry_locked(hash, version, &place);
		if (place < 0) {
			pthread_mutex_unlock(&sl_lock);
			free(record);
			return false;
		}
	}
	bool ok = pwrite(sl_fd, record, SLEEVES_RECORD, (off_t)place * SLEEVES_RECORD) == SLEEVES_RECORD;
	free(record);
	if (!ok) {
		pthread_mutex_unlock(&sl_lock);
		return false;
	}
	bool album_changed = sl_entries[place].album != hash;
	if (album_changed || sl_entries[place].version != version) {
		sl_entries[place] = (sl_entry_t){hash, version};
		if (album_changed) {
			sl_map_dirty = true;
		}
	}
	for (int i = 0; i < SLEEVES_CACHE; i++) {
		if (sl_lru[i].place == place) {
			sl_lru[i].drawn = 0; /* a rewritten place must be read again */
		}
	}
	/* The record is already on the card; write its index entry now, so a
	 * player powered off after a few albums still finds them next time. */
	sl_entry_t entry = {hash, version};
	pwrite(sl_ifd, &entry, sizeof(entry), (off_t)sizeof(sl_head_t) + (off_t)place * (off_t)sizeof(entry));
	sl_pending[sl_pending_n++] = (sl_pending_t){place, hash, version};
	if (sl_pending_n >= SLEEVES_BATCH) {
		sl_flush_locked();
	}
	pthread_mutex_unlock(&sl_lock);
	return true;
}

bool sleeves_get(const char *album, uint64_t version, const uint8_t **packed, int *w, int *h) {
	if (!album || !album[0]) {
		return false;
	}
	uint64_t hash = sl_album_hash(album);
	if (!hash) {
		return false;
	}
	pthread_mutex_lock(&sl_lock);
	sl_ensure_open_locked();
	if (!sl_opened || sl_fd < 0) {
		pthread_mutex_unlock(&sl_lock);
		return false;
	}
	int place = sl_map_find_locked(hash);
	if (place < 0 || place >= sl_count || sl_entries[place].album != hash || sl_entries[place].version != version) {
		pthread_mutex_unlock(&sl_lock);
		return false;
	}
	for (int i = 0; i < SLEEVES_CACHE; i++) {
		if (sl_lru[i].drawn && sl_lru[i].place == place) {
			sl_lru[i].drawn = ++sl_clock;
			if (packed) {
				*packed = sl_lru[i].record + 8;
			}
			if (w) {
				*w = SLEEVES_SIDE;
			}
			if (h) {
				*h = SLEEVES_SIDE;
			}
			pthread_mutex_unlock(&sl_lock);
			return true;
		}
	}
	int use = 0;
	for (int i = 0; i < SLEEVES_CACHE; i++) {
		if (!sl_lru[i].drawn) {
			use = i;
			break;
		}
		if (sl_lru[i].drawn < sl_lru[use].drawn) {
			use = i;
		}
	}
	if (!sl_lru[use].record) {
		sl_lru[use].record = malloc(SLEEVES_RECORD);
		if (!sl_lru[use].record) {
			pthread_mutex_unlock(&sl_lock);
			return false;
		}
	}
	uint8_t *record = sl_lru[use].record;
	bool ok = pread(sl_fd, record, SLEEVES_RECORD, (off_t)place * SLEEVES_RECORD) == SLEEVES_RECORD;
	uint64_t hdr = 0;
	if (ok) {
		memcpy(&hdr, record, 8);
		ok = hdr == hash;
	}
	if (!ok) {
		/* A place whose record is not this album's is dropped: it is packed again. */
		sl_entries[place].album = 0;
		sl_entries[place].version = 0;
		sl_map_dirty = true;
		sl_lru[use].drawn = 0;
		sl_lru[use].place = -1;
		pthread_mutex_unlock(&sl_lock);
		return false;
	}
	sl_lru[use].place = place;
	sl_lru[use].drawn = ++sl_clock;
	if (packed) {
		*packed = record + 8;
	}
	if (w) {
		*w = SLEEVES_SIDE;
	}
	if (h) {
		*h = SLEEVES_SIDE;
	}
	pthread_mutex_unlock(&sl_lock);
	return true;
}

bool sleeves_has(const char *album) {
	if (!album || !album[0]) {
		return false;
	}
	pthread_mutex_lock(&sl_lock);
	sl_ensure_open_locked();
	int place = sl_opened ? sl_map_find_locked(sl_album_hash(album)) : -1;
	bool has = place >= 0 && place < sl_count && sl_entries[place].album != 0;
	pthread_mutex_unlock(&sl_lock);
	return has;
}

void sleeves_prefetch(const sleeves_prefetch_t *wants, int n) {
	if (!wants || n <= 0) {
		return;
	}
	int places[64];
	int count = 0;
	pthread_mutex_lock(&sl_lock);
	sl_ensure_open_locked();
	if (sl_opened && sl_fd >= 0) {
		for (int i = 0; i < n && count < 64; i++) {
			uint64_t hash = sl_album_hash(wants[i].album);
			if (!hash) {
				continue;
			}
			int place = sl_map_find_locked(hash);
			if (place >= 0 && place < sl_count && sl_entries[place].album == hash &&
				sl_entries[place].version == wants[i].version) {
				places[count++] = place;
			}
		}
		if (count > 1) {
			for (int i = 1; i < count; i++) {
				int v = places[i], j = i - 1;
				while (j >= 0 && places[j] > v) {
					places[j + 1] = places[j];
					j--;
				}
				places[j + 1] = v;
			}
		}
		for (int i = 0; i < count;) {
			int j = i + 1;
			while (j < count && places[j] == places[j - 1] + 1) {
				j++;
			}
			posix_fadvise(sl_fd, (off_t)places[i] * SLEEVES_RECORD, (off_t)(places[j - 1] - places[i] + 1) * SLEEVES_RECORD,
						  POSIX_FADV_WILLNEED);
			i = j;
		}
	}
	pthread_mutex_unlock(&sl_lock);
}

int sleeves_rows_revision(void) { return __atomic_load_n(&sl_rows_gen, __ATOMIC_ACQUIRE); }
bool sleeves_rows_ready(void) { return __atomic_load_n(&sl_rows_ready, __ATOMIC_ACQUIRE) && __atomic_load_n(&sl_rows_count, __ATOMIC_ACQUIRE) > 0; }
int sleeves_row_count(void) { return __atomic_load_n(&sl_rows_count, __ATOMIC_ACQUIRE); }

bool sleeves_row_at(int index, char *name, size_t name_size, char *path, size_t path_size, uint64_t *version) {
	if (index < 0 || index >= __atomic_load_n(&sl_rows_count, __ATOMIC_ACQUIRE) || !sl_rows) {
		return false;
	}
	pthread_mutex_lock(&sl_lock);
	/* the row array is only replaced under the lock; copying under it is safe */
	if (index >= sl_rows_n || !sl_rows_ready) {
		pthread_mutex_unlock(&sl_lock);
		return false;
	}
	if (name && name_size) {
		snprintf(name, name_size, "%s", sl_rows[index].name);
	}
	if (path && path_size) {
		snprintf(path, path_size, "%s", sl_rows[index].path);
	}
	if (version) {
		*version = sl_rows[index].version;
	}
	pthread_mutex_unlock(&sl_lock);
	return true;
}

void sleeves_window_reset(sleeves_window_t *w) {
	if (w) {
		memset(w, 0, sizeof(*w));
	}
}

bool sleeves_window_add(sleeves_window_t *w, const char *name, const char *path) {
	if (!w || w->written < 0 || w->written >= SLEEVES_WINDOW) {
		return false;
	}
	sleeves_window_row_t *r = &w->rows[w->written++];
	snprintf(r->name, sizeof(r->name), "%s", name ? name : "");
	snprintf(r->path, sizeof(r->path), "%s", path ? path : "");
	return true;
}

static bool sl_row_cb(const char *name, const char *path, const char *artist, void *user) {
	(void)artist;
	return sleeves_window_add(user, name, path);
}

typedef struct {
	char name[192];
	char path[512];
	uint64_t version;
} sl_temp_row_t;

static bool sl_read_rows(void) {
	if (!library_is_open()) {
		return false;
	}
	unsigned rev = library_revision(LIBRARY_LIST_ALBUMS);
	library_index_t *ix = library_index_open(LIBRARY_LIST_ALBUMS, LIBRARY_FILTER_NONE, NULL, LIBRARY_ORDER_DEFAULT, false);
	if (!ix) {
		return false;
	}
	sl_temp_row_t *tmp = NULL;
	int cap = 0, n = 0;
	bool ok = true;
	for (int offset = 0; ok;) {
		while (__atomic_load_n(&sl_fast_motion, __ATOMIC_ACQUIRE)) {
			usleep(20000);
			if (library_revision(LIBRARY_LIST_ALBUMS) != rev) {
				ok = false;
				break;
			}
		}
		if (!ok) {
			break;
		}
		sleeves_window_t f;
		sleeves_window_reset(&f);
		library_index_window(ix, offset, SLEEVES_WINDOW, sl_row_cb, &f);
		if (f.written <= 0) {
			break;
		}
		if (n + f.written > cap) {
			int ncap = cap ? cap * 2 : 256;
			while (ncap < n + f.written) {
				ncap *= 2;
			}
			sl_temp_row_t *grown = realloc(tmp, (size_t)ncap * sizeof(*grown));
			if (!grown) {
				ok = false;
				break;
			}
			tmp = grown;
			cap = ncap;
		}
		for (int i = 0; i < f.written; i++) {
			sl_temp_row_t *r = &tmp[n++];
			snprintf(r->name, sizeof(r->name), "%s", f.rows[i].name);
			snprintf(r->path, sizeof(r->path), "%s", f.rows[i].path);
			r->version = sleeves_path_version(r->path);
		}
		if (f.written < SLEEVES_WINDOW) {
			break;
		}
		offset += f.written;
		usleep(1000); /* yield the card to the interface */
		if (library_revision(LIBRARY_LIST_ALBUMS) != rev) {
			ok = false;
		}
	}
	library_index_close(ix);
	if (!ok || n <= 0) {
		free(tmp);
		return false;
	}
	pthread_mutex_lock(&sl_lock);
	free(sl_rows);
	sl_rows = calloc((size_t)n, sizeof(*sl_rows));
	if (sl_rows) {
		for (int i = 0; i < n; i++) {
			snprintf(sl_rows[i].name, sizeof(sl_rows[i].name), "%s", tmp[i].name);
			snprintf(sl_rows[i].path, sizeof(sl_rows[i].path), "%s", tmp[i].path);
			sl_rows[i].version = tmp[i].version;
		}
		sl_rows_n = n;
		__atomic_store_n(&sl_rows_count, n, __ATOMIC_RELEASE);
		__atomic_store_n(&sl_rows_ready, true, __ATOMIC_RELEASE);
		__atomic_fetch_add(&sl_rows_rev, 1, __ATOMIC_ACQ_REL);
		__atomic_store_n(&sl_rows_gen, __atomic_load_n(&sl_rows_rev, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
	}
	pthread_mutex_unlock(&sl_lock);
	free(tmp);
	return sl_rows != NULL;
}

static bool sl_row_copy(int index, char *name, size_t name_size, char *path, size_t path_size, uint64_t *version) {
	pthread_mutex_lock(&sl_lock);
	if (!sl_rows || index < 0 || index >= sl_rows_n) {
		pthread_mutex_unlock(&sl_lock);
		return false;
	}
	if (name && name_size) {
		snprintf(name, name_size, "%s", sl_rows[index].name);
	}
	if (path && path_size) {
		snprintf(path, path_size, "%s", sl_rows[index].path);
	}
	if (version) {
		*version = sl_rows[index].version;
	}
	pthread_mutex_unlock(&sl_lock);
	return true;
}

static bool sl_row_set_version(int index, uint64_t version) {
	pthread_mutex_lock(&sl_lock);
	if (!sl_rows || index < 0 || index >= sl_rows_n || sl_rows[index].version == version) {
		pthread_mutex_unlock(&sl_lock);
		return false;
	}
	sl_rows[index].version = version;
	__atomic_fetch_add(&sl_rows_rev, 1, __ATOMIC_ACQ_REL);
	__atomic_store_n(&sl_rows_gen, __atomic_load_n(&sl_rows_rev, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
	pthread_mutex_unlock(&sl_lock);
	return true;
}

static void *sl_worker(void *arg) {
	(void)arg;
	thread_be_low_priority("sleeves");
	unsigned last_lib_rev = 0;
	bool have_lib_rev = false;
	uint32_t pass_at = 0;
	int seen_here = -1;
	while (1) {
		if (!library_is_open()) {
			usleep(200000);
			continue;
		}
		unsigned rev = library_revision(LIBRARY_LIST_ALBUMS);
		if (!sl_rows_ready || !have_lib_rev || rev != last_lib_rev) {
			if (sl_read_rows()) {
				last_lib_rev = rev;
				have_lib_rev = true;
			} else {
				usleep(200000);
				continue;
			}
		}
		if (!sl_rows_ready) {
			usleep(100000);
			continue;
		}
		if (__atomic_load_n(&sl_fast_motion, __ATOMIC_ACQUIRE)) {
			usleep(20000);
			continue;
		}
		int n = __atomic_load_n(&sl_rows_count, __ATOMIC_ACQUIRE);
		if (n <= 0) {
			usleep(100000);
			continue;
		}
		int here = __atomic_load_n(&sl_here, __ATOMIC_ACQUIRE);
		if (here >= 0 && here < n && here != seen_here) {
			seen_here = here;
			pass_at = (uint32_t)here;
		} else if (pass_at == 0 && here >= 0 && here < n) {
			pass_at = (uint32_t)here;
		}
		int index = (int)(pass_at % (uint32_t)n);
		pass_at++;
		char album[192], path[512];
		uint64_t version;
		if (!sl_row_copy(index, album, sizeof(album), path, sizeof(path), &version) || !path[0]) {
			continue;
		}
		/* Refresh the artwork stamp as a full pass goes by: a replaced cover
		 * file is noticed without waiting for a library rescan. */
		uint64_t nowver = sleeves_path_version(path);
		if (nowver != version) {
			sl_row_set_version(index, nowver);
			version = nowver;
		}
		const uint8_t *dummy = NULL;
		int w = 0, h = 0;
		if (sleeves_get(album, version, &dummy, &w, &h)) {
			usleep(2000);
			continue;
		}
		cover_image_t img;
		memset(&img, 0, sizeof(img));
		bool got = false;
		bool changed = sleeves_has(album); // a version mismatch on an existing album means the art changed
		if (changed) {
			got = cover_thumb_refresh(path, false, SLEEVES_SIDE, &img);
			cover_image_t list_img;
			memset(&list_img, 0, sizeof(list_img));
			if (cover_thumb_refresh(path, false, 72, &list_img)) {
				cover_free(&list_img);
			}
		} else {
			// Also warm the list rows' 72 px size in the same source decode: the
			// albums list then finds its cover cached on the first scroll frame.
			static const int warm_sizes[] = {SLEEVES_SIDE, 72};
			got = cover_thumb_warm_cover(path, warm_sizes, 2, SLEEVES_SIDE, &img) && img.pixels != NULL;
		}
		if (got && img.pixels) {
			int iw = (int)img.dsc.header.w, ih = (int)img.dsc.header.h;
			int stride = img.dsc.header.stride ? (int)img.dsc.header.stride / 2 : iw;
			sleeves_put(album, version, (const uint16_t *)img.pixels, iw, ih, stride);
			cover_free(&img);
		} else if (got) {
			cover_free(&img);
		}
		if (pass_at % (uint32_t)n == 0) {
			/* a full pass done: settle before re-statting the card */
			for (int k = 0; k < 50 && !__atomic_load_n(&sl_fast_motion, __ATOMIC_ACQUIRE); k++) {
				usleep(100000);
			}
		} else {
			usleep(5000);
		}
	}
	return NULL;
}

void sleeves_start(void) {
	pthread_mutex_lock(&sl_lock);
	if (sl_started) {
		pthread_mutex_unlock(&sl_lock);
		return;
	}
	sl_started = true;
	pthread_mutex_unlock(&sl_lock);
	pthread_t t;
	if (pthread_create(&t, NULL, sl_worker, NULL) == 0) {
		pthread_detach(t);
	}
}
