#pragma once
#include <stdbool.h>

/*
 * stdout, stderr and the log, for a program without a console.
 *
 * gemu_out() is what GEMU prints on stdout (help, listings), gemu_err() what
 * it prints on stderr (why it can't start).  Both are kept until
 * gemu_console_show(), as GEMU ends: the errors in a message box, else the
 * output in a window of its own.
 *
 * gemu_log() is GEMU's running commentary ("loaded 246 bytes..."): it goes to
 * the file given with -D, as everything else does too, and nowhere without
 * one.
 */
void gemu_out(const char *fmt, ...);
void gemu_err(const char *fmt, ...);
void gemu_log(const char *fmt, ...);

bool gemu_log_open(const char *path);    /* -D FILE */

/* While a monitor command runs, what's printed is its output too (GEMU's
 * stdout and stderr are the monitor's terminal): fn gets each piece, err
 * for gemu_err()'s, which then isn't kept for gemu_console_show().  NULL
 * ends it. */
void gemu_console_tap(void (*fn)(const char *s, bool err, void *ud), void *ud);

/* ── The terminal ────────────────────────────────────────────────────────────
 * A machine with no window of its own (-M mos) runs in a console window, as
 * GEMU runs in its terminal: what it writes shows as it comes, and what's
 * typed is echoed and given to it a line at a time after Enter, as a
 * terminal in cooked mode gives stdin.  Closing the window or Ctrl+C is the
 * interrupt; Ctrl+Alt+2 opens the monitor (mon). */
struct GemuMonitor;
bool gemu_terminal_open(const char *title, struct GemuMonitor *mon);
void gemu_terminal_close(void);
void gemu_terminal_write(const unsigned char *p, unsigned n);
int  gemu_terminal_read(void);          /* the next byte typed, -1: none yet */
/* The window brought up to date (what was written since); false once it's
 * been closed or interrupted. */
bool gemu_terminal_poll(void);

/* A question to answer Yes or No, in a box of its own (GEMU's SDL message
 * box): true for Yes. */
bool gemu_ask_yes_no(const char *title, const char *text);

/* Shows what's been printed, and waits for the user to close it. */
void gemu_console_show(void);
/* gemu_console_show(), then exit(). */
void gemu_exit(int code);
