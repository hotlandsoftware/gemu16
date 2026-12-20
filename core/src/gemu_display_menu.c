/*
 * The standard window menu bar, the same for every machine:
 *
 *   Machine  Pause, Reset, Screenshot, Quit
 *   Blocks   Add drive... (drive bays), then one submenu per media device:
 *            Change..., Eject (and Remove drive, a bay's drive)
 *   Input    Add device... (from a list), one submenu per input port (what's
 *            in it; change it, unplug it), one entry per input device (its
 *            keys), reset bindings
 *   Debug    the machine's tools (machines that have some)
 *   View     which monitor to show (machines with several)
 *   Help     About GEMU
 *
 * (GEMU's others - Hex Editor, Netplay - come with what they work on.)
 * Actions go through the machine's monitor, so the menus do exactly what
 * the equivalent monitor command does, as GEMU's.
 */
#include "gemu_display_priv.h"
#include "gemu/console.h"
#include "gemu/gemu.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/* A command, at once (the machine is between frames): what it says, if
 * anything, is what went wrong. */
static void run(GemuDisplay *d, const char *cmd) {
    static char out[512];
    gemu_monitor_run_captured(d->monitor, cmd, out, sizeof(out));
    if (out[0] && d->ui_message) d->ui_message(d, out);
}

static bool is_paused(void *ud, int arg) {
    (void)arg;
    return gemu_monitor_is_paused(((GemuDisplay *)ud)->monitor);
}

static void toggle_pause(void *ud, int arg) {
    (void)arg;
    GemuDisplay *d = ud;
    gemu_monitor_enqueue_command(d->monitor, gemu_monitor_is_paused(d->monitor) ? "cont" : "stop");
}

static void do_reset(void *ud, int arg) {
    (void)arg;
    GemuDisplay *d = ud;
    if (d->monitor) gemu_monitor_enqueue_command(d->monitor, "system_reset");
    else            d->reset = true;
}

#ifndef GEMU_LITE         /* (GEMU Lite: no screenshots - core/src/lite.c) */
/* gemu-YYYYMMDD-HHMMSS.png, as GEMU's - but DOS's 8.3 names won't have
 * that: GMMDDHHx.png, the hour and a letter for each in it. */
static void do_screenshot(void *ud, int arg) {
    (void)arg;
    GemuDisplay *d = ud;
    char cmd[64], name[16];
    time_t t = time(NULL);
    strftime(name, sizeof(name), "G%m%d%H", localtime(&t));
    for (char c = 'A'; c <= 'Z'; c++) {
        char path[16];
        snprintf(path, sizeof(path), "%s%c.png", name, c);
        FILE *f = fopen(path, "rb");
        if (f) { fclose(f); continue; }
        snprintf(cmd, sizeof(cmd), "screendump %s", path);
        run(d, cmd);
        return;
    }
}
#endif

static void do_quit(void *ud, int arg) {
    (void)arg;
    ((GemuDisplay *)ud)->quit = true;
}

/* ── Blocks ──────────────────────────────────────────────────────────────── */

static const GemuMediaDevice *media(GemuDisplay *d, int i) {
    return gemu_monitor_media_get(d->monitor, i);
}

static void drive_change(void *ud, int i) {
    GemuDisplay *d = ud;
    const GemuMediaDevice *dev = media(d, i);
    char title[64], path[260], cmd[300];
    if (!dev) return;
    snprintf(title, sizeof(title), "Insert media into %s", dev->name);
    if (!d->ui_choose_file(d, title, path, sizeof(path))) return;
    snprintf(cmd, sizeof(cmd), "change %s \"%s\"", dev->name, path);
    run(d, cmd);
}

static void drive_eject(void *ud, int i) {
    GemuDisplay *d = ud;
    const GemuMediaDevice *dev = media(d, i);
    char cmd[96];
    if (!dev) return;
    snprintf(cmd, sizeof(cmd), "eject %s", dev->name);
    run(d, cmd);
}

static bool drive_has_media(void *ud, int i) {
    const GemuMediaDevice *dev = media(ud, i);
    return dev && dev->file[0] != 0;
}

static const char *base_name(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':') b = p + 1;
    return b;
}

/* ── Input ports ─────────────────────────────────────────────────────────────
 * Plugging in from lists: Input > Add device... has every device the
 * machine's ports take, and for one that fits several asks which; a port's
 * Plug in... only what that port takes.  Blocks > Add drive... is the same
 * for the drive bays (storage ports).  Plugging in and out is device_add /
 * device_del, as typed at the monitor. */

#define MAX_INPUT_DEVICES 16

static int n_ports(GemuDisplay *d) { return gemu_monitor_input_port_count(d->monitor); }
static const GemuInputPort *port(GemuDisplay *d, int i) {
    return gemu_monitor_input_port_get(d->monitor, i);
}

static void plug_into(GemuDisplay *d, int i, const char *driver) {
    const GemuInputPort *p = port(d, i);
    char cmd[128];
    if (!p || strcasecmp(p->driver, driver) == 0) return;   /* already in */
    if (p->driver[0]) {         /* something else is in it: out first */
        snprintf(cmd, sizeof(cmd), "device_del %s", p->id[0] ? p->id : p->name);
        run(d, cmd);
    }
    snprintf(cmd, sizeof(cmd), "device_add %s,bus=%s", driver, p->name);
    run(d, cmd);
}

static bool port_takes(const GemuInputPort *p, const char *driver) {
    for (const GemuDevDesc *c = p->drivers; c->name; c++)
        if (strcmp(c->name, driver) == 0) return true;
    return false;
}

static const char *port_label(const GemuInputPort *p) { return p->label ? p->label : p->name; }

/* arg: the port, or -1 for any of the kind (input ports, or drive bays:
 * storage) */
static void pick(GemuDisplay *d, int arg, bool storage) {
    const char *names[MAX_INPUT_DEVICES], *items[MAX_INPUT_DEVICES];
    int n = 0, sel = 0;
    for (int i = 0; i < n_ports(d); i++) {
        if (arg >= 0 && i != arg) continue;
        if (arg < 0 && port(d, i)->storage != storage) continue;
        for (const GemuDevDesc *c = port(d, i)->drivers; c->name; c++) {
            bool seen = false;
            for (int k = 0; k < n && !seen; k++) seen = strcmp(names[k], c->name) == 0;
            if (seen || n == MAX_INPUT_DEVICES) continue;
            if (arg >= 0 && strcmp(port(d, i)->driver, c->name) == 0) sel = n;
            names[n] = c->name;
            items[n++] = c->desc;
        }
    }
    if (n == 0) return;
    char prompt[120];
    const char *title = storage ? "Add drive" : "Add device";
    if (arg >= 0)    snprintf(prompt, sizeof(prompt), "Plug which device into %s?", port_label(port(d, arg)));
    else if (storage) snprintf(prompt, sizeof(prompt), "Add which drive?");
    else             snprintf(prompt, sizeof(prompt), "Plug in which device?");
    int picked = d->ui_choose_item(d, title, prompt, arg >= 0 ? "Plug in" : "Add", items, n, sel);
    if (picked < 0) return;
    const char *driver = names[picked];
    if (arg >= 0) { plug_into(d, arg, driver); return; }

    /* the ports it fits; one alone: straight in */
    static char text[GEMU_DISPLAY_MAX_PORTS][96];
    int at[GEMU_DISPLAY_MAX_PORTS];
    n = 0;
    sel = -1;
    for (int i = 0; i < n_ports(d) && n < GEMU_DISPLAY_MAX_PORTS; i++) {
        const GemuInputPort *p = port(d, i);
        if (p->storage != storage || !port_takes(p, driver)) continue;
        snprintf(text[n], sizeof(text[n]), "%s: %s", port_label(p), p->driver[0] ? p->driver : "(empty)");
        if (!p->driver[0] && sel < 0) sel = n;
        items[n] = text[n];
        at[n++] = i;
    }
    picked = 0;
    if (n > 1) {
        snprintf(prompt, sizeof(prompt), storage ? "Put the %s in which bay?"
                                                 : "Plug %s into which port?", driver);
        picked = d->ui_choose_item(d, title, prompt, "Plug in", items, n, sel < 0 ? 0 : sel);
    }
    if (picked >= 0) plug_into(d, at[picked], driver);
}

/* Input > Add device... (arg -1) and a port's Plug in... (arg: the port) */
static void pick_device(void *ud, int arg) { pick(ud, arg, false); }
/* Blocks > Add drive... */
static void pick_drive(void *ud, int arg) { (void)arg; pick(ud, -1, true); }

/* The drive bay whose drive is the media slot `name`, or -1. */
static int media_bay(GemuDisplay *d, const char *name) {
    for (int i = 0; i < n_ports(d); i++) {
        const GemuInputPort *p = port(d, i);
        if (p->storage && p->media && strcmp(p->media, name) == 0) return i;
    }
    return -1;
}

static void port_unplug(void *ud, int arg) {
    GemuDisplay *d = ud;
    const GemuInputPort *p = port(d, arg);
    char cmd[128];
    if (!p || !p->driver[0]) return;
    snprintf(cmd, sizeof(cmd), "device_del %s", p->id[0] ? p->id : p->name);
    run(d, cmd);
}

static bool port_not_empty(void *ud, int arg) { return port(ud, arg)->driver[0] != 0; }

/* The bindings page of what's in port i: the page named as its driver, the
 * same count in (a second nes-controller's is "nes-controller (2)", as the
 * page labels number them); -1 when it has none. */
static int port_page(GemuDisplay *d, int i) {
    const char *driver = port(d, i)->driver;
    char want[64], label[64];
    int nth = 1;
    if (!driver[0] || !d->ui_input_pages) return -1;
    for (int j = 0; j < i; j++)
        if (strcmp(port(d, j)->driver, driver) == 0) nth++;
    if (nth > 1) snprintf(want, sizeof(want), "%s (%d)", driver, nth);
    else         snprintf(want, sizeof(want), "%s", driver);
    int n = d->ui_input_pages(d);
    for (int k = 0; k < n; k++) {
        d->ui_input_page_label(d, k, label, sizeof(label));
        if (strcmp(label, want) == 0) return k;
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
    for (int i = 0; i < n_ports(d); i++) {
        const GemuInputPort *p = port(d, i);
        char label[96];
        if (p->storage) continue;                  /* (Blocks: Add drive...) */
        snprintf(label, sizeof(label), "%s: %s", port_label(p), p->driver[0] ? p->driver : "(empty)");
        GemuMenu *sub = gemu_menu_add_submenu(input, label);
        gemu_menu_add(sub, GEMU_MENU_ACTION, p->driver[0] ? "Change device..." : "Plug in...",
                      pick_device, d, i);
        if (page_of_port[i] >= 0)
            gemu_menu_add(sub, GEMU_MENU_ACTION, "Controls...", input_config, d, page_of_port[i]);
        it = gemu_menu_add(sub, GEMU_MENU_ACTION, "Unplug", port_unplug, d, i);
        if (it) it->enabled = port_not_empty;
    }
}

/* ── Debug / View ────────────────────────────────────────────────────────── */

static void debug_item(void *ud, int i) {
    GemuDisplay *d = ud;
    d->debug_items[i].activate(d->debug_items[i].ud);
}

static bool head_is(void *ud, int head) {
    return gemu_display_head(ud) == head;
}

static void select_head(void *ud, int head) {
    gemu_display_select_head(ud, head);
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
#ifdef GEMU_LITE
    return "GEMU Lite " GEMU_VERSION_STR " - Generic EMUlator\n"
           "\n"
           "Emulating everything in existence!\n"
           "(Real Mode: no monitor, save states or screenshots)\n"
           "\n"
           "Build date: " __DATE__;
#else
    return "GEMU " GEMU_VERSION_STR " - Generic EMUlator\n"
           "\n"
           "Emulating everything in existence!\n"
           "\n"
           "Build date: " __DATE__;
#endif
}

GemuMenu *gemu_display_build_menubar(GemuDisplay *d) {
    GemuMenu *bar = gemu_menu_new("");
    GemuMenuItem *it;

    GemuMenu *m = gemu_menu_add_submenu(bar, "Machine");
    it = gemu_menu_add(m, GEMU_MENU_CHECK, "Pause", toggle_pause, d, 0);
    if (it) it->checked = is_paused;
    gemu_menu_add(m, GEMU_MENU_ACTION, "Reset", do_reset, d, 0);
#ifndef GEMU_LITE
    gemu_menu_add(m, GEMU_MENU_ACTION, "Screenshot", do_screenshot, d, 0);
#endif
    gemu_menu_add_separator(m);
    gemu_menu_add(m, GEMU_MENU_ACTION, "Quit", do_quit, d, 0);

    int n_media = gemu_monitor_media_count(d->monitor);
    bool bays = false;
    int n_input_ports = 0;                         /* the input ports (not drive bays) */
    for (int i = 0; i < n_ports(d); i++) {
        if (port(d, i)->storage) bays = true;
        else n_input_ports++;
    }
    if (n_media > 0 || bays) {
        GemuMenu *drives = gemu_menu_add_submenu(bar, "Blocks");
        if (bays) {
            gemu_menu_add(drives, GEMU_MENU_ACTION, "Add drive...", pick_drive, d, -1);
            if (n_media > 0) gemu_menu_add_separator(drives);
        }
        for (int i = 0; i < n_media; i++) {
            int bay = media_bay(d, media(d, i)->name);
            const GemuInputPort *b = bay >= 0 ? port(d, bay) : NULL;
            char label[96];
            if (b && !b->driver[0]) continue;      /* its bay is empty: no drive */
            snprintf(label, sizeof(label), "%s: %s", media(d, i)->name,
                     media(d, i)->file[0] ? base_name(media(d, i)->file) : "(empty)");
            GemuMenu *sub = gemu_menu_add_submenu(drives, label);
            gemu_menu_add(sub, GEMU_MENU_ACTION, "Change...", drive_change, d, i);
            it = gemu_menu_add(sub, GEMU_MENU_ACTION, "Eject", drive_eject, d, i);
            if (it) it->enabled = drive_has_media;
            if (b) {
                gemu_menu_add_separator(sub);
                gemu_menu_add(sub, GEMU_MENU_ACTION, "Remove drive", port_unplug, d, bay);
            }
        }
    }

    /* Input: the ports, then one entry per input device not in one ("Other:
     * NAME" below the ports); no menu at all when the machine has neither
     * input ports nor keys to rebind. */
    int n_inputs = d->ui_input_pages ? d->ui_input_pages(d) : 0;
    if (n_inputs > 0 || n_input_ports > 0) {
        GemuMenu *input = gemu_menu_add_submenu(bar, "Input");
        int page_of_port[GEMU_DISPLAY_MAX_PORTS];
        uint32_t in_port = 0;                   /* pages that are in a port's submenu */
        for (int i = 0; i < n_ports(d) && i < GEMU_DISPLAY_MAX_PORTS; i++) {
            page_of_port[i] = port(d, i)->storage ? -1 : port_page(d, i);
            if (page_of_port[i] >= 0) in_port |= 1UL << page_of_port[i];
        }
        if (n_input_ports > 0)
            add_port_menus(d, input, page_of_port);   /* the "Other: NAME"s follow, no divider */
        for (int i = 0; i < n_inputs; i++) {
            char page[96], label[104];
            if (in_port >> i & 1) continue;
            d->ui_input_page_label(d, i, page, sizeof(page));
            /* beside the ports' "Keyboard: keyboard", these as "Other: atari400" */
            snprintf(label, sizeof(label), "%s%s", n_input_ports > 0 ? "Other: " : "", page);
            gemu_menu_add(input, GEMU_MENU_ACTION, label, input_config, d, i);
        }
        gemu_menu_add_separator(input);
        gemu_menu_add(input, GEMU_MENU_ACTION, "Reset bindings to defaults", reset_bindings, d, 0);
    }

    if (d->n_debug_items) {
        GemuMenu *debug = gemu_menu_add_submenu(bar, "Debug");
        for (int i = 0; i < d->n_debug_items; i++)
            gemu_menu_add(debug, GEMU_MENU_ACTION, d->debug_items[i].label, debug_item, d, i);
    }

    /* View: which monitor the window shows, on machines with several */
    if (d->n_heads > 1) {
        GemuMenu *view = gemu_menu_add_submenu(bar, "View");
        for (int i = 0; i < d->n_heads; i++) {
            it = gemu_menu_add(view, GEMU_MENU_RADIO, d->heads[i].name, select_head, d, i);
            if (!it) continue;
            it->checked = head_is;
            if (i < 9) snprintf(it->shortcut, sizeof(it->shortcut), "Ctrl+Alt+%d", i + 1);
        }
    }

    if (d->ui_about) {
        GemuMenu *help = gemu_menu_add_submenu(bar, "Help");
        gemu_menu_add(help, GEMU_MENU_ACTION, "About GEMU", about, d, 0);
    }
    return bar;
}
