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
    /* (GEMU16 real mode: no copy of the frame - 61 KB of the NES's - the
     * window draws from the caller's rows, which live as long as its
     * machine, and all of them each time: no old frame to compare with) */
    if (w != v->fb_w || h != v->fb_h) {
        free_fb(v);
        if (!(v->fb = malloc((size_t)h * sizeof(*v->fb)))) return;
        v->fb_w = w;
        v->fb_h = h;
        v->sc_valid = false;
        InvalidateRect(v->hwnd, NULL, FALSE);
    }
    for (int y = 0; y < h; y++)
        v->fb[y] = (uint8_t *)(rows ? rows[y] : px + (size_t)y * w);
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
    SetWindowPos(v->hwnd, NULL, 0, 0, ww, wh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    GetClientRect(v->hwnd, &c);
    if (c.right != cw || c.bottom != ch)
        SetWindowPos(v->hwnd, NULL, 0, 0, ww + cw - c.right, wh + ch - c.bottom,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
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
#endif
    free_fb(v);
    free(v->strip);
    free(v->xmap);
    free(v);
}

void gemu_video_win16_poll(void) {
    MSG msg;
    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

HWND gemu_video_win16_window(const GemuVideoWin16 *v) { return v ? v->hwnd : NULL; }

void gemu_video_win16_set_title(GemuVideoWin16 *v, const char *title) {
    SetWindowText(v->hwnd, title ? title : "GEMU");
}

void gemu_video_win16_menu_changed(GemuVideoWin16 *v) {
    if (!IsIconic(v->hwnd) && !IsZoomed(v->hwnd))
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
    if (IsIconic(v->hwnd) || IsZoomed(v->hwnd)) return;
    set_client_size(v, (int)cw, (int)ch);
}
