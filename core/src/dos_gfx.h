#pragma once
/*
 * dos_gfx.c - a screen in 256 colours for the menus and their dialogs, over
 * the machine's picture: VESA's 640x480 where the card has it (the size of
 * GEMU's SDL window, whose menus dos_menu.c draws alike), else Mode X's
 * 320x240.  The menus' colours are VGA colours borrowed from the picture's
 * palette: those it uses least, its pixels in them drawn in the nearest
 * colour left.
 */
#include "gemu/dos.h"
#include <stdbool.h>
#include <stdint.h>

/* The menus' colours (upstream gemu_menubar_sdl.c's) */
enum {
    GFX_BAR_BG,      /* 1E2A40 */
    GFX_BAR_HI,      /* 3C5A8C: the open menu's title */
    GFX_MENU_BG,     /* F4F4EE */
    GFX_DIS,         /* 9A9A9A: an item that can't be picked */
    GFX_NAVY,        /* 000080: the selection, a dialog's title */
    GFX_BORDER,      /* 404048 */
    GFX_GREY,        /* C0C0C0: a button's face, a dialog's frame */
    GFX_DARK,        /* 808080 */
    GFX_DIR,         /* 203080: a directory's name */
    GFX_BLACK,
    GFX_WHITE,
    GFX_N
};

/* What's under the menus: the backend's picture */
typedef struct {
    /* draw the screen's x, y, w, h (in the colours gfx_remap() gives) */
    void (*backdrop)(void *ud, int x, int y, int w, int h);
    void *ud;
    const uint32_t *dac;     /* the picture's 256 VGA colours */
    const uint32_t *uses;    /* how many of its pixels each has */
} GfxHost;

/* The picture under the menus (NULL: black); set by the display */
void gfx_set_host(const GfxHost *host);

/* A screen of menus begins (nested: only the first changes the screen)
 * and ends (the last puts the view back). */
void gfx_begin(void);
void gfx_end(void);
bool gfx_active(void);
int  gfx_w(void);
int  gfx_h(void);

/* Picture colour i as drawn under the menus */
uint8_t gfx_remap(uint8_t i);
/* The picture darker (a dialog's open), or as it was */
void gfx_dim(bool on);

void gfx_fill(int x, int y, int w, int h, int colour);   /* colour: GFX_* */
void gfx_frame(int x, int y, int w, int h, int colour);  /* 1 pixel */
/* s in the 8x16 font, fg on bg (GFX_*), clipped at max characters (< 0: all) */
void gfx_text(int x, int y, const char *s, int max, int fg, int bg);
/* The same in the screen's own colours (any mode: the Mode X picture's too) */
void gfx_text_raw(int x, int y, const char *s, uint8_t fg, uint8_t bg);
/* n of the picture's pixels (VGA colours) at x, y */
void gfx_row(int x, int y, const uint8_t *px, int n);
/* The backdrop again, at x, y, w, h */
void gfx_restore(int x, int y, int w, int h);
