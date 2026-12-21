/*
 * gemu_menubar_win16.c - the window menu model (gemu/menu.h) as a native
 * menu bar.  See gemu_menubar_win16.h; GEMU's gemu_menubar_win32.c.
 */
#include "gemu_menubar_win16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CMD_FIRST  0x1000          /* menu command ids start here */

/* Windows 2 has neither AppendMenu nor DeleteMenu nor CreatePopupMenu: its
 * ChangeMenu does what the first two do (and goes on in 3.x for them), and
 * a drop-down is any menu. */
#ifdef GEMU_WIN2
#define AppendMenu(m, flags, id, text) ChangeMenu(m, 0, text, id, (flags) | MF_APPEND)
#define DeleteMenu(m, pos, flags)      ChangeMenu(m, pos, NULL, 0, (flags) | MF_DELETE)
#define CreatePopupMenu()              CreateMenu()
#endif
#define MAX_TOPS   16

/* Copied out of the model so the model can be freed right after building. */
typedef struct {
    void (*activate)(void *ud, int arg);
    void  *ud;
    int    arg;
} ItemCb;

struct GemuMenubarWin16 {
    HWND       hwnd;
    GemuMenu *(*build)(void *ud);
    void      *ud;
    HMENU      bar;
    HMENU      tops[MAX_TOPS];     /* the drop-down of each top-level title */
    int        top_index[MAX_TOPS];    /* ...and its place in the model */
    int        n_tops;
    ItemCb    *cmds;               /* command id - CMD_FIRST -> its item */
    int        n_cmds, cap_cmds;
};

static UINT add_cmd(GemuMenubarWin16 *mb, const GemuMenuItem *it) {
    if (mb->n_cmds == mb->cap_cmds) {
        int cap = mb->cap_cmds ? mb->cap_cmds * 2 : 64;
        ItemCb *c = realloc(mb->cmds, (size_t)cap * sizeof(*c));
        if (!c) return 0;
        mb->cmds = c;
        mb->cap_cmds = cap;
    }
    ItemCb *cb = &mb->cmds[mb->n_cmds];
    cb->activate = it->activate;
    cb->ud = it->ud;
    cb->arg = it->arg;
    return CMD_FIRST + (UINT)mb->n_cmds++;
}

/* Windows 1.0x's menus have no mnemonics: an '&' is shown as it is. */
#ifdef GEMU_WIN2
#define MNEMONICS (LOBYTE(LOWORD(GetVersion())) >= 2)
#else
#define MNEMONICS true
#endif

/* "label<TAB>shortcut", with '&' doubled so Windows shows it rather than
 * taking it for a mnemonic. */
static void item_text(const GemuMenuItem *it, char *out, size_t n) {
    size_t o = 0;
    bool mnemonics = MNEMONICS;
    for (const char *p = it->label; *p && o + 2 < n; p++) {
        if (*p == '&' && mnemonics) out[o++] = '&';
        out[o++] = *p;
    }
    out[o] = 0;
    if (it->shortcut[0])
        snprintf(out + o, n - o, "\t%s", it->shortcut);
}

static void populate(GemuMenubarWin16 *mb, HMENU menu, const GemuMenu *m) {
    for (int i = 0; i < m->n; i++) {
        const GemuMenuItem *it = &m->items[i];
        char text[160];
        if (it->type == GEMU_MENU_SEPARATOR) {
            AppendMenu(menu, MF_SEPARATOR, 0, NULL);
            continue;
        }
        item_text(it, text, sizeof(text));
        if (it->type == GEMU_MENU_SUBMENU) {
            HMENU sub = CreatePopupMenu();
            if (it->submenu) populate(mb, sub, it->submenu);
            AppendMenu(menu, MF_POPUP | MF_STRING, (UINT)sub, text);
            continue;
        }
        /* (radio bullets came with Windows 95: a checkmark for those too) */
        bool mark = (it->type == GEMU_MENU_CHECK || it->type == GEMU_MENU_RADIO) &&
                    gemu_menu_item_checked(it);
        AppendMenu(menu, MF_STRING | (gemu_menu_item_enabled(it) ? MF_ENABLED : MF_GRAYED) |
                         (mark ? MF_CHECKED : MF_UNCHECKED),
                   it->activate ? add_cmd(mb, it) : 0, text);
    }
}

static void clear(HMENU menu) {
    /* DeleteMenu also destroys the submenus of the items it removes. */
#ifdef GEMU_WIN2
    /* (Windows 1.0x hasn't got GetMenuItemCount: the first item, until
     * there's none to delete) */
    for (int i = 0; i < 256 && DeleteMenu(menu, 0, MF_BYPOSITION); i++)
        ;
#else
    while (GetMenuItemCount(menu) > 0)
        DeleteMenu(menu, 0, MF_BYPOSITION);
#endif
}

GemuMenubarWin16 *gemu_menubar_win16_new(HWND hwnd, GemuMenu *(*build)(void *ud), void *ud) {
    GemuMenubarWin16 *mb = calloc(1, sizeof(*mb));
    if (!mb) return NULL;
    mb->hwnd = hwnd;
    mb->build = build;
    mb->ud = ud;
    GemuMenu *model = build(ud);
    if (!model) { free(mb); return NULL; }
    mb->bar = CreateMenu();
    for (int i = 0; i < model->n && mb->n_tops < MAX_TOPS; i++) {
        const GemuMenuItem *it = &model->items[i];
        char text[160];
        if (it->type != GEMU_MENU_SUBMENU) continue;
        HMENU popup = CreatePopupMenu();
        populate(mb, popup, it->submenu);
        /* an Alt+letter for the title, as Windows programs have */
        if (MNEMONICS) {
            text[0] = '&';
            item_text(it, text + 1, sizeof(text) - 1);
        } else {
            item_text(it, text, sizeof(text));
        }
        AppendMenu(mb->bar, MF_POPUP | MF_STRING, (UINT)popup, text);
        mb->tops[mb->n_tops] = popup;
        mb->top_index[mb->n_tops] = i;
        mb->n_tops++;
    }
    gemu_menu_free(model);
    SetMenu(mb->hwnd, mb->bar);
    DrawMenuBar(mb->hwnd);
    return mb;
}

void gemu_menubar_win16_free(GemuMenubarWin16 *mb) {
    if (!mb) return;
    if (mb->bar) {
        if (IsWindow(mb->hwnd)) SetMenu(mb->hwnd, 0);
        DestroyMenu(mb->bar);
    }
    free(mb->cmds);
    free(mb);
}

bool gemu_menubar_win16_init_popup(GemuMenubarWin16 *mb, HMENU popup) {
    if (!mb) return false;
    int top = -1;
    for (int i = 0; i < mb->n_tops; i++)
        if (mb->tops[i] == popup) { top = i; break; }
    if (top < 0) return false;     /* a submenu: filled with its drop-down */
    GemuMenu *model = mb->build(mb->ud);
    if (!model) return true;
    /* Only one drop-down is open at a time, and each is refilled as it
     * opens, so the command table only needs this one's items. */
    mb->n_cmds = 0;
    clear(popup);
    int i = mb->top_index[top];
    if (i < model->n && model->items[i].submenu)
        populate(mb, popup, model->items[i].submenu);
    gemu_menu_free(model);
    return true;
}

bool gemu_menubar_win16_command(GemuMenubarWin16 *mb, UINT id) {
    if (!mb || id < CMD_FIRST || id >= CMD_FIRST + (UINT)mb->n_cmds) return false;
    ItemCb cb = mb->cmds[id - CMD_FIRST];
    if (cb.activate) cb.activate(cb.ud, cb.arg);
    return true;
}
