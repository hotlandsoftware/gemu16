#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>

/* A guest memory in one segment (64 KB at most: then data is its start). */
typedef struct GemuMemory {
    uint8_t *data;
    uint32_t size;
} GemuMemory;

bool gemu_mem_load_file(GemuMemory *mem, uint32_t addr, const char *path, uint32_t *out_len);

/* ── Memory past 64 KB (GEMU16) ──────────────────────────────────────────────
 * halloc()'s: zeroed, starting at a segment (FP_OFF 0), so a piece of 64 KB
 * or less at a multiple of its size never crosses a segment's end.  NULL:
 * none to be had (after the near heap gave back what it could). */
uint8_t __huge *gemu_huge_alloc(uint32_t size);
void            gemu_huge_free(uint8_t __huge *p);
/* size bytes from f into a new block: NULL on a short read too */
uint8_t __huge *gemu_huge_read(FILE *f, uint32_t size);
