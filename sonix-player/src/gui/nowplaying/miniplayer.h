#ifndef MINIPLAYER_H
#define MINIPLAYER_H

#include <stdbool.h>

#include "src/gui/shell/gui.h"

// The persistent mini-player: a compact bottom bar with the blurred cover,
// the track title and play/pause. It shows while a track is loaded and the Now
// Playing sheet is closed, and gets out of the way for overlays, full-screen
// modes and onboarding. Tap it to reopen the player.
bool miniplayer_enabled(void);
void miniplayer_init(gui_config_t *cfg);

// Re-reads the loaded track and the overlays, and shows or hides the bar. The
// player calls this on open/close, track changes, playback status and cover
// landings; it is also the theme refresh callback.
void miniplayer_refresh(void);

bool miniplayer_is_visible(void);

// Extra bottom padding pages add to their scroll containers so the last row
// clears the bar while it is up (zero when hidden).
int miniplayer_inset_h(void);

// Attaches a scroll container to the inset. The base padding is read when it is
// attached; miniplayer_scroll_set_base() updates it for pages whose base
// padding changes at runtime (selection mode, for one).
void miniplayer_attach_scroll(lv_obj_t *obj);
void miniplayer_scroll_set_base(lv_obj_t *obj, int base);

// Drops the borrowed backdrop picture. Registered with the player as a cover
// release callback, so the image never draws from a freed buffer.
void miniplayer_cover_release(void);

#endif /* MINIPLAYER_H */
