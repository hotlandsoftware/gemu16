/* The menus' screen: see dos_gfx.h. */
#include "dos_gfx.h"
#include <conio.h>
#include <string.h>

static const uint32_t menu_rgb[GFX_N] = {
    0x1E2A40, 0x3C5A8C, 0xF4F4EE, 0x9A9A9A, 0x000080, 0x404048,
    0xC0C0C0, 0x808080, 0x203080, 0x000000, 0xFFFFFF,
};

static const GfxHost *host;
static int depth, mode, W, H;
static uint8_t idx[GFX_N];           /* each menu colour's VGA colour */
static uint8_t remap_t[256];
static bool reserved[256];
static uint32_t dac[256];            /* the VGA's colours now (undimmed) */
static uint8_t rowbuf[640];

void gfx_set_host(const GfxHost *h) { host = h; }
bool gfx_active(void) { return depth > 0; }
int gfx_w(void) { return W; }
int gfx_h(void) { return H; }
uint8_t gfx_remap(uint8_t i) { return remap_t[i]; }

static long dist(uint32_t a, uint32_t b) {
    long dr = (long)((a >> 16) & 0xFF) - (long)((b >> 16) & 0xFF);
    long dg = (long)((a >> 8) & 0xFF) - (long)((b >> 8) & 0xFF);
    long db = (long)(a & 0xFF) - (long)(b & 0xFF);
    return dr * dr * 3 + dg * dg * 4 + db * db * 2;
}

/* Which VGA colours the menus take: those the picture uses least */
static void choose_colours(void) {
    memset(reserved, 0, sizeof reserved);
    for (int i = 0; i < 256; i++) dac[i] = host ? host->dac[i] & 0xFFFFFFul : 0;
    for (int c = 0; c < GFX_N; c++) {
        int best = -1;
        uint32_t least = 0xFFFFFFFFul;
        for (int i = 255; i >= 0; i--) {   /* (the high ones, if all unused) */
            uint32_t u = host ? host->uses[i] : 0;
            if (!reserved[i] && u < least) { least = u; best = i; }
        }
        reserved[best] = true;
        idx[c] = (uint8_t)best;
    }
    for (int i = 0; i < 256; i++) {
        remap_t[i] = (uint8_t)i;
        if (!reserved[i] || !host || !host->uses[i]) continue;
        long bestd = 0x7FFFFFFFL;
        for (int k = 0; k < 256; k++)
            if (!reserved[k] && dist(dac[i], dac[k]) < bestd) {
                bestd = dist(dac[i], dac[k]);
                remap_t[i] = (uint8_t)k;
            }
    }
    for (int c = 0; c < GFX_N; c++) dac[idx[c]] = menu_rgb[c];
}

static void enter(void) {
    if (dos_set_mode_vesa()) {
        W = 640;
        H = 480;
    } else {
        dos_set_mode_x();
        W = 320;
        H = 240;
    }
    mode = dos_mode();
    choose_colours();
    dos_set_dac(0, 256, dac);
    gfx_restore(0, 0, W, H);
}

/* (a text screen came between: the menus' screen again) */
static void ensure(void) {
    if (depth > 0 && dos_mode() != mode) enter();
}

void gfx_begin(void) {
    if (depth++ == 0) enter();
    else ensure();
}

void gfx_end(void) {
    if (depth == 0 || --depth > 0) return;
    dos_view_redraw();
}

void gfx_dim(bool on) {
    uint32_t d[256];
    ensure();
    for (int i = 0; i < 256; i++) {
        uint32_t c = dac[i];
        if (on && !reserved[i])     /* upstream's black at 96/255 over it */
            c = (((c >> 16) & 0xFF) * 159u / 255u) << 16 | (((c >> 8) & 0xFF) * 159u / 255u) << 8 |
                (c & 0xFF) * 159u / 255u;
        d[i] = c;
    }
    dos_set_dac(0, 256, d);
}

/* ── Rows ────────────────────────────────────────────────────────────────── */

static void put_row(int x, int y, const uint8_t *px, int n) {
    if (y < 0 || y >= (dos_mode() == DOS_MODE_VESA ? 480 : 240)) return;
    int sw = dos_mode() == DOS_MODE_VESA ? 640 : 320;
    if (x < 0) { px -= x; n += x; x = 0; }
    if (x + n > sw) n = sw - x;
    if (n <= 0) return;
    if (dos_mode() == DOS_MODE_VESA) {
        uint32_t off = (uint32_t)y * (uint32_t)dos_vesa_pitch() + (uint32_t)x;
        while (n > 0) {
            uint8_t DOSFAR *win = dos_vesa_window(off);
            unsigned o = (unsigned)(off & 0xFFFFu);
            uint32_t room = 0x10000ul - o;             /* (64 KB: no int holds it) */
            int k = room < (uint32_t)n ? (int)room : n;
            memcpy(win + o, px, (size_t)k);
            px += k;
            n -= k;
            off += (uint32_t)k;
        }
        return;
    }
    uint8_t DOSFAR *dst = (uint8_t DOSFAR *)DOS_PTR(0xA000, 0) + (unsigned)y * 80u;
    for (int p = 0; p < 4; p++) {
        int i = (p - x) & 3;
        if (i >= n) continue;
        outpw(0x3C4, (unsigned)(0x100u << ((x + i) & 3)) | 0x02u);
        for (; i < n; i += 4) dst[(unsigned)(x + i) >> 2] = px[i];
    }
}

void gfx_row(int x, int y, const uint8_t *px, int n) {
    ensure();
    put_row(x, y, px, n);
}

void gfx_fill(int x, int y, int w, int h, int colour) {
    ensure();
    if (w <= 0 || h <= 0) return;
    if (w > (int)sizeof rowbuf) w = (int)sizeof rowbuf;
    memset(rowbuf, idx[colour], (size_t)w);
    for (int r = 0; r < h; r++) put_row(x, y + r, rowbuf, w);
}

void gfx_frame(int x, int y, int w, int h, int colour) {
    gfx_fill(x, y, w, 1, colour);
    gfx_fill(x, y + h - 1, w, 1, colour);
    gfx_fill(x, y, 1, h, colour);
    gfx_fill(x + w - 1, y, 1, h, colour);
}

void gfx_text_raw(int x, int y, const char *s, uint8_t fg, uint8_t bg) {
    const uint8_t *font = dos_font16();
    int n = (int)strlen(s);
    if (n > (int)sizeof rowbuf / 8) n = (int)sizeof rowbuf / 8;
    for (int gy = 0; gy < 16; gy++) {
        uint8_t *o = rowbuf;
        for (int c = 0; c < n; c++) {
            uint8_t bits = font[(uint8_t)s[c] * 16 + gy];
            for (int b = 0; b < 8; b++) *o++ = (bits & (0x80 >> b)) ? fg : bg;
        }
        put_row(x, y + gy, rowbuf, n * 8);
    }
}

void gfx_text(int x, int y, const char *s, int max, int fg, int bg) {
    char cut[81];
    ensure();
    size_t n = strlen(s);
    if (max >= 0 && n > (size_t)max) n = (size_t)max;
    if (n > 80) n = 80;
    memcpy(cut, s, n);
    cut[n] = 0;
    gfx_text_raw(x, y, cut, idx[fg], idx[bg]);
}

void gfx_restore(int x, int y, int w, int h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    if (host && host->backdrop) host->backdrop(host->ud, x, y, w, h);
    else gfx_fill(x, y, w, h, GFX_BLACK);
}
