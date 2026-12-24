#include "fonts.h"

#include "src/system/core/respath.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "lvgl/lvgl.h"
#include "lvgl/src/display/lv_display_private.h"

#include "src/system/core/config.h"
#include "src/system/core/lang.h"

// All text is drawn through LVGL's FreeType binding, from the faces the
// firmware ships in FONT_DIR. One FT_Face per file serves however many sizes
// use it; glyphs are rasterised on demand into a shared LRU cache.
//
// The lv_font_t objects the interface refers to (&font_ui_24 and friends) are
// statically allocated here and filled in by copying the fonts FreeType
// creates. The copy is safe because LVGL's FreeType callbacks reach their
// state only through font->dsc, which the copy carries along. The heap
// objects are deliberately never freed: they own the descriptors the copies
// point at, and live styles hold the fonts for the life of the process.

#define FONT_DIR SONIX_RESOURCE_DIR "/fonts"

// Host fallback: the copies in the repository, when there is no resource tree.
#ifdef HOST_BUILD
#define FONT_DIR_FALLBACK "assets/fonts"
#else
#define FONT_DIR_FALLBACK FONT_DIR
#endif

// The main faces ship as .ttf on some firmwares and .otf on others, and
// FreeType reads both. Each face is therefore a list of candidate names, tried
// in order, and the first one present wins. A default face that is not found
// means an interface with no text in it at all.
#define FACE_FILES(base)                                                                                               \
	{FONT_DIR "/" base ".ttf", FONT_DIR "/" base ".otf", FONT_DIR_FALLBACK "/" base ".ttf",                          \
	 FONT_DIR_FALLBACK "/" base ".otf", NULL}

static const char *const FONT_DEFAULT_FILES[] = FACE_FILES("default");
static const char *const FONT_DEFAULT_MEDIUM_FILES[] = FACE_FILES("default-medium");
static const char *const FONT_DEFAULT_SEMIBOLD_FILES[] = FACE_FILES("default-semibold");
static const char *const FONT_BOLD_FILES[] = FACE_FILES("bold");
static const char *const FONT_INTER_FILES[] = FACE_FILES("inter");
static const char *const FONT_INTER_MEDIUM_FILES[] = FACE_FILES("inter-medium");
static const char *const FONT_INTER_SEMIBOLD_FILES[] = FACE_FILES("inter-semibold");
static const char *const FONT_INTER_BOLD_FILES[] = FACE_FILES("inter-bold");
static const char *const FONT_ROBOTO_FILES[] = FACE_FILES("roboto");
static const char *const FONT_ROBOTO_MEDIUM_FILES[] = FACE_FILES("roboto-medium");
static const char *const FONT_ROBOTO_SEMIBOLD_FILES[] = FACE_FILES("roboto-semibold");
static const char *const FONT_ROBOTO_BOLD_FILES[] = FACE_FILES("roboto-bold");
static const char *const FONT_ROBOTO_CONDENSED_FILES[] = FACE_FILES("roboto-condensed");
static const char *const FONT_ROBOTO_CONDENSED_MEDIUM_FILES[] = FACE_FILES("roboto-condensed-medium");
static const char *const FONT_ROBOTO_CONDENSED_SEMIBOLD_FILES[] = FACE_FILES("roboto-condensed-semibold");
static const char *const FONT_ROBOTO_CONDENSED_BOLD_FILES[] = FACE_FILES("roboto-condensed-bold");
static const char *const FONT_IBM_PLEX_SANS_FILES[] = FACE_FILES("ibm-plex-sans");
static const char *const FONT_IBM_PLEX_SANS_MEDIUM_FILES[] = FACE_FILES("ibm-plex-sans-medium");
static const char *const FONT_IBM_PLEX_SANS_SEMIBOLD_FILES[] = FACE_FILES("ibm-plex-sans-semibold");
static const char *const FONT_IBM_PLEX_SANS_BOLD_FILES[] = FACE_FILES("ibm-plex-sans-bold");
static const char *const FONT_IBM_PLEX_SANS_CONDENSED_FILES[] = FACE_FILES("ibm-plex-sans-condensed");
static const char *const FONT_IBM_PLEX_SANS_CONDENSED_MEDIUM_FILES[] = FACE_FILES("ibm-plex-sans-condensed-medium");
static const char *const FONT_IBM_PLEX_SANS_CONDENSED_SEMIBOLD_FILES[] = FACE_FILES("ibm-plex-sans-condensed-semibold");
static const char *const FONT_IBM_PLEX_SANS_CONDENSED_BOLD_FILES[] = FACE_FILES("ibm-plex-sans-condensed-bold");
// Segoe UI is proprietary and not bundled; a user may add segoe.*,
// segoe-medium.*, segoe-semibold.* and segoe-bold.* to the font directory.
// Missing files fall back to default.
static const char *const FONT_SEGOE_FILES[] = FACE_FILES("segoe");
static const char *const FONT_SEGOE_MEDIUM_FILES[] = FACE_FILES("segoe-medium");
static const char *const FONT_SEGOE_SEMIBOLD_FILES[] = FACE_FILES("segoe-semibold");
static const char *const FONT_SEGOE_BOLD_FILES[] = FACE_FILES("segoe-bold");

// One row per family, indexed by FONTS_WEIGHT_*. The default MiSans family
// ships real Medium and SemiBold faces too; optional user faces fall back as
// documented in fonts.h.
static const char *const *const FAMILY_FILES[FONTS_FAMILY_COUNT][FONTS_WEIGHT_COUNT] = {
	[FONTS_FAMILY_DEFAULT] = {FONT_DEFAULT_FILES, FONT_BOLD_FILES, FONT_DEFAULT_MEDIUM_FILES,
							  FONT_DEFAULT_SEMIBOLD_FILES},
	[FONTS_FAMILY_INTER] = {FONT_INTER_FILES, FONT_INTER_BOLD_FILES, FONT_INTER_MEDIUM_FILES, FONT_INTER_SEMIBOLD_FILES},
	[FONTS_FAMILY_ROBOTO] = {FONT_ROBOTO_FILES, FONT_ROBOTO_BOLD_FILES, FONT_ROBOTO_MEDIUM_FILES,
							 FONT_ROBOTO_SEMIBOLD_FILES},
	[FONTS_FAMILY_SEGOE] = {FONT_SEGOE_FILES, FONT_SEGOE_BOLD_FILES, FONT_SEGOE_MEDIUM_FILES,
							FONT_SEGOE_SEMIBOLD_FILES},
	[FONTS_FAMILY_ROBOTO_CONDENSED] = {FONT_ROBOTO_CONDENSED_FILES, FONT_ROBOTO_CONDENSED_BOLD_FILES,
									FONT_ROBOTO_CONDENSED_MEDIUM_FILES, FONT_ROBOTO_CONDENSED_SEMIBOLD_FILES},
	[FONTS_FAMILY_IBM_PLEX_SANS] = {FONT_IBM_PLEX_SANS_FILES, FONT_IBM_PLEX_SANS_BOLD_FILES,
									FONT_IBM_PLEX_SANS_MEDIUM_FILES, FONT_IBM_PLEX_SANS_SEMIBOLD_FILES},
	[FONTS_FAMILY_IBM_PLEX_SANS_CONDENSED] = {FONT_IBM_PLEX_SANS_CONDENSED_FILES,
											FONT_IBM_PLEX_SANS_CONDENSED_BOLD_FILES,
											FONT_IBM_PLEX_SANS_CONDENSED_MEDIUM_FILES,
											FONT_IBM_PLEX_SANS_CONDENSED_SEMIBOLD_FILES},
};

// The scripts MiSans has no letters for, one face each, chained behind the
// main face so they only answer for what it lacks. The bold file is optional:
// the regular one stands in at the bold sizes when it is not there.
typedef struct {
	const char *name; // for the summary
	const char *const regular_files[5];
	const char *const bold_files[5];
	// Letters drawn this much higher than the file places them, in
	// thousandths of the size. See ARABIC_RAISE.
	int raise_per_mille;
	const char *regular; // the files found, or NULL
	const char *bold;
	bool used;
} script_face_t;

// MiSans Arabic sits lower than MiSans. Its tails, and the dots under them,
// reach 0.39 em below the baseline, where a line here has room for 0.28 (the
// main face's descent), and a label cuts off whatever passes its bottom edge:
// the two dots of a final ya were not drawn at all. Raised by this much, the
// deepest of the common letters ends where the line does.
#define ARABIC_RAISE 105

// Rodin, for Japanese. Chained right behind the main face and silent unless
// the interface is in Japanese; see japanese_ui below.
static script_face_t japanese = {"Japanese", FACE_FILES("japanese"), FACE_FILES("japanese-bold"), 0, NULL, NULL,
								 false};

static script_face_t scripts[] = {
	{"Korean", FACE_FILES("korean"), FACE_FILES("korean-bold"), 0, NULL, NULL, false},
	{"Thai", FACE_FILES("thai"), FACE_FILES("thai-bold"), 0, NULL, NULL, false},
	{"Arabic", FACE_FILES("arabic"), FACE_FILES("arabic-bold"), ARABIC_RAISE, NULL, NULL, false},
	{"Hebrew", FACE_FILES("hebrew"), FACE_FILES("hebrew-bold"), 0, NULL, NULL, false},
};

#define SCRIPT_COUNT (sizeof(scripts) / sizeof(scripts[0]))

static const char *basename_of(const char *path) {
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

// The one that exists, or NULL.
static const char *first_present(const char *const *candidates) {
	for (int i = 0; candidates[i]; i++) {
		if (access(candidates[i], R_OK) == 0) {
			return candidates[i];
		}
	}
	return NULL;
}

lv_font_t font_ui_14;
lv_font_t font_ui_16;
lv_font_t font_ui_18;
lv_font_t font_ui_20;
lv_font_t font_ui_20_bold;
lv_font_t font_ui_22;
lv_font_t font_ui_22_bold;
lv_font_t font_ui_24;
lv_font_t font_ui_24_bold;
lv_font_t font_ui_26;
lv_font_t font_ui_28;
lv_font_t font_ui_32;
lv_font_t font_ui_36_bold;
lv_font_t font_ui_64_bold;
lv_font_t font_ui_72;

typedef struct {
	lv_font_t *font;
	int size;
	bool bold;
} ui_font_t;

static const ui_font_t ui_fonts[] = {
	{&font_ui_14, 14, false}, {&font_ui_16, 16, false}, {&font_ui_18, 18, false},
	{&font_ui_20, 20, false}, {&font_ui_22, 22, false}, {&font_ui_24, 24, false},
	{&font_ui_26, 26, false}, {&font_ui_28, 28, false}, {&font_ui_32, 32, false},
	{&font_ui_72, 72, false}, {&font_ui_20_bold, 20, true}, {&font_ui_22_bold, 22, true}, {&font_ui_24_bold, 24, true}, {&font_ui_36_bold, 36, true},
	{&font_ui_64_bold, 64, true},
};

#define UI_FONT_COUNT (sizeof(ui_fonts) / sizeof(ui_fonts[0]))

static char summary[160] = "";

// Settings -> Appearance -> Text size. The small sizes -- the ones secondary
// lines, notes, clocks and counters are set in -- are drawn a step or more
// larger (Large) or smaller (Small); headings, big numbers and the
// screensaver's clock stay as they are, since those were never hard to read.
// The objects keep their names: font_ui_22 is whatever 22 is drawn at, so
// every page follows without being told.
typedef struct {
	int size;
	int normal_size;
} text_step_t;

static const text_step_t LARGE_STEPS[] = {
	{14, 17}, {16, 19}, {18, 21}, {20, 23}, {22, 25}, {24, 26},
};
static const text_step_t SMALL_STEPS[] = {
	{14, 12}, {16, 13}, {18, 15}, {20, 16}, {22, 18}, {24, 20},
	{26, 21}, {28, 23}, {32, 26},
};

static int text_size = FONTS_TEXT_NORMAL;
static int font_family = FONTS_FAMILY_DEFAULT;
static int font_weight = FONTS_WEIGHT_REGULAR;

static int drawn_size(int size, int mode) {
	const text_step_t *steps = NULL;
	size_t count = 0;
	if (mode == FONTS_TEXT_LARGE) {
		steps = LARGE_STEPS;
		count = sizeof(LARGE_STEPS) / sizeof(LARGE_STEPS[0]);
	} else if (mode == FONTS_TEXT_SMALL) {
		steps = SMALL_STEPS;
		count = sizeof(SMALL_STEPS) / sizeof(SMALL_STEPS[0]);
	} else {
		return size;
	}
	for (size_t i = 0; i < count; i++) {
		if (steps[i].size == size) {
			return steps[i].normal_size;
		}
	}
	return size;
}

int fonts_text_size(void) { return text_size; }
int fonts_family(void) { return font_family; }
int fonts_weight(void) { return font_weight; }

// The three sets of fonts, normal, large and small, each built the first time
// it is needed and then kept: switching back and forth copies one set into the
// objects above and opens nothing. A size the chosen set does not change is
// another built set's font, not a second copy of it.
static lv_font_t sets[FONTS_TEXT_SIZE_COUNT][UI_FONT_COUNT];
static bool set_built[FONTS_TEXT_SIZE_COUNT];

static const char *face_file[FONTS_WEIGHT_COUNT];

static void select_family_files(int family) {
	const char *const *const *files = FAMILY_FILES[family];
	const char *regular = first_present(files[FONTS_WEIGHT_REGULAR]);
	if (!regular) {
		// Family file missing: fall back to the default faces.
		files = FAMILY_FILES[FONTS_FAMILY_DEFAULT];
		regular = first_present(files[FONTS_WEIGHT_REGULAR]);
	}
	face_file[FONTS_WEIGHT_REGULAR] = regular;

	const char *bold = first_present(files[FONTS_WEIGHT_BOLD]);
	const char *medium = first_present(files[FONTS_WEIGHT_MEDIUM]);
	const char *semibold = first_present(files[FONTS_WEIGHT_SEMIBOLD]);
	// Missing weight faces: Bold -> Regular;
	// Medium -> Regular; SemiBold -> Medium -> Bold -> Regular.
	face_file[FONTS_WEIGHT_BOLD] = bold ? bold : regular;
	face_file[FONTS_WEIGHT_MEDIUM] = medium ? medium : regular;
	face_file[FONTS_WEIGHT_SEMIBOLD] = semibold ? semibold : medium ? medium : bold ? bold : regular;
}

static lv_font_t *open_face(const char *path, int size) {
	if (access(path, R_OK) != 0) {
		return NULL;
	}
	return lv_freetype_font_create(path, LV_FREETYPE_FONT_RENDER_MODE_BITMAP, (uint32_t)size,
								   LV_FREETYPE_FONT_STYLE_NORMAL);
}

// LVGL's FreeType lookup, which every face starts with. A raised face goes
// through it and then moves the glyph up by the pixels kept in its user_data.
static bool (*freetype_glyph_dsc)(const lv_font_t *, lv_font_glyph_dsc_t *, uint32_t, uint32_t);

static bool raised_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter,
							 uint32_t letter_next) {
	if (!freetype_glyph_dsc(font, dsc, letter, letter_next)) {
		return false;
	}
	dsc->ofs_y += (int32_t)(intptr_t)font->user_data;
	return true;
}

// With the interface in Japanese, kana, kanji and the CJK punctuation and
// full-width forms are drawn from Rodin rather than MiSans, whose kanji are
// the Chinese shapes. The main face then passes on those letters, Rodin
// answers them, and a copy of the main face at the end of the chain covers the
// kanji Rodin does not have. In any other language Rodin passes on everything
// and the chain behaves as if it were not there.
static bool japanese_ui;

static bool is_cjk(uint32_t letter) {
	return (letter >= 0x3000 && letter <= 0x33FF) || // punctuation, kana, enclosed and compatibility forms
		   (letter >= 0x3400 && letter <= 0x4DBF) || // extension A
		   (letter >= 0x4E00 && letter <= 0x9FFF) || // unified ideographs
		   (letter >= 0xF900 && letter <= 0xFAFF) || // compatibility ideographs
		   (letter >= 0xFF00 && letter <= 0xFFEF);	 // full-width and half-width forms
}

static bool main_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter, uint32_t letter_next) {
	if (japanese_ui && is_cjk(letter)) {
		return false;
	}
	return freetype_glyph_dsc(font, dsc, letter, letter_next);
}

static bool japanese_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter,
							   uint32_t letter_next) {
	if (!japanese_ui) {
		return false;
	}
	return freetype_glyph_dsc(font, dsc, letter, letter_next);
}

static void raise_face(lv_font_t *face, int size, int per_mille) {
	int pixels = (size * per_mille + 500) / 1000;
	if (pixels <= 0) {
		return;
	}
	freetype_glyph_dsc = face->get_glyph_dsc;
	face->user_data = (void *)(intptr_t)pixels;
	face->get_glyph_dsc = raised_glyph_dsc;
}

// The bundled families' TrueType metrics can put the baseline a pixel low
// or change the line height. Use the same line height and descent the MiSans
// faces get from FreeType (1326/1000 em, 282/1000 em), keeping the baseline
// in line with the others.
static void align_metrics(lv_font_t *face, int size) {
	int line_q6 = (size * 1326 * 64 + 500) / 1000;
	face->line_height = (line_q6 + 32) >> 6;
	face->base_line = (size * 282 + 999) / 1000;
}

// One size as the interface draws it: the main face with the other scripts
// chained behind. NULL when the main face cannot be opened.
static lv_font_t *open_chain(const ui_font_t *ui, int size) {
	// Bold headings always use the bold face. Body text uses the selected
	// weight. select_family_files() already resolved missing faces through
	// the fallback map, so head_file is NULL only when regular itself is.
	bool script_bold = ui->bold || font_weight == FONTS_WEIGHT_BOLD;
	const char *head_file = face_file[ui->bold ? FONTS_WEIGHT_BOLD : font_weight];
	lv_font_t *head = head_file ? open_face(head_file, size) : NULL;
	if (!head) {
		head = open_face(face_file[FONTS_WEIGHT_REGULAR], size);
	}
	if (!head) {
		fprintf(stderr, "fonts: cannot open %s at %dpx\n", face_file[FONTS_WEIGHT_REGULAR], size);
		return NULL;
	}
	// MiSans Medium/SemiBold are subsets without CJK: the full regular or bold
	// face goes last to answer everything they lack. The other families do not
	// carry CJK either, so a full default face goes behind them too.
	const char *base_file = NULL;
	if (font_family == FONTS_FAMILY_DEFAULT && !ui->bold) {
		if (font_weight == FONTS_WEIGHT_MEDIUM) {
			base_file = face_file[FONTS_WEIGHT_REGULAR];
		} else if (font_weight == FONTS_WEIGHT_SEMIBOLD) {
			base_file = face_file[FONTS_WEIGHT_BOLD];
		}
	} else if (font_family != FONTS_FAMILY_DEFAULT) {
		const char *const *default_files =
			FAMILY_FILES[FONTS_FAMILY_DEFAULT][script_bold ? FONTS_WEIGHT_BOLD : FONTS_WEIGHT_REGULAR];
		base_file = first_present(default_files);
	}
	if (base_file && head_file && strcmp(base_file, head_file) == 0) {
		base_file = NULL;
	}

	// Roboto's TrueType rounding puts its baseline a pixel low; the bundled
	// families keep the same line height and descent as MiSans.
	if (font_family == FONTS_FAMILY_ROBOTO || font_family == FONTS_FAMILY_ROBOTO_CONDENSED ||
		font_family == FONTS_FAMILY_IBM_PLEX_SANS || font_family == FONTS_FAMILY_IBM_PLEX_SANS_CONDENSED) {
		align_metrics(head, size);
	}

	freetype_glyph_dsc = head->get_glyph_dsc;
	lv_font_t *tail = head;

	lv_font_t *rodin = NULL;
	if (script_bold && japanese.bold) {
		rodin = open_face(japanese.bold, size);
	}
	if (!rodin && japanese.regular) {
		rodin = open_face(japanese.regular, size);
	}
	if (rodin) {
		head->get_glyph_dsc = main_glyph_dsc;
		rodin->get_glyph_dsc = japanese_glyph_dsc;
		tail->fallback = rodin;
		tail = rodin;
		japanese.used = true;
	}

	for (size_t i = 0; i < SCRIPT_COUNT; i++) {
		script_face_t *script = &scripts[i];
		lv_font_t *face = NULL;
		if (script_bold && script->bold) {
			face = open_face(script->bold, size);
		}
		if (!face && script->regular) {
			face = open_face(script->regular, size);
		}
		if (face) {
			if (script->raise_per_mille) {
				raise_face(face, size, script->raise_per_mille);
			}
			tail->fallback = face;
			tail = face;
			script->used = true;
		}
	}

	// The main face again, answering everything: the kanji Rodin lacks.
	if (rodin) {
		const char *again_file = base_file ? base_file : head_file;
		lv_font_t *again = again_file ? open_face(again_file, size) : NULL;
		if (!again) {
			again = open_face(face_file[FONTS_WEIGHT_REGULAR], size);
		}
		if (again) {
			tail->fallback = again;
			base_file = NULL;
		}
	}
	// Full-coverage base face at the end when Rodin did not already open it.
	if (base_file) {
		lv_font_t *base = open_face(base_file, size);
		if (base) {
			tail->fallback = base;
		}
	}
	return head;
}

// One face at an arbitrary size, in the interface's current family and weight,
// with the same script fallback chain as the fixed sizes. NULL when the main
// face cannot be opened.
lv_font_t *fonts_preview_open(int size) {
	return open_chain(&(ui_font_t){.bold = false}, size);
}

// Releases a face from fonts_preview_open() and every fallback it opened.
void fonts_preview_close(lv_font_t *font) {
	while (font) {
		const lv_font_t *next = font->fallback;
		lv_freetype_font_delete(font);
		font = (lv_font_t *)next;
	}
}

// Fills sets[mode]. The heap fonts FreeType creates are kept on purpose:
// their dsc is what the copies draw through.
static bool build_set(int mode) {
	if (set_built[mode]) {
		return true;
	}
	for (size_t i = 0; i < UI_FONT_COUNT; i++) {
		const ui_font_t *ui = &ui_fonts[i];
		int size = drawn_size(ui->size, mode);
		int reused = -1;
		for (int other = 0; other < FONTS_TEXT_SIZE_COUNT && reused < 0; other++) {
			if (other != mode && set_built[other] && drawn_size(ui->size, other) == size) {
				reused = other;
			}
		}
		if (reused >= 0) {
			sets[mode][i] = sets[reused][i];
			continue;
		}
		lv_font_t *head = open_chain(ui, size);
		if (!head) {
			return false;
		}
		sets[mode][i] = *head;
	}
	set_built[mode] = true;
	return true;
}

static void update_summary(void) {
	// Regular is always shown; the selected weight and bold (heading) face
	// follow when they are distinct files.
	const char *names[3] = {face_file[FONTS_WEIGHT_REGULAR], face_file[font_weight],
							face_file[FONTS_WEIGHT_BOLD]};
	const char *seen[3];
	int seen_count = 0;
	int len = 0;
	summary[0] = '\0';
	for (int i = 0; i < 3; i++) {
		if (!names[i]) {
			continue;
		}
		bool duplicate = false;
		for (int j = 0; j < seen_count; j++) {
			if (strcmp(seen[j], names[i]) == 0) {
				duplicate = true;
				break;
			}
		}
		if (duplicate) {
			continue;
		}
		seen[seen_count++] = names[i];
		if ((size_t)len < sizeof(summary)) {
			len += snprintf(summary + len, sizeof(summary) - (size_t)len, "%s%s", seen_count > 1 ? ", " : "",
							basename_of(names[i]));
		}
	}
	const char *sep = ", ";
	if (japanese.used && len > 0 && (size_t)len < sizeof(summary)) {
		len += snprintf(summary + len, sizeof(summary) - (size_t)len, "%s%s", sep, japanese.name);
		sep = " + ";
	}
	for (size_t i = 0; i < SCRIPT_COUNT && len > 0 && (size_t)len < sizeof(summary); i++) {
		if (scripts[i].used) {
			len += snprintf(summary + len, sizeof(summary) - (size_t)len, "%s%s", sep, scripts[i].name);
			sep = " + ";
		}
	}
}

bool fonts_init(void) {
	for (size_t i = 0; i < SCRIPT_COUNT; i++) {
		scripts[i].regular = first_present(scripts[i].regular_files);
		scripts[i].bold = first_present(scripts[i].bold_files);
	}
	japanese.regular = first_present(japanese.regular_files);
	japanese.bold = first_present(japanese.bold_files);
	japanese_ui = strcmp(lang_current(), FONTS_JAPANESE_LANGUAGE) == 0;

	text_size = (int)config_get_int("ui", "text_size", FONTS_TEXT_NORMAL);
	if (text_size < 0 || text_size >= FONTS_TEXT_SIZE_COUNT) {
		text_size = FONTS_TEXT_NORMAL;
	}
	font_family = (int)config_get_int("ui", "font_family", FONTS_FAMILY_DEFAULT);
	if (font_family < 0 || font_family >= FONTS_FAMILY_COUNT) {
		font_family = FONTS_FAMILY_DEFAULT;
	}
	font_weight = (int)config_get_int("ui", "font_weight", FONTS_WEIGHT_REGULAR);
	if (font_weight < 0 || font_weight >= FONTS_WEIGHT_COUNT) {
		font_weight = FONTS_WEIGHT_REGULAR;
	}
	select_family_files(font_family);

	if (!face_file[FONTS_WEIGHT_REGULAR]) {
		fprintf(stderr, "fonts: no default.ttf or default.otf in %s or %s\n", FONT_DIR, FONT_DIR_FALLBACK);
		return false;
	}

	if (!build_set(text_size)) {
		return false;
	}
	// Fill the static objects the interface points at.
	for (size_t i = 0; i < UI_FONT_COUNT; i++) {
		*ui_fonts[i].font = sets[text_size][i];
	}

	// Records the actual file names, so the log shows which container this
	// firmware ships.
	update_summary();

	char from[256];
	snprintf(from, sizeof(from), "%.*s",
			 (int)(basename_of(face_file[FONTS_WEIGHT_REGULAR]) - face_file[FONTS_WEIGHT_REGULAR] - 1),
			 face_file[FONTS_WEIGHT_REGULAR]);
	const char *size_name = text_size == FONTS_TEXT_LARGE ? "large text"
							: text_size == FONTS_TEXT_SMALL ? "small text"
														  : "normal text";
	fprintf(stderr, "fonts: %d sizes from %s (%s), %s\n", (int)UI_FONT_COUNT, from, summary, size_name);
	return true;
}

// ---------------------------------------------------------------------------
// Changing the size on a running interface
//
// Every label draws through the objects above, so copying the other set into
// them is most of the change: after that each object is told its style has
// changed, and LVGL measures the text again and lays the pages out around it.
//
// What LVGL cannot know about is a height a page worked out from a font when
// it was built -- a label pinned to one line, or capped at two, so that
// LV_LABEL_LONG_DOT cuts it there. Those are found by their value: a label
// whose height, or maximum height, is a whole number of its own font's lines
// (with the line spacing between them) is a label sized that way, and gets the
// same number of lines at the new size. Anything else the pages worked out
// from a font is theirs to redo, from a callback registered below.
// ---------------------------------------------------------------------------

#define FONTS_CHANGE_CALLBACKS 8
static void (*change_callbacks[FONTS_CHANGE_CALLBACKS])(void);
static int change_callback_count;

void fonts_register_change(void (*cb)(void)) {
	if (cb && change_callback_count < FONTS_CHANGE_CALLBACKS) {
		change_callbacks[change_callback_count++] = cb;
	}
}

// `value` again for the new line height, when it is one to three lines of the
// old one. Unchanged otherwise.
static int32_t rescale_lines(int32_t value, int32_t old_line, int32_t new_line, int32_t gap) {
	if (!LV_COORD_IS_PX(value) || old_line <= 0) {
		return value;
	}
	for (int32_t lines = 1; lines <= 3; lines++) {
		if (value == lines * old_line + (lines - 1) * gap) {
			return lines * new_line + (lines - 1) * gap;
		}
	}
	return value;
}

static void rescale_labels(lv_obj_t *obj, const int32_t *old_line) {
	if (lv_obj_check_type(obj, &lv_label_class)) {
		const lv_font_t *font = lv_obj_get_style_text_font(obj, LV_PART_MAIN);
		for (size_t i = 0; i < UI_FONT_COUNT; i++) {
			if (ui_fonts[i].font != font) {
				continue;
			}
			int32_t new_line = lv_font_get_line_height(font);
			if (new_line == old_line[i]) {
				break;
			}
			int32_t gap = lv_obj_get_style_text_line_space(obj, LV_PART_MAIN);
			int32_t height = lv_obj_get_style_height(obj, LV_PART_MAIN);
			int32_t scaled = rescale_lines(height, old_line[i], new_line, gap);
			if (scaled != height) {
				lv_obj_set_height(obj, scaled);
			}
			int32_t max_height = lv_obj_get_style_max_height(obj, LV_PART_MAIN);
			scaled = rescale_lines(max_height, old_line[i], new_line, gap);
			if (scaled != max_height) {
				lv_obj_set_style_max_height(obj, scaled, 0);
			}
			break;
		}
	}
	uint32_t count = lv_obj_get_child_count(obj);
	for (uint32_t i = 0; i < count; i++) {
		rescale_labels(lv_obj_get_child(obj, (int32_t)i), old_line);
	}
}

static void apply_font_set(void) {
	int32_t old_line[UI_FONT_COUNT];
	for (size_t i = 0; i < UI_FONT_COUNT; i++) {
		old_line[i] = lv_font_get_line_height(ui_fonts[i].font);
		*ui_fonts[i].font = sets[text_size][i];
	}

	// Every screen the display holds, the top and system layers included:
	// LVGL keeps those in the same list.
	for (lv_display_t *disp = lv_display_get_next(NULL); disp; disp = lv_display_get_next(disp)) {
		for (uint32_t i = 0; i < disp->screen_cnt; i++) {
			rescale_labels(disp->screens[i], old_line);
			lv_obj_refresh_style(disp->screens[i], LV_PART_ANY, LV_STYLE_PROP_ANY);
		}
	}
	for (int i = 0; i < change_callback_count; i++) {
		change_callbacks[i]();
	}
}

bool fonts_set_text_size(int size) {
	if (size < 0 || size >= FONTS_TEXT_SIZE_COUNT) {
		return false;
	}
	if (size == text_size) {
		return true;
	}
	if (!build_set(size)) {
		return false;
	}
	text_size = size;
	apply_font_set();
	fprintf(stderr, "fonts: %s text\n",
			size == FONTS_TEXT_LARGE ? "large" : size == FONTS_TEXT_SMALL ? "small" : "normal");
	return true;
}

static bool change_fonts(int family, int weight) {
	int previous_family = font_family;
	int previous_weight = font_weight;
	const char *previous_files[FONTS_WEIGHT_COUNT];
	memcpy(previous_files, face_file, sizeof(previous_files));

	font_family = family;
	font_weight = weight;
	select_family_files(family);
	for (int i = 0; i < FONTS_TEXT_SIZE_COUNT; i++) {
		set_built[i] = false;
	}
	if (!build_set(text_size)) {
		font_family = previous_family;
		font_weight = previous_weight;
		memcpy(face_file, previous_files, sizeof(previous_files));
		for (int i = 0; i < FONTS_TEXT_SIZE_COUNT; i++) {
			set_built[i] = false;
		}
		build_set(text_size);
		return false;
	}
	apply_font_set();
	update_summary();
	return true;
}

bool fonts_set_family(int family) {
	if (family < 0 || family >= FONTS_FAMILY_COUNT) {
		return false;
	}
	if (family == font_family) {
		return true;
	}
	if (!change_fonts(family, font_weight)) {
		return false;
	}
	fprintf(stderr, "fonts: family %d (%s)\n", family, summary);
	return true;
}

bool fonts_set_weight(int weight) {
	if (weight < 0 || weight >= FONTS_WEIGHT_COUNT) {
		return false;
	}
	if (weight == font_weight) {
		return true;
	}
	if (!change_fonts(font_family, weight)) {
		return false;
	}
	fprintf(stderr, "fonts: weight %d (%s)\n", weight, summary);
	return true;
}

void fonts_set_language(const char *name) {
	bool japanese_now = name && strcmp(name, FONTS_JAPANESE_LANGUAGE) == 0;
	if (japanese_now == japanese_ui) {
		return;
	}
	japanese_ui = japanese_now;

	// The kanji and kana already on screen change face: every label is
	// measured again.
	for (lv_display_t *disp = lv_display_get_next(NULL); disp; disp = lv_display_get_next(disp)) {
		for (uint32_t i = 0; i < disp->screen_cnt; i++) {
			lv_obj_refresh_style(disp->screens[i], LV_PART_ANY, LV_STYLE_PROP_ANY);
		}
	}
}

// Empty until the faces have been opened, which is before any page is built.
// The stand-in is resolved here rather than stored, so it follows the language
// the same way every other line on the page does.
const char *fonts_summary(void) { return summary[0] ? summary : tr("none"); }
