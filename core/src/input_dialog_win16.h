#pragma once
#include "gemu_display_priv.h"
#include "gemu/video_win16.h"

/* The binding dialog for one page of the Input menu: modal over owner,
 * every change written to GEMU.INI at once.  False if it can't be opened. */
bool gemu_input_dialog_win16(HWND owner, const GemuInputSet *set, int page);
