/*
 * The menu bar and its dialogs over the picture: see dos_menu.h.  Drawn as
 * upstream GEMU's SDL window's (core/src/gemu_menubar_sdl.c: DOSBox-X's
 * look, the VGA font, the same colours and sizes; the dialogs Windows 3.1's),
 * by keyboard - there's no mouse.
 */
#include "dos_menu.h"
#include "dos_gfx.h"
#include "dos_text.h"
#include "gemu/menu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GW         8
#define GH         16
#define BAR_H      (GH + 4)
#define MAX_DEPTH  4              /* the bar's menu + 3 submenu levels */
#define MAX_TITLES 16

static void next_key(DosKeyEvent *ev) { dos_text_key(ev); }

static bool ctrl_alt_m(const DosKeyEvent *ev) {
    return ev->vk == 'M' && dos_key_held(VK_CONTROL) && dos_key_held(VK_MENU);
}

static int text_w(const char *s) { return (int)strlen(s) * GW; }

/* s in at most max characters: its middle out, for "..." */
static void ellipsize(const char *s, char *out, size_t out_len, int max) {
    int n = (int)strlen(s);
    if (max < 0) max = 0;
    if (n <= max || max < 5) {
        snprintf(out, out_len, "%.*s", max < n ? max : n, s);
        return;
    }
    int head = (max - 3) / 2, tail = max - 3 - head;
    snprintf(out, out_len, "%.*s...%s", head, s, s + n - tail);
}

/* ── The menus ───────────────────────────────────────────────────────────── */

typedef struct {
    GemuMenu *menu;
    int sel;                      /* highlighted item, -1: none */
    int x, y, w, h;
    int chars;                    /* room for a label */
} Level;

static struct {
    GemuMenu *bar;
    int open;                     /* the bar's open menu */
    Level lv[MAX_DEPTH], drawn[MAX_DEPTH];
    int depth, n_drawn, drawn_open;
    int tx[MAX_TITLES], n_titles;
} M;

static bool selectable(const GemuMenuItem *it) {
    return it->type != GEMU_MENU_SEPARATOR && gemu_menu_item_enabled(it) &&
           (it->type != GEMU_MENU_SUBMENU || (it->submenu && it->submenu->n > 0));
}

static int item_h(const GemuMenuItem *it) { return it->type == GEMU_MENU_SEPARATOR ? 6 : GH + 4; }

/* A drop-down's widest label and widest shortcut (the arrow, a submenu's) */
static void level_text_w(const GemuMenu *m, int *label_w, int *short_w) {
    *label_w = *short_w = 0;
    for (int i = 0; i < m->n; i++) {
        int lw = text_w(m->items[i].label), sw = text_w(m->items[i].shortcut);
        if (m->items[i].type == GEMU_MENU_SUBMENU) sw = GW;
        if (lw > *label_w) *label_w = lw;
        if (sw > *short_w) *short_w = sw;
    }
}

static int chrome_w(int short_w) { return 16 + 2 * GW + (short_w ? 3 * GW + short_w : 0); }

static int widest_child_w(const GemuMenu *m) {
    int widest = 0;
    for (int i = 0; i < m->n; i++) {
        const GemuMenu *sub = m->items[i].submenu;
        if (m->items[i].type != GEMU_MENU_SUBMENU || !sub) continue;
        int lw, sw;
        level_text_w(sub, &lw, &sw);
        if (chrome_w(sw) + lw > widest) widest = chrome_w(sw) + lw;
    }
    return widest;
}

static int item_top(const Level *v, int i) {
    int y = v->y + 1;
    for (int k = 0; k < i; k++) y += item_h(&v->menu->items[k]);
    return y;
}

/* Where level l goes (upstream's draw_level: as wide as the screen leaves
 * beside the submenus it opens, long labels losing their middles) */
static void layout(int l) {
    Level *v = &M.lv[l];
    int W = gfx_w(), H = gfx_h();
    int x, y;
    if (l == 0) {
        x = M.tx[M.open];
        y = BAR_H;
    } else {
        const Level *p = &M.lv[l - 1];
        x = p->x + p->w - 2;              /* (submenus overlap by 2) */
        y = item_top(p, p->sel) - 1;
    }
    int label_w, short_w, h = 2;
    level_text_w(v->menu, &label_w, &short_w);
    for (int i = 0; i < v->menu->n; i++) h += item_h(&v->menu->items[i]);
    int chrome = chrome_w(short_w), child = widest_child_w(v->menu);
    int max_w = W - (child ? child - 2 : 0);
    int least = chrome + 28 * GW;
    if (least > W) least = W;
    if (least < chrome + 8 * GW) least = chrome + 8 * GW;
    if (max_w < least) max_w = least;
    int room = max_w - chrome;
    if (label_w > room) label_w = room / GW * GW;
    int w = chrome + label_w;
    if (child && x + w + child - 2 > W) x = W - w - child + 2;
    if (x + w > W) x = W - w;
    if (y + h > H) y = H - h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    v->x = x; v->y = y; v->w = w; v->h = h;
    v->chars = label_w / GW;
}

static void draw_level(const Level *v) {
    int x = v->x, y = v->y, w = v->w, h = v->h, pad = 8;
    gfx_fill(x + w, y + 3, 3, h, GFX_BLACK);          /* the drop shadow */
    gfx_fill(x + 3, y + h, w, 3, GFX_BLACK);
    gfx_fill(x + 1, y + 1, w - 2, h - 2, GFX_MENU_BG);
    gfx_frame(x, y, w, h, GFX_BORDER);
    int iy = y + 1;
    for (int i = 0; i < v->menu->n; i++) {
        const GemuMenuItem *it = &v->menu->items[i];
        int ih = item_h(it);
        if (it->type == GEMU_MENU_SEPARATOR) {
            gfx_fill(x + 4, iy + ih / 2, w - 8, 1, GFX_DIS);
        } else {
            bool en = selectable(it), hi = i == v->sel && en;
            int bg = hi ? GFX_NAVY : GFX_MENU_BG;
            int fg = !en ? GFX_DIS : hi ? GFX_WHITE : GFX_BLACK;
            if (hi) gfx_fill(x + 1, iy, w - 2, ih, GFX_NAVY);
            int ty = iy + 2;
            if ((it->type == GEMU_MENU_CHECK || it->type == GEMU_MENU_RADIO) &&
                gemu_menu_item_checked(it))
                gfx_text(x + pad, ty, it->type == GEMU_MENU_RADIO ? "\x07" : "\xFB", -1, fg, bg);
            char shown[100];
            ellipsize(it->label, shown, sizeof shown, v->chars);
            gfx_text(x + pad + 2 * GW, ty, shown, -1, fg, bg);
            const char *right = it->type == GEMU_MENU_SUBMENU ? "\x10" : it->shortcut;
            if (right[0]) gfx_text(x + w - pad - text_w(right), ty, right, -1, fg, bg);
        }
        iy += ih;
    }
}

static void draw_bar(void) {
    gfx_fill(0, 0, gfx_w(), BAR_H, GFX_BAR_BG);
    int x = 4;
    M.n_titles = 0;
    for (int i = 0; i < M.bar->n && i < MAX_TITLES; i++) {
        const char *t = M.bar->items[i].label;
        int w = text_w(t) + 12;
        int bg = i == M.open ? GFX_BAR_HI : GFX_BAR_BG;
        M.tx[i] = x;
        if (i == M.open) gfx_fill(x, 0, w, BAR_H, GFX_BAR_HI);
        gfx_text(x + 6, 2, t, -1, GFX_WHITE, bg);
        x += w;
        M.n_titles++;
    }
    M.drawn_open = M.open;
}

static bool same(const Level *a, const Level *b) {
    return a->menu == b->menu && a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h;
}

/* The menus as they are now: what's gone restored, what's open drawn */
static void render(void) {
    bool bar = M.drawn_open != M.open;
    for (int l = 0; l < M.depth; l++) layout(l);
    for (int k = 0; k < M.n_drawn; k++)
        if (k >= M.depth || !same(&M.drawn[k], &M.lv[k])) {
            gfx_restore(M.drawn[k].x, M.drawn[k].y, M.drawn[k].w + 3, M.drawn[k].h + 3);
            if (M.drawn[k].y < BAR_H) bar = true;
        }
    if (bar) draw_bar();
    for (int l = 0; l < M.depth; l++) {
        draw_level(&M.lv[l]);
        M.drawn[l] = M.lv[l];
    }
    M.n_drawn = M.depth;
}

static int first_selectable(const GemuMenu *m) {
    for (int i = 0; m && i < m->n; i++)
        if (selectable(&m->items[i])) return i;
    return -1;
}

static void open_menu(int index) {
    if (index < 0 || index >= M.n_titles) return;
    M.open = index;
    M.depth = 1;
    M.lv[0].menu = M.bar->items[index].submenu;
    M.lv[0].sel = first_selectable(M.lv[0].menu);
}

/* Level l's highlighted submenu opened, its first item highlighted */
static void open_sub(int l) {
    const GemuMenuItem *it = &M.lv[l].menu->items[M.lv[l].sel];
    if (l + 1 >= MAX_DEPTH || it->type != GEMU_MENU_SUBMENU || !selectable(it)) return;
    M.depth = l + 2;
    M.lv[l + 1].menu = it->submenu;
    M.lv[l + 1].sel = first_selectable(it->submenu);
}

static void move_sel(int dir) {
    Level *v = &M.lv[M.depth - 1];
    int n = v->menu->n;
    for (int k = 1; k <= n; k++) {
        int i = ((v->sel < 0 ? (dir > 0 ? -1 : 0) : v->sel) + dir * k + n * 4) % n;
        if (selectable(&v->menu->items[i])) { v->sel = i; return; }
    }
}

static void jump_to_letter(int ch) {
    Level *v = &M.lv[M.depth - 1];
    int n = v->menu->n;
    char b = (char)(ch >= 'a' && ch <= 'z' ? ch - 32 : ch);
    for (int k = 1; k <= n; k++) {
        int i = (v->sel + k + n) % n;
        char a = v->menu->items[i].label[0];
        if (a >= 'a' && a <= 'z') a = (char)(a - 32);
        if (a == b && selectable(&v->menu->items[i])) { v->sel = i; return; }
    }
}

void dos_menu_run(GemuDisplay *d, GemuKey menu_key,
                  void (*extend)(void *ud, GemuMenu *bar), void *ud) {
    GemuMenu *bar = gemu_display_build_menubar(d);
    if (!bar) return;
    if (extend) extend(ud, bar);
    if (bar->n == 0) { gemu_menu_free(bar); return; }
    memset(&M, 0, sizeof M);
    M.bar = bar;
    gfx_begin();
    draw_bar();
    open_menu(0);

    GemuMenuItem chosen;
    bool have = false;
    for (;;) {
        render();
        DosKeyEvent ev;
        next_key(&ev);
        if (ctrl_alt_m(&ev) || (menu_key && ev.key == menu_key && ev.vk != VK_ESCAPE)) break;
        int l = M.depth - 1;
        Level *v = &M.lv[l];
        const GemuMenuItem *it = v->sel >= 0 ? &v->menu->items[v->sel] : NULL;
        int n = M.n_titles;
        if (ev.vk == VK_UP) move_sel(-1);
        else if (ev.vk == VK_DOWN) move_sel(+1);
        else if (ev.vk == VK_RETURN || ev.vk == VK_SPACE) {
            if (!it || !selectable(it)) continue;
            if (it->type == GEMU_MENU_SUBMENU) { open_sub(l); continue; }
            chosen = *it;            /* (a copy: the model's freed after) */
            have = true;
            break;
        } else if (ev.vk == VK_RIGHT) {
            if (it && it->type == GEMU_MENU_SUBMENU && selectable(it)) open_sub(l);
            else open_menu((M.open + 1) % n);
        } else if (ev.vk == VK_LEFT) {
            if (M.depth > 1) M.depth--;
            else open_menu((M.open + n - 1) % n);
        } else if (ev.vk == VK_ESCAPE || ev.vk == VK_BACK) {
            if (M.depth > 1) M.depth--;
            else break;
        } else if (ev.vk == VK_F10) {
            break;
        } else if (ev.ch > 0x20 && ev.ch < 0x7F) {
            jump_to_letter(ev.ch);
        }
    }
    M.depth = 0;
    M.open = -1;
    render();                        /* (the drop-downs gone; the bar stays for a dialog) */
    if (have) gemu_menu_item_activate(&chosen);
    gemu_menu_free(bar);
    gfx_end();
}

/* ── Dialogs (Windows 3.1's, as upstream draws them) ─────────────────────── */

#define TITLE_H (GH + 6)
#define LINE_H  (GH + 2)
#define BTN_W   (10 * GW)
#define BTN_H   (GH + 8)

typedef struct { int x, y, w, h; } Box;

static int dim_depth;

/* A dialog's frame, w x h inside, centred (below the bar): its inside.
 * (gfx_begin() first: the screen's size is known.) */
static Box dialog_open(const char *title, int w, int h) {
    Box b;
    int W = gfx_w(), H = gfx_h();
    if (dim_depth++ == 0) gfx_dim(true);
    if (w > W - 12) w = W - 12;
    if (h > H - 12) h = H - 12;
    b.w = w;
    b.h = h;
    b.x = (W - w) / 2;
    b.y = (H - h) / 2;
    if (b.y < BAR_H + 6 && H - h - 6 >= BAR_H + 6) b.y = BAR_H + 6;
    int x = b.x, y = b.y, fw = 5;
    gfx_fill(x - fw, y - fw, w + 2 * fw, h + 2 * fw, GFX_BLACK);
    gfx_fill(x - fw + 1, y - fw + 1, w + 2 * fw - 2, h + 2 * fw - 2, GFX_GREY);
    gfx_frame(x - 1, y - 1, w + 2, h + 2, GFX_BLACK);
    gfx_fill(x, y, w, h, GFX_WHITE);
    int th = TITLE_H;
    gfx_fill(x, y, w, th, GFX_NAVY);
    gfx_fill(x, y + th, w, 1, GFX_BLACK);
    gfx_fill(x, y, th, th, GFX_GREY);            /* the system menu's box */
    gfx_fill(x + th, y, 1, th, GFX_BLACK);
    int dw = th / 2, dx = x + (th - dw) / 2, dy = y + th / 2 - 1;
    gfx_fill(dx + 1, dy + 1, dw, 3, GFX_DARK);
    gfx_fill(dx, dy, dw, 3, GFX_WHITE);
    gfx_frame(dx, dy, dw, 3, GFX_BLACK);
    char t[81];
    ellipsize(title, t, sizeof t, (w - th - 8) / GW);
    gfx_text(x + th + (w - th - text_w(t)) / 2, y + 3, t, -1, GFX_WHITE, GFX_NAVY);
    return b;
}

static void dialog_close(const Box *b) {
    gfx_restore(b->x - 5, b->y - 5, b->w + 10, b->h + 10);
    if (--dim_depth == 0) gfx_dim(false);
}

static void dotted_frame(int x, int y, int w, int h) {
    for (int i = x; i < x + w; i += 2) {
        gfx_fill(i, y, 1, 1, GFX_BLACK);
        gfx_fill(i, y + h - 1, 1, 1, GFX_BLACK);
    }
    for (int i = y; i < y + h; i += 2) {
        gfx_fill(x, i, 1, 1, GFX_BLACK);
        gfx_fill(x + w - 1, i, 1, 1, GFX_BLACK);
    }
}

/* A Windows 3.1 push button (upstream's button()) */
static void button(int x, int y, int w, int h, const char *label, bool focus) {
    int b = focus ? 2 : 1;
    gfx_fill(x + 1, y, w - 2, b, GFX_BLACK);
    gfx_fill(x + 1, y + h - b, w - 2, b, GFX_BLACK);
    gfx_fill(x, y + 1, b, h - 2, GFX_BLACK);
    gfx_fill(x + w - b, y + 1, b, h - 2, GFX_BLACK);
    int ix = x + b, iy = y + b, iw = w - 2 * b, ih = h - 2 * b;
    gfx_fill(ix, iy, iw, ih, GFX_GREY);
    gfx_fill(ix, iy, iw - 1, 2, GFX_WHITE);
    gfx_fill(ix, iy, 2, ih - 1, GFX_WHITE);
    gfx_fill(ix + 1, iy + ih - 2, iw - 1, 2, GFX_DARK);
    gfx_fill(ix + iw - 2, iy + 1, 2, ih - 1, GFX_DARK);
    int tw = text_w(label), tx = x + (w - tw) / 2, ty = y + (h - GH) / 2;
    gfx_text(tx, ty, label, -1, GFX_BLACK, GFX_GREY);
    if (focus) dotted_frame(tx - 2, ty, tw + 4, GH);
}

/* text's lines, wrapped at width characters */
#define MAX_LINES 16
static int wrap(const char *text, int width, const char **starts, int *lens) {
    int n = 0;
    while (*text && n < MAX_LINES) {
        int len = 0, brk = -1;
        while (text[len] && text[len] != '\n' && len < width) {
            if (text[len] == ' ') brk = len;
            len++;
        }
        if (text[len] && text[len] != '\n' && brk > 0) len = brk;
        starts[n] = text;
        lens[n++] = len;
        text += len;
        if (*text == '\n' || *text == ' ') text++;
    }
    return n;
}

/* A box of text (and a button, if any) */
static Box text_dialog(const char *title, const char *text, const char *button_label) {
    const char *starts[MAX_LINES];
    int lens[MAX_LINES];
    int n = wrap(text, gfx_w() / GW - 10, starts, lens), longest = 0;
    for (int i = 0; i < n; i++)
        if (lens[i] > longest) longest = lens[i];
    int w = longest * GW + 48, h = TITLE_H + 16 + n * LINE_H + (button_label ? 48 : 16);
    if (w < 240) w = 240;
    Box b = dialog_open(title, w, h);
    char line[100];
    for (int i = 0; i < n; i++) {
        snprintf(line, sizeof line, "%.*s", lens[i], starts[i]);
        gfx_text(b.x + 24, b.y + TITLE_H + 16 + i * LINE_H, line, (b.w - 32) / GW, GFX_BLACK, GFX_WHITE);
    }
    if (button_label)
        button(b.x + (b.w - BTN_W) / 2, b.y + b.h - BTN_H - 12, BTN_W, BTN_H, button_label, true);
    return b;
}

void dos_gui_message(const char *title, const char *text, const char *button_label) {
    gfx_begin();
    Box b = text_dialog(title, text, button_label);
    DosKeyEvent ev;
    do next_key(&ev);
    while (ev.vk != VK_RETURN && ev.vk != VK_ESCAPE && ev.vk != VK_SPACE);
    dialog_close(&b);
    gfx_end();
}

void dos_gui_ask_key(const char *title, const char *text, DosKeyEvent *ev) {
    gfx_begin();
    Box b = text_dialog(title, text, NULL);
    do next_key(ev);
    while (!ev->key);
    dialog_close(&b);
    gfx_end();
}

/* ── Lists ───────────────────────────────────────────────────────────────── */

typedef struct {
    const char *title, *prompt, *accept;
    const char *const *items;
    int n, sel, top, rows;
    char status[96];
    Box b, list;
} List;

enum { LIST_NONE, LIST_DRAW, LIST_ACCEPT, LIST_CANCEL };

/* (upstream's draw_file: the prompt, the list, the buttons) */
static void list_open(List *L, int width_chars, bool with_status) {
    int H = gfx_h(), rows = 16;
    int extra = with_status ? LINE_H : 0;
    while (rows > 4 && TITLE_H + LINE_H * (rows + 4) + extra + 40 > H - BAR_H) rows--;
    L->rows = rows;
    int h = TITLE_H + 12 + LINE_H + 6 + rows * LINE_H + 8 + extra + BTN_H + 16;
    L->b = dialog_open(L->title, width_chars * GW + 24, h);
    L->list.x = L->b.x + 12;
    L->list.y = L->b.y + TITLE_H + 12 + LINE_H + 6;
    L->list.w = L->b.w - 24;
    L->list.h = rows * LINE_H;
    char p[100];
    int maxc = L->list.w / GW;
    size_t pl = strlen(L->prompt);
    /* (too long: a path loses its start, anything else its end) */
    snprintf(p, sizeof p, "%s", (int)pl > maxc && strchr(L->prompt, '\\') ?
             L->prompt + pl - (size_t)maxc : L->prompt);
    gfx_text(L->b.x + 12, L->b.y + TITLE_H + 12, p, maxc, GFX_BLACK, GFX_WHITE);
    gfx_frame(L->list.x - 1, L->list.y - 1, L->list.w + 2, L->list.h + 2, GFX_BLACK);
    int by = L->b.y + L->b.h - BTN_H - 12;
    if (L->accept) {
        button(L->b.x + L->b.w - 2 * BTN_W - 28, by, BTN_W, BTN_H, L->accept, true);
        button(L->b.x + L->b.w - BTN_W - 14, by, BTN_W, BTN_H, "Cancel", false);
    } else {
        button(L->b.x + L->b.w - BTN_W - 14, by, BTN_W, BTN_H, "Close", true);
    }
}

static void list_draw(List *L, bool dirs) {
    if (L->sel < L->top) L->top = L->sel;
    if (L->sel >= L->top + L->rows) L->top = L->sel - L->rows + 1;
    if (L->top < 0) L->top = 0;
    int maxc = L->list.w / GW - 1;
    for (int r = 0; r < L->rows; r++) {
        int i = L->top + r, y = L->list.y + r * LINE_H;
        bool hi = i == L->sel && i < L->n;
        gfx_fill(L->list.x, y, L->list.w, LINE_H, hi ? GFX_NAVY : GFX_WHITE);
        if (i >= L->n) continue;
        const char *s = L->items[i];
        size_t k = strlen(s);
        int fg = hi ? GFX_WHITE : dirs && k && s[k - 1] == '\\' ? GFX_DIR : GFX_BLACK;
        gfx_text(L->list.x + 4, y + 1, s, maxc, fg, hi ? GFX_NAVY : GFX_WHITE);
    }
    if (L->n == 0) gfx_text(L->list.x + 4, L->list.y + 1, "(none)", -1, GFX_DIS, GFX_WHITE);
    if (L->status[0]) {
        int sy = L->list.y + L->list.h + 6;
        gfx_fill(L->b.x + 12, sy, L->list.w, GH, GFX_WHITE);
        gfx_text(L->b.x + 12, sy, L->status, L->list.w / GW, GFX_BLACK, GFX_WHITE);
    }
}

/* The list's own keys; key() first, for a dialog's own (NULL: none) */
static int list_run(List *L, bool dirs, int (*key)(void *ud, List *L, const DosKeyEvent *ev), void *ud) {
    for (;;) {
        list_draw(L, dirs);
        DosKeyEvent ev;
        next_key(&ev);
        int r = key ? key(ud, L, &ev) : LIST_NONE;
        if (r == LIST_ACCEPT || r == LIST_CANCEL) return r;
        if (r == LIST_DRAW) continue;
        int n = L->n;
        switch (ev.vk) {
        case VK_UP:     if (L->sel > 0) L->sel--; break;
        case VK_DOWN:   if (L->sel < n - 1) L->sel++; break;
        case VK_PRIOR:  L->sel = L->sel > L->rows ? L->sel - L->rows : 0; break;
        case VK_NEXT:   L->sel = L->sel + L->rows < n ? L->sel + L->rows : n - 1; break;
        case VK_HOME:   L->sel = 0; break;
        case VK_END:    L->sel = n - 1; break;
        case VK_ESCAPE: return LIST_CANCEL;
        case VK_RETURN: if (n) return LIST_ACCEPT; break;
        default:
            if (ev.ch > 0x20 && ev.ch < 0x7F && n)
                for (int k = 1; k <= n; k++) {
                    int i = (L->sel + k) % n;
                    char a = L->items[i][0], b = (char)ev.ch;
                    if (a >= 'a' && a <= 'z') a = (char)(a - 32);
                    if (b >= 'a' && b <= 'z') b = (char)(b - 32);
                    if (a == b) { L->sel = i; break; }
                }
        }
        if (L->sel < 0) L->sel = 0;
    }
}

static int choose_list(const char *title, const char *prompt, const char *accept,
                       const char *const *items, int n, int sel, bool dirs) {
    List L;
    memset(&L, 0, sizeof L);
    L.title = title;
    L.prompt = prompt && *prompt ? prompt : "";
    L.accept = accept && *accept ? accept : "OK";
    L.items = items;
    L.n = n;
    L.sel = sel >= 0 && sel < n ? sel : 0;
    gfx_begin();
    list_open(&L, 64, false);
    int r = list_run(&L, dirs, NULL, NULL);
    dialog_close(&L.b);
    gfx_end();
    return r == LIST_ACCEPT ? L.sel : -1;
}

int dos_gui_choose(const char *title, const char *prompt, const char *accept,
                   const char *const *items, int n, int sel) {
    return choose_list(title, prompt, accept, items, n, sel, false);
}

static int choose_file_list(const char *title, const char *prompt, const char *const *items,
                            int n, int sel) {
    return choose_list(title, prompt, "Open", items, n, sel, true);
}

bool dos_gui_input_line(const char *title, const char *prompt, char *buf, size_t len) {
    gfx_begin();
    int h = TITLE_H + 12 + LINE_H + 6 + LINE_H + 4 + 16 + BTN_H + 12;
    Box b = dialog_open(title, 60 * GW, h);
    gfx_text(b.x + 12, b.y + TITLE_H + 12, prompt, (b.w - 24) / GW, GFX_BLACK, GFX_WHITE);
    int fx = b.x + 12, fy = b.y + TITLE_H + 12 + LINE_H + 6, fw = b.w - 24;
    gfx_frame(fx - 1, fy - 1, fw + 2, LINE_H + 2, GFX_BLACK);
    int by = b.y + b.h - BTN_H - 12;
    button(b.x + b.w - 2 * BTN_W - 28, by, BTN_W, BTN_H, "OK", true);
    button(b.x + b.w - BTN_W - 14, by, BTN_W, BTN_H, "Cancel", false);
    size_t n = strlen(buf);
    int maxc = fw / GW - 2;
    bool ok = false;
    for (;;) {
        int from = (int)n > maxc ? (int)n - maxc : 0;
        char shown[100];
        snprintf(shown, sizeof shown, "%s_", buf + from);
        gfx_fill(fx, fy, fw, LINE_H, GFX_WHITE);
        gfx_text(fx + 4, fy + 1, shown, -1, GFX_BLACK, GFX_WHITE);
        DosKeyEvent ev;
        next_key(&ev);
        if (ev.vk == VK_RETURN) { ok = true; break; }
        if (ev.vk == VK_ESCAPE) break;
        if (ev.ch == 8) { if (n) buf[--n] = 0; }
        else if (ev.ch >= 0x20 && ev.ch < 0x7F && n + 1 < len) { buf[n++] = (char)ev.ch; buf[n] = 0; }
    }
    dialog_close(&b);
    gfx_end();
    return ok;
}

bool dos_gui_choose_file(const char *title, char *path, size_t len) {
    static const GemuChooserUi ui = { choose_file_list, dos_gui_input_line };
    gfx_begin();
    bool ok = gemu_choose_file_with(&ui, title, path, len);
    gfx_end();
    return ok;
}

/* ── Input > (device): its keys ──────────────────────────────────────────── */

typedef struct {
    const GemuInputSet *set;
    int first, count;
    char (*text)[64];
    const char **items;
} Bindings;

static void bindings_text(Bindings *B) {
    for (int i = 0; i < B->count; i++) {
        char key[40];
        gemu_input_key(B->set, B->first + i, key, sizeof key);
        snprintf(B->text[i], sizeof B->text[i], "%-22.22s %s", B->set->actions[B->first + i].name,
                 key[0] ? key : "(none)");
        B->items[i] = B->text[i];
    }
}

static int bindings_key(void *ud, List *L, const DosKeyEvent *ev) {
    Bindings *B = ud;
    int i = B->first + L->sel;
    const char *bind = NULL;
    if (ev->vk == VK_ESCAPE || ev->vk == VK_TAB) return LIST_CANCEL;
    if (ev->vk == VK_DELETE) {
        bind = "";
    } else if (ev->ch == 'd' || ev->ch == 'D') {
        const char *k = B->set->actions[i].default_key;
        bind = k ? k : "";
    } else if (ev->vk == VK_RETURN) {
        /* the next key, whatever it is (Esc too: any key can be bound) */
        snprintf(L->status, sizeof L->status, "Press the key for %s...", B->set->actions[i].name);
        list_draw(L, false);
        DosKeyEvent k;
        do next_key(&k);
        while (!k.key);
        bind = gemu_key_name(k.key);
    } else {
        return LIST_NONE;
    }
    if (gemu_input_set_key(B->set, i, bind))
        snprintf(L->status, sizeof L->status, "%s: %s", B->set->actions[i].name, bind[0] ? bind : "(none)");
    else
        snprintf(L->status, sizeof L->status, "GEMU.INI could not be written.");
    bindings_text(B);
    return LIST_DRAW;
}

void dos_input_dialog(const GemuInputSet *set, int page) {
    Bindings B;
    char label[64];
    memset(&B, 0, sizeof B);
    B.set = set;
    gemu_input_page_range(set, page, &B.first, &B.count);
    if (B.count <= 0) return;
    B.text = malloc((size_t)B.count * sizeof *B.text);
    B.items = malloc((size_t)B.count * sizeof *B.items);
    if (!B.text || !B.items) { free(B.text); free(B.items); return; }
    bindings_text(&B);
    gemu_input_page_label(set, page, label, sizeof label);
    List L;
    memset(&L, 0, sizeof L);
    L.title = label;
    L.prompt = "Enter: set a key   Del: clear   D: default";
    L.items = (const char *const *)B.items;
    L.n = B.count;
    snprintf(L.status, sizeof L.status, " ");
    gfx_begin();
    list_open(&L, 56, true);
    list_run(&L, false, bindings_key, &B);
    dialog_close(&L.b);
    gfx_end();
    free(B.text);
    free(B.items);
}
