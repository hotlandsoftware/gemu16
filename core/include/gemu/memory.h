#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* A guest memory in one segment (64 KB at most). */
typedef struct GemuMemory {
    uint8_t *data;
    size_t   size;
} GemuMemory;

bool gemu_mem_load_file(GemuMemory *mem, uint32_t addr, const char *path, size_t *out_len);
