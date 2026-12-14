#include "storage/tape.h"
#include "gemu/console.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define LEADER 512u      /* zero-bits before the header */
#define TAIL   64u       /* and after the checksum, so the monitor can finish the last byte */

void vip_tape_init(VipTape *t) {
    memset(t, 0, sizeof(*t));
}

void vip_tape_destroy(VipTape *t) { vip_tape_eject(t); }

bool vip_tape_load(VipTape *t, const char *path, uint16_t load_addr,
                   uint32_t start_cycle)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        gemu_err("gemu-rca tape: cannot open '%s'\n", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize <= 0 || fsize > (long)VIP_TAPE_MAX) {
        gemu_err("gemu-rca tape: file '%s' empty or too large (%ld bytes)\n", path, fsize);
        fclose(f);
        return false;
    }

    /* Header (start and end address, big-endian), program, checksum */
    unsigned n = (unsigned)fsize;
    uint8_t *b = malloc(n + 5);
    if (!b) {
        gemu_err("gemu-rca tape: out of memory\n");
        fclose(f);
        return false;
    }
    uint16_t end_addr = (uint16_t)(load_addr + n - 1u);
    b[0] = (uint8_t)(load_addr >> 8); b[1] = (uint8_t)load_addr;
    b[2] = (uint8_t)(end_addr  >> 8); b[3] = (uint8_t)end_addr;
    if (fread(b + 4, 1, n, f) != n) {
        gemu_err("gemu-rca tape: read error on '%s'\n", path);
        free(b);
        fclose(f);
        return false;
    }
    fclose(f);
    uint8_t cksum = 0;                          /* XOR of all data bytes */
    for (unsigned i = 0; i < n; i++) cksum ^= b[4 + i];
    b[4 + n] = cksum;

    vip_tape_eject(t);
    t->bytes   = b;
    t->n_bytes = n + 5;
    t->n_bits  = LEADER + (uint32_t)t->n_bytes * 8 + TAIL;
    vip_tape_rewind(t, start_cycle);
    snprintf(t->path, VIP_TAPE_PATH_MAX, "%s", path);

    gemu_log("gemu-rca tape: loaded '%s'  addr=0x%04X  %ld bytes  %lu bits\n",
             path, load_addr, fsize, (unsigned long)t->n_bits);
    return true;
}

void vip_tape_rewind(VipTape *t, uint32_t start_cycle) {
    t->bit_pos     = 0;
    t->phase       = 0;
    t->ef3         = 0;
    t->next_toggle = start_cycle + VIP_TAPE_HP_ZERO;
    t->playing     = t->n_bits > 0;
}

void vip_tape_eject(VipTape *t) {
    free(t->bytes);
    memset(t, 0, sizeof(*t));
}

/* Bit i of the stream, MSB first. */
static bool bit(const VipTape *t, uint32_t i) {
    if (i < LEADER) return false;
    i -= LEADER;
    unsigned at = (unsigned)(i >> 3);
    return i >> 3 < t->n_bytes && (t->bytes[at] >> (7 - ((unsigned)i & 7)) & 1);
}

int vip_tape_ef3(VipTape *t, uint32_t cycle_count) {
    if (!t->playing)
        return 0;

    /* Advance state while scheduled toggle is due */
    while (t->playing && (int32_t)(cycle_count - t->next_toggle) >= 0) {
        t->ef3 ^= 1;
        /* Half-period for the CURRENT bit */
        t->next_toggle += bit(t, t->bit_pos) ? VIP_TAPE_HP_ONE : VIP_TAPE_HP_ZERO;

        /* After the second half of this bit, advance to the next bit */
        t->phase ^= 1;
        if (t->phase == 0) {
            t->bit_pos++;
            if (t->bit_pos >= t->n_bits) {
                t->playing = false;
                t->ef3     = 0;
                gemu_log("gemu-rca tape: end of tape '%s'\n", t->path);
            }
        }
    }

    return t->ef3;
}
