#pragma once
#include "display.h"
#include "args.h"
#include "monitor.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * A machine's window: its picture, its keys, its menu bar.  The machine's
 * view of GEMU's gemu/gemu_display.h, with one backend (gemu_display_win16.c).
 *
 * Pausing is the monitor's (stop / cont); Machine > Pause works it.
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

/* ── Pointer state (light-gun / mouse) ───────────────────────────────────── */
typedef struct {
    int  x, y;      /* position in logical (framebuffer) pixels; -1 if outside */
    int  rel_x, rel_y; /* relative motion accumulated during the latest poll */
    bool button;
    bool pressed;   /* true for one poll when the primary button went down */
    bool right_button;
    bool right_pressed; /* true for one poll when the secondary button went down */
} GemuPointerState;

typedef struct {
    /* Window / framebuffer (the title comes from gemu_window_title()) */
    int                  fb_width, fb_height; /* logical pixel dimensions */
    int                  scale;               /* 0: as small as still fits the menus */
    int                  window_width;        /* override window width  (0 = fb_width*scale) */
    int                  window_height;       /* override window height (0 = fb_height*scale) */
    int                  aspect_w, aspect_h;  /* shape the picture is shown at; 0 = square pixels */
    const GemuActionDef *actions;
    int                  n_actions;
    const char          *ini_section; /* GEMU.INI section, e.g. "nes-controller" */
    bool                 no_rebind;   /* the keys are bound, but the Input menu has no page */
    const GemuInputPage *pages;       /* NULL: one page, named as ini_section */
    int                  n_pages;
    bool                 no_menu;     /* a keyboard machine (upstream's): its keys are the
                                       * guest's - in DOS, Esc too (the menu: Ctrl+Alt+M) */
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
/* The same, for a picture of more than 64 KB: row y is rows[y]. */
void         gemu_display_render_indexed_rows(GemuDisplay *d, const uint8_t *const *rows,
                                              const uint32_t *pal, unsigned mask, int w, int h);
#ifdef GEMU_REALMODE
/* (GEMU16 real mode) Rows y0 .. y0+n-1 of the frame are finished: drawn
 * now, as a frame would be, while the machine goes on to the next ones -
 * a machine that keeps only a band of lines (rows[y] may be the same
 * memory as another line's, holding line y only until then).  Whether
 * a frame's bands are drawn is decided before it starts: */
void         gemu_display_render_band(GemuDisplay *d, const uint8_t *const *rows,
                                      const uint32_t *pal, unsigned mask, int w, int h,
                                      int y0, int n);
/* Called as a frame ends: whether the next frame's bands will be drawn (the
 * machine may skip making a frame that won't be). */
bool         gemu_display_band_next(GemuDisplay *d);
#endif

/* Handle the window's messages.  Call once per emulated frame; returns the
 * currently held action bits. */
uint32_t     gemu_display_poll(GemuDisplay *d);
/* Actions that went up→down since the previous poll. */
uint32_t     gemu_display_last_pressed(const GemuDisplay *d);
/* The mouse in framebuffer pixel coordinates (x/y -1 when it's outside the
 * picture), as of the last poll. */
GemuPointerState gemu_display_get_pointer(const GemuDisplay *d);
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
/* A key held now (or down since the last poll), by its SDL name: "a",
 * "Return", "Left Shift" - for machines that read the keyboard itself. */
bool         gemu_display_is_key_held(GemuDisplay *d, const char *name);

/* ── The monitor ─────────────────────────────────────────────────────────────
 * The machine's monitor (gemu/monitor.h): its drives and input ports are
 * the Blocks and Input menus', and the menus work through its commands
 * (stop / cont, system_reset, screendump, change, eject, device_add,
 * device_del), as GEMU's.  Ctrl+Alt+2 opens the monitor window (with N
 * heads, Ctrl+Alt+N+1: Ctrl+Alt+1..N pick the head, as GEMU's). */
void gemu_display_set_monitor(GemuDisplay *d, GemuMonitor *mon);
/* The title's [Paused], and the wait: the machine's loop sets it from
 * gemu_monitor_is_paused(), as GEMU's. */
void gemu_display_set_paused(GemuDisplay *d, bool paused);
/* reset keys: every binding back to its default (a GemuDisplay *ud) */
void gemu_display_reset_input_bindings_ud(void *ud);

/* ── Debug menu ──────────────────────────────────────────────────────────────
 * Machine tools listed under the window's Debug menu, e.g. the 2600's
 * Reload Cartridge. */
#define GEMU_DISPLAY_MAX_DEBUG_ITEMS 8
void gemu_display_add_debug_item(GemuDisplay *d, const char *label,
                                 void (*activate)(void *ud), void *ud);

/* ── Monitors ────────────────────────────────────────────────────────────────
 * A machine with several pictures to show (e.g. the 2600's TV picture and
 * its full-frame debug view) registers one head per monitor, head 0 being
 * the one the display was created with.  The window shows one head at a
 * time, chosen from the View menu (or Ctrl+Alt+1..9, as in QEMU); the
 * machine renders gemu_display_head() at that head's size.  (GEMU's View >
 * Detach isn't here: Windows 3.1 gets one window.) */
#define GEMU_DISPLAY_MAX_HEADS 8
typedef struct {
    const char *name;                 /* e.g. "Full frame (debug)" */
    int         width, height;        /* framebuffer size */
    int         aspect_w, aspect_h;   /* shown shape; 0 = square pixels */
} GemuDisplayHead;

void gemu_display_set_heads(GemuDisplay *d, const GemuDisplayHead *heads, int n);
int  gemu_display_head(const GemuDisplay *d);
void gemu_display_select_head(GemuDisplay *d, int head);
/* True for the head the window shows. */
bool gemu_display_head_shown(const GemuDisplay *d, int head);
/* A head's frame, as gemu_display_render_indexed_rows(); not drawn unless
 * the window shows that head. */
void gemu_display_render_head_rows(GemuDisplay *d, int head, const uint8_t *const *rows,
                                   const uint32_t *pal, unsigned mask, int w, int h);

/* ── Window titles ───────────────────────────────────────────────────────────
 * "GEMU", or "GEMU (name)" when the user passed -name, with " [Paused]"
 * appended while the VM is paused. */
void gemu_set_vm_name(const char *name);
const char *gemu_vm_name(void);        /* NULL without -name */
void gemu_window_title(char *buf, size_t len, const char *role, bool paused);

/* -display win16,show-menubar=off */
void gemu_display_set_show_menubar(bool show);
bool gemu_display_show_menubar(void);
/* (DOS) the key that opens the menus, by its SDL name: -display vga,menu-key=;
 * NULL: GEMU.INI's, or Escape */
void gemu_display_set_menu_key(const char *name);
const char *gemu_display_menu_key(void);
/* Frame skip, on unless --no-frame-skips: when the machine is running
 * behind - the last frame took longer than 18 ms and it hasn't waited
 * (gemu_sleeps()) since - the window doesn't draw the next frame; never two
 * in a row, and one not drawn is drawn after 40 ms if no other comes. */
void gemu_display_set_frame_skip(bool on);
