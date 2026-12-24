#ifndef BRIGHTNESSSCHEDULE_H
#define BRIGHTNESSSCHEDULE_H

#include <stdbool.h>

// Automatic backlight by local wall-clock time (PLAN.md Rev 40).
//
// The curve is a percentage of the panel's backlight range, never below 1%:
//   19:00 -> 06:00   15% -> 1% linear (crosses midnight)
//   06:00 -> 06:45    1% -> 40%
//   06:45 -> 08:00   40% -> 100%
//   08:00 -> 15:00  100%
//   15:00 -> 19:00  100% -> 15%
//
// The pure calculation is exposed for the host harness. The live helpers
// follow the local clock (localtime_r) and drive power_set_brightness().

#define BRIGHTNESS_SCHEDULE_MIN_PERCENT 1

// Percentage of the backlight scale at the local time hour:minute.
int brightness_schedule_percent(int hour, int minute);

// Maps a percentage to raw backlight units for max_brightness, clamped to
// [1, max_brightness]. Percent is clamped to [1, 100].
long brightness_schedule_raw(int percent, long max_brightness);

// Convenience: percentage and raw value at hour:minute.
long brightness_schedule_raw_at(int hour, int minute, long max_brightness);

// True when [screen] brightness_auto is on.
bool brightness_schedule_enabled(void);

// Turns automatic brightness on/off, persists [screen] brightness_auto, and
// applies the schedule or restores the saved manual brightness immediately.
void brightness_schedule_set_enabled(bool enabled);

// Boot: loads [screen] brightness_auto and applies the curve if enabled,
// remembering the manual brightness for a later restore.
void brightness_schedule_init(void);

// Periodic tick: re-applies the curve only when the raw value changed.
void brightness_schedule_tick(void);

// A manual slider adjustment. Remembers the manual level and, if automatic
// brightness is on, turns it off (without overwriting the value with the old
// manual level -- the caller is applying the new one).
void brightness_schedule_manual_override(long raw);

// Optional listener called when the enabled state changes (for the UI switch).
void brightness_schedule_set_enabled_listener(void (*cb)(void));

#endif // BRIGHTNESSSCHEDULE_H
