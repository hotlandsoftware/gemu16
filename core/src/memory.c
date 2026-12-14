#include "gemu/memory.h"
#include <stdio.h>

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
