/*
 * video_win16.c - the Windows 3.1 video window (gemu/video_win16.h): GEMU's
 * video_win32.c for GDI as it was in 1992.
 *
 * As there, GEMU scales the frame itself (nearest neighbour), only the part
 * that changed, a strip of rows at a time, and gives GDI strips that need no
 * stretching.  The strips are 8-bit DIBs, stored bottom row first (3.1 has no
 * top-down DIBs), and never pass 64 KB.  The frame is kept in bands of rows,
 * each in a segment of its own, so it may be bigger than 64 KB.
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
    int       sc_x, sc_y, sc_w, sc_h;  /* the picture rect the strip and xmap are for */
    bool      sc_valid;
    uint8_t  *strip;
    unsigned  strip_cap;
    int       strip_rows;
    int      *xmap;                /* xmap[dx]: the framebuffer column picture column dx shows */
    int       xmap_cap;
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
        v->bmi.h.biWidth  = stride;
        v->bmi.h.biHeight = rows;
        SetDIBitsToDevice(dc, v->sc_x + dx0, v->sc_y + y0, cols, rows, 0, 0, 0, rows,
                          v->strip, (BITMAPINFO *)&v->bmi, DIB_RGB_COLORS);
    }
}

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
        draw_area(v, dc, 0, 0, v->fb_w, v->fb_h);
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

void gemu_video_win16_take_indexed(GemuVideoWin16 *v, const uint8_t *px,
                                   const uint8_t *const *rows, const uint32_t *pal,
                                   unsigned mask, int w, int h) {
    if (!v || (!px && !rows) || !pal || w <= 0 || h <= 0 || h > 4096) return;
    if (!rows && (long)w * h > 65000L) return;
    mask &= 0xFFu;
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
}

bool gemu_video_win16_pending(const GemuVideoWin16 *v) { return v && v->pend_x1 >= 0; }

void gemu_video_win16_draw(GemuVideoWin16 *v) {
    if (!v || !v->fb) return;
    if (!IsIconic(v->hwnd)) {
        HDC dc = GetDC(v->hwnd);
        bool remade;
        if (picture_ready(v, &remade)) {
            if (remade)
                draw_area(v, dc, 0, 0, v->fb_w, v->fb_h);
            else if (v->pend_x1 >= 0)
                draw_area(v, dc, v->pend_x0, v->pend_y0, v->pend_x1 + 1, v->pend_y1 + 1);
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
    wc.hIcon         = LoadIcon(gemu_win16_instance, MAKEINTRESOURCE(1));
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
