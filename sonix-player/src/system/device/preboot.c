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

bool preboot_input_is_key_device(const char *name) {
	return name && (strcmp(name, "md-gpio-keys") == 0 || strcmp(name, "jz adc keyboard") == 0);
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
#include <ft2build.h>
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
#include FT_FREETYPE_H

#include "src/system/core/respath.h"
#include "src/system/device/system.h"

#define FB_DEV "/dev/fb0"
#define MAX_KEY_FDS 4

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

static void fb_blend_px(const preboot_fb_t *fb, int x, int y, preboot_rgb_t c, int a) {
	if (!fb->mem || a <= 0 || x < 0 || y < 0 || x >= (int)fb->var.xres || y >= (int)fb->var.yres) {
		return;
	}
	if (a > 255) {
		a = 255;
	}
	uint8_t *p = fb->mem + (size_t)y * (size_t)fb->stride + (size_t)x * (fb->var.bits_per_pixel / 8);
	int r, g, b;
	if (fb->var.bits_per_pixel == 16) {
		uint16_t v = (uint16_t)(p[0] | (p[1] << 8));
		r = (v >> 8) & 0xF8;
		g = (v >> 3) & 0xFC;
		b = (v << 3) & 0xF8;
	} else {
		b = p[0];
		g = p[1];
		r = p[2];
	}
	r += (c.r - r) * a / 255;
	g += (c.g - g) * a / 255;
	b += (c.b - b) * a / 255;
	if (fb->var.bits_per_pixel == 16) {
		uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
		p[0] = (uint8_t)v;
		p[1] = (uint8_t)(v >> 8);
	} else {
		p[0] = (uint8_t)b;
		p[1] = (uint8_t)g;
		p[2] = (uint8_t)r;
		p[3] = 0xFF;
	}
}

static void font_open(FT_Library *lib, FT_Face *face) {
	static const char *const files[] = {
		SONIX_RESOURCE_DIR "/fonts/bold.ttf",
		SONIX_RESOURCE_DIR "/fonts/bold.otf",
		SONIX_RESOURCE_DIR "/fonts/default.otf",
	};
	*lib = NULL;
	*face = NULL;
	if (FT_Init_FreeType(lib) != 0) {
		return;
	}
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		if (access(files[i], R_OK) == 0 && FT_New_Face(*lib, files[i], 0, face) == 0) {
			return;
		}
	}
	*face = NULL;
}

static void font_close(FT_Library lib, FT_Face face) {
	if (face) {
		FT_Done_Face(face);
	}
	if (lib) {
		FT_Done_FreeType(lib);
	}
}

static void draw_text(const preboot_fb_t *fb, FT_Face face, const char *text, int px, int center_x, int baseline,
					  preboot_rgb_t c) {
	if (!face || FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px) != 0) {
		return;
	}
	int width = 0;
	for (const char *p = text; *p; p++) {
		if (FT_Load_Char(face, (unsigned char)*p, FT_LOAD_DEFAULT) == 0) {
			width += (int)(face->glyph->advance.x >> 6);
		}
	}
	int pen = center_x - width / 2;
	for (const char *p = text; *p; p++) {
		if (FT_Load_Char(face, (unsigned char)*p, FT_LOAD_RENDER) != 0) {
			continue;
		}
		FT_GlyphSlot g = face->glyph;
		if (g->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
			for (unsigned row = 0; row < g->bitmap.rows; row++) {
				const uint8_t *src = g->bitmap.buffer + (ptrdiff_t)row * g->bitmap.pitch;
				for (unsigned col = 0; col < g->bitmap.width; col++) {
					fb_blend_px(fb, pen + g->bitmap_left + (int)col, baseline - g->bitmap_top + (int)row, c, src[col]);
				}
			}
		}
		pen += (int)(g->advance.x >> 6);
	}
}

static void paint_menu(const preboot_fb_t *fb, FT_Face face, preboot_choice_t selection) {
	const preboot_rgb_t bg = {6, 8, 12};
	const preboot_rgb_t accent = {255, 204, 0};
	const preboot_rgb_t label = {245, 245, 245};
	const preboot_rgb_t dim = {150, 158, 170};

	fb_clear(fb, bg);
	int w = (int)fb->var.xres;
	int h = (int)fb->var.yres;

	int title_px = w / 13;
	draw_text(fb, face, "Boot menu", title_px, w / 2, h * 15 / 100, accent);

	int first_top = h * 24 / 100;
	int first_bottom = h * 46 / 100;
	int second_top = h * 54 / 100;
	int second_bottom = h * 76 / 100;
	int label_px = w / 12;
	int font_pad = label_px * 35 / 100;
	int first_baseline = (first_top + first_bottom) / 2 + font_pad;
	int second_baseline = (second_top + second_bottom) / 2 + font_pad;

	draw_text(fb, face, "Sonix OS", label_px, w / 2, first_baseline,
			  selection == PREBOOT_SONIX_OS ? label : dim);
	draw_text(fb, face, "Rockbox", label_px, w / 2, second_baseline,
			  selection == PREBOOT_ROCKBOX ? label : dim);
	if (selection == PREBOOT_SONIX_OS) {
		draw_text(fb, face, ">", label_px, w * 12 / 100, first_baseline, accent);
	} else if (selection == PREBOOT_ROCKBOX) {
		draw_text(fb, face, ">", label_px, w * 12 / 100, second_baseline, accent);
	}

	int hint_px = w / 20;
	if (hint_px < 12) {
		hint_px = 12;
	}
	draw_text(fb, face, "Vol +/-: select   Power: boot", hint_px, w / 2, h * 89 / 100, dim);

	if (fb->pages == 2) {
		size_t page = (size_t)fb->stride * fb->var.yres;
		memcpy(fb->mem + page, fb->mem, page);
	}
	struct fb_var_screeninfo pan = fb->var;
	pan.yoffset = 0;
	ioctl(fb->fd, FBIOPAN_DISPLAY, &pan);
}

static int open_keys(int *fds, int max, const char *skip) {
	int count = 0;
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
		if (skip && strcmp(node, skip) == 0) {
			continue;
		}
		int fd = open(node, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) {
			continue;
		}
		char name[128] = {0};
		if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0 && preboot_input_is_key_device(name)) {
			fds[count++] = fd;
		} else {
			close(fd);
		}
	}
	if (d) {
		closedir(d);
	}
	if (count > 0) {
		return count;
	}
	static const char *const fallback[] = {"/dev/input/event0", "/dev/input/event2"};
	for (size_t i = 0; i < sizeof(fallback) / sizeof(fallback[0]) && count < max; i++) {
		if (skip && strcmp(fallback[i], skip) == 0) {
			continue;
		}
		int fd = open(fallback[i], O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd >= 0) {
			fds[count++] = fd;
		}
	}
	return count;
}

static bool input_bit(const unsigned long *bits, int bit) {
	return (bits[bit / (8 * (int)sizeof(long))] >> (bit % (8 * (int)sizeof(long)))) & 1UL;
}

static void open_touch(preboot_touch_t *touch, int width, int height) {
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
		return;
	}
	struct input_absinfo info;
	bool has_x = ioctl(touch->fd, EVIOCGABS(ABS_X), &info) == 0;
	preboot_touch_axis_range(width, has_x, has_x ? info.minimum : 0, has_x ? info.maximum : 0,
		&touch->min_x, &touch->max_x);
	bool has_y = ioctl(touch->fd, EVIOCGABS(ABS_Y), &info) == 0;
	preboot_touch_axis_range(height, has_y, has_y ? info.minimum : 0, has_y ? info.maximum : 0,
		&touch->min_y, &touch->max_y);
}

static int touch_coord(int value, int min, int max, int size) {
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

static preboot_choice_t menu_run(void) {
	preboot_fb_t fb;
	preboot_state_t state;
	preboot_choice_t choice = PREBOOT_SONIX_OS;
	FT_Library ft_lib = NULL;
	FT_Face ft_face = NULL;
	int keys[MAX_KEY_FDS] = {0};
	int key_count = 0;
	preboot_touch_t touch;
	memset(&touch, 0, sizeof(touch));
	touch.fd = -1;

	if (!fb_open(&fb)) {
		fprintf(stderr, "preboot: no usable framebuffer, starting Sonix OS\n");
		return PREBOOT_SONIX_OS;
	}
	font_open(&ft_lib, &ft_face);
	open_touch(&touch, (int)fb.var.xres, (int)fb.var.yres);
	key_count = open_keys(keys, MAX_KEY_FDS, touch.fd >= 0 ? touch.node : NULL);

	preboot_state_init(&state, preboot_last_choice_get(), preboot_now_ms());
	paint_menu(&fb, ft_face, state.selection);
	bool dirty = false;
	bool touch_down = false;
	bool touch_release = false;
	bool touch_moved = false;
	int touch_start_x = 0, touch_start_y = 0;
	int touch_x = 0, touch_y = 0;
	int touch_tap_y = 0;
	bool touch_tap_valid = false;
	int touch_pos_mask = 0;
	int touch_start_mask = 0;

	for (;;) {
		uint32_t now = preboot_now_ms();
		if (preboot_state_expired(&state, now)) {
			choice = preboot_state_timeout_choice(&state);
			break;
		}
		int32_t left = (int32_t)(state.deadline_ms - now);
		int wait = left < 0 ? 0 : (left > 100 ? 100 : left);

		struct pollfd pfds[MAX_KEY_FDS + 1];
		int nfds = 0;
		int key_slot[MAX_KEY_FDS];
		int touch_slot = -1;
		for (int i = 0; i < key_count; i++) {
			key_slot[i] = nfds;
			pfds[nfds].fd = keys[i];
			pfds[nfds].events = POLLIN;
			pfds[nfds].revents = 0;
			nfds++;
		}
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
				for (int i = 0; i < key_count && !state.confirmed; i++) {
					if (!(pfds[key_slot[i]].revents & POLLIN)) {
						continue;
					}
					struct input_event ev;
					while (read(keys[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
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
				if (!state.confirmed && touch_slot >= 0 && (pfds[touch_slot].revents & POLLIN)) {
					struct input_event ev;
					while (read(touch.fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
						if (ev.type == EV_ABS) {
							bool pos_event = false;
							if (ev.code == ABS_X || ev.code == ABS_MT_POSITION_X) {
								touch_x = ev.value;
								touch_pos_mask |= TOUCH_POS_X;
								if (touch_down && !(touch_start_mask & TOUCH_POS_X)) {
									touch_start_x = touch_x;
									touch_start_mask |= TOUCH_POS_X;
								}
								pos_event = true;
							} else if (ev.code == ABS_Y || ev.code == ABS_MT_POSITION_Y) {
								touch_y = ev.value;
								touch_pos_mask |= TOUCH_POS_Y;
								if (touch_down && !(touch_start_mask & TOUCH_POS_Y)) {
									touch_start_y = touch_y;
									touch_start_mask |= TOUCH_POS_Y;
								}
								pos_event = true;
							} else if (ev.code == ABS_MT_TRACKING_ID) {
								if (ev.value >= 0) {
									if (!touch_down) {
										touch_down = true;
										touch_moved = false;
										touch_tap_valid = false;
										touch_seed_start(touch_pos_mask, touch_x, touch_y, &touch_start_x,
														 &touch_start_y, &touch_start_mask);
										state.deadline_ms = preboot_now_ms() + PREBOOT_TIMEOUT_MS;
									}
								} else if (touch_down) {
									touch_down = false;
									touch_release = true;
									if (touch_pos_mask == (TOUCH_POS_X | TOUCH_POS_Y)) {
										touch_tap_y = touch_y;
										touch_tap_valid = true;
									} else {
										touch_tap_valid = false;
									}
									touch_pos_mask = 0;
									touch_start_mask = 0;
								}
							}
							if (!touch_moved && pos_event && touch_down &&
								touch_start_mask == (TOUCH_POS_X | TOUCH_POS_Y)) {
								int sx = touch_coord(touch_x, touch.min_x, touch.max_x, (int)fb.var.xres);
								int sy = touch_coord(touch_y, touch.min_y, touch.max_y, (int)fb.var.yres);
								int start_x =
									touch_coord(touch_start_x, touch.min_x, touch.max_x, (int)fb.var.xres);
								int start_y =
									touch_coord(touch_start_y, touch.min_y, touch.max_y, (int)fb.var.yres);
								int dx = sx - start_x;
								int dy = sy - start_y;
								if (dx > 40 || dx < -40 || dy > 40 || dy < -40) {
									touch_moved = true;
								}
							}
						} else if (ev.type == EV_KEY && (ev.code == BTN_TOUCH || ev.code == BTN_MOUSE)) {
							if (ev.value) {
								if (!touch_down) {
									touch_down = true;
									touch_moved = false;
									touch_tap_valid = false;
									touch_seed_start(touch_pos_mask, touch_x, touch_y, &touch_start_x,
													 &touch_start_y, &touch_start_mask);
									state.deadline_ms = preboot_now_ms() + PREBOOT_TIMEOUT_MS;
								}
							} else if (touch_down) {
								touch_down = false;
								touch_release = true;
								if (touch_pos_mask == (TOUCH_POS_X | TOUCH_POS_Y)) {
									touch_tap_y = touch_y;
									touch_tap_valid = true;
								} else {
									touch_tap_valid = false;
								}
								touch_pos_mask = 0;
								touch_start_mask = 0;
							}
						}
					}
					if (touch_release) {
						touch_release = false;
						if (!touch_moved && touch_tap_valid) {
							int sy = touch_coord(touch_tap_y, touch.min_y, touch.max_y, (int)fb.var.yres);
							int picked = preboot_touch_choice(sy, (int)fb.var.yres);
							if (picked >= 0) {
								state.selection = (preboot_choice_t)picked;
								state.confirmed = true;
								dirty = true;
							}
						}
					}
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
			paint_menu(&fb, ft_face, state.selection);
			dirty = false;
		}
	}

	for (int i = 0; i < key_count; i++) {
		close(keys[i]);
	}
	if (touch.fd >= 0) {
		close(touch.fd);
	}
	font_close(ft_lib, ft_face);
	fb_close(&fb);
	return choice;
}

static bool copy_file(const char *src, const char *dst) {
	int in = open(src, O_RDONLY | O_CLOEXEC);
	if (in < 0) {
		return false;
	}
	struct stat st;
	if (fstat(in, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(in);
		return false;
	}
	int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
	if (out < 0) {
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
		ok = false;
	}
	if (ok && fsync(out) != 0) {
		ok = false;
	}
	if (close(out) != 0) {
		ok = false;
	}
	close(in);
	if (!ok) {
		unlink(dst);
	}
	return ok;
}

static bool launch_rockbox(const char *sd_root) {
	static const char *const names[] = {"rockbox.r1", "rockbox.r3proii"};
	char src[PATH_MAX];
	char dst[PATH_MAX];
	char ld_path[PATH_MAX + 32];

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		int ns = snprintf(src, sizeof(src), "%s/.rockbox/%s", sd_root, names[i]);
		int nd = snprintf(dst, sizeof(dst), "/tmp/%s", names[i]);
		int nl = snprintf(ld_path, sizeof(ld_path), "LD_LIBRARY_PATH=%s/.rockbox", sd_root);
		if (ns <= 0 || (size_t)ns >= sizeof(src) || nd <= 0 || (size_t)nd >= sizeof(dst) || nl <= 0 ||
			(size_t)nl >= sizeof(ld_path)) {
			continue;
		}
		if (access(src, R_OK) != 0 || !copy_file(src, dst)) {
			continue;
		}
		if (access("/usr/bin/bt_suspend", X_OK) == 0) {
			int rc = system("/usr/bin/bt_suspend >/dev/null 2>&1");
			(void)rc;
		}
		// The audio thread/device is not initialised yet (main.c starts it after
		// preboot_run_if_wanted()), and menu_run() has already closed the
		// framebuffer, key and touch descriptors, so hand over clean.
		fprintf(stderr, "preboot: launching Rockbox (%s)\n", dst);
		char *const argv[] = {dst, NULL};
		char *const envp[] = {ld_path, NULL};
		execve(dst, argv, envp);
		fprintf(stderr, "preboot: Rockbox exec failed: %s\n", strerror(errno));
		unlink(dst);
		return false;
	}
	fprintf(stderr, "preboot: .rockbox has no rockbox.r1, starting Sonix OS\n");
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
