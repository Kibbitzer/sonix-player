#ifndef FONTS_H
#define FONTS_H

#include <stdbool.h>

#include "lvgl/lvgl.h"

// The UI fonts -- every size the interface draws with.
//
// There are no fonts inside the binary. Everything is rendered through
// FreeType from the faces shipped in /usr/resource/sonix/fonts:
//
//   default.otf   MiSans Regular -- Latin, Greek, Cyrillic, kana, full CJK
//   default-medium.otf / default-semibold.otf   MiSans Medium and SemiBold
//   bold.otf      optional bold weight for the headings; regular stands in
//                 when it is not there
//   inter*.ttf, roboto*.ttf, roboto-condensed*.ttf, ibm-plex-sans*.ttf,
//   ibm-plex-sans-condensed*.ttf   bundled Regular/Bold/Medium/SemiBold families
//   segoe*.*       optional user-provided Segoe UI family
//   korean.otf    Hangul, and the few Japanese marks MiSans lacks (the
//                 middle dot, the wave dash): a subset of Pretendard
//                 matched to MiSans
//   thai.otf      MiSans Thai
//   arabic.otf    MiSans Arabic
//   hebrew.otf    Noto Sans Hebrew
//   japanese.otf  FOT-Rodin, for kana, kanji and CJK punctuation when the
//                 interface is in Japanese
//
// The last five each have a -bold file for the bold sizes, optional like
// bold.otf. fonts_init() opens them once and builds one fallback chain per
// size: default answers first, Korean, Thai, etc. fill in what it lacks.
// In Japanese, Rodin answers the CJK letters ahead of default (see fonts.c).
// FreeType maps the files -- nothing is decoded up front -- and rendered
// glyphs live in the shared FTC cache (LV_FREETYPE_CACHE_FT_GLYPH_CNT), so
// memory stays flat no matter how much text is on screen.
//
// Arabic is drawn right to left and in its joined forms by LVGL itself
// (LV_USE_BIDI and LV_USE_ARABIC_PERSIAN_CHARS in lv_conf.h); the face only
// has to carry the presentation forms, which MiSans Arabic does.
//
// These are real objects, not pointers, so `&font_ui_24` is a valid
// lv_font_t * at every call site.

extern lv_font_t font_ui_14;
extern lv_font_t font_ui_16;
extern lv_font_t font_ui_18;
extern lv_font_t font_ui_20;
extern lv_font_t font_ui_20_bold; // bold text in the release notes of the update card
extern lv_font_t font_ui_22;
extern lv_font_t font_ui_22_bold; // headings in the release notes of the update card
extern lv_font_t font_ui_24;
extern lv_font_t font_ui_24_bold;
extern lv_font_t font_ui_26;
extern lv_font_t font_ui_28;
extern lv_font_t font_ui_32;
// The A and B letters on the Gearboy buttons, nothing else: on a 110 pixel
// circle the regular weight is lost.
extern lv_font_t font_ui_36_bold;
// The letter shown in the middle of the screen while the A-Z list index is in
// use: one letter at a time, and it has to read from a distance.
extern lv_font_t font_ui_64_bold;
extern lv_font_t font_ui_72; // the screensaver's clock, nothing else is this big

// Loads the faces and fills the objects above. Must run after lv_init() (it
// uses LVGL's FreeType binding) and before the first widget is created.
// Returns false when the default face could not be opened at all -- nothing
// can be drawn without it, so the caller should treat that as fatal.
bool fonts_init(void);

// Opens the interface's current family and weight, with its script fallback
// chain, at an arbitrary pixel size -- for a face the fixed sizes do not keep.
// The caller owns the result and releases it with fonts_preview_close().
lv_font_t *fonts_preview_open(int size);
void fonts_preview_close(lv_font_t *font);

// Settings -> Appearance -> Text size, stored as [ui] text_size and read by
// fonts_init(). Values are kept stable so existing configs stay valid.
#define FONTS_TEXT_NORMAL 0
#define FONTS_TEXT_LARGE 1
#define FONTS_TEXT_SMALL 2
#define FONTS_TEXT_SIZE_COUNT 3

// The active text size (FONTS_TEXT_*).
int fonts_text_size(void);

// Switches the size on the running interface: the objects above are drawn at
// the other size from the next frame, and every page is measured and laid out
// again. Does not touch the config. False, changing nothing, when the faces
// cannot be opened at the new sizes.
bool fonts_set_text_size(int size);

// Settings -> Appearance -> Font, stored as [ui] font_family and read by
// fonts_init(). The families use regular/bold/medium/semibold files in the
// font directory: inter*.ttf, roboto*.ttf, roboto-condensed*.ttf,
// ibm-plex-sans*.ttf, ibm-plex-sans-condensed*.ttf and the optional
// user-provided segoe*.* files. A missing family file falls back to the
// default MiSans faces; scripts it lacks fall back to the default faces too.
#define FONTS_FAMILY_DEFAULT 0
#define FONTS_FAMILY_INTER 1
#define FONTS_FAMILY_ROBOTO 2
#define FONTS_FAMILY_SEGOE 3
#define FONTS_FAMILY_ROBOTO_CONDENSED 4
#define FONTS_FAMILY_IBM_PLEX_SANS 5
#define FONTS_FAMILY_IBM_PLEX_SANS_CONDENSED 6
#define FONTS_FAMILY_COUNT 7

int fonts_family(void);
bool fonts_set_family(int family);

// Settings -> Appearance -> Font weight, stored as [ui] font_weight and read
// by fonts_init(). Values 0/1 stay stable for existing configs.
// Fallback when a face is absent: Bold -> Regular;
// Medium -> Regular; SemiBold -> Medium -> Bold -> Regular.
// A missing family regular falls back to the default MiSans faces.
#define FONTS_WEIGHT_REGULAR 0
#define FONTS_WEIGHT_BOLD 1
#define FONTS_WEIGHT_MEDIUM 2
#define FONTS_WEIGHT_SEMIBOLD 3
#define FONTS_WEIGHT_COUNT 4

int fonts_weight(void);
bool fonts_set_weight(int weight);

// Called after every such switch, for a page that worked something out from a
// font when it was built and has to work it out again.
void fonts_register_change(void (*cb)(void));

// The language file whose interface draws CJK letters from japanese.otf.
#define FONTS_JAPANESE_LANGUAGE "Japanese"

// The interface language is about to become `name` (a language file's name,
// as lang_set() takes it). Call before lang_set(), so the relabelled pages are
// measured with the right faces.
void fonts_set_language(const char *name);

// For the developer options page: which font files are in use, e.g.
// "default.otf, default-medium.otf, bold.otf, Korean + Thai + Arabic".
// Never NULL.
const char *fonts_summary(void);

#endif // FONTS_H
