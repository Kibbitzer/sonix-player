#ifndef GUI_GBAPAGE_H
#define GUI_GBAPAGE_H

// The GBA cartridge scanner, shared by the unified emulator page
// (gearboypage.c, its GBA pill): valid .gba cartridges in Games/GBA
// on the card, named by header title (file name when the header has
// none), sorted by that name. Synchronous per candidate (one
// 256-byte header read), so no scan thread and no cartridge database
// (and no CRC lookup) between the file and the list.

#define GBA_PAGE_MAX_ROMS 128

typedef struct {
	char path[512];
	char name[128];
} gbarom_t;

// Fills `out` (at most `max` entries) and returns how many valid
// cartridges were found. Files failing the header check (Nintendo
// logo, fixed byte, size) are skipped, never listed.
int gbapage_scan(gbarom_t *out, int max, const char *sd_root);

#endif /* GUI_GBAPAGE_H */
