/* The display layer every machine uses: see gemu/gemu_display.h. */
#include "gemu_display_priv.h"
#include "gemu/util.h"
#include "gemu/video_win16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char vm_name[64];
static bool start_paused;
static bool show_menubar = true;
static bool frame_skip = true;

void gemu_set_vm_name(const char *name) { snprintf(vm_name, sizeof(vm_name), "%s", name ? name : ""); }
void gemu_display_set_start_paused(bool on) { start_paused = on; }
void gemu_display_set_show_menubar(bool show) { show_menubar = show; }
bool gemu_display_show_menubar(void) { return show_menubar; }
void gemu_display_set_frame_skip(bool on) { frame_skip = on; }

bool gemu_ini_read(const char *section, const char *key, char *buf, int bufsz) {
    /* (a control character won't do for "not there": Windows trims those) */
    static const char none[] = "<none>";
    GetPrivateProfileString(section, key, none, buf, bufsz, "GEMU.INI");
    return strcmp(buf, none) != 0;
}

bool gemu_ini_write(const char *section, const char *key, const char *value) {
    return WritePrivateProfileString(section, key, value, "GEMU.INI") != 0;
}

/* ── Input bindings (gemu_display_priv.h) ────────────────────────────────── */

void gemu_input_set_init(GemuInputSet *s, const GemuDisplayConfig *cfg) {
    memset(s, 0, sizeof(*s));
    if (!cfg->actions || cfg->n_actions <= 0) return;
    s->actions = cfg->actions;
    s->n_actions = cfg->n_actions;
    s->ini_section = cfg->ini_section;
}

int gemu_input_page_count(const GemuInputSet *s) { return s->n_actions && s->ini_section ? 1 : 0; }

void gemu_input_page_label(const GemuInputSet *s, int page, char *buf, size_t len) {
    (void)page;
    snprintf(buf, len, "%s", s->ini_section);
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

/* ── Window titles ───────────────────────────────────────────────────────── */

void gemu_window_title(char *buf, size_t len, const char *role, bool paused) {
    snprintf(buf, len, "GEMU%s%s%s%s%s%s",
             vm_name[0] ? " (" : "", vm_name, vm_name[0] ? ")" : "",
             role ? " - " : "", role ? role : "",
             paused ? " [Paused]" : "");
}

GemuDisplay *gemu_display_create(GemuDisplayType type, const GemuDisplayConfig *cfg) {
    GemuDisplay *d = type == GEMU_DISPLAY_WIN16 ? gemu_display_win16_create(cfg) : NULL;
    if (d) d->paused = start_paused;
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
    d->do_take_indexed(d, px, pal, mask, w, h);
    if (draw_this_frame(d)) d->do_draw(d);
}

/* ── Polling ─────────────────────────────────────────────────────────────── */

uint32_t gemu_display_poll(GemuDisplay *d) {
    if (d->skipped && gemu_host_ms() - d->last_frame_ms > SKIP_FLUSH_MS) {
        d->skipped = false;
        d->do_draw(d);
    }
    d->held_prev = d->held;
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

uint32_t gemu_display_last_pressed(const GemuDisplay *d) { return d->last_pressed; }

void gemu_display_wait(GemuDisplay *d) {
    /* what came before this call was handled without the machine seeing it */
    if (d->quit || d->reset || !d->paused) return;
    WaitMessage();
}

bool gemu_display_should_quit(const GemuDisplay *d) { return d->quit; }
bool gemu_display_reset_requested(const GemuDisplay *d) { return d->reset; }
void gemu_display_clear_flags(GemuDisplay *d) { d->quit = d->reset = false; }
bool gemu_display_is_paused(const GemuDisplay *d) { return d->paused; }
