/*
 * Screens: what a video device shows.
 *
 * A screen belongs to a device and has a bitmap filled by the device's update
 * callback.  16-bit: its pixels are palette indices of 8 bits (GEMU's are
 * ARGB), what gemu_display_render_indexed() takes.  A bitmap of up to 65,500
 * pixels (320x200, 224x288, 256x240) is one block, pix; a bigger one is kept
 * in bands of rows (pix NULL).  Either way rows[y] is row y.  Front ends show screens as the
 * heads of a GemuDisplay; gemu_screen_render() gives them a finished frame.
 *
 * Timing, one of two ways:
 *   - self-timed (MAME's set_raw): give the pixel clock and the totals; the
 *     scheduler starts each frame and drives the vblank line (high from line
 *     vbstart until line vbend of the next frame; with vbend 0, until the
 *     frame starts), exactly, from timers;
 *   - device-timed: a device that counts its own beam calls
 *     gemu_screen_frame_begin() at its frame boundary.
 * Either way gemu_screen_vpos()/hpos() give the beam position at
 * gemu_now() - in raw timing's pixels and lines (set_raw, which a
 * device-timed screen may also call to describe itself).
 *
 * Rendering: gemu_screen_update_partial(s, line) draws lines up to `line`
 * now, for effects that change mid-frame; they are kept until the next
 * frame begins.  gemu_screen_render() draws every line not drawn that way
 * from the device's present state and returns the bitmap - so a device
 * that never draws partially is simply rendered whole, on demand.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "gemu/dev/device.h"
#include "gemu/dev/scheduler.h"

typedef struct GemuLine   GemuLine;
typedef struct GemuScreen GemuScreen;

typedef struct {
    uint8_t  *pix;           /* a pixel is pal[pix[i] & mask]; NULL over 65,500 pixels */
    uint8_t **rows;          /* rows[y]: row y's pixels (always) */
    int       width, height;
    int       stride;        /* pixels from one row to the next: the width */
    const uint32_t *pal;     /* 0xFFRRGGBB */
    unsigned  mask;
} GemuBitmap;

typedef struct { int x0, y0, x1, y1; } GemuRect;   /* x1, y1 exclusive */

/* name: unique per device ("screen" usually).  The device's vblank output
 * line is "<name>-vblank".  NULL on a bad or duplicate name. */
GemuScreen *gemu_screen_new(GemuDevice *d, const char *name);
const char *gemu_screen_name(const GemuScreen *s);
GemuDevice *gemu_screen_device(const GemuScreen *s);

/* The bitmap's size (cleared to 0) and the shape it is shown at: aspect
 * w:h of the whole picture, 0:0 for square pixels. */
bool gemu_screen_set_size(GemuScreen *s, int width, int height);
/* (GEMU16) The same, the bitmap being the caller's pix, one block of
 * width x band bytes (65,500 at most) that outlives the screen, not
 * cleared: a chip that draws its own frame lends it, rather than the screen
 * keeping a copy.  Its update callback then has nothing to copy.  Line y is
 * pix's row y % band: band is height for the whole frame, less for a chip
 * that keeps only the last few lines (and hands them on as it goes). */
bool gemu_screen_set_size_shared(GemuScreen *s, int width, int height, uint8_t *pix, int band);
/* Its colours, a power of two of them; the screen keeps the pointer, and the
 * colours may change.  Black until it's set. */
void gemu_screen_set_palette(GemuScreen *s, const uint32_t *pal, unsigned colours);
void gemu_screen_set_aspect(GemuScreen *s, int aspect_w, int aspect_h);
void gemu_screen_get_aspect(const GemuScreen *s, int *aspect_w, int *aspect_h);

/* Raw timing.  Self-timed screens: pass self_timed true (frames start
 * one frame period from now).  Lines and pixels count from the frame start. */
bool gemu_screen_set_raw(GemuScreen *s, uint32_t pixel_hz, int htotal, int hbend, int hbstart,
                         int vtotal, int vbend, int vbstart, bool self_timed);

void gemu_screen_set_update(GemuScreen *s,
        void (*update)(void *ud, GemuBitmap *bmp, const GemuRect *clip), void *ud);

/* Device-timed screens: a frame begins now. */
void gemu_screen_frame_begin(GemuScreen *s);
/* ... and their vblank line, if the device knows it. */
void gemu_screen_set_vblank(GemuScreen *s, bool level);

uint32_t gemu_screen_frame_number(const GemuScreen *s);
GemuTime gemu_screen_frame_start(const GemuScreen *s);
/* The beam at gemu_now(): line and pixel within the frame (needs raw
 * timing; 0 without). */
int  gemu_screen_vpos(GemuScreen *s);
int  gemu_screen_hpos(GemuScreen *s);
GemuLine *gemu_screen_vblank(GemuScreen *s);

void gemu_screen_update_partial(GemuScreen *s, int line);   /* lines up to and including */
const GemuBitmap *gemu_screen_render(GemuScreen *s);

/* A machine's screens, in the order they were made. */
GemuScreen *gemu_screen_first(GemuMachine *m);
GemuScreen *gemu_screen_next(GemuScreen *s);
