/* Screenshots as PPM or PNG files: see gemu/screendump.h.  GEMU's
 * screendump.c, a row at a time: the picture needn't fit a segment. */
#include "gemu/screendump.h"
#include "gemu/console.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    const uint8_t  *px;
    const uint8_t *const *rows;   /* row y at rows[y], if not NULL (px isn't used) */
    const uint32_t *pal;          /* NULL: mono, any non-zero pixel white */
    unsigned        mask;
    int             w, h;
} Picture;

static void row_rgb(const Picture *p, int y, uint8_t *rgb) {
    const uint8_t *s = p->rows ? p->rows[y] : p->px + (long)y * p->w;
    for (int x = 0; x < p->w; x++) {
        uint32_t c = p->pal ? p->pal[s[x] & p->mask] : (s[x] ? 0xFFFFFFUL : 0);
        rgb[x * 3 + 0] = (uint8_t)(c >> 16);
        rgb[x * 3 + 1] = (uint8_t)(c >> 8);
        rgb[x * 3 + 2] = (uint8_t)c;
    }
}

/* ── PPM ─────────────────────────────────────────────────────────────────── */

static bool write_ppm(FILE *f, const Picture *p, uint8_t *rgb) {
    fprintf(f, "P6\n%d %d\n255\n", p->w, p->h);
    for (int y = 0; y < p->h; y++) {
        row_rgb(p, y, rgb);
        fwrite(rgb, 1, (size_t)p->w * 3, f);
    }
    return true;
}

/* ── PNG (uncompressed deflate, no external dependencies) ────────────────── */

static uint32_t crc_tbl[256];

static void crc_init(void) {
    for (unsigned n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? (0xEDB88320UL ^ (c >> 1)) : (c >> 1);
        crc_tbl[n] = c;
    }
}

typedef struct {
    FILE    *f;
    uint32_t crc;
    uint32_t s1, s2;              /* Adler-32 */
} Out;

static void put(Out *o, const uint8_t *d, unsigned n) {
    fwrite(d, 1, n, o->f);
    for (unsigned i = 0; i < n; i++) o->crc = crc_tbl[(o->crc ^ d[i]) & 0xFF] ^ (o->crc >> 8);
}

static void put32(Out *o, uint32_t v) {
    uint8_t b[4];
    b[0] = (uint8_t)(v >> 24);
    b[1] = (uint8_t)(v >> 16);
    b[2] = (uint8_t)(v >> 8);
    b[3] = (uint8_t)v;
    put(o, b, 4);
}

/* A chunk: its length, then (CRC'd) its type; the data follow, then end_chunk. */
static void begin_chunk(Out *o, const char type[4], uint32_t len) {
    put32(o, len);
    o->crc = 0xFFFFFFFFUL;
    put(o, (const uint8_t *)type, 4);
}

static void end_chunk(Out *o) {
    put32(o, o->crc ^ 0xFFFFFFFFUL);
}

/* The raw image's bytes, into stored deflate blocks of 65535. */
static void put_raw(Out *o, const uint8_t *d, unsigned n, uint32_t *pos, uint32_t total) {
    while (n) {
        if (*pos % 65535UL == 0) {
            uint32_t left = total - *pos;
            uint16_t blen = (uint16_t)(left > 65535UL ? 65535U : left);
            uint16_t nlen = (uint16_t)~blen;
            uint8_t hdr[5];
            hdr[0] = (uint8_t)(left <= 65535UL ? 1 : 0);    /* BFINAL, stored */
            hdr[1] = (uint8_t)blen;
            hdr[2] = (uint8_t)(blen >> 8);
            hdr[3] = (uint8_t)nlen;
            hdr[4] = (uint8_t)(nlen >> 8);
            put(o, hdr, 5);
        }
        unsigned k = (unsigned)(65535UL - *pos % 65535UL);
        if (k > n) k = n;
        put(o, d, k);
        for (unsigned i = 0; i < k; i++) {
            o->s1 = (o->s1 + d[i]) % 65521UL;
            o->s2 = (o->s2 + o->s1) % 65521UL;
        }
        *pos += k;
        d += k;
        n -= k;
    }
}

static bool write_png(FILE *f, const Picture *p, uint8_t *rgb) {
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    Out o;
    memset(&o, 0, sizeof(o));
    o.f = f;
    crc_init();
    put(&o, sig, 8);

    uint8_t ihdr[13] = { 0, 0, 0, 0, 0, 0, 0, 0, 8, 2, 0, 0, 0 };
    ihdr[2] = (uint8_t)(p->w >> 8); ihdr[3] = (uint8_t)p->w;
    ihdr[6] = (uint8_t)(p->h >> 8); ihdr[7] = (uint8_t)p->h;
    begin_chunk(&o, "IHDR", 13);
    put(&o, ihdr, 13);
    end_chunk(&o);

    /* rows of a filter byte (None) and RGB, in a zlib stream */
    uint32_t raw = (1 + (uint32_t)p->w * 3) * (uint32_t)p->h;
    uint32_t n_blk = (raw + 65534UL) / 65535UL;
    begin_chunk(&o, "IDAT", 2 + n_blk * 5 + raw + 4);
    static const uint8_t zhdr[2] = { 0x78, 0x01 };
    put(&o, zhdr, 2);
    o.s1 = 1;
    o.s2 = 0;
    uint32_t pos = 0;
    for (int y = 0; y < p->h; y++) {
        static const uint8_t filter = 0;
        put_raw(&o, &filter, 1, &pos, raw);
        row_rgb(p, y, rgb);
        put_raw(&o, rgb, (unsigned)p->w * 3, &pos, raw);
    }
    put32(&o, (o.s2 << 16) | o.s1);
    end_chunk(&o);

    begin_chunk(&o, "IEND", 0);
    end_chunk(&o);
    return true;
}

static bool dump(const char *path, const Picture *p) {
    uint8_t *rgb = malloc((size_t)p->w * 3);
    if (!rgb) return false;
    FILE *f = fopen(path, "wb");
    if (!f) {
        gemu_err("screendump: cannot open '%s'\n", path);
        free(rgb);
        return false;
    }
    const char *dot = strrchr(path, '.');
    bool ok = dot && strcasecmp(dot, ".png") == 0 ? write_png(f, p, rgb) : write_ppm(f, p, rgb);
    ok &= !ferror(f);
    ok &= fclose(f) == 0;
    free(rgb);
    if (ok) gemu_log("screendump: saved '%s'\n", path);
    return ok;
}

bool gemu_screendump_mono(const char *path, const uint8_t *pixels, int w, int h) {
    Picture p = { NULL, NULL, NULL, 0, 0, 0 };
    p.px = pixels;
    p.w = w;
    p.h = h;
    return dump(path, &p);
}

bool gemu_screendump_indexed(const char *path, const uint8_t *px, const uint32_t *pal,
                             unsigned mask, int w, int h) {
    Picture p = { NULL, NULL, NULL, 0, 0, 0 };
    p.px = px;
    p.pal = pal;
    p.mask = mask;
    p.w = w;
    p.h = h;
    return dump(path, &p);
}

bool gemu_screendump_indexed_rows(const char *path, const uint8_t *const *rows,
                                  const uint32_t *pal, unsigned mask, int w, int h) {
    Picture p = { NULL, NULL, NULL, 0, 0, 0 };
    p.rows = rows;
    p.pal = pal;
    p.mask = mask;
    p.w = w;
    p.h = h;
    return dump(path, &p);
}
