#pragma once
/* The NES front end (nes_frontend.c): what the console's API (nes.h) leaves
 * to it.  (GEMU's nes_frontend.h.  GEMU16: no netplay; save states are
 * files.) */
#include "nes.h"
#include "gemu/gemu_display.h"
#include <stddef.h>
#include <stdint.h>

void nes_ui_save_persistent(NesState *s);   /* battery or FDS save file, if any */
void nes_ui_game_name(const char *path, char *out, size_t len);   /* "dir/Game.nes" -> "Game" */
bool nes_ui_load_file(NesState *s, const char *path);
