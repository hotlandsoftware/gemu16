#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "gemu/display.h"   /* for GemuDisplayType */
#include "gemu/serial.h"    /* for GemuSerial */

/*
 * The DEC VT100 terminal, a window of its own: GEMU's vt100.c with its
 * native Windows window, for Windows 3.1.  80x24 cells of 12x24 pixels,
 * green on black; the text is Courier New (GEMU's own font, Hack VT100,
 * can't be loaded from memory here), the special graphics set drawn.
 */
typedef struct Vt100State Vt100State;

/* role: NULL when the terminal is the machine's main window (titled like
 * any machine window), otherwise a description such as "VT100 Terminal"
 * for gemu_window_title(). */
Vt100State *vt100_create(GemuDisplayType dtype, const char *role);
void        vt100_destroy(Vt100State *t);

/* Fill *out with callbacks wired to this terminal instance. */
void        vt100_as_serial(Vt100State *t, GemuSerial *out);
