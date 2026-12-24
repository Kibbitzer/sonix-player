#include "brightnessschedule.h"

#include <time.h>

#include "src/system/core/config.h"
#include "src/system/device/power.h"

static bool g_enabled;
static long g_manual_raw = -1;
static long g_last_raw = -1;
static void (*g_enabled_listener)(void);

static int round_div(long num, long den) {
	if (num >= 0) {
		return (int)((num + den / 2) / den);
	}
	return -(int)((-num + den / 2) / den);
}

int brightness_schedule_percent(int hour, int minute) {
	int m = hour * 60 + minute;
	if (m < 0) {
		m = 0;
	} else if (m >= 24 * 60) {
		m %= 24 * 60;
	}

	int percent;
	if (m < 6 * 60) {
		// 19:00 previous day to 06:00: 15% -> 1%. Elapsed minutes since 19:00.
		int elapsed = m + 300;
		percent = 15 - round_div(14L * elapsed, 660);
	} else if (m < 6 * 60 + 45) {
		// 06:00 to 06:45: 1% -> 40%.
		int elapsed = m - 6 * 60;
		percent = 1 + round_div(39L * elapsed, 45);
	} else if (m < 8 * 60) {
		// 06:45 to 08:00: 40% -> 100%.
		int elapsed = m - (6 * 60 + 45);
		percent = 40 + round_div(60L * elapsed, 75);
	} else if (m < 15 * 60) {
		percent = 100;
	} else if (m < 19 * 60) {
		// 15:00 to 19:00: 100% -> 15%.
		int elapsed = m - 15 * 60;
		percent = 100 + round_div(-85L * elapsed, 240);
	} else {
		// 19:00 to midnight: 15% -> 1%, same slope as the 00:00-06:00 span.
		int elapsed = m - 19 * 60;
		percent = 15 - round_div(14L * elapsed, 660);
	}

	if (percent < BRIGHTNESS_SCHEDULE_MIN_PERCENT) {
		percent = BRIGHTNESS_SCHEDULE_MIN_PERCENT;
	}
	if (percent > 100) {
		percent = 100;
	}
	return percent;
}

long brightness_schedule_raw(int percent, long max_brightness) {
	if (max_brightness < 1) {
		max_brightness = 1;
	}
	if (percent < BRIGHTNESS_SCHEDULE_MIN_PERCENT) {
		percent = BRIGHTNESS_SCHEDULE_MIN_PERCENT;
	}
	if (percent > 100) {
		percent = 100;
	}
	long raw = (max_brightness * percent + 50) / 100;
	if (raw < 1) {
		raw = 1;
	}
	if (raw > max_brightness) {
		raw = max_brightness;
	}
	return raw;
}

long brightness_schedule_raw_at(int hour, int minute, long max_brightness) {
	return brightness_schedule_raw(brightness_schedule_percent(hour, minute), max_brightness);
}

static void notify_enabled(void) {
	if (g_enabled_listener) {
		g_enabled_listener();
	}
}

static long current_raw(void) {
	time_t now = time(NULL);
	struct tm local;
	if (!localtime_r(&now, &local)) {
		return -1;
	}
	long max = power_get_max_brightness();
	if (max <= 0) {
		max = 100;
	}
	return brightness_schedule_raw_at(local.tm_hour, local.tm_min, max);
}

static void apply_schedule(bool force) {
	long raw = current_raw();
	if (raw < 1) {
		return;
	}
	if (!force && raw == g_last_raw) {
		return;
	}
	g_last_raw = raw;
	power_set_brightness(raw);
}

bool brightness_schedule_enabled(void) { return g_enabled; }

void brightness_schedule_init(void) {
	g_enabled = config_get_bool("screen", "brightness_auto", false);

	long max = power_get_max_brightness();
	if (max <= 0) {
		max = 100;
	}
	long manual = config_get_int("screen", "brightness", -1);
	if (manual < 1) {
		manual = power_get_brightness();
	}
	if (manual < 1) {
		manual = max;
	}
	if (manual > max) {
		manual = max;
	}
	g_manual_raw = manual;
	g_last_raw = -1;

	if (g_enabled) {
		apply_schedule(true);
	}
	notify_enabled();
}

void brightness_schedule_set_enabled(bool enabled) {
	if (g_enabled == enabled) {
		notify_enabled();
		return;
	}

	if (enabled) {
		long current = power_get_brightness();
		if (current >= 1) {
			g_manual_raw = current;
		}
		g_enabled = true;
		g_last_raw = -1;
		config_set_bool("screen", "brightness_auto", true);
		config_save();
		apply_schedule(true);
	} else {
		g_enabled = false;
		g_last_raw = -1;
		config_set_bool("screen", "brightness_auto", false);
		config_save();
		if (g_manual_raw >= 1) {
			power_set_brightness(g_manual_raw);
		}
	}
	notify_enabled();
}

void brightness_schedule_tick(void) {
	if (!g_enabled) {
		return;
	}
	apply_schedule(false);
}

void brightness_schedule_manual_override(long raw) {
	if (raw >= 1) {
		g_manual_raw = raw;
	}
	if (!g_enabled) {
		return;
	}
	g_enabled = false;
	g_last_raw = -1;
	config_set_bool("screen", "brightness_auto", false);
	config_save();
	notify_enabled();
}

void brightness_schedule_set_enabled_listener(void (*cb)(void)) { g_enabled_listener = cb; }
