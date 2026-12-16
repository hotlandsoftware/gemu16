#pragma once
#include <stdbool.h>
#include <stdint.h>

/*
 * The monitor's screendump: GEMU's gemu/screendump.h.  A file named .png is
 * a PNG (stored, not compressed: no zlib), anything else a PPM; the same
 * bytes as GEMU's.  Says "screendump: saved 'FILE'" (gemu_log), or why
 * not (gemu_err).
 */
bool gemu_screendump_mono(const char *path, const uint8_t *pixels, int w, int h);
/* (palette indices: rgb[i] is pixel i's colour, 0xRRGGBB) */
bool gemu_screendump_indexed(const char *path, const uint8_t *px, const uint32_t *pal,
                             unsigned mask, int w, int h);
/* The same, for a picture of more than 64 KB: row y is rows[y]. */
bool gemu_screendump_indexed_rows(const char *path, const uint8_t *const *rows,
                                  const uint32_t *pal, unsigned mask, int w, int h);
