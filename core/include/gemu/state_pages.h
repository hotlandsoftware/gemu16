#pragma once
/*
 * Memory in a save state, a page at a time: the pages that aren't all zero
 * (a whole state has to fit a segment, and most programs use a few KB), a
 * map of the pages, then those pages.  GEMU saves the whole of it; a
 * machine's memory is one item either way, under the same name.
 */
#include "gemu/dev/device.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t *mem;           /* pages * 256 bytes, in one segment */
    unsigned pages;         /* 1-256 */
} GemuPages;

bool gemu_state_pages(GemuDevice *d, const char *name, GemuPages *p);
