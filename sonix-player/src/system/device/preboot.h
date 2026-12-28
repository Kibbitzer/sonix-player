#ifndef PREBOOT_H
#define PREBOOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Pre-boot selector between Sonix OS and Rockbox. Shown only when the card
// carries /mnt/sd_0/.rockbox; without it Sonix OS starts with no menu or delay.
//
// The choice lives in /usr/data/device_config.ini under [preboot], so the
// timeout can boot whatever was chosen last time. Default is Sonix OS.
#define PREBOOT_CONFIG_SECTION "preboot"
#define PREBOOT_CONFIG_KEY "last_choice"
#define PREBOOT_TIMEOUT_MS 5000

typedef enum {
	PREBOOT_SONIX_OS = 0,
	PREBOOT_ROCKBOX = 1,
} preboot_choice_t;

typedef enum {
	PREBOOT_ACTION_NONE = 0,
	PREBOOT_ACTION_UP,
	PREBOOT_ACTION_DOWN,
	PREBOOT_ACTION_CONFIRM,
} preboot_action_t;

typedef struct {
	preboot_choice_t selection;
	preboot_choice_t last_saved;
	uint32_t deadline_ms;
	bool confirmed;
} preboot_state_t;

// Host-testable decision logic.
bool preboot_rockbox_available(const char *sd_root);
const char *preboot_choice_name(preboot_choice_t choice);
preboot_choice_t preboot_choice_from_name(const char *value);
preboot_choice_t preboot_last_choice_get(void);
void preboot_last_choice_set(preboot_choice_t choice);
preboot_choice_t preboot_timeout_choice(preboot_choice_t last_saved);
preboot_choice_t preboot_navigate(preboot_choice_t current, bool up);
preboot_action_t preboot_action_from_event(int type, int code, int value);
void preboot_state_init(preboot_state_t *state, preboot_choice_t last_saved, uint32_t now_ms);
bool preboot_state_key(preboot_state_t *state, preboot_action_t action, uint32_t now_ms);
bool preboot_state_expired(const preboot_state_t *state, uint32_t now_ms);
preboot_choice_t preboot_state_timeout_choice(const preboot_state_t *state);
int preboot_touch_choice(int y, int height);
void preboot_touch_axis_range(int size, bool declared, int lo, int hi, int *out_min, int *out_max);
bool preboot_input_is_key_device(const char *name);

// Rockbox launch path helpers (host-testable): the source binary inside the
// card's .rockbox and the /tmp copy it is normally staged at; and the
// LD_LIBRARY_PATH entry pointing at the card's .rockbox libraries.
bool preboot_launch_binary_paths(const char *sd_root, const char *name, char *src, size_t src_size, char *dst,
								 size_t dst_size);
bool preboot_launch_ld_path(const char *sd_root, char *out, size_t size);

// Target entry point. No-op on the host build; on the device shows the menu
// when Rockbox is present and may replace this process with Rockbox.
void preboot_run_if_wanted(void);

#endif
