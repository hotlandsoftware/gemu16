/* The display layer every machine uses: see gemu/gemu_display.h. */
#include "gemu_display_priv.h"
#include "gemu/util.h"
#ifdef GEMU_DOS
#include "gemu/dos.h"
#else
#include "gemu/video_win16.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool show_menubar = true;
static bool frame_skip = true;

void gemu_display_set_show_menubar(bool show) { show_menubar = show; }
bool gemu_display_show_menubar(void) { return show_menubar; }

static const char *menu_key_name;
void gemu_display_set_menu_key(const char *name) { menu_key_name = name; }
const char *gemu_display_menu_key(void) { return menu_key_name; }
void gemu_display_set_frame_skip(bool on) { frame_skip = on; }

#if !defined(GEMU_DOS) && !defined(GEMU_WIN2)     /* (DOS, Windows 2: ini_dos.c) */
bool gemu_ini_read(const char *section, const char *key, char *buf, int bufsz) {
    /* (a control character won't do for "not there": Windows trims those) */
    static const char none[] = "<none>";
    GetPrivateProfileString(section, key, none, buf, bufsz, "GEMU.INI");
    return strcmp(buf, none) != 0;
}

bool gemu_ini_write(const char *section, const char *key, const char *value) {
    return WritePrivateProfileString(section, key, value, "GEMU.INI") != 0;
}
#endif

/* ── Input bindings (gemu_display_priv.h) ────────────────────────────────── */

void gemu_input_set_init(GemuInputSet *s, const GemuDisplayConfig *cfg) {
    memset(s, 0, sizeof(*s));
    if (!cfg->actions || cfg->n_actions <= 0) return;
    s->actions = cfg->actions;
    s->n_actions = cfg->n_actions;
    s->ini_section = cfg->ini_section;
    s->no_rebind = cfg->no_rebind;
    if (cfg->pages && cfg->n_pages > 0) {
        s->pages = cfg->pages;
        s->n_pages = cfg->n_pages;
    }
}

int gemu_input_page_count(const GemuInputSet *s) {
    if (!s->n_actions || !s->ini_section || s->no_rebind) return 0;
    return s->n_pages > 0 ? s->n_pages : 1;
}

static const char *input_page_name(const GemuInputSet *s, int page) {
    return page < s->n_pages ? s->pages[page].name : s->ini_section;
}

void gemu_input_page_label(const GemuInputSet *s, int page, char *buf, size_t len) {
    const char *name = input_page_name(s, page);
    int nth = 1;
    for (int p = 0; p < page; p++)
        if (strcmp(input_page_name(s, p), name) == 0) nth++;
    if (nth > 1) snprintf(buf, len, "%s (%d)", name, nth);
    else         snprintf(buf, len, "%s", name);
}

/* Actions past the pages' counts belong to the last page. */
void gemu_input_page_range(const GemuInputSet *s, int page, int *first, int *count) {
    int start = 0;
    for (int p = 0; p < page && p < s->n_pages; p++) start += s->pages[p].n_actions;
    if (start > s->n_actions) start = s->n_actions;
    int n = page >= s->n_pages - 1 ? s->n_actions - start : s->pages[page].n_actions;
    if (start + n > s->n_actions) n = s->n_actions - start;
    *first = start;
    *count = n;
}

void gemu_input_key(const GemuInputSet *s, int i, char *buf, size_t len) {
    const GemuActionDef *def = &s->actions[i];
    if (!s->ini_section || !gemu_ini_read(s->ini_section, def->name, buf, (int)len))
        snprintf(buf, len, "%s", def->default_key ? def->default_key : "");
}

bool gemu_input_set_key(const GemuInputSet *s, int i, const char *name) {
    return gemu_ini_write(s->ini_section, s->actions[i].name, name);
}

bool gemu_input_reset(const GemuInputSet *s) {
    bool ok = true;
    for (int i = 0; i < s->n_actions; i++) {
        const char *key = s->actions[i].default_key;
        ok &= gemu_input_set_key(s, i, key ? key : "");
    }
    return ok;
}

GemuDisplay *gemu_display_create(GemuDisplayType type, const GemuDisplayConfig *cfg) {
#ifdef GEMU_DOS
    GemuDisplay *d = type == GEMU_DISPLAY_WIN16 ? gemu_display_dos_create(cfg) : NULL;
#else
    GemuDisplay *d = type == GEMU_DISPLAY_WIN16 ? gemu_display_win16_create(cfg) : NULL;
#endif
    return d;
}

void gemu_display_destroy(GemuDisplay *d) {
    if (!d) return;
    d->do_destroy(d);
    free(d);
}

/* ── Frame skip (gemu_display_set_frame_skip) ────────────────────────────── */

#define SKIP_LATE_MS   18     /* a frame later than this: skip drawing the next */
#define SKIP_FLUSH_MS  40     /* one not drawn is drawn by then anyway */

/* Draw this frame?  Not when the last one came late and the machine
 * hasn't waited since (it's behind), unless the last wasn't drawn either. */
static bool draw_this_frame(GemuDisplay *d) {
    uint32_t now = gemu_host_ms(), since = now - d->last_frame_ms;
    d->last_frame_ms = now;
    unsigned sleeps = gemu_sleeps();
    bool waited = sleeps != d->sleeps_seen;
    d->sleeps_seen = sleeps;
    d->skipped = frame_skip && !d->skipped && !waited &&
                 since >= SKIP_LATE_MS && since <= SKIP_FLUSH_MS;
    return !d->skipped;
}

void gemu_display_render_indexed(GemuDisplay *d, const uint8_t *px, const uint32_t *pal,
                                 unsigned mask, int w, int h) {
    if (!d || !px || !pal) return;
    d->do_take_indexed(d, px, NULL, pal, mask, w, h);
    if (draw_this_frame(d)) d->do_draw(d);
}

void gemu_display_render_indexed_rows(GemuDisplay *d, const uint8_t *const *rows,
                                      const uint32_t *pal, unsigned mask, int w, int h) {
    if (!d || !rows || !pal) return;
    d->do_take_indexed(d, NULL, rows, pal, mask, w, h);
    if (draw_this_frame(d)) d->do_draw(d);
}

#ifdef GEMU_REALMODE
/* Real mode's frames come far later than 18 ms (a NES frame takes 60-70 in
 * Windows 2), so draw_this_frame()'s rule would draw them all: instead, while
 * the machine is behind (it hasn't waited since the last frame), up to
 * BAND_MAX_SKIPS frames in a row go undrawn, and the game runs on faster. */
#define BAND_MAX_SKIPS 2

static bool band_draw_this_frame(GemuDisplay *d) {
    unsigned sleeps = gemu_sleeps();
    bool waited = sleeps != d->sleeps_seen;
    d->sleeps_seen = sleeps;
    if (frame_skip && !waited && d->band_skips < BAND_MAX_SKIPS) {
        d->band_skips++;
        return false;
    }
    d->band_skips = 0;
    return true;
}

bool gemu_display_band_next(GemuDisplay *d) {
    if (!d) return false;
    d->band_skip = !band_draw_this_frame(d);
    return !d->band_skip;
}

void gemu_display_render_band(GemuDisplay *d, const uint8_t *const *rows, const uint32_t *pal,
                              unsigned mask, int w, int h, int y0, int n) {
    if (!d || !rows || !pal || !d->do_take_band) return;
    if (d->band_skip) return;
    d->do_take_band(d, rows, pal, mask, w, h, y0, n);
    d->do_draw(d);
}
#endif

/* ── Polling ─────────────────────────────────────────────────────────────── */

uint32_t gemu_display_poll(GemuDisplay *d) {
    if (d->skipped && gemu_host_ms() - d->last_frame_ms > SKIP_FLUSH_MS) {
        d->skipped = false;
        d->do_draw(d);
    }
    d->held_prev = d->held;
    d->pointer.rel_x = 0;
    d->pointer.rel_y = 0;
    d->pointer.pressed = false;
    d->pointer.right_pressed = false;
    d->held = d->do_poll(d);
    d->last_pressed = d->held & ~d->held_prev;
    if (d->paused != d->paused_title) {
        char title[128];
        gemu_window_title(title, sizeof(title), NULL, d->paused);
        d->do_set_title(d, title);
        d->paused_title = d->paused;
    }
    return d->held;
}

void gemu_display_push_raw(GemuDisplay *d, uint8_t ch) {
    int next = (d->raw_tail + 1) % GEMU_DISPLAY_RAW_QUEUE;
    if (next == d->raw_head) return;         /* full: nobody reads them */
    d->raw_queue[d->raw_tail] = ch;
    d->raw_tail = next;
}

uint32_t gemu_display_pop_raw_key(GemuDisplay *d) {
    if (d->raw_head == d->raw_tail) return 0;
    uint8_t ch = d->raw_queue[d->raw_head];
    d->raw_head = (d->raw_head + 1) % GEMU_DISPLAY_RAW_QUEUE;
    return ch;
}

void gemu_display_set_input(GemuDisplay *d, const GemuDisplayConfig *cfg) {
    if (d->do_set_input) d->do_set_input(d, cfg);
    d->held = d->held_prev = d->last_pressed = 0;       /* the old actions' bits */
}

void gemu_display_set_monitor(GemuDisplay *d, GemuMonitor *mon) {
    d->monitor = mon;
    d->paused = gemu_monitor_is_paused(mon);
    if (d->ui_menus_changed) d->ui_menus_changed(d);    /* Blocks, Input */
}

void gemu_display_set_paused(GemuDisplay *d, bool paused) {
    if (d) d->paused = paused;
}

void gemu_display_reset_input_bindings_ud(void *ud) {
    GemuDisplay *d = ud;
    if (d && d->do_reset_input_bindings) d->do_reset_input_bindings(d);
}

uint32_t gemu_display_last_pressed(const GemuDisplay *d) { return d->last_pressed; }

GemuPointerState gemu_display_get_pointer(const GemuDisplay *d) {
    GemuPointerState none;
    if (d) return d->pointer;
    memset(&none, 0, sizeof none);
    none.x = none.y = -1;
    return none;
}

void gemu_display_wait(GemuDisplay *d) {
    /* what came before this call was handled without the machine seeing it */
    if (d->quit || d->reset || !d->paused) return;
#ifdef GEMU_DOS
    uint32_t t0 = gemu_host_ms();       /* (DOS: a little while - the keys come at the poll) */
    while (gemu_host_ms() - t0 < 10) dos_idle();
#else
    WaitMessage();
#endif
}

bool gemu_display_is_key_held(GemuDisplay *d, const char *name) {
    return d && d->do_is_key_held && d->do_is_key_held(d, name);
}

bool gemu_display_should_quit(const GemuDisplay *d) { return d->quit; }
bool gemu_display_reset_requested(const GemuDisplay *d) { return d->reset; }
void gemu_display_clear_flags(GemuDisplay *d) { d->quit = d->reset = false; }
bool gemu_display_is_paused(const GemuDisplay *d) { return d->paused; }

/* ── Debug menu, monitors ────────────────────────────────────────────────── */

void gemu_display_add_debug_item(GemuDisplay *d, const char *label,
                                 void (*activate)(void *ud), void *ud) {
    int i;
    if (!d || !activate || d->n_debug_items >= GEMU_DISPLAY_MAX_DEBUG_ITEMS) return;
    i = d->n_debug_items++;
    snprintf(d->debug_items[i].label, sizeof(d->debug_items[i].label), "%s", label);
    d->debug_items[i].activate = activate;
    d->debug_items[i].ud = ud;
    if (d->ui_menus_changed) d->ui_menus_changed(d);
}

void gemu_display_set_heads(GemuDisplay *d, const GemuDisplayHead *heads, int n) {
    if (!d) return;
    if (n > GEMU_DISPLAY_MAX_HEADS) n = GEMU_DISPLAY_MAX_HEADS;
    for (int i = 0; i < n; i++) {
        d->heads[i] = heads[i];
        snprintf(d->head_names[i], sizeof(d->head_names[i]), "%s",
                 heads[i].name ? heads[i].name : "Monitor");
        d->heads[i].name = d->head_names[i];
    }
    d->n_heads = n;
    d->head = 0;
    if (d->ui_menus_changed) d->ui_menus_changed(d);
}

int gemu_display_head(const GemuDisplay *d) {
    return d ? d->head : 0;
}

bool gemu_display_head_shown(const GemuDisplay *d, int head) {
    return d && head == d->head;
}

void gemu_display_render_head_rows(GemuDisplay *d, int head, const uint8_t *const *rows,
                                   const uint32_t *pal, unsigned mask, int w, int h) {
    if (d && head == d->head) gemu_display_render_indexed_rows(d, rows, pal, mask, w, h);
}

/* Switch the window to another monitor, keeping its whole-number scale. */
void gemu_display_select_head(GemuDisplay *d, int head) {
    const GemuDisplayHead *h;
    if (!d || head < 0 || head >= d->n_heads || head == d->head) return;
    h = &d->heads[head];
    d->head = head;
    if (d->do_set_geometry)
        d->do_set_geometry(d, h->width, h->height, h->aspect_w, h->aspect_h);
}
