/* The menu bar and the key dialog on a text screen: see dos_menu.h. */
#include "dos_menu.h"
#include "dos_text.h"
#include "gemu/menu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ATTR_BAR      0x70        /* the bar: black on grey */
#define ATTR_BAR_SEL  0x07        /* its title open */
#define ATTR_ITEM     0x70
#define ATTR_GRAY     0x78        /* an item that can't be picked now */
#define ATTR_ITEM_SEL 0x0F
#define MAX_TOPS      16

typedef struct {
    void (*activate)(void *ud, int arg);
    void  *ud;
    int    arg;
} Chosen;

enum { DROP_ESC, DROP_CHOSEN, DROP_LEFT, DROP_RIGHT };

static bool pickable(const GemuMenuItem *it) {
    return it->type != GEMU_MENU_SEPARATOR && gemu_menu_item_enabled(it) &&
           (it->type == GEMU_MENU_SUBMENU ? it->submenu && it->submenu->n > 0 : it->activate != NULL);
}

/* A drop-down at x, y: until an item's picked, Esc, or Left / Right */
static int drop(const GemuMenu *m, int x, int y, Chosen *out) {
    int w = 12;
    for (int i = 0; i < m->n; i++) {
        const GemuMenuItem *it = &m->items[i];
        int k = (int)strlen(it->label) + (it->shortcut[0] ? (int)strlen(it->shortcut) + 3 : 0) +
                (it->type == GEMU_MENU_SUBMENU ? 2 : 0);
        if (k > w) w = k;
    }
    w += 6;
    if (w > DOS_COLS) w = DOS_COLS;
    if (x + w > DOS_COLS) x = DOS_COLS - w;
    int h = m->n + 2;
    if (y + h > DOS_ROWS) y = DOS_ROWS - h;
    if (y < 0) y = 0;
    int sel = 0;
    while (sel < m->n && !pickable(&m->items[sel])) sel++;
    for (;;) {
        dos_text_box(x, y, w, h, NULL, ATTR_ITEM);
        for (int i = 0; i < m->n && i + 2 < DOS_ROWS; i++) {
            const GemuMenuItem *it = &m->items[i];
            int row = y + 1 + i;
            if (it->type == GEMU_MENU_SEPARATOR) {
                dos_text_fill(x + 1, row, w - 2, 1, (char)0xC4, ATTR_ITEM);
                dos_text_fill(x, row, 1, 1, (char)0xC7, ATTR_ITEM);
                dos_text_fill(x + w - 1, row, 1, 1, (char)0xB6, ATTR_ITEM);
                continue;
            }
            uint8_t a = i == sel ? ATTR_ITEM_SEL : pickable(it) ? ATTR_ITEM : ATTR_GRAY;
            dos_text_fill(x + 1, row, w - 2, 1, ' ', a);
            if ((it->type == GEMU_MENU_CHECK || it->type == GEMU_MENU_RADIO) &&
                gemu_menu_item_checked(it))
                dos_text_fill(x + 2, row, 1, 1, it->type == GEMU_MENU_RADIO ? (char)0x07 : (char)0xFB, a);
            dos_text_put(x + 4, row, it->label, w - 6, a);
            if (it->type == GEMU_MENU_SUBMENU)
                dos_text_fill(x + w - 3, row, 1, 1, (char)0x10, a);
            else if (it->shortcut[0])
                dos_text_put(x + w - 2 - (int)strlen(it->shortcut), row, it->shortcut, -1, a);
        }
        DosKeyEvent ev;
        dos_text_key(&ev);
        int n = m->n;
        switch (ev.vk) {
        case VK_ESCAPE: return DROP_ESC;
        case VK_LEFT:   return DROP_LEFT;
        case VK_F10:    return DROP_ESC;
        case VK_UP:
            for (int k = 1; k <= n; k++)
                if (pickable(&m->items[(sel - k + n) % n])) { sel = (sel - k + n) % n; break; }
            break;
        case VK_DOWN:
            for (int k = 1; k <= n; k++)
                if (pickable(&m->items[(sel + k) % n])) { sel = (sel + k) % n; break; }
            break;
        case VK_RIGHT:
            if (sel < n && m->items[sel].type == GEMU_MENU_SUBMENU && pickable(&m->items[sel])) {
                int r = drop(m->items[sel].submenu, x + w - 2, y + 1 + sel, out);
                if (r == DROP_CHOSEN || r == DROP_RIGHT) return r;
                break;
            }
            return DROP_RIGHT;
        case VK_RETURN: case VK_SPACE:
            if (sel < n && pickable(&m->items[sel])) {
                const GemuMenuItem *it = &m->items[sel];
                if (it->type == GEMU_MENU_SUBMENU) {
                    int r = drop(it->submenu, x + w - 2, y + 1 + sel, out);
                    if (r == DROP_CHOSEN) return r;
                    break;
                }
                out->activate = it->activate;
                out->ud = it->ud;
                out->arg = it->arg;
                return DROP_CHOSEN;
            }
            break;
        default:
            /* a letter: the next item starting with it */
            if (ev.ch > 0x20 && ev.ch < 0x7F && n)
                for (int k = 1; k <= n; k++) {
                    int i = (sel + k) % n;
                    char a = m->items[i].label[0], b = (char)ev.ch;
                    if (a >= 'a' && a <= 'z') a = (char)(a - 32);
                    if (b >= 'a' && b <= 'z') b = (char)(b - 32);
                    if (a == b && pickable(&m->items[i])) { sel = i; break; }
                }
        }
    }
}

void dos_menu_run(GemuDisplay *d) {
    GemuMenu *model = gemu_display_build_menubar(d);
    if (!model) return;
    int tops[MAX_TOPS], xs[MAX_TOPS], n = 0;
    for (int i = 0, x = 1; i < model->n && n < MAX_TOPS; i++)
        if (model->items[i].type == GEMU_MENU_SUBMENU && model->items[i].submenu) {
            tops[n] = i;
            xs[n++] = x;
            x += (int)strlen(model->items[i].label) + 2;
        }
    if (!n) { gemu_menu_free(model); return; }

    Chosen chosen;
    memset(&chosen, 0, sizeof chosen);
    char title[128];
    gemu_window_title(title, sizeof title, NULL, d->paused);
    dos_text_begin();
    dos_text_clear(DOS_ATTR_SCREEN);
    dos_text_put((DOS_COLS - (int)strlen(title)) / 2, DOS_ROWS / 2, title, -1, DOS_ATTR_SCREEN);
    dos_text_put(1, DOS_ROWS - 1, "Arrows: choose   Enter: pick   Esc: back to the machine", -1, 0x08);
    int sel = 0, r;
    do {
        dos_text_fill(0, 0, DOS_COLS, 1, ' ', ATTR_BAR);
        for (int i = 0; i < n; i++)
            dos_text_put(xs[i], 0, model->items[tops[i]].label, -1, i == sel ? ATTR_BAR_SEL : ATTR_BAR);
        dos_text_fill(0, 1, DOS_COLS, DOS_ROWS - 3, ' ', DOS_ATTR_SCREEN);
        dos_text_put((DOS_COLS - (int)strlen(title)) / 2, DOS_ROWS / 2, title, -1, DOS_ATTR_SCREEN);
        r = drop(model->items[tops[sel]].submenu, xs[sel] - 1, 1, &chosen);
        if (r == DROP_LEFT) sel = (sel + n - 1) % n;
        if (r == DROP_RIGHT) sel = (sel + 1) % n;
    } while (r == DROP_LEFT || r == DROP_RIGHT);
    gemu_menu_free(model);
    dos_text_end();
    if (r == DROP_CHOSEN && chosen.activate) chosen.activate(chosen.ud, chosen.arg);
}

/* ── Input > (device) ────────────────────────────────────────────────────── */

void dos_input_dialog(const GemuInputSet *set, int page) {
    int first, count;
    gemu_input_page_range(set, page, &first, &count);
    if (count <= 0) return;
    char label[64], status[128];
    gemu_input_page_label(set, page, label, sizeof label);
    snprintf(status, sizeof status, "Enter: set a key   Del: clear   D: default   Esc: done");
    int rows = count < 16 ? count : 16;
    int w = 60, h = rows + 4;           /* (the status line is 55) */
    int x = (DOS_COLS - w) / 2, y = (DOS_ROWS - h) / 2;
    int sel = 0, top = 0;
    dos_text_begin();
    for (;;) {
        dos_text_box(x, y, w, h, label, DOS_ATTR_BOX);
        if (sel < top) top = sel;
        if (sel >= top + rows) top = sel - rows + 1;
        for (int r = 0; r < rows; r++) {
            int i = top + r;
            uint8_t a = i == sel ? DOS_ATTR_SEL : DOS_ATTR_BOX;
            dos_text_fill(x + 2, y + 1 + r, w - 4, 1, ' ', a);
            if (i >= count) continue;
            char key[64];
            gemu_input_key(set, first + i, key, sizeof key);
            dos_text_put(x + 3, y + 1 + r, set->actions[first + i].name, 20, a);
            dos_text_put(x + 24, y + 1 + r, key[0] ? key : "(none)", w - 27, a);
        }
        dos_text_fill(x + 1, y + h - 2, w - 2, 1, ' ', DOS_ATTR_BOX);
        dos_text_put(x + 2, y + h - 2, status, w - 4, DOS_ATTR_BOX);
        DosKeyEvent ev;
        dos_text_key(&ev);
        const char *bind = NULL;
        if (ev.vk == VK_ESCAPE) break;
        if (ev.vk == VK_UP && sel > 0) sel--;
        else if (ev.vk == VK_DOWN && sel < count - 1) sel++;
        else if (ev.vk == VK_HOME) sel = 0;
        else if (ev.vk == VK_END) sel = count - 1;
        else if (ev.vk == VK_DELETE) bind = "";
        else if (ev.ch == 'd' || ev.ch == 'D') {
            const char *k = set->actions[first + sel].default_key;
            bind = k ? k : "";
        } else if (ev.vk == VK_RETURN) {
            /* the next key, whatever it is (Esc too: any key can be bound) */
            snprintf(status, sizeof status, "Press the key for %s...", set->actions[first + sel].name);
            dos_text_fill(x + 1, y + h - 2, w - 2, 1, ' ', DOS_ATTR_BOX);
            dos_text_put(x + 2, y + h - 2, status, w - 4, DOS_ATTR_TITLE);
            do dos_text_key(&ev); while (!ev.key);
            bind = gemu_key_name(ev.key);
        }
        if (bind) {
            if (gemu_input_set_key(set, first + sel, bind))
                snprintf(status, sizeof status, "%s: %s", set->actions[first + sel].name,
                         bind[0] ? bind : "(none)");
            else
                snprintf(status, sizeof status, "GEMU.INI could not be written.");
        }
    }
    dos_text_end();
}
