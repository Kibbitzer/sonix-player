# gpSP import — provenance, audit and local additions

Upstream: <https://github.com/libretro/gpsp> at commit
`6d362f608b1ea758062c8a0720f921946229ecf6` ("dynarecs: transfer the user
registers in LDM/STM ^"). Vendored under `core/`; `core/LICENSE` is the
upstream `COPYING` file, verbatim.

No vendored file is modified. Everything project-authored lives outside
`core/` and is listed at the bottom.

## Licence audit (per file)

Headers granting GPL-2.0-or-later ("version 2 of the License, or (at your
option) any later version", e.g. `common.h:5-8`, `main.h:5-8`,
`mips/mips_emit.h`): `main.c`, `gba_memory.c`, `savestate.c`, `input.c`,
`sound.c`, `cheats.c`, `serial.c`, `gbp.c`, `rfu.c`, `serial_proto.c`,
`cpu_threaded.c`, `cpu.cc`, `video.cc`, `common.h`, `main.h`, `cpu.h`,
`video.h`, `sound.h`, `gba_memory.h`, `input.h`, `cheats.h`, `savestate.h`,
`serial.h`, `mips/mips_emit.h`, `mips/mips_codegen.h`, `mips/mips_stub.S`.

That grant (GPL-2.0-or-later) combines with the player's GPL-3.0. The repo
`COPYING` is the GPL-2.0 text; GitHub detects SPDX `GPL-2.0`.

Vendored without a licence header, covered by the repository `COPYING`:
`memmap.c`, `memmap.h`, `gba_cc_lut.c`, `gba_cc_lut.h`, `gba_over.h`,
`cpu_instrument.h`. `retro_inline.h` carries its own permissive (MIT-style)
RetroArch-team statement in its header.

## Excluded (not vendored)

- `libretro/` — the libretro frontend (RetroArch glue, options, menu) and
  libretro-common. The core's references to it are met by `local/` shims and
  `gpsp_glue.cpp` instead.
- `gpsp_config.h` — no licence header upstream. Replaced by the
  project-authored `gpsp_config.h` at this directory's root (numeric defines
  only; the root location also satisfies `mips_stub.S`'s
  `#include "../gpsp_config.h"` via `-Isrc/gba/core`).
- `bios_data.S`, `bios/` — embedded BIOS blob, no licence header. The core
  boots the game directly (`selected_boot_mode = boot_game`) and emulates
  BIOS SWIs (HLE); an optional user-supplied BIOS loads via `load_bios()`.
- `x86/`, `arm/` dynarecs, `3ds/`, `jni/`, `tests/`, `tools/`, upstream
  `Makefile*` — other arches/frontends; only `mips/` (MIPS32r2 LE o32
  dynarec) is kept.

## Local additions (project-authored, outside `core/`)

- `local/libretro.h` — minimal types/constants the core headers use:
  `retro_game_info`, joypad ids/`RETRO_DEVICE_ID_JOYPAD_MASK`,
  `retro_input_state_t`, `retro_calendar_time{,_interface}`,
  `RETRO_NETPACKET_BROADCAST`.
- `local/streams/file_stream.h` — `RFILE` + `filestream_*` declarations
  (read side only).
- `gpsp_config.h` (this directory) — numeric configuration the core references
  (ROM buffer cap, translation-cache sizes, branch-hash size, RFU/serial
  player caps). No upstream text copied.
- `gpsp_glue.cpp` — the globals/helpers the excluded frontend defined,
  with its defaults: `skip_next_frame`, `dynarec_enable`,
  `selected_boot_mode`, `sprite_limit`, `idle_loop_target_pc`,
  `translation_gate_*`, `netplay_*`; no-op `set_fastforward_override` and
  `netpacket_send`/`netpacket_poll_receive` (packets dropped, no link
  play); stdio implementation of `filestream_*`.
- `gbacore.cpp` facade integration and Makefile core rules — see the
  Makefile `GBA_CORE_*` lists; the host builds the interpreter, the target
  adds the MIPS dynarec.

## Known limits

- `gba_core_load_rom_data()` returns false: upstream `load_gamepak_raw`
  reads from a file only; a borrowed-buffer load needs a vendored patch.
- Dynarec cache mapping, `cacheflush` and W^X on the target kernel;
  RSS and fps on R1: pending device verification (see README.md).
- Target-only risks not exercised here (no toolchain, no device):
  the RWX dynarec-cache `mmap` (`core/memmap.c`) and the
  `__builtin___clear_cache` sync (`core/cpu_threaded.c`, `MIPS_ARCH`)
  on kernel 4.4 — **VERIFICAR** on R1, no fix guessed (see README.md G4).
- `GBA_CORE=0` (Makefile, default 1) excludes the gpSP objects and
  stubs `src/system/gba/gba.c`; the `src/gui/gba/` pages still compile
  (they use only `GBA_KEY_*` constants) but have no More tile.
  GB/GBC is unaffected.
