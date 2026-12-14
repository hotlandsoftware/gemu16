#pragma once
#include "display.h"
#include "args.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * A machine's window: its picture, its keys, its menu bar.  The machine's
 * view of GEMU's gemu/gemu_display.h, with one backend (gemu_display_win16.c).
 *
 * GEMU's monitor isn't here (it reads commands on a thread of its own, from a
 * console): pausing is the display's, and Machine > Pause works it.
 */

typedef struct GemuDisplay GemuDisplay;

/* ── Action table ────────────────────────────────────────────────────────── */
#define GEMU_ACTION(n) (1UL << (n))       /* up to 32 actions */

typedef struct {
    const char *name;         /* key in GEMU.INI's section, e.g. "A" */
    uint32_t    bit;          /* GEMU_ACTION(n) */
    const char *default_key;  /* SDL key name, e.g. "x", "Left Shift" */
} GemuActionDef;

/* actions[] in named pages, for the Input menu: consecutive slices, the
 * first page's n_actions first.  One named as an input port's driver is
 * that port's (Controls...). */
typedef struct {
    const char *name;         /* "vip-keypad" */
    int         n_actions;
} GemuInputPage;

typedef struct {
    /* Window / framebuffer (the title comes from gemu_window_title()) */
    int                  fb_width, fb_height; /* logical pixel dimensions */
    int                  scale;               /* 0: as small as still fits the menus */
    int                  aspect_w, aspect_h;  /* shape the picture is shown at; 0 = square pixels */
    const GemuActionDef *actions;
    int                  n_actions;
    const char          *ini_section; /* GEMU.INI section, e.g. "nes-controller" */
    const GemuInputPage *pages;       /* NULL: one page, named as ini_section */
    int                  n_pages;
} GemuDisplayConfig;

/* Opens the window; the keys are the action table's, or GEMU.INI's (in the
 * Windows directory) where it has them.  NULL on failure. */
GemuDisplay *gemu_display_create(GemuDisplayType type, const GemuDisplayConfig *cfg);
void         gemu_display_destroy(GemuDisplay *d);

/* The machine's input devices changed while it runs (the Input menu): new
 * actions, ini_section and pages from cfg, whose tables must stay valid, as
 * at creation; every other field is ignored. */
void         gemu_display_set_input(GemuDisplay *d, const GemuDisplayConfig *cfg);

/* A frame of palette indices: pixel i is pal[px[i] & mask], an ARGB colour.
 * px and pal may change after the call. */
void         gemu_display_render_indexed(GemuDisplay *d, const uint8_t *px, const uint32_t *pal,
                                         unsigned mask, int w, int h);

/* Handle the window's messages.  Call once per emulated frame; returns the
 * currently held action bits. */
uint32_t     gemu_display_poll(GemuDisplay *d);
/* Actions that went up→down since the previous poll. */
uint32_t     gemu_display_last_pressed(const GemuDisplay *d);
/* Let the other programs have the CPU until a message comes for us: for a
 * paused machine. */
void         gemu_display_wait(GemuDisplay *d);

bool         gemu_display_should_quit(const GemuDisplay *d);
bool         gemu_display_reset_requested(const GemuDisplay *d);
void         gemu_display_clear_flags(GemuDisplay *d);
bool         gemu_display_is_paused(const GemuDisplay *d);

/* Characters typed (uppercase or lowercase, Enter 13, Backspace 8, Esc 27,
 * Del 7Fh), for machines with a keyboard that has them; 0 when there are no
 * more. */
uint32_t     gemu_display_pop_raw_key(GemuDisplay *d);

/* ── Media and input ports ───────────────────────────────────────────────────
 * What GEMU's machines register with their monitor, and its menus then work
 * on: the Blocks menu's drives and the Input menu's ports.  Here the window
 * has them, and the menus call the machine, between frames. */
typedef struct {
    const char *name;                  /* "tape" */
    char        file[260];             /* what's in it; "" = nothing */
    void       *ud;
    bool      (*change)(void *ud, const char *path);  /* false: gemu_err() said why */
    void      (*eject)(void *ud);
} GemuMediaDevice;
void gemu_display_add_media(GemuDisplay *d, const GemuMediaDevice *dev);

typedef struct {
    const char *name;                  /* "keypad" */
    const char *label;                 /* for the menu: "Hex keypad" */
    const GemuDevDesc *drivers;        /* what fits; ends with a NULL name */
    char        driver[32];            /* plugged in now; "" = nothing */
    void       *ud;
    int         arg;                   /* passed to plug: which port */
    void      (*plug)(void *ud, int arg, const char *driver);   /* NULL unplugs */
} GemuInputPort;
void gemu_display_add_input_port(GemuDisplay *d, const GemuInputPort *port);

/* ── Window titles ───────────────────────────────────────────────────────────
 * "GEMU", or "GEMU (name)" when the user passed -name, with " [Paused]"
 * appended while the VM is paused. */
void gemu_set_vm_name(const char *name);
void gemu_window_title(char *buf, size_t len, const char *role, bool paused);

/* -S */
void gemu_display_set_start_paused(bool on);
/* -display win16,show-menubar=off */
void gemu_display_set_show_menubar(bool show);
bool gemu_display_show_menubar(void);
/* Frame skip, on unless --no-frame-skips: when the machine is running
 * behind - the last frame took longer than 18 ms and it hasn't waited
 * (gemu_sleeps()) since - the window doesn't draw the next frame; never two
 * in a row, and one not drawn is drawn after 40 ms if no other comes. */
void gemu_display_set_frame_skip(bool on);
