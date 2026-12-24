#include "ytmtags.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <ogg/ogg.h>

#include "src/system/library/oggtags.h"

#define PATH_BUF 1200
#define COPY_CHUNK 32768

// ---------------------------------------------------------------------------
// little helpers
// ---------------------------------------------------------------------------

static void put_le32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static void put_be32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static const char *image_mime(const uint8_t *d, size_t n) {
	if (d && n >= 2 && d[0] == 0xFF && d[1] == 0xD8) {
		return "image/jpeg";
	}
	if (d && n >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G' && d[4] == 0x0D &&
		d[5] == 0x0A && d[6] == 0x1A && d[7] == 0x0A) {
		return "image/png";
	}
	return NULL;
}

static bool tmp_path(const char *path, char *out, size_t size) {
	int n = snprintf(out, size, "%s.tmp", path);
	return n > 0 && (size_t)n < size;
}

// ---------------------------------------------------------------------------
// growable buffer
// ---------------------------------------------------------------------------

typedef struct {
	uint8_t *data;
	size_t len;
	size_t cap;
} buf_t;

static bool buf_reserve(buf_t *b, size_t add) {
	if (add > SIZE_MAX - b->len) {
		return false;
	}
	if (b->len + add <= b->cap) {
		return true;
	}
	size_t cap = b->cap ? b->cap : 256;
	while (cap < b->len + add) {
		if (cap > SIZE_MAX / 2) {
			return false;
		}
		cap *= 2;
	}
	uint8_t *grown = realloc(b->data, cap);
	if (!grown) {
		return false;
	}
	b->data = grown;
	b->cap = cap;
	return true;
}

static bool buf_append(buf_t *b, const void *data, size_t len) {
	if (!buf_reserve(b, len)) {
		return false;
	}
	if (len) {
		memcpy(b->data + b->len, data, len);
	}
	b->len += len;
	return true;
}

static bool buf_u32le(buf_t *b, uint32_t v) {
	uint8_t tmp[4];
	put_le32(tmp, v);
	return buf_append(b, tmp, 4);
}

// ---------------------------------------------------------------------------
// OpusTags packet
// ---------------------------------------------------------------------------

static bool add_comment(buf_t *b, const char *key, const char *value) {
	if (!key || !*key || !value || !*value) {
		return true;
	}
	size_t klen = strlen(key);
	size_t vlen = strlen(value);
	if (klen + 1 + vlen > UINT32_MAX) {
		return false;
	}
	if (!buf_u32le(b, (uint32_t)(klen + 1 + vlen))) {
		return false;
	}
	return buf_append(b, key, klen) && buf_append(b, "=", 1) && buf_append(b, value, vlen);
}

static const char b64_chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static char *base64_encode(const uint8_t *in, size_t len, size_t *out_len) {
	size_t n = 4 * ((len + 2) / 3);
	char *out = malloc(n + 1);
	if (!out) {
		return NULL;
	}
	size_t o = 0;
	for (size_t i = 0; i < len; i += 3) {
		uint32_t v = (uint32_t)in[i] << 16;
		if (i + 1 < len) {
			v |= (uint32_t)in[i + 1] << 8;
		}
		if (i + 2 < len) {
			v |= in[i + 2];
		}
		out[o++] = b64_chars[(v >> 18) & 0x3F];
		out[o++] = b64_chars[(v >> 12) & 0x3F];
		out[o++] = (i + 1 < len) ? b64_chars[(v >> 6) & 0x3F] : '=';
		out[o++] = (i + 2 < len) ? b64_chars[v & 0x3F] : '=';
	}
	out[o] = '\0';
	*out_len = o;
	return out;
}

static bool add_picture_comment(buf_t *b, const uint8_t *cover, size_t cover_len) {
	const char *mime = image_mime(cover, cover_len);
	if (!mime) {
		return false;
	}
	size_t mlen = strlen(mime);
	if (cover_len > UINT32_MAX) {
		return false;
	}
	size_t block_len = 4 + 4 + mlen + 4 + 16 + 4 + cover_len;
	uint8_t *block = malloc(block_len);
	if (!block) {
		return false;
	}
	uint8_t *p = block;
	put_be32(p, 3); // front cover
	p += 4;
	put_be32(p, (uint32_t)mlen);
	p += 4;
	memcpy(p, mime, mlen);
	p += mlen;
	put_be32(p, 0); // empty description
	p += 4;
	for (int i = 0; i < 4; i++) { // width, height, depth, colors
		put_be32(p, 0);
		p += 4;
	}
	put_be32(p, (uint32_t)cover_len);
	p += 4;
	memcpy(p, cover, cover_len);

	size_t b64_len = 0;
	char *b64 = base64_encode(block, block_len, &b64_len);
	free(block);
	if (!b64) {
		return false;
	}
	bool ok = add_comment(b, "METADATA_BLOCK_PICTURE", b64);
	free(b64);
	return ok;
}

static bool build_opus_tags(const ytmtags_t *t, buf_t *b) {
	static const char vendor[] = "sonix ytmtags";
	size_t vlen = sizeof(vendor) - 1;
	if (!buf_append(b, "OpusTags", 8) || !buf_u32le(b, (uint32_t)vlen) || !buf_append(b, vendor, vlen)) {
		return false;
	}
	size_t count_at = b->len;
	if (!buf_u32le(b, 0)) {
		return false;
	}
	uint32_t count = 0;
	char num[32];
	bool ok = add_comment(b, "TITLE", t->title) && add_comment(b, "ARTIST", t->artist) &&
			  add_comment(b, "ALBUM", t->album) && add_comment(b, "ALBUMARTIST", t->album_artist);
	count += (t->title && *t->title) + (t->artist && *t->artist) + (t->album && *t->album) +
			 (t->album_artist && *t->album_artist);
	if (ok) {
		snprintf(num, sizeof(num), "%d", t->track);
		ok = add_comment(b, "TRACKNUMBER", num);
		count++;
	}
	if (ok) {
		snprintf(num, sizeof(num), "%d", t->disc > 0 ? t->disc : 1);
		ok = add_comment(b, "DISCNUMBER", num);
		count++;
	}
	if (ok && t->year > 0) {
		snprintf(num, sizeof(num), "%d", t->year);
		ok = add_comment(b, "DATE", num);
		count++;
	}
	if (ok && t->ytm_id && *t->ytm_id) {
		ok = add_comment(b, "YTM_ID", t->ytm_id);
		count++;
	}
	if (ok && t->cover && t->cover_len > 0) {
		ok = add_picture_comment(b, t->cover, t->cover_len);
		if (ok) {
			count++;
		}
	}
	if (!ok) {
		return false;
	}
	put_le32(b->data + count_at, count);
	return true;
}

// ---------------------------------------------------------------------------
// Ogg Opus rewrite with libogg
// ---------------------------------------------------------------------------

typedef struct {
	FILE *f;
	ogg_sync_state oy;
	bool eof;
} ogg_reader_t;

// 1 = page read, 0 = clean end, -1 = damaged or truncated.
static int reader_page(ogg_reader_t *r, ogg_page *og) {
	for (;;) {
		int rc = ogg_sync_pageout(&r->oy, og);
		if (rc == 1) {
			return 1;
		}
		if (rc < 0) {
			return -1;
		}
		if (r->eof) {
			if (r->oy.fill != r->oy.returned) {
				return -1;
			}
			return 0;
		}
		char *buf = ogg_sync_buffer(&r->oy, 4096);
		if (!buf) {
			return -1;
		}
		size_t n = fread(buf, 1, 4096, r->f);
		if (n == 0) {
			if (ferror(r->f)) {
				return -1;
			}
			r->eof = true;
		}
		if (ogg_sync_wrote(&r->oy, (long)n) != 0) {
			return -1;
		}
	}
}

static bool stream_flush_pages(FILE *out, ogg_stream_state *os, uint32_t *next_seq) {
	ogg_page og;
	int r;
	while ((r = ogg_stream_flush(os, &og)) != 0) {
		if (r < 0) {
			return false;
		}
		if (fwrite(og.header, 1, (size_t)og.header_len, out) != (size_t)og.header_len ||
			fwrite(og.body, 1, (size_t)og.body_len, out) != (size_t)og.body_len) {
			return false;
		}
		*next_seq = (uint32_t)ogg_page_pageno(&og) + 1;
	}
	return true;
}

bool ytmtags_write_ogg(const char *path, const ytmtags_t *tags) {
	if (!path || !tags) {
		return false;
	}
	if (tags->cover && tags->cover_len > 0 && !image_mime(tags->cover, tags->cover_len)) {
		return false;
	}
	char tmp[PATH_BUF];
	if (!tmp_path(path, tmp, sizeof(tmp))) {
		return false;
	}
	FILE *in = fopen(path, "rb");
	FILE *out = tmp[0] ? fopen(tmp, "wb") : NULL;
	if (!in || !out) {
		if (in) {
			fclose(in);
		}
		if (out) {
			fclose(out);
			remove(tmp);
		}
		return false;
	}

	buf_t packet = {0};
	ogg_reader_t rd = {.f = in};
	ogg_stream_state old;
	ogg_stream_state nw;
	bool old_init = false, nw_init = false;
	bool ok = build_opus_tags(tags, &packet) && packet.len <= (size_t)LONG_MAX && ogg_sync_init(&rd.oy) == 0;
	ogg_page og;
	uint32_t serial = 0, next_seq = 0;

	int r = ok ? reader_page(&rd, &og) : -1;
	if (ok && r == 1) {
		if (!ogg_page_bos(&og) || ogg_page_version(&og) != 0) {
			ok = false;
		} else {
			serial = (uint32_t)ogg_page_serialno(&og);
			old_init = ogg_stream_init(&old, (int)serial) == 0;
			nw_init = ogg_stream_init(&nw, (int)serial) == 0;
			ok = old_init && nw_init;
		}
	} else if (ok) {
		ok = false;
	}

	ogg_packet op;
	if (ok && ogg_stream_pagein(&old, &og) != 0) {
		ok = false;
	}
	if (ok) {
		int pr = ogg_stream_packetout(&old, &op);
		if (pr != 1 || op.bytes < 8 || memcmp(op.packet, "OpusHead", 8) != 0) {
			ok = false;
		} else {
			op.b_o_s = 1;
			op.e_o_s = 0;
			op.granulepos = 0;
			op.packetno = 0;
			if (ogg_stream_packetin(&nw, &op) != 0) {
				ok = false;
			} else {
				ok = stream_flush_pages(out, &nw, &next_seq);
			}
		}
	}

	bool have_tags = false;
	while (ok && !have_tags) {
		r = reader_page(&rd, &og);
		if (r != 1 || (uint32_t)ogg_page_serialno(&og) != serial) {
			ok = false;
			break;
		}
		if (ogg_stream_pagein(&old, &og) != 0) {
			ok = false;
			break;
		}
		int pr = ogg_stream_packetout(&old, &op);
		if (pr == 0) {
			continue;
		}
		if (pr < 0 || op.bytes < 8 || memcmp(op.packet, "OpusTags", 8) != 0) {
			ok = false;
			break;
		}

		ogg_packet tp = {
			.packet = packet.data,
			.bytes = (long)packet.len,
			.b_o_s = 0,
			.e_o_s = 0,
			.granulepos = 0,
			.packetno = 1,
		};
		if (ogg_stream_packetin(&nw, &tp) != 0 || !stream_flush_pages(out, &nw, &next_seq)) {
			ok = false;
			break;
		}

		// The page that finished OpusTags may also carry the first audio
		// packets. Repage that remainder in the same stream so sequence
		// numbers and CRCs stay consistent.
		int nseg = og.header[26];
		uint8_t *lacing = og.header + 27;
		int consumed = -1;
		size_t offset = 0;
		for (int i = 0; i < nseg; i++) {
			offset += lacing[i];
			if (lacing[i] < 255) {
				consumed = i;
				break;
			}
		}
		if (consumed < 0) {
			ok = false;
			break;
		}
		if (consumed + 1 < nseg) {
			size_t pstart = offset, plen = 0;
			ogg_int64_t gran = ogg_page_granulepos(&og);
			long pno = 2;
			for (int i = consumed + 1; i < nseg; i++) {
				plen += lacing[i];
				if (lacing[i] < 255) {
					ogg_packet rp = {
						.packet = og.body + pstart,
						.bytes = (long)plen,
						.b_o_s = 0,
						.e_o_s = 0,
						.granulepos = (i == nseg - 1) ? gran : -1,
						.packetno = pno++,
					};
					if (ogg_stream_packetin(&nw, &rp) != 0) {
						ok = false;
						break;
					}
					pstart += plen;
					plen = 0;
				} else if (i == nseg - 1) {
					// A packet split across into the next page: not handled.
					ok = false;
					break;
				}
			}
			if (ok && !stream_flush_pages(out, &nw, &next_seq)) {
				ok = false;
			}
		}
		have_tags = ok;
	}

	// Remaining audio pages are copied raw but for the sequence number and CRC.
	while (ok) {
		r = reader_page(&rd, &og);
		if (r == 0) {
			break;
		}
		if (r < 0 || (uint32_t)ogg_page_serialno(&og) != serial || og.header_len < 27) {
			ok = false;
			break;
		}
		put_le32(og.header + 18, next_seq++);
		ogg_page_checksum_set(&og);
		if (fwrite(og.header, 1, (size_t)og.header_len, out) != (size_t)og.header_len ||
			fwrite(og.body, 1, (size_t)og.body_len, out) != (size_t)og.body_len) {
			ok = false;
			break;
		}
	}

	free(packet.data);
	if (nw_init) {
		ogg_stream_clear(&nw);
	}
	if (old_init) {
		ogg_stream_clear(&old);
	}
	ogg_sync_clear(&rd.oy);
	if (fclose(in) != 0) {
		ok = false;
	}
	if (fclose(out) != 0) {
		ok = false;
	}
	if (ok && rename(tmp, path) != 0) {
		ok = false;
	}
	if (!ok) {
		remove(tmp);
	}
	return ok;
}

// ---------------------------------------------------------------------------
// ID3v2.4
// ---------------------------------------------------------------------------

static void syncsafe4(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)((v >> 21) & 0x7F);
	p[1] = (uint8_t)((v >> 14) & 0x7F);
	p[2] = (uint8_t)((v >> 7) & 0x7F);
	p[3] = (uint8_t)(v & 0x7F);
}

static uint32_t syncsafe_read(const uint8_t *p) {
	return ((uint32_t)(p[0] & 0x7F) << 21) | ((uint32_t)(p[1] & 0x7F) << 14) | ((uint32_t)(p[2] & 0x7F) << 7) |
		   (uint32_t)(p[3] & 0x7F);
}

static bool id3_frame_header(FILE *out, const char id[4], size_t size) {
	if (size > 0x0FFFFFFF) {
		return false;
	}
	uint8_t h[10];
	memcpy(h, id, 4);
	syncsafe4(h + 4, (uint32_t)size);
	h[8] = 0;
	h[9] = 0;
	return fwrite(h, 1, sizeof(h), out) == sizeof(h);
}

static bool id3_text_frame(FILE *out, const char id[4], const char *value) {
	if (!value || !*value) {
		return true;
	}
	size_t len = strlen(value);
	if (!id3_frame_header(out, id, 1 + len)) {
		return false;
	}
	uint8_t enc = 0x03; // UTF-8
	return fputc(enc, out) != EOF && fwrite(value, 1, len, out) == len;
}

static bool id3_apic_frame(FILE *out, const uint8_t *cover, size_t cover_len) {
	const char *mime = image_mime(cover, cover_len);
	if (!mime) {
		return false;
	}
	size_t mlen = strlen(mime);
	size_t payload = 1 + mlen + 1 + 1 + 1 + cover_len;
	if (!id3_frame_header(out, "APIC", payload)) {
		return false;
	}
	uint8_t enc = 0x03, type = 0x03, zero = 0;
	return fputc(enc, out) != EOF && fwrite(mime, 1, mlen, out) == mlen && fputc(0, out) != EOF &&
		   fputc(type, out) != EOF && fputc(zero, out) != EOF &&
		   fwrite(cover, 1, cover_len, out) == cover_len;
}

static bool id3_txxx_frame(FILE *out, const char *desc, const char *value) {
	if (!value || !*value) {
		return true;
	}
	size_t dlen = strlen(desc), vlen = strlen(value);
	size_t payload = 1 + dlen + 1 + vlen;
	if (!id3_frame_header(out, "TXXX", payload)) {
		return false;
	}
	uint8_t enc = 0x03;
	return fputc(enc, out) != EOF && fwrite(desc, 1, dlen, out) == dlen && fputc(0, out) != EOF &&
		   fwrite(value, 1, vlen, out) == vlen;
}

static size_t text_frame_size(const char *value) {
	return (value && *value) ? 10 + 1 + strlen(value) : 0;
}

bool ytmtags_write_id3(const char *path, const ytmtags_t *tags) {
	if (!path || !tags) {
		return false;
	}
	if (tags->cover && tags->cover_len > 0 && !image_mime(tags->cover, tags->cover_len)) {
		return false;
	}

	char num[32], year[32], disc_buf[16];
	snprintf(num, sizeof(num), "%d", tags->track);
	snprintf(year, sizeof(year), "%d", tags->year);
	snprintf(disc_buf, sizeof(disc_buf), "%d", tags->disc > 0 ? tags->disc : 1);

	size_t total = 0;
	total += text_frame_size(tags->title);
	total += text_frame_size(tags->artist);
	total += text_frame_size(tags->album);
	total += text_frame_size(tags->album_artist);
	total += text_frame_size(num);
	total += text_frame_size(disc_buf);
	if (tags->year > 0) {
		total += text_frame_size(year);
	}
	if (tags->ytm_id && *tags->ytm_id) {
		total += 10 + 1 + strlen("YTM_ID") + 1 + strlen(tags->ytm_id);
	}
	if (tags->cover && tags->cover_len > 0) {
		size_t mlen = strlen(image_mime(tags->cover, tags->cover_len));
		total += 10 + 1 + mlen + 1 + 1 + 1 + tags->cover_len;
	}
	if (total > 0x0FFFFFFF) {
		return false;
	}

	char tmp[PATH_BUF];
	if (!tmp_path(path, tmp, sizeof(tmp))) {
		return false;
	}
	FILE *in = fopen(path, "rb");
	FILE *out = tmp[0] ? fopen(tmp, "wb") : NULL;
	if (!in || !out) {
		if (in) {
			fclose(in);
		}
		if (out) {
			fclose(out);
			remove(tmp);
		}
		return false;
	}

	uint8_t header[10];
	memcpy(header, "ID3", 3);
	header[3] = 4; // v2.4
	header[4] = 0;
	header[5] = 0;
	syncsafe4(header + 6, (uint32_t)total);
	bool ok = fwrite(header, 1, sizeof(header), out) == sizeof(header);
	ok = ok && id3_text_frame(out, "TIT2", tags->title);
	ok = ok && id3_text_frame(out, "TPE1", tags->artist);
	ok = ok && id3_text_frame(out, "TALB", tags->album);
	ok = ok && id3_text_frame(out, "TPE2", tags->album_artist);
	ok = ok && id3_text_frame(out, "TRCK", num);
	ok = ok && id3_text_frame(out, "TPOS", disc_buf);
	if (ok && tags->year > 0) {
		ok = id3_text_frame(out, "TDRC", year);
	}
	if (ok && tags->ytm_id && *tags->ytm_id) {
		ok = id3_txxx_frame(out, "YTM_ID", tags->ytm_id);
	}
	if (ok && tags->cover && tags->cover_len > 0) {
		ok = id3_apic_frame(out, tags->cover, tags->cover_len);
	}

	uint8_t *chunk = ok ? malloc(COPY_CHUNK) : NULL;
	if (ok && !chunk) {
		ok = false;
	}
	while (ok) {
		size_t n = fread(chunk, 1, COPY_CHUNK, in);
		if (n && fwrite(chunk, 1, n, out) != n) {
			ok = false;
		}
		if (n < COPY_CHUNK) {
			if (ferror(in)) {
				ok = false;
			}
			break;
		}
	}
	free(chunk);
	if (fclose(in) != 0) {
		ok = false;
	}
	if (fclose(out) != 0) {
		ok = false;
	}
	if (ok && rename(tmp, path) != 0) {
		ok = false;
	}
	if (!ok) {
		remove(tmp);
	}
	return ok;
}

// ---------------------------------------------------------------------------
// reading YTM_ID back
// ---------------------------------------------------------------------------

typedef struct {
	char *out;
	size_t size;
	bool found;
} id_ctx_t;

static bool ogg_id_comment(void *user, const char *comment, size_t len) {
	id_ctx_t *ctx = user;
	const char prefix[] = "YTM_ID=";
	size_t plen = sizeof(prefix) - 1;
	if (len > plen && strncasecmp(comment, prefix, plen) == 0) {
		size_t n = len - plen;
		if (n >= ctx->size) {
			n = ctx->size - 1;
		}
		memcpy(ctx->out, comment + plen, n);
		ctx->out[n] = '\0';
		ctx->found = ctx->out[0] != '\0';
		return false;
	}
	return true;
}

static bool id3_read_id(FILE *f, char *out, size_t size) {
	fseeko(f, 0, SEEK_SET);
	uint8_t header[10];
	if (fread(header, 1, sizeof(header), f) != sizeof(header) || memcmp(header, "ID3", 3) != 0) {
		return false;
	}
	int major = header[3];
	if (major < 2 || major > 4) {
		return false;
	}
	uint32_t tag_size = syncsafe_read(header + 6);
	off_t pos = (off_t)sizeof(header);
	off_t end = pos + (off_t)tag_size;
	bool v24 = major == 4;
	bool v22 = major == 2;
	int hsize = v22 ? 6 : 10;
	while (pos + hsize <= end) {
		if (fseeko(f, pos, SEEK_SET) != 0) {
			return false;
		}
		uint8_t fh[10];
		if (fread(fh, 1, (size_t)hsize, f) != (size_t)hsize || fh[0] == 0) {
			return false;
		}
		uint32_t fsize;
		char id[5] = {0};
		if (v22) {
			memcpy(id, fh, 3);
			fsize = ((uint32_t)fh[3] << 16) | ((uint32_t)fh[4] << 8) | fh[5];
		} else {
			memcpy(id, fh, 4);
			fsize = v24 ? syncsafe_read(fh + 4)
						: ((uint32_t)fh[4] << 24) | ((uint32_t)fh[5] << 16) | ((uint32_t)fh[6] << 8) | fh[7];
		}
		off_t data = pos + hsize;
		if (data + (off_t)fsize > end) {
			return false;
		}
		if (strcmp(id, "TXXX") == 0 && fsize > 0 && fsize < 1024) {
			uint8_t buf[1024];
			if (fseeko(f, data, SEEK_SET) == 0 && fread(buf, 1, fsize, f) == fsize) {
				uint8_t enc = buf[0];
				size_t at = 1;
				size_t desc_end = at;
				if (enc == 0x01 || enc == 0x02) {
					while (desc_end + 1 < fsize && !(buf[desc_end] == 0 && buf[desc_end + 1] == 0)) {
						desc_end += 2;
					}
					at = desc_end + 2;
				} else {
					while (desc_end < fsize && buf[desc_end] != 0) {
						desc_end++;
					}
					at = desc_end + 1;
				}
				size_t dlen = desc_end - 1;
				if (dlen == strlen("YTM_ID") && strncasecmp((char *)buf + 1, "YTM_ID", dlen) == 0 && at < fsize) {
					size_t n = fsize - at;
					if (n >= size) {
						n = size - 1;
					}
					memcpy(out, buf + at, n);
					out[n] = '\0';
					return out[0] != '\0';
				}
			}
		}
		pos = data + (off_t)fsize;
	}
	return false;
}

bool ytmtags_read_id(const char *path, char *out, size_t size) {
	if (!path || !out || size == 0) {
		return false;
	}
	out[0] = '\0';
	FILE *f = fopen(path, "rb");
	if (!f) {
		return false;
	}
	uint8_t magic[4];
	size_t got = fread(magic, 1, sizeof(magic), f);
	bool ok = false;
	if (got == 4 && memcmp(magic, "OggS", 4) == 0) {
		fclose(f);
		id_ctx_t ctx = {.out = out, .size = size, .found = false};
		oggtags_walk(path, 256, ogg_id_comment, NULL, &ctx);
		return ctx.found;
	}
	if (got >= 3 && memcmp(magic, "ID3", 3) == 0) {
		ok = id3_read_id(f, out, size);
	}
	fclose(f);
	return ok;
}
