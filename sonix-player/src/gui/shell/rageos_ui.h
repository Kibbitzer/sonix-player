#ifndef RAGEOS_UI_H
#define RAGEOS_UI_H

#include "lvgl/lvgl.h"

// Visual tokens of the optional Rage-os home screen cards. Fixed colours,
// matching the reference screenshots: pure black page, dark navy cards, blue
// accent and light text. Only used while [rageos] home_screen is on; the
// original Sonix OS keeps its own theme.
#define RAGEOS_COLOR_BG lv_color_make(0, 0, 0)
#define RAGEOS_COLOR_CARD lv_color_make(16, 16, 33)
#define RAGEOS_COLOR_CARD_PRESS lv_color_make(27, 30, 52)
#define RAGEOS_COLOR_TEXT lv_color_make(247, 251, 255)
#define RAGEOS_COLOR_SUBTEXT lv_color_make(181, 190, 198)
#define RAGEOS_COLOR_ACCENT lv_color_make(66, 158, 255)

#define RAGEOS_TILE_RADIUS 20
#define RAGEOS_TILE_PAD 20
#define RAGEOS_TILE_ICON 34
#define RAGEOS_TILE_SUB_H 24
#define RAGEOS_HOME_GAP 12
#define RAGEOS_HOME_PAD 16
#define RAGEOS_HOME_BOTTOM 128
#define RAGEOS_TILE_H_R1 188
#define RAGEOS_TILE_H_R3 164

#endif // RAGEOS_UI_H
