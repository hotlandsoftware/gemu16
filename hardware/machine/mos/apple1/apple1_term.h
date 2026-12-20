#pragma once
/*
 * The Apple I's terminal (its video section): 24 rows of 40 characters
 * from the Signetics 2513 character ROM (or a built-in look-alike), the
 * cursor, and the keys typed waiting for the PIA.  Shown in the GEMU
 * window.  The machine (machine_apple1.c) feeds it the characters PB0-6
 * carries and takes the keys from it.
 *
 * GEMU's, but for 16 bits: its picture is the core screen's bitmap (the
 * machine's core_screen), colour indices; there's no curses.
 */
#include "mos6502cfg.h"
#include "gemu/gemu_display.h"
#include "gemu/monitor.h"
#include <stdbool.h>
#include <stdint.h>

#define A1_COLS        40
#define A1_ROWS        24
#define A1_CELL_W      7
#define A1_CELL_H      8
#define A1_FB_W        (A1_COLS * A1_CELL_W)
#define A1_FB_H        (A1_ROWS * A1_CELL_H)
#define A1_CHARGEN_SIZE 512u

struct GemuScreen;

/* The terminal (the Apple I's video section): 24 rows of 40 characters,
 * the cursor, the keys typed and the character ROM; shown in the GEMU
 * window (gd).  Its picture is the core screen's bitmap (core_screen). */
struct Apple1Display {
    GemuDisplay  *gd;
    struct GemuScreen *core_screen;       /* the core screen (the machine's) */
    bool          shown;                  /* gd has been given a picture */
    uint8_t       screen[A1_ROWS][A1_COLS];
    int           row;
    int           col;
    bool          dirty;
    bool          cursor_phase;
    bool          quit;
    uint8_t       kbuf[64];
    int           khead;
    int           ktail;
    uint8_t       chargen[A1_CHARGEN_SIZE];
    bool          have_chargen;
    MosCharGenType cg;
};

typedef struct Apple1Display Apple1Display;

/* The palette of the terminal's colour indices: 0 black, 1 white. */
extern const uint32_t apple1_pal[2];

Apple1Display *apple1_display_create(const MosConfig *cfg, GemuMonitor *monitor);
void    apple1_display_destroy(Apple1Display *d);
/* Blank, the cursor home, no keys waiting. */
void    apple1_display_clear(Apple1Display *d);
/* A character to the screen: CR moves to the next line, scrolling. */
void    apple1_display_putc(Apple1Display *d, uint8_t ch);

/* The keys typed, in order (64 waiting at most). */
void    apple1_display_kpush(Apple1Display *d, uint8_t ch);
bool    apple1_display_key_available(Apple1Display *d);
uint8_t apple1_display_read_key(Apple1Display *d);

/* The window's events: typed characters queued, close noted (d->quit), and
 * the menu's Reset (reset(ud), before the keys typed with it). */
void    apple1_display_poll(Apple1Display *d, void (*reset)(void *ud), void *ud);
/* To the window, when the text or the cursor's blink changed. */
void    apple1_display_render(Apple1Display *d, bool paused);
void    apple1_display_set_paused(Apple1Display *d, bool paused);
/* The terminal as A1_FB_W x A1_FB_H colour indices (apple1_pal), the
 * cursor shown or not. */
void    apple1_display_render_px(const Apple1Display *d, uint8_t *px, bool cursor_phase);
