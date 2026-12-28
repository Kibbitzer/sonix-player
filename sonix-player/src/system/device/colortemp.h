#ifndef COLORTEMP_H
#define COLORTEMP_H

#include <stdbool.h>
#include <stdint.h>

// P9 software white balance for the RGB565 display path.
//
// The R1 panel has only a single-channel white backlight (PWM), so there is no
// hardware RGB balance to change. The colour temperature is applied by mapping
// the RGB565 pixels (R5/G6/B5) on their way to the display instead.
//
// Level is stored in tenths of the original 0..100 scale, centred on neutral:
// 330 is the warmest, 500 is neutral and 670 is the coolest. The effective
// range is one third of the original +-50, which makes each slider step finer,
// and anything outside 330..670 is clamped. Legacy 0..100 values are migrated
// on boot (50 stays neutral, 0/100 map to the new ends).
//
// Neutral is an exact no-op: callers check colortemp_is_neutral() and skip the
// transform entirely, so the default costs nothing and loses no bits.
#define COLORTEMP_MIN 330
#define COLORTEMP_MAX 670
#define COLORTEMP_NEUTRAL 500

// Optional individual R/G/B adjustment (0..100, neutral 50). Disabled by
// default, in which case only the global temperature is used.
#define COLORTEMP_CHANNEL_MIN 0
#define COLORTEMP_CHANNEL_MAX 100
#define COLORTEMP_CHANNEL_NEUTRAL 50
#define COLORTEMP_CHANNEL_R 0
#define COLORTEMP_CHANNEL_G 1
#define COLORTEMP_CHANNEL_B 2

// Per-channel LUTs rebuilt by colortemp_init()/colortemp_set_level()/channel
// setters. Entries already sit in their RGB565 bit positions: R5 << 11,
// G6 << 5, B5.
extern uint16_t colortemp_lut_r[32];
extern uint16_t colortemp_lut_g[64];
extern uint16_t colortemp_lut_b[32];

// Map one RGB565 pixel through the current LUTs. Callers skip this while
// colortemp_is_neutral() is true.
static inline uint16_t colortemp_map_pixel(uint16_t px) {
	return (uint16_t)(colortemp_lut_r[px >> 11] | colortemp_lut_g[(px >> 5) & 0x3F] | colortemp_lut_b[px & 0x1F]);
}

// Current clamped level (COLORTEMP_MIN..COLORTEMP_MAX).
int colortemp_get_level(void);

// True when the whole transform is an exact no-op: global neutral and either
// RGB adjustment disabled or all three channels neutral.
bool colortemp_is_neutral(void);

// Clamps the level to COLORTEMP_MIN..COLORTEMP_MAX, rebuilds the LUTs and
// remembers [screen] color_temp in the config store (without writing the file).
void colortemp_set_level(int level);

// Individual R/G/B adjustment toggle, persisted as [screen] color_temp_rgb.
bool colortemp_get_rgb_enabled(void);
void colortemp_set_rgb_enabled(bool enabled);

// Channel values 0..100 (neutral COLORTEMP_CHANNEL_NEUTRAL), persisted as
// [screen] color_temp_r/g/b. Out-of-range values and channels are clamped.
int colortemp_get_channel(int channel);
void colortemp_set_channel(int channel, int value);
void colortemp_set_rgb(int r, int g, int b);

// Writes the config store to disk (config_save()).
bool colortemp_save(void);

// Boot: reads [screen] color_temp (migrating legacy 0..100 values and clamping
// the extremes), the RGB toggle and channels, and rebuilds the LUTs.
void colortemp_init(void);

// Maps an RGB565 rectangle in place. Coordinates are inclusive; negative
// coordinates are clipped at zero. The caller clips the far edge to the buffer.
void colortemp_map_rect(uint16_t *base, int stride, int x1, int y1, int x2, int y2);

// Maps count contiguous RGB565 pixels in place.
void colortemp_map_span(uint16_t *pixels, int count);

#endif // COLORTEMP_H
