# GBA core

Placeholder for the Game Boy Advance core and its C facade. No upstream
emulator code sits here yet. `src/gb/` is Gearboy and is not touched by this
directory.

## Goal and provenance

The planned core is **gpSP**, the libretro fork maintained by notaz and
davidgfnet:

- Upstream: <https://github.com/libretro/gpsp> (verify the exact repository and
  commit when importing)
- Why: it has a dynamic recompiler for MIPS32, little-endian, and runs on MIPS
  handhelds. The target X1600 is MIPS32r2 little-endian (o32); a pure
  interpreter is not expected to hold 59.73 fps with the player running.
- Scope to import later: CPU (ARM7TDMI/Thumb), PPU, APU, memory, DMA/timers and
  the MIPS dynarec. Do **not** import the libretro frontend, RetroArch glue,
  menu or input mapping.
- No ROMs, no BIOS images, no saves in this repository. BIOS uses HLE; an
  optional user-supplied BIOS file is never committed.

The table below is the intended layout. Nothing under `core/` exists yet.

| path | what | licence |
|---|---|---|
| `core/` | gpSP sources, kept isolated from `src/gb/` | **VERIFICAR** (see below) |
| `core/LICENSE` | upstream licence text, verbatim | **VERIFICAR** |
| `gbacore.h` / `gbacore.cpp` | C facade seen by `src/system/gba/` | as the rest of the project |

## Licence warning — VERIFICAR before vendoring

gpSP is GPL, but the exact grant must be checked in the headers of the chosen
fork and commit:

- GPL-2.0-only is **incompatible** with the player's GPL-3.0 licence.
- GPL-2.0-or-later or GPL-3.0-or-later can be combined with GPL-3.0.

Do not copy any upstream source here until the licence is verified and the
compatible path is recorded in this file and in `core/LICENSE`. The core must
stay isolated with its own licence file and must not be mixed with `src/gb/`
(symbol collisions and bit-exact GB/GBC behaviour).

## Import steps (later, G0)

1. Resolve the licence **VERIFICAR** above; record upstream URL and commit hash
   in this README.
2. Copy only the core sources into `src/gba/core/` unmodified; record any local
   patch in `PATCHES.md`, not by editing vendored files silently.
3. Exclude libretro frontend, video/audio drivers and menu code.
4. Add a separate C++ source list/rule or extend the existing `%.opp` rule for
   `src/gba/core/` with `-O3 -march=mips32r2 -fno-exceptions -fno-rtti`, then
   add `build_target/gba/%` to the target hot-object patterns.
5. Wire the real core behind the facade in `gbacore.cpp`; keep `src/system/gba/`
   as the only caller of `gbacore.h`.
6. Confirm `make host` and `make target`; measure RSS and frame time on R1.

## Pending TODOs / VERIFICAR

- gpSP dynarec on MIPS32r2 little-endian o32 with GCC 9 / Rockbox toolchain:
  **VERIFICAR** generated instructions, reserved registers, PSP-specific code.
- W^X and executable memory on kernel 4.4: `mmap(PROT_READ|PROT_WRITE|PROT_EXEC)`
  or `mprotect`, plus MIPS instruction cache flush (`cacheflush` syscall or
  `__builtin___clear_cache`): **VERIFICAR** on device.
- Dynarec cache size (start 4–8 MB), invalidation and peak RSS with 16/32 MB
  ROMs: **VERIFICAR** on R1.
- Framebuffer: GBA PPU is 240x160 RGB555 (15-bit); the panel is RGB565
  480x800/480x720. Facade returns a 240x160 buffer; UI converts RGB555 to
  RGB565 and upscales 2x to 480x320. Convert only in one place: **VERIFICAR**
  which format gpSP emits.
- Audio: native 32768 Hz stereo, resample to DAC 44100/48000 Hz and pace with
  blocking PCM as Gearboy does.
- Saves: SRAM/Flash/EEPROM (+ RTC **VERIFICAR**), one save-state slot; BIOS HLE
  coverage **VERIFICAR** with test games.
