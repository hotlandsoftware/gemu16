/*
 * usage.c - the usage text and machine tables (gemu/args.h): GEMU's, from
 * args.c, here on their own so that GEMU.EXE, the launcher, which prints
 * them but parses no machine's options, needn't link args.c and what it
 * uses (drives, the monitor, the display) - in Windows 3.0's real mode
 * the launcher's code is in memory beside the core it starts.
 */
#include "gemu/args.h"
#include "gemu/console.h"
#include "gemu/gemu.h"
#include <string.h>

void gemu_print_table(const char *heading, const GemuDevDesc *devs, int n) {
    int maxw = 0;
    for (int i = 0; i < n; i++) {
        int w = (int)strlen(devs[i].name);
        if (w > maxw) maxw = w;
    }
    gemu_out("%s:\n", heading);
    for (int i = 0; i < n; i++)
        gemu_out("  %-*s  %s\n", maxw, devs[i].name, devs[i].desc);
}

/* ── Usage ────────────────────────────────────────────────────────────────── */

/* The general usage text: GEMU.EXE (the launcher) and every core print it. */
void gemu_print_usage(const char *prog) {
    gemu_out("GEMU v" GEMU_VERSION_STR " - Generic EMUlator\n"
             "Usage: %s -M <machine> [options] [rom]\n\n", prog);

#define OPT(name, desc) gemu_out("  %-20s %s\n", name, desc)
    gemu_out("Standard options:\n");
    OPT("-M <machine>",      "Select emulated machine (use -M ? to list all)");
    OPT("-rom FILE",         "Load ROM image");
    OPT("-display <type>",   "Display backend (use -display ? to list)");
    OPT("-scale N",          "Window scale factor");
    OPT("-D FILE",           "Write messages to FILE");
#ifdef GEMU_LITE
    OPT("--disable-warnings", "Don't show the Real Mode warning");
#else
    OPT("--disable-warnings", "Don't show start-up warnings");
#endif
    OPT("-h, -help",         "Show this help");
#undef OPT

    gemu_out("\nUse '-M ?' to list all available machines.\n"
             "Use '-M <machine> -h' for machine-specific options and examples.\n");
}
