#include "ytm.h"

#include <ctype.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "src/system/core/config.h"
#include "src/system/core/json.h"
#include "src/system/core/lang.h"
#include "src/system/net/http.h"
#include "src/system/streaming/streamkeys.h"
#include "src/system/streaming/ytmalbums.h"

// YouTube Music, spoken to the way its own clients do: InnerTube, the JSON API
// behind music.youtube.com and the apps (youtubei/v1/...).
//
// Two kinds of request, two client identities:
//
//   * catalogue (search, browse): WEB_REMIX, the music.youtube.com web client.
//     Its answers are the "renderer" trees the website draws from. Always
//     anonymous: music.youtube.com rejects OAuth device-flow Bearer tokens
//     with HTTP 400 INVALID_ARGUMENT (sigma67/ytmusicapi#813). The account's
//     own library goes through the YouTube Data API v3 instead.
//   * account (likes, playlists, subscriptions): Google Data API v3, which
//     accepts the same OAuth device-flow token.
//   * player (where is the audio): a client whose stream URLs are plain --
//     no signature cipher, no 'n' parameter to run through YouTube's
//     JavaScript, no PO token, no SABR. Which clients still qualify changes
//     every few months; the list below follows what the Morphe patches
//     (github.com/MorpheApp/morphe-patches, ClientType.java) use, and the
//     order can be changed with [ytmusic] player_clients without a rebuild.
//
// Everything here blocks: call from worker threads only.

#define YTM_TIMEOUT_SECS 20
#define YTM_BODY_LIMIT (6 * 1024 * 1024) // a search answer is a few hundred KB

#ifndef YTM_MUSIC_API
#define YTM_MUSIC_API "https://music.youtube.com/youtubei/v1/"
#endif
#ifndef YTM_DATA_API
#define YTM_DATA_API "https://www.googleapis.com/youtube/v3/"
#endif
#define YTM_PLAYER_API "https://youtubei.googleapis.com/youtubei/v1/player?prettyPrint=false"
#define YTM_OAUTH_DEVICE "https://oauth2.googleapis.com/device/code"
#define YTM_OAUTH_TOKEN "https://oauth2.googleapis.com/token"
#define YTM_OAUTH_SCOPE "https://www.googleapis.com/auth/youtube"

#define WEB_REMIX_VERSION_DEFAULT "1.20251110.03.00"
#define WEB_REMIX_UA                                                                                           \
	"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/142.0.0.0 "      \
	"Safari/537.36"

#define COVER_PX_DEFAULT 320
#define TOKEN_MAX 2048
#define TOKEN_MARGIN_SECS 120

// ---------------------------------------------------------------------------
// state
// ---------------------------------------------------------------------------

static char web_remix_version[48];
static char hl[8] = "en";
static char gl[8]; // [ytmusic] gl in the config; empty: follow the UI language, see region()

// The region YouTube Music tailors its catalogue to (new releases, charts,
// what is offered at all). Nobody should get another country's: with no
// "gl" in the config it follows the interface language, and English or a
// language without one clear country gets US, YouTube's own default.
static const char *region(void) {
	if (gl[0]) {
		return gl;
	}
	static const struct {
		const char *lang, *gl;
	} by_lang[] = {
		{"Čeština", "CZ"},	 {"Deutsch", "DE"},	 {"Español", "ES"},	   {"Français", "FR"},
		{"Italiano", "IT"},	 {"Japanese", "JP"}, {"Nederlands", "NL"}, {"Polski", "PL"},
		{"Português BR", "BR"}, {"Russian", "RU"},
	};
	const char *ui = lang_current();
	for (size_t i = 0; ui && i < sizeof(by_lang) / sizeof(by_lang[0]); i++) {
		if (strcmp(ui, by_lang[i].lang) == 0) {
			return by_lang[i].gl;
		}
	}
	return "US";
}

static char player_clients[128];
static int cover_px = COVER_PX_DEFAULT;

static char client_id[128];
static char client_secret[128];
static char access_token[TOKEN_MAX];
static char refresh_token[TOKEN_MAX];
static long token_expires_at;
static char display_name[YTM_NAME_MAX];
static pthread_mutex_t token_lock = PTHREAD_MUTEX_INITIALIZER;

static void own_playlists_clear(void);
static void own_playlist_remove(const char *id);

static __thread char last_error[256];

// The visitor id YouTube hands every anonymous client (responseContext.
// visitorData). A player request without one is far more likely to meet "Sign
// in to confirm you're not a bot"; with one it looks like the same visitor
// that just searched. Taken from every catalogue answer, renewed on refusal.
static char visitor_id[256];
static pthread_mutex_t visitor_lock = PTHREAD_MUTEX_INITIALIZER;

const char *ytm_last_error(void) { return last_error; }

static void set_error(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_error(const char *fmt, ...) {
	va_list args;
	va_start(args, fmt);
	vsnprintf(last_error, sizeof(last_error), fmt, args);
	va_end(args);
}

static void clear_error(void) { last_error[0] = '\0'; }

static void copy_clamped(char *dst, size_t size, const char *src) {
	if (!size) {
		return;
	}
	size_t n = strlen(src ? src : "");
	if (n >= size) {
		n = size - 1;
	}
	memcpy(dst, src ? src : "", n);
	dst[n] = '\0';
}

// ---------------------------------------------------------------------------
// quality
// ---------------------------------------------------------------------------

static int quality = YTM_QUALITY_OPUS160;

int ytm_get_quality(void) { return quality; }
void ytm_set_quality(int q) {
	if (q != YTM_QUALITY_AAC128 && q != YTM_QUALITY_OPUS160) {
		return;
	}
	quality = q;
	config_set_int("ytmusic", "quality", quality);
	config_save();
}
const char *ytm_quality_name(int q) { return q == YTM_QUALITY_AAC128 ? "AAC 128" : "Opus 160"; }
const char *ytm_expected_mime(void) { return quality == YTM_QUALITY_AAC128 ? "audio/aac" : "audio/opus"; }

// ---------------------------------------------------------------------------
// identifiers
// ---------------------------------------------------------------------------

#define REGISTRY_SIZE 8192 // power of two

typedef struct {
	long id;
	char key[YTM_ID_MAX];
} reg_entry_t;

static reg_entry_t *registry;
static pthread_mutex_t registry_lock = PTHREAD_MUTEX_INITIALIZER;

static long fnv31(const char *s) {
	uint32_t h = 2166136261u;
	for (; *s; s++) {
		h ^= (uint8_t)*s;
		h *= 16777619u;
	}
	h &= 0x7FFFFFFF;
	return h ? (long)h : 1; // 0 means "none" everywhere in the page code
}

long ytm_id_for(const char *key) {
	if (!key || !key[0]) {
		return 0;
	}
	long id = fnv31(key);
	pthread_mutex_lock(&registry_lock);
	if (!registry) {
		registry = calloc(REGISTRY_SIZE, sizeof(*registry));
	}
	if (registry) {
		unsigned slot = (unsigned)id & (REGISTRY_SIZE - 1);
		for (int probe = 0; probe < 16; probe++) {
			reg_entry_t *e = &registry[(slot + probe) & (REGISTRY_SIZE - 1)];
			if (e->id == id && strcmp(e->key, key) == 0) {
				break;
			}
			if (e->id == 0 || probe == 15) {
				// Full neighbourhood: the oldest-looking slot is reused. The
				// cost of losing an entry is one unplayable row until relisted.
				e->id = id;
				snprintf(e->key, sizeof(e->key), "%s", key);
				break;
			}
		}
	}
	pthread_mutex_unlock(&registry_lock);
	return id;
}

bool ytm_key_for(long id, char *out, size_t size) {
	bool found = false;
	pthread_mutex_lock(&registry_lock);
	if (registry && id > 0) {
		unsigned slot = (unsigned)id & (REGISTRY_SIZE - 1);
		for (int probe = 0; probe < 16; probe++) {
			reg_entry_t *e = &registry[(slot + probe) & (REGISTRY_SIZE - 1)];
			if (e->id == id) {
				snprintf(out, size, "%s", e->key);
				found = true;
				break;
			}
			if (e->id == 0) {
				break;
			}
		}
	}
	pthread_mutex_unlock(&registry_lock);
	return found;
}

// ---------------------------------------------------------------------------
// session (only with the optional OAuth client)
// ---------------------------------------------------------------------------

#define SESSION_FILE "ytmusic_session.ini"

static void session_path(char *out, size_t size) {
	out[0] = '\0';
	const char *cfg = config_path();
	if (!cfg || !cfg[0]) {
		return;
	}
	const char *slash = strrchr(cfg, '/');
	if (slash) {
		snprintf(out, size, "%.*s/%s", (int)(slash - cfg), cfg, SESSION_FILE);
	} else {
		snprintf(out, size, "%s", SESSION_FILE);
	}
}

static void save_session(void) {
	char path[600], tmp[640];
	session_path(path, sizeof(path));
	if (!path[0]) {
		return;
	}
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f) {
		return;
	}
	fprintf(f, "access_token=%s\nrefresh_token=%s\nexpires_at=%ld\nuser=%s\n", access_token, refresh_token,
			token_expires_at, display_name);
	bool ok = fclose(f) == 0;
	if (!ok || rename(tmp, path) != 0) {
		remove(tmp);
	}
}

static void load_session(void) {
	char path[600];
	session_path(path, sizeof(path));
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (!f) {
		return;
	}
	static char line[TOKEN_MAX + 64];
	while (fgets(line, sizeof(line), f)) {
		char *nl = strchr(line, '\n');
		if (nl) {
			*nl = '\0';
		}
		char *eq = strchr(line, '=');
		if (!eq) {
			continue;
		}
		*eq = '\0';
		const char *v = eq + 1;
		if (strcmp(line, "access_token") == 0) {
			snprintf(access_token, sizeof(access_token), "%s", v);
		} else if (strcmp(line, "refresh_token") == 0) {
			snprintf(refresh_token, sizeof(refresh_token), "%s", v);
		} else if (strcmp(line, "expires_at") == 0) {
			token_expires_at = strtol(v, NULL, 10);
		} else if (strcmp(line, "user") == 0) {
			snprintf(display_name, sizeof(display_name), "%s", v);
		}
	}
	fclose(f);
}

void ytm_init(void) {
	ytmalbums_init(NULL);
	snprintf(web_remix_version, sizeof(web_remix_version), "%s",
			 config_get("ytmusic", "web_remix_version", WEB_REMIX_VERSION_DEFAULT));
	snprintf(hl, sizeof(hl), "%s", config_get("ytmusic", "hl", "en"));
	snprintf(gl, sizeof(gl), "%s", config_get("ytmusic", "gl", ""));
	snprintf(player_clients, sizeof(player_clients), "%s",
			 config_get("ytmusic", "player_clients", "visionos,visionos_102,android_vr"));
	cover_px = (int)config_get_int("ytmusic", "cover_size", COVER_PX_DEFAULT);
	quality = (int)config_get_int("ytmusic", "quality", YTM_QUALITY_OPUS160) == YTM_QUALITY_AAC128 ? YTM_QUALITY_AAC128
																							   : YTM_QUALITY_OPUS160;
	if (cover_px < 60 || cover_px > 1200) {
		cover_px = COVER_PX_DEFAULT;
	}

	const char *id = streamkeys_youtube_client_id();
	const char *secret = streamkeys_youtube_client_secret();
	snprintf(client_id, sizeof(client_id), "%s", id ? id : "");
	snprintf(client_secret, sizeof(client_secret), "%s", secret ? secret : "");
	load_session();

	printf("ytmusic: %s, %s, player clients %s\n", client_id[0] ? "OAuth client present" : "anonymous only",
		   ytm_logged_in() ? "saved session" : "no session", player_clients);
}

// Always usable: searching and playing need no keys at all.
bool ytm_configured(void) { return true; }

// Sign-in is possible when an OAuth client is configured. The catalogue stays
// anonymous (WEB_REMIX rejects the device-flow token); account writes and
// reads go through the YouTube Data API v3, which accepts it.
bool ytm_can_sign_in(void) { return client_id[0] != '\0'; }
static bool can_sign_in(void) { return ytm_can_sign_in(); }

bool ytm_logged_in(void) { return can_sign_in() && refresh_token[0]; }

const char *ytm_display_name(void) { return display_name; }

void ytm_logout(void) {
	pthread_mutex_lock(&token_lock);
	access_token[0] = refresh_token[0] = '\0';
	token_expires_at = 0;
	display_name[0] = '\0';
	own_playlists_clear();
	save_session();
	pthread_mutex_unlock(&token_lock);
}

// ---------------------------------------------------------------------------
// small text helpers
// ---------------------------------------------------------------------------

// Appends `s` to a JSON string literal under construction, escaped.
static void json_escape(const char *s, char *out, size_t size) {
	size_t n = 0;
	for (; s && *s && n + 7 < size; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\') {
			out[n++] = '\\';
			out[n++] = (char)c;
		} else if (c < 0x20) {
			n += (size_t)snprintf(out + n, size - n, "\\u%04x", c);
		} else {
			out[n++] = (char)c;
		}
	}
	out[n] = '\0';
}

static void form_escape(const char *s, char *out, size_t size) { http_url_encode(s, out, size); }

// ---------------------------------------------------------------------------
// OAuth (device flow), only when [youtube] keys exist
// ---------------------------------------------------------------------------

static bool post_form(const char *url, const char *form, char **out, int *status) {
	http_req_t req = {0};
	req.method = "POST";
	req.body = form;
	req.content_type = "application/x-www-form-urlencoded";
	req.want_error_body = true;
	req.allow_empty_body = true;
	size_t len = 0;
	return http_request(url, &req, out, &len, 64 * 1024, YTM_TIMEOUT_SECS, status);
}

static bool take_tokens(const json_doc_t *doc) {
	int root = json_root(doc);
	char at[TOKEN_MAX];
	if (!json_obj_str(doc, root, "access_token", at, sizeof(at)) || !at[0]) {
		return false;
	}
	snprintf(access_token, sizeof(access_token), "%s", at);
	char rt[TOKEN_MAX];
	if (json_obj_str(doc, root, "refresh_token", rt, sizeof(rt)) && rt[0]) {
		snprintf(refresh_token, sizeof(refresh_token), "%s", rt);
	}
	long expires = json_obj_long(doc, root, "expires_in", 3600);
	token_expires_at = (long)time(NULL) + expires;
	return true;
}

// Called with token_lock held.
static bool refresh_locked(void) {
	if (!refresh_token[0]) {
		return false;
	}
	char form[TOKEN_MAX * 3 + 1024], rt[TOKEN_MAX * 3], id[384], secret[384];
	form_escape(refresh_token, rt, sizeof(rt));
	form_escape(client_id, id, sizeof(id));
	form_escape(client_secret, secret, sizeof(secret));
	snprintf(form, sizeof(form), "client_id=%s&client_secret=%s&refresh_token=%s&grant_type=refresh_token", id,
			 secret, rt);
	char *body = NULL;
	int status = 0;
	bool ok = post_form(YTM_OAUTH_TOKEN, form, &body, &status) && status == 200;
	if (ok) {
		json_doc_t doc;
		ok = body && json_parse(body, &doc);
		if (ok) {
			ok = take_tokens(&doc);
			json_free(&doc);
		}
	}
	bool invalid_grant = false;
	if (!ok && body && body[0]) {
		json_doc_t doc;
		if (json_parse(body, &doc)) {
			char err[64] = "";
			json_obj_str(&doc, json_root(&doc), "error", err, sizeof(err));
			invalid_grant = strcmp(err, "invalid_grant") == 0;
			json_free(&doc);
		}
	}
	free(body);
	if (ok) {
		save_session();
	} else if (invalid_grant) {
		access_token[0] = refresh_token[0] = '\0';
		token_expires_at = 0;
		display_name[0] = '\0';
		own_playlists_clear();
		save_session();
	}
	return ok;
}

// Copies a usable access token into `out`. On failure no stale token is left
// behind. Called with token_lock held (except wrappers).
static bool access_locked(char *out, size_t size) {
	out[0] = '\0';
	if (!access_token[0] || (long)time(NULL) + TOKEN_MARGIN_SECS >= token_expires_at) {
		if (!refresh_locked()) {
			access_token[0] = '\0'; // never send a stale token
			return false;
		}
	}
	if (!access_token[0]) {
		return false;
	}
	snprintf(out, size, "%s", access_token);
	return true;
}

// A fresh access token, refreshing it when needed. False when not signed in
// or the refresh failed.
static bool fresh_token(char *out, size_t size) {
	out[0] = '\0';
	if (!ytm_logged_in()) {
		return false;
	}
	pthread_mutex_lock(&token_lock);
	bool ok = access_locked(out, size);
	pthread_mutex_unlock(&token_lock);
	return ok;
}

// Forced refresh after a 401. `token` holds the failed token on entry and the
// replacement on success. Only clears the stored token if it is still the
// failed one, so a concurrent refresh that already got a newer token survives.
static bool force_refresh(char *token, size_t size) {
	if (!ytm_logged_in()) {
		return false;
	}
	pthread_mutex_lock(&token_lock);
	bool ok;
	if (strcmp(access_token, token) != 0) {
		ok = access_token[0] != '\0';
		if (ok) {
			snprintf(token, size, "%s", access_token);
		} else {
			token[0] = '\0';
		}
	} else {
		access_token[0] = '\0';
		token_expires_at = 0;
		ok = access_locked(token, size);
	}
	pthread_mutex_unlock(&token_lock);
	return ok;
}

bool ytm_login_begin(ytm_login_t *out) {
	clear_error();
	if (!can_sign_in()) {
		set_error("%s", tr("ytm_no_oauth_keys"));
		return false;
	}
	char form[1024], id[384], scope[256];
	form_escape(client_id, id, sizeof(id));
	form_escape(YTM_OAUTH_SCOPE, scope, sizeof(scope));
	snprintf(form, sizeof(form), "client_id=%s&scope=%s", id, scope);
	char *body = NULL;
	int status = 0;
	if (!post_form(YTM_OAUTH_DEVICE, form, &body, &status) || !body) {
		free(body);
		set_error("%s", tr("ytm_cannot_reach_ytm"));
		return false;
	}
	json_doc_t doc;
	bool ok = json_parse(body, &doc);
	if (ok) {
		int root = json_root(&doc);
		ok = json_obj_str(&doc, root, "user_code", out->user_code, sizeof(out->user_code)) &&
			 json_obj_str(&doc, root, "device_code", out->device_code, sizeof(out->device_code));
		char url[200] = "";
		json_obj_str(&doc, root, "verification_url", url, sizeof(url));
		snprintf(out->verification_url, sizeof(out->verification_url), "%s",
				 url[0] ? url : "https://www.google.com/device");
		out->interval_secs = (int)json_obj_long(&doc, root, "interval", 5);
		out->expires_secs = (int)json_obj_long(&doc, root, "expires_in", 1800);
		if (!ok) {
			char err[160] = "";
			if (!json_obj_str(&doc, root, "error_description", err, sizeof(err))) {
				json_obj_str(&doc, root, "error", err, sizeof(err));
			}
			set_error("%s", err[0] ? err : tr("ytm_sign_in_failed"));
		}
		json_free(&doc);
	} else {
		set_error("%s", tr("ytm_sign_in_failed"));
	}
	free(body);
	return ok;
}

ytm_login_state_t ytm_login_poll(const ytm_login_t *login) {
	clear_error();
	char form[2048], id[384], secret[384], dc[512];
	form_escape(client_id, id, sizeof(id));
	form_escape(client_secret, secret, sizeof(secret));
	form_escape(login->device_code, dc, sizeof(dc));
	snprintf(form, sizeof(form),
			 "client_id=%s&client_secret=%s&device_code=%s&grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%"
			 "3Adevice_code",
			 id, secret, dc);
	char *body = NULL;
	int status = 0;
	if (!post_form(YTM_OAUTH_TOKEN, form, &body, &status) || !body) {
		free(body);
		return YTM_LOGIN_PENDING; // a dropped poll is not a failed sign-in
	}
	ytm_login_state_t state = YTM_LOGIN_ERROR;
	json_doc_t doc;
	if (json_parse(body, &doc)) {
		int root = json_root(&doc);
		char err[64] = "";
		json_obj_str(&doc, root, "error", err, sizeof(err));
		if (strcmp(err, "authorization_pending") == 0 || strcmp(err, "slow_down") == 0) {
			state = YTM_LOGIN_PENDING;
		} else if (strcmp(err, "expired_token") == 0) {
			state = YTM_LOGIN_EXPIRED;
		} else if (!err[0]) {
			pthread_mutex_lock(&token_lock);
			if (take_tokens(&doc)) {
				snprintf(display_name, sizeof(display_name), "YouTube");
				save_session();
				state = YTM_LOGIN_OK;
			}
			pthread_mutex_unlock(&token_lock);
		} else {
			set_error("%s", err);
		}
		json_free(&doc);
	}
	free(body);
	if (state == YTM_LOGIN_ERROR && !last_error[0]) {
		set_error("%s", tr("ytm_sign_in_failed"));
	}
	return state;
}

// ---------------------------------------------------------------------------
// InnerTube requests
// ---------------------------------------------------------------------------

// POSTs `{"context":{...WEB_REMIX...}, <fields>}` to music.youtube.com.
// `fields` is the rest of the object body, without the braces, may be "".
// On success *doc is parsed and *text owns the response (free both).
static bool music_call(const char *endpoint, const char *query, const char *fields, char **text, json_doc_t *doc) {
	*text = NULL;
	char url[2600];
	snprintf(url, sizeof(url), YTM_MUSIC_API "%s?prettyPrint=false%s%s", endpoint, query && query[0] ? "&" : "",
			 query ? query : "");

	size_t body_size = strlen(fields ? fields : "") + 512;
	char *body = malloc(body_size);
	if (!body) {
		set_error("%s", tr("out_of_memory"));
		return false;
	}
	snprintf(body, body_size,
			 "{\"context\":{\"client\":{\"clientName\":\"WEB_REMIX\",\"clientVersion\":\"%s\",\"hl\":\"%s\",\"gl\":"
			 "\"%s\"},\"user\":{}}%s%s}",
			 web_remix_version, hl, region(), fields && fields[0] ? "," : "", fields ? fields : "");

	char headers[512];
	snprintf(headers, sizeof(headers),
			 "User-Agent: " WEB_REMIX_UA "\r\nOrigin: https://music.youtube.com\r\nReferer: "
			 "https://music.youtube.com/\r\nX-Youtube-Client-Name: 67\r\nX-Youtube-Client-Version: %s\r\n",
			 web_remix_version);

	http_req_t req = {0};
	req.method = "POST";
	req.body = body;
	req.content_type = "application/json";
	req.extra_headers = headers;
	req.want_error_body = true;
	size_t len = 0;
	int status = 0;
	bool ok = http_request(url, &req, text, &len, YTM_BODY_LIMIT, YTM_TIMEOUT_SECS, &status);
	free(body);
	if (!ok || !*text) {
		const char *why = http_last_error();
		set_error("%s", why && why[0] ? why : tr("ytm_cannot_reach_ytm"));
		free(*text);
		*text = NULL;
		return false;
	}
	if (status >= 400) {
		set_error(tr("ytm_answered_with"), status);
		free(*text);
		*text = NULL;
		return false;
	}
	if (!json_parse(*text, doc)) {
		set_error("%s", tr("ytm_unreadable_reply"));
		free(*text);
		*text = NULL;
		return false;
	}
	char visitor[256] = "";
	int rc = json_get(doc, json_root(doc), "responseContext");
	if (rc >= 0 && json_obj_str(doc, rc, "visitorData", visitor, sizeof(visitor)) && visitor[0]) {
		pthread_mutex_lock(&visitor_lock);
		snprintf(visitor_id, sizeof(visitor_id), "%s", visitor);
		pthread_mutex_unlock(&visitor_lock);
	}
	return true;
}

// ---------------------------------------------------------------------------
// YouTube Data API v3 requests (account features)
// ---------------------------------------------------------------------------

static bool contains_ci(const char *hay, const char *needle) {
	if (!hay || !needle || !needle[0]) {
		return false;
	}
	size_t n = strlen(needle);
	for (const char *p = hay; *p; p++) {
		size_t i = 0;
		while (i < n && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
			i++;
		}
		if (i == n) {
			return true;
		}
	}
	return false;
}

// Parses a Google error body and sets ytm_last_error() accordingly.
static void data_error(int status, const char *body) {
	char reason[128] = "", message[256] = "";
	if (body && body[0]) {
		json_doc_t doc;
		if (json_parse(body, &doc)) {
			int root = json_root(&doc);
			int err = json_get(&doc, root, "error");
			if (err >= 0) {
				int errs = json_get(&doc, err, "errors");
				int first = json_at(&doc, errs, 0);
				if (first >= 0) {
					json_obj_str(&doc, first, "reason", reason, sizeof(reason));
					json_obj_str(&doc, first, "message", message, sizeof(message));
				}
				if (!message[0]) {
					json_obj_str(&doc, err, "message", message, sizeof(message));
				}
				if (!reason[0]) {
					json_obj_str(&doc, err, "status", reason, sizeof(reason));
				}
			}
			json_free(&doc);
		}
	}
	if (strcmp(reason, "accessNotConfigured") == 0 || contains_ci(message, "not enabled") ||
		contains_ci(message, "not been used") || contains_ci(message, "is disabled")) {
		set_error("%s", tr("ytm_data_api_disabled"));
	} else if (status == 401) {
		set_error("%s", tr("ytm_not_signed_in"));
	} else if (message[0]) {
		set_error("%s", message);
	} else {
		set_error(tr("ytm_answered_with"), status);
	}
}

// Calls the YouTube Data API with the account's Bearer token. Retries once on
// 401 after a forced refresh. On success *text owns the response and *doc is
// parsed when the body is non-empty. POST/DELETE may answer with no body.
static bool data_call(const char *method, const char *endpoint, const char *query, const char *body, char **text,
					  json_doc_t *doc) {
	*text = NULL;
	memset(doc, 0, sizeof(*doc));
	char token[TOKEN_MAX];
	if (!fresh_token(token, sizeof(token))) {
		set_error("%s", tr("ytm_not_signed_in"));
		return false;
	}
	char url[4200];
	for (int attempt = 0; attempt < 2; attempt++) {
		snprintf(url, sizeof(url), YTM_DATA_API "%s%s", endpoint, query ? query : "");
		char headers[TOKEN_MAX + 64];
		snprintf(headers, sizeof(headers), "Authorization: Bearer %s\r\n", token);
		http_req_t req = {0};
		req.method = method;
		req.body = body;
		req.content_type = body ? "application/json" : NULL;
		req.extra_headers = headers;
		req.want_error_body = true;
		req.allow_empty_body = true;
		size_t len = 0;
		int status = 0;
		bool ok = http_request(url, &req, text, &len, YTM_BODY_LIMIT, YTM_TIMEOUT_SECS, &status);
		if (!ok || !*text) {
			const char *why = http_last_error();
			set_error("%s", why && why[0] ? why : tr("ytm_cannot_reach_ytm"));
			free(*text);
			*text = NULL;
			return false;
		}
		if (status == 401 && attempt == 0) {
			free(*text);
			*text = NULL;
			if (!force_refresh(token, sizeof(token))) {
				set_error("%s", tr("ytm_not_signed_in"));
				return false;
			}
			continue;
		}
		if (status >= 400) {
			data_error(status, *text);
			free(*text);
			*text = NULL;
			return false;
		}
		break;
	}
	if (*text && (*text)[0]) {
		if (!json_parse(*text, doc)) {
			set_error("%s", tr("ytm_unreadable_reply"));
			free(*text);
			*text = NULL;
			return false;
		}
	}
	return true;
}

// A fresh visitor id: any cheap catalogue call hands one out.
static void renew_visitor(void) {
	char *text = NULL;
	json_doc_t doc;
	pthread_mutex_lock(&visitor_lock);
	visitor_id[0] = '\0';
	pthread_mutex_unlock(&visitor_lock);
	if (music_call("browse", NULL, "\"browseId\":\"FEmusic_home\"", &text, &doc)) {
		json_free(&doc);
		free(text);
	}
}

static void current_visitor(char *out, size_t size) {
	pthread_mutex_lock(&visitor_lock);
	// URL-decoded: the id arrives percent-encoded ("...%3D%3D").
	size_t n = 0;
	for (const char *p = visitor_id; *p && n + 1 < size; p++) {
		if (p[0] == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
			char hex[3] = {p[1], p[2], 0};
			out[n++] = (char)strtol(hex, NULL, 16);
			p += 2;
		} else {
			out[n++] = *p;
		}
	}
	out[n] = '\0';
	pthread_mutex_unlock(&visitor_lock);
}

// ---------------------------------------------------------------------------
// walking renderer trees
//
// InnerTube answers are deep and change shape between pages (and over time).
// Instead of fixed paths, items are found by renderer name anywhere in the
// tree, and fields by key anywhere inside the item. The tokens are in document
// order, so "inside" is simply "between the item's first and last token".
// ---------------------------------------------------------------------------

static bool key_is(const json_doc_t *doc, int tok, const char *key) {
	const json_tok_t *t = &doc->toks[tok];
	size_t n = strlen(key);
	return t->type == JSON_STRING && (size_t)(t->end - t->start) == n && memcmp(doc->text + t->start, key, n) == 0;
}

// Is token `tok` a key (a string whose parent is an object)?
static bool is_key(const json_doc_t *doc, int tok) {
	int p = doc->toks[tok].parent;
	return doc->toks[tok].type == JSON_STRING && p >= 0 && doc->toks[p].type == JSON_OBJECT;
}

// The token one past everything inside `tok`.
static int tok_end(const json_doc_t *doc, int tok) {
	int end = doc->toks[tok].end;
	int i = tok + 1;
	while (i < doc->count && doc->toks[i].start < end) {
		i++;
	}
	return i;
}

// The value of the first `key` found inside `tok` (at any depth), after token
// `from` (exclusive; pass `tok` to search all). -1 when absent.
static int find_in(const json_doc_t *doc, int tok, int from, const char *key) {
	int end = tok_end(doc, tok);
	for (int i = from + 1; i < end; i++) {
		if (is_key(doc, i) && key_is(doc, i, key)) {
			return i + 1 < doc->count ? i + 1 : -1;
		}
	}
	return -1;
}

static bool find_str(const json_doc_t *doc, int tok, const char *key, char *out, size_t size) {
	out[0] = '\0';
	int v = find_in(doc, tok, tok, key);
	return v >= 0 && json_str(doc, v, out, size) && out[0];
}

// The concatenated text of a {"runs":[{"text":..},..]} or {"simpleText":..}.
static void text_of(const json_doc_t *doc, int obj, char *out, size_t size) {
	out[0] = '\0';
	if (obj < 0 || doc->toks[obj].type != JSON_OBJECT) {
		return;
	}
	int simple = json_get(doc, obj, "simpleText");
	if (simple >= 0) {
		json_str(doc, simple, out, size);
		return;
	}
	int runs = json_get(doc, obj, "runs");
	int n = json_len(doc, runs);
	size_t used = 0;
	for (int i = 0; i < n && used + 1 < size; i++) {
		char piece[256];
		if (json_obj_str(doc, json_at(doc, runs, i), "text", piece, sizeof(piece))) {
			used += (size_t)snprintf(out + used, size - used, "%s", piece);
		}
	}
}

// Stores a cover URL, resized to cover_px when it is a googleusercontent one
// (those take size parameters after '=').
static void cover_store(const char *url, char *out, size_t size) {
	out[0] = '\0';
	if (!url || !url[0] || !size) {
		return;
	}
	if (strstr(url, "googleusercontent.com") || strstr(url, "ggpht.com")) {
		char base[YTM_COVER_MAX];
		snprintf(base, sizeof(base), "%s", url);
		char *eq = strrchr(base, '=');
		if (eq) {
			*eq = '\0';
		}
		char suffix[32];
		int slen = snprintf(suffix, sizeof(suffix), "=w%d-h%d-l90-rj", cover_px, cover_px);
		size_t ulen = strlen(base);
		if (slen < 0 || (size_t)slen >= sizeof(suffix)) {
			return;
		}
		if (ulen + (size_t)slen >= size) {
			ulen = size - 1 - (size_t)slen;
		}
		memcpy(out, base, ulen);
		memcpy(out + ulen, suffix, (size_t)slen + 1);
	} else {
		snprintf(out, size, "%s", url);
	}
}

// The largest thumbnail inside `tok`.
static void cover_in(const json_doc_t *doc, int tok, char *out, size_t size) {
	out[0] = '\0';
	int thumbs = find_in(doc, tok, tok, "thumbnails");
	int n = json_len(doc, thumbs);
	if (n <= 0) {
		return;
	}
	char url[YTM_COVER_MAX];
	if (json_obj_str(doc, json_at(doc, thumbs, n - 1), "url", url, sizeof(url))) {
		cover_store(url, out, size);
	}
}

// Data API thumbnail objects carry named sizes rather than an array.
static void data_cover(const json_doc_t *doc, int snippet, char *out, size_t size) {
	out[0] = '\0';
	int thumbs = json_get(doc, snippet, "thumbnails");
	if (thumbs < 0) {
		return;
	}
	static const char *const keys[] = {"maxres", "standard", "high", "medium", "default"};
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		int t = json_get(doc, thumbs, keys[i]);
		char url[YTM_COVER_MAX];
		if (t >= 0 && json_obj_str(doc, t, "url", url, sizeof(url)) && url[0]) {
			cover_store(url, out, size);
			return;
		}
	}
}

// ISO 8601 duration ("PT3M45S", "PT1H2M3S") -> seconds.
static int parse_iso_duration(const char *s) {
	if (!s || *s != 'P') {
		return 0;
	}
	int total = 0;
	const char *p = s + 1;
	while (*p) {
		if (*p == 'T') {
			p++;
			continue;
		}
		if (!isdigit((unsigned char)*p)) {
			return total;
		}
		int v = 0;
		while (isdigit((unsigned char)*p)) {
			v = v * 10 + (*p - '0');
			p++;
		}
		while (*p && (*p == '.' || *p == ',')) {
			p++;
			while (isdigit((unsigned char)*p)) {
				p++;
			}
		}
		switch (*p) {
		case 'D':
			total += v * 86400;
			break;
		case 'H':
			total += v * 3600;
			break;
		case 'M':
			total += v * 60;
			break;
		case 'S':
			total += v;
			break;
		default:
			return total;
		}
		p++;
	}
	return total;
}

// Removes the " - Topic" suffix YouTube gives auto-generated artist channels.
static void strip_topic(char *s) {
	static const char suffix[] = " - Topic";
	size_t n = strlen(s), sl = sizeof(suffix) - 1;
	if (n > sl && strcmp(s + n - sl, suffix) == 0) {
		s[n - sl] = '\0';
	}
}

// "3:45" or "1:02:03" -> seconds; 0 when not a duration.
static int parse_duration(const char *s) {
	int total = 0, parts = 0;
	const char *p = s;
	while (*p) {
		if (!isdigit((unsigned char)*p)) {
			return 0;
		}
		int v = 0;
		while (isdigit((unsigned char)*p)) {
			v = v * 10 + (*p - '0');
			p++;
		}
		total = total * 60 + v;
		parts++;
		if (*p == ':') {
			p++;
		} else if (*p) {
			return 0;
		}
	}
	return parts >= 2 ? total : 0;
}

// The pageType of the browseEndpoint inside run/item `tok`, with its browseId.
static bool browse_target(const json_doc_t *doc, int tok, char *page_type, size_t pt_size, char *browse_id,
						  size_t id_size) {
	page_type[0] = browse_id[0] = '\0';
	int be = find_in(doc, tok, tok, "browseEndpoint");
	if (be < 0) {
		return false;
	}
	json_obj_str(doc, be, "browseId", browse_id, id_size);
	find_str(doc, be, "pageType", page_type, pt_size);
	return browse_id[0] != '\0';
}

// Iterates every renderer named `name`: calls `each` with the renderer's
// object token. Stops when `each` returns false.
typedef bool (*renderer_cb)(const json_doc_t *doc, int obj, void *user);

static void for_each_renderer(const json_doc_t *doc, const char *name, renderer_cb each, void *user) {
	for (int i = 0; i < doc->count; i++) {
		if (is_key(doc, i) && key_is(doc, i, name) && i + 1 < doc->count && doc->toks[i + 1].type == JSON_OBJECT) {
			if (!each(doc, i + 1, user)) {
				return;
			}
			i = tok_end(doc, i + 1) - 1;
		}
	}
}

// ---------------------------------------------------------------------------
// continuations: page two of anything
// ---------------------------------------------------------------------------

// One remembered "next page" per thread, tagged with what list it belongs to.
static __thread char cont_owner[300];
static __thread char cont_token[1024];
static __thread bool cont_is_command; // continuationCommand (body) vs nextContinuationData (URL)

// Data API page tokens: one remembered next page per thread, tagged with the
// list it belongs to, like cont_token above.
#define PAGE_TOKEN_MAX 1024
static __thread char page_owner[160];
static __thread char page_token[PAGE_TOKEN_MAX];

// Prepares `out` with the pageToken for this request. offset == 0 starts a
// new list; a later offset without a matching token means there is no more.
static bool page_begin(const char *owner, int offset, char *out, size_t size) {
	out[0] = '\0';
	if (offset == 0) {
		snprintf(page_owner, sizeof(page_owner), "%s", owner);
		page_token[0] = '\0';
		return true;
	}
	if (!page_token[0] || strcmp(page_owner, owner) != 0) {
		return false;
	}
	snprintf(out, size, "%s", page_token);
	return true;
}

// Remembers the next page only after a successful request.
static void page_remember(const char *owner, const char *token) {
	snprintf(page_owner, sizeof(page_owner), "%s", owner);
	if (token && token[0]) {
		snprintf(page_token, sizeof(page_token), "%s", token);
	} else {
		page_token[0] = '\0';
	}
}

static void remember_continuation(const json_doc_t *doc, const char *owner) {
	cont_owner[0] = cont_token[0] = '\0';
	int root = json_root(doc);
	int ncd = find_in(doc, root, root, "nextContinuationData");
	if (ncd >= 0 && json_obj_str(doc, ncd, "continuation", cont_token, sizeof(cont_token))) {
		cont_is_command = false;
	} else {
		int cc = find_in(doc, root, root, "continuationCommand");
		if (cc >= 0 && json_obj_str(doc, cc, "token", cont_token, sizeof(cont_token))) {
			cont_is_command = true;
		}
	}
	if (cont_token[0]) {
		snprintf(cont_owner, sizeof(cont_owner), "%s", owner);
	}
}

// Makes the next call for `owner`: returns false (and 0 items is the answer)
// when there is no next page for it.
static bool continue_call(const char *endpoint, const char *owner, char **text, json_doc_t *doc) {
	if (!cont_token[0] || strcmp(cont_owner, owner) != 0) {
		return false;
	}
	char token[1024];
	snprintf(token, sizeof(token), "%s", cont_token);
	cont_token[0] = '\0';
	if (cont_is_command) {
		char fields[1200];
		snprintf(fields, sizeof(fields), "\"continuation\":\"%s\"", token);
		return music_call(endpoint, NULL, fields, text, doc);
	}
	char enc[2048], query[4200];
	http_url_encode(token, enc, sizeof(enc));
	snprintf(query, sizeof(query), "ctoken=%s&continuation=%s&type=next", enc, enc);
	return music_call(endpoint, query, "", text, doc);
}

// Whether the last request on this thread left a next page behind. A search
// answer holds about twenty rows, well under the page limit the page uses to
// guess there is more, so the search screens ask this instead.
bool ytm_more_pages(void) { return cont_token[0] != '\0'; }

// ---------------------------------------------------------------------------
// parsing list items
// ---------------------------------------------------------------------------

typedef struct {
	ytm_track_t *out;
	int max;
	int count;
	// Filled in for album pages, where rows leave artist/album/cover out.
	const char *album_title;
	const char *album_id;
	const char *album_artist;
	const char *album_cover;
} track_sink_t;

static bool track_from_item(const json_doc_t *doc, int item, void *user) {
	track_sink_t *sink = user;
	if (sink->count >= sink->max) {
		return false;
	}

	char video_id[24] = "";
	int pid = find_in(doc, item, item, "playlistItemData");
	if (pid >= 0) {
		json_obj_str(doc, pid, "videoId", video_id, sizeof(video_id));
	}
	if (!video_id[0]) {
		int we = find_in(doc, item, item, "watchEndpoint");
		if (we >= 0) {
			json_obj_str(doc, we, "videoId", video_id, sizeof(video_id));
		}
	}
	if (!video_id[0]) {
		return true; // a header row, an artist, a "show all": not a song
	}

	ytm_track_t *t = &sink->out[sink->count];
	memset(t, 0, sizeof(*t));
	t->id = ytm_id_for(video_id);
	t->streamable = true;
	t->sample_rate = 44100;
	t->bit_depth = 16;

	int flex = json_get(doc, item, "flexColumns");
	int columns = json_len(doc, flex);
	for (int c = 0; c < columns; c++) {
		int col = find_in(doc, json_at(doc, flex, c), json_at(doc, flex, c), "text");
		if (c == 0) {
			text_of(doc, col, t->title, sizeof(t->title));
			continue;
		}
		int runs = col >= 0 ? json_get(doc, col, "runs") : -1;
		int n = json_len(doc, runs);
		for (int r = 0; r < n; r++) {
			int run = json_at(doc, runs, r);
			char text[256] = "", pt[64], bid[YTM_ID_MAX];
			json_obj_str(doc, run, "text", text, sizeof(text));
			if (browse_target(doc, run, pt, sizeof(pt), bid, sizeof(bid))) {
				if (strstr(pt, "ARTIST") && !t->artist[0]) {
					copy_clamped(t->artist, sizeof(t->artist), text);
				} else if (strstr(pt, "ALBUM") && !t->album[0]) {
					copy_clamped(t->album, sizeof(t->album), text);
					snprintf(t->album_id, sizeof(t->album_id), "%s", bid);
				}
			} else if (!t->duration) {
				t->duration = parse_duration(text);
			}
		}
		// Songs uploaded as plain videos name the artist without a link: the
		// first run of the second column is the best guess.
		if (c == 1 && !t->artist[0] && n > 0) {
			char text[256] = "";
			json_obj_str(doc, json_at(doc, runs, 0), "text", text, sizeof(text));
			if (!parse_duration(text) && strcmp(text, "Song") != 0 && strcmp(text, "Video") != 0) {
				copy_clamped(t->artist, sizeof(t->artist), text);
			}
		}
	}

	if (!t->duration) {
		int fixed = json_get(doc, item, "fixedColumns");
		if (fixed >= 0) {
			char text[32];
			int col = find_in(doc, fixed, fixed, "text");
			text_of(doc, col, text, sizeof(text));
			t->duration = parse_duration(text);
		}
	}

	int index = json_get(doc, item, "index");
	if (index >= 0) {
		char num[16];
		text_of(doc, index, num, sizeof(num));
		t->track_number = atoi(num);
	}

	int thumb = json_get(doc, item, "thumbnail");
	if (thumb >= 0) {
		cover_in(doc, thumb, t->cover, sizeof(t->cover));
	}
	if (sink->album_title) {
		if (!t->album[0]) {
			snprintf(t->album, sizeof(t->album), "%s", sink->album_title);
		}
		if (!t->album_id[0] && sink->album_id) {
			snprintf(t->album_id, sizeof(t->album_id), "%s", sink->album_id);
		}
		if (!t->artist[0] && sink->album_artist) {
			snprintf(t->artist, sizeof(t->artist), "%s", sink->album_artist);
		}
		if (!t->cover[0] && sink->album_cover) {
			snprintf(t->cover, sizeof(t->cover), "%s", sink->album_cover);
		}
	}
	if (!t->cover[0]) {
		snprintf(t->cover, sizeof(t->cover), "https://i.ytimg.com/vi/%s/hqdefault.jpg", video_id);
	}
	if (!t->track_number) {
		t->track_number = sink->count + 1;
	}
	sink->count++;
	return true;
}

typedef struct {
	ytm_album_t *out;
	int max;
	int count;
} album_sink_t;

// Albums come as list rows (search) or as cards (artist page, new releases).
static bool album_from_item(const json_doc_t *doc, int item, void *user) {
	album_sink_t *sink = user;
	if (sink->count >= sink->max) {
		return false;
	}
	char pt[64], bid[YTM_ID_MAX];
	int nav = json_get(doc, item, "navigationEndpoint");
	if (nav < 0 || !browse_target(doc, nav, pt, sizeof(pt), bid, sizeof(bid)) || !strstr(pt, "ALBUM")) {
		return true;
	}
	ytm_album_t *a = &sink->out[sink->count];
	memset(a, 0, sizeof(*a));
	snprintf(a->id_text, sizeof(a->id_text), "%s", bid);
	a->id = ytm_id_for(bid);

	int title = json_get(doc, item, "title");
	if (title >= 0) {
		text_of(doc, title, a->title, sizeof(a->title)); // a card
	}
	int flex = json_get(doc, item, "flexColumns");
	if (!a->title[0] && flex >= 0) {
		text_of(doc, find_in(doc, json_at(doc, flex, 0), json_at(doc, flex, 0), "text"), a->title,
				sizeof(a->title));
	}

	// The subtitle: "Album • Artist • 2023" in one order or another.
	int sub = json_get(doc, item, "subtitle");
	if (sub < 0 && flex >= 0) {
		sub = find_in(doc, json_at(doc, flex, 1), json_at(doc, flex, 1), "text");
	}
	int runs = sub >= 0 ? json_get(doc, sub, "runs") : -1;
	for (int r = 0; r < json_len(doc, runs); r++) {
		int run = json_at(doc, runs, r);
		char text[200] = "", rpt[64], rid[YTM_ID_MAX];
		json_obj_str(doc, run, "text", text, sizeof(text));
		if (browse_target(doc, run, rpt, sizeof(rpt), rid, sizeof(rid)) && strstr(rpt, "ARTIST")) {
			if (!a->artist[0]) {
				copy_clamped(a->artist, sizeof(a->artist), text);
			}
		} else if (strlen(text) == 4 && isdigit((unsigned char)text[0]) && isdigit((unsigned char)text[3])) {
			copy_clamped(a->released, sizeof(a->released), text);
		}
	}
	int thumb = json_get(doc, item, "thumbnailRenderer");
	if (thumb < 0) {
		thumb = json_get(doc, item, "thumbnail");
	}
	if (thumb >= 0) {
		cover_in(doc, thumb, a->cover, sizeof(a->cover));
	}
	// Albums show up more than once on an artist page (albums and singles
	// shelves, "fans might also like"...): keep the first.
	for (int i = 0; i < sink->count; i++) {
		if (strcmp(sink->out[i].id_text, a->id_text) == 0) {
			return true;
		}
	}
	sink->count++;
	return true;
}

typedef struct {
	ytm_artist_t *out;
	int max;
	int count;
} artist_sink_t;

static bool artist_from_item(const json_doc_t *doc, int item, void *user) {
	artist_sink_t *sink = user;
	if (sink->count >= sink->max) {
		return false;
	}
	char pt[64], bid[YTM_ID_MAX];
	int nav = json_get(doc, item, "navigationEndpoint");
	if (nav < 0 || !browse_target(doc, nav, pt, sizeof(pt), bid, sizeof(bid)) || !strstr(pt, "ARTIST")) {
		return true;
	}
	ytm_artist_t *a = &sink->out[sink->count];
	memset(a, 0, sizeof(*a));
	a->id = ytm_id_for(bid);
	int flex = json_get(doc, item, "flexColumns");
	if (flex >= 0) {
		text_of(doc, find_in(doc, json_at(doc, flex, 0), json_at(doc, flex, 0), "text"), a->name, sizeof(a->name));
	} else {
		text_of(doc, json_get(doc, item, "title"), a->name, sizeof(a->name));
	}
	int thumb = json_get(doc, item, "thumbnail");
	if (thumb < 0) {
		thumb = json_get(doc, item, "thumbnailRenderer");
	}
	if (thumb >= 0) {
		cover_in(doc, thumb, a->image, sizeof(a->image));
	}
	sink->count++;
	return true;
}

typedef struct {
	ytm_playlist_t *out;
	int max;
	int count;
} playlist_sink_t;

// The first separator YouTube Music writes between parts of a byline: " • " on
// the phone clients, " · " on some web answers. Returns the length of the text
// before it and leaves `rest` just past it (NULL when there is none).
static size_t byline_break(const char *line, const char **rest) {
	if (rest) {
		*rest = NULL;
	}
	const char *bullet = strstr(line, " \xE2\x80\xA2 ");
	const char *dot = strstr(line, " \xC2\xB7 ");
	const char *sep = !bullet ? dot : (!dot || bullet < dot ? bullet : dot);
	if (!sep) {
		return strlen(line);
	}
	const char *end = strchr(sep + 1, ' '); // the space that closes the separator
	if (rest) {
		*rest = end ? end + 1 : NULL;
	}
	return (size_t)(sep - line);
}

// The name part of a byline: the artist is what comes before the first
// separator. Album, views and likes sit after it and are not a name.
static void name_before(const char *line, char *out, size_t size) {
	size_t n = byline_break(line, NULL);
	if (n >= size) {
		n = size - 1;
	}
	memcpy(out, line, n);
	out[n] = '\0';
	while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\t')) {
		out[--n] = '\0';
	}
}

// The owner and the song count of a playlist row: "YouTube Music • 36 songs",
// and the same line prefixed by the item kind ("Playlist • ..."). The kind is
// not an owner; a number is the count, whether or not the row names it.
static void owner_and_count(const char *line, char *owner, size_t size, int *count) {
	owner[0] = '\0';
	*count = 0;
	bool named = false;
	for (const char *p = line; p && *p;) {
		const char *rest = NULL;
		size_t n = byline_break(p, &rest);
		char part[200];
		if (n >= sizeof(part)) {
			n = sizeof(part) - 1;
		}
		memcpy(part, p, n);
		part[n] = '\0';
		while (n > 0 && (part[n - 1] == ' ' || part[n - 1] == '\t')) {
			part[--n] = '\0';
		}
		if (part[0] && isdigit((unsigned char)part[0])) {
			if (*count == 0) {
				*count = atoi(part);
			}
		} else if (part[0] && !named && strcmp(part, "Playlist") != 0 && strcmp(part, "Album") != 0 &&
				   strcmp(part, "Song") != 0 && strcmp(part, "Video") != 0) {
			if (size) {
				size_t k = strlen(part);
				if (k >= size) {
					k = size - 1;
				}
				memcpy(owner, part, k);
				owner[k] = '\0';
			}
			named = true;
		}
		p = rest;
	}
}

static bool playlist_from_item(const json_doc_t *doc, int item, void *user) {
	playlist_sink_t *sink = user;
	if (sink->count >= sink->max) {
		return false;
	}
	char pt[64], bid[YTM_ID_MAX];
	int nav = json_get(doc, item, "navigationEndpoint");
	if (nav < 0 || !browse_target(doc, nav, pt, sizeof(pt), bid, sizeof(bid)) || !strstr(pt, "PLAYLIST")) {
		return true;
	}
	ytm_playlist_t *p = &sink->out[sink->count];
	memset(p, 0, sizeof(*p));
	snprintf(p->id, sizeof(p->id), "%s", bid); // keeps the "VL" prefix: it is what browse wants
	int title = json_get(doc, item, "title");
	if (title >= 0) {
		text_of(doc, title, p->name, sizeof(p->name)); // a card
	} else {
		int flex = json_get(doc, item, "flexColumns");
		if (flex >= 0 && json_len(doc, flex) > 0) {
			text_of(doc, find_in(doc, json_at(doc, flex, 0), json_at(doc, flex, 0), "text"), p->name,
					sizeof(p->name));
		}
	}
	int sub = json_get(doc, item, "subtitle");
	if (sub >= 0) {
		text_of(doc, sub, p->owner, sizeof(p->owner)); // a card
	} else {
		// A search row: "YouTube Music • 36 songs" in the second column. The
		// owner is the named part; the count is the number, when the row states
		// one at all.
		int flex = json_get(doc, item, "flexColumns");
		if (flex >= 0 && json_len(doc, flex) > 1) {
			char line[300] = "";
			text_of(doc, find_in(doc, json_at(doc, flex, 1), json_at(doc, flex, 1), "text"), line,
					sizeof(line));
			owner_and_count(line, p->owner, sizeof(p->owner), &p->track_count);
		}
	}
	int thumb = json_get(doc, item, "thumbnailRenderer");
	if (thumb < 0) {
		thumb = json_get(doc, item, "thumbnail"); // a search row's musicThumbnailRenderer
	}
	if (thumb >= 0) {
		cover_in(doc, thumb, p->image, sizeof(p->image));
	}
	sink->count++;
	return true;
}

// ---------------------------------------------------------------------------
// search
// ---------------------------------------------------------------------------

// The filter parameters music.youtube.com itself puts on its result chips
// (read off a live answer, November 2026).
#define PARAMS_SONGS "EgWKAQIIAWoKEAQQBRAVEAoQEQ=="
#define PARAMS_ALBUMS "EgWKAQIYAWoKEAQQBRAVEAoQEQ=="
#define PARAMS_ARTISTS "EgWKAQIgAWoKEAQQBRAVEAoQEQ=="
// "Featured playlists", the curated ones. Community playlists are a different
// chip and are not offered.
#define PARAMS_PLAYLISTS "EgeKAQQoADgBahIQBRAJEAMQChAEEBUQEBAOEBE="
#define PARAMS_NONE ""

// Runs a filtered search, or its next page. *text and *doc to free on true.
static bool search_call(const char *query, const char *params, int offset, char **text, json_doc_t *doc,
						bool *no_more) {
	*no_more = false;
	char owner[300];
	snprintf(owner, sizeof(owner), "search|%s|%.200s", params, query);
	if (offset > 0) {
		if (!continue_call("search", owner, text, doc)) {
			*no_more = true;
			return false;
		}
	} else {
		char q[600], fields[800];
		json_escape(query, q, sizeof(q));
		if (params[0]) {
			snprintf(fields, sizeof(fields), "\"query\":\"%s\",\"params\":\"%s\"", q, params);
		} else {
			snprintf(fields, sizeof(fields), "\"query\":\"%s\"", q);
		}
		if (!music_call("search", NULL, fields, text, doc)) {
			return false;
		}
	}
	remember_continuation(doc, owner);
	return true;
}

int ytm_search_tracks(const char *query, int offset, ytm_track_t *out, int max) {
	clear_error();
	char *text;
	json_doc_t doc;
	bool no_more;
	if (!search_call(query, PARAMS_SONGS, offset, &text, &doc, &no_more)) {
		return no_more ? 0 : -1;
	}
	track_sink_t sink = {.out = out, .max = max};
	for_each_renderer(&doc, "musicResponsiveListItemRenderer", track_from_item, &sink);
	json_free(&doc);
	free(text);

	// Where YouTube Music has no song catalogue (or the filter changed name
	// again) the Songs filter answers "No results". The unfiltered search
	// still lists songs and videos: better those than nothing.
	if (sink.count == 0 && offset == 0) {
		if (!search_call(query, PARAMS_NONE, 0, &text, &doc, &no_more)) {
			return 0;
		}
		for_each_renderer(&doc, "musicResponsiveListItemRenderer", track_from_item, &sink);
		json_free(&doc);
		free(text);
		cont_token[0] = '\0'; // the unfiltered answer pages differently: one page only
	}
	return sink.count;
}

int ytm_search_albums(const char *query, int offset, ytm_album_t *out, int max) {
	clear_error();
	char *text;
	json_doc_t doc;
	bool no_more;
	if (!search_call(query, PARAMS_ALBUMS, offset, &text, &doc, &no_more)) {
		return no_more ? 0 : -1;
	}
	album_sink_t sink = {.out = out, .max = max};
	for_each_renderer(&doc, "musicResponsiveListItemRenderer", album_from_item, &sink);
	json_free(&doc);
	free(text);
	return sink.count;
}

int ytm_search_artists(const char *query, int offset, ytm_artist_t *out, int max) {
	clear_error();
	char *text;
	json_doc_t doc;
	bool no_more;
	if (!search_call(query, PARAMS_ARTISTS, offset, &text, &doc, &no_more)) {
		return no_more ? 0 : -1;
	}
	artist_sink_t sink = {.out = out, .max = max};
	for_each_renderer(&doc, "musicResponsiveListItemRenderer", artist_from_item, &sink);
	json_free(&doc);
	free(text);
	return sink.count;
}

int ytm_search_playlists(const char *query, int offset, ytm_playlist_t *out, int max) {
	clear_error();
	char *text;
	json_doc_t doc;
	bool no_more;
	if (!search_call(query, PARAMS_PLAYLISTS, offset, &text, &doc, &no_more)) {
		return no_more ? 0 : -1;
	}
	playlist_sink_t sink = {.out = out, .max = max};
	for_each_renderer(&doc, "musicResponsiveListItemRenderer", playlist_from_item, &sink);
	json_free(&doc);
	free(text);
	return sink.count;
}

// ---------------------------------------------------------------------------
// browse
// ---------------------------------------------------------------------------

static bool browse_call(const char *browse_id, int offset, char **text, json_doc_t *doc, bool *no_more) {
	*no_more = false;
	char owner[300];
	snprintf(owner, sizeof(owner), "browse|%.250s", browse_id);
	if (offset > 0) {
		if (!continue_call("browse", owner, text, doc)) {
			*no_more = true;
			return false;
		}
	} else {
		char id[200], fields[300];
		json_escape(browse_id, id, sizeof(id));
		snprintf(fields, sizeof(fields), "\"browseId\":\"%s\"", id);
		if (!music_call("browse", NULL, fields, text, doc)) {
			return false;
		}
	}
	remember_continuation(doc, owner);
	return true;
}

int ytm_album_tracks(const char *album_id, int offset, ytm_track_t *out, int max) {
	clear_error();
	if (!album_id || !album_id[0]) {
		set_error("%s", tr("ytm_album_without_id"));
		return -1;
	}
	char *text;
	json_doc_t doc;
	bool no_more;
	if (!browse_call(album_id, offset, &text, &doc, &no_more)) {
		return no_more ? 0 : -1;
	}

	// The header: title, artist, cover. Its renderer has had several names.
	char title[YTM_TITLE_MAX] = "", artist[YTM_NAME_MAX] = "", cover[YTM_COVER_MAX] = "";
	int root = json_root(&doc);
	const char *headers[] = {"musicResponsiveHeaderRenderer", "musicDetailHeaderRenderer"};
	for (size_t h = 0; h < 2 && !title[0]; h++) {
		int hdr = find_in(&doc, root, root, headers[h]);
		if (hdr < 0) {
			continue;
		}
		text_of(&doc, json_get(&doc, hdr, "title"), title, sizeof(title));
		int strap = json_get(&doc, hdr, "straplineTextOne");
		if (strap < 0) {
			strap = json_get(&doc, hdr, "subtitle");
		}
		int runs = strap >= 0 ? json_get(&doc, strap, "runs") : -1;
		for (int r = 0; r < json_len(&doc, runs) && !artist[0]; r++) {
			int run = json_at(&doc, runs, r);
			char pt[64], bid[YTM_ID_MAX];
			if (browse_target(&doc, run, pt, sizeof(pt), bid, sizeof(bid)) && strstr(pt, "ARTIST")) {
				json_obj_str(&doc, run, "text", artist, sizeof(artist));
			}
		}
		if (!artist[0] && strap >= 0) {
			text_of(&doc, strap, artist, sizeof(artist));
		}
		cover_in(&doc, hdr, cover, sizeof(cover));
	}

	track_sink_t sink = {.out = out,
						 .max = max,
						 .album_title = title[0] ? title : NULL,
						 .album_id = album_id,
						 .album_artist = artist[0] ? artist : NULL,
						 .album_cover = cover[0] ? cover : NULL};
	for_each_renderer(&doc, "musicResponsiveListItemRenderer", track_from_item, &sink);
	for (int i = 0; i < sink.count; i++) {
		out[i].track_number = offset + i + 1;
	}
	json_free(&doc);
	free(text);
	return sink.count;
}

// First four-digit year (1900..2100) in a short header text.
static int year_from_text(const char *s) {
	if (!s) {
		return 0;
	}
	for (const char *p = s; *p;) {
		if (!isdigit((unsigned char)*p)) {
			p++;
			continue;
		}
		const char *start = p;
		while (isdigit((unsigned char)*p)) {
			p++;
		}
		if (p - start == 4) {
			int y = (start[0] - '0') * 1000 + (start[1] - '0') * 100 + (start[2] - '0') * 10 + (start[3] - '0');
			if (y >= 1900 && y <= 2100) {
				return y;
			}
		}
	}
	return 0;
}

int ytm_album_year(const char *album_id) {
	clear_error();
	if (!album_id || !album_id[0]) {
		return 0;
	}
	char *text;
	json_doc_t doc;
	bool no_more;
	if (!browse_call(album_id, 0, &text, &doc, &no_more)) {
		return 0;
	}
	int root = json_root(&doc);
	int year = 0;
	const char *headers[] = {"musicResponsiveHeaderRenderer", "musicDetailHeaderRenderer"};
	const char *keys[] = {"subtitle", "straplineTextOne", "secondSubtitle"};
	for (size_t h = 0; h < 2 && !year; h++) {
		int hdr = find_in(&doc, root, root, headers[h]);
		if (hdr < 0) {
			continue;
		}
		for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]) && !year; k++) {
			int sub = json_get(&doc, hdr, keys[k]);
			if (sub < 0) {
				continue;
			}
			int runs = json_get(&doc, sub, "runs");
			for (int r = 0; r < json_len(&doc, runs) && !year; r++) {
				char run_text[256] = "";
				if (json_obj_str(&doc, json_at(&doc, runs, r), "text", run_text, sizeof(run_text))) {
					year = year_from_text(run_text);
				}
			}
			if (!year) {
				char whole[400] = "";
				text_of(&doc, sub, whole, sizeof(whole));
				year = year_from_text(whole);
			}
		}
	}
	json_free(&doc);
	free(text);
	return year;
}

int ytm_artist_albums(long artist_id, int offset, ytm_album_t *out, int max) {
	clear_error();
	if (offset > 0) {
		return 0; // the artist page is one answer
	}
	char channel[YTM_ID_MAX];
	if (!ytm_key_for(artist_id, channel, sizeof(channel))) {
		set_error("%s", tr("ytm_cannot_reach_ytm"));
		return -1;
	}
	char *text;
	json_doc_t doc;
	bool no_more;
	if (!browse_call(channel, 0, &text, &doc, &no_more)) {
		return -1;
	}
	album_sink_t sink = {.out = out, .max = max};
	for_each_renderer(&doc, "musicTwoRowItemRenderer", album_from_item, &sink);
	json_free(&doc);
	free(text);
	return sink.count;
}

static const char *bare_playlist(const char *id) { return strncmp(id, "VL", 2) == 0 ? id + 2 : id; }

// Playlist ids that came from the account through the Data API: their tracks
// are read with playlistItems, not the anonymous WEB_REMIX browse.
#define OWN_PLAYLISTS_MAX 256
static char own_playlists[OWN_PLAYLISTS_MAX][YTM_ID_MAX];
static int own_playlist_count;
static pthread_mutex_t own_playlists_lock = PTHREAD_MUTEX_INITIALIZER;

static void own_playlist_register(const char *id) {
	if (!id || !id[0]) {
		return;
	}
	pthread_mutex_lock(&own_playlists_lock);
	bool known = false;
	for (int i = 0; i < own_playlist_count && !known; i++) {
		known = strcmp(own_playlists[i], id) == 0;
	}
	if (!known && own_playlist_count < OWN_PLAYLISTS_MAX) {
		snprintf(own_playlists[own_playlist_count++], YTM_ID_MAX, "%s", id);
	}
	pthread_mutex_unlock(&own_playlists_lock);
}

static bool own_playlist_has(const char *id) {
	bool found = false;
	pthread_mutex_lock(&own_playlists_lock);
	for (int i = 0; i < own_playlist_count && !found; i++) {
		found = strcmp(own_playlists[i], id) == 0;
	}
	pthread_mutex_unlock(&own_playlists_lock);
	return found;
}

static void own_playlists_clear(void) {
	pthread_mutex_lock(&own_playlists_lock);
	own_playlist_count = 0;
	pthread_mutex_unlock(&own_playlists_lock);
}

static void own_playlist_remove(const char *id) {
	if (!id || !id[0]) {
		return;
	}
	pthread_mutex_lock(&own_playlists_lock);
	for (int i = 0; i < own_playlist_count; i++) {
		if (strcmp(own_playlists[i], id) == 0) {
			own_playlists[i][0] = '\0';
			for (int j = i + 1; j < own_playlist_count; j++) {
				snprintf(own_playlists[j - 1], YTM_ID_MAX, "%s", own_playlists[j]);
			}
			own_playlist_count--;
			break;
		}
	}
	pthread_mutex_unlock(&own_playlists_lock);
}

static bool parse_data_playlist_item(const json_doc_t *doc, int item, ytm_track_t *t, char *vid, size_t vid_size) {
	vid[0] = '\0';
	int snippet = json_get(doc, item, "snippet");
	int res = json_get(doc, snippet, "resourceId");
	json_obj_str(doc, res, "videoId", vid, vid_size);
	if (!vid[0]) {
		int cd = json_get(doc, item, "contentDetails");
		json_obj_str(doc, cd, "videoId", vid, vid_size);
	}
	if (!vid[0]) {
		return false;
	}
	char title[YTM_TITLE_MAX] = "";
	json_obj_str(doc, snippet, "title", title, sizeof(title));
	if (!title[0] || strcmp(title, "Private video") == 0 || strcmp(title, "Deleted video") == 0) {
		return false;
	}
	memset(t, 0, sizeof(*t));
	t->id = ytm_id_for(vid);
	t->streamable = true;
	t->hires = false;
	t->sample_rate = 44100;
	t->bit_depth = 16;
	copy_clamped(t->title, sizeof(t->title), title);
	char artist[YTM_NAME_MAX] = "";
	if (!json_obj_str(doc, snippet, "videoOwnerChannelTitle", artist, sizeof(artist)) || !artist[0]) {
		json_obj_str(doc, snippet, "channelTitle", artist, sizeof(artist));
	}
	strip_topic(artist);
	copy_clamped(t->artist, sizeof(t->artist), artist);
	data_cover(doc, snippet, t->cover, sizeof(t->cover));
	if (!t->cover[0]) {
		snprintf(t->cover, sizeof(t->cover), "https://i.ytimg.com/vi/%s/hqdefault.jpg", vid);
	}
	return true;
}

static void fill_data_durations(ytm_track_t *out, char (*vids)[24], int count) {
	if (!vids || count <= 0) {
		return;
	}
	for (int start = 0; start < count; start += 50) {
		int end = start + 50 < count ? start + 50 : count;
		size_t qsize = (size_t)(end - start) * 24 + 64;
		char *query = malloc(qsize);
		if (!query) {
			continue;
		}
		size_t used = (size_t)snprintf(query, qsize, "?part=contentDetails&id=");
		for (int i = start; i < end; i++) {
			used += (size_t)snprintf(query + used, qsize - used, "%s%s", i > start ? "," : "", vids[i]);
		}
		char *text = NULL;
		json_doc_t doc;
		if (!data_call("GET", "videos", query, NULL, &text, &doc)) {
			free(query);
			continue;
		}
		free(query);
		int items = json_get(&doc, json_root(&doc), "items");
		for (int i = 0; i < json_len(&doc, items); i++) {
			int item = json_at(&doc, items, i);
			char id[24] = "";
			if (!json_obj_str(&doc, item, "id", id, sizeof(id))) {
				continue;
			}
			int cd = json_get(&doc, item, "contentDetails");
			char dur[64] = "";
			json_obj_str(&doc, cd, "duration", dur, sizeof(dur));
			int secs = parse_iso_duration(dur);
			if (!secs) {
				continue;
			}
			for (int k = start; k < end; k++) {
				if (strcmp(vids[k], id) == 0) {
					out[k].duration = secs;
				}
			}
		}
		json_free(&doc);
		free(text);
	}
}

// Reads a playlist's items through the Data API, filling `out` tracks or just
// their ids when `ids` is given. One videos request fills the durations.
static int api_playlist_tracks(const char *playlist_id, const char *owner, int offset, ytm_track_t *out, long *ids,
							   int max, bool want_durations) {
	if (max <= 0) {
		return 0;
	}
	char (*vids)[24] = NULL;
	if (want_durations && !ids) {
		vids = calloc((size_t)max, sizeof(*vids));
		if (!vids) {
			set_error("%s", tr("out_of_memory"));
			return -1;
		}
	}
	char enc_id[128];
	http_url_encode(playlist_id, enc_id, sizeof(enc_id));
	int count = 0, req_offset = offset;
	for (;;) {
		char tok[PAGE_TOKEN_MAX];
		if (!page_begin(owner, req_offset, tok, sizeof(tok))) {
			break;
		}
		int want = max - count;
		if (want > 50) {
			want = 50;
		}
		char query[PAGE_TOKEN_MAX * 3 + 384];
		if (tok[0]) {
			char enc[PAGE_TOKEN_MAX * 3 + 1];
			http_url_encode(tok, enc, sizeof(enc));
			snprintf(query, sizeof(query),
					 "?part=snippet,contentDetails&playlistId=%s&maxResults=%d&pageToken=%s", enc_id, want, enc);
		} else {
			snprintf(query, sizeof(query), "?part=snippet,contentDetails&playlistId=%s&maxResults=%d", enc_id,
					 want);
		}
		char *text = NULL;
		json_doc_t doc;
		if (!data_call("GET", "playlistItems", query, NULL, &text, &doc)) {
			free(vids);
			return -1;
		}
		int items = json_get(&doc, json_root(&doc), "items");
		for (int i = 0; i < json_len(&doc, items) && count < max; i++) {
			ytm_track_t tmp;
			ytm_track_t *t = ids ? &tmp : &out[count];
			char vid[24] = "";
			if (!parse_data_playlist_item(&doc, json_at(&doc, items, i), t, vid, sizeof(vid))) {
				continue;
			}
			if (ids) {
				ids[count] = t->id;
			} else if (vids) {
				snprintf(vids[count], sizeof(vids[count]), "%s", vid);
			}
			count++;
		}
		char next[PAGE_TOKEN_MAX] = "";
		json_obj_str(&doc, json_root(&doc), "nextPageToken", next, sizeof(next));
		json_free(&doc);
		free(text);
		page_remember(owner, next);
		if (count >= max || !next[0]) {
			break;
		}
		req_offset = 1;
	}
	if (want_durations && !ids && count > 0) {
		fill_data_durations(out, vids, count);
	}
	free(vids);
	return count;
}

static int tracks_of_browse(const char *browse_id, int offset, ytm_track_t *out, int max) {
	char *text;
	json_doc_t doc;
	bool no_more;
	if (!browse_call(browse_id, offset, &text, &doc, &no_more)) {
		return no_more ? 0 : -1;
	}
	track_sink_t sink = {.out = out, .max = max};
	for_each_renderer(&doc, "musicResponsiveListItemRenderer", track_from_item, &sink);
	for (int i = 0; i < sink.count; i++) {
		out[i].track_number = offset + i + 1;
	}
	json_free(&doc);
	free(text);
	return sink.count;
}

int ytm_playlist_tracks(const char *playlist_id, int offset, ytm_track_t *out, int max) {
	clear_error();
	if (!playlist_id || !playlist_id[0]) {
		set_error("%s", tr("ytm_playlist_without_id"));
		return -1;
	}
	const char *bare = bare_playlist(playlist_id);
	if (own_playlist_has(bare)) {
		char owner[180];
		snprintf(owner, sizeof(owner), "own_playlist:%s", bare);
		return api_playlist_tracks(bare, owner, offset, out, NULL, max, true);
	}
	char id[YTM_ID_MAX + 4];
	snprintf(id, sizeof(id), "VL%s", bare);
	return tracks_of_browse(id, offset, out, max);
}

static bool need_login(void) {
	if (ytm_logged_in()) {
		return false;
	}
	set_error("%s", tr("ytm_not_signed_in"));
	return true;
}

// "Liked music" is the playlist named LM.
int ytm_favorite_tracks(int offset, ytm_track_t *out, int max) {
	clear_error();
	if (need_login()) {
		return -1;
	}
	return api_playlist_tracks("LM", "fav_tracks", offset, out, NULL, max, true);
}

// Local list: YouTube Data API v3 has no saved-albums endpoint.
int ytm_favorite_albums(int offset, ytm_album_t *out, int max) {
	clear_error();
	if (!out || max <= 0) {
		return 0;
	}
	return ytmalbums_list(offset, out, max);
}

bool ytm_favorite_album_is(const char *album_id) { return ytmalbums_contains(album_id); }

int ytm_favorite_artists(int offset, ytm_artist_t *out, int max) {
	clear_error();
	if (max <= 0) {
		return 0;
	}
	if (need_login()) {
		return -1;
	}
	const char *owner = "fav_artists";
	int count = 0, req_offset = offset;
	for (;;) {
		char tok[PAGE_TOKEN_MAX];
		if (!page_begin(owner, req_offset, tok, sizeof(tok))) {
			break;
		}
		int want = max - count;
		if (want > 50) {
			want = 50;
		}
		char query[PAGE_TOKEN_MAX * 3 + 128];
		if (tok[0]) {
			char enc[PAGE_TOKEN_MAX * 3 + 1];
			http_url_encode(tok, enc, sizeof(enc));
			snprintf(query, sizeof(query), "?part=snippet&mine=true&maxResults=%d&pageToken=%s", want, enc);
		} else {
			snprintf(query, sizeof(query), "?part=snippet&mine=true&maxResults=%d", want);
		}
		char *text = NULL;
		json_doc_t doc;
		if (!data_call("GET", "subscriptions", query, NULL, &text, &doc)) {
			return -1;
		}
		int items = json_get(&doc, json_root(&doc), "items");
		for (int i = 0; i < json_len(&doc, items) && count < max; i++) {
			int item = json_at(&doc, items, i);
			int snippet = json_get(&doc, item, "snippet");
			int res = json_get(&doc, snippet, "resourceId");
			char channel_id[YTM_ID_MAX] = "";
			if (!json_obj_str(&doc, res, "channelId", channel_id, sizeof(channel_id))) {
				continue;
			}
			ytm_artist_t *a = &out[count];
			memset(a, 0, sizeof(*a));
			a->id = ytm_id_for(channel_id);
			json_obj_str(&doc, snippet, "title", a->name, sizeof(a->name));
			data_cover(&doc, snippet, a->image, sizeof(a->image));
			count++;
		}
		char next[PAGE_TOKEN_MAX] = "";
		json_obj_str(&doc, json_root(&doc), "nextPageToken", next, sizeof(next));
		json_free(&doc);
		free(text);
		page_remember(owner, next);
		if (count >= max || !next[0]) {
			break;
		}
		req_offset = 1;
	}
	return count;
}

int ytm_user_playlists(int offset, ytm_playlist_t *out, int max) {
	clear_error();
	if (max <= 0) {
		return 0;
	}
	if (need_login()) {
		return -1;
	}
	const char *owner = "user_playlists";
	int count = 0, req_offset = offset;
	for (;;) {
		char tok[PAGE_TOKEN_MAX];
		if (!page_begin(owner, req_offset, tok, sizeof(tok))) {
			break;
		}
		int want = max - count;
		if (want > 50) {
			want = 50;
		}
		char query[PAGE_TOKEN_MAX * 3 + 128];
		if (tok[0]) {
			char enc[PAGE_TOKEN_MAX * 3 + 1];
			http_url_encode(tok, enc, sizeof(enc));
			snprintf(query, sizeof(query),
					 "?part=snippet,contentDetails&mine=true&maxResults=%d&pageToken=%s", want, enc);
		} else {
			snprintf(query, sizeof(query), "?part=snippet,contentDetails&mine=true&maxResults=%d", want);
		}
		char *text = NULL;
		json_doc_t doc;
		if (!data_call("GET", "playlists", query, NULL, &text, &doc)) {
			return -1;
		}
		int items = json_get(&doc, json_root(&doc), "items");
		for (int i = 0; i < json_len(&doc, items) && count < max; i++) {
			int item = json_at(&doc, items, i);
			char id[YTM_ID_MAX] = "";
			if (!json_obj_str(&doc, item, "id", id, sizeof(id))) {
				continue;
			}
			int snippet = json_get(&doc, item, "snippet");
			int cd = json_get(&doc, item, "contentDetails");
			ytm_playlist_t *p = &out[count];
			memset(p, 0, sizeof(*p));
			snprintf(p->id, sizeof(p->id), "%s", id);
			json_obj_str(&doc, snippet, "title", p->name, sizeof(p->name));
			json_obj_str(&doc, snippet, "channelTitle", p->owner, sizeof(p->owner));
			data_cover(&doc, snippet, p->image, sizeof(p->image));
			p->track_count = (int)json_obj_long(&doc, cd, "itemCount", 0);
			own_playlist_register(id);
			count++;
		}
		char next[PAGE_TOKEN_MAX] = "";
		json_obj_str(&doc, json_root(&doc), "nextPageToken", next, sizeof(next));
		json_free(&doc);
		free(text);
		page_remember(owner, next);
		if (count >= max || !next[0]) {
			break;
		}
		req_offset = 1;
	}
	return count;
}

// "new" is the new-releases grid; the other two showcases have no album-shaped
// equivalent without an account, so they answer nothing and the page drops
// their rows.
int ytm_featured_albums(const char *type, int offset, ytm_album_t *out, int max) {
	clear_error();
	if (!type || strcmp(type, "new") != 0) {
		return 0;
	}
	char *text;
	json_doc_t doc;
	bool no_more;
	if (!browse_call("FEmusic_new_releases_albums", offset, &text, &doc, &no_more) &&
		(no_more || offset > 0 || !browse_call("FEmusic_new_releases", 0, &text, &doc, &no_more))) {
		return 0; // the page drops the row rather than showing an error
	}
	album_sink_t sink = {.out = out, .max = max};
	for_each_renderer(&doc, "musicTwoRowItemRenderer", album_from_item, &sink);
	json_free(&doc);
	free(text);
	return sink.count;
}

// ---------------------------------------------------------------------------
// the mix: what to play after one song
//
// One request to the same `next` endpoint the watch page uses, with the seed
// song as a radio playlist of its own ("RDAMVM" + video id). The answer is the
// queue panel the phone client draws, so its rows are read from
// playlistPanelVideoRenderer rather than the list renderers above.
// ---------------------------------------------------------------------------

typedef struct {
	ytm_track_t *out;
	int max;
	int count;
} mix_sink_t;

static bool mix_from_item(const json_doc_t *doc, int item, void *user) {
	mix_sink_t *sink = user;
	if (sink->count >= sink->max) {
		return false;
	}
	char video_id[24] = "";
	find_str(doc, item, "videoId", video_id, sizeof(video_id));
	if (!video_id[0]) {
		return true; // a header row, not a song
	}
	ytm_track_t *t = &sink->out[sink->count];
	memset(t, 0, sizeof(*t));
	t->id = ytm_id_for(video_id);
	t->streamable = true;
	t->sample_rate = 44100;
	t->bit_depth = 16;
	text_of(doc, json_get(doc, item, "title"), t->title, sizeof(t->title));
	if (!t->title[0]) {
		return true;
	}
	// "Artist • Album • 2020" (or "Artist • 1.2B views"): only the first part
	// is the artist.
	char byline[400] = "";
	int line = json_get(doc, item, "longBylineText");
	if (line < 0) {
		line = json_get(doc, item, "shortBylineText");
	}
	if (line >= 0) {
		text_of(doc, line, byline, sizeof(byline));
		name_before(byline, t->artist, sizeof(t->artist));
	}
	char length[32] = "";
	text_of(doc, json_get(doc, item, "lengthText"), length, sizeof(length));
	t->duration = parse_duration(length);
	int thumb = json_get(doc, item, "thumbnail");
	if (thumb >= 0) {
		cover_in(doc, thumb, t->cover, sizeof(t->cover));
	}
	if (!t->cover[0]) {
		snprintf(t->cover, sizeof(t->cover), "https://i.ytimg.com/vi/%s/hqdefault.jpg", video_id);
	}
	t->track_number = sink->count + 1;
	sink->count++;
	return true;
}

int ytm_start_mix(long track_id, ytm_track_t *out, int max) {
	clear_error();
	char video_id[YTM_ID_MAX];
	if (!ytm_key_for(track_id, video_id, sizeof(video_id))) {
		set_error("%s", tr("ytm_track_without_id"));
		return -1;
	}
	// What YouTube Music's own client sends: the seed song, a radio playlist
	// named after it, and the audio-only tuner setting.
	char fields[600];
	snprintf(fields, sizeof(fields),
			 "\"videoId\":\"%s\",\"playlistId\":\"RDAMVM%s\",\"params\":\"wAEB\","
			 "\"enablePersistentPlaylistPanel\":true,\"isAudioOnly\":true,"
			 "\"tunerSettingValue\":\"AUTOMIX_SETTING_NORMAL\"",
			 video_id, video_id);
	char *text;
	json_doc_t doc;
	if (!music_call("next", NULL, fields, &text, &doc)) {
		return -1;
	}
	mix_sink_t sink = {.out = out, .max = max};
	for_each_renderer(&doc, "playlistPanelVideoRenderer", mix_from_item, &sink);
	json_free(&doc);
	free(text);
	return sink.count;
}

// ---------------------------------------------------------------------------
// the stream
// ---------------------------------------------------------------------------

typedef struct {
	const char *name;
	const char *context; // the "client" object
	const char *agent;
} player_client_t;

static const player_client_t PLAYER_CLIENTS[] = {
	{"visionos",
	 "{\"clientName\":\"VISIONOS\",\"clientVersion\":\"1.03\",\"deviceMake\":\"Apple\",\"deviceModel\":"
	 "\"RealityDevice17,1\",\"osName\":\"visionOS\",\"osVersion\":\"26.6.1\"",
	 "com.google.visionosyoutube/1.03 (RealityDevice17,1; U; CPU visionOS 26_6_1 like Mac OS X; en_US) gzip"},
	{"visionos_102",
	 "{\"clientName\":\"VISIONOS\",\"clientVersion\":\"1.02\",\"deviceMake\":\"Apple\",\"deviceModel\":"
	 "\"RealityDevice14,1\",\"osName\":\"visionOS\",\"osVersion\":\"26.6.1\"",
	 "com.google.visionosyoutube/1.02 (RealityDevice14,1; U; CPU visionOS 26_6_1 like Mac OS X; en_US) gzip"},
	{"android_music",
	 "{\"clientName\":\"ANDROID_MUSIC\",\"clientVersion\":\"7.12.52\",\"deviceMake\":\"Google\",\"deviceModel\":"
	 "\"Pixel 8\",\"osName\":\"Android\",\"osVersion\":\"14\"",
	 "com.google.android.apps.youtube.music/7.12.52 (Linux; U; Android 14) gzip"},
	{"android_vr",
	 "{\"clientName\":\"ANDROID_VR\",\"clientVersion\":\"1.64.34\",\"deviceMake\":\"Pico\",\"deviceModel\":"
	 "\"A8110\",\"osName\":\"Android\",\"osVersion\":\"10\",\"androidSdkVersion\":29",
	 "com.google.android.apps.youtube.vr.pico/1.64.34 (Linux; U; Android 10; en_US; A8110 Build/5.13.7)"},
	{"android_vr_old",
	 "{\"clientName\":\"ANDROID_VR\",\"clientVersion\":\"1.62.27\",\"deviceMake\":\"Oculus\",\"deviceModel\":"
	 "\"Quest 3\",\"osName\":\"Android\",\"osVersion\":\"12L\",\"androidSdkVersion\":32",
	 "com.google.android.apps.youtube.vr.oculus/1.62.27 (Linux; U; Android 12L; eureka-user "
	 "Build/SQ3A.220605.009.A1) gzip"},
};

// Asks one client. True with `out` filled when an itag 251 or 140 with a plain URL
// came back. `reason` gets YouTube's own words when it refused.
static bool try_player(const player_client_t *c, const char *video_id, ytm_stream_t *out, char *reason,
					   size_t reason_size) {
	char visitor[256];
	current_visitor(visitor, sizeof(visitor));
	char body[1400];
	snprintf(body, sizeof(body),
			 "{\"context\":{\"client\":%s,\"visitorData\":\"%s\",\"hl\":\"%s\",\"gl\":\"%s\"}},\"videoId\":\"%s\","
			 "\"contentCheckOk\":true,\"racyCheckOk\":true}",
			 c->context, visitor, hl, region(), video_id);
	char headers[700];
	snprintf(headers, sizeof(headers), "User-Agent: %s\r\nX-Goog-Api-Format-Version: 2\r\n%s%s%s", c->agent,
			 visitor[0] ? "X-Goog-Visitor-Id: " : "", visitor, visitor[0] ? "\r\n" : "");

	http_req_t req = {0};
	req.method = "POST";
	req.body = body;
	req.content_type = "application/json";
	req.extra_headers = headers;
	req.want_error_body = true;
	char *text = NULL;
	size_t len = 0;
	int status = 0;
	if (!http_request(YTM_PLAYER_API, &req, &text, &len, YTM_BODY_LIMIT, YTM_TIMEOUT_SECS, &status) || !text) {
		free(text);
		snprintf(reason, reason_size, "%s", tr("ytm_cannot_reach_ytm"));
		return false;
	}

	bool found = false;
	json_doc_t doc;
	if (json_parse(text, &doc)) {
		int root = json_root(&doc);
		// The length the service states for the track. Kept here because the
		// list row a track was picked from does not always carry one, and a
		// track playing from a file that is still being written needs it for
		// the clock and the bar (see ytmcache_duration_secs).
		int vd = json_get(&doc, root, "videoDetails");
		if (vd >= 0) {
			out->duration_secs = (int)json_obj_long(&doc, vd, "lengthSeconds", 0);
		}
		char state[32] = "";
		int ps = json_get(&doc, root, "playabilityStatus");
		json_obj_str(&doc, ps, "status", state, sizeof(state));
		if (strcmp(state, "OK") != 0) {
			char why[200] = "";
			json_obj_str(&doc, ps, "reason", why, sizeof(why));
			snprintf(reason, reason_size, "%s", why[0] ? why : state);
		}
		// The chosen stream first, the other one when this track lacks it.
		int formats = json_path(&doc, root, "streamingData.adaptiveFormats");
		int wanted[2] = {251, 140};
		if (quality == YTM_QUALITY_AAC128) {
			wanted[0] = 140;
			wanted[1] = 251;
		}
		for (int w = 0; w < 2 && !found; w++) {
			for (int i = 0; i < json_len(&doc, formats) && !found; i++) {
				int f = json_at(&doc, formats, i);
				if (json_obj_long(&doc, f, "itag", 0) != wanted[w]) {
					continue;
				}
				if (!json_obj_str(&doc, f, "url", out->url, sizeof(out->url)) || !out->url[0]) {
					continue; // ciphered: not for us
				}
				char cl[24] = "";
				json_obj_str(&doc, f, "contentLength", cl, sizeof(cl));
				out->content_length = strtol(cl, NULL, 10);
				out->kind = YTM_STREAM_FILE;
				if (wanted[w] == 251) {
					snprintf(out->mime, sizeof(out->mime), "audio/opus");
					snprintf(out->codecs, sizeof(out->codecs), "opus");
					out->sample_rate = 48000;
				} else {
					snprintf(out->mime, sizeof(out->mime), "audio/aac");
					snprintf(out->codecs, sizeof(out->codecs), "mp4a.40.2");
					out->sample_rate = (int)json_obj_long(&doc, f, "audioSampleRate", 44100);
				}
				out->bit_depth = 16;
				snprintf(out->user_agent, sizeof(out->user_agent), "%s", c->agent);
				found = true;
			}
		}
		json_free(&doc);
	} else {
		snprintf(reason, reason_size, "%s", tr("ytm_unreadable_reply"));
	}
	free(text);
	return found;
}

bool ytm_track_stream(long track_id, ytm_stream_t *out) {
	clear_error();
	memset(out, 0, sizeof(*out));
	char video_id[YTM_ID_MAX];
	if (!ytm_key_for(track_id, video_id, sizeof(video_id))) {
		set_error("%s", tr("ytm_track_without_id"));
		return false;
	}

	char reason[200] = "";
	// The configured order: names separated by commas.
	char list[128];
	snprintf(list, sizeof(list), "%s", player_clients);
	char *save = NULL;
	for (char *name = strtok_r(list, ", ", &save); name; name = strtok_r(NULL, ", ", &save)) {
		for (size_t i = 0; i < sizeof(PLAYER_CLIENTS) / sizeof(PLAYER_CLIENTS[0]); i++) {
			if (strcmp(PLAYER_CLIENTS[i].name, name) != 0) {
				continue;
			}
			// Up to three visitor ids per client: some ids land in an A/B test
			// that refuses everything, a new one does not (Morphe does the same).
			for (int attempt = 0; attempt < 3; attempt++) {
				char visitor[8];
				current_visitor(visitor, sizeof(visitor));
				if (!visitor[0]) {
					renew_visitor();
				}
				if (try_player(&PLAYER_CLIENTS[i], video_id, out, reason, sizeof(reason))) {
					printf("ytmusic: %s via %s, %ld bytes\n", video_id, name, out->content_length);
					return true;
				}
				printf("ytmusic: %s refused by %s: %s\n", video_id, name, reason);
				if (!strstr(reason, "bot") && !strstr(reason, "LOGIN")) {
					break; // not a visitor problem: the next client may do better
				}
				renew_visitor();
			}
		}
	}
	set_error("%s", reason[0] ? reason : tr("ytm_no_track_address"));
	return false;
}

bool ytm_track_album_id(long track_id, char *out, size_t size) {
	if (out && size) {
		out[0] = '\0';
	}
	if (!out || size == 0) {
		return false;
	}
	char video_id[YTM_ID_MAX];
	if (!ytm_key_for(track_id, video_id, sizeof(video_id))) {
		return false;
	}
	char escaped[128], fields[256];
	json_escape(video_id, escaped, sizeof(escaped));
	snprintf(fields, sizeof(fields), "\"videoId\":\"%s\"", escaped);
	char *text = NULL;
	json_doc_t doc;
	if (!music_call("next", NULL, fields, &text, &doc)) {
		return false;
	}
	bool found = false;
	for (int i = 0; i < doc.count && !found; i++) {
		if (!is_key(&doc, i) || !key_is(&doc, i, "browseId") || i + 1 >= doc.count) {
			continue;
		}
		char bid[YTM_ID_MAX];
		if (json_str(&doc, i + 1, bid, sizeof(bid)) && strncmp(bid, "MPREb_", 6) == 0) {
			snprintf(out, size, "%s", bid);
			found = true;
		}
	}
	json_free(&doc);
	free(text);
	return found;
}

bool ytm_dash_segment_url(const ytm_stream_t *stream, int number, char *out, size_t size) {
	(void)stream;
	(void)number;
	(void)out;
	(void)size;
	return false; // YouTube Music never sends segments here
}

// ---------------------------------------------------------------------------
// covers: the lists already carry finished URLs
// ---------------------------------------------------------------------------

void ytm_cover_url(const char *uuid, int size_px, char *out, size_t out_size) {
	(void)size_px;
	snprintf(out, out_size, "%s", uuid ? uuid : "");
}

int ytm_cover_px(void) { return cover_px; }

void ytm_artist_image_url(const char *uuid, int size_px, char *out, size_t out_size) {
	ytm_cover_url(uuid, size_px, out, out_size);
}

// ---------------------------------------------------------------------------
// writing to the account
// ---------------------------------------------------------------------------

static bool like_video(long track_id, const char *rating) {
	clear_error();
	char vid[YTM_ID_MAX];
	if (!ytm_key_for(track_id, vid, sizeof(vid))) {
		set_error("%s", tr("ytm_track_without_id"));
		return false;
	}
	if (need_login()) {
		return false;
	}
	char query[YTM_ID_MAX * 3 + 32];
	snprintf(query, sizeof(query), "?id=%s&rating=%s", vid, rating);
	char *text = NULL;
	json_doc_t doc;
	if (!data_call("POST", "videos/rate", query, NULL, &text, &doc)) {
		return false;
	}
	json_free(&doc);
	free(text);
	return true;
}

bool ytm_favorite_add_track(long track_id) { return like_video(track_id, "like"); }
bool ytm_favorite_remove_track(long track_id) { return like_video(track_id, "none"); }

int ytm_favorite_track_ids(long *out, int max) {
	clear_error();
	if (need_login()) {
		return -1;
	}
	return api_playlist_tracks("LM", "fav_ids", 0, NULL, out, max, false);
}

// Album favourites are stored locally: the Data API has no saved-albums
// endpoint, and the UI must work offline and without an account.
bool ytm_favorite_add_album_info(const ytm_album_t *album) {
	clear_error();
	if (!album || !album->id_text[0]) {
		set_error("%s", tr("ytm_album_without_id"));
		return false;
	}
	if (!ytmalbums_add(album)) {
		set_error("%s", tr("ytm_change_refused"));
		return false;
	}
	return true;
}

bool ytm_favorite_add_album(const char *album_id) {
	clear_error();
	if (!album_id || !album_id[0]) {
		set_error("%s", tr("ytm_album_without_id"));
		return false;
	}
	ytm_album_t album = {0};
	snprintf(album.id_text, sizeof(album.id_text), "%s", album_id);
	album.id = ytm_id_for(album_id);
	if (!ytmalbums_add(&album)) {
		set_error("%s", tr("ytm_change_refused"));
		return false;
	}
	return true;
}

bool ytm_favorite_remove_album(const char *album_id) {
	clear_error();
	if (!album_id || !album_id[0]) {
		set_error("%s", tr("ytm_album_without_id"));
		return false;
	}
	if (!ytmalbums_remove(album_id)) {
		set_error("%s", tr("ytm_change_refused"));
		return false;
	}
	return true;
}

bool ytm_playlist_delete(const char *playlist_id) {
	clear_error();
	if (!playlist_id || !playlist_id[0]) {
		set_error("%s", tr("ytm_playlist_without_id"));
		return false;
	}
	if (need_login()) {
		return false;
	}
	const char *bare = bare_playlist(playlist_id);
	char enc[YTM_ID_MAX * 3];
	http_url_encode(bare, enc, sizeof(enc));
	char query[YTM_ID_MAX * 3 + 8];
	snprintf(query, sizeof(query), "?id=%s", enc);
	char *text = NULL;
	json_doc_t doc;
	if (!data_call("DELETE", "playlists", query, NULL, &text, &doc)) {
		return false;
	}
	json_free(&doc);
	free(text);
	own_playlist_remove(bare);
	return true;
}

bool ytm_playlist_create(const char *name, char *out_id, size_t out_size) {
	clear_error();
	if (need_login()) {
		return false;
	}
	char title[400], body[700];
	json_escape(name ? name : "", title, sizeof(title));
	snprintf(body, sizeof(body),
			 "{\"snippet\":{\"title\":\"%s\",\"description\":\"\"},\"status\":{\"privacyStatus\":\"private\"}}", title);
	char *text = NULL;
	json_doc_t doc;
	if (!data_call("POST", "playlists", "?part=snippet,status", body, &text, &doc)) {
		return false;
	}
	char id[YTM_ID_MAX] = "";
	json_obj_str(&doc, json_root(&doc), "id", id, sizeof(id));
	json_free(&doc);
	free(text);
	if (!id[0]) {
		set_error("%s", tr("ytm_change_refused"));
		return false;
	}
	own_playlist_register(id);
	snprintf(out_id, out_size, "%s", id);
	return true;
}

bool ytm_playlist_add_track(const char *playlist_id, long track_id) {
	clear_error();
	if (!playlist_id || !playlist_id[0]) {
		set_error("%s", tr("ytm_playlist_without_id"));
		return false;
	}
	char vid[YTM_ID_MAX];
	if (!ytm_key_for(track_id, vid, sizeof(vid))) {
		set_error("%s", tr("ytm_track_without_id"));
		return false;
	}
	if (need_login()) {
		return false;
	}
	char body[400];
	snprintf(body, sizeof(body),
			 "{\"snippet\":{\"playlistId\":\"%s\",\"resourceId\":{\"kind\":\"youtube#video\",\"videoId\":\"%s\"}}}",
			 bare_playlist(playlist_id), vid);
	char *text = NULL;
	json_doc_t doc;
	if (!data_call("POST", "playlistItems", "?part=snippet", body, &text, &doc)) {
		return false;
	}
	json_free(&doc);
	free(text);
	return true;
}

// ---------------------------------------------------------------------------
// lyrics
// ---------------------------------------------------------------------------

// The lyrics page of a song is a browse id ("MPLYt...") on the "Lyrics" tab
// that the watch page ("next") lists beside "Up next".
static bool lyrics_browse_id(const json_doc_t *doc, char *out, size_t size) {
	for (int i = 0; i < doc->count; i++) {
		if (!is_key(doc, i) || !key_is(doc, i, "browseId") || i + 1 >= doc->count) {
			continue;
		}
		if (json_str(doc, i + 1, out, size) && strncmp(out, "MPLYt", 5) == 0) {
			return true;
		}
	}
	out[0] = '\0';
	return false;
}

// Every run of a {"runs":[...]} joined, without a size limit per run: the
// words of a whole song are one run.
static char *runs_text(const json_doc_t *doc, int obj) {
	int runs = json_get(doc, obj, "runs");
	int n = json_len(doc, runs);
	size_t total = 1;
	for (int i = 0; i < n; i++) {
		int t = json_get(doc, json_at(doc, runs, i), "text");
		if (t >= 0) {
			total += (size_t)(doc->toks[t].end - doc->toks[t].start) + 1;
		}
	}
	char *out = n > 0 ? malloc(total) : NULL;
	if (!out) {
		return NULL;
	}
	size_t used = 0;
	out[0] = '\0';
	for (int i = 0; i < n; i++) {
		int t = json_get(doc, json_at(doc, runs, i), "text");
		if (t >= 0 && json_str(doc, t, out + used, total - used)) {
			used += strlen(out + used);
		}
	}
	return out;
}

char *ytm_lyrics(const char *video_id, char *source, size_t source_size) {
	clear_error();
	if (source && source_size) {
		source[0] = '\0';
	}
	if (!video_id || !video_id[0]) {
		return NULL;
	}
	char fields[256], escaped[128];
	json_escape(video_id, escaped, sizeof(escaped));
	snprintf(fields, sizeof(fields), "\"videoId\":\"%s\"", escaped);

	char *text;
	json_doc_t doc;
	if (!music_call("next", NULL, fields, &text, &doc)) {
		return NULL;
	}
	char browse_id[160];
	bool has = lyrics_browse_id(&doc, browse_id, sizeof(browse_id));
	json_free(&doc);
	free(text);
	if (!has) {
		return NULL;
	}

	json_escape(browse_id, escaped, sizeof(escaped));
	snprintf(fields, sizeof(fields), "\"browseId\":\"%s\"", escaped);
	if (!music_call("browse", NULL, fields, &text, &doc)) {
		return NULL;
	}
	char *words = NULL;
	for (int i = 0; i < doc.count && !words; i++) {
		if (!is_key(&doc, i) || !key_is(&doc, i, "musicDescriptionShelfRenderer") || i + 1 >= doc.count) {
			continue;
		}
		int shelf = i + 1;
		int desc = json_get(&doc, shelf, "description");
		if (desc >= 0) {
			words = runs_text(&doc, desc);
		}
		int footer = json_get(&doc, shelf, "footer");
		if (words && footer >= 0 && source && source_size) {
			text_of(&doc, footer, source, source_size);
		}
	}
	json_free(&doc);
	free(text);
	if (words && !words[0]) {
		free(words);
		words = NULL;
	}
	return words;
}
