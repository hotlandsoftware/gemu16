#pragma once
#include "gemu/video_win16.h"
#include <stdbool.h>
#include <stddef.h>

/* Pick one of n items: the accept button ("Add"), Enter or a double-click
 * takes the selected one; -1 for Cancel and Esc.  Modal over owner. */
int gemu_list_dialog_win16(HWND owner, const char *title, const char *prompt,
                           const char *accept, const char *const *items, int n, int sel);

/* A line to type, buf's text at first (owner may be NULL); false: Cancel */
bool gemu_line_dialog_win16(HWND owner, const char *title, const char *prompt,
                            char *buf, size_t len);

/* MessageBox, for text of more than one line too.  Windows 1.0x's shows one
 * line only (a '\n' as a block): there (the Windows 2 build) a window of its
 * own, its text wrapped, with OK, or Yes and No for MB_YESNO. */
#ifdef GEMU_WIN2
int gemu_win16_message_box(HWND owner, const char *text, const char *title, UINT flags);
#else
#define gemu_win16_message_box(owner, text, title, flags) MessageBox(owner, text, title, flags)
#endif
