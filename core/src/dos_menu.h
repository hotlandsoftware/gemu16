#pragma once
/*
 * dos_menu.c - the window's menu bar (gemu/menu.h's model) and its dialogs,
 * over the picture (dos_gfx.c): the DOS programs' gemu_menubar_win16.c and
 * input_dialog_win16.c, drawn as upstream GEMU's SDL window's.
 */
#include "gemu_display_priv.h"
#include "gemu/dos.h"
#include "gemu/menu.h"

/* The menu bar, until a command is picked (and done), Esc, the menu's key
 * again or Ctrl+Alt+M; extend adds the DOS screen's own items to the model. */
void dos_menu_run(GemuDisplay *d, GemuKey menu_key,
                  void (*extend)(void *ud, GemuMenu *bar), void *ud);

/* Dialogs over the picture */
void dos_gui_message(const char *title, const char *text, const char *button);
int  dos_gui_choose(const char *title, const char *prompt, const char *accept,
                    const char *const *items, int n, int sel);   /* -1: cancelled */
bool dos_gui_input_line(const char *title, const char *prompt, char *buf, size_t len);
bool dos_gui_choose_file(const char *title, char *path, size_t len);
/* The next key pressed (one GEMU has a name for) */
void dos_gui_ask_key(const char *title, const char *text, DosKeyEvent *ev);
/* Input > (device): its buttons' keys - Enter and a key to set one, Delete
 * to clear it, D its default. */
void dos_input_dialog(const GemuInputSet *set, int page);
