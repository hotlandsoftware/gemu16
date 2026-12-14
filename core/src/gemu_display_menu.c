/*
 * The standard window menu bar, the same for every machine:
 *
 *   Machine  Pause, Reset, Quit
 *   Blocks   one submenu per media device: Change..., Eject
 *   Input    Add device... (from a list), one submenu per input port (what's
 *            in it; change it, unplug it), one entry per input device (its
 *            keys), reset bindings
 *   Help     About GEMU
 *
 * (GEMU's others - Debug, View, Netplay - come with what they work on.)
 */
#include "gemu_display_priv.h"
#include "gemu/console.h"
#include "gemu/gemu.h"
#include <stdio.h>
#include <string.h>

static bool is_paused(void *ud, int arg) {
    (void)arg;
    return ((GemuDisplay *)ud)->paused;
}

static void toggle_pause(void *ud, int arg) {
    (void)arg;
    GemuDisplay *d = ud;
    d->paused = !d->paused;
}

static void do_reset(void *ud, int arg) {
    (void)arg;
    ((GemuDisplay *)ud)->reset = true;
}

static void do_quit(void *ud, int arg) {
    (void)arg;
    ((GemuDisplay *)ud)->quit = true;
}

/* ── Blocks ──────────────────────────────────────────────────────────────── */

static void drive_change(void *ud, int i) {
    GemuDisplay *d = ud;
    GemuMediaDevice *dev = &d->media[i];
    char title[64], path[260];
    snprintf(title, sizeof(title), "Insert media into %s", dev->name);
    if (!d->ui_choose_file(d, title, path, sizeof(path))) return;
    if (dev->change(dev->ud, path)) snprintf(dev->file, sizeof(dev->file), "%s", path);
    else                            gemu_console_show();
}

static void drive_eject(void *ud, int i) {
    GemuMediaDevice *dev = &((GemuDisplay *)ud)->media[i];
    dev->eject(dev->ud);
    dev->file[0] = 0;
}

static bool drive_has_media(void *ud, int i) { return ((GemuDisplay *)ud)->media[i].file[0] != 0; }

static const char *base_name(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':') b = p + 1;
    return b;
}

/* ── Input ports ─────────────────────────────────────────────────────────────
 * Plugging in from lists: Input > Add device... has every device the
 * machine's ports take, and for one that fits several asks which; a port's
 * Plug in... only what that port takes. */

#define MAX_INPUT_DEVICES 16

static void plug_into(GemuInputPort *p, const char *driver) {
    if (strcmp(p->driver, driver) == 0) return;         /* already in */
    p->plug(p->ud, p->arg, driver);
    snprintf(p->driver, sizeof(p->driver), "%s", driver);
}

static bool port_takes(const GemuInputPort *p, const char *driver) {
    for (const GemuDevDesc *c = p->drivers; c->name; c++)
        if (strcmp(c->name, driver) == 0) return true;
    return false;
}

/* arg: the port, or -1 for any */
static void pick_device(void *ud, int arg) {
    GemuDisplay *d = ud;
    const char *names[MAX_INPUT_DEVICES], *items[MAX_INPUT_DEVICES];
    int n = 0, sel = 0;
    for (int i = 0; i < d->n_ports; i++) {
        if (arg >= 0 && i != arg) continue;
        for (const GemuDevDesc *c = d->ports[i].drivers; c->name; c++) {
            bool seen = false;
            for (int k = 0; k < n && !seen; k++) seen = strcmp(names[k], c->name) == 0;
            if (seen || n == MAX_INPUT_DEVICES) continue;
            if (arg >= 0 && strcmp(d->ports[i].driver, c->name) == 0) sel = n;
            names[n] = c->name;
            items[n++] = c->desc;
        }
    }
    char prompt[120];
    if (arg >= 0) snprintf(prompt, sizeof(prompt), "Plug which device into %s?", d->ports[arg].label);
    else          snprintf(prompt, sizeof(prompt), "Plug in which device?");
    int picked = d->ui_choose_item(d, "Add device", prompt, arg >= 0 ? "Plug in" : "Add", items, n, sel);
    if (picked < 0) return;
    const char *driver = names[picked];
    if (arg >= 0) { plug_into(&d->ports[arg], driver); return; }

    /* the ports it fits; one alone: straight in */
    static char text[GEMU_DISPLAY_MAX_PORTS][96];
    int at[GEMU_DISPLAY_MAX_PORTS];
    n = 0;
    sel = -1;
    for (int i = 0; i < d->n_ports; i++) {
        const GemuInputPort *p = &d->ports[i];
        if (!port_takes(p, driver)) continue;
        snprintf(text[n], sizeof(text[n]), "%s: %s", p->label, p->driver[0] ? p->driver : "(empty)");
        if (!p->driver[0] && sel < 0) sel = n;
        items[n] = text[n];
        at[n++] = i;
    }
    picked = 0;
    if (n > 1) {
        snprintf(prompt, sizeof(prompt), "Plug %s into which port?", driver);
        picked = d->ui_choose_item(d, "Add device", prompt, "Plug in", items, n, sel < 0 ? 0 : sel);
    }
    if (picked >= 0) plug_into(&d->ports[at[picked]], driver);
}

static void port_unplug(void *ud, int arg) {
    GemuInputPort *p = &((GemuDisplay *)ud)->ports[arg];
    p->plug(p->ud, p->arg, NULL);
    p->driver[0] = 0;
}

static bool port_not_empty(void *ud, int arg) { return ((GemuDisplay *)ud)->ports[arg].driver[0] != 0; }

/* The bindings page of what's in port i: the page named as its driver, the
 * same count in (a second nes-controller's is "nes-controller (2)", as the
 * page labels number them); -1 when it has none. */
static int port_page(GemuDisplay *d, int port) {
    const char *driver = d->ports[port].driver;
    char want[64], label[64];
    int nth = 1;
    if (!driver[0] || !d->ui_input_pages) return -1;
    for (int j = 0; j < port; j++)
        if (strcmp(d->ports[j].driver, driver) == 0) nth++;
    if (nth > 1) snprintf(want, sizeof(want), "%s (%d)", driver, nth);
    else         snprintf(want, sizeof(want), "%s", driver);
    int n = d->ui_input_pages(d);
    for (int i = 0; i < n; i++) {
        d->ui_input_page_label(d, i, label, sizeof(label));
        if (strcmp(label, want) == 0) return i;
    }
    return -1;
}

static void input_config(void *ud, int page);

/* Add device..., then one submenu per port (its title says what's in it):
 * Plug in... (or Change device...), Controls... (its bindings, when it has
 * some) and Unplug.  page_of_port[i]: the page Controls... opens. */
static void add_port_menus(GemuDisplay *d, GemuMenu *input, const int *page_of_port) {
    GemuMenuItem *it;
    gemu_menu_add(input, GEMU_MENU_ACTION, "Add device...", pick_device, d, -1);
    gemu_menu_add_separator(input);
    for (int i = 0; i < d->n_ports; i++) {
        const GemuInputPort *p = &d->ports[i];
        char label[96];
        snprintf(label, sizeof(label), "%s: %s", p->label, p->driver[0] ? p->driver : "(empty)");
        GemuMenu *sub = gemu_menu_add_submenu(input, label);
        gemu_menu_add(sub, GEMU_MENU_ACTION, p->driver[0] ? "Change device..." : "Plug in...",
                      pick_device, d, i);
        if (page_of_port[i] >= 0)
            gemu_menu_add(sub, GEMU_MENU_ACTION, "Controls...", input_config, d, page_of_port[i]);
        it = gemu_menu_add(sub, GEMU_MENU_ACTION, "Unplug", port_unplug, d, i);
        if (it) it->enabled = port_not_empty;
    }
}

/* ── Input / Help ────────────────────────────────────────────────────────── */

static void input_config(void *ud, int page) {
    GemuDisplay *d = ud;
    d->ui_input_config(d, page);
}

static void reset_bindings(void *ud, int arg) {
    (void)arg;
    GemuDisplay *d = ud;
    d->do_reset_input_bindings(d);
}

static void about(void *ud, int arg) {
    (void)arg;
    GemuDisplay *d = ud;
    d->ui_about(d);
}

const char *gemu_display_about_text(void) {
    return "GEMU " GEMU_VERSION_STR " - Generic EMUlator\n"
           "\n"
           "Emulating everything in existence!\n"
           "\n"
           "Build date: " __DATE__;
}

GemuMenu *gemu_display_build_menubar(GemuDisplay *d) {
    GemuMenu *bar = gemu_menu_new("");
    GemuMenuItem *it;

    GemuMenu *m = gemu_menu_add_submenu(bar, "Machine");
    it = gemu_menu_add(m, GEMU_MENU_CHECK, "Pause", toggle_pause, d, 0);
    if (it) it->checked = is_paused;
    gemu_menu_add(m, GEMU_MENU_ACTION, "Reset", do_reset, d, 0);
    gemu_menu_add_separator(m);
    gemu_menu_add(m, GEMU_MENU_ACTION, "Quit", do_quit, d, 0);

    if (d->n_media > 0) {
        GemuMenu *drives = gemu_menu_add_submenu(bar, "Blocks");
        for (int i = 0; i < d->n_media; i++) {
            char label[96];
            snprintf(label, sizeof(label), "%s: %s", d->media[i].name,
                     d->media[i].file[0] ? base_name(d->media[i].file) : "(empty)");
            GemuMenu *sub = gemu_menu_add_submenu(drives, label);
            gemu_menu_add(sub, GEMU_MENU_ACTION, "Change...", drive_change, d, i);
            it = gemu_menu_add(sub, GEMU_MENU_ACTION, "Eject", drive_eject, d, i);
            if (it) it->enabled = drive_has_media;
        }
    }

    /* Input: the ports, then one entry per input device not in one; no menu
     * at all when the machine has neither ports nor keys to rebind. */
    int n_inputs = d->ui_input_pages ? d->ui_input_pages(d) : 0;
    if (n_inputs > 0 || d->n_ports > 0) {
        GemuMenu *input = gemu_menu_add_submenu(bar, "Input");
        int page_of_port[GEMU_DISPLAY_MAX_PORTS];
        uint32_t in_port = 0;                   /* pages that are in a port's submenu */
        for (int i = 0; i < d->n_ports; i++) {
            page_of_port[i] = port_page(d, i);
            if (page_of_port[i] >= 0) in_port |= 1UL << page_of_port[i];
        }
        int n_rest = 0;
        for (int i = 0; i < n_inputs; i++)
            if (!(in_port >> i & 1)) n_rest++;
        if (d->n_ports > 0) {
            add_port_menus(d, input, page_of_port);
            if (n_rest > 0) gemu_menu_add_separator(input);
        }
        for (int i = 0; i < n_inputs; i++) {
            char label[96];
            if (in_port >> i & 1) continue;
            d->ui_input_page_label(d, i, label, sizeof(label));
            gemu_menu_add(input, GEMU_MENU_ACTION, label, input_config, d, i);
        }
        gemu_menu_add_separator(input);
        gemu_menu_add(input, GEMU_MENU_ACTION, "Reset bindings to defaults", reset_bindings, d, 0);
    }

    if (d->ui_about) {
        GemuMenu *help = gemu_menu_add_submenu(bar, "Help");
        gemu_menu_add(help, GEMU_MENU_ACTION, "About GEMU", about, d, 0);
    }
    return bar;
}
