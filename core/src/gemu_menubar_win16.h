#pragma once
/*
 * The window's menu bar: the menu model (gemu/menu.h) as a native Windows
 * menu bar.  GEMU's gemu_menubar_win32.h.
 *
 * Each drop-down is filled from a fresh model just before it opens
 * (WM_INITMENUPOPUP), so checkmarks and greyed items are current.
 *
 * The window forwards two messages:
 *   WM_INITMENUPOPUP -> gemu_menubar_win16_init_popup(mb, (HMENU)wParam)
 *   WM_COMMAND       -> gemu_menubar_win16_command(mb, wParam)
 */
#include "gemu/menu.h"
#include "gemu/video_win16.h"
#include <stdbool.h>

typedef struct GemuMenubarWin16 GemuMenubarWin16;

/* Build the bar from build(ud) and attach it to hwnd (SetMenu). */
GemuMenubarWin16 *gemu_menubar_win16_new(HWND hwnd, GemuMenu *(*build)(void *ud), void *ud);
/* Detach it from the window and free it. */
void gemu_menubar_win16_free(GemuMenubarWin16 *mb);
/* A drop-down is about to open: refill it if it's one of the bar's. */
bool gemu_menubar_win16_init_popup(GemuMenubarWin16 *mb, HMENU popup);
/* A menu command: run its item.  True if the id was one of the bar's. */
bool gemu_menubar_win16_command(GemuMenubarWin16 *mb, UINT id);
