#pragma once
#include "gemu/gemu_display.h"
#include "gemu/menu.h"

#define GEMU_DISPLAY_MAX_ACTIONS 32
#define GEMU_DISPLAY_MAX_PORTS   12   /* (the monitor's INPUT_PORT_MAX) */
#define GEMU_DISPLAY_RAW_QUEUE   32

struct GemuDisplay {
    /* Per-frame input state (written by do_poll, read by public API) */
    uint32_t held;          /* currently-held action bits                    */
    uint32_t held_prev;     /* held bits at start of last poll()             */
    uint32_t last_pressed;  /* bits that went up→down this frame             */
    GemuPointerState pointer;   /* the mouse (the backend's, from poll to poll) */

    /* Lifecycle flags */
    bool quit;
    bool reset;
    bool paused;
    bool paused_title;

    /* Characters typed, not read yet */
    uint8_t  raw_queue[GEMU_DISPLAY_RAW_QUEUE];
    int      raw_head, raw_tail;

    GemuMonitor *monitor;   /* its drives and ports, pausing, the menus' commands */

    /* Monitors (gemu_display_set_heads); n_heads 0 = just the one */
    GemuDisplayHead heads[GEMU_DISPLAY_MAX_HEADS];
    char            head_names[GEMU_DISPLAY_MAX_HEADS][48];
    int             n_heads, head;
    /* Debug menu items */
    struct { char label[48]; void (*activate)(void *ud); void *ud; }
                    debug_items[GEMU_DISPLAY_MAX_DEBUG_ITEMS];
    int             n_debug_items;

    /* Frame skip (gemu_display.c) */
    bool     skipped;       /* the last frame wasn't drawn */
    uint32_t last_frame_ms;
    unsigned sleeps_seen;   /* gemu_sleeps() then */

    void (*ui_about)(struct GemuDisplay *);
    void (*ui_menus_changed)(struct GemuDisplay *);   /* the bar has another menu */
    void (*ui_message)(struct GemuDisplay *, const char *text);   /* what went wrong */
    /* A file, or one of a list: false / -1 when the user cancels */
    bool (*ui_choose_file)(struct GemuDisplay *, const char *title, char *path, size_t len);
    int  (*ui_choose_item)(struct GemuDisplay *, const char *title, const char *prompt,
                           const char *accept, const char *const *items, int n, int sel);
    /* The Input menu: the input devices' pages of bindings, their names, and
     * changing them; NULL when the machine has no keys to rebind */
    int  (*ui_input_pages)(struct GemuDisplay *);
    void (*ui_input_page_label)(struct GemuDisplay *, int page, char *buf, size_t len);
    void (*ui_input_config)(struct GemuDisplay *, int page);
    void (*do_reset_input_bindings)(struct GemuDisplay *);
    void (*do_set_input)(struct GemuDisplay *, const GemuDisplayConfig *cfg);

    /* Backend vtable */
    void     (*do_take_indexed)(struct GemuDisplay *, const uint8_t *px,
                                const uint8_t *const *rows, const uint32_t *pal,
                                unsigned mask, int w, int h);
    void     (*do_draw)     (struct GemuDisplay *);   /* what's been taken in since the last */
#ifdef GEMU_REALMODE
    /* (GEMU16 real mode) Rows y0 .. y0+n-1 of a w x h frame, taken in */
    void     (*do_take_band)(struct GemuDisplay *, const uint8_t *const *rows,
                             const uint32_t *pal, unsigned mask, int w, int h, int y0, int n);
    bool       band_skip;                         /* this frame's bands aren't drawn */
    unsigned char band_skips;                     /* frames not drawn in a row */
#endif
    uint32_t (*do_poll)     (struct GemuDisplay *);   /* returns new held mask */
    void     (*do_set_title)(struct GemuDisplay *, const char *);
    /* Another picture size and shape, at the window's whole-number scale */
    void     (*do_set_geometry)(struct GemuDisplay *, int w, int h, int aspect_w, int aspect_h);
    bool     (*do_is_key_held)(struct GemuDisplay *, const char *name);
    void     (*do_destroy)  (struct GemuDisplay *);
    void      *backend;
};

GemuDisplay *gemu_display_win16_create(const GemuDisplayConfig *cfg);
GemuDisplay *gemu_display_dos_create(const GemuDisplayConfig *cfg);   /* (GEMU_DOS) */

/* For the backend: a character was typed. */
void gemu_display_push_raw(GemuDisplay *d, uint8_t ch);

/* ── Menus (gemu_display_menu.c) ─────────────────────────────────────────── */
/* The standard menu bar for this window; free with gemu_menu_free(). */
GemuMenu   *gemu_display_build_menubar(GemuDisplay *d);
/* Text for the About box (multi-line). */
const char *gemu_display_about_text(void);

/* Read a key from a section of GEMU.INI; false if it isn't there (an empty
 * value is: an action with no key). */
bool gemu_ini_read(const char *section, const char *key, char *buf, int bufsz);
/* False if GEMU.INI can't be written. */
bool gemu_ini_write(const char *section, const char *key, const char *value);

/* ── Input bindings, for the Input menu ─────────────────────────────────────
 * The machine's actions and each one's key in GEMU.INI's [ini_section]
 * ("A=Z"), as the window's build_bindings() reads it, in the machine's
 * pages (none: one, named after the section). */
typedef struct {
    const GemuActionDef *actions;
    int                  n_actions;
    const char          *ini_section;
    const GemuInputPage *pages;
    int                  n_pages;
    bool                 no_rebind;   /* no page, the keys as they are */
} GemuInputSet;

/* From the display config.  Without a section to keep them in, the keys are
 * the defaults and there's no page: nothing to rebind. */
void gemu_input_set_init(GemuInputSet *s, const GemuDisplayConfig *cfg);
int  gemu_input_page_count(const GemuInputSet *s);
/* "nes-controller", repeated names numbered: "nes-controller (2)" */
void gemu_input_page_label(const GemuInputSet *s, int page, char *buf, size_t len);
/* The actions on a page: actions[*first .. *first + *count) */
void gemu_input_page_range(const GemuInputSet *s, int page, int *first, int *count);
/* Action i's key name: GEMU.INI's, else the default; "" for none */
void gemu_input_key(const GemuInputSet *s, int i, char *buf, size_t len);
/* Bind action i to key `name` ("" for none); false if GEMU.INI can't be written */
bool gemu_input_set_key(const GemuInputSet *s, int i, const char *name);
/* Every action back to its default key */
bool gemu_input_reset(const GemuInputSet *s);
