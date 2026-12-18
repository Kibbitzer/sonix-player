/* Minimal local stand-in for libretro-common's streams/file_stream.h
 * (project-authored, not vendored). gba_memory.c uses only the read-side
 * functions below to open the ROM and BIOS files; src/gba/gpsp_glue.cpp
 * implements them over stdio. See src/gba/PATCHES.md.
 */
#ifndef GBA_LOCAL_FILE_STREAM_H
#define GBA_LOCAL_FILE_STREAM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RFILE RFILE;

#define RETRO_VFS_FILE_ACCESS_READ 0
#define RETRO_VFS_FILE_ACCESS_HINT_NONE 0

RFILE *filestream_open(const char *path, unsigned mode, unsigned hints);
int64_t filestream_get_size(RFILE *stream);
int64_t filestream_seek(RFILE *stream, int64_t offset, int seek_position);
int64_t filestream_read(RFILE *stream, void *data, int64_t len);
int filestream_close(RFILE *stream);

#ifdef __cplusplus
}
#endif

#endif /* GBA_LOCAL_FILE_STREAM_H */
