#pragma once
/*
 * (GEMU16) The DOS programs' layer under GEMU's (core/src/dos_*.c): the
 * PC itself.  The same in the 16-bit programs (real mode, large model) and
 * the 32-bit core (GCMOS.EXE: DOS/32A, flat).
 *
 *   the clock     the PIT's counter and the BIOS's ticks: milliseconds,
 *                 with no interrupt of our own
 *   the keyboard  INT 9, ours while the program runs: key events with
 *                 Windows' key codes (gemu/keys.h) and the character typed
 *   the screens   views, as QEMU's consoles: the machine's picture (one
 *                 per monitor it has), the monitor, the terminal - one
 *                 shown at a time, Ctrl+Alt+1..N to change; and modal text
 *                 screens over them (dos_text.c: messages, questions, lists)
 *   idling        what must go on while anything waits: the sound card's
 *                 buffer refilled, the speaker's tone ended
 */
#include "gemu/keys.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __386__
#define DOSFAR
#define DOS_PTR(seg, off) ((void *)(((uint32_t)(seg) << 4) + (uint32_t)(off)))
#else
#include <i86.h>
#define DOSFAR __far
#define DOS_PTR(seg, off) MK_FP(seg, off)
#endif

/* The program's own path (main()'s argv[0]: DOS gives it whole). */
extern const char *gemu_dos_argv0;

/* The clock and the keyboard ours, until exit (an atexit() undoes them;
 * so does dos_shutdown(), which may be called again). */
void dos_init(void);
void dos_shutdown(void);

/* Milliseconds since midnight, and on past it. */
uint32_t dos_ms(void);

/* ── The keyboard ────────────────────────────────────────────────────────── */
typedef struct {
    GemuKey  key;       /* 0: a key GEMU has no name for */
    unsigned vk;        /* its Windows virtual key code (VK_CONTROL...) */
    bool     down;
    bool     repeat;    /* down again, held (the keyboard's auto-repeat) */
    uint8_t  ch;        /* the character it types, as WM_CHAR's; 0: none */
} DosKeyEvent;

/* The next key event, if any came. */
bool dos_key_next(DosKeyEvent *ev);
/* Whether a key is held: VK_CONTROL, VK_MENU, VK_SHIFT (either side). */
bool dos_key_held(unsigned vk);

/* ── Idling ──────────────────────────────────────────────────────────────── */
/* fn is called whenever anything waits, and once a frame. */
void dos_idle_add(void (*fn)(void));
void dos_idle_remove(void (*fn)(void));
void dos_idle(void);

/* ── Views (QEMU's consoles) ─────────────────────────────────────────────── */
typedef struct DosView DosView;
struct DosView {
    int   order;        /* where in Ctrl+Alt+1..N: DOS_VIEW_* */
    int   n;            /* how many numbers it takes (a picture: its monitors) */
    void (*show)(DosView *v, int which);   /* make the screen this, the which'th */
    void (*hide)(DosView *v);              /* another's now (may be NULL) */
    void (*key)(DosView *v, const DosKeyEvent *ev);
    void *ud;
    int   which;        /* (the one shown last) */
    const char *name;   /* in the View menu (a picture's: its monitors') */
};
enum { DOS_VIEW_PICTURE, DOS_VIEW_MONITOR, DOS_VIEW_TERMINAL };   /* (QEMU's: then serial0) */

void     dos_view_add(DosView *v);
void     dos_view_remove(DosView *v);
void     dos_view_show(DosView *v, int which);   /* (and hides the one shown) */
DosView *dos_view_shown(void);
int      dos_view_count(void);
DosView *dos_view_at(int i);            /* in Ctrl+Alt order */
/* Ctrl+Alt+M, whatever view is shown: the menu (QEMU's: its menu bar) */
void     dos_set_menu_hook(void (*fn)(void *ud), void *ud);
/* The screen as it was before a text screen (dos_text.c) went over it. */
void     dos_view_redraw(void);
/* Read the keys typed: Ctrl+Alt+1..N changes views, the rest goes to the
 * view shown.  Idles first. */
void     dos_pump(void);

/* ── The screen ──────────────────────────────────────────────────────────── */
/* BIOS video mode (3: 80x25 text, 0x13: 320x200x256). */
void dos_set_mode(int mode);
int  dos_mode(void);                 /* the one we set last; -1: none yet */
/* Mode X, 320x240 in 256 colours, four planes (after mode 0x13) */
void dos_set_mode_x(void);
/* DAC colours first..first+n-1 from ARGB */
void dos_set_dac(int first, int n, const uint32_t *argb);

/* VESA's 640x480 in 256 colours, if the card has it (a window of 64 KB at
 * a time: dos_vesa_window()); false: no such mode, nothing changed. */
bool dos_set_mode_vesa(void);
#define DOS_MODE_X    0x100          /* dos_mode()'s, for Mode X */
#define DOS_MODE_VESA 0x101          /* ...and VESA's 640x480 */
int  dos_vesa_pitch(void);           /* bytes a row */
/* The 64 KB of the screen from offset off (rounded down to 64 KB) */
uint8_t DOSFAR *dos_vesa_window(uint32_t off);

/* The VGA BIOS's 8x16 font: 256 characters of 16 bytes, top row first */
const uint8_t *dos_font16(void);

/* A real-mode interrupt with these registers (and the segments: in the
 * 32-bit core, the segments of real-mode memory) */
typedef struct { uint16_t ax, bx, cx, dx, si, di, bp, es, ds; bool cf; } DosRealRegs;
void dos_real_int(int no, DosRealRegs *r);

/* The text screen: 80x25 cells at B800:0000. */
#define DOS_COLS 80
#define DOS_ROWS 25
uint16_t DOSFAR *dos_text_cells(void);
void dos_text_cursor(int x, int y);  /* -1, -1: hidden */
