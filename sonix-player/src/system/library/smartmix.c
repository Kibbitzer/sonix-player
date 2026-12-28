#include "smartmix.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/system/library/library.h"

typedef struct {
	char (*pool)[SMARTMIX_PATH_MAX];
	int count;
	int cap;
	const char *skip;
} mix_ctx_t;

static bool mix_add(mix_ctx_t *ctx, const char *path) {
	if (!path || !path[0] || (ctx->skip && strcmp(path, ctx->skip) == 0)) {
		return true;
	}
	for (int i = 0; i < ctx->count; i++) {
		if (strcmp(ctx->pool[i], path) == 0) {
			return true;
		}
	}
	if (ctx->count < ctx->cap) {
		snprintf(ctx->pool[ctx->count], SMARTMIX_PATH_MAX, "%s", path);
		ctx->count++;
	}
	return ctx->count < ctx->cap;
}

static bool mix_row(const char *name, const char *path, const char *artist, void *user) {
	(void)name;
	(void)artist;
	return mix_add((mix_ctx_t *)user, path);
}

static uint32_t next_rand(uint32_t *state) {
	uint32_t x = *state ? *state : 1u;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*state = x;
	return x;
}

void smartmix_shuffle(char (*paths)[SMARTMIX_PATH_MAX], int count, unsigned seed) {
	uint32_t state = seed ? (uint32_t)seed : 1u;
	for (int i = count - 1; i > 0; i--) {
		int j = (int)(next_rand(&state) % (uint32_t)(i + 1));
		char tmp[SMARTMIX_PATH_MAX];
		memcpy(tmp, paths[i], sizeof(tmp));
		memcpy(paths[i], paths[j], sizeof(tmp));
		memcpy(paths[j], tmp, sizeof(tmp));
	}
}

int smartmix_build(const char *seed_path, int want, unsigned seed, char out[][SMARTMIX_PATH_MAX], int max_out) {
	if (!out || max_out <= 0 || !library_is_open()) {
		return 0;
	}
	if (want < SMARTMIX_WANT_MIN) {
		want = SMARTMIX_WANT_MIN;
	}
	if (want > SMARTMIX_WANT_MAX) {
		want = SMARTMIX_WANT_MAX;
	}
	if (want > max_out) {
		want = max_out;
	}
	char (*pool)[SMARTMIX_PATH_MAX] = calloc(SMARTMIX_POOL_MAX, SMARTMIX_PATH_MAX);
	if (!pool) {
		return 0;
	}
	mix_ctx_t ctx = {.pool = pool, .count = 0, .cap = SMARTMIX_POOL_MAX, .skip = seed_path};

	char artist[256] = "";
	char album[256] = "";
	char title[256] = "";
	library_album_info_t album_info;
	memset(&album_info, 0, sizeof(album_info));
	bool have_album = false;
	if (seed_path && seed_path[0]) {
		library_track_names(seed_path, title, sizeof(title), artist, sizeof(artist));
		if (library_track_album_value(seed_path, album, sizeof(album))) {
			have_album = library_album_info(album, &album_info);
		}
	}

	// Closest candidates first: same genre, artist, album, year, then all.
	if (have_album && album_info.genre[0]) {
		library_for_each(LIBRARY_LIST_TRACKS, LIBRARY_FILTER_GENRE, album_info.genre, mix_row, &ctx);
	}
	if (artist[0]) {
		library_for_each(LIBRARY_LIST_TRACKS, LIBRARY_FILTER_ARTIST, artist, mix_row, &ctx);
	}
	if (have_album) {
		library_for_each(LIBRARY_LIST_TRACKS, LIBRARY_FILTER_ALBUM, album, mix_row, &ctx);
	}
	if (have_album && album_info.year > 0) {
		char year[16];
		snprintf(year, sizeof(year), "%d", album_info.year);
		library_for_each(LIBRARY_LIST_TRACKS, LIBRARY_FILTER_YEAR, year, mix_row, &ctx);
	}
	// The same-genre/artist/album/year rows fill the head of the pool. Keep
	// them ahead of the broader fallback; shuffle each part on its own so the
	// head stays related to the seed and still varies between seeds.
	int close = ctx.count;
	if (close > 0) {
		smartmix_shuffle(pool, close, seed ^ 0x9e3779b9u);
	}
	if (ctx.count < want) {
		library_for_each(LIBRARY_LIST_TRACKS, LIBRARY_FILTER_NONE, NULL, mix_row, &ctx);
	}
	if (ctx.count > close) {
		smartmix_shuffle(pool + close, ctx.count - close, seed);
	}
	int n = ctx.count < want ? ctx.count : want;
	for (int i = 0; i < n; i++) {
		memcpy(out[i], pool[i], SMARTMIX_PATH_MAX);
	}
	free(pool);
	return n;
}
