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

/* WinMain's arguments (src/main.c) */
extern HINSTANCE gemu_win16_instance;
extern HINSTANCE gemu_win16_previous;   /* another copy's, if one is running */
extern int       gemu_win16_show;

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

/* Key codes (core/src/win16_keys.c): a printable key is the character it
 * types unshifted, any other GEMU_KEY_VK + its virtual key code, with
 * GEMU_KEY_EXT for the right-hand Ctrl and Alt and Keypad Enter.  Names are
 * SDL2's, as in GEMU, so a key name in a machine's action table or in
 * GEMU.INI means the same key in both.  0: no such key. */
typedef uint16_t GemuKey;
#define GEMU_KEY_VK   0x100
#define GEMU_KEY_EXT  0x200

GemuKey gemu_win16_key_from_name(const char *name);
/* A key's name ("Z", "Return"), or ""; good until the next call. */
const char *gemu_win16_key_name(GemuKey key);
/* The key a WM_KEYDOWN / WM_KEYUP (wParam, lParam) is for. */
GemuKey gemu_win16_key_from_vk(WPARAM vk, LPARAM lp);
