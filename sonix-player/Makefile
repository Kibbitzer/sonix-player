# Makefile for sonix_player

# Target executables
HOST_BIN = sonix_player_host
TARGET_BIN = sonix_player
# Built from launcher/, see "sonix_launch" below.
LAUNCH_BIN = sonix_launch

# The unstripped copy of the target binary, kept beside the stripped one.
#
# It is what a backtrace, addr2line or gdb need: the stripped binary that goes
# on the device carries no symbol table and no DWARF, so an address out of a
# crash log means nothing without this file. The two are the same build, so an
# address from one resolves in the other.
TARGET_DEBUG_BIN = sonix_player_debug

LVGL_DIR = $(CURDIR)/lvgl
ROCKBOX_TOOLCHAIN_DIR = $(CURDIR)/rockbox-toolchain

CC = gcc
CXX = g++
CROSS_CC ?= $(ROCKBOX_TOOLCHAIN_DIR)/bin/mipsel-rockbox-linux-gnu-gcc
CROSS_CXX ?= $(ROCKBOX_TOOLCHAIN_DIR)/bin/mipsel-rockbox-linux-gnu-g++

# GBA_CORE=0 builds without the gpSP core: stub runtime (src/system/gba/gba.c),
# no gpSP objects linked, no More tile. GB/GBC (GB_CORE below) is unaffected.
# Default on, like the feature shipped.
GBA_CORE ?= 1

# The interface uses the per-flag object API (lv_obj_set_hidden() and the
# rest) and lv_text_ap_strlen(), neither of which exists before 9.6. It also
# includes some of LVGL's private headers (lv_timer_private.h,
# lv_event_private.h, lv_roller_private.h and others) from src/.
LVGL_VER = 9.6.0

# Self-bootstrap: clone LVGL if it doesn't exist yet before evaluating variables
ifeq ($(wildcard $(LVGL_DIR)),)
$(info Cloning LVGL v$(LVGL_VER)...)
$(shell git clone --depth 1 -b v$(LVGL_VER) https://github.com/lvgl/lvgl.git)
endif

# Read out of the headers, so a checkout with no git history still answers.
# All three places are tried: the macros sit in lvgl.h up to 9.1, in
# lv_version.h from 9.2 and in include/lvgl/lv_version.h from 9.6.
LVGL_VER_FOUND := $(shell sed -n 's/^\#define LVGL_VERSION_\(MAJOR\|MINOR\|PATCH\) *\([0-9]*\).*/\2/p' \
					$(LVGL_DIR)/include/lvgl/lv_version.h $(LVGL_DIR)/lv_version.h $(LVGL_DIR)/lvgl.h \
					2>/dev/null | head -3 | paste -sd. -)
ifneq ($(LVGL_VER_FOUND),)
ifneq ($(LVGL_VER_FOUND),$(LVGL_VER))
$(warning lvgl/ holds $(LVGL_VER_FOUND) and this player needs $(LVGL_VER).)
$(warning Remove the lvgl directory and run make again to fetch the right one.)
$(error wrong LVGL version)
endif
endif

# Compile flags.
#
#   -std=gnu11                  host gcc 16 defaults to C23 and target gcc 9.5
#                               to C11: pin both to C11 so the code builds on
#                               either.
#   -DLV_CONF_INCLUDE_SIMPLE=1  lets lv_conf.h be included as "lv_conf.h".
#   -MMD -MP                    write a .d per object, pulled back in at the
#                               bottom of this file so a header edit rebuilds.
#   -D_FILE_OFFSET_BITS=64      required on the 32-bit target: without it
#                               readdir()/stat() fail with EOVERFLOW on an inode
#                               or offset wider than 32 bits, which an exFAT
#                               card produces routinely.
CFLAGS = -O3 -g -std=gnu11 -Wall -MMD -MP -D_FILE_OFFSET_BITS=64 -I. -I$(LVGL_DIR) -DLV_CONF_INCLUDE_SIMPLE=1 -DGB_CORE=1 -DGBA_CORE=$(GBA_CORE)

# Short commit baked in for Settings > About. A tarball or a git-less checkout
# has no commit to name: then no -D is added and sysinfo.c uses "unknown".
GIT_COMMIT := $(shell git rev-parse --short HEAD 2>/dev/null)
ifneq ($(strip $(GIT_COMMIT)),)
CFLAGS += -DGIT_COMMIT=\"$(GIT_COMMIT)\"
endif
# On the host the audio libraries are the system ones (libopusfile-dev,
# libwavpack-dev); on the target they are the ones this Makefile builds below.
# opusfile.h includes <opus_multistream.h> unprefixed, so the opus/ directory
# has to be among the -I in both cases.
HOST_CFLAGS = $(CFLAGS) -DHOST_BUILD=1 $(shell sdl2-config --cflags) $(shell pkg-config --cflags freetype2) \
			  $(shell pkg-config --cflags opusfile wavpack)
# -include glibc_compat.h must enter EVERY translation unit of the target
# build: it carries the .symver lines that keep five maths functions on the
# names the device's glibc 2.22 knows, and a .symver applies only to its own
# unit. Target only.
#
# -march=mips32r2: the toolchain is configured without --with-arch, and for the
# o32 ABI GCC then defaults to MIPS I. The X1600's core runs MIPS32r2 (the
# device's kernel modules and bluealsa are built for it), which gives mul, madd,
# conditional moves and no load delay slots.
#
# -mno-madd4: no madd.s/msub.s. Every float multiply and add stays a separate,
# separately rounded instruction, as in a MIPS I build.
#
# -mplt: the player is an executable at a fixed address, so its code need not
# be position-independent. Without this GCC compiles it as if it were a shared
# library: every function that calls another sets up $gp, every call loads its
# target from the GOT and jumps through a register, $gp is reloaded after each
# call, and every global is two loads. With it a call is a plain jal and a
# global is lui+lw; calls into the shared libraries go through a PLT the linker
# builds, and their data (stdout, stderr) is copied into the executable. The
# arithmetic is untouched: only how code and data are reached. Needs a dynamic
# linker with MIPS PLT support, which glibc has had since 2.9 (the device has
# 2.22). Ignored for anything built with -fPIC.
#
# -ffunction-sections -fdata-sections: every function and every object in a
# section of its own, so that --gc-sections (TARGET_LDFLAGS) can leave out the
# ones nothing calls -- the LVGL widgets the interface never creates, the parts
# of SQLite it never asks for. The player locks its code into RAM at startup
# (lock_code_pages in main.c), so code that is never run is memory that is
# never given back. What stays is compiled exactly as before.
TARGET_CFLAGS = $(CFLAGS) -march=mips32r2 -mno-madd4 -mplt -ffunction-sections -fdata-sections \
				-I$(LVGL_DIR)/src -I$(FREETYPE_PREFIX)/include/freetype2 \
				-I$(AUDIO_PREFIX)/include -I$(AUDIO_PREFIX)/include/opus \
				-include src/system/core/glibc_compat.h

# How hard each target object is optimised, on top of TARGET_CFLAGS (the last
# -O on the command line is the one that counts).
#
# -O3 inlines and unrolls, and the code grows with it: worth it where the
# player spends its time with music playing or a game running, and nowhere
# else. Locked into RAM as all the code is (see above), the rest at -O2 is
# about half a megabyte given back, and on a core with a small instruction
# cache, smaller code is seldom slower code.
#
# The hot paths: the audio chain and its effects, the decoders, the Game Boy
# and Game Boy Advance cores with their runtime and play pages, and LVGL's
# software renderer and colour mixing. SQLite is at -O2, the level it is
# normally built at. The host compiles everything at -O3 already (CFLAGS).
#
# TARGET_OPT is per object: the default level everywhere, the hot one on the
# objects matching TARGET_HOT_PATTERNS.
TARGET_DEFAULT_OPT = -O2
TARGET_HOT_OPT = -O3
TARGET_HOT_PATTERNS = build_target/system/audio/% build_target/system/decode/% build_target/gb/% \
					  build_target/system/gba/% build_target/gba/% build_target/gui/gba/% \
					  build_target/lvgl/src/draw/sw/% build_target/lvgl/src/misc/lv_color%
TARGET_OPT = $(TARGET_DEFAULT_OPT)
$(TARGET_HOT_PATTERNS): TARGET_OPT = $(TARGET_HOT_OPT)

# The C++ in this project is the Game Boy core (src/gb, Gearboy) plus the facade
# that makes it callable from the player, which is C.
#
#   -DGEARBOY_DISABLE_DISASSEMBLER  drops the disassembler and the breakpoints:
#       they are for Gearboy's own debugger, which is not here.
#   -fno-exceptions -fno-rtti       the core uses neither, and without them a
#       few tables and some dead code go away.
#   The -I are needed because Gearboy's sources include each other by short name
#       ("Video.h"), as if they were in their own directory -- which is how they
#       sit upstream, and they are not touched so that the next update does not
#       have to be merged by hand.
#   -Wno-attributes                 Gearboy declares InvalidOPCode() noinline
#       first and inline afterwards. Upstream code, left alone on purpose (see
#       src/gb/README.md).
GB_CFLAGS = -DGEARBOY_DISABLE_DISASSEMBLER -fno-exceptions -fno-rtti -Wno-attributes -DINLINE=inline \
			-Isrc/gb/core -Isrc/gb/miniz -Isrc/gba -Isrc/gba/core -Isrc/gba/local
# g++ does not accept -std=gnu11; drop it and keep the default C++ standard.
HOST_CXXFLAGS = $(filter-out -std=gnu11,$(HOST_CFLAGS)) $(GB_CFLAGS)
TARGET_CXXFLAGS = $(filter-out -std=gnu11,$(TARGET_CFLAGS)) $(GB_CFLAGS)

# Link flags
#
# -static-libstdc++ -static-libgcc are not optional on the target: the device
# has libstdc++.so.6.0.21, that is GLIBCXX_3.4.21 (the GCC 5 ABI), and the
# toolchain is GCC 9, which emits references up to 3.4.26. Linked dynamically
# the binary does not start at all.
#
# Target only. On the host they ask for a static libstdc++ that most
# distributions do not ship, and the link fails with "cannot find -lstdc++".
GB_LDFLAGS = -static-libstdc++ -static-libgcc
HOST_LDFLAGS = $(shell sdl2-config --libs) -lpthread -lm -ldl -lasound $(shell pkg-config --libs freetype2) \
			   $(shell pkg-config --libs opusfile wavpack) $(shell pkg-config --libs ogg)
#
# --gc-sections: the other half of -ffunction-sections (see TARGET_CFLAGS).
TARGET_LDFLAGS = $(FREETYPE_PREFIX)/lib/libfreetype.a $(AUDIO_LIBS) -lpthread -lm -ldl -lasound \
				 $(GB_LDFLAGS) -Wl,--gc-sections

# FreeType for the target, built static: the rootfs has no libfreetype.so. The
# host uses the system one. The device's fonts are plain OTF/TTF, so zlib,
# bzip2, png, harfbuzz and brotli are all off.
FREETYPE_VER = 2.13.3
FREETYPE_TARBALL = freetype-$(FREETYPE_VER).tar.xz
FREETYPE_URL = https://download.savannah.gnu.org/releases/freetype/$(FREETYPE_TARBALL)
FREETYPE_URL_MIRROR = https://downloads.sourceforge.net/project/freetype/freetype2/$(FREETYPE_VER)/$(FREETYPE_TARBALL)
FREETYPE_SRC = $(CURDIR)/freetype-$(FREETYPE_VER)
FREETYPE_PREFIX = $(CURDIR)/freetype-target

# The audio libraries carried inside the binary, static like FreeType. The
# firmware's /usr/lib holds a libopus.so, but it is the raw codec with no Ogg
# demuxer, so linking against it is not an option.
#
#   libogg + libopus + opusfile -> .opus (src/system/decode/opusdec.c)
#   libwavpack                  -> .wv   (src/system/decode/wavpackdec.c)
#
# The configure options below were settled against these versions.
# ALAC is not here: its decoder is a single file under src/system/decode/alac/.
AUDIO_PREFIX = $(CURDIR)/audio-target

OGG_VER = 1.3.5
OGG_TARBALL = libogg-$(OGG_VER).tar.gz
OGG_URL = https://downloads.xiph.org/releases/ogg/$(OGG_TARBALL)
OGG_URL_MIRROR = https://ftp.osuosl.org/pub/xiph/releases/ogg/$(OGG_TARBALL)
OGG_SRC = $(CURDIR)/libogg-$(OGG_VER)
OGG_LIB = $(AUDIO_PREFIX)/lib/libogg.a

OPUS_VER = 1.4
OPUS_TARBALL = opus-$(OPUS_VER).tar.gz
OPUS_URL = https://downloads.xiph.org/releases/opus/$(OPUS_TARBALL)
OPUS_URL_MIRROR = https://ftp.osuosl.org/pub/xiph/releases/opus/$(OPUS_TARBALL)
OPUS_SRC = $(CURDIR)/opus-$(OPUS_VER)
OPUS_LIB = $(AUDIO_PREFIX)/lib/libopus.a

OPUSFILE_VER = 0.12
OPUSFILE_TARBALL = opusfile-$(OPUSFILE_VER).tar.gz
OPUSFILE_URL = https://downloads.xiph.org/releases/opus/$(OPUSFILE_TARBALL)
OPUSFILE_URL_MIRROR = https://ftp.osuosl.org/pub/xiph/releases/opus/$(OPUSFILE_TARBALL)
OPUSFILE_SRC = $(CURDIR)/opusfile-$(OPUSFILE_VER)
OPUSFILE_LIB = $(AUDIO_PREFIX)/lib/libopusfile.a

WAVPACK_VER = 5.6.0
WAVPACK_TARBALL = wavpack-$(WAVPACK_VER).tar.xz
WAVPACK_URL = https://www.wavpack.com/$(WAVPACK_TARBALL)
WAVPACK_URL_MIRROR = https://github.com/dbry/WavPack/releases/download/$(WAVPACK_VER)/$(WAVPACK_TARBALL)
WAVPACK_SRC = $(CURDIR)/wavpack-$(WAVPACK_VER)
WAVPACK_LIB = $(AUDIO_PREFIX)/lib/libwavpack.a

# The order matters: with static libraries the linker resolves left to right,
# and opusfile calls opus which calls ogg.
AUDIO_LIBS = $(OPUSFILE_LIB) $(OPUS_LIB) $(OGG_LIB) $(WAVPACK_LIB)


# Source files. src/gb holds a .c as well (the miniz shell) alongside the C++
# core, so both searches reach into it.
APP_SRCS := $(shell find src -path src/gba/core -prune -o -name '*.c' -print)
LVGL_SRCS = $(shell find $(LVGL_DIR)/src -type f -name '*.c')

# The C++ here is the Game Boy core under src/gb/core plus its facade, and the
# Game Boy Advance facade under src/gba (skeleton for now). Separate list
# because it takes different flags, and the link goes through the C++ compiler
# so that libstdc++ comes along.
APP_CXX_SRCS := $(shell find src/gb -name '*.cpp')
ifeq ($(GBA_CORE),1)
APP_CXX_SRCS += $(shell find src/gba -name '*.cpp')
endif

# The Game Boy Advance core: gpSP vendored under src/gba/core (see
# src/gba/README.md). Only the core sources are listed, never the upstream
# libretro frontend or the BIOS blob. The interpreter runs on the host; the
# MIPS dynarec (cpu_threaded.c + mips_stub.S) is target-only. Local shims for
# the libretro types and file API live in src/gba/local (see PATCHES.md).
GBA_CORE_C_SRCS := main.c gba_memory.c savestate.c input.c sound.c cheats.c \
				   memmap.c serial.c gbp.c rfu.c serial_proto.c gba_cc_lut.c \
				   bios_hle.c
GBA_CORE_CXX_SRCS := cpu.cc video.cc
GBA_CORE_DEFS = -DHAVE_STRINGS_H -DHAVE_STDINT_H -DHAVE_INTTYPES_H -D__LIBRETRO__ \
				-DINLINE=inline -DFRONTEND_SUPPORTS_RGB565 -DHAVE_POSIX_MEMALIGN \
				-Wno-unused-but-set-variable \
				-Isrc/gba/core -Isrc/gba/local -Isrc/gba
GBA_CORE_TARGET_DEFS = $(GBA_CORE_DEFS) -DMIPS_ARCH -DHAVE_DYNAREC -DMMAP_JIT_CACHE
GBA_CORE_HOST_OBJS =
GBA_CORE_TARGET_OBJS =
ifeq ($(GBA_CORE),1)
GBA_CORE_HOST_OBJS = $(GBA_CORE_C_SRCS:%.c=build_host/gba/core/%.o) \
					 $(GBA_CORE_CXX_SRCS:%.cc=build_host/gba/core/%.opp)
GBA_CORE_TARGET_OBJS = $(GBA_CORE_C_SRCS:%.c=build_target/gba/core/%.o) \
					   build_target/gba/core/cpu_threaded.o \
					   build_target/gba/core/mips/mips_stub.o \
					   $(GBA_CORE_CXX_SRCS:%.cc=build_target/gba/core/%.opp)
endif

HOST_LD = $(CXX)
TARGET_LD = $(CROSS_CXX)

# Object files
HOST_OBJS = $(APP_SRCS:src/%.c=build_host/%.o) $(APP_CXX_SRCS:src/%.cpp=build_host/%.opp) \
			$(GBA_CORE_HOST_OBJS) \
			$(LVGL_SRCS:$(LVGL_DIR)/%.c=build_host/lvgl/%.o)
TARGET_OBJS = $(APP_SRCS:src/%.c=build_target/%.o) $(APP_CXX_SRCS:src/%.cpp=build_target/%.opp) \
			  $(GBA_CORE_TARGET_OBJS) \
			  $(LVGL_SRCS:$(LVGL_DIR)/%.c=build_target/lvgl/%.o)

.PHONY: all host target clean compile_commands.json test-backdrop-ink test-backdrop-alignment test-quickpanel-art test-ytmdl test-ytmdl-menu test-ytmdl-queue test-ytm-albums test-tagwrite test-smartmix test-playlist-edit test-album-state test-theme-schedule test-brightness-schedule test-colortemp test-home-text test-visualiser-audio test-rageos test-preboot test-player-ui test-medialist-window test-cover-warmup test-coverloader test-flow-sleeves

all: host compile_commands.json

host: $(HOST_BIN) compile_commands.json

$(HOST_BIN): $(HOST_OBJS)
	$(HOST_LD) -o $@ $(HOST_OBJS) $(HOST_LDFLAGS)
	@echo "Host build complete: Run './$(HOST_BIN)' to start the simulator."

# R10 backdrop luminance/ink unit harness. It includes cover.c (so cover.o is
# left out) and supplies its own main() (so main.o is left out), linking the
# rest of the host objects as they are.
BACKDROP_INK_TEST = build_host/test_backdrop_ink
test-backdrop-ink: $(BACKDROP_INK_TEST)
	./$(BACKDROP_INK_TEST)

$(BACKDROP_INK_TEST): build_host/test_backdrop_ink.o \
		$(filter-out build_host/main.o build_host/gui/nowplaying/cover.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_backdrop_ink.o: tools/test_backdrop_ink.c src/gui/nowplaying/cover.c src/gui/nowplaying/cover.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# R12 item 3 backdrop geometry harness: asymmetric marker/gradient covers,
# panel reflection and full-screen upright backdrop at 480x800/480x720,
# blur 0/50/100, dim 0/42/100.
BACKDROP_ALIGNMENT_TEST = build_host/test_backdrop_alignment
test-backdrop-alignment: $(BACKDROP_ALIGNMENT_TEST)
	./$(BACKDROP_ALIGNMENT_TEST)

$(BACKDROP_ALIGNMENT_TEST): build_host/test_backdrop_alignment.o \
		$(filter-out build_host/main.o build_host/gui/nowplaying/cover.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_backdrop_alignment.o: tools/test_backdrop_alignment.c src/gui/nowplaying/cover.c src/gui/nowplaying/cover.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# R15 quickpanel album-art card harness: left luminance-toned blurred gradient
# and right untouched original at 450x334/450x294, light/dark/medium/markers,
# blur 0/50/100 and WCAG text ink.
BACKDROP_ART_TEST = build_host/test_quickpanel_art
test-quickpanel-art: $(BACKDROP_ART_TEST)
	./$(BACKDROP_ART_TEST)

$(BACKDROP_ART_TEST): build_host/test_quickpanel_art.o \
		$(filter-out build_host/main.o build_host/gui/nowplaying/cover.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_quickpanel_art.o: tools/test_quickpanel_art.c src/gui/nowplaying/cover.c src/gui/nowplaying/cover.h \
		src/gui/shell/quickpanel.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# R30 YouTube Music download gate: real track as Opus/AAC, embedded tags and
# cover, decoder read/seek, ffprobe, structured paths and no sidecars.
YTMDL_TEST = build_host/test_ytmdl
test-ytmdl: $(YTMDL_TEST)
	./$(YTMDL_TEST)

$(YTMDL_TEST): build_host/test_ytmdl.o \
		$(filter-out build_host/main.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_ytmdl.o: tools/test_ytmdl.c src/system/streaming/ytmdl.h src/system/streaming/ytm.h \
		src/system/streaming/ytmcache.h src/system/streaming/streamkeys.h src/system/core/config.h \
		src/system/core/lang.h src/system/decode/decode.h src/system/decode/aacdec.h \
		src/system/library/metadata.h src/system/library/albumart.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# R44 player overflow "Download": YTM condition, ytm_track_t reconstruction,
# duplicate check and pending state.
YTMDL_MENU_TEST = build_host/test_ytmdl_menu
test-ytmdl-menu: $(YTMDL_MENU_TEST)
	./$(YTMDL_MENU_TEST)

$(YTMDL_MENU_TEST): build_host/test_ytmdl_menu.o \
		$(filter-out build_host/main.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_ytmdl_menu.o: tools/test_ytmdl_menu.c src/system/streaming/ytmdl.h \
		src/system/streaming/ytm.h src/system/streaming/ytmcache.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# P4 YTMDL job queue snapshot and cancel/remove/retry/clear operations.
YTMDL_QUEUE_TEST = build_host/test_ytmdl_queue
test-ytmdl-queue: $(YTMDL_QUEUE_TEST)
	./$(YTMDL_QUEUE_TEST)

$(YTMDL_QUEUE_TEST): build_host/test_ytmdl_queue.o \
		$(filter-out build_host/main.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_ytmdl_queue.o: tools/test_ytmdl_queue.c src/system/streaming/ytmdl.h \
		src/system/streaming/ytm.h src/system/streaming/ytmcache.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# P5 tag manager core (Python byte-level harness compiles tagwrite.c itself).
test-tagwrite:
	python3 tools/test_tagwrite.py

ALBUM_STATE_TEST = build_host/test_album_state
test-album-state: $(ALBUM_STATE_TEST)
	./$(ALBUM_STATE_TEST)

$(ALBUM_STATE_TEST): build_host/test_album_state.o
	$(CC) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_album_state.o: tools/test_album_state.c src/gui/streaming/ytmpage.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

SMARTMIX_TEST = build_host/test_smartmix
test-smartmix: $(SMARTMIX_TEST)
	./$(SMARTMIX_TEST)

$(SMARTMIX_TEST): build_host/test_smartmix.o \
		$(filter-out build_host/main.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_smartmix.o: tools/test_smartmix.c src/system/library/smartmix.h src/system/library/smartmix.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

PLAYLIST_EDIT_TEST = build_host/test_playlist_edit
test-playlist-edit: $(PLAYLIST_EDIT_TEST)
	./$(PLAYLIST_EDIT_TEST)

$(PLAYLIST_EDIT_TEST): build_host/test_playlist_edit.o \
		$(filter-out build_host/main.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_playlist_edit.o: tools/test_playlist_edit.c src/system/playback/playlist.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# R42 local YouTube Music album favourites: add/list/remove, metadata, reload,
# duplicates, corrupt database recovery and concurrent writes.
YTM_ALBUMS_TEST = build_host/test_ytm_albums
test-ytm-albums: $(YTM_ALBUMS_TEST)
	./$(YTM_ALBUMS_TEST)

$(YTM_ALBUMS_TEST): build_host/test_ytm_albums.o \
		$(filter-out build_host/main.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_ytm_albums.o: tools/test_ytm_albums.c src/system/streaming/ytm.h \
		src/system/streaming/ytmalbums.h src/system/core/config.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# R36 automatic light/dark schedule: time boundaries, Metro immunity and
# boot/base-preservation.
THEME_SCHEDULE_TEST = build_host/test_theme_schedule
test-theme-schedule: $(THEME_SCHEDULE_TEST)
	./$(THEME_SCHEDULE_TEST)

$(THEME_SCHEDULE_TEST): build_host/test_theme_schedule.o \
		$(filter-out build_host/main.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_theme_schedule.o: tools/test_theme_schedule.c \
		src/gui/shell/theme.h src/system/core/config.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# R45 main-menu text mode: bottom-up geometry and the faded sleeve carousel,
# both panel sizes and all themes, plus leave/return and text_menu=0 cleanup.
HOME_TEXT_TEST = build_host/test_home_text
test-home-text: $(HOME_TEXT_TEST)
	./$(HOME_TEXT_TEST)

$(HOME_TEXT_TEST): build_host/test_home_text.o \
		$(filter-out build_host/main.o build_host/gui/shell/gridpage.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_home_text.o: tools/test_home_text.c src/gui/shell/gridpage.c src/gui/shell/gridpage.h \
		src/gui/shell/main_menu.h src/gui/shell/motion.h src/gui/nowplaying/coverloader.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# R52 Onda 0: six persistent Rage-os feature toggles, restore defaults and the
# settings-page switch/action callbacks.
RAGEOS_TEST = build_host/test_rageos
test-rageos: $(RAGEOS_TEST)
	./$(RAGEOS_TEST)

$(RAGEOS_TEST): build_host/test_rageos.o \
		$(filter-out build_host/main.o build_host/gui/settings/rageos.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_rageos.o: tools/test_rageos.c src/gui/settings/rageos.c src/gui/settings/rageos.h \
		src/gui/shell/settingsrow.h src/system/core/config.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# R52 Fase 3: pre-boot Sonix OS/Rockbox selector decision logic, persistence,
# timeout, navigation, keys and touch hit testing.
PREBOOT_TEST = build_host/test_preboot
test-preboot: $(PREBOOT_TEST)
	./$(PREBOOT_TEST)

$(PREBOOT_TEST): build_host/test_preboot.o \
		$(filter-out build_host/main.o build_host/system/device/preboot.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_preboot.o: tools/test_preboot.c src/system/device/preboot.c src/system/device/preboot.h \
		src/system/core/config.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# Medialist query window: a window wider than WINDOW_ROWS (album grid 56 rows)
# fills its full capacity instead of truncating at 48.
MEDIALIST_WINDOW_TEST = build_host/test_medialist_window
test-medialist-window: $(MEDIALIST_WINDOW_TEST)
	./$(MEDIALIST_WINDOW_TEST)

$(MEDIALIST_WINDOW_TEST): build_host/test_medialist_window.o \
		$(filter-out build_host/main.o build_host/gui/library/medialist.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_medialist_window.o: tools/test_medialist_window.c src/gui/library/medialist.c \
		src/gui/library/medialist.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# Cover warm-up/preview: one decode fills the common thumbnail sizes, the
# rows persist across a cache reopen, and a cached thumbnail gives an instant
# player preview.
COVER_WARMUP_TEST = build_host/test_cover_warmup
test-cover-warmup: $(COVER_WARMUP_TEST)
	./$(COVER_WARMUP_TEST)

# R448 Home mini-player ease: exact endpoints, monotonic in-flight geometry and
# an animated final layout identical to one built directly at the final inset.
HOME_EASE_TEST = build_host/test_home_ease
test-home-ease: $(HOME_EASE_TEST)
	./$(HOME_EASE_TEST)

$(HOME_EASE_TEST): build_host/test_home_ease.o \
		$(filter-out build_host/main.o build_host/gui/shell/gridpage.o build_host/gui/nowplaying/miniplayer.o, \
		$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_home_ease.o: tools/test_home_ease.c src/gui/shell/gridpage.c src/gui/shell/gridpage.h \
		src/gui/nowplaying/miniplayer.c src/gui/nowplaying/miniplayer.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# Sleeves Cover Flow: packed 164 px format, LRU/versioned cache, canvas render
# timing and band geometry in row and column modes.
FLOW_SLEEVES_TEST = build_host/test_flow_sleeves
test-flow-sleeves: $(FLOW_SLEEVES_TEST)
	./$(FLOW_SLEEVES_TEST)

$(FLOW_SLEEVES_TEST): build_host/test_flow_sleeves.o $(filter-out build_host/main.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_flow_sleeves.o: tools/test_flow_sleeves.c src/gui/nowplaying/flow.h \
		src/gui/nowplaying/sleeves.h src/gui/nowplaying/cover.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

$(COVER_WARMUP_TEST): build_host/test_cover_warmup.o \
		$(filter-out build_host/main.o build_host/gui/nowplaying/cover.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_cover_warmup.o: tools/test_cover_warmup.c src/gui/nowplaying/cover.c src/gui/nowplaying/cover.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# Coverloader scheduling: list priority, duplicate source coalescing, epoch
# cancellation and pending survival across a discarded in-flight decode.
COVERLOADER_TEST = build_host/test_coverloader
test-coverloader: $(COVERLOADER_TEST)
	./$(COVERLOADER_TEST)

$(COVERLOADER_TEST): build_host/test_coverloader.o \
		$(filter-out build_host/main.o build_host/gui/nowplaying/coverloader.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_coverloader.o: tools/test_coverloader.c src/gui/nowplaying/coverloader.c \
		src/gui/nowplaying/coverloader.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# P2 player UI rules: Alternate cover radius/lyrics hiding and queue button
# visibility/placement beside the lyrics button.
PLAYER_UI_TEST = build_host/test_player_ui
test-player-ui: $(PLAYER_UI_TEST)
	./$(PLAYER_UI_TEST)

$(PLAYER_UI_TEST): tools/test_player_ui.c src/gui/nowplaying/player.h
	@mkdir -p $(dir $@)
	$(CC) -std=gnu11 -O2 -Wall -Wextra -Werror -I. -I$(LVGL_DIR) -DLV_CONF_INCLUDE_SIMPLE=1 \
		tools/test_player_ui.c -o $@

# R40 automatic backlight curve: breakpoints/interpolations, raw clamping,
# boot apply, manual base preservation, toggle restore and manual override.
BRIGHTNESS_SCHEDULE_TEST = build_host/test_brightness_schedule
test-brightness-schedule: $(BRIGHTNESS_SCHEDULE_TEST)
	./$(BRIGHTNESS_SCHEDULE_TEST)

$(BRIGHTNESS_SCHEDULE_TEST): build_host/test_brightness_schedule.o \
		$(filter-out build_host/main.o,$(HOST_OBJS))
	$(HOST_LD) -o $@ $^ $(HOST_LDFLAGS)

build_host/test_brightness_schedule.o: tools/test_brightness_schedule.c \
		src/system/device/brightnessschedule.h src/system/device/power.h src/system/core/config.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# P9/P9.1 software screen colour temperature: neutral identity, narrowed range
# and legacy migration, RGB toggle/channels, warm/cool shifts and config round-trips.
COLORTEMP_TEST = build_host/test_colortemp
test-colortemp: $(COLORTEMP_TEST)
	./$(COLORTEMP_TEST)

$(COLORTEMP_TEST): build_host/test_colortemp.o build_host/system/device/colortemp.o \
		build_host/system/core/config.o
	$(CC) -o $@ $^

build_host/test_colortemp.o: tools/test_colortemp.c src/system/device/colortemp.h src/system/core/config.h
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

# Visualiser audio capture: deterministic PCM windows, presentation timing,
# epoch reset, PCM formats and clock wrap, without audio or display hardware.
VISUALISER_AUDIO_TEST = build_host/test_visualiser_audio
test-visualiser-audio: $(VISUALISER_AUDIO_TEST)
	./$(VISUALISER_AUDIO_TEST)

$(VISUALISER_AUDIO_TEST): tools/test_visualiser_audio.c src/system/audio/visualiser_audio.c \
		src/system/audio/visualiser_audio.h
	@mkdir -p $(dir $@)
	$(CC) -std=gnu11 -O2 -Wall -Wextra -Werror -I. -D_POSIX_C_SOURCE=200809L $< src/system/audio/visualiser_audio.c -o $@

# The key that opens streaming-keys.bin (src/system/streaming/streamkeys.h),
# kept outside git and compiled into streamkeys.c. The header is rewritten only
# when the key changes. Without the key file the build still works and the
# player reads only a plain streaming-keys.ini.
STREAMKEYS_KEY ?= streaming-keys.key
STREAMKEYS_KEY_H = build_gen/streamkeys_key.h
$(STREAMKEYS_KEY_H): FORCE
	@mkdir -p $(dir $@)
	@{ echo '// Generated by the Makefile from $(STREAMKEYS_KEY). Not in git.'; \
	  if [ -f "$(STREAMKEYS_KEY)" ]; then \
		hex=$$(tr -dc '0-9a-fA-F' < "$(STREAMKEYS_KEY)"); \
		[ $${#hex} -eq 64 ] || { echo "$(STREAMKEYS_KEY) is not 32 bytes of hex" >&2; exit 1; }; \
		echo '#define STREAMKEYS_KEY_LEN 32'; \
		echo "static const unsigned char streamkeys_key[STREAMKEYS_KEY_LEN] = {$$(echo $$hex | sed 's/../0x&,/g')};"; \
	  else \
		echo '#define STREAMKEYS_KEY_LEN 0'; \
	  fi; } > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; \
		if [ -f "$(STREAMKEYS_KEY)" ]; then echo "streamkeys: key from $(STREAMKEYS_KEY)"; \
		else echo "streamkeys: no $(STREAMKEYS_KEY), this build reads only a plain streaming-keys.ini"; fi; fi
build_host/system/streaming/streamkeys.o build_target/system/streaming/streamkeys.o: $(STREAMKEYS_KEY_H)

build_host/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

build_host/%.opp: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(HOST_CXXFLAGS) -c $< -o $@

build_host/gba/core/%.o: src/gba/core/%.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) $(GBA_CORE_DEFS) -c $< -o $@

build_host/gba/core/%.opp: src/gba/core/%.cc
	@mkdir -p $(dir $@)
	$(CXX) $(HOST_CXXFLAGS) $(GBA_CORE_DEFS) -fno-exceptions -fno-rtti -c $< -o $@

build_host/lvgl/%.o: $(LVGL_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(HOST_CFLAGS) -c $< -o $@

target: $(TARGET_BIN) $(LAUNCH_BIN) compile_commands.json

$(TARGET_BIN): $(TARGET_OBJS)
	$(TARGET_LD) -o $@ $(TARGET_OBJS) $(TARGET_LDFLAGS)
	@$(MAKE) --no-print-directory check-abi
	@$(MAKE) --no-print-directory strip-target
	@echo "Target build complete: File ready at '$(TARGET_BIN)'"

# ---------------------------------------------------------------------------
# sonix_launch
#
# The process sonix_player.sh hands itself over to: it starts the player and
# reboots the device when the player exits (launcher/sonix_launch.c). No libc
# and no loader, so it is built on its own: static, freestanding, non-PIC, and
# with the loop idioms GCC would turn into memset or strlen calls left as loops.
# The packer takes it from next to itself, like sonix_player.
# ---------------------------------------------------------------------------

LAUNCH_CFLAGS = -Os -Wall -Wextra -march=mips32r2 -mno-abicalls -fno-pic -G0 -static -nostdlib \
				-ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -fno-stack-protector \
				-fno-asynchronous-unwind-tables -Wl,-e,__start

$(LAUNCH_BIN): launcher/sonix_launch.c $(CROSS_CC)
	$(CROSS_CC) $(LAUNCH_CFLAGS) -o $@ $<
	@if [ -x "$(CROSS_STRIP)" ]; then $(CROSS_STRIP) $@; fi
	@echo "sonix_launch: $$(wc -c < $@) bytes"

# ---------------------------------------------------------------------------
# Splitting the link output in two
#
# Runs after check-abi, which deletes both files when it fails: there is then
# nothing to copy, and no debug binary left claiming to match a build that was
# refused.
#
# The cross strip and not the host one. /usr/bin/strip is built for x86-64 and
# answers "file format not recognized" on a MIPS binary -- and it says so on
# stderr while exiting non-zero, which would take the whole build down.
# ---------------------------------------------------------------------------

CROSS_STRIP ?= $(ROCKBOX_TOOLCHAIN_DIR)/bin/mipsel-rockbox-linux-gnu-strip

.PHONY: strip-target
strip-target:
	@if [ ! -f "$(TARGET_BIN)" ]; then \
		exit 0; \
	fi; \
	if [ ! -x "$(CROSS_STRIP)" ]; then \
		echo "strip-target: $(CROSS_STRIP) is not there, '$(TARGET_BIN)' left unstripped"; \
		exit 0; \
	fi; \
	cp -f $(TARGET_BIN) $(TARGET_DEBUG_BIN); \
	$(CROSS_STRIP) $(TARGET_BIN); \
	echo "strip-target: symbols in '$(TARGET_DEBUG_BIN)' ($$(du -h $(TARGET_DEBUG_BIN) | cut -f1)), stripped '$(TARGET_BIN)' ($$(du -h $(TARGET_BIN) | cut -f1))"

# ---------------------------------------------------------------------------
# The check the linker does not do
#
# The toolchain compiles against glibc 2.27, the device has 2.22. A binary
# asking for a newer versioned symbol links without a word and then refuses to
# start, and on this device that means a boot loop: sonix_launch runs
# `sleep 1; reboot` as soon as the player exits.
#
# glibc_compat.h holds the known functions down; this catches the next ones.
# ---------------------------------------------------------------------------

CROSS_READELF ?= $(ROCKBOX_TOOLCHAIN_DIR)/bin/mipsel-rockbox-linux-gnu-readelf

# The device's glibc, as major.minor.
DEVICE_GLIBC_MAJOR = 2
DEVICE_GLIBC_MINOR = 22

.PHONY: check-abi
check-abi:
	@if [ ! -f "$(TARGET_BIN)" ]; then \
		echo "check-abi: $(TARGET_BIN) is not there, check skipped"; \
		exit 0; \
	fi; \
	if [ ! -x "$(CROSS_READELF)" ]; then \
		echo "*** ERROR: $(CROSS_READELF) is not there, so the glibc check cannot run on '$(TARGET_BIN)'."; \
		echo "*** Refusing to pass unchecked: a binary asking for newer symbols boot-loops the device."; \
		exit 1; \
	fi; \
	bad=$$($(CROSS_READELF) --dyn-syms -W $(TARGET_BIN) 2>/dev/null \
		| awk '{ for (i = 1; i <= NF; i++) if (match($$i, /@GLIBC_[0-9.]+$$/)) { \
			ver = substr($$i, RSTART + 7); n = split(ver, v, "."); \
			if (v[1] > $(DEVICE_GLIBC_MAJOR) || (v[1] == $(DEVICE_GLIBC_MAJOR) && v[2] > $(DEVICE_GLIBC_MINOR))) print "  " $$i; \
		} }' | sort -u); \
	if [ -n "$$bad" ]; then \
		echo ""; \
		echo "*** ERROR: the binary asks for symbols the device does not have."; \
		echo "*** The device has glibc $(DEVICE_GLIBC_MAJOR).$(DEVICE_GLIBC_MINOR); these want more:"; \
		echo "$$bad"; \
		echo ""; \
		echo "*** As it stands the binary DOES NOT START, and the device boot loops."; \
		echo "*** Add a .symver in src/system/core/glibc_compat.h, which explains how."; \
		echo ""; \
		rm -f $(TARGET_BIN) $(TARGET_DEBUG_BIN); \
		exit 1; \
	fi; \
	echo "check-abi: no symbol beyond glibc $(DEVICE_GLIBC_MAJOR).$(DEVICE_GLIBC_MINOR)."

# The flags every target object was compiled with, the optimisation levels
# included. Rewritten only when they differ, so a change of flags rebuilds
# everything and nothing else does.
TARGET_FLAGS_STAMP = build_target/.flags
TARGET_FLAGS_LINE = $(TARGET_CFLAGS) | $(TARGET_CXXFLAGS) | $(GBA_CORE_TARGET_DEFS) | $(TARGET_DEFAULT_OPT) $(TARGET_HOT_OPT) $(TARGET_HOT_PATTERNS)
$(TARGET_FLAGS_STAMP): FORCE
	@mkdir -p $(dir $@)
	@echo '$(TARGET_FLAGS_LINE)' | cmp -s - $@ || \
		echo '$(TARGET_FLAGS_LINE)' > $@
FORCE:

build_target/%.o: src/%.c $(TARGET_FLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CROSS_CC) $(TARGET_CFLAGS) $(TARGET_OPT) -c $< -o $@

build_target/%.opp: src/%.cpp $(TARGET_FLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CROSS_CXX) $(TARGET_CXXFLAGS) $(TARGET_OPT) -c $< -o $@

build_target/gba/core/%.o: src/gba/core/%.c $(TARGET_FLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CROSS_CC) $(TARGET_CFLAGS) $(GBA_CORE_TARGET_DEFS) $(TARGET_OPT) -c $< -o $@

build_target/gba/core/%.opp: src/gba/core/%.cc $(TARGET_FLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CROSS_CXX) $(TARGET_CXXFLAGS) $(GBA_CORE_TARGET_DEFS) -fno-exceptions -fno-rtti $(TARGET_OPT) -c $< -o $@

build_target/gba/core/mips/mips_stub.o: src/gba/core/mips/mips_stub.S $(TARGET_FLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CROSS_CC) $(TARGET_CFLAGS) $(GBA_CORE_TARGET_DEFS) -c $< -o $@

build_target/lvgl/%.o: $(LVGL_DIR)/%.c $(TARGET_FLAGS_STAMP)
	@mkdir -p $(dir $@)
	$(CROSS_CC) $(TARGET_CFLAGS) $(TARGET_OPT) -c $< -o $@

# For the Zed/clangd LSP: autofill and hover popups.
compile_commands.json:
	@python3 generate_compile_commands.py

clean:
	rm -rf build_host build_target build_gen $(HOST_BIN) $(TARGET_BIN) $(TARGET_DEBUG_BIN) $(LAUNCH_BIN) compile_commands.json compile_flags.txt

# The bundled libraries and their extracted sources. The downloaded tarballs stay.
.PHONY: libs-clean
libs-clean:
	rm -rf $(FREETYPE_PREFIX) $(AUDIO_PREFIX) $(FREETYPE_SRC) $(OGG_SRC) $(OPUS_SRC) $(OPUSFILE_SRC) $(WAVPACK_SRC)

# Make sure the cross compiler is built before trying to make any of the target
# objects with it.
$(TARGET_OBJS): $(CROSS_CC) $(FREETYPE_PREFIX)/lib/libfreetype.a $(AUDIO_LIBS)
$(TARGET_BIN): $(FREETYPE_PREFIX)/lib/libfreetype.a $(AUDIO_LIBS)

$(CROSS_CC):
	@echo "Building Rockbox toolchain..."
	./rockboxdev/rockboxdev.sh

# The flags FreeType and the audio libraries are built with. -march and -mplt as
# in TARGET_CFLAGS: they are static, so they end up in the same executable. They
# are built once: `make libs-clean` removes them, with their extracted sources,
# so the next `make target` builds them again.
LIB_CFLAGS = -O2 -march=mips32r2 -mplt

# Cross-build FreeType, once. configure needs the toolchain on PATH for
# ranlib/ar to be found under their host-triplet names.
$(FREETYPE_PREFIX)/lib/libfreetype.a: $(CROSS_CC)
	@echo "Building static FreeType $(FREETYPE_VER) for the target..."
	@if [ ! -f $(FREETYPE_TARBALL) ]; then \
		wget -O $(FREETYPE_TARBALL) $(FREETYPE_URL) || \
		wget -O $(FREETYPE_TARBALL) $(FREETYPE_URL_MIRROR); \
	fi
	rm -rf $(FREETYPE_SRC) && tar xf $(FREETYPE_TARBALL)
	cd $(FREETYPE_SRC) && PATH="$(ROCKBOX_TOOLCHAIN_DIR)/bin:$$PATH" ./configure \
		--host=mipsel-rockbox-linux-gnu \
		--prefix=$(FREETYPE_PREFIX) \
		--disable-shared --enable-static \
		--with-zlib=no --with-bzip2=no --with-png=no \
		--with-harfbuzz=no --with-brotli=no \
		CC=$(CROSS_CC) CFLAGS="$(LIB_CFLAGS)" \
		AR=$(ROCKBOX_TOOLCHAIN_DIR)/bin/mipsel-rockbox-linux-gnu-ar \
		RANLIB=$(ROCKBOX_TOOLCHAIN_DIR)/bin/mipsel-rockbox-linux-gnu-ranlib
	PATH="$(ROCKBOX_TOOLCHAIN_DIR)/bin:$$PATH" $(MAKE) -C $(FREETYPE_SRC)
	PATH="$(ROCKBOX_TOOLCHAIN_DIR)/bin:$$PATH" $(MAKE) -C $(FREETYPE_SRC) install

# ---------------------------------------------------------------------------
# Downloaded, configured with the toolchain on PATH (configure looks for ar and
# ranlib under the triplet name) and installed into AUDIO_PREFIX. The .a is the
# make target, so each is built once.
# ---------------------------------------------------------------------------

CROSS_PATH = PATH="$(ROCKBOX_TOOLCHAIN_DIR)/bin:$$PATH"
CROSS_TOOLS = CC=$(CROSS_CC) CFLAGS="$(LIB_CFLAGS)" \
			  AR=$(ROCKBOX_TOOLCHAIN_DIR)/bin/mipsel-rockbox-linux-gnu-ar \
			  RANLIB=$(ROCKBOX_TOOLCHAIN_DIR)/bin/mipsel-rockbox-linux-gnu-ranlib
CROSS_COMMON = --host=mipsel-rockbox-linux-gnu --prefix=$(AUDIO_PREFIX) --disable-shared --enable-static

$(OGG_LIB): $(CROSS_CC)
	@echo "Building static libogg $(OGG_VER) for the target..."
	@if [ ! -f $(OGG_TARBALL) ]; then \
		wget -O $(OGG_TARBALL) $(OGG_URL) || wget -O $(OGG_TARBALL) $(OGG_URL_MIRROR); \
	fi
	rm -rf $(OGG_SRC) && tar xf $(OGG_TARBALL)
	cd $(OGG_SRC) && $(CROSS_PATH) ./configure $(CROSS_COMMON) $(CROSS_TOOLS)
	$(CROSS_PATH) $(MAKE) -C $(OGG_SRC)
	$(CROSS_PATH) $(MAKE) -C $(OGG_SRC) install

# --enable-fixed-point: integer decoder, bit-exact across platforms. The float
# API stays compiled in -- removing it would take --disable-float-api.
$(OPUS_LIB): $(CROSS_CC)
	@echo "Building static libopus $(OPUS_VER) for the target..."
	@if [ ! -f $(OPUS_TARBALL) ]; then \
		wget -O $(OPUS_TARBALL) $(OPUS_URL) || wget -O $(OPUS_TARBALL) $(OPUS_URL_MIRROR); \
	fi
	rm -rf $(OPUS_SRC) && tar xf $(OPUS_TARBALL)
	cd $(OPUS_SRC) && $(CROSS_PATH) ./configure $(CROSS_COMMON) \
		--enable-fixed-point --disable-doc --disable-extra-programs \
		$(CROSS_TOOLS)
	$(CROSS_PATH) $(MAKE) -C $(OPUS_SRC)
	$(CROSS_PATH) $(MAKE) -C $(OPUS_SRC) install

# DEPS_CFLAGS/DEPS_LIBS by hand: opusfile's configure finds ogg and opus with
# PKG_CHECK_MODULES, and no pkg-config here knows the cross sysroot. Passing
# them skips the search. --disable-http drops the stream support that would
# pull in OpenSSL.
$(OPUSFILE_LIB): $(CROSS_CC) $(OGG_LIB) $(OPUS_LIB)
	@echo "Building static opusfile $(OPUSFILE_VER) for the target..."
	@if [ ! -f $(OPUSFILE_TARBALL) ]; then \
		wget -O $(OPUSFILE_TARBALL) $(OPUSFILE_URL) || wget -O $(OPUSFILE_TARBALL) $(OPUSFILE_URL_MIRROR); \
	fi
	rm -rf $(OPUSFILE_SRC) && tar xf $(OPUSFILE_TARBALL)
	cd $(OPUSFILE_SRC) && $(CROSS_PATH) ./configure $(CROSS_COMMON) \
		--disable-http --disable-examples --disable-doc \
		DEPS_CFLAGS="-I$(AUDIO_PREFIX)/include -I$(AUDIO_PREFIX)/include/opus" \
		DEPS_LIBS="-L$(AUDIO_PREFIX)/lib -lopus -logg" \
		$(CROSS_TOOLS)
	$(CROSS_PATH) $(MAKE) -C $(OPUSFILE_SRC)
	$(CROSS_PATH) $(MAKE) -C $(OPUSFILE_SRC) install

# --enable-legacy: also reads the .wv written by WavPack 4.0 and earlier, which
# costs a few kilobytes. --enable-dsd keeps DSD inside WavPack, which the
# wrapper opens with OPEN_DSD_AS_PCM. --disable-asm because the assembly wavpack
# ships is for x86 and ARM.
$(WAVPACK_LIB): $(CROSS_CC)
	@echo "Building static libwavpack $(WAVPACK_VER) for the target..."
	@if [ ! -f $(WAVPACK_TARBALL) ]; then \
		wget -O $(WAVPACK_TARBALL) $(WAVPACK_URL) || wget -O $(WAVPACK_TARBALL) $(WAVPACK_URL_MIRROR); \
	fi
	rm -rf $(WAVPACK_SRC) && tar xf $(WAVPACK_TARBALL)
	cd $(WAVPACK_SRC) && $(CROSS_PATH) ./configure $(CROSS_COMMON) \
		--disable-apps --disable-man --disable-asm \
		--enable-dsd --enable-legacy --without-libiconv-prefix \
		$(CROSS_TOOLS)
	$(CROSS_PATH) $(MAKE) -C $(WAVPACK_SRC)
	$(CROSS_PATH) $(MAKE) -C $(WAVPACK_SRC) install

# Header dependencies recorded by -MMD (see CFLAGS). The dashes keep make quiet
# on the first build, when no .d files exist yet. The C++ objects end in .opp
# so the two compile rules cannot overlap, which is why both suffixes are
# substituted -- otherwise make reads an object file as a makefile.
-include $(patsubst %.opp,%.d,$(patsubst %.o,%.d,$(HOST_OBJS)))
-include $(patsubst %.opp,%.d,$(patsubst %.o,%.d,$(TARGET_OBJS)))
