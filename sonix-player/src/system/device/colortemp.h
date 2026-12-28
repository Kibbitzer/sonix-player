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
// Level runs 0..100: 0 is the warmest, 50 is the neutral default and 100 is the
// coolest. Neutral is an exact no-op: callers check colortemp_is_neutral() and
// skip the transform entirely, so the default costs nothing and loses no bits.
#define COLORTEMP_MIN 0
#define COLORTEMP_MAX 100
#define COLORTEMP_NEUTRAL 50

// Per-channel LUTs rebuilt by colortemp_init()/colortemp_set_level(). Entries
// already sit in their RGB565 bit positions: R5 << 11, G6 << 5, B5.
extern uint16_t colortemp_lut_r[32];
extern uint16_t colortemp_lut_g[64];
extern uint16_t colortemp_lut_b[32];

// Map one RGB565 pixel through the current LUTs. Callers skip this while
// colortemp_is_neutral() is true.
static inline uint16_t colortemp_map_pixel(uint16_t px) {
	return (uint16_t)(colortemp_lut_r[px >> 11] | colortemp_lut_g[(px >> 5) & 0x3F] | colortemp_lut_b[px & 0x1F]);
}

// Current clamped level (0..100).
int colortemp_get_level(void);

// True exactly at COLORTEMP_NEUTRAL.
bool colortemp_is_neutral(void);

// Clamps the level to 0..100, rebuilds the LUTs and remembers
// [screen] color_temp in the config store (without writing the file).
void colortemp_set_level(int level);

// Writes the config store to disk (config_save()).
bool colortemp_save(void);

// Boot: reads [screen] color_temp (default neutral) and rebuilds the LUTs.
void colortemp_init(void);

// Maps an RGB565 rectangle in place. Coordinates are inclusive; negative
// coordinates are clipped at zero. The caller clips the far edge to the buffer.
void colortemp_map_rect(uint16_t *base, int stride, int x1, int y1, int x2, int y2);

// Maps count contiguous RGB565 pixels in place.
void colortemp_map_span(uint16_t *pixels, int count);

#endif // COLORTEMP_H
