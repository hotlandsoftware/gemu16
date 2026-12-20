/* Memory in a save state: see gemu/state_pages.h. */
#include "gemu/state_pages.h"
#include "gemu/dev/state.h"
#include <string.h>

#ifndef GEMU_LITE

static bool page_used(const uint8_t *p) {
    for (unsigned i = 0; i < 256; i++)
        if (p[i]) return true;
    return false;
}

static void pages_save(void *ud, GemuStateWriter *w) {
    const GemuPages *pg = ud;
    uint8_t map[32];
    memset(map, 0, sizeof map);
    for (unsigned p = 0; p < pg->pages; p++)
        if (page_used(pg->mem + (p << 8))) map[p >> 3] |= 1u << (p & 7);
    gemu_state_write(w, map, (pg->pages + 7) / 8);
    for (unsigned p = 0; p < pg->pages; p++)
        if (map[p >> 3] >> (p & 7) & 1) gemu_state_write(w, pg->mem + (p << 8), 256);
}

static bool pages_check(void *ud, GemuStateReader *r) {
    const GemuPages *pg = ud;
    uint8_t map[32];
    uint32_t n = 0;
    if (!gemu_state_read(r, map, (pg->pages + 7) / 8)) return false;
    for (unsigned p = 0; p < pg->pages; p++) n += map[p >> 3] >> (p & 7) & 1;
    return gemu_state_left(r) == n * 256;
}

static bool pages_load(void *ud, GemuStateReader *r) {
    const GemuPages *pg = ud;
    uint8_t map[32];
    if (!gemu_state_read(r, map, (pg->pages + 7) / 8)) return false;
    for (unsigned p = 0; p < pg->pages; p++) {
        if (!(map[p >> 3] >> (p & 7) & 1)) memset(pg->mem + (p << 8), 0, 256);
        else if (!gemu_state_read(r, pg->mem + (p << 8), 256)) return false;
    }
    return true;
}

bool gemu_state_pages(GemuDevice *d, const char *name, GemuPages *p) {
    return gemu_state_add_custom(d, name, pages_save, pages_check, pages_load, p);
}
#else
/* (GEMU Lite: no save states - dev/state.c) */
bool gemu_state_pages(GemuDevice *d, const char *name, GemuPages *p) {
    return gemu_state_add_custom(d, name, NULL, NULL, NULL, p);
}
#endif
