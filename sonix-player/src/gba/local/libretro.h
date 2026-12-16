/* Minimal local stand-in for the libretro API types the vendored gpSP core
 * references (project-authored, not vendored, no libretro frontend code).
 *
 * Upstream core headers include "libretro.h" for: struct retro_game_info
 * (load_gamepak signature), the joypad device/id constants and
 * retro_input_state_t (input.c), and struct retro_calendar_time{,_interface}
 * (RTC in gba_memory.c). Only those are declared here, with the upstream
 * numeric joypad ids. The frontend itself (callbacks for video/audio/env)
 * is not imported; src/gba/gpsp_glue.cpp supplies the few symbols the core
 * still links against. See src/gba/PATCHES.md.
 */
#ifndef GBA_LOCAL_LIBRETRO_H
#define GBA_LOCAL_LIBRETRO_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct retro_game_info {
	const char *path;
	const void *data;
	size_t size;
	const char *meta;
};

struct retro_calendar_time {
	int64_t sec;
	int32_t nsec;
	int32_t utc_offset;
};

typedef bool (*retro_calendar_get_start_time_t)(struct retro_calendar_time *out);
typedef bool (*retro_calendar_get_current_time_t)(struct retro_calendar_time *out);

struct retro_calendar_time_interface {
	unsigned interface_version;
	retro_calendar_get_start_time_t get_start_time;
	retro_calendar_get_current_time_t get_current_time;
};

#define RETRO_DEVICE_JOYPAD 1

#define RETRO_DEVICE_ID_JOYPAD_B 0
#define RETRO_DEVICE_ID_JOYPAD_Y 1
#define RETRO_DEVICE_ID_JOYPAD_SELECT 2
#define RETRO_DEVICE_ID_JOYPAD_START 3
#define RETRO_DEVICE_ID_JOYPAD_UP 4
#define RETRO_DEVICE_ID_JOYPAD_DOWN 5
#define RETRO_DEVICE_ID_JOYPAD_LEFT 6
#define RETRO_DEVICE_ID_JOYPAD_RIGHT 7
#define RETRO_DEVICE_ID_JOYPAD_A 8
#define RETRO_DEVICE_ID_JOYPAD_X 9
#define RETRO_DEVICE_ID_JOYPAD_L 10
#define RETRO_DEVICE_ID_JOYPAD_R 11
#define RETRO_DEVICE_ID_JOYPAD_L2 12
#define RETRO_DEVICE_ID_JOYPAD_R2 13
#define RETRO_DEVICE_ID_JOYPAD_L3 14
#define RETRO_DEVICE_ID_JOYPAD_R3 15

/* Query id for the combined joypad bitmask (1 << joypad id per button). */
#define RETRO_DEVICE_ID_JOYPAD_MASK 256

/* Broadcast client id for netpacket_send; packets are dropped by the glue. */
#define RETRO_NETPACKET_BROADCAST 0xFFFF

typedef int16_t (*retro_input_state_t)(unsigned port, unsigned device,
                                       unsigned index, unsigned id);

void retro_set_input_state(retro_input_state_t cb);

#ifdef __cplusplus
}
#endif

#endif /* GBA_LOCAL_LIBRETRO_H */
