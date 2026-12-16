/* Local replacement for upstream gpsp_config.h (project-authored, not vendored).
 *
 * The upstream file at libretro/gpsp@6d362f6 carries no licence header, so it
 * is excluded from src/gba/core/ (see src/gba/PATCHES.md). Only the numeric
 * configuration the core actually references is reproduced here: ROM buffer
 * cap, dynarec cache sizes, branch-hash size and the RFU/serial player caps.
 * No name/version strings: nothing in the core references them.
 */
#ifndef GPSP_CONFIG_H
#define GPSP_CONFIG_H

/* Maximum ROM buffer size in megabytes (upstream default). */
#ifndef ROM_BUFFER_SIZE
#define ROM_BUFFER_SIZE 32
#endif

#if defined(SMALL_TRANSLATION_CACHE)
#define ROM_TRANSLATION_CACHE_SIZE (1024 * 1024 * 2)
#define RAM_TRANSLATION_CACHE_SIZE (1024 * 384)
#else
#define ROM_TRANSLATION_CACHE_SIZE (1024 * 1024 * 10)
#define RAM_TRANSLATION_CACHE_SIZE (1024 * 512)
#endif

#define TRANSLATION_CACHE_LIMIT_THRESHOLD (1024 * 2)

#define ROM_BRANCH_HASH_BITS 16
#define ROM_BRANCH_HASH_SIZE (1 << ROM_BRANCH_HASH_BITS)

#define MAX_RFU_NETPLAYERS 32
#define MAX_SERMULT_NETPLAYERS 4

#endif /* GPSP_CONFIG_H */
