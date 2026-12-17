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

/* Dynarec translation cache, on the device in RAM shared with the whole
 * player (64 MB total). Upstream's default (10 MB ROM + 512 KB RAM)
 * exceeds the 4-8 MB budget in PLAN.md, so the default here is 6 MB +
 * 512 KB; SMALL_TRANSLATION_CACHE keeps upstream's small variant.
 * Sizes stay overridable from the compiler command line (-D...=bytes).
 * VERIFICAR on the R1: hit rate and pacing at this size, and the
 * interpreter fallback if the mmap fails (gbacore.cpp logs it). */
#if defined(SMALL_TRANSLATION_CACHE)
#ifndef ROM_TRANSLATION_CACHE_SIZE
#define ROM_TRANSLATION_CACHE_SIZE (1024 * 1024 * 2)
#endif
#ifndef RAM_TRANSLATION_CACHE_SIZE
#define RAM_TRANSLATION_CACHE_SIZE (1024 * 384)
#endif
#else
#ifndef ROM_TRANSLATION_CACHE_SIZE
#define ROM_TRANSLATION_CACHE_SIZE (1024 * 1024 * 6)
#endif
#ifndef RAM_TRANSLATION_CACHE_SIZE
#define RAM_TRANSLATION_CACHE_SIZE (1024 * 512)
#endif
#endif

#define TRANSLATION_CACHE_LIMIT_THRESHOLD (1024 * 2)

#define ROM_BRANCH_HASH_BITS 16
#define ROM_BRANCH_HASH_SIZE (1 << ROM_BRANCH_HASH_BITS)

#define MAX_RFU_NETPLAYERS 32
#define MAX_SERMULT_NETPLAYERS 4

#endif /* GPSP_CONFIG_H */
