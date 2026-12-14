/*
 * The standard window menu bar, the same for every machine:
 *
 *   Machine  Pause, Reset, Quit
 *   Input    one entry per input device (its keys), reset bindings
 *   Help     About GEMU
 *
 * (GEMU's others - Blocks, Debug, View, Netplay, and the ports in Input -
 * come with what they work on.)
 */
#include "gemu_display_priv.h"
#include "gemu/gemu.h"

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

    /* Input: no menu at all when the machine has no keys to rebind. */
    int n_inputs = d->ui_input_pages ? d->ui_input_pages(d) : 0;
    if (n_inputs > 0) {
        GemuMenu *input = gemu_menu_add_submenu(bar, "Input");
        for (int i = 0; i < n_inputs; i++) {
            char label[96];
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
