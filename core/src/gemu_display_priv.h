#pragma once
#include "gemu/gemu_display.h"
#include "gemu/menu.h"

#define GEMU_DISPLAY_MAX_ACTIONS 32

struct GemuDisplay {
    /* Per-frame input state (written by do_poll, read by public API) */
    uint32_t held;          /* currently-held action bits                    */
    uint32_t held_prev;     /* held bits at start of last poll()             */
    uint32_t last_pressed;  /* bits that went up→down this frame             */

    /* Lifecycle flags */
    bool quit;
    bool reset;
    bool paused;
    bool paused_title;

    /* Frame skip (gemu_display.c) */
    bool     skipped;       /* the last frame wasn't drawn */
    uint32_t last_frame_ms;
    unsigned sleeps_seen;   /* gemu_sleeps() then */

    void (*ui_about)(struct GemuDisplay *);
    /* The Input menu: the input devices' pages of bindings, their names, and
     * changing them; NULL when the machine has no keys to rebind */
    int  (*ui_input_pages)(struct GemuDisplay *);
    void (*ui_input_page_label)(struct GemuDisplay *, int page, char *buf, size_t len);
    void (*ui_input_config)(struct GemuDisplay *, int page);
    void (*do_reset_input_bindings)(struct GemuDisplay *);

    /* Backend vtable */
    void     (*do_take_indexed)(struct GemuDisplay *, const uint8_t *px, const uint32_t *pal,
                                unsigned mask, int w, int h);
    void     (*do_draw)     (struct GemuDisplay *);   /* what's been taken in since the last */
    uint32_t (*do_poll)     (struct GemuDisplay *);   /* returns new held mask */
    void     (*do_set_title)(struct GemuDisplay *, const char *);
    void     (*do_destroy)  (struct GemuDisplay *);
    void      *backend;
};

GemuDisplay *gemu_display_win16_create(const GemuDisplayConfig *cfg);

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
 * ("A=Z"), as the window's build_bindings() reads it.  One device, so one
 * page, named after the section. */
typedef struct {
    const GemuActionDef *actions;
    int                  n_actions;
    const char          *ini_section;
} GemuInputSet;

/* From the display config.  Without a section to keep them in, the keys are
 * the defaults and there's no page: nothing to rebind. */
void gemu_input_set_init(GemuInputSet *s, const GemuDisplayConfig *cfg);
int  gemu_input_page_count(const GemuInputSet *s);
void gemu_input_page_label(const GemuInputSet *s, int page, char *buf, size_t len);
/* Action i's key name: GEMU.INI's, else the default; "" for none */
void gemu_input_key(const GemuInputSet *s, int i, char *buf, size_t len);
/* Bind action i to key `name` ("" for none); false if GEMU.INI can't be written */
bool gemu_input_set_key(const GemuInputSet *s, int i, const char *name);
/* Every action back to its default key */
bool gemu_input_reset(const GemuInputSet *s);
