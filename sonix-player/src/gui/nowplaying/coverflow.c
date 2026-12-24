#include "coverflow.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/gui/nowplaying/cover.h"
#include "src/gui/nowplaying/coverloader.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/icons.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/shell/scrolltext.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/gui/shell/topbar.h"
#include "src/system/core/config.h"
#include "src/system/playback/device_state.h"
#include "src/system/core/lang.h"
#include "src/system/library/library.h"
#include "src/system/playback/playlist.h"
#include "src/system/core/utils.h"

// ---------------------------------------------------------------------------
// The crate
//
// A column of records seen from the front. The one in the middle faces the
// viewer; the ones above and below are turned away from it, so each shows its
// outer edge nearer and its inner edge -- the one towards the middle --
// further. The inner edges converge and everything runs back towards a point
// behind the middle record.
//
// The turn is a projection, and it is continuous. A square tilted away from a
// camera does not project to a shorter square: the far edge is narrower than
// the near one, so the outline is a trapezoid, and the picture inside crowds
// towards the far edge. LVGL cannot draw that -- its transforms are affine, and
// no affine map narrows one edge against another -- so every frame of a drag
// works one out per pixel.
//
// The per-frame cost is bounded and constant. Only two records are ever part
// way through their turn -- the two either side of the middle, since anything a
// whole place away is already turned as far as it goes -- and their two heights
// always add up to the same number, so the work is exactly
//
//     CF_MID_W * (CF_MID_W + CF_LEAN_H)
//
// however fast the column is moving, and nothing at all when it is still. It
// also only happens while a finger is down.
//
// What gets turned is not the cover but the RECORD: a square built once per
// place, holding the card and, on it, the artwork -- or the album glyph when
// there is none. So the container turns with the picture, the glyph turns with
// the card, and a place whose cover has not arrived shows a record with nothing
// printed on it rather than somebody else's sleeve.
// ---------------------------------------------------------------------------

// Two records above the middle and two below are what fits. The column is
// walked through the positions in between, so one extra place is carried: at
// any moment one of the six is off an edge.
#define CF_BEFORE 2
#define CF_SLOTS 6

// The record: the size a square is decoded, built and drawn at.
#define CF_MID_W 210

// The height a fully turned record comes out at, and how wide its far edge is
// as a percentage of its near one. Together they are the angle.
#define CF_LEAN_H 90
#define CF_FAR_PCT 62

// Horizontal only (R4/R5.1): a larger frontal focus card and classic Cover
// Flow sides -- upright vertical cards turned only about the vertical Y axis,
// near edge taller, far edge shorter and darker. The vertical column keeps
// CF_MID_W/CF_LEAN_H and CF_PITCH_* untouched; CF_MID_W stays the decode/face
// size, so the 240 px focus is an upscale of the 210 px face, never a bigger
// decode.
#define CF_H_FOCUS_W 240
#define CF_H_SIDE_NEAR 166 // near-edge height at |d| in [1, 2)
#define CF_H_SIDE_FAR 138	 // near-edge height at |d| >= 2
#define CF_H_PITCH_NEAR 90 // centre to centre, middle -> next place
#define CF_H_PITCH_FAR 64	 // between two places further out
#define CF_H_ANGLE_NEAR_DEG 60 // Y angle of the near side tier
#define CF_H_ANGLE_FAR_DEG 72	 // Y angle of the far side tier
#define CF_H_ANGLE_STEP_DEG 2	 // quantisation of the central transition
#define CF_H_PERSP_K 150		 // far-edge height loss per 256 * sin(angle)
#define CF_H_WARP_W_MIN_Q8 64	 // width floor, Q8: card width runs from the
								 // full size at 0 degrees linearly with
								 // cos(angle) down to this at 90 degrees, so
								 // a turned card foreshortens like a real
								 // Y-rotation instead of staying near square
#define CF_H_REFL_Q8 90			 // reflection height below a card, Q8 of the
								 // card size (90/256, about 35%)
#define CF_H_REFL_OPA 112		 // alpha of the first reflection row, of 256,
								 // falling linearly to nothing at its foot
#define CF_H_MARGIN 3			 // bbox safety margin for the antialiased edge
// The largest warped bounding box a place of each kind can ever need, with
// CF_H_MARGIN included on every side and the reflection below the card
// included in the height. Horizontal warp buffers are sized from these; the
// central pair can still be part way through the focus transition.
#define CF_H_MID_OUT 330
#define CF_H_NEAR_OUT 230
#define CF_H_FAR_OUT 192
#define CF_H_MAX_OUT CF_H_MID_OUT
#define CF_H_MAX_W_OUT 248 // widest warped card (the focus, plus margins)

// How much of the colour survives at the far edge, out of 256, and how the
// light falls off on the way there.
//
// The fall is a square root of the distance rather than the distance itself,
// which keeps the near two thirds close to full colour and puts nearly all the
// darkening in the last strip, where the surface really is turning away. A
// straight-line fall to a darker far edge reads as dirt instead: a third of
// every record smeared uniformly grey, with no sense of anything being lit.
#define CF_FAR_SHADE 178

// How far apart the places are, centre to centre. Less than the middle record
// is tall on purpose: the record beside it tucks behind it, which is what gives
// the column a front and a back instead of a stack of tiles.
#define CF_PITCH_NEAR 118 // between the middle and the place next to it
#define CF_PITCH_FAR 86   // between two turned places further out

// How far the finger travels to move the column by one record.
#define CF_STEP_PX 96

// The travel that separates a tap from a drag.
#define CF_DRAG_COMMIT_PX 8

// The throw: a release carries on at the speed the finger had, slowing to a
// stop, and settles on whichever record it ended nearest.
#define CF_FLING_MS 260
#define CF_SETTLE_MS 220
#define CF_FLING_MAX_PLACES 6

// The band at the bottom of the Musica page the opening pull has to start in,
// and the travel that hands the sheet over to the finger.
#define CF_EDGE_H 56
#define CF_EDGE_COMMIT_PX 12

// The grip at the top: how far down it sits and how big a target it is.
#define CF_BAR_TOP 2
#define CF_BAR_HIT_W 180
#define CF_BAR_HIT_H 46

// The slide, when the finger lets go part way.
#define CF_SHEET_MS 260

// The turn, and the card behind the record.
#define CF_FLIP_MS 130
#define CF_BACK_W 380
#define CF_BACK_PAD 18
#define CF_BACK_BODY_W (CF_BACK_W - 2 * CF_BACK_PAD)
#define CF_BACK_H_MIN 120
#define CF_BACK_LIST_MAX 400
#define CF_BACK_ROW_H 50
#define CF_BACK_ROWS 64
#define CF_BACK_RADIUS 16

// The scroll position is kept in 16.16 of a place, so a drag moves the column
// by fractions of a record and every record's angle moves with it.
#define CF_ONE 65536

// The light the record in the middle throws.
//
// Not LVGL's box shadow, for two reasons.
//
// The first is where it stops. A box shadow reaches about half its blur plus
// its spread and then ends -- the fall is close enough to a straight line that
// the last step to nothing is a visible ring.
//
// The second is banding. The panel is RGB565, so a long ramp of one colour over
// artwork crosses a quantisation step every few pixels and each of those steps
// is a contour line. Nothing in a style can dither that, because nothing in a
// style knows where the pixel is.
//
// So the halo is painted here instead: one 8-bit alpha map, whose colour comes
// from the image's recolour and therefore still changes per album without the
// map being repainted, with a cubic fall to exactly nothing and an ordered
// dither of a few levels laid over it. An A8 image with no transform and no
// clipping radius is drawn by LVGL as a plain mask blend -- the same work a box
// shadow does, without the blur.
//
// It is painted around a rectangle sitting inside the record, so the light
// clears the sleeve on every side; with no vertical offset it rings the sleeve
// instead of pooling under it. That rectangle follows the record's height,
// which shrinks as the record turns, so a sleeve seen at an angle throws a
// flatter light than one facing the front.
#define CF_GLOW_INSET 12
#define CF_GLOW_MIN_H 10
#define CF_GLOW_RADIUS 20
#define CF_GLOW_REACH 52 // how far past the caster the light still reaches
#define CF_GLOW_OPA 210	 // and how strong it is against the caster's own edge

// How many levels of alpha the dither moves a pixel by, either way. An RGB565
// step over artwork is worth some eight to ten levels of alpha, so half of one
// is enough to break a contour and little enough not to read as noise.
#define CF_GLOW_DITHER 5

#define CF_GLOW_MAX_W (CF_MID_W - 2 * CF_GLOW_INSET + 2 * CF_GLOW_REACH)
#define CF_GLOW_MAX_H CF_GLOW_MAX_W
// The horizontal focus is wider than the face, so its halo caster is too.
#define CF_H_GLOW_MAX_W (CF_H_FOCUS_W - 2 * CF_GLOW_INSET + 2 * CF_GLOW_REACH)

typedef struct {
	lv_obj_t *image;         // the record: the only object a place has
	lv_image_dsc_t warp_dsc; // points at `warp`
	uint8_t *face;           // the square that gets turned: card + artwork or glyph
	uint8_t *warp;           // the turned copy, RGB565A8
	int warp_max_h;          // how tall this place's turned copy can ever be
	int warp_h;              // how tall it is now, -1 for nothing drawn yet
	int out_w, out_h;        // horizontal: size of the CARD copy now in `warp`
	int refl_ext;            // horizontal: rows the copy extends below the card
							 // bbox (its reflection), 0 when there is none
	int h_size;              // horizontal cache key: quantised near-edge height
	int h_angle;             // horizontal cache key: quantised signed Y angle, 1/16 deg
	bool h_plain;            // horizontal cache key: frontal card, not a warped one
	int index;               // the album it is bound to, -1 for none
	bool requested;
	bool settled; // the worker has answered, one way or the other
	bool has_cover;
	uint32_t tone; // the sleeve's dominant colour, for the glow under the middle
} cf_slot_t;

static cf_slot_t slots[CF_SLOTS];
static lv_obj_t *sheet; // the page itself, which slides in from the bottom edge
static lv_obj_t *viewport;
static lv_obj_t *bar_hit;
static lv_obj_t *title_label;
static lv_obj_t *empty_label;
static lv_timer_t *poll_timer;
// The coverloader slot last put in front of the queue, so a scroll only calls
// coverloader_prioritize when the nearest record changes.
static int priority_id = -1;

// The back of the record: the track list a tap on the middle cover turns it
// around to show.
static lv_obj_t *back_veil;
static lv_obj_t *back_card;
static lv_obj_t *back_body;
static lv_obj_t *back_title;
static char back_album[256]; // the name as the library spells it, not as the title shows it
static lv_obj_t *back_sub;
static lv_obj_t *back_list;
static library_index_t *back_ix;
static int back_count;
static bool flipped;
static bool flipping;

static library_index_t *albums;
static int album_count;
static int32_t scroll;
static int32_t scroll_max;
static int centre;
static int mid_x;
static int mid_y;
static int viewport_h; // set in coverflow_init(): where a reflection must fit
static lv_obj_t *glow_obj;
static lv_image_dsc_t glow_dsc;
static uint8_t *glow_map; // the alpha map, glow_stride wide whatever is drawn in it
static int glow_map_w = -1, glow_map_h = -1; // the caster it was painted for
static int glow_stride = CF_GLOW_MAX_W;		 // stride of the current allocation
static bool glow_big;						 // allocated at the horizontal size
// Filled in as the places are laid out: the record nearest the middle wins.
static int32_t glow_best;
static int glow_bottom;
static int glow_height;
static uint32_t glow_tone;
static int sheet_h;
static bool sheet_open;
static bool sheet_ready; // the buffers are allocated and the album list is open

static bool enabled;
static bool enabled_loaded;
static bool horizontal;
static bool horizontal_loaded;

// One window of album names and paths around the middle, so drawing the crate
// does not go to the database for every place every time.
#define CF_WINDOW 16
typedef struct {
	char name[192];
	char path[512];
	bool has_path;
} cf_row_t;
static cf_row_t window_rows[CF_WINDOW];
static int window_first = -1;
static int window_count;

static void relayout(void);
static void sheet_park(void);
static void flip_close(bool animate);
static void stack_place_order(void);
static bool warps_resize(bool was_horizontal);

// At most one read from the thumbnail database per pass over the places: see
// the note in slot_bind().
static bool shortcut_taken;

// ---------------------------------------------------------------------------
// the setting
// ---------------------------------------------------------------------------

bool coverflow_enabled(void) {
	if (!enabled_loaded) {
		enabled_loaded = true;
		enabled = config_get_int("library", "coverflow", 0) != 0;
	}
	return enabled;
}

void coverflow_set_enabled(bool on) {
	if (coverflow_enabled() == on) {
		return;
	}
	enabled = on;
	config_set_int("library", "coverflow", on ? 1 : 0);
	config_save();
}

bool coverflow_horizontal(void) {
	if (!horizontal_loaded) {
		horizontal_loaded = true;
		horizontal = config_get_int("library", "coverflow_horizontal", 0) != 0;
	}
	return horizontal;
}

void coverflow_set_horizontal(bool on) {
	if (coverflow_horizontal() == on) {
		return;
	}
	bool was = horizontal;
	horizontal = on;
	if (sheet_ready) {
		// The warp buffers differ between the modes (the horizontal sides do
		// not fit the vertical allocations): resize them before anything
		// redraws in the new mode, flip_close included. A failed allocation
		// leaves the old buffers valid, so the old orientation stays.
		if (!warps_resize(was)) {
			horizontal = was;
			return;
		}
	}
	config_set_int("library", "coverflow_horizontal", on ? 1 : 0);
	config_save();
	if (!sheet_ready) {
		return;
	}
	if (flipped || flipping) {
		flip_close(false);
	}
	for (int i = 0; i < CF_SLOTS; i++) {
		slots[i].warp_h = -1;
		slots[i].refl_ext = 0;
	}
	relayout();
	if (!on) {
		stack_place_order(); // back to the one stacking the column was built with
	}
}

// ---------------------------------------------------------------------------
// The projection
//
// For a square standing at an angle about a horizontal axis: call t the
// distance down the finished bitmap, 0 at the near edge and 1 at the far one,
// and s the ratio of the far edge's width to the near one. The plane's depth
// grows evenly across the record but not across the screen, and dividing by it
// gives both numbers this needs:
//
//     denom = (1 - t) + t*s      how wide this row is, as a fraction of the
//                                near edge. Linear, because the sloping sides
//                                of a projected square are still straight lines.
//
//     v     = t*s / denom        which row of the source shows here. NOT t:
//                                that division is the perspective, the reason
//                                the far half of the record carries more of the
//                                picture than the near half.
//
// A plain squeeze is this with s fixed at 1.
//
// The angle is not quantised: `height` comes straight from how far the place is
// from the middle, and everything else follows from it. Fixed point 16.16, and
// 64-bit only in the per-row arithmetic -- sixty to two hundred rows, not per
// pixel.
// ---------------------------------------------------------------------------

// The far edge that goes with a height, in 16.16 of the near edge: one number
// decides the whole shape.
//
// In 16.16 and not in percent. Percent has only thirty-nine values between
// facing the viewer and fully turned, over a hundred and twenty heights, so the
// far edge moved three pixels at a time and stood still in between -- which is
// visible as a stutter at exactly the moment a record comes round to the front.
static int32_t height_to_far(int height) {
	int turn = CF_MID_W - height; // 0 flat, CF_MID_W - CF_LEAN_H fully turned
	int span = CF_MID_W - CF_LEAN_H;
	int32_t full = (int32_t)(((int64_t)CF_FAR_PCT << 16) / 100);
	return 65536 - (int32_t)(((int64_t)(65536 - full) * turn) / span);
}

// Turns `src` (a CF_MID_W square, RGB565) into a trapezoid `height` tall in
// `dst` (RGB565A8: the colour map followed by the alpha map, the alpha stride
// half the colour one -- which is what LVGL assumes, see lv_draw_sw_img.c).
//
// `near_bottom` tells the two sides apart. A record BELOW the middle leans back
// with its bottom edge nearest, so the table is walked backwards -- and the
// picture is read backwards with it, or the record comes out upside down.
// Square root in 16.16, by halving the interval. Sixteen turns, no floating
// point, and it runs once per row and not once per pixel.
static int32_t isqrt16(int32_t x) {
	if (x <= 0) {
		return 0;
	}
	int32_t lo = 0, hi = 65536;
	while (lo < hi) {
		int32_t mid = (lo + hi + 1) >> 1;
		if ((int64_t)mid * mid <= ((int64_t)x << 16)) {
			lo = mid;
		} else {
			hi = mid - 1;
		}
	}
	return lo;
}

static void warp_square(const uint16_t *src, int height, bool near_bottom, uint8_t *dst) {
	const int W = CF_MID_W;
	size_t rgb_bytes = (size_t)W * height * 2;
	const int32_t s = height_to_far(height);

	for (int y = 0; y < height; y++) {
		// The centre of the row, not its top edge: sampling the edge shifts the
		// whole picture up by half a row and loses the last one.
		int row_in_table = near_bottom ? height - 1 - y : y;
		int32_t t = (int32_t)(((int64_t)(2 * row_in_table + 1) << 16) / (2 * height));
		int32_t ts = (int32_t)(((int64_t)t * s) >> 16);
		int32_t denom = (65536 - t) + ts;
		int32_t v = (int32_t)(((int64_t)ts << 16) / denom);
		if (near_bottom) {
			v = 65536 - v;
		}
		// Brightness follows the width, so it fades at the rate the projection
		// narrows rather than at a rate of its own -- but through a square root,
		// so the near part of the record keeps its colour and the fall is
		// gathered at the far edge. A record facing the viewer has no far edge
		// to fade towards, and dividing by the span between the two edges would
		// be dividing by nothing: it keeps all its colour.
		int32_t span = 65536 - s;
		unsigned shade = 256u;
		if (span > 0) {
			int32_t lit = (int32_t)(((int64_t)(denom - s) << 16) / span); // 0 far, 65536 near
			if (lit < 0) {
				lit = 0;
			}
			shade = (unsigned)(CF_FAR_SHADE + (int)(((int64_t)(256 - CF_FAR_SHADE) * isqrt16(lit)) >> 16));
		}

		// The width in sixteenths of a pixel, so the two sloping sides land on
		// a fraction of a pixel and are drawn as one. Rounded to whole pixels
		// they were a staircase, and a staircase is what a leaning record must
		// not have: it is the one edge the eye follows all the way down.
		int32_t width16 = (int32_t)(((int64_t)W * denom) >> 12); // 16ths
		int width = (int)(width16 >> 4);
		if (width < 1) {
			width = 1;
			width16 = 16;
		}
		// What is left over after the whole pixels, split between the two sides:
		// the row overhangs by half of it at each end, not by all of it at both.
		int edge = (int)(width16 & 15);
		int x0 = (W - width) / 2;
		int line = (int)(((int64_t)v * W) >> 16);
		if (line < 0) {
			line = 0;
		} else if (line >= W) {
			line = W - 1;
		}

		const uint16_t *srow = src + (size_t)line * W;
		uint16_t *drgb = (uint16_t *)dst + (size_t)y * W;
		uint8_t *dalpha = dst + rgb_bytes + (size_t)y * W;

		// The alpha of a row is one run of solid between two runs of nothing:
		// three memsets, rather than a store per pixel inside the tight loop.
		if (x0) {
			memset(dalpha, 0, (size_t)x0);
		}
		memset(dalpha + x0, 0xFF, (size_t)width);
		if (W - x0 - width > 0) {
			memset(dalpha + x0 + width, 0, (size_t)(W - x0 - width));
		}

		// And the fraction of a pixel the row overhangs by, one on each side.
		// This is the whole of the antialiasing: the sides of the trapezoid move
		// by less than a pixel per row, so without it they climb in visible
		// steps of three or four rows at a time.
		uint8_t soft = (uint8_t)(edge * 255 / 32);
		if (soft) {
			if (x0 > 0) {
				dalpha[x0 - 1] = soft;
			}
			if (x0 + width < W) {
				dalpha[x0 + width] = soft;
			}
		}

		// Across the row the picture is stretched to the width this row projects
		// to: the division by depth has already been done, once, in picking that
		// width and that source row.
		int32_t step = (int32_t)(((int64_t)W << 16) / width);
		int32_t u = step / 2;
		uint16_t *d = drgb + x0;
		for (int x = 0; x < width; x++) {
			int sx = u >> 16;
			u += step;
			if (sx >= W) {
				sx = W - 1;
			}
			uint16_t c = srow[sx];
			unsigned r = (((c >> 11) & 0x1Fu) * shade) >> 8;
			unsigned g = (((c >> 5) & 0x3Fu) * shade) >> 8;
			unsigned b = ((c & 0x1Fu) * shade) >> 8;
			d[x] = (uint16_t)((r << 11) | (g << 5) | b);
		}

		// The two soft pixels take the colour of the one beside them: their
		// alpha is what draws the edge, and a black pixel under it would put a
		// dark fringe all the way down both sides.
		if (soft) {
			if (x0 > 0) {
				drgb[x0 - 1] = d[0];
			}
			if (x0 + width < W) {
				drgb[x0 + width] = d[width - 1];
			}
		}
	}
}

// ---------------------------------------------------------------------------
// The face of a record
//
// Built once per place per album: the card, and on it either the artwork or the
// album glyph. Everything the crate draws goes through here, so whatever a
// place is showing is turned by the same arithmetic -- there is no object
// standing in front of the projection, staying flat.
// ---------------------------------------------------------------------------

static uint16_t rgb565_of(lv_color_t c) {
	return (uint16_t)(((c.red & 0xF8) << 8) | ((c.green & 0xFC) << 3) | (c.blue >> 3));
}

static void face_fill(uint16_t *face, lv_color_t colour) {
	uint16_t c = rgb565_of(colour);
	int n = CF_MID_W * CF_MID_W;
	for (int i = 0; i < n; i++) {
		face[i] = c;
	}
}

// Lays an ARGB8888 glyph (which is what every icon in this player is) over the
// card, tinted, with its own alpha.
//
// Drawn at its own size, one pixel to one pixel. The glyph handed in must be
// rasterised at the size it is drawn at (icon_album_big): enlarging a small
// icon to fill a 210 px record puts a staircase on every curve.
static void face_draw_glyph(uint16_t *face, const lv_image_dsc_t *glyph, lv_color_t tint, unsigned opa) {
	int gw = (int)glyph->header.w;
	int gh = (int)glyph->header.h;
	if (gw <= 0 || gh <= 0 || gw > CF_MID_W || gh > CF_MID_W) {
		return;
	}
	int ox = (CF_MID_W - gw) / 2;
	int oy = (CF_MID_W - gh) / 2;
	unsigned tr = tint.red, tg = tint.green, tb = tint.blue;

	for (int y = 0; y < gh; y++) {
		const uint8_t *srow = glyph->data + (size_t)y * glyph->header.stride;
		uint16_t *drow = face + (size_t)(oy + y) * CF_MID_W + ox;
		for (int x = 0; x < gw; x++) {
			unsigned a = srow[x * 4 + 3] * opa / 255;
			if (!a) {
				continue;
			}
			uint16_t c = drow[x];
			unsigned r = ((c >> 11) & 0x1F) << 3;
			unsigned g = ((c >> 5) & 0x3F) << 2;
			unsigned b = (c & 0x1F) << 3;
			r = (tr * a + r * (255 - a)) / 255;
			g = (tg * a + g * (255 - a)) / 255;
			b = (tb * a + b * (255 - a)) / 255;
			drow[x] = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
		}
	}
}

// The artwork, centred on the card. Whatever size it came back at: a sleeve
// that is not square keeps its shape and the card shows around it, which is
// what a record with a smaller label printed on it looks like.
static void face_draw_cover(uint16_t *face, const cover_image_t *cover) {
	int w = (int)cover->dsc.header.w;
	int h = (int)cover->dsc.header.h;
	if (!cover->pixels || w <= 0 || h <= 0) {
		return;
	}
	int stride = (int)cover->dsc.header.stride / 2;
	int ox = (CF_MID_W - w) / 2;
	int oy = (CF_MID_W - h) / 2;
	int x0 = ox < 0 ? -ox : 0;
	int y0 = oy < 0 ? -oy : 0;
	int x1 = ox + w > CF_MID_W ? CF_MID_W - ox : w;
	int y1 = oy + h > CF_MID_W ? CF_MID_W - oy : h;

	for (int y = y0; y < y1; y++) {
		const uint16_t *srow = (const uint16_t *)cover->pixels + (size_t)y * stride;
		uint16_t *drow = face + (size_t)(oy + y) * CF_MID_W + ox;
		memcpy(drow + x0, srow + x0, (size_t)(x1 - x0) * 2);
	}
}

// The record with its sleeve printed on it. The cover is not kept afterwards:
// what the crate draws from is the face.
static void face_paint(cf_slot_t *slot, const cover_image_t *cover) {
	if (!slot->face) {
		return;
	}
	face_fill((uint16_t *)slot->face, theme()->surface);
	face_draw_cover((uint16_t *)slot->face, cover);
	// The glow takes the sleeve's accent first -- the same vivid, contrast-
	// normalised colour the player derives from it (R5.3), and a free answer
	// when the loader already worked it out -- and falls back to the plain
	// dominant tone for a grey sleeve, which has no accent to give. Zero, when
	// there is no picture at all, still leaves place_glow() to the theme accent.
	slot->tone = cover_accent_of(cover);
	if (!slot->tone) {
		slot->tone = cover_dominant_tone(cover);
	}
	slot->has_cover = true;
	slot->warp_h = -1; // the turned copy is out of date
}

// The empty record: the card and the album glyph, and nothing else.
static void face_reset(cf_slot_t *slot) {
	if (!slot->face) {
		return;
	}
	face_fill((uint16_t *)slot->face, theme()->surface);
	face_draw_glyph((uint16_t *)slot->face, &icon_album_big, theme()->text_secondary, 90);
	slot->tone = 0; // no sleeve, no colour: the glow falls back to the accent
	slot->has_cover = false;
	slot->warp_h = -1; // the turned copy is out of date
}

// ---------------------------------------------------------------------------
// the album window
// ---------------------------------------------------------------------------

typedef struct {
	int written;
} fill_t;

static bool window_fill_cb(const char *name, const char *path, const char *artist, void *user) {
	(void)artist;
	fill_t *fill = user;
	if (fill->written >= CF_WINDOW) {
		return false;
	}
	cf_row_t *row = &window_rows[fill->written++];
	snprintf(row->name, sizeof(row->name), "%s", name ? name : "");
	row->has_path = path && path[0];
	snprintf(row->path, sizeof(row->path), "%s", row->has_path ? path : "");
	return true;
}

// Makes sure `index` is inside the cached window, re-reading it if not. A
// screenful at a time rather than a row at a time: the crate is walked, so the
// next read is nearly always the one after this.
static void window_cover(int index) {
	if (!albums || album_count <= 0) {
		window_first = -1;
		window_count = 0;
		return;
	}
	if (window_first >= 0 && index >= window_first && index < window_first + window_count) {
		return;
	}

	int first = index - CF_WINDOW / 2;
	if (first + CF_WINDOW > album_count) {
		first = album_count - CF_WINDOW;
	}
	if (first < 0) {
		first = 0;
	}

	fill_t fill = {0};
	library_index_window(albums, first, CF_WINDOW, window_fill_cb, &fill);
	window_first = fill.written > 0 ? first : -1;
	window_count = fill.written;
}

static const cf_row_t *album_at(int index) {
	if (index < 0 || index >= album_count) {
		return NULL;
	}
	window_cover(index);
	if (window_first < 0 || index < window_first || index >= window_first + window_count) {
		return NULL;
	}
	return &window_rows[index - window_first];
}

// ---------------------------------------------------------------------------
// the places
// ---------------------------------------------------------------------------

static int slot_id(int i) { return COVERLOADER_COVERFLOW_BASE + i; }

// Where the middle of a place sits, as an offset along the carousel. `d` is
// 16.16 places and may be anything in between. The vertical column and the
// horizontal row differ only in the two pitches.
static int place_offset_pitch(int32_t d, int pitch_near, int pitch_far) {
	int32_t away = d < 0 ? -d : d;
	int32_t near_part = away > CF_ONE ? CF_ONE : away;
	int32_t far_part = away > CF_ONE ? away - CF_ONE : 0;
	int32_t px = (int32_t)(((int64_t)near_part * pitch_near + (int64_t)far_part * pitch_far) >> 16);
	return d < 0 ? -px : px;
}

static int place_offset(int32_t d) { return place_offset_pitch(d, CF_PITCH_NEAR, CF_PITCH_FAR); }
static int place_offset_h(int32_t d) { return place_offset_pitch(d, CF_H_PITCH_NEAR, CF_H_PITCH_FAR); }

// How tall or wide a place this far from the middle is drawn: full size facing
// the viewer, `far` once it is a whole place away, and every value in between.
static int place_span(int32_t d, int far) {
	int32_t away = d < 0 ? -d : d;
	if (away > CF_ONE) {
		away = CF_ONE;
	}
	return CF_MID_W - (int)(((int64_t)away * (CF_MID_W - far)) >> 16);
}

static int place_height(int32_t d) { return place_span(d, CF_LEAN_H); }

// Horizontal nominal size, kept continuous for the glow caster: the focus,
// then the near side, then the far side, interpolated over the first two
// places out.
static int place_width_h(int32_t d) {
	int32_t away = d < 0 ? -d : d;
	if (away <= CF_ONE) {
		return CF_H_FOCUS_W - (int)(((int64_t)away * (CF_H_FOCUS_W - CF_H_SIDE_NEAR)) >> 16);
	}
	if (away <= 2 * CF_ONE) {
		return CF_H_SIDE_NEAR - (int)(((int64_t)(away - CF_ONE) * (CF_H_SIDE_NEAR - CF_H_SIDE_FAR)) >> 16);
	}
	return CF_H_SIDE_FAR;
}

// Horizontal geometry for the Y-axis projection. Only the central transition
// (|d| < 1) moves with fractional d, and it is quantised in CF_H_ANGLE_STEP_DEG
// steps; the side tiers are fixed, so during a drag at most the two slots
// crossing the middle change geometry. The signed angle picks the mirror:
// left places (negative) have their near edge on the left, right places
// (positive) on the right -- the outer edge on both sides, which is the
// classic concave Cover Flow: the row troughs towards the focus instead of
// bulging towards the viewer.
typedef struct {
	int size;    // near-edge height in px (also the source face's scale)
	int angle_q; // signed Y angle, 1/16 degree, quantised
	bool plain;  // frontal, no warp (scale_face only)
} cf_hgeom_t;

static cf_hgeom_t h_geom_of(int32_t d) {
	int32_t away = d < 0 ? -d : d;
	const int steps = CF_H_ANGLE_NEAR_DEG / CF_H_ANGLE_STEP_DEG;
	int q;
	if (away <= CF_ONE) {
		q = (int)(((int64_t)away * steps + (CF_ONE / 2)) >> 16);
	} else if (away < 2 * CF_ONE) {
		q = steps;
	} else {
		cf_hgeom_t g = {CF_H_SIDE_FAR, CF_H_ANGLE_FAR_DEG * 16, false};
		if (d < 0) {
			g.angle_q = -g.angle_q;
		}
		return g;
	}
	if (q < 0) {
		q = 0;
	} else if (q > steps) {
		q = steps;
	}
	cf_hgeom_t g;
	if (q == 0) {
		g.size = CF_H_FOCUS_W;
	} else if (q == steps) {
		g.size = CF_H_SIDE_NEAR;
	} else {
		int sz = CF_H_FOCUS_W - (int)(((int64_t)q * (CF_H_FOCUS_W - CF_H_SIDE_NEAR) + steps / 2) / steps);
		sz = ((sz + 2) >> 2) << 2; // 4 px steps
		if (sz < CF_H_SIDE_NEAR) {
			sz = CF_H_SIDE_NEAR;
		} else if (sz > CF_H_FOCUS_W) {
			sz = CF_H_FOCUS_W;
		}
		g.size = sz;
	}
	g.angle_q = q * CF_H_ANGLE_STEP_DEG * 16;
	if (d < 0) {
		g.angle_q = -g.angle_q;
	}
	g.plain = g.angle_q == 0;
	return g;
}

// The tallest a place can ever be drawn. Only the two either side of the middle
// come round to facing the viewer; the rest are always turned as far as they
// go, and their turned copy is a third of the size.
static int slot_max_height(int i) {
	int away = i <= CF_BEFORE ? CF_BEFORE - i : i - CF_BEFORE - 1;
	return away == 0 ? CF_MID_W : CF_LEAN_H;
}

// The largest horizontal copy a place can ever hold, by the range of places
// it can be in: the middle pair come round to the 240 px focus, the next
// pair only ever reach the near side, the outer pair only the far side.
static int slot_h_max_out(int i) {
	if (i == CF_BEFORE || i == CF_BEFORE + 1) {
		return CF_H_MID_OUT;
	}
	int away = i < CF_BEFORE ? CF_BEFORE - i : i - CF_BEFORE - 1;
	return away == 1 ? CF_H_NEAR_OUT : CF_H_FAR_OUT;
}

// How tall a place's reflection is: CF_H_REFL_Q8 of its card size, clipped
// so the reflection's foot stays inside the viewport (the card is centred on
// mid_y, so its foot sits at mid_y + size/2, plus a couple of pixels of
// slack where the fade has already reached nothing). A viewport too short
// for even a stub of a reflection gets none rather than one cut off at the
// edge. Pure function of the quantised size, so the warp cache key stands.
static int h_refl_h(int size) {
	int refl = (size * CF_H_REFL_Q8) >> 8;
	int below = viewport_h - (mid_y + size / 2) - 2;
	if (below <= 8) {
		return 0;
	}
	return refl < below ? refl : below;
}

// Bytes of `warp` for a place, in either mode. The vertical size is the one
// the column has always had; the horizontal copy is RGB565A8 over its
// rotated bounding box (the frontal focus uses only part of it).
static size_t warp_bytes_for(int i, bool horiz) {
	if (!horiz) {
		return (size_t)CF_MID_W * slot_max_height(i) * 3;
	}
	size_t mo = (size_t)slot_h_max_out(i);
	return mo * mo * 3;
}

// Frees every warp buffer at the size the old mode allocated it with and asks
// for the new mode's size. Allocates all six before touching the old ones, so
// a failed big_alloc leaves the previous mode intact and returns false; the
// caller keeps the old orientation rather than drawing into null pointers.
static bool warps_resize(bool was_horizontal) {
	uint8_t *fresh[CF_SLOTS] = {0};
	for (int i = 0; i < CF_SLOTS; i++) {
		fresh[i] = big_alloc(warp_bytes_for(i, coverflow_horizontal()));
		if (!fresh[i]) {
			for (int k = 0; k < i; k++) {
				big_free(fresh[k], warp_bytes_for(k, coverflow_horizontal()));
			}
			return false;
		}
	}
	for (int i = 0; i < CF_SLOTS; i++) {
		cf_slot_t *slot = &slots[i];
		lv_image_set_src(slot->image, NULL);
		big_free(slot->warp, warp_bytes_for(i, was_horizontal));
		slot->warp = fresh[i];
		slot->warp_h = -1;
		slot->h_size = -1;
		slot->h_angle = 0;
		slot->out_w = slot->out_h = 0;
		slot->refl_ext = 0;
	}
	return true;
}

// One bilinear sample of a face, in 16.16 pixel-index coordinates (0 is the
// centre of the first pixel). Channels are blended in their native 5/6/5
// units, so no round trip through 8 bits is needed.
static uint16_t sample_bilinear(const uint16_t *src, int W, int32_t fx16, int32_t fy16) {
	int32_t max16 = (int32_t)(W - 1) << 16;
	if (fx16 < 0) {
		fx16 = 0;
	} else if (fx16 > max16) {
		fx16 = max16;
	}
	if (fy16 < 0) {
		fy16 = 0;
	} else if (fy16 > max16) {
		fy16 = max16;
	}
	int x0 = fx16 >> 16, y0 = fy16 >> 16;
	int x1 = x0 + 1 < W ? x0 + 1 : x0;
	int y1 = y0 + 1 < W ? y0 + 1 : y0;
	int dx = (int)(fx16 & 0xFFFF), dy = (int)(fy16 & 0xFFFF);
	int px[2] = {x0, x1};
	int py[2] = {y0, y1};
	int wx[2] = {65536 - dx, dx};
	int wy[2] = {65536 - dy, dy};
	unsigned r = 0, g = 0, b = 0;
	for (int j = 0; j < 2; j++) {
		for (int k = 0; k < 2; k++) {
			unsigned w = (unsigned)(((int64_t)wx[k] * wy[j]) >> 16);
			if (!w) {
				continue;
			}
			uint16_t c = src[(size_t)py[j] * W + px[k]];
			r += ((c >> 11) & 0x1Fu) * w;
			g += ((c >> 5) & 0x3Fu) * w;
			b += (c & 0x1Fu) * w;
		}
	}
	r = (r + 32768) >> 16;
	g = (g + 32768) >> 16;
	b = (b + 32768) >> 16;
	if (r > 31) {
		r = 31;
	}
	if (g > 63) {
		g = 63;
	}
	if (b > 31) {
		b = 31;
	}
	return (uint16_t)((r << 11) | (g << 5) | b);
}

// A scaled RGB565 copy of the face, centre-aligned, for the frontal place of
// the horizontal row: at the focus this is a bilinear enlargement of the
// 210 px face to CF_H_FOCUS_W, never a re-decode.
static void scale_face(const uint16_t *src, int size, uint16_t *dst) {
	const int W = CF_MID_W;
	if (size == W) {
		memcpy(dst, src, (size_t)W * W * 2);
		return;
	}
	int32_t step = (int32_t)(((int64_t)W << 16) / size);
	int32_t start = (step >> 1) - 32768;
	for (int y = 0; y < size; y++) {
		int32_t sy = start + (int32_t)y * step;
		uint16_t *drow = dst + (size_t)y * size;
		int32_t sx = start;
		for (int x = 0; x < size; x++) {
			drow[x] = sample_bilinear(src, W, sx, sy);
			sx += step;
		}
	}
}

// Quantised sin/cos in Q8, every CF_H_ANGLE_STEP_DEG (2 degrees) from 0 to 90.
// Keeps the projection free of floating point: a side card is turned about
// the vertical Y axis, so its near edge is tall and its far edge is shorter
// and darker; the top and bottom edges converge while the vertical edges stay
// vertical. Mirroring the sign of the angle swaps which edge is near.
static const uint16_t h_sin_q8[46] = {
	0,	 9,	 18,  27,  36,  44,  53,  62,  71,  79,  88,  96,
	104, 112, 120, 128, 136, 143, 150, 158, 165, 171, 178, 184,
	190, 196, 202, 207, 212, 217, 222, 226, 230, 234, 237, 241,
	243, 246, 248, 250, 252, 254, 255, 255, 256, 256};
static const uint16_t h_cos_q8[46] = {
	256, 256, 255, 255, 254, 252, 250, 248, 246, 243, 241, 237,
	234, 230, 226, 222, 217, 212, 207, 202, 196, 190, 184, 178,
	171, 165, 158, 150, 143, 136, 128, 120, 112, 104, 96,  88,
	79,  71,  62,  53,  44,  36,  27,  18,  9,   0};

// The Y-axis projected copy of a place: the square face of `size` px is
// mapped into a trapezoid `card_w` px wide, with vertical side edges, the
// outer (near) edge `size` tall and lit, and the inner (far) edge towards
// the middle shorter and shaded to CF_FAR_SHADE.
// Written into `dst` as RGB565A8 over the bounding box, with CF_H_MARGIN on
// every side so the antialiased edge is never clipped. The map is fixed point
// with incremental row/column steps: one 32-bit division per column to pick
// the vertical source step and one per column for its start, no division per
// pixel and no 64-bit arithmetic in the loop. Nearest sampling; the focus
// stays on scale_face's bilinear upscale. Below the card the same buffer
// carries its reflection: each column mirrored about its own bottom edge,
// squashed by the same factor into `refl_h` rows (so a shorter far edge gets
// a proportionally shorter reflection and the reflection keeps the card's
// perspective), with the alpha falling linearly to nothing. The reflection
// is copied from the card just written -- the shaded, cropped, antialiased
// card, margins and all -- so it can never disagree with it: a place with no
// sleeve reflects its blank card and glyph exactly as it drew them.
// `*out_h_out` is the CARD bounding box, centred by the caller as before;
// `*refl_ext_out` is how far the copy extends below it (the reflection eats
// into the bottom margin first, which is why it can be `refl_h` rows tall
// while extending the box by less). Returns false, writing nothing, if
// either box would not fit the buffer sized for this place.
static bool warp_side_h(const uint16_t *src, int size, int angle_q, int refl_h, uint8_t *dst, int max_out,
						int *out_w_out, int *out_h_out, int *refl_ext_out) {
	const int W = CF_MID_W;
	const int W8 = W << 8;
	int mag_q = angle_q < 0 ? -angle_q : angle_q;
	int idx = (mag_q + 16) >> 5; // 2-degree table index
	if (idx < 0) {
		idx = 0;
	} else if (idx > 45) {
		idx = 45;
	}
	int sin_q8 = h_sin_q8[idx];
	int cos_q8 = h_cos_q8[idx];
	int ratio_q8 = 256 - ((sin_q8 * CF_H_PERSP_K) >> 8);
	if (ratio_q8 < 96) {
		ratio_q8 = 96;
	}
	int far_h = (size * ratio_q8 + 128) >> 8;
	if (far_h > size) {
		far_h = size;
	}
	// Width foreshortens with the turn: full size facing the viewer, then
	// linearly in cos(angle) down to the CF_H_WARP_W_MIN_Q8 floor. At the
	// near tier (60 degrees) that is 62% of the size, at the far tier (72
	// degrees) 48% -- against the near-square 87%/82% this replaces.
	int w_q8 = CF_H_WARP_W_MIN_Q8 + ((cos_q8 * (256 - CF_H_WARP_W_MIN_Q8)) >> 8);
	int card_w = (size * w_q8 + 128) >> 8;
	if (card_w < 1) {
		card_w = 1;
	}
	if (refl_h < 0) {
		refl_h = 0;
	}
	int out_w = card_w + 2 * CF_H_MARGIN;
	int out_h = size + 2 * CF_H_MARGIN; // the card box; the copy may run past it
	// The reflection starts at each column's own bottom edge, which for the
	// near edge sits CF_H_MARGIN rows above the card box's foot: that much
	// of it lands in the margin already paid for.
	int refl_ext = refl_h > CF_H_MARGIN ? refl_h - CF_H_MARGIN : 0;
	int total_h = out_h + refl_ext;
	if (out_w > max_out || total_h > max_out || out_w > CF_H_MAX_W_OUT || total_h > CF_H_MAX_OUT) {
		return false;
	}
	*out_w_out = out_w;
	*out_h_out = out_h;
	*refl_ext_out = refl_ext;

	// A negative angle is a place left of the middle, a positive one right of
	// it, and the near edge is the OUTER one on both sides: tall and lit, with
	// the inner edge towards the middle receding shorter and darker (above).
	// At angle 0 both edges are `size` tall and unshaded, so the central
	// transition stays continuous through the flip.
	bool near_right = angle_q > 0;
	int hl = near_right ? far_h : size;
	int hr = near_right ? size : far_h;
	int shade_l = near_right ? CF_FAR_SHADE : 256;
	int shade_r = near_right ? 256 : CF_FAR_SHADE;
	const int m = CF_H_MARGIN;

	// Per-column map: vertical span, horizontal source index, edge alpha,
	// shade and the starting source row. Three or four hundred bytes each on
	// the stack; not persistent buffers.
	int16_t y0[CF_H_MAX_W_OUT], y1[CF_H_MAX_W_OUT];
	uint16_t sx_idx[CF_H_MAX_W_OUT], a_h[CF_H_MAX_W_OUT], shade_q8[CF_H_MAX_W_OUT];
	int32_t sy_acc[CF_H_MAX_W_OUT], sy_step[CF_H_MAX_W_OUT];

	int32_t sx_step16 = (int32_t)(((uint32_t)W << 16) / (uint32_t)card_w);
	int32_t sx16 = sx_step16 >> 1;
	int32_t hstep16 = ((hr - hl) * 65536) / card_w;
	int32_t h16 = (hl << 16) + (hstep16 >> 1);
	int32_t shade_step_q8 = ((shade_r - shade_l) << 8) / card_w;
	int32_t shade_acc = (shade_l << 8) + (shade_step_q8 >> 1);

	for (int x = 0; x < out_w; x++) {
		if (x < m || x >= m + card_w) {
			y0[x] = 0;
			y1[x] = -1;
			sx_idx[x] = 0;
			a_h[x] = 0;
			shade_q8[x] = 0;
			sy_acc[x] = 0;
			sy_step[x] = 0;
			continue;
		}
		int32_t sx88 = sx16 >> 8; // source 16.16 -> 8.8
		sx16 += sx_step16;
		if (sx88 < 0) {
			sx88 = 0;
		} else if (sx88 > W8) {
			sx88 = W8;
		}
		int sxi = sx88 >> 8;
		if (sxi >= W) {
			sxi = W - 1;
		}
		sx_idx[x] = (uint16_t)sxi;
		int ah = sx88 < (W8 - sx88) ? (int)sx88 : (int)(W8 - sx88);
		if (ah < 0) {
			ah = 0;
		} else if (ah > 255) {
			ah = 255;
		}
		a_h[x] = (uint16_t)ah;

		int sh = shade_acc >> 8;
		shade_acc += shade_step_q8;
		if (sh < 0) {
			sh = 0;
		} else if (sh > 256) {
			sh = 256;
		}
		shade_q8[x] = (uint16_t)sh;

		int32_t curh = h16;
		h16 += hstep16;
		int32_t top16 = (((int32_t)out_h << 16) - curh) >> 1;
		int yy0 = (top16 + 32767) >> 16;
		if (yy0 < 0) {
			yy0 = 0;
		} else if (yy0 > out_h) {
			yy0 = out_h;
		}
		int yy1 = (top16 + curh - 32768) >> 16;
		if (yy1 >= out_h) {
			yy1 = out_h - 1;
		} else if (yy1 < -1) {
			yy1 = -1;
		}
		if (yy1 < yy0) {
			yy1 = yy0 - 1;
		}
		y0[x] = (int16_t)yy0;
		y1[x] = (int16_t)yy1;
		if (yy1 >= yy0) {
			int32_t delta16 = ((int32_t)yy0 << 16) + 32768 - top16;
			if (delta16 < 0) {
				delta16 = 0;
			} else if (delta16 > 65535) {
				delta16 = 65535;
			}
			// Source rows per output row, 8.8: (W << 8) / height_px,
			// with height in 16.16 folded into the numerator as W << 24.
			uint32_t step88 = ((uint32_t)W << 24) / (uint32_t)curh;
			uint32_t sy0 = ((uint32_t)delta16 * (uint32_t)(W << 8)) / (uint32_t)curh;
			sy_step[x] = (int32_t)step88;
			sy_acc[x] = (int32_t)sy0;
		} else {
			sy_step[x] = 0;
			sy_acc[x] = 0;
		}
	}

	uint16_t *rgb = (uint16_t *)dst;
	uint8_t *alpha = dst + (size_t)out_w * total_h * 2;
	for (int y = 0; y < out_h; y++) {
		uint16_t *drgb = rgb + (size_t)y * out_w;
		uint8_t *da = alpha + (size_t)y * out_w;
		for (int x = 0; x < out_w; x++) {
			if (y < y0[x] || y > y1[x]) {
				drgb[x] = 0;
				da[x] = 0;
				continue;
			}
			int32_t sy = sy_acc[x];
			sy_acc[x] = sy + sy_step[x];
			int32_t dy = sy < (W8 - sy) ? sy : (W8 - sy);
			if (dy < 0) {
				dy = 0;
			}
			int a = dy < (int)a_h[x] ? (int)dy : (int)a_h[x];
			if (a <= 0) {
				drgb[x] = 0;
				da[x] = 0;
				continue;
			}
			if (a > 255) {
				a = 255;
			}
			int syi = sy >> 8;
			if (syi < 0) {
				syi = 0;
			} else if (syi >= W) {
				syi = W - 1;
			}
			uint16_t c = src[(size_t)syi * W + sx_idx[x]];
			unsigned sh = shade_q8[x];
			unsigned r = (((c >> 11) & 0x1Fu) * sh) >> 8;
			unsigned g = (((c >> 5) & 0x3Fu) * sh) >> 8;
			unsigned b = ((c & 0x1Fu) * sh) >> 8;
			drgb[x] = (uint16_t)((r << 11) | (g << 5) | b);
			da[x] = (uint8_t)a;
		}
	}

	// The reflection, copied column by column from the card above: row r
	// below a column's own bottom edge takes the card row the same squash
	// step above that edge, at an alpha falling linearly from CF_H_REFL_OPA
	// to nothing over the column's share of the reflection. Source rows
	// walk backwards by a fixed 16.16 step, one division per warp for the
	// step and one per column for the column's share and fade -- none per
	// pixel. Rows past a column's share, and the extension rows under the
	// margin columns, stay at the zero the card loop (inside the card box)
	// and the clear below (past it) left there, so nothing shows through a
	// margin or past a short far edge.
	if (refl_h > 0) {
		if (refl_ext > 0) {
			memset((uint8_t *)(rgb + (size_t)out_h * out_w), 0, (size_t)refl_ext * out_w * 2);
			memset(alpha + (size_t)out_h * out_w, 0, (size_t)refl_ext * out_w);
		}
		int32_t rstep16 = (int32_t)(((int32_t)size << 16) / refl_h);
		for (int x = 0; x < out_w; x++) {
			int bottom = y1[x];
			int top = y0[x];
			int col_h = bottom - top + 1;
			if (col_h <= 0) {
				continue;
			}
			int refl_col = (refl_h * col_h + size / 2) / size;
			if (refl_col > refl_h) {
				refl_col = refl_h;
			}
			int32_t fade_step = refl_col > 0 ? ((int32_t)CF_H_REFL_OPA << 8) / refl_col : 0;
			int32_t fade_acc = (int32_t)CF_H_REFL_OPA << 8;
			int32_t src_off16 = 0;
			for (int r = 0; r < refl_col; r++) {
				int dy = bottom + 1 + r;
				if (dy >= total_h) {
					break;
				}
				int src_y = bottom - (int)(src_off16 >> 16);
				src_off16 += rstep16;
				if (src_y < top) {
					src_y = top;
				} else if (src_y > bottom) {
					src_y = bottom;
				}
				int fade = (int)(fade_acc >> 8);
				fade_acc -= fade_step;
				if (fade_acc < 0) {
					fade_acc = 0;
				}
				uint16_t *drgb2 = rgb + (size_t)dy * out_w + x;
				uint8_t *da2 = alpha + (size_t)dy * out_w + x;
				const uint16_t *srgb = rgb + (size_t)src_y * out_w + x;
				unsigned sa = alpha[(size_t)src_y * out_w + x];
				*drgb2 = *srgb;
				*da2 = (uint8_t)((sa * (unsigned)fade) >> 8);
			}
		}
	}
	return true;
}

// The reflection for a frontal copy. `dst` already holds the card as RGB565
// rows `size` wide and tall (scale_face's work); this turns the copy into
// RGB565A8 over size + refl_h rows: the card's alpha filled opaque, then
// below it the card mirrored about its bottom edge, squashed into refl_h
// rows by a fixed 16.16 step walked per row, its alpha falling linearly
// from CF_H_REFL_OPA to nothing. Returns refl_h, or 0 for no reflection.
// The caller guarantees the taller box fits this place's buffer.
static int plain_reflection_h(uint8_t *dst, int size, int refl_h) {
	if (refl_h <= 0) {
		return 0;
	}
	int total_h = size + refl_h;
	uint16_t *rgb = (uint16_t *)dst;
	uint8_t *alpha = dst + (size_t)size * total_h * 2;
	memset(alpha, 0xFF, (size_t)size * size);
	int32_t step16 = (int32_t)(((int32_t)size << 16) / refl_h);
	int32_t fade_step = ((int32_t)CF_H_REFL_OPA << 8) / refl_h;
	int32_t fade_acc = (int32_t)CF_H_REFL_OPA << 8;
	int32_t off16 = 0;
	for (int r = 0; r < refl_h; r++) {
		int src_y = size - 1 - (int)(off16 >> 16);
		off16 += step16;
		if (src_y < 0) {
			src_y = 0;
		}
		memcpy(rgb + (size_t)(size + r) * size, rgb + (size_t)src_y * size, (size_t)size * 2);
		int fade = (int)(fade_acc >> 8);
		fade_acc -= fade_step;
		if (fade_acc < 0) {
			fade_acc = 0;
		}
		memset(alpha + (size_t)(size + r) * size, fade, (size_t)size);
	}
	return refl_h;
}

// Turns a place's face to what its place in the horizontal row asks for:
// frontal and unwarped at the focus, then the classic Cover Flow Y-axis
// trapezoid away from it, each with its reflection below in the same copy.
// Does nothing when the quantised geometry has not changed: the picture on
// screen is already the right one. `out_h` stays the card box the caller
// centres on; the descriptor alone runs taller, by `refl_ext`.
static void slot_turn_h(int i, int32_t d) {
	cf_slot_t *slot = &slots[i];
	if (!slot->face || !slot->warp) {
		return;
	}
	cf_hgeom_t g = h_geom_of(d);
	int size = g.size;
	int angle_q = g.angle_q;
	bool plain = g.plain;
	if (slot->warp_h != -1 && slot->h_plain == plain && slot->h_size == size && slot->h_angle == angle_q &&
		slot->out_w > 0) {
		return;
	}
	int refl_h = h_refl_h(size);
	int out_w = size, out_h = size;
	int refl_ext = 0;
	// `frontal` is the cache key's plain flag: how the card was drawn, which
	// is not the same question as whether the copy carries an alpha plane
	// for its reflection.
	bool frontal = plain;
	bool warped = false;
	if (!plain) {
		warped = warp_side_h((const uint16_t *)slot->face, size, angle_q, refl_h, slot->warp,
							 slot_h_max_out(i), &out_w, &out_h, &refl_ext);
	}
	if (plain || !warped) {
		// Frontal. Also the projection's fallback if its box ever outgrew
		// the buffer sized for the place, which the constants say it cannot.
		scale_face((const uint16_t *)slot->face, size, (uint16_t *)slot->warp);
		frontal = true;
		out_w = out_h = size;
		refl_ext = 0;
		warped = false;
		if (refl_h > 0 && size + refl_h <= slot_h_max_out(i)) {
			refl_ext = plain_reflection_h(slot->warp, size, refl_h);
			warped = refl_ext > 0;
		}
	}
	slot->warp_h = out_h;
	slot->out_w = out_w;
	slot->out_h = out_h;
	slot->refl_ext = refl_ext;
	slot->h_size = size;
	slot->h_angle = angle_q;
	slot->h_plain = frontal;
	slot->warp_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	slot->warp_dsc.header.cf = warped ? LV_COLOR_FORMAT_RGB565A8 : LV_COLOR_FORMAT_RGB565;
	slot->warp_dsc.header.w = (uint32_t)out_w;
	slot->warp_dsc.header.h = (uint32_t)(out_h + refl_ext);
	slot->warp_dsc.header.stride = (uint32_t)out_w * 2;
	slot->warp_dsc.data_size = (uint32_t)out_w * (uint32_t)(out_h + refl_ext) * (warped ? 3 : 2);
	slot->warp_dsc.data = slot->warp;
	lv_image_set_src(slot->image, &slot->warp_dsc);
}

// Turns a place's face to the height its position asks for, and hands the
// result to LVGL. Does nothing when the height has not moved: the picture
// on screen is already the right one. Vertical only; slot_turn_h is the row.
static void slot_turn(int i, int height) {
	cf_slot_t *slot = &slots[i];
	if (!slot->face || !slot->warp) {
		return;
	}
	if (height > slot->warp_max_h) {
		height = slot->warp_max_h;
	}
	if (slot->warp_h == height) {
		return;
	}

	warp_square((const uint16_t *)slot->face, height, i > CF_BEFORE, slot->warp);
	slot->warp_h = height;
	slot->warp_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	slot->warp_dsc.header.cf = LV_COLOR_FORMAT_RGB565A8;
	slot->warp_dsc.header.w = CF_MID_W;
	slot->warp_dsc.header.h = (uint32_t)height;
	slot->warp_dsc.header.stride = CF_MID_W * 2;
	slot->warp_dsc.data_size = (uint32_t)CF_MID_W * height * 3;
	slot->warp_dsc.data = slot->warp;
	// The image cache is off in this build (LV_CACHE_DEF_SIZE is 0), so the same
	// descriptor with new contents and a new height is simply read again.
	lv_image_set_src(slot->image, &slot->warp_dsc);
}

static void slot_bind(int i) {
	cf_slot_t *slot = &slots[i];
	int base = scroll >> 16;
	int index = base + i - CF_BEFORE;
	int32_t d = ((int32_t)(i - CF_BEFORE) << 16) - (scroll - (base << 16));

	const cf_row_t *album = album_at(index);
	if (!album) {
		if (slot->index != -1) {
			if (slot->requested) {
				coverloader_release(slot_id(i));
				slot->requested = false;
			}
			slot->index = -1;
			slot->settled = false;
		}
		lv_obj_set_hidden(slot->image, true);
		return;
	}
	lv_obj_set_hidden(slot->image, false);

	if (slot->index != index) {
		if (slot->requested) {
			coverloader_release(slot_id(i));
			slot->requested = false;
		}
		slot->index = index;
		slot->settled = false;
		// A record this place has never held. What shows until its sleeve
		// arrives is a blank record -- the card and the album glyph, turned by
		// the same arithmetic as everything else. The five that merely moved up
		// a place do not come through here: faces_rotate() brought their faces
		// with them.
		face_reset(slot);
	}

	// The record arriving at the middle is the one being looked at, and if its
	// sleeve is already on the card there is no reason for it to queue behind a
	// worker for it: cover_thumb_cached() never decodes, so a hit is one small
	// read and the picture is there in this frame.
	//
	// One per pass, and only for the two places either side of the middle. The
	// rest go to the worker, which is what keeps a fast flick from turning into
	// six reads on the interface thread.
	if (!slot->settled && !shortcut_taken && album->has_path && (i == CF_BEFORE || i == CF_BEFORE + 1)) {
		cover_image_t cached;
		if (cover_thumb_cached(album->path, CF_MID_W, &cached)) {
			face_paint(slot, &cached);
			cover_free(&cached);
			slot->settled = true;
			shortcut_taken = true;
			if (slot->requested) {
				coverloader_release(slot_id(i));
				slot->requested = false;
			}
		}
	}

	// Everything else is asked for straight away, moving or not. Holding the
	// requests back while the column moved is what emptied the crate during a
	// scroll.
	if (!slot->requested && !slot->settled) {
		if (album->has_path) {
			coverloader_request(slot_id(i), album->path, CF_MID_W);
			slot->requested = true;
		} else {
			slot->settled = true;
		}
	}

	// `height` keeps its old meaning in both modes -- the nominal size the
	// glow is cast from. In the row the copy on screen is the projected
	// bounding box, centred on the place's pitched position with the same
	// mid_y as the focus: the cards stay upright and parallel in X/Z.
	int height;
	if (coverflow_horizontal()) {
		height = place_width_h(d);
		slot_turn_h(i, d);
		int ow = slot->out_w > 0 ? slot->out_w : height;
		int oh = slot->out_h > 0 ? slot->out_h : height;
		int x = mid_x + place_offset_h(d) - ow / 2;
		int y = mid_y - oh / 2;
		lv_obj_set_pos(slot->image, x, y);
	} else {
		height = place_height(d);
		slot_turn(i, height);
		if (slot->warp_h > 0) {
			height = slot->warp_h;
		}
		int y = mid_y + place_offset(d) - height / 2;
		lv_obj_set_pos(slot->image, mid_x - CF_MID_W / 2, y);
	}

	// The glow belongs to whichever record is nearest the middle, and it is
	// worked out here because this is the only place that knows where a place
	// ended up. It swells as the record comes round to face the front: the
	// height IS how far round it is, so the same number does both jobs.
	int32_t away = d < 0 ? -d : d;
	if (away < glow_best) {
		glow_best = away;
		if (coverflow_horizontal()) {
			glow_bottom = mid_y + height / 2;
		} else {
			int y = mid_y + place_offset(d) - height / 2;
			glow_bottom = y + height;
		}
		glow_height = height;
		glow_tone = slot->tone;
	}
}

// ---------------------------------------------------------------------------
// Moving the column without losing the pictures
//
// When the column advances by one place, five of the six records on screen are
// the same five: they have simply moved up a place. Rebinding each slot from
// scratch would throw all five faces away and ask for them again, emptying the
// crate for as long as the finger keeps moving.
//
// So the faces move with the records. What stays with the slot is its turned
// copy, because that belongs to the place and not to the record: a place above
// the middle turns the other way from one below it, and the two by the middle
// are the only ones that can be seen straight. The turned copy is therefore
// marked out of date and worked out again, which is two or three warps -- the
// same order as one frame of a drag, and once per place crossed rather than
// once per frame.
// ---------------------------------------------------------------------------

static int layout_base = INT32_MIN;

static void faces_rotate(int delta) {
	uint8_t *face[CF_SLOTS];
	bool has[CF_SLOTS];
	uint32_t tone[CF_SLOTS];
	int index[CF_SLOTS];
	bool settled[CF_SLOTS];

	for (int i = 0; i < CF_SLOTS; i++) {
		// Anything in flight is addressed by the slot that asked for it, and
		// that slot is about to be showing a different record. Let them all go;
		// slot_bind asks again for whatever is still missing.
		if (slots[i].requested) {
			coverloader_release(slot_id(i));
			slots[i].requested = false;
		}
		face[i] = slots[i].face;
		has[i] = slots[i].has_cover;
		tone[i] = slots[i].tone;
		index[i] = slots[i].index;
		settled[i] = slots[i].settled;
	}

	// The buffers nobody inherits, handed out to the places that came up empty.
	uint8_t *spare[CF_SLOTS];
	int spares = 0;
	for (int i = 0; i < CF_SLOTS; i++) {
		int to = i - delta;
		if (to < 0 || to >= CF_SLOTS) {
			spare[spares++] = face[i];
		}
	}

	int next_spare = 0;
	for (int i = 0; i < CF_SLOTS; i++) {
		int from = i + delta;
		if (from >= 0 && from < CF_SLOTS) {
			slots[i].face = face[from];
			slots[i].has_cover = has[from];
			slots[i].tone = tone[from];
			slots[i].index = index[from];
			slots[i].settled = settled[from];
		} else {
			slots[i].face = spare[next_spare++];
			slots[i].has_cover = false;
			slots[i].index = -1;
			slots[i].settled = false;
			face_reset(&slots[i]);
		}
		// The face this place is holding is not the one its turned copy was made
		// from, whichever way it got here.
		slots[i].warp_h = -1;
	}
}

static size_t glow_alloc_size(void) {
	return glow_big ? (size_t)CF_H_GLOW_MAX_W * CF_H_GLOW_MAX_W
					: (size_t)CF_GLOW_MAX_W * CF_GLOW_MAX_H;
}

// The horizontal focus caster is wider than the map the column allocated.
// Grow the allocation (only while the sheet is up, like every buffer here)
// the first time a map needs it; the vertical map is untouched.
static void glow_ensure(int need_w) {
	if (need_w <= glow_stride || glow_big) {
		return;
	}
	big_free(glow_map, glow_alloc_size());
	glow_map = big_alloc((size_t)CF_H_GLOW_MAX_W * CF_H_GLOW_MAX_W);
	glow_big = true;
	glow_stride = CF_H_GLOW_MAX_W;
	glow_map_w = glow_map_h = -1;
	if (!glow_map && glow_obj) {
		lv_image_set_src(glow_obj, NULL);
	}
}

// Paints the alpha map for a caster of gw x gh.
//
// Every pixel's value is a function of one number: how far it lies outside the
// rounded rectangle of the caster. `qx` and `qy` are the distances past the
// straight part of each side, so both being at or below zero is inside, one of
// them above is a flank -- where the answer is that one alone -- and both above
// is a corner, the only place a square root is needed. That is some twenty
// thousand pixels of the eighty thousand, which is why this can be done on
// every frame of a drag.
//
// The buffer is always the full width so the rows of a short map still line up:
// LVGL reads the stride from the descriptor, not from the width.
static void glow_paint(int gw, int gh) {
	static const uint8_t bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

	int w = gw + 2 * CF_GLOW_REACH;
	int h = gh + 2 * CF_GLOW_REACH;
	glow_ensure(w);
	if (!glow_map) {
		return;
	}
	int r = CF_GLOW_RADIUS;
	int hw = gw / 2, hh = gh / 2;
	if (r > hw) {
		r = hw;
	}
	if (r > hh) {
		r = hh;
	}
	int cx = CF_GLOW_REACH + hw, cy = CF_GLOW_REACH + hh;

	// The fall, worked out once: (1 - d/reach) squared. A straight line ends in
	// a visible step however faint it is made; a square arrives at nothing with
	// no slope left, which is what makes the edge of the light impossible to
	// find. A cube does the same but spends so much of the reach near nothing
	// that the halo turns into a rim.
	static uint8_t fall[CF_GLOW_REACH + 1];
	static bool fall_ready;
	if (!fall_ready) {
		for (int d = 0; d <= CF_GLOW_REACH; d++) {
			int inv = 256 - d * 256 / CF_GLOW_REACH;
			fall[d] = (uint8_t)(((int64_t)CF_GLOW_OPA * inv * inv) >> 16);
		}
		fall_ready = true;
	}

	// The horizontal term does not change down a column.
	static int qxs[CF_H_GLOW_MAX_W];
	for (int x = 0; x < w; x++) {
		int off = x - cx;
		qxs[x] = (off < 0 ? -off : off) - (hw - r);
	}

	for (int y = 0; y < h; y++) {
		int off = y - cy;
		int qy = (off < 0 ? -off : off) - (hh - r);
		uint8_t *row = glow_map + (size_t)y * glow_stride;
		const uint8_t *dither = &bayer[(y & 3) * 4];

		for (int x = 0; x < w; x++) {
			int qx = qxs[x];
			int d;
			if (qx > 0 && qy > 0) {
				d = (int)utils_isqrt32((uint32_t)(qx * qx + qy * qy)) - r;
			} else {
				d = (qx > qy ? qx : qy) - r;
			}
			if (d < 0) {
				d = 0;
			}
			if (d >= CF_GLOW_REACH) {
				row[x] = 0;
				continue;
			}

			int a = fall[d];
			// Only where there is room to move it. At the very top and the very
			// bottom of the ramp there is no band to break, and a dither there
			// is just speckle in the dark or a flat patch made rough.
			if (a > CF_GLOW_DITHER && a < 255 - CF_GLOW_DITHER) {
				a += (dither[x & 3] - 8) * CF_GLOW_DITHER / 8;
			}
			row[x] = (uint8_t)(a < 0 ? 0 : (a > 255 ? 255 : a));
		}
	}

	glow_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	glow_dsc.header.cf = LV_COLOR_FORMAT_A8;
	glow_dsc.header.w = (uint32_t)w;
	glow_dsc.header.h = (uint32_t)h;
	glow_dsc.header.stride = (uint32_t)glow_stride;
	glow_dsc.data = glow_map;
	glow_dsc.data_size = (uint32_t)glow_stride * (uint32_t)h;
	lv_image_set_src(glow_obj, &glow_dsc);
	lv_obj_invalidate(glow_obj);
}

// Puts the pool of light where the last pass over the places said it goes.
static void place_glow(void) {
	if (!glow_obj || !glow_map) {
		return;
	}
	if (glow_best == INT32_MAX || album_count <= 0) {
		lv_obj_set_hidden(glow_obj, true);
		return;
	}
	// Full strength only when the record is facing the front, nothing at all
	// when it is fully turned: a pool of light under a record seen edge-on is
	// light with nothing to come from.
	int span, upright;
	if (coverflow_horizontal()) {
		// Full at the 240 px focus, nothing at the near side size: the
		// same sentence as the column's, with the row's numbers, so the
		// opacity can never run past CF_GLOW_OPA.
		span = CF_H_FOCUS_W - CF_H_SIDE_NEAR;
		upright = glow_height - CF_H_SIDE_NEAR;
	} else {
		span = CF_MID_W - CF_LEAN_H;
		upright = glow_height - CF_LEAN_H;
	}
	if (upright < 0) {
		upright = 0;
	}
	if (upright > span) {
		upright = span;
	}
	int opa = CF_GLOW_OPA * upright / span;
	if (opa <= 0) {
		lv_obj_set_hidden(glow_obj, true);
		return;
	}
	// Inside the record and centred on it, so what escapes is a ring and not a
	// pool. The width never changes in the column -- a record's width does not
	// -- while the height is whatever the turn has left of it. In the row the
	// record shrinks both ways, so the caster is square.
	int gw = CF_MID_W - CF_GLOW_INSET * 2;
	int gh = glow_height - CF_GLOW_INSET * 2;
	if (coverflow_horizontal()) {
		gw = glow_height - CF_GLOW_INSET * 2;
		if (gw < CF_GLOW_MIN_H) {
			gw = CF_GLOW_MIN_H;
		}
		gh = gw;
	}
	if (gh < CF_GLOW_MIN_H) {
		gh = CF_GLOW_MIN_H;
	}

	// The map is repainted only when the caster's shape changes, which during a
	// drag is once a frame and while the column is still is never.
	if (gw != glow_map_w || gh != glow_map_h) {
		glow_paint(gw, gh);
		if (!glow_map) {
			lv_obj_set_hidden(glow_obj, true);
			return;
		}
		glow_map_w = gw;
		glow_map_h = gh;
	}

	int top = glow_bottom - glow_height + (glow_height - gh) / 2;
	lv_obj_set_hidden(glow_obj, false);
	lv_obj_set_pos(glow_obj, mid_x - gw / 2 - CF_GLOW_REACH, top - CF_GLOW_REACH);
	// The colour is the image's recolour, which is what lets one alpha map serve
	// every album.
	lv_obj_set_style_image_recolor(glow_obj, lv_color_hex(glow_tone ? glow_tone : lv_color_to_u32(theme()->accent)),
								   0);
	lv_obj_set_style_image_recolor_opa(glow_obj, LV_OPA_COVER, 0);
	lv_obj_set_style_image_opa(glow_obj, (lv_opa_t)opa, 0);
}

// Horizontal only: restack the row by distance from the middle, furthest
// first and the focus last (in front). The order changes only when a place
// crosses the middle, which is exactly when a fixed stacking would pop:
// the card arriving at the centre must slide over the one leaving it, not
// under it. The desired order is cached: only a frame that changes it calls
// lv_obj_move_foreground at all. The images are children of the viewport, so
// this never lifts them over the sheet's grip or the top bar, which live
// outside it.
static int h_order[CF_SLOTS];
static bool h_order_valid;

static void reorder_h(void) {
	int32_t frac = scroll - ((scroll >> 16) << 16);
	int order[CF_SLOTS];
	int32_t away[CF_SLOTS];
	for (int i = 0; i < CF_SLOTS; i++) {
		int32_t d = ((int32_t)(i - CF_BEFORE) << 16) - frac;
		order[i] = i;
		away[i] = d < 0 ? -d : d;
	}
	for (int a = 0; a < CF_SLOTS; a++) {
		for (int b = a + 1; b < CF_SLOTS; b++) {
			if (away[order[b]] > away[order[a]]) {
				int t = order[a];
				order[a] = order[b];
				order[b] = t;
			}
		}
	}
	if (h_order_valid) {
		bool same = true;
		for (int k = 0; k < CF_SLOTS; k++) {
			if (h_order[k] != order[k]) {
				same = false;
				break;
			}
		}
		if (same) {
			return;
		}
	}
	for (int k = 0; k < CF_SLOTS; k++) {
		h_order[k] = order[k];
		lv_obj_move_foreground(slots[order[k]].image);
	}
	h_order_valid = true;
}

static void relayout(void) {
	shortcut_taken = false;
	glow_best = INT32_MAX;
	int base = scroll >> 16;
	if (layout_base != INT32_MIN && base != layout_base && slots[0].face) {
		int delta = base - layout_base;
		if (delta > -CF_SLOTS && delta < CF_SLOTS) {
			faces_rotate(delta);
		} else {
			for (int i = 0; i < CF_SLOTS; i++) {
				if (slots[i].requested) {
					coverloader_release(slot_id(i));
					slots[i].requested = false;
				}
				slots[i].index = -1;
				slots[i].settled = false;
				face_reset(&slots[i]);
			}
		}
	}
	layout_base = base;

	// The record under the eye first: the worker takes it before the places
	// being scrolled past. One call per change of the nearest record.
	int closest = CF_BEFORE + (scroll - (base << 16) >= CF_ONE / 2);
	int id = slot_id(closest);
	if (id != priority_id) {
		coverloader_prioritize(id);
		priority_id = id;
	}

	slot_bind(closest);
	for (int i = 0; i < CF_SLOTS; i++) {
		if (i != closest) {
			slot_bind(i);
		}
	}
	// A sleeve asked for during a drag must be polled while the drag is still
	// going, not only once it comes to rest. The timer pauses itself the
	// moment nothing is outstanding, and slot_bind() above may just have
	// asked for the record now reaching the middle: without this it stayed
	// blank -- and the glow stayed on the previous record's colour -- until
	// the throw settled and scroll_idle() woke the timer. poll_cb() pauses
	// itself again when the queue empties.
	if (poll_timer) {
		for (int i = 0; i < CF_SLOTS; i++) {
			if (slots[i].requested && !slots[i].settled) {
				lv_timer_resume(poll_timer);
				break;
			}
		}
	}
	if (coverflow_horizontal()) {
		reorder_h();
	}
	place_glow();
}

static void refresh_title(void) {
	const cf_row_t *album = album_at(centre);
	// The row's name is the album's value (name and key, see library.h).
	char shown[256];
	library_album_title(album ? album->name : "", shown, sizeof(shown));
	scrolltext_set(title_label, shown);
	if (album_count <= 0) {
		lv_obj_set_hidden(empty_label, false);
	} else {
		lv_obj_set_hidden(empty_label, true);
	}
}

// Moves the column to an absolute position and redraws it. The name under the
// crate follows the record nearest the middle, so it changes halfway between
// two rather than only when everything has come to rest.
static void scroll_set(int32_t value) {
	if (value < 0) {
		value = 0;
	}
	if (value > scroll_max) {
		value = scroll_max;
	}
	if (value == scroll) {
		return;
	}
	scroll = value;
	int nearest = (int)((scroll + CF_ONE / 2) >> 16);
	relayout();
	if (nearest != centre) {
		centre = nearest;
		refresh_title();
	}
}

static void scroll_anim_cb(void *var, int32_t v) {
	(void)var;
	scroll_set(v);
}

// The column has come to rest.
static void scroll_idle(void) {
	relayout();
	lv_timer_resume(poll_timer);
}

static void scroll_anim_done_cb(lv_anim_t *a) {
	(void)a;
	scroll_idle();
}

// Collects whatever the worker has finished. The timer pauses itself the moment
// nothing is outstanding, so a crate sitting still costs nothing.
static void poll_cb(lv_timer_t *timer) {
	(void)timer;
	lv_timer_pause(poll_timer);
	if (!sheet_ready) {
		return;
	}

	bool waiting = false;
	bool changed = false;
	for (int i = 0; i < CF_SLOTS; i++) {
		cf_slot_t *slot = &slots[i];
		if (!slot->requested || slot->settled) {
			continue;
		}
		cover_image_t image;
		bool finished = false;
		if (coverloader_take(slot_id(i), &image, &finished)) {
			// The struct was copied, so the descriptor has to be pointed at this
			// copy's own buffer.
			image.dsc.data = image.pixels;
			// Printed onto the record, and then let go: a second copy of the
			// sleeve beside the face would be a hundred kilobytes nothing reads.
			face_paint(slot, &image);
			cover_free(&image);
			slot->settled = true;
			changed = true;
		} else if (finished) {
			slot->settled = true; // no artwork: the blank record stays
		} else {
			waiting = true;
		}
	}
	if (changed) {
		relayout();
	}
	if (waiting) {
		lv_timer_resume(poll_timer);
	}
}

// ---------------------------------------------------------------------------
// The back of the record
//
// A tap on the middle cover turns it round: the record narrows to nothing about
// its middle -- and since the card is printed on the same bitmap as the sleeve,
// the whole thing turns and not only what is on it -- and the back opens out of
// nothing in its place, the same way. Closing runs the two steps backwards.
//
// The back carries the album's tracks and nothing else: no artwork and no
// glyph, because the picture is the thing that has just been turned over. It is
// built out of the same pieces popover.c uses: a black veil at sixty per cent,
// a surface-coloured card with a sixteen-pixel radius, no border, no shadow and
// no outline of LVGL's, rows separated by a hairline of the secondary text
// colour at twenty per cent.
// ---------------------------------------------------------------------------

typedef struct {
	int written;
	char artist[192];
} track_fill_t;

static void track_clicked_cb(lv_event_t *e) {
	if (player_sheet_drag_active() || switcher_back_drag_active()) {
		return; // a swipe across the list, not a tap
	}
	int index = (int)(intptr_t)lv_event_get_user_data(e);
	if (!back_ix || index < 0 || index >= back_count) {
		return;
	}

	// The queue is this album, so next and previous walk the record rather than
	// the folder the file happens to live in. The handle is cloned, not handed
	// over: the card keeps its own to draw from.
	if (device_state_play_index(library_index_clone(back_ix), index)) {
		// Say which record is playing: "play consecutive albums" needs to know
		// what is ending to pick what comes next. The name comes from back_album
		// and not from the title label: the label is in LV_LABEL_LONG_DOT, which
		// overwrites its own buffer with dots, so a name too long for the card
		// would be looked up in the library as "Somethin..." and never found.
		playlist_set_album(back_album);
		player_refresh_now_playing();
	}
	sheet_park();
	switch_screen(player_screen);
}

static bool track_fill_cb(const char *name, const char *path, const char *artist, void *user) {
	(void)path;
	track_fill_t *fill = user;
	if (fill->written >= CF_BACK_ROWS) {
		return false;
	}
	if (fill->written == 0 && artist && artist[0]) {
		snprintf(fill->artist, sizeof(fill->artist), "%s", artist);
	}
	int number = ++fill->written;

	lv_obj_t *row = lv_obj_create(back_list);
	lv_obj_remove_style_all(row);
	lv_obj_set_size(row, lv_pct(100), CF_BACK_ROW_H);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(row, 12, 0);
	theme_set_radius(row, 8, 0);
	lv_obj_add_style(row, &theme_style_card_pressed, LV_STATE_PRESSED);
	lv_obj_set_scrollable(row, false);
	lv_obj_set_clickable(row, true);
	lv_obj_add_event_cb(row, track_clicked_cb, LV_EVENT_CLICKED, (void *)(intptr_t)(number - 1));

	// The running number stands in for the artwork the rows do not carry: it is
	// what makes the list read as the back of one record rather than as a
	// fragment of the library.
	lv_obj_t *num = lv_label_create(row);
	lv_obj_set_width(num, 26);
	lv_obj_set_style_text_align(num, LV_TEXT_ALIGN_RIGHT, 0);
	lv_obj_add_style(num, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(num, &font_ui_18, 0);
	lv_label_set_text_fmt(num, "%d", number);

	lv_obj_t *label = lv_label_create(row);
	lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
	lv_obj_set_flex_grow(label, 1);
	// One line, always. LV_LABEL_LONG_DOT wraps before it truncates, and a long
	// title on two lines grows the row into the one under it.
	lv_obj_set_height(label, lv_font_get_line_height(&font_ui_20));
	lv_obj_set_style_text_color(label, theme()->text_primary, 0);
	lv_obj_set_style_text_font(label, &font_ui_20, 0);
	lv_label_set_text(label, name ? name : "");

	// A hairline under every row but the last, drawn as a child of the row so it
	// travels with it and needs no second pass over the list.
	lv_obj_t *sep = lv_obj_create(row);
	lv_obj_remove_style_all(sep);
	lv_obj_set_size(sep, lv_pct(100), 1);
	lv_obj_set_style_bg_color(sep, theme()->text_secondary, 0);
	lv_obj_set_style_bg_opa(sep, LV_OPA_20, 0);
	lv_obj_set_ignore_layout(sep, true);
	lv_obj_align(sep, LV_ALIGN_BOTTOM_MID, 0, 0);
	return true;
}

static void back_close_index(void) {
	if (back_ix) {
		library_index_close(back_ix);
		back_ix = NULL;
	}
	back_count = 0;
}

static void back_fill(const char *album) {
	lv_obj_clean(back_list);
	back_close_index();
	snprintf(back_album, sizeof(back_album), "%s", album ? album : "");
	char shown[sizeof(back_album)];
	library_album_title(back_album, shown, sizeof(shown));
	lv_label_set_text(back_title, shown);
	lv_label_set_text(back_sub, "");
	if (!back_album[0]) {
		return;
	}

	back_ix =
		library_index_open(LIBRARY_LIST_TRACKS, LIBRARY_FILTER_ALBUM, back_album, LIBRARY_ORDER_DEFAULT, false);
	if (!back_ix) {
		return;
	}
	track_fill_t fill = {0};
	library_index_window(back_ix, 0, CF_BACK_ROWS, track_fill_cb, &fill);
	back_count = library_index_count(back_ix);

	if (fill.artist[0]) {
		lv_label_set_text(back_sub, fill.artist);
	}
	if (fill.written > 0) {
		// The last row keeps no hairline: a line under the final entry reads as
		// a row that failed to load.
		lv_obj_t *last = lv_obj_get_child(back_list, fill.written - 1);
		if (last) {
			lv_obj_t *sep = lv_obj_get_child(last, -1);
			if (sep) {
				lv_obj_set_hidden(sep, true);
			}
		}
	}

	// How tall the card has to be, worked out once, here. A card sized to its
	// contents would be re-measured on every frame of the turn, and re-measuring
	// it means laying out two dozen rows again -- for a height that cannot have
	// changed, since only the width is moving.
	lv_obj_update_layout(back_body);
	int height = lv_obj_get_height(back_body) + 2 * CF_BACK_PAD;
	if (height < CF_BACK_H_MIN) {
		height = CF_BACK_H_MIN;
	}
	lv_obj_set_height(back_card, height);
	lv_obj_align(back_card, LV_ALIGN_CENTER, 0, 0);
}

// Both halves of the turn narrow an object about its own middle, so both have
// to move it as they resize it.
static void card_width_cb(void *obj, int32_t v) {
	lv_obj_set_width((lv_obj_t *)obj, v);
	lv_obj_align((lv_obj_t *)obj, LV_ALIGN_CENTER, 0, 0);
}

static void record_width_cb(void *obj, int32_t v) {
	lv_obj_t *image = (lv_obj_t *)obj;
	lv_image_set_scale_x(image, (uint32_t)((int64_t)LV_SCALE_NONE * v / CF_MID_W));
	// The object's own width: CF_MID_W in the column, the larger focus in
	// the row, so the turn stays centred on the middle either way.
	lv_obj_set_x(image, mid_x - lv_obj_get_width(image) / 2);
}

static void back_grown_cb(lv_anim_t *a) {
	(void)a;
	flipping = false;
}

static void record_narrowed_cb(lv_anim_t *a) {
	(void)a;
	lv_obj_set_hidden(slots[CF_BEFORE].image, true);

	lv_obj_set_width(back_card, 0);
	lv_obj_align(back_card, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_hidden(back_veil, false);
	lv_obj_move_foreground(back_veil);

	lv_anim_t g;
	lv_anim_init(&g);
	lv_anim_set_var(&g, back_card);
	lv_anim_set_exec_cb(&g, card_width_cb);
	lv_anim_set_values(&g, 0, CF_BACK_W);
	lv_anim_set_duration(&g, CF_FLIP_MS);
	lv_anim_set_completed_cb(&g, back_grown_cb);
	lv_anim_start(&g);
}

static void flip_open(void) {
	const cf_row_t *album = album_at(centre);
	if (!album || flipping || flipped || album_count <= 0) {
		return;
	}
	flipping = true;
	flipped = true;
	back_fill(album->name);

	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, slots[CF_BEFORE].image);
	lv_anim_set_exec_cb(&a, record_width_cb);
	lv_anim_set_values(&a, CF_MID_W, 0);
	lv_anim_set_duration(&a, CF_FLIP_MS);
	lv_anim_set_completed_cb(&a, record_narrowed_cb);
	lv_anim_start(&a);
}

static void record_widened_cb(lv_anim_t *a) {
	(void)a;
	lv_image_set_scale_x(slots[CF_BEFORE].image, LV_SCALE_NONE);
	flipping = false;
	relayout();
}

static void card_shrunk_cb(lv_anim_t *a) {
	(void)a;
	lv_obj_set_hidden(back_veil, true);
	lv_obj_set_hidden(slots[CF_BEFORE].image, false);

	lv_anim_t a2;
	lv_anim_init(&a2);
	lv_anim_set_var(&a2, slots[CF_BEFORE].image);
	lv_anim_set_exec_cb(&a2, record_width_cb);
	lv_anim_set_values(&a2, 0, CF_MID_W);
	lv_anim_set_duration(&a2, CF_FLIP_MS);
	lv_anim_set_completed_cb(&a2, record_widened_cb);
	lv_anim_start(&a2);
}

static void flip_close(bool animate) {
	if (!flipped) {
		return;
	}
	flipped = false;
	lv_anim_delete(back_card, card_width_cb);
	lv_anim_delete(slots[CF_BEFORE].image, record_width_cb);

	if (!animate) {
		lv_obj_set_hidden(back_veil, true);
		lv_obj_set_hidden(slots[CF_BEFORE].image, false);
		record_widened_cb(NULL);
		back_close_index();
		return;
	}

	flipping = true;
	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, back_card);
	lv_anim_set_exec_cb(&a, card_width_cb);
	lv_anim_set_values(&a, lv_obj_get_width(back_card), 0);
	lv_anim_set_duration(&a, CF_FLIP_MS);
	lv_anim_set_completed_cb(&a, card_shrunk_cb);
	lv_anim_start(&a);
}

static void back_veil_clicked_cb(lv_event_t *e) {
	(void)e;
	flip_close(true);
}

// ---------------------------------------------------------------------------
// The sheet
//
// Not a page. It comes up over the Musica grid the way the control centre comes
// down over whatever is underneath, and by the same three calls: the gesture
// moves it a pixel at a time, and only the last stretch after the release is
// animated. Its buffers exist only while it is up.
//
// They come from big_alloc() and not from malloc(), because "exist only while it
// is up" has to mean the kernel gets the pages back. A face is under the C
// library's mmap threshold, so free() would only move it to a free list and the
// resident set would stay where it was. See the note over big_alloc().
// ---------------------------------------------------------------------------

static size_t face_bytes(void) { return (size_t)CF_MID_W * CF_MID_W * 2; }

static void buffers_free(void) {
	for (int i = 0; i < CF_SLOTS; i++) {
		cf_slot_t *slot = &slots[i];
		if (slot->requested) {
			coverloader_release(slot_id(i));
			slot->requested = false;
		}
		lv_image_set_src(slot->image, NULL);
		big_free(slot->face, face_bytes());
		big_free(slot->warp, warp_bytes_for(i, coverflow_horizontal()));
		slot->face = NULL;
		slot->warp = NULL;
		slot->warp_h = -1;
		slot->out_w = slot->out_h = 0;
		slot->refl_ext = 0;
		slot->h_size = -1;
		slot->index = -1;
		slot->settled = false;
		slot->has_cover = false;
	}

	// The halo's map goes with them: it belongs to the sheet being up, not to
	// the life of the process, since the player may never open this page.
	if (glow_obj) {
		lv_image_set_src(glow_obj, NULL);
		lv_obj_set_hidden(glow_obj, true);
	}
	big_free(glow_map, glow_alloc_size());
	glow_map = NULL;
	glow_map_w = -1;
	glow_map_h = -1;
	glow_big = false;
	glow_stride = CF_GLOW_MAX_W;
}

static bool buffers_alloc(void) {
	// Sized for the mode the sheet is opening in: vertical sizes are the
	// ones the column has always had, horizontal ones cover the fanned
	// bounding boxes (see warp_bytes_for). Both are freed again when the
	// sheet is parked, in buffers_free()/sheet_park().
	glow_big = coverflow_horizontal();
	glow_stride = glow_big ? CF_H_GLOW_MAX_W : CF_GLOW_MAX_W;
	glow_map = big_alloc(glow_alloc_size());
	glow_map_w = -1;
	glow_map_h = -1;
	for (int i = 0; i < CF_SLOTS; i++) {
		cf_slot_t *slot = &slots[i];
		slot->warp_max_h = slot_max_height(i);
		slot->face = big_alloc(face_bytes());
		slot->warp = big_alloc(warp_bytes_for(i, coverflow_horizontal()));
		if (!slot->face || !slot->warp || !glow_map) {
			buffers_free();
			return false;
		}
		slot->index = -1;
		slot->warp_h = -1;
		slot->out_w = slot->out_h = 0;
		slot->refl_ext = 0;
		slot->h_size = -1;
		slot->settled = false;
		slot->requested = false;
		face_reset(slot);
	}
	return true;
}

// Everything the sheet has to have in hand before it becomes visible, whether
// it is being animated in or dragged in a pixel at a time.
// The record in the middle when the crate was last put away, by its value
// rather than its place, so albums added or removed in between do not move it.
// Kept in [library] coverflow_album across restarts.
static char remembered[256];
static bool remembered_loaded;

static void remember_centre(void) {
	const cf_row_t *row = album_at(centre);
	if (!row || !row->name[0] || strcmp(row->name, remembered) == 0) {
		return;
	}
	snprintf(remembered, sizeof(remembered), "%s", row->name);
	config_set("library", "coverflow_album", remembered);
	config_save();
}

static bool sheet_prepare(void) {
	if (sheet_ready) {
		return true;
	}
	if (!library_is_open()) {
		gui_notify_no_card();
		return false;
	}
	if (!buffers_alloc()) {
		return false;
	}

	albums = library_index_open(LIBRARY_LIST_ALBUMS, LIBRARY_FILTER_NONE, NULL, LIBRARY_ORDER_DEFAULT, false);
	album_count = albums ? library_index_count(albums) : 0;
	scroll_max = album_count > 0 ? (int32_t)(album_count - 1) << 16 : 0;
	window_first = -1;
	window_count = 0;
	scroll = 0;
	centre = 0;
	if (!remembered_loaded) {
		remembered_loaded = true;
		snprintf(remembered, sizeof(remembered), "%s", config_get("library", "coverflow_album", ""));
	}
	int at = remembered[0] ? library_index_find_name(albums, remembered) : -1;
	if (at > 0 && at < album_count) {
		scroll = (int32_t)at << 16;
		centre = at;
	}
	layout_base = INT32_MIN;
	sheet_ready = true;

	relayout();
	refresh_title();
	lv_timer_resume(poll_timer);

	lv_obj_set_hidden(sheet, false);
	lv_obj_move_foreground(sheet);
	// The clock, battery and volume belong over the sheet, not under it.
	topbar_bring_to_front();
	return true;
}

// Puts everything down. Called when the sheet has finished sliding away, and
// when something else takes the screen from under it.
static void sheet_park(void) {
	lv_anim_delete(sheet, NULL);
	lv_anim_delete(NULL, scroll_anim_cb);
	sheet_open = false;
	lv_obj_set_y(sheet, sheet_h);
	lv_obj_set_hidden(sheet, true);
	if (!sheet_ready) {
		return;
	}
	flip_close(false);
	back_close_index();
	remember_centre();
	lv_timer_pause(poll_timer);
	buffers_free();
	if (albums) {
		library_index_close(albums);
		albums = NULL;
	}
	album_count = 0;
	window_first = -1;
	window_count = 0;
	layout_base = INT32_MIN;
	sheet_ready = false;
}

static void sheet_anim_y_cb(void *obj, int32_t v) { lv_obj_set_y((lv_obj_t *)obj, v); }

static void sheet_parked_cb(lv_anim_t *a) {
	(void)a;
	if (!sheet_open) {
		sheet_park();
	}
}

static void sheet_slide_to(int y, bool animate) {
	lv_anim_delete(sheet, sheet_anim_y_cb);
	if (!animate) {
		lv_obj_set_y(sheet, y);
		if (!sheet_open) {
			sheet_park();
		}
		return;
	}
	lv_anim_t a;
	lv_anim_init(&a);
	lv_anim_set_var(&a, sheet);
	lv_anim_set_exec_cb(&a, sheet_anim_y_cb);
	lv_anim_set_values(&a, lv_obj_get_y(sheet), y);
	lv_anim_set_duration(&a, CF_SHEET_MS);
	lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
	lv_anim_set_completed_cb(&a, sheet_parked_cb);
	lv_anim_start(&a);
}

static int drag_from_y;
static bool sheet_dragging;

static bool sheet_drag_begin(void) {
	if (sheet_dragging) {
		return true;
	}
	lv_anim_delete(sheet, sheet_anim_y_cb);
	if (!sheet_open && !sheet_prepare()) {
		return false;
	}
	sheet_dragging = true;
	drag_from_y = sheet_open ? 0 : sheet_h;
	lv_obj_set_y(sheet, drag_from_y);
	return true;
}

static void sheet_drag_update(int dy) {
	if (!sheet_dragging) {
		return;
	}
	int y = drag_from_y + dy;
	if (y < 0) {
		y = 0;
	}
	if (y > sheet_h) {
		y = sheet_h;
	}
	lv_obj_set_y(sheet, y);
}

static void sheet_drag_end(void) {
	if (!sheet_dragging) {
		return;
	}
	sheet_dragging = false;

	// A quarter of the travel decides it, in whichever direction the gesture
	// started: the same point of no return as the control centre.
	int y = lv_obj_get_y(sheet);
	int travel = y - drag_from_y;
	bool open = drag_from_y == 0 ? travel < sheet_h / 4 : travel < -sheet_h / 4;

	sheet_open = open;
	sheet_slide_to(open ? 0 : sheet_h, true);
}

void coverflow_open(void) {
	if (sheet_open) {
		return;
	}
	if (!sheet_prepare()) {
		return;
	}
	sheet_open = true;
	lv_obj_set_y(sheet, sheet_h);
	sheet_slide_to(0, true);
}

// ---------------------------------------------------------------------------
// the gesture on the column
// ---------------------------------------------------------------------------

static void column_drag_cb(lv_event_t *e) {
	static lv_point_t start;
	static int32_t start_scroll;
	static int32_t last_axis;
	static uint32_t last_tick;
	static int32_t velocity; // 16.16 pixels per millisecond
	static bool tracking;
	static bool engaged;

	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		return;
	}
	lv_event_code_t code = lv_event_get_code(e);
	bool horiz = coverflow_horizontal();

	if (code == LV_EVENT_PRESSED) {
		lv_indev_get_point(indev, &start);
		lv_anim_delete(NULL, scroll_anim_cb); // a finger on the column stops a throw
		start_scroll = scroll;
		last_axis = horiz ? start.x : start.y;
		last_tick = lv_tick_get();
		velocity = 0;
		tracking = album_count > 0 && !flipped && !flipping;
		engaged = false;
		return;
	}
	if (!tracking) {
		return;
	}

	lv_point_t p;
	lv_indev_get_point(indev, &p);
	int along = horiz ? p.x - start.x : p.y - start.y;
	int across = horiz ? p.y - start.y : p.x - start.x;

	if (code == LV_EVENT_PRESSING) {
		if (!engaged) {
			int a_along = along < 0 ? -along : along;
			int a_across = across < 0 ? -across : across;
			if (a_along < CF_DRAG_COMMIT_PX || a_along <= a_across) {
				return;
			}
			engaged = true;
			// The travel that armed the drag is not thrown away, but it must not
			// jump the column either: the position it started from is moved up to
			// meet the finger.
			start_scroll = scroll + (int32_t)(((int64_t)along << 16) / CF_STEP_PX);
		}

		uint32_t now = lv_tick_get();
		uint32_t elapsed = now - last_tick;
		if (elapsed > 0) {
			int32_t axis = horiz ? p.x : p.y;
			// Smoothed over the last few reads: one stray sample at the lift
			// would otherwise decide the whole throw.
			int32_t sample = (int32_t)((((int64_t)(axis - last_axis)) << 16) / (int32_t)elapsed);
			velocity += (sample - velocity) / 2;
			last_axis = axis;
			last_tick = now;
		}

		scroll_set(start_scroll - (int32_t)(((int64_t)along << 16) / CF_STEP_PX));
		return;
	}

	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		tracking = false;
		if (!engaged) {
			// It never moved: a tap. On the middle record that turns it round.
			if (code == LV_EVENT_RELEASED && !player_sheet_drag_active() && !switcher_back_drag_active()) {
				lv_area_t middle;
				lv_obj_get_coords(slots[CF_BEFORE].image, &middle);
				// The middle copy runs past its card by its reflection in
				// the row; a tap there is a tap on the floor, not the
				// record, so the card's own foot is the tap's foot. In the
				// column refl_ext is 0 and this is the coords as they were.
				if (p.x >= middle.x1 && p.x <= middle.x2 && p.y >= middle.y1 &&
					p.y <= middle.y2 - slots[CF_BEFORE].refl_ext) {
					flip_open();
				}
			}
			return;
		}
		engaged = false;

		if (lv_tick_elaps(last_tick) > 80) {
			velocity = 0; // the finger stopped before it lifted
		}
		int32_t coast = (int32_t)(((int64_t)velocity * CF_FLING_MS) / CF_STEP_PX);
		int32_t limit = CF_FLING_MAX_PLACES * CF_ONE;
		if (coast > limit) {
			coast = limit;
		}
		if (coast < -limit) {
			coast = -limit;
		}
		int32_t target = scroll - coast;
		int32_t rounded = ((target + CF_ONE / 2) >> 16) << 16;
		if (rounded < 0) {
			rounded = 0;
		}
		if (rounded > scroll_max) {
			rounded = scroll_max;
		}

		int32_t travel = rounded > scroll ? rounded - scroll : scroll - rounded;
		if (travel == 0) {
			scroll_idle();
			return;
		}
		uint32_t ms = CF_SETTLE_MS + (uint32_t)((travel * 40) >> 16);
		if (ms > 700) {
			ms = 700;
		}

		lv_anim_t a;
		lv_anim_init(&a);
		lv_anim_set_var(&a, &scroll);
		lv_anim_set_exec_cb(&a, scroll_anim_cb);
		lv_anim_set_values(&a, scroll, rounded);
		lv_anim_set_duration(&a, ms);
		lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
		lv_anim_set_completed_cb(&a, scroll_anim_done_cb);
		lv_anim_start(&a);
	}
}

// ---------------------------------------------------------------------------
// the grip at the top
//
// The way out. The sheet follows the finger down and stays wherever it is let
// go of, exactly as it followed the finger up on the way in.
// ---------------------------------------------------------------------------

static void bar_drag_cb(lv_event_t *e) {
	static lv_point_t start;
	static bool tracking;

	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		return;
	}
	lv_event_code_t code = lv_event_get_code(e);

	if (code == LV_EVENT_PRESSED) {
		lv_indev_get_point(indev, &start);
		tracking = !flipping;
		return;
	}
	if (!tracking) {
		return;
	}

	lv_point_t p;
	lv_indev_get_point(indev, &p);

	if (code == LV_EVENT_PRESSING) {
		if (!sheet_dragging) {
			flip_close(false);
			sheet_drag_begin();
		}
		sheet_drag_update(p.y - start.y);
		return;
	}
	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		tracking = false;
		sheet_drag_end();
	}
}

// ---------------------------------------------------------------------------
// the pull that brings the sheet up
//
// There is no strip along the bottom of the Musica page: an object pinned to
// the bottom edge would sit over the last few pixels of the two bottom tiles
// and eat the taps that land there. The gesture lives on the grid itself
// instead -- the object the tiles bubble their presses to -- and refuses to
// start unless the finger went down in the bottom band. A tap is untouched
// either way, because nothing happens until the finger has travelled upwards.
// ---------------------------------------------------------------------------

// True from the moment the upward pull is recognised until one tick after the
// gesture's last event. The pull starts on a tile of the Musica grid, and that
// tile gets its CLICKED all the same when the finger lifts: without this the
// sheet comes up with a page opened behind it.
static bool edge_committed;

// True while the album carousel sheet is up.
bool coverflow_is_open(void) { return sheet_open; }
bool coverflow_drag_active(void) { return edge_committed; }

// Runs from lv_async_call, a tick after RELEASED and the CLICKED that follows
// it: the tap this flag exists to swallow has already been discarded by then.
static void edge_committed_clear_cb(void *unused) {
	(void)unused;
	edge_committed = false;
}

// A page that scrolls would take the pull from the bottom edge as a scroll of
// its own. While a press that started in the band is being watched, the page
// is made unscrollable, and so is the way up to its parents, so LVGL finds
// nothing to scroll and the pull moves the sheet alone. The page gets back
// exactly what it had when the finger lifts, or as soon as the finger heads
// down instead, which is a scroll of the page and not a pull.
static lv_obj_t *held_page;
static bool held_scrollable;
static bool held_chain_ver;

static void page_hold(lv_obj_t *page) {
	held_page = page;
	held_scrollable = lv_obj_is_scrollable(page);
	held_chain_ver = lv_obj_is_scroll_chain_ver(page);
	lv_obj_set_scrollable(page, false);
	lv_obj_set_scroll_chain_ver(page, false);
}

static void page_release(void) {
	if (!held_page) {
		return;
	}
	lv_obj_set_scrollable(held_page, held_scrollable);
	lv_obj_set_scroll_chain_ver(held_page, held_chain_ver);
	held_page = NULL;
}

static void edge_drag_cb(lv_event_t *e) {
	static bool tracking;
	static bool armed;
	static lv_point_t start;

	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		return;
	}
	lv_event_code_t code = lv_event_get_code(e);
	int band = (int)(uintptr_t)lv_event_get_user_data(e);

	if (code == LV_EVENT_PRESSED) {
		page_release();
		lv_indev_get_point(indev, &start);
		tracking = coverflow_enabled() && !sheet_open && start.y >= band;
		armed = false;
		if (tracking) {
			page_hold(lv_event_get_current_target(e));
		}
		return;
	}
	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		page_release();
	}
	if (!tracking) {
		return;
	}

	lv_point_t p;
	lv_indev_get_point(indev, &p);
	int dy = p.y - start.y;

	if (code == LV_EVENT_PRESSING) {
		if (!armed) {
			if (dy >= CF_EDGE_COMMIT_PX) {
				tracking = false;
				page_release();
				return;
			}
			int dx = p.x - start.x;
			int adx = dx < 0 ? -dx : dx;
			if (dy > -CF_EDGE_COMMIT_PX || -dy <= adx) {
				return;
			}
			if (!sheet_drag_begin()) {
				tracking = false;
				page_release();
				return;
			}
			armed = true;
			edge_committed = true;
		}
		// The travel that armed it counts, so the sheet is already under the
		// finger rather than a dozen pixels behind it.
		sheet_drag_update(dy);
		return;
	}
	if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		tracking = false;
		if (armed) {
			armed = false;
			sheet_drag_end();
			lv_async_call(edge_committed_clear_cb, NULL);
		}
	}
}

void coverflow_attach_edge(lv_obj_t *grid, gui_config_t *cfg) {
	if (!grid) {
		return;
	}
	void *band = (void *)(uintptr_t)(cfg->screen_height - CF_EDGE_H);
	lv_obj_add_event_cb(grid, edge_drag_cb, LV_EVENT_PRESSED, band);
	lv_obj_add_event_cb(grid, edge_drag_cb, LV_EVENT_PRESSING, band);
	lv_obj_add_event_cb(grid, edge_drag_cb, LV_EVENT_RELEASED, band);
	lv_obj_add_event_cb(grid, edge_drag_cb, LV_EVENT_PRESS_LOST, band);
}

// ---------------------------------------------------------------------------
// building it
// ---------------------------------------------------------------------------

// The theme changed under the page.
//
// The title's colour is set on the object rather than through a style, so it
// does not follow on its own and would leave the album name white on white in
// the light theme. The records are worse than that -- the card is PAINTED into
// every face, so a theme change leaves six squares carrying the old colour.
// They are
// thrown away and asked for again, which is a handful of reads from the
// thumbnail database and happens when somebody changes the theme, not while
// anything is moving.
static void refresh_theme(void) {
	if (title_label) {
		lv_obj_set_style_text_color(title_label, theme()->text_primary, 0);
	}
	if (!sheet_ready) {
		return;
	}
	for (int i = 0; i < CF_SLOTS; i++) {
		if (slots[i].requested) {
			coverloader_release(slot_id(i));
			slots[i].requested = false;
		}
		slots[i].index = -1;
		slots[i].settled = false;
		face_reset(&slots[i]);
	}
	layout_base = INT32_MIN;
	relayout();
	lv_timer_resume(poll_timer);
}

// Nearest last, so the middle record sits on top of the pile and the ones
// beside it tuck behind it. Set once for the column: a place never changes
// its distance from the middle there, so re-stacking them on every frame of
// a drag would be six invalidations a frame for an order that cannot have
// changed. The row restacks by |d| instead (reorder_h); switching back to
// the column restores this order.
static void stack_place_order(void) {
	h_order_valid = false;
	for (int away = CF_SLOTS; away >= 0; away--) {
		for (int i = 0; i < CF_SLOTS; i++) {
			int dist = i - CF_BEFORE;
			if ((dist < 0 ? -dist : dist) == away) {
				lv_obj_move_foreground(slots[i].image);
			}
		}
	}
}

void coverflow_init(gui_config_t *cfg) {
	sheet_h = cfg->screen_height;

	sheet = lv_obj_create(lv_layer_top());
	lv_obj_remove_style_all(sheet);
	lv_obj_add_style(sheet, &theme_style_screen, 0);
	lv_obj_set_size(sheet, cfg->screen_width, cfg->screen_height);
	lv_obj_set_pos(sheet, 0, sheet_h);
	lv_obj_set_scrollable(sheet, false);
	lv_obj_set_hidden(sheet, true);
	// The sheet covers the page underneath: a press that lands on it must not
	// reach through to whatever it is covering.
	lv_obj_set_clickable(sheet, true);

	// The grip. It sits just under the status bar, above everything, and the
	// column is not allowed to reach it.
	bar_hit = lv_obj_create(sheet);
	lv_obj_remove_style_all(bar_hit);
	lv_obj_set_size(bar_hit, CF_BAR_HIT_W, CF_BAR_HIT_H);
	lv_obj_align(bar_hit, LV_ALIGN_TOP_MID, 0, cfg->top_bar_height + CF_BAR_TOP);
	lv_obj_set_scrollable(bar_hit, false);
	lv_obj_set_clickable(bar_hit, true);
	lv_obj_add_event_cb(bar_hit, bar_drag_cb, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(bar_hit, bar_drag_cb, LV_EVENT_PRESSING, NULL);
	lv_obj_add_event_cb(bar_hit, bar_drag_cb, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(bar_hit, bar_drag_cb, LV_EVENT_PRESS_LOST, NULL);

	lv_obj_t *bar = lv_image_create(bar_hit);
	lv_image_set_src(bar, &icon_control_center_line);
	lv_obj_add_style(bar, &theme_style_icon, 0);
	lv_obj_set_style_image_opa(bar, LV_OPA_60, 0);
	lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);

	// Everything that scrolls lives in here and is clipped to it, which is how a
	// record on its way past the top edge stops at the grip instead of sliding
	// over it.
	int top = cfg->top_bar_height + CF_BAR_TOP + CF_BAR_HIT_H;
	int bottom = 74; // the album name below the crate
	int height = cfg->screen_height - top - bottom;
	viewport = lv_obj_create(sheet);
	lv_obj_remove_style_all(viewport);
	lv_obj_set_size(viewport, cfg->screen_width, height);
	lv_obj_set_pos(viewport, 0, top);
	lv_obj_set_scrollable(viewport, false);
	lv_obj_set_clickable(viewport, true);
	lv_obj_add_event_cb(viewport, column_drag_cb, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(viewport, column_drag_cb, LV_EVENT_PRESSING, NULL);
	lv_obj_add_event_cb(viewport, column_drag_cb, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(viewport, column_drag_cb, LV_EVENT_PRESS_LOST, NULL);

	mid_x = cfg->screen_width / 2;
	// From the numbers, not from the object: a size just set is not a size LVGL
	// has laid out yet, so asking for it here returns zero.
	mid_y = height / 2;
	viewport_h = height;

	// The light. Created before the records, so it stays behind all six of them:
	// the part of the halo that falls inside the sleeve has to be covered by the
	// sleeve, or the picture would sit in a coloured fog. Painted and placed per
	// frame in place_glow().
	//
	// An image and not a plain object, and that is not only about how it is
	// drawn. A plain object is clickable the moment it is made, and this one
	// covers the middle of the record, so it would swallow every press landing
	// on the sleeve: the record could not be tapped to turn it over and a drag
	// beginning on it would move nothing. An image is not clickable, so the
	// press reaches the column underneath.
	// The map itself is not made here: it belongs to the sheet being up, and
	// buffers_alloc() asks for it along with the faces.
	glow_obj = lv_image_create(viewport);
	lv_obj_set_hidden(glow_obj, true);

	for (int i = 0; i < CF_SLOTS; i++) {
		cf_slot_t *slot = &slots[i];
		slot->index = -1;
		slot->warp_h = -1;
		slot->h_size = -1;
		slot->out_w = slot->out_h = 0;
		slot->refl_ext = 0;
		slot->image = lv_image_create(viewport);
		lv_obj_set_event_bubble(slot->image, true);
		lv_obj_set_hidden(slot->image, true);
	}

	stack_place_order();

	// One line, and it travels when the name outgrows it -- the same scrolling
	// label the player, the control centre and the screensaver use, faded at the
	// edge rather than cut off. An album called "Agaetis byrjun" fits; one
	// called "The Rise and Fall of Ziggy Stardust and the Spiders from Mars"
	// does not, and a row of dots is a worse answer than reading it.
	title_label = lv_label_create(sheet);
	lv_obj_set_width(title_label, cfg->screen_width - 2 * cfg->padding);
	lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(title_label, &font_ui_24, 0);
	scrolltext_apply(title_label);
	lv_obj_align(title_label, LV_ALIGN_BOTTOM_MID, 0, -34);

	empty_label = lv_label_create(sheet);
	lv_label_set_long_mode(empty_label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(empty_label, cfg->screen_width - 2 * cfg->padding);
	lv_obj_set_style_text_align(empty_label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_style(empty_label, &theme_style_text_dim, 0);
	lv_label_set_text(empty_label, tr("library_empty_note"));
	lv_obj_align(empty_label, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_hidden(empty_label, true);

	// The back of the record. Built once and kept hidden: it is the same card
	// every time, only its contents change.
	back_veil = lv_obj_create(sheet);
	lv_obj_remove_style_all(back_veil);
	lv_obj_set_size(back_veil, lv_pct(100), lv_pct(100));
	lv_obj_set_style_bg_color(back_veil, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(back_veil, LV_OPA_60, 0);
	lv_obj_set_scrollable(back_veil, false);
	lv_obj_set_clickable(back_veil, true);
	lv_obj_set_hidden(back_veil, true);
	lv_obj_add_event_cb(back_veil, back_veil_clicked_cb, LV_EVENT_CLICKED, NULL);

	back_card = lv_obj_create(back_veil);
	lv_obj_add_style(back_card, &theme_style_card, 0);
	lv_obj_set_size(back_card, CF_BACK_W, CF_BACK_H_MIN);
	theme_set_radius(back_card, CF_BACK_RADIUS, 0);
	// theme_style_card sets three colours and nothing else, so what LVGL's own
	// default put on the object -- a two-pixel border, a five-pixel radius, an
	// outline on focus -- is still there until it is taken off by hand.
	lv_obj_set_style_border_width(back_card, 0, 0);
	lv_obj_set_style_outline_width(back_card, 0, 0);
	lv_obj_set_style_shadow_width(back_card, 0, 0);
	lv_obj_set_style_pad_all(back_card, 0, 0);
	lv_obj_align(back_card, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_scrollable(back_card, false);
	// A tap on the card is not a tap on the veil: the list under it is scrolled
	// with a finger, and every scroll would otherwise close the card.
	lv_obj_set_event_bubble(back_card, false);
	lv_obj_set_clickable(back_card, true);

	// What is printed on the back, at a width that never changes. The card
	// narrows over it and clips it, which is what turning looks like from the
	// front -- and it means the turn does not re-flow the text: with the
	// contents sized to the card, every frame of it re-wrapped the album title
	// and re-laid out twenty-odd rows underneath.
	back_body = lv_obj_create(back_card);
	lv_obj_remove_style_all(back_body);
	lv_obj_set_width(back_body, CF_BACK_BODY_W);
	lv_obj_set_height(back_body, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(back_body, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(back_body, 0, 0);
	lv_obj_align(back_body, LV_ALIGN_CENTER, 0, 0);
	lv_obj_set_scrollable(back_body, false);
	lv_obj_set_event_bubble(back_body, true);

	// The shared style and not a colour of its own. This card is built once at
	// startup and only ever has its text replaced, so a hand-set colour here
	// was the palette of the moment the player booted in -- and stayed that way
	// for the life of the process, while everything around it followed the
	// theme. The album name on the back of the record was white on white.
	back_title = lv_label_create(back_body);
	lv_label_set_long_mode(back_title, LV_LABEL_LONG_DOT);
	lv_obj_set_width(back_title, lv_pct(100));
	lv_obj_add_style(back_title, &theme_style_text, 0);
	lv_obj_set_style_text_font(back_title, &font_ui_24_bold, 0);

	back_sub = lv_label_create(back_body);
	lv_label_set_long_mode(back_sub, LV_LABEL_LONG_DOT);
	lv_obj_set_width(back_sub, lv_pct(100));
	lv_obj_add_style(back_sub, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(back_sub, &font_ui_18, 0);
	lv_obj_set_style_pad_top(back_sub, 2, 0);
	lv_obj_set_style_pad_bottom(back_sub, 12, 0);

	back_list = lv_obj_create(back_body);
	lv_obj_remove_style_all(back_list);
	lv_obj_set_width(back_list, lv_pct(100));
	lv_obj_set_height(back_list, LV_SIZE_CONTENT);
	// Short records make a short card; long ones stop here and scroll.
	lv_obj_set_style_max_height(back_list, CF_BACK_LIST_MAX, 0);
	lv_obj_set_flex_flow(back_list, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_pad_row(back_list, 0, 0);
	lv_obj_set_scroll_dir(back_list, LV_DIR_VER);
	lv_obj_set_scrollbar_mode(back_list, LV_SCROLLBAR_MODE_OFF);

	// One frame, not a couple of hundred milliseconds: while the column is
	// being scrolled this is what decides how long a record entering from an
	// edge stays blank AFTER its cover has already been read. It pauses itself
	// the moment nothing is outstanding, so a crate standing still costs
	// nothing at all.
	poll_timer = lv_timer_create(poll_cb, 33, NULL);
	lv_timer_pause(poll_timer);

	refresh_theme();
	theme_register_refresh(refresh_theme);

	coverloader_start();
}
