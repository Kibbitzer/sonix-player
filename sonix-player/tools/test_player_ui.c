// Host harness for PLAN.md P2 player UI rules: Alternate cover corner radius,
// Alternate lyrics cover hiding, and the Standard queue button visibility and
// side-by-side placement with the lyrics search button.

#include <stdbool.h>
#include <stdio.h>

#include "src/gui/nowplaying/player.h"

static int failures;
static int checks;

#define CHECK(cond, ...)                                                                                               \
	do {                                                                                                               \
		checks++;                                                                                                      \
		if (!(cond)) {                                                                                                 \
			if (failures < 40) {                                                                                       \
				fprintf(stderr, "FAIL: ");                                                                             \
				fprintf(stderr, __VA_ARGS__);                                                                          \
				fprintf(stderr, "\n");                                                                                 \
			}                                                                                                          \
			failures++;                                                                                                \
		}                                                                                                              \
	} while (0)

int main(void) {
	// P2.2: soft Alternate corners, proportional on 480 and 320.
	int r480 = player_alt_cover_radius(480);
	int r320 = player_alt_cover_radius(320);
	CHECK(r480 >= 10 && r480 <= 14, "480 radius %d outside 10..14", r480);
	CHECK(r320 >= 7 && r320 <= 10, "320 radius %d outside 7..10", r320);
	CHECK(r320 < r480, "320 radius %d not smaller than 480 radius %d", r320, r480);
	CHECK(player_alt_cover_radius(480) == PLAYER_ALT_COVER_RADIUS, "480 radius not the reference %d", r480);
	CHECK(player_alt_cover_radius(0) == 0 && player_alt_cover_radius(-10) == 0, "zero/negative width radius");

	// P2.1: only Alternate with lyrics up hides the sleeve.
	CHECK(!player_alt_lyrics_hide(false, 0), "lyrics hide with no lyrics");
	CHECK(!player_alt_lyrics_hide(true, 0), "lyrics hide at rest");
	CHECK(!player_alt_lyrics_hide(false, 1000), "lyrics hide outside Alternate");
	CHECK(player_alt_lyrics_hide(true, 1), "lyrics not hidden in Alternate");
	CHECK(player_alt_lyrics_hide(true, 1000), "lyrics not hidden at full progress");

	// P2.3: queue button only in the Standard arrangement and where a queue
	// applies (no live stream, no audiobook).
	CHECK(player_queue_btn_visible(true, false, false), "queue hidden on a normal track");
	CHECK(!player_queue_btn_visible(true, true, false), "queue shown on a live stream");
	CHECK(!player_queue_btn_visible(true, false, true), "queue shown on an audiobook");
	CHECK(!player_queue_btn_visible(false, false, false), "queue shown outside Standard");

	// P2.3: lyrics button shifts the queue button left without overlapping.
	CHECK(player_queue_btn_inset(15, false) == 15, "queue inset without lyrics");
	int inset = player_queue_btn_inset(15, true);
	CHECK(inset == 15 + PLAYER_QUEUE_BTN_SIZE + PLAYER_QUEUE_BTN_GAP, "queue inset with lyrics %d", inset);
	const int widths[] = {480, 320};
	for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
		int w = widths[i];
		int queue_x2 = w - inset;
		int queue_x1 = queue_x2 - PLAYER_QUEUE_BTN_SIZE;
		int lyrics_x1 = w - 14 - 56;
		CHECK(queue_x2 <= lyrics_x1, "%d queue (x1=%d) overlaps lyrics (x1=%d)", w, queue_x1, lyrics_x1);
		CHECK(queue_x1 >= 56 + 14, "%d queue collides with the back button (x1=%d)", w, queue_x1);
	}

	printf("test_player_ui: %d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
