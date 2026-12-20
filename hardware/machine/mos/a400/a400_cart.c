/* The Atari 400/800 cartridge slot - see a400_cart.h.  (GEMU16: the image
 * is huge memory, read a segment-safe 32 KB at a time; the CAR header's
 * type decoded by hand; messages through gemu_err() and gemu_log().) */
#include "a400_cart.h"
#include "gemu/console.h"
#include <i86.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Maxflash 1 Mbit: decodes only $D500-$D51F - the rest of CCTL must not
 * alias it (SpartaDOS X probes other cartridges there).  Bits 0-3 the bank,
 * bit 4 switches the window off. */
static bool cctl_maxflash_1m(A400Cart *c, uint8_t off) {
    if (off > 0x1Fu) return false;
    c->bank = off & 0x0Fu;
    c->enabled = (off & 0x10u) == 0;
    return true;
}

/* Maxflash 8 Mbit: the whole page; bits 0-6 the bank, bit 7 off. */
static bool cctl_maxflash_8m(A400Cart *c, uint8_t off) {
    c->bank = off & 0x7Fu;
    c->enabled = (off & 0x80u) == 0;
    return true;
}

static const A400CartKind kinds[] = {
    /* name        CAR  size       base     end       bank      CCTL */
    { "",          0,   0x1000uL,   0xB000u, 0xC000uL, 0,        NULL },
    { "",          0,   0x2000uL,   0xA000u, 0xC000uL, 0,        NULL },
    { "",          0,   0x4000uL,   0x8000u, 0xC000uL, 0,        NULL },
    { "Maxflash",  41,  0x20000uL,  0xA000u, 0xC000uL, 0x2000uL, cctl_maxflash_1m },
    { "Maxflash",  42,  0x100000uL, 0xA000u, 0xC000uL, 0x2000uL, cctl_maxflash_8m },
};

static const A400CartKind *kind_of(uint32_t car_type, long size) {
    for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; i++)
        if (kinds[i].car_type == car_type && (long)kinds[i].size == size)
            return &kinds[i];
    return NULL;
}

uint8_t __huge *a400_huge_read(FILE *f, uint32_t size) {
    uint8_t __huge *p = halloc((long)size, 1);
    if (!p) { _heapshrink(); p = halloc((long)size, 1); }
    bool bad = !p || FP_OFF(p) != 0;
    for (uint32_t at = 0; !bad && at < size; at += 0x8000uL) {
        size_t k = size - at < 0x8000uL ? (size_t)(size - at) : 0x8000u;
        bad = fread((uint8_t *)(p + at), 1, k, f) != k;
    }
    if (bad && p) { hfree(p); p = NULL; }
    return p;
}

bool a400_cart_load(A400Cart *c, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        gemu_err("atari400: cannot open cartridge '%s'\n", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    uint8_t header[16];
    uint32_t type = 0;
    long payload_size = sz;
    if (sz >= 16 && fread(header, 1, sizeof(header), f) == sizeof(header) &&
        memcmp(header, "CART", 4) == 0) {
        type = ((uint32_t)header[4] << 24) | ((uint32_t)header[5] << 16) |
               ((uint32_t)header[6] << 8) | header[7];
        payload_size -= 16;
    } else {
        rewind(f);
    }
    const A400CartKind *kind = kind_of(type, payload_size);
    if (!kind) {
        gemu_err("atari400: unsupported cartridge format/type %lu "
                 "(%ld-byte payload; supported: raw 4/8/16K, "
                 "CAR type 41/42)\n", (unsigned long)type, payload_size);
        fclose(f);
        return false;
    }
    uint8_t __huge *image = a400_huge_read(f, (uint32_t)payload_size);
    fclose(f);
    if (!image) {
        gemu_err("atari400: read error on '%s'\n", path);
        return false;
    }
    if (c->image) hfree(c->image);
    c->image = image;
    c->kind = kind;
    a400_cart_reset(c);
    gemu_log("atari400: cartridge '%s' (%ldK%s%s at $%04X)\n", path, payload_size / 1024,
             kind->name[0] ? " " : "", kind->name, kind->base);
    return true;
}

void a400_cart_eject(A400Cart *c) {
    if (c->image) hfree(c->image);
    memset(c, 0, sizeof *c);
}

void a400_cart_reset(A400Cart *c) {
    c->bank = 0;
    c->enabled = c->kind != NULL;
}

bool a400_cart_cctl(A400Cart *c, uint8_t off) {
    return c->kind && c->kind->cctl && c->kind->cctl(c, off);
}

bool a400_cart_window(const A400Cart *c, uint16_t *lo, uint32_t *hi,
                      uint8_t __huge **bytes, bool *on) {
    if (!c->kind) return false;
    *lo = c->kind->base;
    *hi = c->kind->end;
    *bytes = c->image + (uint32_t)c->bank * c->kind->bank_size;
    *on = c->enabled;
    return true;
}

void a400_cart_status(const A400Cart *c, char *buf, size_t len) {
    if (!c->kind) {
        snprintf(buf, len, "no cartridge");
        return;
    }
    char bank[24] = "";
    if (a400_cart_banked(c)) snprintf(bank, sizeof bank, ", bank %u", c->bank);
    snprintf(buf, len, "%uK%s%s cartridge at $%04X%s%s",
             (unsigned)(c->kind->size / 1024u), c->kind->name[0] ? " " : "", c->kind->name,
             c->kind->base, bank, c->enabled ? "" : " (disabled)");
}
