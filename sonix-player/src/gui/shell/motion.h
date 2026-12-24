#ifndef MOTION_H
#define MOTION_H

#include <stdbool.h>

#include "lvgl/lvgl.h"

// The fluid-motion layer: the page transitions switched on and off together
// under Appearance > "Smooth animations".
//
// With the switch off Sonix moves exactly as it always has. With it on, a page
// glides in from the side it comes from when it opens, and from the other side
// on the way back.
//
// Kept in device_config.ini as [ui] animations (on by default).

bool motion_enabled(void);
void motion_set_enabled(bool on);

// Durations, so that every animation of the layer has the same feel.
#define MOTION_PAGE_MS 260
#define MOTION_PAGE_SHIFT 80

// A page that has just been loaded glides into place: from the right when it
// is a step forward (`dir` > 0), from the left on the way back (`dir` < 0).
// Nothing happens when the layer is off.
void motion_page_enter(lv_obj_t *screen, int dir);

// Puts a page that is still gliding straight into place, for a gesture that
// takes hold of it (the swipe back).
void motion_page_settle(lv_obj_t *screen);

// The eases the layer uses. smooth is the page glide; settle and quad_out are
// kept for the coming player pass.
int32_t motion_path_settle(const lv_anim_t *a);
int32_t motion_path_smooth(const lv_anim_t *a);
int32_t motion_path_quad_out(const lv_anim_t *a);

#endif /* MOTION_H */
