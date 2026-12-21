#include "gemu/memory.h"
#include <stdio.h>
#include <malloc.h>
#include <dos.h>

bool gemu_mem_load_file(GemuMemory *m, uint32_t addr, const char *path, uint32_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);

    if (sz < 0 || addr > m->size || (uint32_t)sz > m->size - addr) {
        fclose(f);
        return false;
    }

    /* (64 KB is one more than a size_t holds) */
    uint32_t done = 0;
    while (done < (uint32_t)sz) {
        size_t n = (uint32_t)sz - done > 0x8000u ? 0x8000u : (size_t)((uint32_t)sz - done);
        if (fread(m->data + (size_t)(addr + done), 1, n, f) != n) break;
        done += n;
    }
    fclose(f);

    if (out_len) *out_len = done;
    return done == (uint32_t)sz;
}

/* ── Memory past 64 KB (GEMU16) ──────────────────────────────────────────── */
#ifdef GEMU_REALMODE
/* (real mode: fixed blocks, placed low, not halloc's locked moveable ones
 * among the code: see rm_alloc.c) */
void __huge *gemu_rm_huge_alloc(unsigned long size);
void gemu_rm_huge_free(void __huge *p);

uint8_t __huge *gemu_huge_alloc(uint32_t size) {
    return (uint8_t __huge *)gemu_rm_huge_alloc(size);
}

void gemu_huge_free(uint8_t __huge *p) {
    gemu_rm_huge_free(p);
}
#else
uint8_t __huge *gemu_huge_alloc(uint32_t size) {
    uint8_t __huge *p = halloc((long)(size ? size : 1u), 1);
    if (!p) { _heapshrink(); p = halloc((long)(size ? size : 1u), 1); }
    if (p && FP_OFF(p) != 0) { hfree(p); p = NULL; }
    return p;
}

void gemu_huge_free(uint8_t __huge *p) {
    if (p) hfree(p);
}
#endif

uint8_t __huge *gemu_huge_read(FILE *f, uint32_t size) {
    uint8_t __huge *p = gemu_huge_alloc(size);
    /* 32 KB at a time from the block's start: no piece crosses a segment */
    for (uint32_t at = 0; p && at < size; at += 0x8000uL) {
        size_t k = size - at < 0x8000uL ? (size_t)(size - at) : 0x8000u;
        if (fread((uint8_t *)(p + at), 1, k, f) != k) { gemu_huge_free(p); p = NULL; }
    }
    return p;
}
