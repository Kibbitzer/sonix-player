#include "preboot.h"

#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "src/system/core/config.h"

bool preboot_rockbox_available(const char *sd_root) {
	if (!sd_root || !sd_root[0]) {
		return false;
	}
	char path[512];
	int n = snprintf(path, sizeof(path), "%s/.rockbox", sd_root);
	if (n <= 0 || (size_t)n >= sizeof(path)) {
		return false;
	}
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

const char *preboot_choice_name(preboot_choice_t choice) {
	return choice == PREBOOT_ROCKBOX ? "rockbox" : "sonix";
}

preboot_choice_t preboot_choice_from_name(const char *value) {
	if (value && strcmp(value, "rockbox") == 0) {
		return PREBOOT_ROCKBOX;
	}
	return PREBOOT_SONIX_OS;
}

preboot_choice_t preboot_last_choice_get(void) {
	return preboot_choice_from_name(config_get(PREBOOT_CONFIG_SECTION, PREBOOT_CONFIG_KEY, NULL));
}

void preboot_last_choice_set(preboot_choice_t choice) {
	if (choice != PREBOOT_SONIX_OS && choice != PREBOOT_ROCKBOX) {
		return;
	}
	const char *value = preboot_choice_name(choice);
	const char *current = config_get(PREBOOT_CONFIG_SECTION, PREBOOT_CONFIG_KEY, NULL);
	if (current && strcmp(current, value) == 0) {
		return;
	}
	config_set(PREBOOT_CONFIG_SECTION, PREBOOT_CONFIG_KEY, value);
	config_save();
}

preboot_choice_t preboot_timeout_choice(preboot_choice_t last_saved) {
	return last_saved == PREBOOT_ROCKBOX ? PREBOOT_ROCKBOX : PREBOOT_SONIX_OS;
}

preboot_choice_t preboot_navigate(preboot_choice_t current, bool up) {
	const int count = 2;
	int index = current == PREBOOT_ROCKBOX ? 1 : 0;
	index = up ? (index + count - 1) % count : (index + 1) % count;
	return index == 1 ? PREBOOT_ROCKBOX : PREBOOT_SONIX_OS;
}

preboot_action_t preboot_action_from_event(int type, int code, int value) {
	if (type != EV_KEY || value != 1) {
		return PREBOOT_ACTION_NONE;
	}
	switch (code) {
	case KEY_VOLUMEUP:
	case KEY_UP:
		return PREBOOT_ACTION_UP;
	case KEY_VOLUMEDOWN:
	case KEY_DOWN:
		return PREBOOT_ACTION_DOWN;
	case KEY_PLAYPAUSE:
	case KEY_POWER:
	case KEY_ENTER:
		return PREBOOT_ACTION_CONFIRM;
	default:
		return PREBOOT_ACTION_NONE;
	}
}

void preboot_state_init(preboot_state_t *state, preboot_choice_t last_saved, uint32_t now_ms) {
	if (!state) {
		return;
	}
	state->last_saved = preboot_timeout_choice(last_saved);
	state->selection = state->last_saved;
	state->deadline_ms = now_ms + PREBOOT_TIMEOUT_MS;
	state->confirmed = false;
}

bool preboot_state_key(preboot_state_t *state, preboot_action_t action, uint32_t now_ms) {
	if (!state || state->confirmed) {
		return state && state->confirmed;
	}
	if (action == PREBOOT_ACTION_CONFIRM) {
		state->confirmed = true;
		return true;
	}
	if (action == PREBOOT_ACTION_UP || action == PREBOOT_ACTION_DOWN) {
		state->selection = preboot_navigate(state->selection, action == PREBOOT_ACTION_UP);
		state->deadline_ms = now_ms + PREBOOT_TIMEOUT_MS;
	}
	return false;
}

bool preboot_state_expired(const preboot_state_t *state, uint32_t now_ms) {
	return state && !state->confirmed && (int32_t)(now_ms - state->deadline_ms) >= 0;
}

preboot_choice_t preboot_state_timeout_choice(const preboot_state_t *state) {
	return state ? preboot_timeout_choice(state->last_saved) : PREBOOT_SONIX_OS;
}

void preboot_touch_axis_range(int size, bool declared, int lo, int hi, int *out_min, int *out_max) {
	if (declared && hi > lo) {
		*out_min = lo;
		*out_max = hi;
		return;
	}
	*out_min = 0;
	*out_max = size - 1;
}

int preboot_touch_coord(int value, int min, int max, int size) {
	if (max <= min || size <= 1) {
		return 0;
	}
	int v = (value - min) * (size - 1) / (max - min);
	if (v < 0) {
		v = 0;
	}
	if (v >= size) {
		v = size - 1;
	}
	return v;
}

bool preboot_input_is_key_device(const char *name) {
	return name && (strcmp(name, "md-gpio-keys") == 0 || strcmp(name, "jz adc keyboard") == 0);
}

bool preboot_launch_binary_paths(const char *sd_root, const char *name, char *src, size_t src_size, char *dst,
								 size_t dst_size) {
	if (!sd_root || !sd_root[0] || !name || !name[0] || !src || !dst || src_size == 0 || dst_size == 0) {
		return false;
	}
	int ns = snprintf(src, src_size, "%s/.rockbox/%s", sd_root, name);
	int nd = snprintf(dst, dst_size, "/tmp/%s", name);
	return ns > 0 && (size_t)ns < src_size && nd > 0 && (size_t)nd < dst_size;
}

bool preboot_launch_ld_path(const char *sd_root, char *out, size_t size) {
	if (!sd_root || !sd_root[0] || !out || size == 0) {
		return false;
	}
	int n = snprintf(out, size, "LD_LIBRARY_PATH=%s/.rockbox", sd_root);
	return n > 0 && (size_t)n < size;
}

static bool preboot_bits_get(const unsigned long *bits, int bit) {
	return (bits[bit / (8 * (int)sizeof(long))] >> (bit % (8 * (int)sizeof(long)))) & 1UL;
}

bool preboot_input_key_bits_usable(const unsigned long *bits) {
	static const int keys[] = {
		KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_POWER, KEY_PLAYPAUSE, KEY_UP, KEY_DOWN, KEY_ENTER,
	};
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (preboot_bits_get(bits, keys[i])) {
			return true;
		}
	}
	return false;
}

int preboot_touch_choice(int y, int height) {
	if (height <= 0) {
		return -1;
	}
	int first_top = height * 24 / 100;
	int first_bottom = height * 46 / 100;
	int second_top = height * 54 / 100;
	int second_bottom = height * 76 / 100;
	if (y >= first_top && y <= first_bottom) {
		return PREBOOT_SONIX_OS;
	}
	if (y >= second_top && y <= second_bottom) {
		return PREBOOT_ROCKBOX;
	}
	return -1;
}

#ifdef HOST_BUILD

void preboot_run_if_wanted(void) {}

#else

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fb.h>
#include <poll.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "src/system/core/respath.h"
#include "src/system/device/system.h"

#define FB_DEV "/dev/fb0"
#define MAX_KEY_FDS 8
#define INPUT_RESCAN_MS 100

typedef struct {
	int fd;
	uint8_t *mem;
	size_t map_size;
	struct fb_var_screeninfo var;
	int stride;
	int pages;
} preboot_fb_t;

typedef struct {
	int fd;
	int min_x, max_x;
	int min_y, max_y;
	char node[32];
} preboot_touch_t;

typedef struct {
	int fd;
	char node[32];
} preboot_key_t;

typedef struct {
	uint8_t r, g, b;
} preboot_rgb_t;

static uint32_t preboot_now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

static bool fb_open(preboot_fb_t *fb) {
	memset(fb, 0, sizeof(*fb));
	fb->fd = -1;
	fb->fd = open(FB_DEV, O_RDWR | O_CLOEXEC);
	if (fb->fd < 0 || ioctl(fb->fd, FBIOGET_VSCREENINFO, &fb->var) < 0) {
		goto fail;
	}
	if (fb->var.bits_per_pixel != 16 && fb->var.bits_per_pixel != 32) {
		goto fail;
	}
	struct fb_var_screeninfo two = fb->var;
	two.yres_virtual = two.yres * 2;
	two.xres_virtual = two.xres;
	two.yoffset = 0;
	if (ioctl(fb->fd, FBIOPUT_VSCREENINFO, &two) == 0) {
		ioctl(fb->fd, FBIOGET_VSCREENINFO, &fb->var);
	}
	struct fb_fix_screeninfo fix;
	if (ioctl(fb->fd, FBIOGET_FSCREENINFO, &fix) < 0) {
		goto fail;
	}
	fb->stride = (int)fix.line_length;
	size_t page = (size_t)fb->stride * fb->var.yres;
	fb->pages = fb->var.yres_virtual >= fb->var.yres * 2 && fix.smem_len >= page * 2 ? 2 : 1;
	fb->map_size = page * (size_t)fb->pages;
	if (fix.smem_len < fb->map_size) {
		goto fail;
	}
	fb->mem = mmap(NULL, fb->map_size, PROT_READ | PROT_WRITE, MAP_SHARED, fb->fd, 0);
	if (fb->mem == MAP_FAILED) {
		fb->mem = NULL;
		goto fail;
	}
	return true;
fail:
	if (fb->fd >= 0) {
		close(fb->fd);
		fb->fd = -1;
	}
	return false;
}

static void fb_close(preboot_fb_t *fb) {
	if (fb->mem) {
		munmap(fb->mem, fb->map_size);
		fb->mem = NULL;
	}
	if (fb->fd >= 0) {
		close(fb->fd);
		fb->fd = -1;
	}
}

static void fb_clear(const preboot_fb_t *fb, preboot_rgb_t c) {
	if (!fb->mem) {
		return;
	}
	for (int y = 0; y < (int)fb->var.yres; y++) {
		for (int x = 0; x < (int)fb->var.xres; x++) {
			uint8_t *p = fb->mem + (size_t)y * (size_t)fb->stride + (size_t)x * (fb->var.bits_per_pixel / 8);
			if (fb->var.bits_per_pixel == 16) {
				uint16_t v = (uint16_t)(((c.r & 0xF8) << 8) | ((c.g & 0xFC) << 3) | (c.b >> 3));
				p[0] = (uint8_t)v;
				p[1] = (uint8_t)(v >> 8);
			} else {
				p[0] = c.b;
				p[1] = c.g;
				p[2] = c.r;
				p[3] = 0xFF;
			}
		}
	}
}

static void fb_set_px(const preboot_fb_t *fb, int x, int y, preboot_rgb_t c) {
	if (!fb->mem || x < 0 || y < 0 || x >= (int)fb->var.xres || y >= (int)fb->var.yres) {
		return;
	}
	uint8_t *p = fb->mem + (size_t)y * (size_t)fb->stride + (size_t)x * (fb->var.bits_per_pixel / 8);
	if (fb->var.bits_per_pixel == 16) {
		uint16_t v = (uint16_t)(((c.r & 0xF8) << 8) | ((c.g & 0xFC) << 3) | (c.b >> 3));
		p[0] = (uint8_t)v;
		p[1] = (uint8_t)(v >> 8);
	} else {
		p[0] = c.b;
		p[1] = c.g;
		p[2] = c.r;
		p[3] = 0xFF;
	}
}

static void fb_fill_rect(const preboot_fb_t *fb, int x, int y, int w, int h, preboot_rgb_t c) {
	for (int yy = y; yy < y + h; yy++) {
		for (int xx = x; xx < x + w; xx++) {
			fb_set_px(fb, xx, yy, c);
		}
	}
}

// Fixed 5x7 monospace glyphs: classic TTY look without FreeType/font files,
// so the menu works before any resource partition is mounted.
typedef struct {
	char ch;
	uint8_t row[7];
} preboot_glyph_t;

static const preboot_glyph_t preboot_font[] = {
	{'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}}, {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
	{'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}}, {'D', {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}},
	{'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}}, {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
	{'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}}, {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
	{'I', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x1F}}, {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
	{'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}}, {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
	{'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}}, {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
	{'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
	{'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}}, {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
	{'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}}, {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
	{'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
	{'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}}, {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
	{'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}}, {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
	{'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}}, {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
	{'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}}, {'3', {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}},
	{'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}}, {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
	{'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}}, {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
	{'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}}, {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
	{'>', {0x10, 0x08, 0x04, 0x02, 0x04, 0x08, 0x10}}, {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},
	{'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}}, {'/', {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}},
	{':', {0x00, 0x04, 0x00, 0x00, 0x00, 0x04, 0x00}}, {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06}},
	{',', {0x00, 0x00, 0x00, 0x00, 0x06, 0x04, 0x08}}, {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
	{')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
};

static const uint8_t *glyph_rows(char ch) {
	for (size_t i = 0; i < sizeof(preboot_font) / sizeof(preboot_font[0]); i++) {
		if (preboot_font[i].ch == ch) {
			return preboot_font[i].row;
		}
	}
	return NULL;
}

static int text_width(const char *text, int scale) {
	size_t n = strlen(text);
	return n ? (int)n * 6 * scale - scale : 0;
}

static void draw_text(const preboot_fb_t *fb, const char *text, int x, int y, int scale, preboot_rgb_t c) {
	for (const char *p = text; *p; p++) {
		const uint8_t *rows = glyph_rows(*p);
		if (rows) {
			for (int ry = 0; ry < 7; ry++) {
				for (int rx = 0; rx < 5; rx++) {
					if (rows[ry] & (1u << (4 - rx))) {
						fb_fill_rect(fb, x + rx * scale, y + ry * scale, scale, scale, c);
					}
				}
			}
		}
		x += 6 * scale;
	}
}

static void paint_menu(const preboot_fb_t *fb, preboot_choice_t selection) {
	const preboot_rgb_t bg = {0, 0, 0};
	const preboot_rgb_t fg = {230, 230, 230};
	const preboot_rgb_t dim = {140, 140, 140};
	const preboot_rgb_t inv_bg = {230, 230, 230};
	const preboot_rgb_t inv_fg = {0, 0, 0};

	fb_clear(fb, bg);
	int w = (int)fb->var.xres;
	int h = (int)fb->var.yres;
	int scale = w / 160;
	if (scale < 2) {
		scale = 2;
	}
	int margin = w * 8 / 100;

	const char *title = "SONIX PREBOOT";
	int title_scale = scale + 1;
	draw_text(fb, title, (w - text_width(title, title_scale)) / 2, h * 10 / 100, title_scale, fg);
	fb_fill_rect(fb, margin, h * 19 / 100, w - margin * 2, 2, dim);

	static const char *const labels[] = {"SONIX OS", "ROCKBOX"};
	const int centers[] = {(h * 24 / 100 + h * 46 / 100) / 2, (h * 54 / 100 + h * 76 / 100) / 2};
	int row_h = 7 * scale + 2 * scale;
	for (int i = 0; i < 2; i++) {
		bool selected = (int)selection == i;
		char line[32];
		snprintf(line, sizeof(line), "%s %s", selected ? ">" : " ", labels[i]);
		int y = centers[i] - row_h / 2;
		if (selected) {
			fb_fill_rect(fb, margin, y, w - margin * 2, row_h, inv_bg);
			draw_text(fb, line, margin + scale, y + scale, scale, inv_fg);
		} else {
			draw_text(fb, line, margin + scale, y + scale, scale, dim);
		}
	}

	draw_text(fb, "VOL +/-: MOVE", margin, h * 81 / 100, scale, dim);
	draw_text(fb, "POWER/PLAY: BOOT", margin, h * 87 / 100, scale, dim);

	if (fb->pages == 2) {
		size_t page = (size_t)fb->stride * fb->var.yres;
		memcpy(fb->mem + page, fb->mem, page);
	}
	struct fb_var_screeninfo pan = fb->var;
	pan.yoffset = 0;
	ioctl(fb->fd, FBIOPAN_DISPLAY, &pan);
}
static bool input_bit(const unsigned long *bits, int bit) {
	return (bits[bit / (8 * (int)sizeof(long))] >> (bit % (8 * (int)sizeof(long)))) & 1UL;
}

static void drain_fd(int fd) {
	struct input_event ev;
	while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
	}
}

static bool key_already_open(const preboot_key_t *keys, int count, const char *node) {
	for (int i = 0; i < count; i++) {
		if (strcmp(keys[i].node, node) == 0) {
			return true;
		}
	}
	return false;
}

static void drop_key_node(preboot_key_t *keys, int *count, const char *node) {
	int out = 0;
	for (int i = 0; i < *count; i++) {
		if (strcmp(keys[i].node, node) == 0) {
			close(keys[i].fd);
			continue;
		}
		if (out != i) {
			keys[out] = keys[i];
		}
		out++;
	}
	*count = out;
}

static int discover_keys(preboot_key_t *keys, int count, int max, const char *skip) {
	if (count >= max) {
		return count;
	}
	DIR *d = opendir("/dev/input");
	struct dirent *e;
	while (d && count < max && (e = readdir(d)) != NULL) {
		if (strncmp(e->d_name, "event", 5) != 0) {
			continue;
		}
		char node[32];
		if ((size_t)snprintf(node, sizeof(node), "/dev/input/%s", e->d_name) >= sizeof(node)) {
			continue;
		}
		if ((skip && strcmp(node, skip) == 0) || key_already_open(keys, count, node)) {
			continue;
		}
		int fd = open(node, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) {
			continue;
		}
		char name[128] = {0};
		ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
		if (strncmp(name, "earpods_", 8) == 0) {
			close(fd);
			continue;
		}
		unsigned long bits[(KEY_MAX + 1 + 8 * sizeof(long) - 1) / (8 * sizeof(long))] = {0};
		bool capable = ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits) >= 0 &&
					   preboot_input_key_bits_usable(bits);
		if (!preboot_input_is_key_device(name) && !capable) {
			close(fd);
			continue;
		}
		keys[count].fd = fd;
		snprintf(keys[count].node, sizeof(keys[count].node), "%s", node);
		count++;
		fprintf(stderr, "preboot: key device %s (%s)\n", node, name);
	}
	if (d) {
		closedir(d);
	}
	return count;
}

static bool open_touch(preboot_touch_t *touch, int width, int height) {
	memset(touch, 0, sizeof(*touch));
	touch->fd = -1;
	int fallback = -1;
	char fallback_node[32] = {0};
	for (int n = 0; n < 16; n++) {
		char node[32];
		snprintf(node, sizeof(node), "/dev/input/event%d", n);
		int fd = open(node, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) {
			continue;
		}
		unsigned long types[(EV_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = {0};
		unsigned long props[(INPUT_PROP_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = {0};
		char name[64] = {0};
		bool abs = ioctl(fd, EVIOCGBIT(0, sizeof(types)), types) >= 0 && input_bit(types, EV_ABS);
		bool direct = ioctl(fd, EVIOCGPROP(sizeof(props)), props) >= 0 && input_bit(props, INPUT_PROP_DIRECT);
		ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
		if (!abs || strncmp(name, "earpods_", 8) == 0) {
			close(fd);
			continue;
		}
		if (direct) {
			if (fallback >= 0) {
				close(fallback);
			}
			touch->fd = fd;
			snprintf(touch->node, sizeof(touch->node), "%s", node);
			break;
		}
		if (fallback < 0) {
			fallback = fd;
			snprintf(fallback_node, sizeof(fallback_node), "%s", node);
		} else {
			close(fd);
		}
	}
	if (touch->fd < 0 && fallback >= 0) {
		touch->fd = fallback;
		snprintf(touch->node, sizeof(touch->node), "%s", fallback_node);
	}
	if (touch->fd < 0) {
		return false;
	}
	struct input_absinfo info;
	bool has_x = ioctl(touch->fd, EVIOCGABS(ABS_X), &info) == 0;
	preboot_touch_axis_range(width, has_x, has_x ? info.minimum : 0, has_x ? info.maximum : 0,
		&touch->min_x, &touch->max_x);
	bool has_y = ioctl(touch->fd, EVIOCGABS(ABS_Y), &info) == 0;
	preboot_touch_axis_range(height, has_y, has_y ? info.minimum : 0, has_y ? info.maximum : 0,
		&touch->min_y, &touch->max_y);
	drain_fd(touch->fd);
	fprintf(stderr, "preboot: touch device %s (%d..%d x %d..%d)\n", touch->node, touch->min_x, touch->max_x,
			touch->min_y, touch->max_y);
	return true;
}

enum { TOUCH_POS_X = 1, TOUCH_POS_Y = 2 };

static void touch_seed_start(int pos_mask, int x, int y, int *start_x, int *start_y, int *start_mask) {
	*start_mask = 0;
	if (pos_mask & TOUCH_POS_X) {
		*start_x = x;
		*start_mask |= TOUCH_POS_X;
	}
	if (pos_mask & TOUCH_POS_Y) {
		*start_y = y;
		*start_mask |= TOUCH_POS_Y;
	}
}

typedef struct {
	bool down;
	bool release;
	bool moved;
	bool tap_valid;
	bool protocol_a;
	bool packet_has_contact;
	bool pending_contact;
	int x, y;
	int start_x, start_y;
	int tap_y;
	int pos_mask;
	int start_mask;
} preboot_touch_state_t;

static void touch_press(preboot_touch_state_t *ts, preboot_state_t *state, uint32_t now) {
	if (ts->down) {
		return;
	}
	ts->down = true;
	ts->moved = false;
	ts->tap_valid = false;
	touch_seed_start(ts->pos_mask, ts->x, ts->y, &ts->start_x, &ts->start_y, &ts->start_mask);
	state->deadline_ms = now + PREBOOT_TIMEOUT_MS;
}

static void touch_lift(preboot_touch_state_t *ts) {
	if (!ts->down) {
		return;
	}
	ts->down = false;
	ts->release = true;
	if (ts->pos_mask == (TOUCH_POS_X | TOUCH_POS_Y)) {
		ts->tap_y = ts->y;
		ts->tap_valid = true;
	} else {
		ts->tap_valid = false;
	}
	ts->pos_mask = 0;
	ts->start_mask = 0;
}

static void touch_check_moved(preboot_touch_state_t *ts, const preboot_touch_t *touch, int width, int height) {
	if (ts->moved || !ts->down || ts->start_mask != (TOUCH_POS_X | TOUCH_POS_Y)) {
		return;
	}
	int sx = preboot_touch_coord(ts->x, touch->min_x, touch->max_x, width);
	int sy = preboot_touch_coord(ts->y, touch->min_y, touch->max_y, height);
	int start_x = preboot_touch_coord(ts->start_x, touch->min_x, touch->max_x, width);
	int start_y = preboot_touch_coord(ts->start_y, touch->min_y, touch->max_y, height);
	int dx = sx - start_x;
	int dy = sy - start_y;
	if (dx > 40 || dx < -40 || dy > 40 || dy < -40) {
		ts->moved = true;
	}
}

static void touch_event(preboot_touch_state_t *ts, preboot_state_t *state, const struct input_event *ev,
						uint32_t now, const preboot_touch_t *touch, int width, int height) {
	if (ev->type == EV_ABS) {
		bool pos_event = false;
		if (ev->code == ABS_X || ev->code == ABS_MT_POSITION_X) {
			ts->x = ev->value;
			ts->pos_mask |= TOUCH_POS_X;
			if (ts->down && !(ts->start_mask & TOUCH_POS_X)) {
				ts->start_x = ts->x;
				ts->start_mask |= TOUCH_POS_X;
			}
			ts->pending_contact = true;
			pos_event = true;
		} else if (ev->code == ABS_Y || ev->code == ABS_MT_POSITION_Y) {
			ts->y = ev->value;
			ts->pos_mask |= TOUCH_POS_Y;
			if (ts->down && !(ts->start_mask & TOUCH_POS_Y)) {
				ts->start_y = ts->y;
				ts->start_mask |= TOUCH_POS_Y;
			}
			ts->pending_contact = true;
			pos_event = true;
		} else if (ev->code == ABS_MT_TRACKING_ID) {
			if (ev->value >= 0) {
				if (!ts->down) {
					touch_press(ts, state, now);
				}
			} else {
				touch_lift(ts);
			}
		}
		if (pos_event) {
			touch_check_moved(ts, touch, width, height);
		}
	} else if (ev->type == EV_KEY && (ev->code == BTN_TOUCH || ev->code == BTN_MOUSE)) {
		if (ev->value) {
			if (!ts->down) {
				touch_press(ts, state, now);
			}
		} else {
			touch_lift(ts);
		}
	} else if (ev->type == EV_SYN) {
		if (ev->code == SYN_MT_REPORT) {
			ts->protocol_a = true;
			if (ts->pending_contact) {
				ts->packet_has_contact = true;
				ts->pending_contact = false;
			}
		} else if (ev->code == SYN_REPORT) {
			if (ts->protocol_a) {
				if (!ts->down && ts->packet_has_contact) {
					touch_press(ts, state, now);
				} else if (ts->down && !ts->packet_has_contact) {
					touch_lift(ts);
				}
			}
			ts->packet_has_contact = false;
			ts->pending_contact = false;
		}
	}
}

static preboot_choice_t menu_run(void) {
	preboot_fb_t fb;
	preboot_state_t state;
	preboot_choice_t choice = PREBOOT_SONIX_OS;
	preboot_key_t keys[MAX_KEY_FDS];
	int key_count = 0;
	preboot_touch_t touch;
	preboot_touch_state_t touch_state;
	memset(keys, 0, sizeof(keys));
	memset(&touch, 0, sizeof(touch));
	touch.fd = -1;
	memset(&touch_state, 0, sizeof(touch_state));

	if (!fb_open(&fb)) {
		fprintf(stderr, "preboot: no usable framebuffer, starting Sonix OS\n");
		return PREBOOT_SONIX_OS;
	}
	int width = (int)fb.var.xres;
	int height = (int)fb.var.yres;
	open_touch(&touch, width, height);
	key_count = discover_keys(keys, key_count, MAX_KEY_FDS, touch.fd >= 0 ? touch.node : NULL);

	preboot_state_init(&state, preboot_last_choice_get(), preboot_now_ms());
	paint_menu(&fb, state.selection);
	bool dirty = false;
	uint32_t next_rescan = preboot_now_ms() + INPUT_RESCAN_MS;

	for (;;) {
		uint32_t now = preboot_now_ms();
		if (preboot_state_expired(&state, now)) {
			choice = preboot_state_timeout_choice(&state);
			break;
		}
		if ((int32_t)(now - next_rescan) >= 0) {
			if (touch.fd < 0 && open_touch(&touch, width, height)) {
				drop_key_node(keys, &key_count, touch.node);
				memset(&touch_state, 0, sizeof(touch_state));
			}
			key_count = discover_keys(keys, key_count, MAX_KEY_FDS, touch.fd >= 0 ? touch.node : NULL);
			next_rescan = now + INPUT_RESCAN_MS;
		}
		int32_t left = (int32_t)(state.deadline_ms - now);
		int wait = left < 0 ? 0 : (left > 100 ? 100 : left);

		struct pollfd pfds[MAX_KEY_FDS + 1];
		for (int i = 0; i < key_count; i++) {
			pfds[i].fd = keys[i].fd;
			pfds[i].events = POLLIN;
			pfds[i].revents = 0;
		}
		int touch_slot = -1;
		int nfds = key_count;
		if (touch.fd >= 0) {
			touch_slot = nfds;
			pfds[nfds].fd = touch.fd;
			pfds[nfds].events = POLLIN;
			pfds[nfds].revents = 0;
			nfds++;
		}

		if (nfds > 0) {
			int ready = poll(pfds, (nfds_t)nfds, wait);
			if (ready > 0) {
				bool dead[MAX_KEY_FDS] = {0};
				for (int i = 0; i < key_count && !state.confirmed; i++) {
					short rev = pfds[i].revents;
					if (rev & (POLLERR | POLLHUP | POLLNVAL)) {
						dead[i] = true;
						continue;
					}
					if (!(rev & POLLIN)) {
						continue;
					}
					for (;;) {
						struct input_event ev;
						ssize_t n = read(keys[i].fd, &ev, sizeof(ev));
						if (n != (ssize_t)sizeof(ev)) {
							if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
								break;
							}
							dead[i] = true;
							break;
						}
						preboot_action_t action = preboot_action_from_event(ev.type, ev.code, ev.value);
						if (action == PREBOOT_ACTION_NONE) {
							continue;
						}
						preboot_choice_t before = state.selection;
						bool confirmed = preboot_state_key(&state, action, preboot_now_ms());
						if (confirmed) {
							dirty = true;
							break;
						}
						if (state.selection != before) {
							dirty = true;
						}
					}
				}
				bool touch_dead = false;
				if (touch_slot >= 0) {
					short rev = pfds[touch_slot].revents;
					if (rev & (POLLERR | POLLHUP | POLLNVAL)) {
						touch_dead = true;
					}
				}
				if (!state.confirmed && touch_slot >= 0 && !touch_dead &&
					(pfds[touch_slot].revents & POLLIN)) {
					for (;;) {
						struct input_event ev;
						ssize_t n = read(touch.fd, &ev, sizeof(ev));
						if (n != (ssize_t)sizeof(ev)) {
							if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
								break;
							}
							touch_dead = true;
							break;
						}
						touch_event(&touch_state, &state, &ev, preboot_now_ms(), &touch, width, height);
					}
					if (!touch_dead && touch_state.release) {
						touch_state.release = false;
						if (!touch_state.moved && touch_state.tap_valid) {
							int sy = preboot_touch_coord(touch_state.tap_y, touch.min_y, touch.max_y, height);
							int picked = preboot_touch_choice(sy, height);
							if (picked >= 0) {
								state.selection = (preboot_choice_t)picked;
								state.confirmed = true;
								dirty = true;
							}
						}
					}
				}
				int kept = 0;
				for (int i = 0; i < key_count; i++) {
					if (dead[i]) {
						close(keys[i].fd);
						continue;
					}
					if (kept != i) {
						keys[kept] = keys[i];
					}
					kept++;
				}
				key_count = kept;
				if (touch_dead) {
					close(touch.fd);
					touch.fd = -1;
					touch.node[0] = '\0';
					memset(&touch_state, 0, sizeof(touch_state));
					next_rescan = now;
				}
			}
		} else {
			usleep((useconds_t)(wait > 0 ? wait : 1) * 1000);
		}

		if (state.confirmed) {
			choice = state.selection;
			preboot_last_choice_set(choice);
			break;
		}
		if (dirty) {
			paint_menu(&fb, state.selection);
			dirty = false;
		}
	}

	for (int i = 0; i < key_count; i++) {
		close(keys[i].fd);
	}
	if (touch.fd >= 0) {
		close(touch.fd);
	}
	fb_close(&fb);
	return choice;
}

static bool copy_file(const char *src, const char *dst) {
	int in = open(src, O_RDONLY | O_CLOEXEC);
	if (in < 0) {
		fprintf(stderr, "preboot: open %s failed: %s\n", src, strerror(errno));
		return false;
	}
	struct stat st;
	if (fstat(in, &st) != 0) {
		fprintf(stderr, "preboot: stat %s failed: %s\n", src, strerror(errno));
		close(in);
		return false;
	}
	if (!S_ISREG(st.st_mode)) {
		fprintf(stderr, "preboot: %s is not a regular file\n", src);
		close(in);
		return false;
	}
	int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
	if (out < 0) {
		fprintf(stderr, "preboot: create %s failed: %s\n", dst, strerror(errno));
		close(in);
		return false;
	}
	bool ok = true;
	uint8_t buf[65536];
	for (;;) {
		ssize_t r = read(in, buf, sizeof(buf));
		if (r < 0) {
			if (errno == EINTR) {
				continue;
			}
			fprintf(stderr, "preboot: read %s failed: %s\n", src, strerror(errno));
			ok = false;
			break;
		}
		if (r == 0) {
			break;
		}
		uint8_t *p = buf;
		while (r > 0) {
			ssize_t w = write(out, p, (size_t)r);
			if (w < 0) {
				if (errno == EINTR) {
					continue;
				}
				fprintf(stderr, "preboot: write %s failed: %s\n", dst, strerror(errno));
				ok = false;
				break;
			}
			p += w;
			r -= w;
		}
		if (!ok) {
			break;
		}
	}
	if (ok && fchmod(out, 0755) != 0) {
		fprintf(stderr, "preboot: chmod %s failed: %s\n", dst, strerror(errno));
		ok = false;
	}
	if (ok && fsync(out) != 0) {
		fprintf(stderr, "preboot: sync %s failed: %s\n", dst, strerror(errno));
		ok = false;
	}
	if (close(out) != 0) {
		fprintf(stderr, "preboot: close %s failed: %s\n", dst, strerror(errno));
		ok = false;
	}
	close(in);
	if (!ok) {
		unlink(dst);
	}
	return ok;
}

// Copies environ and replaces any LD_LIBRARY_PATH with the card's .rockbox
// libraries. A minimal envp with only LD_LIBRARY_PATH breaks binaries that
// expect PATH or the rest of the firmware environment.
static char **launch_env_build(const char *ld_path) {
	extern char **environ;
	static char *envp[256];
	int n = 0;
	for (char **e = environ; e && *e && n < 254; e++) {
		if (strncmp(*e, "LD_LIBRARY_PATH=", 16) == 0) {
			continue;
		}
		envp[n++] = *e;
	}
	envp[n++] = (char *)ld_path;
	envp[n] = NULL;
	return envp;
}

static void bt_suspend_once(void) {
	static bool done;
	if (done) {
		return;
	}
	done = true;
	if (access("/usr/bin/bt_suspend", X_OK) == 0) {
		int rc = system("/usr/bin/bt_suspend >/dev/null 2>&1");
		(void)rc;
	}
}

// Tries one execve and returns errno on failure (execve does not return on
// success). Logs the path and reason; never falls through silently.
static int exec_rockbox(const char *path, char **envp) {
	char *const argv[] = {(char *)path, NULL};
	fprintf(stderr, "preboot: exec %s\n", path);
	execve(path, argv, envp);
	int err = errno;
	fprintf(stderr, "preboot: exec %s failed: %s\n", path, strerror(err));
	return err;
}

static bool launch_rockbox(const char *sd_root) {
	static const char *const names[] = {"rockbox.r1", "rockbox.r3proii"};
	char src[PATH_MAX];
	char dst[PATH_MAX];
	char ld_path[PATH_MAX + 32];
	if (!preboot_launch_ld_path(sd_root, ld_path, sizeof(ld_path))) {
		fprintf(stderr, "preboot: invalid SD root for Rockbox launch: %s\n", sd_root ? sd_root : "(null)");
		return false;
	}
	char **envp = launch_env_build(ld_path);
	bool found = false;

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (!preboot_launch_binary_paths(sd_root, names[i], src, sizeof(src), dst, sizeof(dst))) {
			fprintf(stderr, "preboot: bad Rockbox paths for %s\n", names[i]);
			continue;
		}
		if (access(src, R_OK) != 0) {
			fprintf(stderr, "preboot: missing %s: %s\n", src, strerror(errno));
			continue;
		}
		found = true;
		// Normal path: stage on /tmp (usually executable tmpfs) with the
		// libraries loaded from the card's .rockbox. If /tmp is noexec or the
		// copy fails, try the card binary directly -- both failures are logged
		// with the real errno instead of falling back silently.
		bool copied = copy_file(src, dst);
		if (copied) {
			bt_suspend_once();
			int err = exec_rockbox(dst, envp);
			unlink(dst);
			if (err == EACCES) {
				fprintf(stderr, "preboot: /tmp may be mounted noexec; trying direct launch from card\n");
			}
		} else {
			fprintf(stderr, "preboot: staging %s failed; trying direct launch from card\n", src);
		}
		bt_suspend_once();
		exec_rockbox(src, envp);
		// Only reached when execve failed; continue to the next model name.
	}
	if (!found) {
		fprintf(stderr, "preboot: .rockbox has no rockbox.r1 or rockbox.r3proii in %s\n", sd_root);
	}
	return false;
}

void preboot_run_if_wanted(void) {
	if (storage_mount_card_early() != 0) {
		return;
	}
	const char *sd_root = storage_sd_root();
	if (!preboot_rockbox_available(sd_root)) {
		return;
	}
	fprintf(stderr, "preboot: Rockbox found on %s\n", sd_root);
	preboot_choice_t choice = menu_run();
	if (choice == PREBOOT_ROCKBOX) {
		if (launch_rockbox(sd_root)) {
			return;
		}
	}
	fprintf(stderr, "preboot: starting Sonix OS\n");
}

#endif
