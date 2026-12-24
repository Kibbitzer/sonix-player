#ifndef YTMTAGS_H
#define YTMTAGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Embedded tags for tracks downloaded from YouTube Music.
//
// The Ogg Opus cache file gets a rewritten OpusTags comment header (Vorbis
// comments plus a base64 METADATA_BLOCK_PICTURE), with every following Ogg
// page renumbered and its CRC recomputed. The ADTS AAC cache file gets an
// ID3v2.4 tag in front (TIT2, TPE1, TALB, TPE2, TRCK, TPOS, TDRC, APIC, and a
// TXXX YTM_ID used for collision checks). No sidecar files are written.

typedef struct {
	const char *title;
	const char *artist;
	const char *album;
	const char *album_artist;
	const char *ytm_id; // identifier used to recognise an existing download
	int track;
	int disc;
	int year; // 0 when unknown
	const uint8_t *cover; // JPEG or PNG bytes, NULL for none
	size_t cover_len;
} ytmtags_t;

// Rewrites `path` in place with a new OpusTags packet. False on a file that is
// not Ogg Opus or a damaged Ogg page stream.
bool ytmtags_write_ogg(const char *path, const ytmtags_t *tags);

// Rewrites `path` in place with an ID3v2.4 tag in front of the ADTS bytes.
bool ytmtags_write_id3(const char *path, const ytmtags_t *tags);

// Reads back YTM_ID from either tag format. False when absent or unreadable.
bool ytmtags_read_id(const char *path, char *out, size_t size);

#endif /* YTMTAGS_H */
