#pragma once
/*
 * dos_menu.c - the window's menu bar (gemu/menu.h's model) and the Input
 * menu's key dialog, on a text screen: the DOS programs' gemu_menubar_win16.c
 * and input_dialog_win16.c.
 */
#include "gemu_display_priv.h"

/* The menu bar, until a command is picked (and done) or Esc. */
void dos_menu_run(GemuDisplay *d);
/* Input > (device): its buttons' keys - Enter and a key to set one, Delete
 * to clear it, D its default. */
void dos_input_dialog(const GemuInputSet *set, int page);
