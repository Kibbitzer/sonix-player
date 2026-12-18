# GBA core

Game Boy Advance core (gpSP, vendored under `core/`) and its C facade
(`gbacore.h`/`gbacore.cpp`). `src/gb/` is Gearboy and is not touched by this
directory.

## Goal and provenance

The core is **gpSP**, the libretro fork maintained by notaz and davidgfnet,
pinned at:

- Upstream: <https://github.com/libretro/gpsp>
- Commit: `6d362f608b1ea758062c8a0720f921946229ecf6`
- Licence: GPL-2.0-or-later — file headers (`common.h:5-8`, `main.h:5-8`,
  `mips/mips_emit.h`) grant "version 2 of the License, or (at your option)
  any later version"; the repository `COPYING` (in `core/LICENSE`, verbatim)
  is the GPL-2.0 text and GitHub detects the repo as SPDX `GPL-2.0`. That
  grant combines with the player's GPL-3.0.
- Per-file audit, exclusions and local additions: [PATCHES.md](PATCHES.md).
- Why: it has a dynamic recompiler for MIPS32, little-endian, and runs on MIPS
  handhelds. The target X1600 is MIPS32r2 little-endian (o32); a pure
  interpreter is not expected to hold 59.73 fps with the player running.
- Scope to import later: CPU (ARM7TDMI/Thumb), PPU, APU, memory, DMA/timers and
  the MIPS dynarec. Do **not** import the libretro frontend, RetroArch glue,
  menu or input mapping.
- No ROMs, no BIOS images, no saves in this repository. BIOS uses HLE; an
  optional user-supplied BIOS file is never committed.

Layout as imported:

| path | what | licence |
|---|---|---|
| `core/` | gpSP core sources, verbatim, isolated from `src/gb/` | GPL-2.0-or-later (see PATCHES.md audit) |
| `core/LICENSE` | upstream `COPYING` (GPL-2.0 text), verbatim | GPL-2.0 |
| `local/`, `gpsp_config.h` | project-authored shims: minimal libretro types, stdio filestream decls, numeric `gpsp_config.h` replacement | as the rest of the project |
| `gpsp_glue.cpp` | project-authored globals/stubs the core links against (see PATCHES.md) | as the rest of the project |
| `gbacore.h` / `gbacore.cpp` | C facade seen by `src/system/gba/` | as the rest of the project |

The core stays isolated with its own licence file and must not be mixed with
`src/gb/` (symbol collisions and bit-exact GB/GBC behaviour).

## Import state (G0)

1. Licence resolved: GPL-2.0-or-later headers + `COPYING` at the pinned
   commit (above); compatible with the player's GPL-3.0.
2. Only core sources copied into `core/`, unmodified. No vendored file carries
   a local patch; local additions are listed in `PATCHES.md`.
3. Excluded: libretro frontend (`libretro/` incl. libretro-common), upstream
   `gpsp_config.h` (no licence header; replaced by local `gpsp_config.h`),
   `bios_data.S` + `bios/` (BIOS blob; the core boots the game directly and
   HLE-handles SWIs), and the x86/ARM/ARM64 dynarecs (only `mips/` is kept).
4. Build: separate core source lists in the Makefile. Host: interpreter at
   `-O3`. Target: `-O3 -march=mips32r2 -fno-exceptions -fno-rtti` via
   `build_target/gba/%`, plus the MIPS dynarec (`cpu_threaded.c`,
   `mips/mips_stub.S`, `-DMIPS_ARCH -DHAVE_DYNAREC -DMMAP_JIT_CACHE`).
5. The facade in `gbacore.cpp` drives the real core (init, ROM load, one
   frame, audio drain at 32768 Hz, save-states); `src/system/gba/` remains
   its only caller.
6. Still pending: `make target` on the Rockbox toolchain (**VERIFICAR**),
   W^X/`cacheflush` and dynarec behaviour on device, and RSS/frame time on
   R1 (>=55-60 fps is a device measurement, not yet taken).

G3 (robustness/perf) state:

- Dynarec cache default is 6 MB ROM + 512 KB RAM (in the plan's 4-8 MB
  budget), overridable at compile time; see `gpsp_config.h`. A failed
  cache mmap logs `gba: dynarec cache does not map; interpreter fallback`
  instead of silently running the interpreter.
- The facade gates ROMs on the header (Nintendo logo + fixed 0x96) and
  the 256 B..32 MB size before the core sees them, and streams a CRC32
  of the file at load. Battery saves stay raw `<rom>.sav` bytes sized by
  the detected SRAM/Flash/EEPROM type; the single save-state slot
  carries that CRC up front and is refused for a different cartridge.
  Both writes go through `<path>.tmp` + rename.
- The runtime renders each frame straight into its double buffer (no
  framebuffer copy on the emulation thread); the 2x upscale stays on
  the UI thread. Host interpreter timing on a synthetic idle-loop ROM
  was unchanged within noise (0.117 ms/frame before and after); real
  game fps and RSS on MIPS/R1 are **VERIFICAR** device measurements.
- The play page auto-pauses (single owner, resumes only its own pause)
  while the control centre, power menu or a modal covers the game.
- The ROM buffers are still pre-allocated up to 32 MB at init
  (`init_gamepak_buffer`): untouched pages cost no RSS on the host, but
  peak RSS with 16/32 MB ROMs on the 64 MB R1 is **VERIFICAR**.
- RTC: the core exposes it (`rtc_frame_update` runs every frame) but
  the facade never sets a calendar, so games see the core's
  deterministic host-time base. Games that use RTC: **VERIFICAR**.
- BIOS: project-authored clean-room HLE (`core/bios_hle.c`, GBATEK
  spec) covers the SWI set games boot with (SoftReset,
  RegisterRamReset, Halt/Sleep, IntrWait/VBlankIntrWait, Div/DivArm,
  Sqrt/ArcTan/ArcTan2, CpuSet/CpuFastSet, affine set, BitUnPack,
  LZ77/Huff/RL/Diff decompressors, SoundBias), the IRQ vector
  trampoline at 0x18 and the 0x03007FF8 flags word, on both the
  interpreter and the MIPS dynarec. Verified on the host with a
  synthetic SWI ROM (ARM+Thumb, conditional SWI, all decompressors)
  and a Pokemon ROM reaching its title screen; an optional user BIOS
  (path or `gba_bios.bin` beside the ROM) keeps the classic path.
  Remaining **VERIFICAR**: dynarec HLE on device, affine/BitUnPack/
  Huff edge layouts.
- `make target` was not run in this worktree: `rockbox-toolchain/` is
  absent (`ls: cannot access 'rockbox-toolchain/bin/mipsel*'`) and the
  dry run (`make -n target`) first bootstraps it via
  `./rockboxdev/rockboxdev.sh`. No cross-build or `check-abi` evidence.

G4 (device/packaging) state, host-verified only:

- Cross build not run: the toolchain is absent in this worktree and at
  the usual host paths. Verbatim:
  `ls: cannot access 'rockbox-toolchain/bin/mipsel-rockbox-linux-gnu-gcc': No such file or directory`;
  no `mipsel-rockbox-linux-gnu-{gcc,g++,readelf,strip}` on PATH;
  `make -n target` bootstraps via `./rockboxdev/rockboxdev.sh` (see the
  `$(CROSS_CC)` rule in the Makefile), which downloads/builds the whole
  toolchain — deliberately not run. Once it exists: `make target`
  (already `-march=mips32r2` with
  `-DMIPS_ARCH -DHAVE_DYNAREC -DMMAP_JIT_CACHE` for the gpSP core), then
  `make check-abi`. `check-abi` no longer passes silently when the
  binary exists but `readelf` does not — it fails; with no binary at all
  it still skips. Device glibc remains 2.22.
- Dynarec cache sync for the target build exists
  (`__builtin___clear_cache` under `MIPS_ARCH` in `core/cpu_threaded.c`),
  and the dynarec cache is an RWX `mmap` (`core/memmap.c`): whether
  kernel 4.4 accepts that mapping (W^X) and keeps the icache coherent
  on the X1600 is **VERIFICAR** on device. No fix is guessed without a
  target build.
- Packer not run: `../../../sonix-packer/sonix_firmware_packer.sh` needs,
  beside itself, the MIPS `sonix_player` (and optionally `sonix_launch`),
  a stock `r1_original.upt`/`r3proii_original.upt`, `kernel/xImage-*`
  (present) and `assets/{R1,R3PII}` (present, both trees carry the
  `gba*` strings in all 14 languages), plus host tools `7z unsquashfs
  mksquashfs` and an ISO writer. In this worktree the `.upt` inputs and
  both binaries are absent and `unsquashfs`/`mksquashfs` are missing on
  the host, so the script stops at its own presence checks. Manual
  steps once `make target` succeeds: copy `sonix_player` and
  `sonix_launch` into `sonix-packer/`, place the stock `.upt` there,
  install `squashfs-tools`, run `./sonix_firmware_packer.sh`, and flash
  the resulting `r1.upt` (its rootfs must fit the script's
  `ROOTFS_MAX`). GBA needs no extra files in the image beyond the
  language strings already in both asset trees; ROMs live in
  `Games/GBA` on the card. ROMs and BIOS images never enter the repo
  or the image.
- Fallback: `GBA_CORE` in the Makefile, default 1, following `GB_CORE`.
  `make host GBA_CORE=0` builds with the stub runtime in
  `src/system/gba/gba.c`, no gpSP objects linked and no More tile,
  while GB/GBC (`GB_CORE=1`) is untouched — host ON and OFF both build
  and smoke clean. Removing the feature outright is deleting
  `src/gba/`, `src/system/gba/`, `src/gui/gba/` and the tile.
- Still needs a physical R1: 30 min of play (fps and RSS with 16/32 MB
  ROMs, audio underruns at 32768 to 44100 Hz, battery/thermal), touch
  with up to 5 fingers (the R1 contact count itself **VERIFICAR**),
  RTC-using games, and BIOS-HLE-dependent games on the dynarec
  (host interpreter verified; see PATCHES.md known limits).

## Pending TODOs / VERIFICAR

- gpSP dynarec on MIPS32r2 little-endian o32 with GCC 9 / Rockbox toolchain:
  **VERIFICAR** generated instructions, reserved registers, PSP-specific code.
- W^X and executable memory on kernel 4.4: `mmap(PROT_READ|PROT_WRITE|PROT_EXEC)`
  or `mprotect`, plus MIPS instruction cache flush (`cacheflush` syscall or
  `__builtin___clear_cache`): **VERIFICAR** on device.
- Dynarec cache size: default 6 MB + 512 KB (`gpsp_config.h`, in the
  plan's 4-8 MB budget); hit rate, invalidation and peak RSS with
  16/32 MB ROMs: **VERIFICAR** on R1.
- Framebuffer: **RGB565, no conversion anywhere.** Evidence: built with
  `-DFRONTEND_SUPPORTS_RGB565` (Makefile), `USE_XBGR1555_FORMAT` is not
  defined so `convert_palette()` (`core/common.h:108-110`) expands each
  15-bit colour to RGB565, and the blend masks (`core/video.cc:1734-1736`)
  are the RGB565 fields. The GBA PPU's native 240x160 RGB555 never leaves
  the core. `src/system/gba/` copies the frame into its double buffer and
  upscales 2x to 480x320 only.
- Audio: native 32768 Hz stereo, resampled statefully to the DAC's
  44100 Hz in `src/system/gba/gba.c` and paced with blocking PCM
  (~46 ms) as Gearboy does.
- Saves: SRAM/Flash/EEPROM battery via `gamepak_backup` sized by detected
  type (`gba_core_load/save_battery` in `gbacore.h`), one save-state slot
  bound to the ROM CRC32 and refused for other cartridges; RTC is wired
  internally with the deterministic time base (no calendar is ever set)
  and BIOS HLE coverage is host-verified — both **VERIFICAR** on device
  with test games that use them.
