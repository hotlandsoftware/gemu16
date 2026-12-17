/*
 * gemu_display_dos.c - GEMU's window, for DOS: the whole screen.  The
 * picture is shown in Mode X (320x240 in 256 colours, square pixels),
 * as big as fits in its shape; the machine's palette is the VGA's (colour
 * i the palette's entry i & mask), so a frame is its bytes, copied - only
 * the rows that changed.  Keys are bound as in the Windows window
 * (gemu_display_win16.c), by SDL's key names from the action table and
 * GEMU.INI.
 *
 * The picture is a view (gemu/dos.h): Ctrl+Alt+1 (..N on a machine with
 * several pictures) shows it, the monitor is the next (Ctrl+Alt+2, as in
 * QEMU and GEMU).  Esc opens the menus over it (dos_menu.c, drawn as the SDL
 * window's) - another key if GEMU.INI or -display vga,menu-key= says so;
 * on a keyboard machine (no_menu), whose keys are all its own, and from any
 * view, Ctrl+Alt+M (QEMU's key for its menu bar).
 */
#include "gemu_display_priv.h"
#include "gemu/dos.h"
#include "gemu/util.h"
#include "dos_gfx.h"
#include "dos_menu.h"
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DOS_MAX_BINDINGS GEMU_DISPLAY_MAX_ACTIONS
#define DOS_MAX_HELD     32
#define SCREEN_W         320
#define SCREEN_H         240

typedef struct DosBackend {
    GemuDisplay *parent;
    GemuInputSet inputs;
    DosView      view;

    /* key → action bits, from the action table and GEMU.INI */
    struct { GemuKey key; uint32_t bit; } bindings[DOS_MAX_BINDINGS];
    int n_bindings;
    GemuKey held[DOS_MAX_HELD];
    int n_held;
    /* down since the last poll, and of those up again (held to the next) */
    GemuKey fresh[DOS_MAX_HELD], late_up[DOS_MAX_HELD];
    int n_fresh, n_late_up;
    uint32_t held_bits;

    /* The picture: its size and shape, and where it goes on the screen */
    int fb_w, fb_h, aspect_w, aspect_h;
    int dx0, dy0, dw, dh;
    int16_t *ymap;               /* dh: the picture's row each screen row shows */
    /* each plane's screen columns: their byte in the row, the picture's column */
    int      plane_n[4];
    uint16_t *plane_off[4], *plane_src[4];
    uint8_t **rows;              /* fb_h rows: the frame taken in (the needed ones) */
    uint8_t  *needed, *dirty;    /* fb_h: shown at all; changed since drawn */
    uint32_t  dac[256];          /* the VGA's colours: pal[i & mask] */
    int       border;            /* the colour round the picture: the darkest */
    bool      dac_dirty, all_dirty, border_dirty, shown, have_frame;

    /* The menus */
    GemuKey   menu_key;          /* Esc, GEMU.INI's or -display's */
    bool      no_menu;           /* a keyboard machine: its keys all its own */
    GfxHost   host;              /* the picture under them (dos_gfx.h) */
    uint32_t  uses[256];         /* its pixels in each colour */
    int16_t   colmap[640];       /* under the menus: each column's picture column */
    int       colmap_w;          /* (the screen width it's for; 0: none yet) */
    uint32_t  hint_until;        /* "Esc: menu" shown until then (0: not) */
} DosBackend;

/* ── Binding table (as gemu_display_win16.c's) ───────────────────────────── */

static void build_bindings(DosBackend *b) {
    const GemuInputSet *s = &b->inputs;
    b->n_bindings = 0;
    for (int i = 0; i < s->n_actions && b->n_bindings < DOS_MAX_BINDINGS; i++) {
        char name[64];
        gemu_input_key(s, i, name, sizeof(name));
        GemuKey kc = gemu_key_from_name(name);
        if (!kc) continue;
        b->bindings[b->n_bindings].key = kc;
        b->bindings[b->n_bindings].bit = s->actions[i].bit;
        b->n_bindings++;
    }
}

static uint32_t key_bits(const DosBackend *b, GemuKey key) {
    uint32_t bits = 0;
    for (int i = 0; i < b->n_bindings; i++)
        if (b->bindings[i].key == key) bits |= b->bindings[i].bit;
    return bits;
}

static bool in_list(const GemuKey *l, int n, GemuKey key) {
    for (int i = 0; i < n; i++)
        if (l[i] == key) return true;
    return false;
}
static void drop_from(GemuKey *l, int *n, GemuKey key) {
    for (int i = 0; i < *n; i++)
        if (l[i] == key) { l[i] = l[--*n]; return; }
}

static void set_held(DosBackend *b, GemuKey key, bool down) {
    if (down) {
        if (in_list(b->held, b->n_held, key) && !in_list(b->late_up, b->n_late_up, key))
            return;                  /* auto-repeat */
        drop_from(b->late_up, &b->n_late_up, key);
        if (!in_list(b->fresh, b->n_fresh, key) && b->n_fresh < DOS_MAX_HELD) b->fresh[b->n_fresh++] = key;
    } else if (in_list(b->fresh, b->n_fresh, key)) {   /* down and up since the last poll */
        if (!in_list(b->late_up, b->n_late_up, key) && b->n_late_up < DOS_MAX_HELD)
            b->late_up[b->n_late_up++] = key;
        return;
    }
    for (int i = 0; i < b->n_held; i++)
        if (b->held[i] == key) {
            if (!down) b->held[i] = b->held[--b->n_held];
            return;
        }
    if (down && b->n_held < DOS_MAX_HELD) b->held[b->n_held++] = key;
}

static void update_actions(DosBackend *b) {
    uint32_t bits = 0;
    for (int i = 0; i < b->n_held; i++) bits |= key_bits(b, b->held[i]);
    b->held_bits = bits;
}

static void release_all_keys(DosBackend *b) {
    b->n_held = b->n_fresh = b->n_late_up = 0;
    b->held_bits = 0;
}

/* ── The picture ─────────────────────────────────────────────────────────── */

static void free_picture(DosBackend *b) {
    if (b->rows)
        for (int y = 0; y < b->fb_h; y++) free(b->rows[y]);
    free(b->rows);
    free(b->needed);
    free(b->dirty);
    free(b->ymap);
    for (int p = 0; p < 4; p++) {
        free(b->plane_off[p]);
        free(b->plane_src[p]);
        b->plane_off[p] = b->plane_src[p] = NULL;
    }
    b->rows = NULL;
    b->needed = b->dirty = NULL;
    b->ymap = NULL;
}

/* n near a whole multiple of unit (within 1/8), and that fits in max: it */
static int snap(int n, int unit, int max) {
    int k = (n + unit / 2) / unit;
    if (k >= 1 && k * unit <= max && abs(k * unit - n) * 8 <= n) return k * unit;
    return n;
}

/* Where a w x h picture of shape aw:ah (0: square pixels) goes, and the
 * tables that put it there. */
static bool setup_picture(DosBackend *b, int w, int h, int aw, int ah) {
    free_picture(b);
    b->fb_w = w > 0 ? w : 1;
    b->fb_h = h > 0 ? h : 1;
    b->aspect_w = aw;
    b->aspect_h = ah;
    if (aw <= 0 || ah <= 0) { aw = b->fb_w; ah = b->fb_h; }
    /* as big as fits, in its shape; then whole multiples of its pixels, if near */
    int dw = SCREEN_W, dh = (int)((long)SCREEN_W * ah / aw);
    if (dh > SCREEN_H) { dh = SCREEN_H; dw = (int)((long)SCREEN_H * aw / ah); }
    dh = snap(dh, b->fb_h, SCREEN_H);
    dw = snap((int)((long)dh * aw / ah), b->fb_w, SCREEN_W);
    if (dw > SCREEN_W) dw = SCREEN_W;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    b->dw = dw;
    b->dh = dh;
    b->dx0 = (SCREEN_W - dw) / 2;
    b->dy0 = (SCREEN_H - dh) / 2;

    b->rows = calloc((size_t)b->fb_h, sizeof *b->rows);
    b->needed = calloc((size_t)b->fb_h, 1);
    b->dirty = calloc((size_t)b->fb_h, 1);
    b->ymap = malloc((size_t)dh * sizeof *b->ymap);
    if (!b->rows || !b->needed || !b->dirty || !b->ymap) return false;
    for (int y = 0; y < dh; y++) {
        int sy = (int)(((long)y * b->fb_h + b->fb_h / 2) / dh);
        if (sy >= b->fb_h) sy = b->fb_h - 1;
        b->ymap[y] = (int16_t)sy;
        b->needed[sy] = 1;
    }
    for (int y = 0; y < b->fb_h; y++)
        if (b->needed[y] && !(b->rows[y] = calloc((size_t)b->fb_w, 1))) return false;
    for (int p = 0; p < 4; p++) {
        b->plane_n[p] = 0;
        b->plane_off[p] = malloc((size_t)(dw / 4 + 1) * sizeof(uint16_t));
        b->plane_src[p] = malloc((size_t)(dw / 4 + 1) * sizeof(uint16_t));
        if (!b->plane_off[p] || !b->plane_src[p]) return false;
    }
    for (int x = 0; x < dw; x++) {
        int sx = (int)(((long)x * b->fb_w + b->fb_w / 2) / dw);
        if (sx >= b->fb_w) sx = b->fb_w - 1;
        int col = b->dx0 + x, p = col & 3;
        b->plane_off[p][b->plane_n[p]] = (uint16_t)(col >> 2);
        b->plane_src[p][b->plane_n[p]++] = (uint16_t)sx;
    }
    b->all_dirty = true;
    return true;
}

static void take_indexed(GemuDisplay *d, const uint8_t *px, const uint8_t *const *rows,
                         const uint32_t *pal, unsigned mask, int w, int h) {
    DosBackend *b = d->backend;
    if (w != b->fb_w || h != b->fb_h || !b->rows) {
        if (!setup_picture(b, w, h, b->aspect_w, b->aspect_h)) return;
    }
    for (int i = 0; i < 256; i++) {
        uint32_t c = pal[(unsigned)i & mask] & 0xFFFFFFul;
        if (c != b->dac[i]) { b->dac[i] = c; b->dac_dirty = true; }
    }
    for (int y = 0; y < h; y++) {
        if (!b->needed[y]) continue;
        const uint8_t *src = rows ? rows[y] : px + (size_t)y * (size_t)w;
        if (memcmp(b->rows[y], src, (size_t)w) != 0) {
            memcpy(b->rows[y], src, (size_t)w);
            b->dirty[y] = 1;
        }
    }
    b->have_frame = true;
}

/* The screen round the picture in its palette's darkest colour (as the
 * Windows window's black; colour 0 is the machine's, whatever it is). */
static void draw_border(DosBackend *b) {
    long best = 0x7FFFFFFFL;
    int k = 0;
    for (int i = 0; i < 256; i++) {
        uint32_t c = b->dac[i];
        long lum = (long)((c >> 16) & 0xFF) * 3 + (long)((c >> 8) & 0xFF) * 6 + (long)(c & 0xFF);
        if (lum < best) { best = lum; k = i; }
    }
    if (k == b->border && !b->border_dirty) return;
    b->border = k;
    b->border_dirty = false;
    uint8_t DOSFAR *vga = DOS_PTR(0xA000, 0);
    outpw(0x3C4, 0x0F02);            /* every plane: 4 pixels a byte */
    for (int y = 0; y < SCREEN_H; y++) {
        uint8_t DOSFAR *row = vga + (unsigned)y * (SCREEN_W / 4);
        bool in = y >= b->dy0 && y < b->dy0 + b->dh;
        for (int x = 0; x < SCREEN_W / 4; x++)
            if (!in || x < b->dx0 / 4 || x >= (b->dx0 + b->dw + 3) / 4) row[x] = (uint8_t)k;
    }
    b->all_dirty = true;             /* (the picture's edge columns shared a byte) */
}

static void draw_hint(DosBackend *b);

static void draw(GemuDisplay *d) {
    DosBackend *b = d->backend;
    if (!b->shown || !b->rows) return;
    if (b->dac_dirty) {
        dos_set_dac(0, 256, b->dac);
        b->dac_dirty = false;
        draw_border(b);
    } else if (b->border_dirty) {
        draw_border(b);                /* (the hint's gone from it) */
    }
    uint8_t DOSFAR *vga = DOS_PTR(0xA000, 0);
    for (int p = 0; p < 4; p++) {
        int n = b->plane_n[p];
        const uint16_t *off = b->plane_off[p], *srcx = b->plane_src[p];
        outpw(0x3C4, (unsigned)(0x100u << p) | 0x02u);
        for (int y = 0; y < b->dh; y++) {
            int sy = b->ymap[y];
            if (!b->all_dirty && !b->dirty[sy]) continue;
            const uint8_t *src = b->rows[sy];
            uint8_t DOSFAR *dst = vga + (unsigned)(b->dy0 + y) * (SCREEN_W / 4);
            for (int i = 0; i < n; i++) dst[off[i]] = src[srcx[i]];
        }
    }
    memset(b->dirty, 0, (size_t)b->fb_h);
    b->all_dirty = false;
    draw_hint(b);
}

/* ── Under the menus ─────────────────────────────────────────────────────── */

/* Where the picture goes on a sw x sh screen: as big as fits, in its shape */
static void fit(const DosBackend *b, int sw, int sh, int *x0, int *y0, int *w, int *h) {
    int aw = b->aspect_w, ah = b->aspect_h;
    if (aw <= 0 || ah <= 0) { aw = b->fb_w; ah = b->fb_h; }
    int dw = sw, dh = (int)((long)sw * ah / aw);
    if (dh > sh) { dh = sh; dw = (int)((long)sh * aw / ah); }
    dh = snap(dh, b->fb_h, sh);
    dw = snap((int)((long)dh * aw / ah), b->fb_w, sw);
    if (dw > sw) dw = sw;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    *w = dw; *h = dh;
    *x0 = (sw - dw) / 2;
    *y0 = (sh - dh) / 2;
}

/* The picture's row sy, or the nearest one kept (a tall picture's rows on
 * a bigger screen than its own) */
static const uint8_t *row_near(const DosBackend *b, int sy) {
    for (int k = 0; k < b->fb_h; k++) {
        if (sy - k >= 0 && b->rows[sy - k]) return b->rows[sy - k];
        if (sy + k < b->fb_h && b->rows[sy + k]) return b->rows[sy + k];
    }
    return NULL;
}

static void backdrop(void *ud, int x, int y, int w, int h) {
    DosBackend *b = ud;
    static uint8_t line[640];
    int sw = gfx_w(), sh = gfx_h(), x0, y0, dw, dh;
    if (!b->rows || w > 640) return;
    fit(b, sw, sh, &x0, &y0, &dw, &dh);
    if (b->colmap_w != sw) {
        for (int c = 0; c < sw && c < 640; c++) {
            long sx = c < x0 || c >= x0 + dw ? -1 : ((long)(c - x0) * b->fb_w + b->fb_w / 2) / dw;
            b->colmap[c] = (int16_t)(sx >= b->fb_w ? b->fb_w - 1 : sx);
        }
        b->colmap_w = sw;
    }
    uint8_t edge = gfx_remap((uint8_t)b->border);
    for (int r = y; r < y + h; r++) {
        const uint8_t *src = NULL;
        if (r >= y0 && r < y0 + dh) {
            int sy = (int)(((long)(r - y0) * b->fb_h + b->fb_h / 2) / dh);
            src = row_near(b, sy < b->fb_h ? sy : b->fb_h - 1);
        }
        for (int c = 0; c < w; c++) {
            int sx = b->colmap[x + c];
            line[c] = src && sx >= 0 ? gfx_remap(src[sx]) : edge;
        }
        gfx_row(x, r, line, w);
    }
}

/* The menus' screen's picture as it is now (and the colours it uses most) */
static void prepare_menus(DosBackend *b) {
    memset(b->uses, 0, sizeof b->uses);
    if (b->rows)
        for (int y = 0; y < b->fb_h; y++)
            if (b->rows[y])
                for (int x = 0; x < b->fb_w; x++) b->uses[b->rows[y][x]]++;
    b->uses[b->border & 0xFF] += 0x10000ul;      /* (all round the picture) */
    b->colmap_w = 0;
    b->host.backdrop = backdrop;
    b->host.ud = b;
    b->host.dac = b->dac;
    b->host.uses = b->uses;
    gfx_set_host(&b->host);
    release_all_keys(b);
}

/* Machine > Menu key... */
static void change_menu_key(void *ud, int arg) {
    DosBackend *b = ud;
    DosKeyEvent ev;
    (void)arg;
    dos_gui_ask_key("Menu key", "Press the key that opens the menus.\n"
                    "(Ctrl+Alt+M opens them too, always.)", &ev);
    const char *name = gemu_key_name(ev.key);
    if (!name || !name[0]) return;
    b->menu_key = ev.key;
    if (!gemu_ini_write("GEMU", "MenuKey", name))
        dos_gui_message("GEMU", "GEMU.INI could not be written.", "OK");
}

/* View > (a view): arg is its number * 16 + which of its screens */
static void show_view(void *ud, int arg) {
    (void)ud;
    DosView *v = dos_view_at(arg >> 4);
    if (v) dos_view_show(v, arg & 15);
}

static bool view_is(void *ud, int arg) {
    (void)ud;
    DosView *v = dos_view_at(arg >> 4);
    return v && dos_view_shown() == v && v->which == (arg & 15);
}

static GemuMenu *find_menu(GemuMenu *bar, const char *label) {
    for (int i = 0; i < bar->n; i++)
        if (bar->items[i].type == GEMU_MENU_SUBMENU && strcmp(bar->items[i].label, label) == 0)
            return bar->items[i].submenu;
    return NULL;
}

/* The model's last item moved to index at */
static void move_last_to(GemuMenu *m, int at) {
    if (at < 0 || at >= m->n - 1) return;
    GemuMenuItem it = m->items[m->n - 1];
    memmove(&m->items[at + 1], &m->items[at], (size_t)(m->n - 1 - at) * sizeof it);
    m->items[at] = it;
}

/* The DOS screen's own items: Machine > Menu key..., and the View menu's
 * screens (QEMU's consoles: Ctrl+Alt+1..N) */
static void extend_menus(void *ud, GemuMenu *bar) {
    DosBackend *b = ud;
    GemuDisplay *d = b->parent;
    GemuMenu *m = find_menu(bar, "Machine");
    if (m) {
        int at = m->n;
        for (int i = m->n - 1; i >= 0; i--)
            if (m->items[i].type == GEMU_MENU_SEPARATOR) { at = i; break; }
        GemuMenuItem *it = gemu_menu_add(m, GEMU_MENU_ACTION, "Menu key...", change_menu_key, b, 0);
        if (it) {
            snprintf(it->shortcut, sizeof it->shortcut, "%s",
                     b->no_menu ? "Ctrl+Alt+M" : gemu_key_name(b->menu_key));
            move_last_to(m, at);
        }
    }
    int others = 0;
    for (int i = 0; i < dos_view_count(); i++)
        if (dos_view_at(i) != &b->view) others++;
    if (!others) return;
    GemuMenu *view = find_menu(bar, "View");
    bool fresh = view == NULL;
    if (fresh) {
        view = gemu_menu_add_submenu(bar, "View");
        if (!view) return;
        if (bar->n >= 2 && strcmp(bar->items[bar->n - 2].label, "Help") == 0) move_last_to(bar, bar->n - 2);
    }
    int number = 1;
    for (int i = 0; i < dos_view_count(); i++) {
        DosView *v = dos_view_at(i);
        if (v == &b->view) {
            if (fresh) {
                GemuMenuItem *it = gemu_menu_add(view, GEMU_MENU_RADIO, "Picture", show_view, NULL, i * 16);
                if (it) {
                    it->checked = view_is;
                    snprintf(it->shortcut, sizeof it->shortcut, "Ctrl+Alt+%d", number);
                }
            }
            if (d->n_heads > 1 || fresh) gemu_menu_add_separator(view);
            number += v->n;
            continue;
        }
        GemuMenuItem *it = gemu_menu_add(view, GEMU_MENU_RADIO, v->name ? v->name : "Screen",
                                         show_view, NULL, i * 16);
        if (!it) continue;
        it->checked = view_is;
        if (number <= 9) snprintf(it->shortcut, sizeof it->shortcut, "Ctrl+Alt+%d", number);
        number += v->n;
    }
}

static void open_menus(DosBackend *b) {
    prepare_menus(b);
    dos_menu_run(b->parent, b->no_menu ? 0 : b->menu_key, extend_menus, b);
    release_all_keys(b);
}

static void menu_hook(void *ud) { open_menus(ud); }

/* "Esc: menu", for a while at the start: in the screen's corner */
static void draw_hint(DosBackend *b) {
    if (!b->hint_until) return;
    if ((int32_t)(dos_ms() - b->hint_until) >= 0) {
        b->hint_until = 0;
        b->all_dirty = b->border_dirty = true;      /* (the picture under it again) */
        return;
    }
    char hint[48];
    snprintf(hint, sizeof hint, " %s: menu ",
             b->no_menu || !gemu_display_show_menubar() ? "Ctrl+Alt+M" : gemu_key_name(b->menu_key));
    int bright = 0;
    long best = -1;
    for (int i = 0; i < 256; i++) {
        uint32_t c = b->dac[i];
        long lum = (long)((c >> 16) & 0xFF) * 3 + (long)((c >> 8) & 0xFF) * 6 + (long)(c & 0xFF);
        if (lum > best) { best = lum; bright = i; }
    }
    gfx_text_raw(4, SCREEN_H - 18, hint, (uint8_t)bright, (uint8_t)b->border);
}

/* ── The view ────────────────────────────────────────────────────────────── */

static void view_show(DosView *v, int which) {
    DosBackend *b = v->ud;
    GemuDisplay *d = b->parent;
    release_all_keys(b);
    if (which != d->head && which < d->n_heads) gemu_display_select_head(d, which);
    dos_set_mode_x();
    b->shown = true;
    b->dac_dirty = b->all_dirty = b->border_dirty = true;
    draw(d);
}

static void view_hide(DosView *v) {
    DosBackend *b = v->ud;
    b->shown = false;
    release_all_keys(b);
}

static void view_key(DosView *v, const DosKeyEvent *ev) {
    DosBackend *b = v->ud;
    GemuDisplay *d = b->parent;
    if (ev->down && !ev->repeat && ev->key && ev->key == b->menu_key && !b->no_menu &&
        gemu_display_show_menubar() && !key_bits(b, ev->key)) {
        /* the menus (unless the key's the machine's: bound, or a keyboard's) */
        open_menus(b);
        return;
    }
    if (!ev->key) return;
    if (ev->down && ev->ch && ev->ch < 0x80) gemu_display_push_raw(d, ev->ch);
    set_held(b, ev->key, ev->down);
    if (key_bits(b, ev->key)) update_actions(b);
}

/* ── Backend callbacks ───────────────────────────────────────────────────── */

static uint32_t do_poll(GemuDisplay *d) {
    DosBackend *b = d->backend;
    dos_pump();
    uint32_t bits = b->held_bits;
    int n_late = b->n_late_up;
    b->n_fresh = b->n_late_up = 0;
    if (n_late) {
        GemuKey late[DOS_MAX_HELD];
        memcpy(late, b->late_up, (size_t)n_late * sizeof *late);
        for (int i = 0; i < n_late; i++) set_held(b, late[i], false);
        update_actions(b);
    }
    return bits;
}

static bool do_is_key_held(GemuDisplay *d, const char *name) {
    DosBackend *b = d->backend;
    GemuKey kc = gemu_key_from_name(name);
    return kc && in_list(b->held, b->n_held, kc);
}

static void do_set_title(GemuDisplay *d, const char *title) { (void)d; (void)title; }

static void do_set_geometry(GemuDisplay *d, int w, int h, int aspect_w, int aspect_h) {
    DosBackend *b = d->backend;
    setup_picture(b, w, h, aspect_w, aspect_h);
    if (b->shown) {
        dos_set_mode_x();            /* (the old picture's edges cleared) */
        b->dac_dirty = b->border_dirty = true;
    }
}

static void do_destroy(GemuDisplay *d) {
    DosBackend *b = d->backend;
    if (!b) return;
    dos_view_remove(&b->view);
    dos_set_menu_hook(NULL, NULL);
    gfx_set_host(NULL);
    free_picture(b);
    free(b);
    d->backend = NULL;
}

static void ui_about(GemuDisplay *d) {
    DosBackend *b = d->backend;
    prepare_menus(b);
    dos_gui_message("About GEMU", gemu_display_about_text(), "Close");
}

static void ui_message(GemuDisplay *d, const char *text) {
    DosBackend *b = d->backend;
    prepare_menus(b);
    dos_gui_message("GEMU", text, "OK");
}

static bool ui_choose_file(GemuDisplay *d, const char *title, char *path, size_t len) {
    DosBackend *b = d->backend;
    prepare_menus(b);
    path[0] = 0;
    return dos_gui_choose_file(title, path, len);
}

static int ui_choose_item(GemuDisplay *d, const char *title, const char *prompt,
                          const char *accept, const char *const *items, int n, int sel) {
    DosBackend *b = d->backend;
    prepare_menus(b);
    int picked = dos_gui_choose(title, prompt, accept, items, n, sel);
    release_all_keys(b);
    return picked;
}

static void do_set_input(GemuDisplay *d, const GemuDisplayConfig *cfg) {
    DosBackend *b = d->backend;
    b->no_menu = cfg->no_menu;
    gemu_input_set_init(&b->inputs, cfg);
    build_bindings(b);
    release_all_keys(b);
}

static int ui_input_pages(GemuDisplay *d) {
    DosBackend *b = d->backend;
    return gemu_input_page_count(&b->inputs);
}

static void ui_input_page_label(GemuDisplay *d, int page, char *buf, size_t len) {
    DosBackend *b = d->backend;
    gemu_input_page_label(&b->inputs, page, buf, len);
}

static void ui_input_config(GemuDisplay *d, int page) {
    DosBackend *b = d->backend;
    prepare_menus(b);
    dos_input_dialog(&b->inputs, page);
    build_bindings(b);
    release_all_keys(b);
}

static void do_reset_input_bindings(GemuDisplay *d) {
    DosBackend *b = d->backend;
    if (!gemu_input_reset(&b->inputs)) {
        prepare_menus(b);
        dos_gui_message("GEMU", "GEMU.INI could not be written.", "OK");
    }
    build_bindings(b);
    release_all_keys(b);
}

/* (the menus are built as they open; a machine's monitors are the
 * picture's Ctrl+Alt numbers) */
static void ui_menus_changed(GemuDisplay *d) {
    DosBackend *b = d->backend;
    b->view.n = d->n_heads > 1 ? d->n_heads : 1;
}

/* ── Create ──────────────────────────────────────────────────────────────── */

GemuDisplay *gemu_display_dos_create(const GemuDisplayConfig *cfg) {
    DosBackend *b = calloc(1, sizeof(*b));
    GemuDisplay *d = calloc(1, sizeof(*d));
    if (!b || !d) { free(b); free(d); return NULL; }
    b->parent = d;
    d->pointer.x = d->pointer.y = -1;
    d->backend = b;
    b->no_menu = cfg->no_menu;
    {
        char name[32];
        const char *k = gemu_display_menu_key();
        if (!k && gemu_ini_read("GEMU", "MenuKey", name, sizeof name)) k = name;
        b->menu_key = k ? gemu_key_from_name(k) : 0;
        if (!b->menu_key) b->menu_key = gemu_key_from_name("Escape");
    }
    gemu_input_set_init(&b->inputs, cfg);
    build_bindings(b);
    if (!setup_picture(b, cfg->fb_width, cfg->fb_height, cfg->aspect_w, cfg->aspect_h)) {
        free_picture(b);
        free(b);
        free(d);
        return NULL;
    }

    d->do_take_indexed = take_indexed;
    d->do_draw         = draw;
    d->do_poll         = do_poll;
    d->do_set_title    = do_set_title;
    d->do_set_geometry = do_set_geometry;
    d->do_is_key_held  = do_is_key_held;
    d->do_destroy      = do_destroy;
    d->ui_about        = ui_about;
    d->ui_menus_changed = ui_menus_changed;
    d->ui_choose_file  = ui_choose_file;
    d->ui_message      = ui_message;
    d->ui_choose_item  = ui_choose_item;
    d->ui_input_pages          = ui_input_pages;
    d->ui_input_page_label     = ui_input_page_label;
    d->ui_input_config         = ui_input_config;
    d->do_reset_input_bindings = do_reset_input_bindings;
    d->do_set_input            = do_set_input;

    dos_init();
    b->view.order = DOS_VIEW_PICTURE;
    b->view.n = 1;
    b->view.show = view_show;
    b->view.hide = view_hide;
    b->view.key = view_key;
    b->view.ud = b;
    b->view.name = "Picture";
    dos_view_add(&b->view);
    dos_set_menu_hook(menu_hook, b);
    b->hint_until = dos_ms() + 4000u;
    dos_view_show(&b->view, 0);
    return d;
}
