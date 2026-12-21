#pragma once
/*
 * The Windows 3.1 video window (core/src/video_win16.c), for
 * gemu_display_win16.c: GEMU's gemu/video_win32.h.  A top-level window
 * showing frames of palette indices, scaled to fit and keeping their shape,
 * with GDI.
 */
#include <stdbool.h>
#include <stdint.h>
#ifndef WINVER
#define WINVER 0x030a
#endif
#include <windows.h>
#include "gemu/keys.h"

/* WinMain's arguments (src/main.c) */
extern HINSTANCE gemu_win16_instance;
extern HINSTANCE gemu_win16_previous;   /* another copy's, if one is running */
extern int       gemu_win16_show;

/* The windows' icon: GEMU's (resource 1); Windows 2's programs have no
 * resources (its icons aren't 3.0's), so there it's Windows' own. */
#ifdef GEMU_WIN2
#define GEMU_WIN16_ICON() LoadIcon(0, IDI_APPLICATION)
#else
#define GEMU_WIN16_ICON() LoadIcon(gemu_win16_instance, MAKEINTRESOURCE(1))
#endif

typedef struct GemuVideoWin16 GemuVideoWin16;

typedef struct {
    const char *title;
    int         width, height;               /* framebuffer */
    int         window_width, window_height; /* picture area (client size) */
    int         aspect_w, aspect_h;          /* display shape; 0 = width:height */
    /* Window messages the window doesn't handle itself (input, menus, close)
     * go here; return true if handled, with the result in *result. */
    bool      (*on_message)(void *ud, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                            LRESULT *result);
    void       *ud;
} GemuVideoWin16Spec;

GemuVideoWin16 *gemu_video_win16_create(const GemuVideoWin16Spec *spec);
void            gemu_video_win16_destroy(GemuVideoWin16 *v);

/* Take a frame in (what changed is noted): pixel i is pal[px[i] & mask],
 * an ARGB colour (mask < 256).  px holds at most 64 KB of pixels; a bigger
 * picture comes as rows (rows[y]: row y's w pixels; px is then ignored). */
void gemu_video_win16_take_indexed(GemuVideoWin16 *v, const uint8_t *px,
                                   const uint8_t *const *rows, const uint32_t *pal,
                                   unsigned mask, int w, int h);
#ifdef GEMU_REALMODE
/* (GEMU16 real mode) Rows y0 .. y0+n-1 of a w x h frame (rows[y]: row y,
 * all h of them, for as long as the window has the frame) taken in */
void gemu_video_win16_take_band(GemuVideoWin16 *v, const uint8_t *const *rows,
                                const uint32_t *pal, unsigned mask, int w, int h,
                                int y0, int n);
#endif
/* Draw what's been taken in since the last draw. */
void gemu_video_win16_draw(GemuVideoWin16 *v);
bool gemu_video_win16_pending(const GemuVideoWin16 *v);   /* taken in, not drawn */

/* Handle pending window messages, and let the other programs run. */
void gemu_video_win16_poll(void);

HWND gemu_video_win16_window(const GemuVideoWin16 *v);
void gemu_video_win16_set_title(GemuVideoWin16 *v, const char *title);
/* Where the picture is drawn in the client area: the window resizes freely
 * and the picture is fitted with its aspect ratio. */
void gemu_video_win16_picture_rect(const GemuVideoWin16 *v, int *x, int *y, int *w, int *h);
/* Another picture size and shape (w x h, aspect_w:aspect_h, 0 = square
 * pixels): the window keeps its whole-number scale. */
void gemu_video_win16_set_geometry(GemuVideoWin16 *v, int w, int h, int aspect_w, int aspect_h);
/* The menu bar was attached or changed: give the picture back its size. */
void gemu_video_win16_menu_changed(GemuVideoWin16 *v);

/* (key codes: gemu/keys.h) */
