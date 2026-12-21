/*
 * video_win16.c - the Windows 3.1 video window (gemu/video_win16.h): GEMU's
 * video_win32.c for GDI as it was in 1992.
 *
 * As there, GEMU scales the frame itself (nearest neighbour), only the part
 * that changed, a strip of rows at a time, and gives GDI strips that need no
 * stretching.  The strips are 8-bit DIBs, stored bottom row first (3.1 has no
 * top-down DIBs), and never pass 64 KB.  The frame is kept in bands of rows,
 * each in a segment of its own, so it may be bigger than 64 KB.
 *
 * On a screen of 256 colours or fewer, where Windows keeps a palette, the
 * frame's colours are a logical palette of the window's, realized when it
 * draws, and the strips index it (DIB_PAL_COLORS); without one every colour
 * would be the nearest of the screen's 20 fixed ones.
 *
 * Windows 2 has no DIBs and no palettes: see blit_strip().
 */
#include "gemu/video_win16.h"
#include "gemu/console.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef GEMU_WIN2
#include "win16_dll.h"
#define IS_ZOOMED(h) gemu_win16_is_zoomed(h)   /* (Windows 1.0x hasn't got IsZoomed) */
#else
#define IS_ZOOMED(h) IsZoomed(h)
#endif

#define VIDEO_CLASS "GemuVideoWindow"
#define STRIP_ROWS  32
#define STRIP_BYTES 60000u

struct GemuVideoWin16 {
    HWND      hwnd;
    int       width, height;       /* framebuffer geometry */
    int       aspect_w, aspect_h;
    int       want_w, want_h;      /* picture size asked for (client area) */
    uint8_t **fb;                  /* the latest frame: palette indices, row y at fb[y] */
    uint8_t **bands;               /* ... in bands of rows that fit a segment each */
    int       n_bands;
    int       fb_w, fb_h;
    unsigned  mask;
    struct {                       /* the BITMAPINFO of a strip */
        BITMAPINFOHEADER h;
        RGBQUAD          pal[256];
    } bmi;
    /* A palette screen: the frame's colours (hpal), and the strip's
     * BITMAPINFO for them, colour i being entry i (DIB_PAL_COLORS) */
    bool      palette_screen;
    HPALETTE  hpal;
    unsigned  hpal_n;              /* its entries */
    bool      hpal_stale;          /* bmi.pal has changed since */
    struct {
        BITMAPINFOHEADER h;
        WORD             idx[256];
    } bmi_idx;
    int       sc_x, sc_y, sc_w, sc_h;  /* the picture rect the strip and xmap are for */
    bool      sc_valid;
    uint8_t  *strip;
    unsigned  strip_cap;
    int       strip_rows;
    int      *xmap;                /* xmap[dx]: the framebuffer column picture column dx shows */
    int       xmap_cap;
#ifdef GEMU_WIN2
    HDC       mdc;                 /* a memory DC with mono selected */
    HBITMAP   mono, mono_old;      /* a strip's mask of one colour */
    int       mono_w, mono_h;
    uint8_t  *bits;                /* ... its bits, as SetBitmapBits takes them */
    /* A strip of many colours in the display's own format (dev_ready()) */
    HDC       ddc;                 /* a memory DC like the screen's, dev selected */
    HBITMAP   dev, dev_old;
    int       dev_w, dev_h;
    uint8_t  *dbits;               /* dev's bits, as SetBitmapBits takes them */
    int       dev_kind;            /* DEV_...: what the format is */
    int       dev_planes;
    unsigned  dev_bpr;             /* bytes of a row of one plane (whole WORDs) */
    bool      dev_stale;           /* dev_pat isn't for bmi.pal's colours */
    uint8_t   dev_pat[4][256];     /* colour i: its planes' bits (bit k plane k), or its byte */
#endif
    /* framebuffer area taken in but not drawn yet (x1 < 0: none) */
    int       pend_x0, pend_y0, pend_x1, pend_y1;
    bool    (*on_message)(void *ud, HWND, UINT, WPARAM, LPARAM, LRESULT *);
    void     *ud;
};

/* ── Drawing ─────────────────────────────────────────────────────────────── */

void gemu_video_win16_picture_rect(const GemuVideoWin16 *v, int *x, int *y, int *w, int *h) {
    RECT c;
    GetClientRect(v->hwnd, &c);
    int pw = v->width > 0 ? v->width : 1, ph = v->height > 0 ? v->height : 1;
    if (v->aspect_w > 0 && v->aspect_h > 0) { pw = v->aspect_w; ph = v->aspect_h; }
    long rw = c.right, rh = (long)c.right * ph / pw;
    if (rh > c.bottom) { rh = c.bottom; rw = (long)c.bottom * pw / ph; }
    *x = (int)((c.right - rw) / 2);
    *y = (int)((c.bottom - rh) / 2);
    *w = (int)rw;
    *h = (int)rh;
}

/* First picture pixel showing framebuffer pixel s (picture size dn,
 * framebuffer size sn): the smallest d with d * sn / dn >= s. */
static int dest_of(int s, int dn, int sn) {
    return (int)(((long)s * dn + sn - 1) / sn);
}

#ifdef GEMU_WIN2
/* Windows 2 has no DIBs, and a colour bitmap's bits are the display
 * driver's own (planes on EGA and VGA ...); but a monochrome bitmap's are
 * the same on every display, a bit a pixel, rows of whole WORDs, top row
 * first.  So each colour of a strip is drawn as a mask of its pixels.  A
 * monochrome bitmap blitted to the screen comes out in the text colour where
 * its bits are 0, and the background colour where they're 1. */
#define ROP_DSPDXAX 0x00E20746L     /* the brush where the source is 1, else the screen */

/* The mask bitmap at least w x rows */
static bool mono_ready(GemuVideoWin16 *v, int w, int rows) {
    if (v->mono && v->mono_w >= w && v->mono_h >= rows) return true;
    if (!v->mdc && !(v->mdc = CreateCompatibleDC(0))) return false;
    if (v->mono) {
        SelectObject(v->mdc, v->mono_old);
        DeleteObject(v->mono);
        v->mono = NULL;
    }
    free(v->bits);
    unsigned bpr = ((unsigned)w + 15) / 16 * 2;
    v->bits = malloc(bpr * (unsigned)rows);
    v->mono = CreateBitmap(w, rows, 1, 1, NULL);
    if (!v->bits || !v->mono) return false;
    v->mono_old = SelectObject(v->mdc, v->mono);
    v->mono_w = w;
    v->mono_h = rows;
    return true;
}

/* The strip's (cols x rows, bottom row first) pixels of colour c as the
 * mask's 1s; false if there are none */
static bool pack_mask(GemuVideoWin16 *v, int cols, int rows, unsigned stride, uint8_t c) {
    unsigned bpr = ((unsigned)v->mono_w + 15) / 16 * 2;
    bool any = false;
    uint8_t *o = v->bits;
    for (int r = 0; r < rows; r++, o += bpr) {
        const uint8_t *in = v->strip + stride * (unsigned)(rows - 1 - r);
        memset(o, 0, bpr);
        for (int i = 0; i < cols; i++)
            if (in[i] == c) {
                o[i >> 3] |= (uint8_t)(0x80u >> (i & 7));
                any = true;
            }
    }
    if (any) SetBitmapBits(v->mono, (DWORD)bpr * rows, v->bits);
    return any;
}

static COLORREF colour(const GemuVideoWin16 *v, unsigned c) {
    return RGB(v->bmi.pal[c].rgbRed, v->bmi.pal[c].rgbGreen, v->bmi.pal[c].rgbBlue);
}

static void fill(HDC dc, int x, int y, int w, int h, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c), old = SelectObject(dc, b);
    PatBlt(dc, x, y, w, h, PATCOPY);
    SelectObject(dc, old);
    DeleteObject(b);
}

/* More colours, in one blit: the strip as a bitmap compatible with the
 * screen, its bits in the display's own format, which GEMU finds out by
 * asking GDI to fill a little bitmap with known colours and reading its
 * bits back.  Two formats are known: planes of a bit a pixel (EGA, VGA:
 * each row's planes one after another, or each plane's rows), or a byte a
 * pixel; a display of any other format gets the masks.  The colours are
 * dithered: dev_find_colours().  (A mask a colour took about 70% of the
 * NES's time on Windows 2; this, a quarter of that.) */
#define DEV_UNKNOWN   0
#define DEV_NONE      1            /* masks */
#define DEV_ROW_PLANES 2           /* row 0's planes, row 1's ... */
#define DEV_PLANE_ROWS 3           /* plane 0's rows, plane 1's ... */
#define DEV_BYTES     4            /* a byte a pixel */

/* The probe (16 x 2) filled: row 0 colour a, row 1 colour b; its bits */
static bool dev_probe(GemuVideoWin16 *v, HBITMAP probe, COLORREF a, COLORREF b,
                      uint8_t *buf, unsigned n) {
    HBRUSH br = CreateSolidBrush(a), old = SelectObject(v->ddc, br);
    PatBlt(v->ddc, 0, 0, 16, 1, PATCOPY);
    SelectObject(v->ddc, old);
    DeleteObject(br);
    br = CreateSolidBrush(b);
    old = SelectObject(v->ddc, br);
    PatBlt(v->ddc, 0, 1, 16, 1, PATCOPY);
    SelectObject(v->ddc, old);
    DeleteObject(br);
    memset(buf, 0x55, n);
    return GetBitmapBits(probe, (LONG)n, buf) == (LONG)n;
}

/* dev_kind, dev_planes found out; ddc made */
static void dev_find_format(GemuVideoWin16 *v, HDC dc) {
    int planes = GetDeviceCaps(dc, PLANES), bpp = GetDeviceCaps(dc, BITSPIXEL);
    v->dev_kind = DEV_NONE;
    if (!((bpp == 1 && planes >= 2 && planes <= 4) || (bpp == 8 && planes == 1))) return;
    if (!v->ddc && !(v->ddc = CreateCompatibleDC(dc))) return;
    HBITMAP probe = CreateCompatibleBitmap(dc, 16, 2);
    if (!probe) return;
    HBITMAP old = SelectObject(v->ddc, probe);
    uint8_t buf[32];
    unsigned n = bpp == 8 ? 32u : 4u * (unsigned)planes;     /* 2 rows of 16 */
    if (dev_probe(v, probe, RGB(255, 255, 255), RGB(0, 0, 0), buf, n)) {
        if (bpp == 8) {
            if (buf[0] != buf[16] && buf[0] == buf[15] && buf[16] == buf[31])
                v->dev_kind = DEV_BYTES;
        } else {
            bool rows = true, plns = true;
            for (unsigned i = 0; i < n; i++) {
                /* by rows: row 0's planes (all set), then row 1's (none);
                 * by planes: each plane's row 0 (set), then its row 1 */
                uint8_t by_row = i < n / 2 ? 0xFF : 0x00;
                uint8_t by_plane = (i & 3u) < 2 ? 0xFF : 0x00;
                if (buf[i] != by_row) rows = false;
                if (buf[i] != by_plane) plns = false;
            }
            if (rows != plns) v->dev_kind = rows ? DEV_ROW_PLANES : DEV_PLANE_ROWS;
        }
    }
    v->dev_planes = bpp == 8 ? 1 : planes;
    SelectObject(v->ddc, old);
    DeleteObject(probe);
}

/* dev_pat for bmi.pal's colours, dithered: the screen's eight colours of
 * full or no red, green and blue (on a VGA the bright ones; Windows 2's
 * EGA and VGA drivers may have only those), a 2 x 2 ordered dither of each
 * of the three - a light blue a check of blue and white, say, as the
 * masks' brushes would dither it.  dev_pat[k][c]: colour c at position k,
 * (x & 1) + 2 * (y & 1). */
static void dev_find_colours(GemuVideoWin16 *v, HDC dc) {
    static const uint8_t thr[4] = { 32, 159, 223, 96 };    /* (Bayer 0 2 / 3 1) */
    HBITMAP probe = CreateCompatibleBitmap(dc, 16, 2);
    if (!probe) return;
    HBITMAP old = SelectObject(v->ddc, probe);
    uint8_t buf[32], pats[8];
    unsigned n = v->dev_kind == DEV_BYTES ? 32u : 4u * (unsigned)v->dev_planes;
    for (unsigned i = 0; i < 8; i++) {
        COLORREF have = GetNearestColor(dc, RGB(i & 1u ? 255 : 0, i & 2u ? 255 : 0, i & 4u ? 255 : 0));
        uint8_t pat = 0;
        if (dev_probe(v, probe, have, have, buf, n)) {
            if (v->dev_kind == DEV_BYTES) pat = buf[0];
            else
                for (int k = 0; k < v->dev_planes; k++) {
                    unsigned at = v->dev_kind == DEV_ROW_PLANES ? 2u * (unsigned)k : 4u * (unsigned)k;
                    if (buf[at] & 0x80u) pat |= (uint8_t)(1u << k);
                }
        }
        pats[i] = pat;
    }
    for (unsigned c = 0; c <= v->mask; c++) {
        const RGBQUAD *q = &v->bmi.pal[c];
        for (unsigned k = 0; k < 4; k++)
            v->dev_pat[k][c] = pats[(q->rgbRed > thr[k] ? 1u : 0u) |
                                    (q->rgbGreen > thr[k] ? 2u : 0u) |
                                    (q->rgbBlue > thr[k] ? 4u : 0u)];
    }
    SelectObject(v->ddc, old);
    DeleteObject(probe);
    v->dev_stale = false;
}

/* The device strip at least w x rows, its format and colours known; false:
 * use the masks */
static bool dev_ready(GemuVideoWin16 *v, HDC dc, int w, int rows) {
    if (v->dev_kind == DEV_UNKNOWN) dev_find_format(v, dc);
    if (v->dev_kind == DEV_NONE) return false;
    if (!v->dev || v->dev_w < w || v->dev_h < rows) {
        if (v->dev) {
            SelectObject(v->ddc, v->dev_old);
            DeleteObject(v->dev);
            v->dev = NULL;
        }
        free(v->dbits);
        v->dbits = NULL;
        v->dev_bpr = v->dev_kind == DEV_BYTES ? ((unsigned)w + 1u) & ~1u
                                              : ((unsigned)w + 15u) / 16u * 2u;
        if ((uint32_t)v->dev_bpr * (unsigned)v->dev_planes * (unsigned)rows > 60000UL ||
            !(v->dbits = malloc(v->dev_bpr * (unsigned)v->dev_planes * (unsigned)rows)) ||
            !(v->dev = CreateCompatibleBitmap(dc, w, rows))) {
            v->dev_kind = DEV_NONE;
            return false;
        }
        v->dev_old = SelectObject(v->ddc, v->dev);
        v->dev_w = w;
        v->dev_h = rows;
        v->dev_stale = true;
    }
    if (v->dev_stale) {
        SelectObject(v->ddc, v->dev_old);    /* (the probe goes in its place) */
        dev_find_colours(v, dc);
        SelectObject(v->ddc, v->dev);
    }
    return true;
}

/* spread01[j][p]: pixel j (0-7) of a byte's eight with plane bits p - its
 * plane 0 bit in the low byte, plane 1's in the high; spread23 planes 2
 * and 3 the same: a byte of eight pixels, each plane's, is then the ORs */
static uint16_t spread01[8][16], spread23[8][16];
static void spread_init(void) {
    if (spread01[0][1]) return;
    for (unsigned j = 0; j < 8; j++)
        for (unsigned p = 0; p < 16; p++) {
            unsigned b = 0x80u >> j;
            spread01[j][p] = (uint16_t)((p & 1u ? b : 0) | (p & 2u ? b << 8 : 0));
            spread23[j][p] = (uint16_t)((p & 4u ? b : 0) | (p & 8u ? b << 8 : 0));
        }
}

/* The strip (cols x rows, bottom row first) into dev's bits; drawn */
static void dev_blit(GemuVideoWin16 *v, HDC dc, int x, int y, int cols, int rows,
                     unsigned stride) {
    const unsigned bpr = v->dev_bpr, np = (unsigned)v->dev_planes;
    for (int r = 0; r < rows; r++) {
        const uint8_t *in = v->strip + stride * (unsigned)(rows - 1 - r);
        /* (the dither's positions: the screen's, x even then odd) */
        const uint8_t *pe = v->dev_pat[((unsigned)(y + r) & 1u) * 2u + ((unsigned)x & 1u)];
        const uint8_t *po = v->dev_pat[((unsigned)(y + r) & 1u) * 2u + ((unsigned)(x + 1) & 1u)];
        if (v->dev_kind == DEV_BYTES) {
            uint8_t *o = v->dbits + bpr * (unsigned)r;
            for (int i = 0; i < cols; i++) o[i] = (i & 1 ? po : pe)[in[i]];
            continue;
        }
        uint8_t *o0, *o1, *o2, *o3;
        unsigned step;
        if (v->dev_kind == DEV_ROW_PLANES) {
            o0 = v->dbits + bpr * np * (unsigned)r;
            step = bpr;
        } else {
            o0 = v->dbits + bpr * (unsigned)r;
            step = bpr * (unsigned)v->dev_h;
        }
        o1 = np > 1 ? o0 + step : o0;
        o2 = np > 2 ? o1 + step : o0;
        o3 = np > 3 ? o2 + step : o0;
        int i = 0;
        if (v->mask < 64) {
            /* whole bytes: the row's two dither patterns in locals (no far
             * pointer to load), each pixel's plane bits by the tables */
            uint8_t ev[64], od[64];
            for (unsigned c = 0; c <= v->mask; c++) { ev[c] = pe[c]; od[c] = po[c]; }
            spread_init();
            for (; i + 8 <= cols; i += 8) {
                const uint8_t *s = in + i;
                unsigned p0 = ev[s[0] & 63u], p1 = od[s[1] & 63u], p2 = ev[s[2] & 63u], p3 = od[s[3] & 63u];
                unsigned p4 = ev[s[4] & 63u], p5 = od[s[5] & 63u], p6 = ev[s[6] & 63u], p7 = od[s[7] & 63u];
                unsigned w01 = spread01[0][p0] | spread01[1][p1] | spread01[2][p2] | spread01[3][p3] |
                               spread01[4][p4] | spread01[5][p5] | spread01[6][p6] | spread01[7][p7];
                unsigned w23 = spread23[0][p0] | spread23[1][p1] | spread23[2][p2] | spread23[3][p3] |
                               spread23[4][p4] | spread23[5][p5] | spread23[6][p6] | spread23[7][p7];
                /* (planes past dev_planes write plane 0's byte again, before it) */
                o3[i >> 3] = (uint8_t)(w23 >> 8);
                o2[i >> 3] = (uint8_t)w23;
                o1[i >> 3] = (uint8_t)(w01 >> 8);
                o0[i >> 3] = (uint8_t)w01;
            }
        }
        for (; i < cols; i += 8) {
            unsigned b0 = 0, b1 = 0, b2 = 0, b3 = 0;
            int m = cols - i < 8 ? cols - i : 8;
            for (int j = 0; j < m; j++) {
                unsigned p = (j & 1 ? po : pe)[in[i + j]];
                b0 = (b0 << 1) | (p & 1u);
                b1 = (b1 << 1) | ((p >> 1) & 1u);
                b2 = (b2 << 1) | ((p >> 2) & 1u);
                b3 = (b3 << 1) | ((p >> 3) & 1u);
            }
            int sh = 8 - m;
            /* (planes past dev_planes write plane 0's byte again, before it) */
            o3[i >> 3] = (uint8_t)(b3 << sh);
            o2[i >> 3] = (uint8_t)(b2 << sh);
            o1[i >> 3] = (uint8_t)(b1 << sh);
            o0[i >> 3] = (uint8_t)(b0 << sh);
        }
    }
    SetBitmapBits(v->dev, (DWORD)bpr * np * (unsigned)v->dev_h, v->dbits);
    BitBlt(dc, x, y, cols, rows, v->ddc, 0, 0, SRCCOPY);
}

/* Draw the strip at x, y: two colours (most machines GEMU16 runs in 640 KB)
 * in one blit, the mask of colour 1 with the text and background colours
 * set to the two; more, colour 0 first and each other colour's mask over it
 * in a brush of that colour. */
static void blit_strip(GemuVideoWin16 *v, HDC dc, int x, int y, int cols, int rows,
                       unsigned stride) {
    if (v->mask == 0) {
        fill(dc, x, y, cols, rows, colour(v, 0));
        return;
    }
    if (v->mask == 1) {
        if (!pack_mask(v, cols, rows, stride, 1)) {
            fill(dc, x, y, cols, rows, colour(v, 0));
            return;
        }
        SetTextColor(dc, colour(v, 0));
        SetBkColor(dc, colour(v, 1));
        BitBlt(dc, x, y, cols, rows, v->mdc, 0, 0, SRCCOPY);
        return;
    }
    if (dev_ready(v, dc, v->mono_w, v->mono_h)) {
        dev_blit(v, dc, x, y, cols, rows, stride);
        return;
    }
    fill(dc, x, y, cols, rows, colour(v, 0));
    SetTextColor(dc, RGB(0, 0, 0));
    SetBkColor(dc, RGB(255, 255, 255));
    for (unsigned c = 1; c <= v->mask; c++) {
        if (!pack_mask(v, cols, rows, stride, (uint8_t)c)) continue;
        HBRUSH b = CreateSolidBrush(colour(v, c)), old = SelectObject(dc, b);
        BitBlt(dc, x, y, cols, rows, v->mdc, 0, 0, ROP_DSPDXAX);
        SelectObject(dc, old);
        DeleteObject(b);
    }
}
#endif

/* Make sure the strip and xmap match the window; *remade if they changed
 * (all of the picture is to be drawn).  False if there's nothing to draw. */
static bool picture_ready(GemuVideoWin16 *v, bool *remade) {
    int x, y, w, h;
    gemu_video_win16_picture_rect(v, &x, &y, &w, &h);
    *remade = false;
    if (w <= 0 || h <= 0 || !v->fb) return false;
    if (v->sc_valid && x == v->sc_x && y == v->sc_y && w == v->sc_w && h == v->sc_h)
        return true;
    v->sc_valid = false;
    unsigned stride = ((unsigned)w + 3) & ~3u;        /* DIB rows are whole DWORDs */
    int rows = STRIP_ROWS;
    if ((uint32_t)stride * rows > STRIP_BYTES) rows = STRIP_BYTES / stride;
    unsigned need = stride * rows;
    if (need > v->strip_cap) {
        uint8_t *p = realloc(v->strip, need);
        if (!p) return false;
        v->strip = p;
        v->strip_cap = need;
    }
    if (w > v->xmap_cap) {
        int *p = realloc(v->xmap, (size_t)w * sizeof(*p));
        if (!p) return false;
        v->xmap = p;
        v->xmap_cap = w;
    }
#ifdef GEMU_WIN2
    if (!mono_ready(v, w, rows)) return false;
#endif
    for (int dx = 0; dx < w; dx++) v->xmap[dx] = (int)((long)dx * v->fb_w / w);
    v->strip_rows = rows;
    v->sc_x = x; v->sc_y = y; v->sc_w = w; v->sc_h = h;
    v->sc_valid = true;
    *remade = true;
    return true;
}

/* Scale framebuffer area [sx0,sx1) x [sy0,sy1) and draw it. */
static void draw_area(GemuVideoWin16 *v, HDC dc, int sx0, int sy0, int sx1, int sy1) {
    int dx0 = dest_of(sx0, v->sc_w, v->fb_w), dx1 = dest_of(sx1, v->sc_w, v->fb_w);
    int dy0 = dest_of(sy0, v->sc_h, v->fb_h), dy1 = dest_of(sy1, v->sc_h, v->fb_h);
    int cols = dx1 - dx0;
    if (cols <= 0 || dy1 <= dy0) return;
    unsigned stride = ((unsigned)cols + 3) & ~3u;
    const int *xmap = v->xmap + dx0;
    const uint8_t m = (uint8_t)v->mask;
    for (int y0 = dy0; y0 < dy1; y0 += v->strip_rows) {
        int rows = dy1 - y0 < v->strip_rows ? dy1 - y0 : v->strip_rows;
        int last_sy = -1;
        uint8_t *out = v->strip + stride * (unsigned)(rows - 1);   /* the top row is last */
        for (int r = 0; r < rows; r++, out -= stride) {
            int sy = (int)((long)(y0 + r) * v->fb_h / v->sc_h);
            if (sy == last_sy) {               /* same framebuffer row: copy the last one */
                memcpy(out, out + stride, (size_t)cols);
                continue;
            }
            last_sy = sy;
            const uint8_t *in = v->fb[sy];
            for (int i = 0; i < cols; i++) out[i] = in[xmap[i]] & m;
        }
#ifdef GEMU_WIN2
        blit_strip(v, dc, v->sc_x + dx0, v->sc_y + y0, cols, rows, stride);
#else
        if (v->hpal) {
            v->bmi_idx.h.biWidth  = stride;
            v->bmi_idx.h.biHeight = rows;
            SetDIBitsToDevice(dc, v->sc_x + dx0, v->sc_y + y0, cols, rows, 0, 0, 0, rows,
                              v->strip, (BITMAPINFO *)&v->bmi_idx, DIB_PAL_COLORS);
        } else {
            v->bmi.h.biWidth  = stride;
            v->bmi.h.biHeight = rows;
            SetDIBitsToDevice(dc, v->sc_x + dx0, v->sc_y + y0, cols, rows, 0, 0, 0, rows,
                              v->strip, (BITMAPINFO *)&v->bmi, DIB_RGB_COLORS);
        }
#endif
    }
}

#ifdef GEMU_WIN2
static HPALETTE select_hpal(GemuVideoWin16 *v, HDC dc, bool force_bg) {
    (void)v; (void)dc; (void)force_bg;
    return NULL;
}
static void unselect_hpal(HDC dc, HPALETTE old) { (void)dc; (void)old; }
#else
/* A palette screen: hpal made to hold bmi.pal's colours, if they've changed.
 * (With no palette to be had the colours are the nearest fixed ones.) */
static void update_hpal(GemuVideoWin16 *v) {
    if (!v->palette_screen || !v->hpal_stale) return;
    unsigned n = v->mask + 1;
    PALETTEENTRY e[256];
    for (unsigned i = 0; i < n; i++) {
        e[i].peRed   = v->bmi.pal[i].rgbRed;
        e[i].peGreen = v->bmi.pal[i].rgbGreen;
        e[i].peBlue  = v->bmi.pal[i].rgbBlue;
        e[i].peFlags = 0;
    }
    if (v->hpal && v->hpal_n != n) {
        if (ResizePalette(v->hpal, n)) v->hpal_n = n;
        else { DeleteObject(v->hpal); v->hpal = NULL; }
    }
    if (!v->hpal) {
        struct { WORD ver, n; PALETTEENTRY e[256]; } lp;
        lp.ver = 0x300;
        lp.n = (WORD)n;
        memcpy(lp.e, e, n * sizeof(e[0]));
        v->hpal = CreatePalette((LOGPALETTE *)&lp);
        v->hpal_n = v->hpal ? n : 0;
    } else {
        SetPaletteEntries(v->hpal, 0, n, e);
    }
    v->bmi_idx.h.biClrUsed = n;
    v->hpal_stale = false;
}

/* Draw into dc with the frame's colours: hpal selected and realized (in the
 * background if force_bg); what was selected, to give back to unselect(). */
static HPALETTE select_hpal(GemuVideoWin16 *v, HDC dc, bool force_bg) {
    update_hpal(v);
    if (!v->hpal) return NULL;
    HPALETTE old = SelectPalette(dc, v->hpal, force_bg);
    RealizePalette(dc);
    return old;
}

static void unselect_hpal(HDC dc, HPALETTE old) {
    if (old) SelectPalette(dc, old, TRUE);
}

/* WM_QUERYNEWPALETTE / WM_PALETTECHANGED: the frame's colours given the
 * system palette again, and redrawn if what they map to changed. */
static bool realize_and_redraw(GemuVideoWin16 *v, bool force_bg) {
    if (!v->palette_screen || (!v->hpal && !v->hpal_stale)) return false;
    HDC dc = GetDC(v->hwnd);
    update_hpal(v);
    UINT changed = 0;
    if (v->hpal) {
        HPALETTE old = SelectPalette(dc, v->hpal, force_bg);
        changed = RealizePalette(dc);
        SelectPalette(dc, old, TRUE);
    }
    ReleaseDC(v->hwnd, dc);
    if (changed) InvalidateRect(v->hwnd, NULL, FALSE);
    return changed != 0;
}
#endif

/* The whole client area: the picture and black bars around it. */
static void paint(GemuVideoWin16 *v, HDC dc) {
    RECT c, bars[4];
    int x, y, w, h;
    GetClientRect(v->hwnd, &c);
    gemu_video_win16_picture_rect(v, &x, &y, &w, &h);
    SetRect(&bars[0], 0, 0, c.right, y);
    SetRect(&bars[1], 0, y + h, c.right, c.bottom);
    SetRect(&bars[2], 0, y, x, y + h);
    SetRect(&bars[3], x + w, y, c.right, y + h);
    for (int i = 0; i < 4; i++)
        if (bars[i].right > bars[i].left && bars[i].bottom > bars[i].top)
            FillRect(dc, &bars[i], GetStockObject(BLACK_BRUSH));
    bool remade;
    if (picture_ready(v, &remade)) {
        HPALETTE old = select_hpal(v, dc, false);
        draw_area(v, dc, 0, 0, v->fb_w, v->fb_h);
        unselect_hpal(dc, old);
    } else {
        SetRect(&c, x, y, x + w, y + h);
        FillRect(dc, &c, GetStockObject(BLACK_BRUSH));
    }
}

static bool set_palette(GemuVideoWin16 *v, const uint32_t *pal, unsigned mask) {
    bool changed = mask != v->mask;
    for (unsigned i = 0; i <= mask; i++) {
        RGBQUAD q;
        q.rgbRed      = (BYTE)(pal[i] >> 16);
        q.rgbGreen    = (BYTE)(pal[i] >> 8);
        q.rgbBlue     = (BYTE)pal[i];
        q.rgbReserved = 0;
        if (memcmp(&q, &v->bmi.pal[i], sizeof(q)) != 0) {
            v->bmi.pal[i] = q;
            changed = true;
        }
    }
    if (changed) v->hpal_stale = true;
#ifdef GEMU_WIN2
    if (changed) v->dev_stale = true;
#endif
    v->mask = mask;
    v->bmi.h.biClrUsed = mask + 1;
    return changed;
}

static void free_fb(GemuVideoWin16 *v) {
    for (int i = 0; i < v->n_bands; i++) free(v->bands[i]);
    free(v->bands);
    free(v->fb);
    v->bands = NULL;
    v->fb = NULL;
    v->n_bands = 0;
    v->fb_w = v->fb_h = 0;
}

#ifndef GEMU_REALMODE
/* The frame's storage for w x h: bands of rows of at most 60,000 bytes. */
static bool alloc_fb(GemuVideoWin16 *v, int w, int h) {
    free_fb(v);
    int band_rows = (int)(60000L / w);
    int n = (h + band_rows - 1) / band_rows;
    v->fb = malloc((size_t)h * sizeof(*v->fb));
    v->bands = calloc((size_t)n, sizeof(*v->bands));
    if (!v->fb || !v->bands) { free_fb(v); return false; }
    v->n_bands = n;
    for (int i = 0; i < n; i++) {
        int rows = h - i * band_rows < band_rows ? h - i * band_rows : band_rows;
        if (!(v->bands[i] = malloc((size_t)rows * w))) { free_fb(v); return false; }
        for (int r = 0; r < rows; r++)
            v->fb[i * band_rows + r] = v->bands[i] + (size_t)r * w;
    }
    v->fb_w = w;
    v->fb_h = h;
    return true;
}
#endif

void gemu_video_win16_take_indexed(GemuVideoWin16 *v, const uint8_t *px,
                                   const uint8_t *const *rows, const uint32_t *pal,
                                   unsigned mask, int w, int h) {
    if (!v || (!px && !rows) || !pal || w <= 0 || h <= 0 || h > 4096) return;
    if (!rows && (long)w * h > 65000L) return;
    mask &= 0xFFu;
#ifdef GEMU_REALMODE
    if (rows) {
        gemu_video_win16_take_band(v, rows, pal, mask, w, h, 0, h);
        return;
    }
    /* (one block: rows of the window's own pointing into it) */
    if (w != v->fb_w || h != v->fb_h) {
        free_fb(v);
        if (!(v->fb = malloc((size_t)h * sizeof(*v->fb)))) return;
        v->fb_w = w;
        v->fb_h = h;
        v->sc_valid = false;
        InvalidateRect(v->hwnd, NULL, FALSE);
    }
    for (int y = 0; y < h; y++) v->fb[y] = (uint8_t *)px + (size_t)y * w;
    set_palette(v, pal, mask);
    v->pend_x0 = 0; v->pend_y0 = 0;
    v->pend_x1 = w - 1; v->pend_y1 = h - 1;
#else
    bool resized = (w != v->fb_w || h != v->fb_h);
    if (resized) {
        if (!alloc_fb(v, w, h)) return;
        v->sc_valid = false;
        v->pend_x1 = -1;
        InvalidateRect(v->hwnd, NULL, FALSE);
    }
    if (set_palette(v, pal, mask) || resized) {
        for (int y = 0; y < h; y++)
            memcpy(v->fb[y], rows ? rows[y] : px + (size_t)y * w, (size_t)w);
        v->pend_x0 = 0; v->pend_y0 = 0;
        v->pend_x1 = w - 1; v->pend_y1 = h - 1;
        return;
    }
    /* What changed since the last frame, added to what's waiting */
    if (v->pend_x1 < 0) { v->pend_x0 = w; v->pend_y0 = h; v->pend_y1 = -1; }
    for (int y = 0; y < h; y++) {
        const uint8_t *in = rows ? rows[y] : px + (size_t)y * w;
        uint8_t *old = v->fb[y];
        if (!memcmp(in, old, (size_t)w)) continue;
        int l = 0, r = w - 1;
        while (in[l] == old[l]) l++;
        while (in[r] == old[r]) r--;
        if (l < v->pend_x0) v->pend_x0 = l;
        if (r > v->pend_x1) v->pend_x1 = r;
        if (y < v->pend_y0) v->pend_y0 = y;
        if (y > v->pend_y1) v->pend_y1 = y;
        memcpy(old + l, in + l, (size_t)(r - l + 1));
    }
#endif
}

#ifdef GEMU_REALMODE
/* (GEMU16 real mode: no copy of the frame - 61 KB of the NES's - the window
 * draws from the caller's rows, which live as long as its machine; each
 * band all of it: no old frame to compare with) */
void gemu_video_win16_take_band(GemuVideoWin16 *v, const uint8_t *const *rows,
                                const uint32_t *pal, unsigned mask, int w, int h,
                                int y0, int n) {
    if (!v || !rows || !pal || w <= 0 || h <= 0 || h > 4096 || y0 < 0 || n <= 0 || y0 + n > h)
        return;
    if (w != v->fb_w || h != v->fb_h) {
        free_fb(v);
        if (!(v->fb = malloc((size_t)h * sizeof(*v->fb)))) return;
        v->fb_w = w;
        v->fb_h = h;
        v->sc_valid = false;
        InvalidateRect(v->hwnd, NULL, FALSE);
    }
    for (int y = 0; y < h; y++) v->fb[y] = (uint8_t *)rows[y];
    set_palette(v, pal, mask & 0xFFu);
    if (v->pend_x1 < 0) { v->pend_y0 = y0; v->pend_y1 = y0 + n - 1; }
    else {
        if (y0 < v->pend_y0) v->pend_y0 = y0;
        if (y0 + n - 1 > v->pend_y1) v->pend_y1 = y0 + n - 1;
    }
    v->pend_x0 = 0;
    v->pend_x1 = w - 1;
}
#endif

bool gemu_video_win16_pending(const GemuVideoWin16 *v) { return v && v->pend_x1 >= 0; }

void gemu_video_win16_draw(GemuVideoWin16 *v) {
    if (!v || !v->fb) return;
    if (!IsIconic(v->hwnd)) {
        HDC dc = GetDC(v->hwnd);
        bool remade;
        if (picture_ready(v, &remade)) {
            HPALETTE old = select_hpal(v, dc, false);
            if (remade)
                draw_area(v, dc, 0, 0, v->fb_w, v->fb_h);
            else if (v->pend_x1 >= 0)
                draw_area(v, dc, v->pend_x0, v->pend_y0, v->pend_x1 + 1, v->pend_y1 + 1);
            unselect_hpal(dc, old);
        }
        ReleaseDC(v->hwnd, dc);
    }
    v->pend_x1 = -1;
}

/* ── Window ──────────────────────────────────────────────────────────────── */

LRESULT CALLBACK __export gemu_video_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE)
        SetWindowLong(hwnd, 0, (LONG)((CREATESTRUCT FAR *)lp)->lpCreateParams);
    GemuVideoWin16 *v = (GemuVideoWin16 *)GetWindowLong(hwnd, 0);
    if (!v) return DefWindowProc(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_ERASEBKGND:
        if (IsIconic(hwnd)) break;   /* the class icon is drawn over it */
        return 1;                    /* paint() covers everything */
    case WM_PAINT: {
        if (IsIconic(hwnd)) break;
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paint(v, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
#ifndef GEMU_WIN2
    case WM_QUERYNEWPALETTE:         /* coming to the front: our colours first */
        return realize_and_redraw(v, false);
    case WM_PALETTECHANGED:          /* another window's palette: map to what's left */
        if ((HWND)wp != hwnd) realize_and_redraw(v, true);
        return 0;
#endif
    }
    LRESULT result = 0;
    if (v->on_message && v->on_message(v->ud, hwnd, msg, wp, lp, &result))
        return result;
    return DefWindowProc(hwnd, msg, wp, lp);
}

/* (GEMU16 real mode: making the window and taking it down - a code segment of its own, so
 * that Windows needn't keep it in memory with the rest while a machine runs) */
#ifdef GEMU_CODESEG
#pragma code_seg("video_win16_COLD", "CODE")
#endif

static bool register_class(void) {
    static bool done;
    if (done) return true;
    WNDCLASS wc;
    memset(&wc, 0, sizeof(wc));
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = gemu_video_wndproc;
    wc.cbWndExtra    = sizeof(GemuVideoWin16 *);
    wc.hInstance     = gemu_win16_instance;
    wc.hIcon         = GEMU_WIN16_ICON();
    wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = VIDEO_CLASS;
    /* (fails if another copy of GEMU has: classes are the program's, not the
     * copy's - but that copy may only have shown its help) */
    done = RegisterClass(&wc) != 0 || gemu_win16_previous;
    return done;
}

/* Size the window so its client area is cw x ch.  AdjustWindowRect counts a
 * one-line menu bar; one that wraps takes more, so measure and make up the
 * difference. */
static void set_client_size(GemuVideoWin16 *v, int cw, int ch) {
    v->want_w = cw;
    v->want_h = ch;
    RECT r, c;
    SetRect(&r, 0, 0, cw, ch);
    AdjustWindowRect(&r, GetWindowLong(v->hwnd, GWL_STYLE), GetMenu(v->hwnd) != NULL);
    int ww = r.right - r.left, wh = r.bottom - r.top;
#ifdef GEMU_WIN2   /* (and Windows 1.0x: win16_dll.h) */
#define SIZE_WINDOW(w, h) gemu_win16_set_window_size(v->hwnd, w, h)
#else
#define SIZE_WINDOW(w, h) SetWindowPos(v->hwnd, NULL, 0, 0, w, h, \
                                       SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE)
#endif
    SIZE_WINDOW(ww, wh);
    GetClientRect(v->hwnd, &c);
    if (c.right != cw || c.bottom != ch)
        SIZE_WINDOW(ww + cw - c.right, wh + ch - c.bottom);
#undef SIZE_WINDOW
}

GemuVideoWin16 *gemu_video_win16_create(const GemuVideoWin16Spec *spec) {
    if (!register_class()) {
        gemu_err("gemu: RegisterClass failed\n");
        return NULL;
    }
    GemuVideoWin16 *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->bmi.h.biSize        = sizeof(BITMAPINFOHEADER);
    v->bmi.h.biPlanes      = 1;
    v->bmi.h.biBitCount    = 8;
    v->bmi.h.biCompression = BI_RGB;
    v->bmi_idx.h = v->bmi.h;
    for (int i = 0; i < 256; i++) v->bmi_idx.idx[i] = (WORD)i;
#ifndef GEMU_WIN2
    {
        HDC sdc = GetDC(NULL);
        v->palette_screen = (GetDeviceCaps(sdc, RASTERCAPS) & RC_PALETTE) != 0;
        ReleaseDC(NULL, sdc);
    }
#endif
    v->pend_x1 = -1;
    v->width = spec->width;
    v->height = spec->height;
    v->aspect_w = spec->aspect_w;
    v->aspect_h = spec->aspect_h;
    v->on_message = spec->on_message;
    v->ud = spec->ud;
    v->want_w = spec->window_width;
    v->want_h = spec->window_height;

    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT r;
    SetRect(&r, 0, 0, v->want_w, v->want_h);
    AdjustWindowRect(&r, style, FALSE);
    v->hwnd = CreateWindow(VIDEO_CLASS, spec->title ? spec->title : "GEMU", style,
                           CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                           NULL, NULL, gemu_win16_instance, v);
    if (!v->hwnd) {
        gemu_err("gemu: CreateWindow failed\n");
        free(v);
        return NULL;
    }
    ShowWindow(v->hwnd, gemu_win16_show);
    UpdateWindow(v->hwnd);
    return v;
}

void gemu_video_win16_destroy(GemuVideoWin16 *v) {
    if (!v) return;
    if (v->hwnd) {
        SetWindowLong(v->hwnd, 0, 0L);
        DestroyWindow(v->hwnd);
    }
    if (v->hpal) DeleteObject(v->hpal);
#ifdef GEMU_WIN2
    if (v->mdc) {
        if (v->mono) SelectObject(v->mdc, v->mono_old);
        DeleteDC(v->mdc);
    }
    if (v->mono) DeleteObject(v->mono);
    free(v->bits);
    if (v->ddc) {
        if (v->dev) SelectObject(v->ddc, v->dev_old);
        DeleteDC(v->ddc);
    }
    if (v->dev) DeleteObject(v->dev);
    free(v->dbits);
#endif
    free_fb(v);
    free(v->strip);
    free(v->xmap);
    free(v);
}

#ifdef GEMU_CODESEG
#pragma code_seg(GEMU_CODESEG, "CODE")
#endif

void gemu_video_win16_poll(void) {
    MSG msg;
    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

HWND gemu_video_win16_window(const GemuVideoWin16 *v) { return v ? v->hwnd : NULL; }

#ifdef GEMU_CODESEG
#pragma code_seg("video_win16_COLD", "CODE")
#endif

void gemu_video_win16_set_title(GemuVideoWin16 *v, const char *title) {
    SetWindowText(v->hwnd, title ? title : "GEMU");
}

void gemu_video_win16_menu_changed(GemuVideoWin16 *v) {
    if (!IsIconic(v->hwnd) && !IS_ZOOMED(v->hwnd))
        set_client_size(v, v->want_w, v->want_h);
}

void gemu_video_win16_set_geometry(GemuVideoWin16 *v, int w, int h, int aspect_w, int aspect_h) {
    int px, py, pw, ph, scale;
    long cw, ch;
    if (!v || w <= 0 || h <= 0) return;
    gemu_video_win16_picture_rect(v, &px, &py, &pw, &ph);
    scale = v->width > 0 ? (pw + v->width / 2) / v->width : 1;     /* nearest */
    if (scale < 1) scale = 1;
    while (scale > 1 && ((long)w * scale > 4000 || (long)h * scale > 4000)) scale--;
    v->width = w;
    v->height = h;
    v->aspect_w = aspect_w;
    v->aspect_h = aspect_h;
    v->sc_valid = false;
    cw = (long)w * scale;
    ch = aspect_w > 0 && aspect_h > 0 ? cw * aspect_h / aspect_w : (long)h * scale;
    InvalidateRect(v->hwnd, NULL, TRUE);
    if (IsIconic(v->hwnd) || IS_ZOOMED(v->hwnd)) return;
    set_client_size(v, (int)cw, (int)ch);
}
