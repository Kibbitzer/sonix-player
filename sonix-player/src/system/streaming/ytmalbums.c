#include "ytmalbums.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "src/system/core/config.h"
#include "src/system/db/sqlite3.h"

#define ALBUMS_FILE "/usr/data/ytm_albums.db"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool initialized;
static char db_path[512];
static ytm_album_t albums[YTMALBUMS_MAX];
static int albums_count;

// The database is the disk copy of the array, rewritten whole inside a
// transaction on every change (podcastsubs.c does the same): either the old
// list or the new one lands, never half of it. Reads and writes are serialized
// by the mutex, and a file that is not a database is moved aside and recreated
// rather than breaking the list for the rest of the session.
static bool exec(sqlite3 *db, const char *sql) {
	char *error = NULL;
	if (sqlite3_exec(db, sql, NULL, NULL, &error) != SQLITE_OK) {
		fprintf(stderr, "ytmalbums: %s\n", error ? error : "unknown error");
		sqlite3_free(error);
		return false;
	}
	return true;
}

static void unlink_db(void) {
	if (!db_path[0]) {
		return;
	}
	unlink(db_path);
	char journal[sizeof(db_path) + 16];
	snprintf(journal, sizeof(journal), "%s-journal", db_path);
	unlink(journal);
}

static sqlite3 *connect_db(void) {
	sqlite3 *db = NULL;
	if (sqlite3_open(db_path, &db) != SQLITE_OK) {
		fprintf(stderr, "ytmalbums: cannot open %s: %s\n", db_path, db ? sqlite3_errmsg(db) : "out of memory");
		if (db) {
			sqlite3_close(db);
		}
		return NULL;
	}
	sqlite3_busy_timeout(db, 1000);
	exec(db, "PRAGMA synchronous=NORMAL");
	exec(db, "PRAGMA journal_mode=TRUNCATE");
	exec(db, "PRAGMA cache_size=-64");
	const char *create = "CREATE TABLE IF NOT EXISTS YTM_ALBUMS("
						 "id_text TEXT PRIMARY KEY, title TEXT, artist TEXT, cover TEXT, released TEXT,"
						 "track_count INTEGER DEFAULT 0, hires INTEGER DEFAULT 0, added INTEGER DEFAULT 0)";
	if (!exec(db, create)) {
		sqlite3_close(db);
		unlink_db();
		if (sqlite3_open(db_path, &db) != SQLITE_OK) {
			if (db) {
				sqlite3_close(db);
			}
			return NULL;
		}
		sqlite3_busy_timeout(db, 1000);
		exec(db, "PRAGMA synchronous=NORMAL");
		exec(db, "PRAGMA journal_mode=TRUNCATE");
		exec(db, "PRAGMA cache_size=-64");
		if (!exec(db, create)) {
			sqlite3_close(db);
			return NULL;
		}
	}
	return db;
}

static void auto_path(char *out, size_t size) {
	const char *env = getenv("SONIX_YTM_ALBUMS");
	if (env && env[0]) {
		snprintf(out, size, "%s", env);
		return;
	}
	const char *cfg = config_path();
#ifdef HOST_BUILD
	if (!cfg || !cfg[0]) {
		out[0] = '\0';
		return;
	}
#else
	if (!cfg || !cfg[0]) {
		snprintf(out, size, "%s", ALBUMS_FILE);
		return;
	}
#endif
	const char *slash = strrchr(cfg, '/');
	if (slash) {
		snprintf(out, size, "%.*s/ytm_albums.db", (int)(slash - cfg), cfg);
	} else {
		snprintf(out, size, "ytm_albums.db");
	}
}

static bool save_locked(void) {
	if (!db_path[0]) {
		return true; // memory only
	}
	sqlite3 *db = connect_db();
	if (!db) {
		return false;
	}
	bool ok = exec(db, "BEGIN IMMEDIATE");
	if (ok) {
		ok = exec(db, "DELETE FROM YTM_ALBUMS");
	}
	sqlite3_stmt *stmt = NULL;
	if (ok && sqlite3_prepare_v2(db,
								 "INSERT INTO YTM_ALBUMS(id_text,title,artist,cover,released,track_count,hires,added) "
								 "VALUES(?,?,?,?,?,?,?,?)",
								 -1, &stmt, NULL) != SQLITE_OK) {
		ok = false;
	}
	if (ok) {
		for (int i = 0; i < albums_count; i++) {
			const ytm_album_t *a = &albums[i];
			sqlite3_bind_text(stmt, 1, a->id_text, -1, SQLITE_STATIC);
			sqlite3_bind_text(stmt, 2, a->title, -1, SQLITE_STATIC);
			sqlite3_bind_text(stmt, 3, a->artist, -1, SQLITE_STATIC);
			sqlite3_bind_text(stmt, 4, a->cover, -1, SQLITE_STATIC);
			sqlite3_bind_text(stmt, 5, a->released, -1, SQLITE_STATIC);
			sqlite3_bind_int(stmt, 6, a->track_count);
			sqlite3_bind_int(stmt, 7, a->hires ? 1 : 0);
			// First in the array is the most recently added and the highest.
			sqlite3_bind_int(stmt, 8, albums_count - i);
			if (sqlite3_step(stmt) != SQLITE_DONE) {
				ok = false;
				break;
			}
			sqlite3_reset(stmt);
		}
	}
	if (stmt) {
		sqlite3_finalize(stmt);
	}
	if (ok) {
		ok = exec(db, "COMMIT");
	} else {
		exec(db, "ROLLBACK");
	}
	if (!ok) {
		fprintf(stderr, "ytmalbums: save failed\n");
	}
	sqlite3_close(db);
	return ok;
}

static void merge_missing(ytm_album_t *dst, const ytm_album_t *src) {
#define MERGE_TEXT(field)                                                                                              \
	if (src->field[0] && strcmp(dst->field, src->field) != 0) {                                                        \
		snprintf(dst->field, sizeof(dst->field), "%s", src->field);                                                    \
	}
	MERGE_TEXT(title);
	MERGE_TEXT(artist);
	MERGE_TEXT(cover);
	MERGE_TEXT(released);
#undef MERGE_TEXT
	if (src->track_count > 0) {
		dst->track_count = src->track_count;
	}
	if (src->hires) {
		dst->hires = true;
	}
	dst->id = ytm_id_for(dst->id_text);
}

static void load_locked(void) {
	albums_count = 0;
	if (!db_path[0]) {
		return;
	}
	sqlite3 *db = connect_db();
	if (!db) {
		return;
	}
	sqlite3_stmt *stmt = NULL;
	int rc = SQLITE_OK;
	if (sqlite3_prepare_v2(db,
						   "SELECT id_text,title,artist,cover,released,track_count,hires FROM YTM_ALBUMS "
						   "ORDER BY added DESC",
						   -1, &stmt, NULL) == SQLITE_OK) {
		while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
			const char *id = (const char *)sqlite3_column_text(stmt, 0);
			if (!id || !id[0]) {
				continue;
			}
			ytm_album_t a = {0};
			snprintf(a.id_text, sizeof(a.id_text), "%s", id);
			const char *title = (const char *)sqlite3_column_text(stmt, 1);
			const char *artist = (const char *)sqlite3_column_text(stmt, 2);
			const char *cover = (const char *)sqlite3_column_text(stmt, 3);
			const char *released = (const char *)sqlite3_column_text(stmt, 4);
			snprintf(a.title, sizeof(a.title), "%s", title ? title : "");
			snprintf(a.artist, sizeof(a.artist), "%s", artist ? artist : "");
			snprintf(a.cover, sizeof(a.cover), "%s", cover ? cover : "");
			snprintf(a.released, sizeof(a.released), "%s", released ? released : "");
			a.track_count = sqlite3_column_int(stmt, 5);
			a.hires = sqlite3_column_int(stmt, 6) != 0;
			a.id = ytm_id_for(a.id_text);
			bool duplicate = false;
			for (int i = 0; i < albums_count; i++) {
				if (strcmp(albums[i].id_text, a.id_text) == 0) {
					merge_missing(&albums[i], &a);
					duplicate = true;
					break;
				}
			}
			if (!duplicate && albums_count < YTMALBUMS_MAX) {
				albums[albums_count++] = a;
			}
		}
		sqlite3_finalize(stmt);
		if (rc != SQLITE_DONE) {
			fprintf(stderr, "ytmalbums: read failed: %s\n", sqlite3_errmsg(db));
		}
	}
	sqlite3_close(db);
}

bool ytmalbums_init(const char *path) {
	char resolved[sizeof(db_path)];
	if (path && path[0]) {
		snprintf(resolved, sizeof(resolved), "%s", path);
	} else {
		auto_path(resolved, sizeof(resolved));
	}
	pthread_mutex_lock(&lock);
	snprintf(db_path, sizeof(db_path), "%s", resolved);
	initialized = true;
	load_locked();
	pthread_mutex_unlock(&lock);
	printf("ytmalbums: %d saved albums at %s\n", albums_count, db_path[0] ? db_path : "(memory)");
	return true;
}

static void ensure_init(void) {
	if (!initialized) {
		ytmalbums_init(NULL);
	}
}

int ytmalbums_list(int offset, ytm_album_t *out, int max) {
	ensure_init();
	if (!out || max <= 0 || offset < 0) {
		return 0;
	}
	pthread_mutex_lock(&lock);
	if (offset >= albums_count) {
		pthread_mutex_unlock(&lock);
		return 0;
	}
	int count = albums_count - offset;
	if (count > max) {
		count = max;
	}
	memcpy(out, albums + offset, sizeof(ytm_album_t) * (size_t)count);
	for (int i = 0; i < count; i++) {
		out[i].id = ytm_id_for(out[i].id_text);
	}
	pthread_mutex_unlock(&lock);
	return count;
}

bool ytmalbums_contains(const char *album_id) {
	ensure_init();
	if (!album_id || !album_id[0]) {
		return false;
	}
	pthread_mutex_lock(&lock);
	bool found = false;
	for (int i = 0; i < albums_count && !found; i++) {
		found = strcmp(albums[i].id_text, album_id) == 0;
	}
	pthread_mutex_unlock(&lock);
	return found;
}

bool ytmalbums_add(const ytm_album_t *album) {
	ensure_init();
	if (!album || !album->id_text[0]) {
		return false;
	}
	pthread_mutex_lock(&lock);
	int found = -1;
	for (int i = 0; i < albums_count; i++) {
		if (strcmp(albums[i].id_text, album->id_text) == 0) {
			found = i;
			break;
		}
	}
	if (found >= 0) {
		merge_missing(&albums[found], album);
	} else {
		if (albums_count >= YTMALBUMS_MAX) {
			pthread_mutex_unlock(&lock);
			return false;
		}
		if (albums_count > 0) {
			memmove(&albums[1], &albums[0], sizeof(ytm_album_t) * (size_t)albums_count);
		}
		memset(&albums[0], 0, sizeof(albums[0]));
		snprintf(albums[0].id_text, sizeof(albums[0].id_text), "%s", album->id_text);
		merge_missing(&albums[0], album);
		albums_count++;
	}
	bool ok = save_locked();
	pthread_mutex_unlock(&lock);
	return ok;
}

bool ytmalbums_remove(const char *album_id) {
	ensure_init();
	if (!album_id || !album_id[0]) {
		return false;
	}
	pthread_mutex_lock(&lock);
	int found = -1;
	for (int i = 0; i < albums_count; i++) {
		if (strcmp(albums[i].id_text, album_id) == 0) {
			found = i;
			break;
		}
	}
	bool ok = true;
	if (found >= 0) {
		for (int i = found; i + 1 < albums_count; i++) {
			albums[i] = albums[i + 1];
		}
		albums_count--;
		ok = save_locked();
	}
	pthread_mutex_unlock(&lock);
	return ok;
}
