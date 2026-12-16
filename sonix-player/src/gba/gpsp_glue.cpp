// Local glue for the vendored gpSP core (project-authored, not vendored).
//
// The upstream libretro frontend (libretro/libretro.c, excluded) defines a
// handful of globals and helpers the core objects still reference, plus the
// libretro-common filestream_* file API used to read ROM/BIOS files. This
// file supplies exactly those, with the frontend's defaults: boot the game
// (no BIOS file required, HLE BIOS), no frameskip, no netplay, no
// fast-forward override. Multiplayer packets are dropped: the player has no
// link play. See PATCHES.md.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

// Core headers declare C symbols; include them the way cpu.cc/video.cc do.
extern "C" {
#include "core/common.h"
#include "streams/file_stream.h"

void set_fastforward_override(bool fastforward);
void netpacket_send(uint16_t client_id, const void *buf, size_t len);
void netpacket_poll_receive(void);
}

// Globals the core links against (defaults mirror upstream libretro.c).
u32 skip_next_frame = 0;
int dynarec_enable = 0;
boot_mode selected_boot_mode = boot_game;
int sprite_limit = 1;
u32 idle_loop_target_pc = 0xFFFFFFFF;
u32 translation_gate_target_pc[MAX_TRANSLATION_GATES];
u32 translation_gate_targets = 0;
u32 netplay_num_clients = 0;
u32 netplay_client_id = 0;

void set_fastforward_override(bool fastforward) {
	(void)fastforward;
}

void netpacket_send(uint16_t client_id, const void *buf, size_t len) {
	(void)client_id;
	(void)buf;
	(void)len;
}

void netpacket_poll_receive(void) {
}

// filestream_* over stdio: read-only, which is all gba_memory.c asks for.

struct RFILE {
	FILE *fp;
};

RFILE *filestream_open(const char *path, unsigned mode, unsigned hints) {
	(void)mode;
	(void)hints;
	if (!path) {
		return NULL;
	}
	FILE *fp = fopen(path, "rb");
	if (!fp) {
		return NULL;
	}
	RFILE *stream = (RFILE *)malloc(sizeof(RFILE));
	if (!stream) {
		fclose(fp);
		return NULL;
	}
	stream->fp = fp;
	return stream;
}

int64_t filestream_get_size(RFILE *stream) {
	if (!stream || !stream->fp) {
		return -1;
	}
	long pos = ftell(stream->fp);
	if (pos < 0 || fseek(stream->fp, 0, SEEK_END) != 0) {
		return -1;
	}
	long size = ftell(stream->fp);
	if (size >= 0) {
		fseek(stream->fp, pos, SEEK_SET);
	}
	return (int64_t)size;
}

int64_t filestream_seek(RFILE *stream, int64_t offset, int seek_position) {
	if (!stream || !stream->fp) {
		return -1;
	}
	if (fseek(stream->fp, (long)offset, seek_position) != 0) {
		return -1;
	}
	return (int64_t)ftell(stream->fp);
}

int64_t filestream_read(RFILE *stream, void *data, int64_t len) {
	if (!stream || !stream->fp || !data || len < 0) {
		return -1;
	}
	return (int64_t)fread(data, 1, (size_t)len, stream->fp);
}

int filestream_close(RFILE *stream) {
	if (!stream) {
		return -1;
	}
	int ret = stream->fp ? fclose(stream->fp) : -1;
	free(stream);
	return ret;
}
