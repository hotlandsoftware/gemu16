#pragma once
#include "gemu/video_win16.h"

/* Pick one of n items: the accept button ("Add"), Enter or a double-click
 * takes the selected one; -1 for Cancel and Esc.  Modal over owner. */
int gemu_list_dialog_win16(HWND owner, const char *title, const char *prompt,
                           const char *accept, const char *const *items, int n, int sel);
