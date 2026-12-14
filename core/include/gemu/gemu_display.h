#pragma once
#include "display.h"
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

typedef struct {
    /* Window / framebuffer (the title comes from gemu_window_title()) */
    int                  fb_width, fb_height; /* logical pixel dimensions */
    int                  scale;               /* 0: as small as still fits the menus */
    int                  aspect_w, aspect_h;  /* shape the picture is shown at; 0 = square pixels */
    const GemuActionDef *actions;
    int                  n_actions;
    const char          *ini_section; /* GEMU.INI section, e.g. "nes-controller" */
} GemuDisplayConfig;

/* Opens the window; the keys are the action table's, or GEMU.INI's (in the
 * Windows directory) where it has them.  NULL on failure. */
GemuDisplay *gemu_display_create(GemuDisplayType type, const GemuDisplayConfig *cfg);
void         gemu_display_destroy(GemuDisplay *d);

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
