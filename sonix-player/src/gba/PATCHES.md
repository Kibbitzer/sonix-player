# gpSP import — provenance, audit and local additions

Upstream: <https://github.com/libretro/gpsp> at commit
`6d362f608b1ea758062c8a0720f921946229ecf6` ("dynarecs: transfer the user
registers in LDM/STM ^"). Vendored under `core/`; `core/LICENSE` is the
upstream `COPYING` file, verbatim.

Vendored files were unmodified until the HLE BIOS work: the minimal
patches that work needs are listed under "Vendored patches" below.
Everything else project-authored lives outside `core/`.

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
  boots the game directly (`selected_boot_mode = boot_game`). BIOS SWIs
  are handled by the project-authored clean-room HLE in `core/bios_hle.c`
  (from the public GBATEK spec, no Nintendo code/data); an optional
  user-supplied BIOS (`bios_path`, or `gba_bios.bin` beside the ROM)
  loads via `load_bios()` and restores the classic 0x08 path.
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
- `core/bios_hle.c` / `core/bios_hle.h` — project-authored HLE BIOS
  (inside `core/` for linkage, not upstream code): SoftReset,
  RegisterRamReset, Halt/Sleep, IntrWait/VBlankIntrWait, Div/DivArm,
  Sqrt, ArcTan/ArcTan2, CpuSet/CpuFastSet, GetBiosChecksum,
  BgAffineSet/ObjAffineSet, BitUnPack, LZ77UnCompWram/Vram,
  HuffUnComp, RLUnCompWram/Vram, Diff8/16bitUnFilterWram/Vram,
  SoundBias; unknown SWIs (incl. the 0x1B-0x27 sound-driver calls)
  return safely and log once. The IRQ vector at 0x18 is a small
  hand-assembled trampoline (push regs, load the handler from
  0x03007FFC, `bx` it with r0 = IE&IF, return via `subs pc, lr, #4`);
  `bios_hle_irq_raised()` ORs IE&IF into the BIOS flags word at
  0x03007FF8 at raise time. VRAM decompressor variants emit buffered
  16-bit stores (byte stores would duplicate across the halfword).

## Vendored patches (minimal, HLE BIOS)

- `core/common.h` — include `bios_hle.h`.
- `core/cpu.cc` — interpreter ARM/Thumb SWI calls `bios_hle_swi()`
  when HLE is active (after the ARM condition guard; flags preserved,
  SoftReset goes to `arm_loop`); IRQ flag update in
  `check_for_interrupts`/`check_and_raise_interrupts`; halt wake on
  (IE&IF) regardless of IME/CPSR-I while halted; Thumb `POP {pc}`
  interworking to ARM when the loaded PC is even (was: Thumb decode
  continued at the ARM address).
- `core/cpu_threaded.c` — SWI is not a block exit when HLE is active
  (Div/DivArm keep their inline macros); other SWIs emit
  `arm_swi_hle`/`thumb_swi_hle` with the SWI immediate.
- `core/mips/mips_emit.h` — `arm_swi_hle`/`thumb_swi_hle` macros and
  the `execute_swi_hle` declaration.
- `core/mips/mips_stub.S` — `execute_swi_hle` stub (return PC + SWI
  number in, `collapse_flags` + `save_registers`, C call, RAM-flush
  on writes, halt via `cpu_sleep_loop`, resume via `lookup_pc`;
  never the supervisor/LRsvc path) and fnptr entry 12.
- `core/serial.c` — NORMAL-mode transfers with no peer handler (e.g.
  the RFU-init poll under `SERIAL_MODE_SERIAL_POKE` on a padded
  Pokemon ROM) now schedule the completion IRQ instead of never
  firing it.

## Known limits

- HLE BIOS: cycle costs are approximate (dynarec subtracts an estimate
  from `REG_SAVE4`); Sleep is a Stop-mode approximation; BgAffineSet /
  ObjAffineSet / BitUnPack / HuffUnComp follow GBATEK but are
  best-effort on structured-field layouts; the dynarec Div macros keep
  MIPS divide-by-zero semantics while the interpreter HLE returns
  -1/dividend; dynarec HLE paths are **VERIFICAR** on device (no MIPS
  toolchain here: `mips_stub.S` is clang-assembled for MIPS32r2 and
  `cpu_threaded.c` syntax-checked, neither was run).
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
