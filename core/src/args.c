#include "gemu/args.h"
#include "gemu/console.h"
#include "gemu/gemu.h"
#include "gemu/gemu_display.h"
#include "gemu/drive.h"
#ifdef GEMU_DOS
#include "gemu/keys.h"
#endif
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Display backend table ───────────────────────────────────────────────── */

typedef struct { GemuDisplayType type; const char *name; const char *desc; } DispEntry;

static const DispEntry display_table[] = {
#ifdef GEMU_DOS
    { GEMU_DISPLAY_WIN16, "vga", "The whole screen, VGA; the menus on Esc (the default)" },
#else
    { GEMU_DISPLAY_WIN16, "win16", "Native Windows 3.1 window with menu bar (the default)" },
#endif
};
#define N_DISPLAYS (int)(sizeof(display_table) / sizeof(display_table[0]))

/* ── Help / listing helpers ──────────────────────────────────────────────── */

static void print_usage(const GemuArgsDef *def) {
    gemu_out("GEMU v" GEMU_VERSION_STR " - Generic EMUlator\n"
             "Usage: %s -M <machine> [options] [rom]\n\n"
             "Options:\n", def->prog);
    if (def->n_machines > 0)
        gemu_out("  %-16s Machine type      (use -M ? to list)\n", "-M TYPE");
    if (def->n_cpus > 0)
        gemu_out("  %-16s CPU model         (use -cpu ? to list)\n", "-cpu TYPE");
    if (def->n_vgas > 0)
        gemu_out("  %-16s Video chip        (use -vga ? to list)\n", "-vga TYPE");
    gemu_out("  %-16s Execution engine  (use -accel ? to list)\n", "-accel TYPE");
    gemu_out("  %-16s Display backend   (use -display ? to list)\n", "-display TYPE");
    gemu_out("  %-16s   show-menubar=on|off (default on)\n", "  [,OPTION...]");
#ifdef GEMU_DOS
    gemu_out("  %-16s   menu-key=KEY (default Escape; Ctrl+Alt+M always)\n", "");
#endif
    gemu_out("  %-16s Window scale factor\n", "-scale N");
    gemu_out("  %-16s Draw every frame, even when running behind\n", "--no-frame-skips");
    if (def->block_devices) {
        gemu_out("  %-16s Block device, QEMU syntax (file=,if=,bus=,unit=,index=,\n"
                 "  %-16s media=disk|cdrom,readonly=,snapshot=,format=raw,id=)\n", "-drive OPTS", "");
        gemu_out("  %-16s IDE disks (= -drive file=FILE,index=0..3,media=disk)\n", "-hda..-hdd FILE");
        gemu_out("  %-16s CD-ROM (= -drive file=FILE,index=2,media=cdrom)\n", "-cdrom FILE");
        gemu_out("  %-16s Floppies (= -drive file=FILE,index=0..1,if=floppy)\n", "-fda/-fdb FILE");
        gemu_out("  %-16s Discard all disk writes on exit (snapshot=on everywhere)\n", "-snapshot");
        gemu_out("  %-16s Leave out the machine's default drives (QEMU syntax)\n", "-nodefaults");
    }
    gemu_out("  %-16s Pause/halt instead of exiting on monitor shutdown\n", "-no-shutdown");
    gemu_out("  %-16s Start paused; \"cont\" runs, \"step N\" runs N instructions\n", "-S");
    gemu_out("  %-16s Name the VM: window title becomes \"GEMU (NAME)\"\n", "-name NAME");
    gemu_out("  %-16s Monitor: stdio | vc | none (use -monitor ? for details)\n", "-monitor SPEC");
    gemu_out("  %-16s Write messages to FILE\n", "-D FILE");
    gemu_out("  %-16s Show this help\n", "-h, -help");
    if (def->extra_help && def->extra_help[0])
        gemu_out("%s", def->extra_help);
}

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

static void list_devices(const char *kind, const GemuDevDesc *devs, int n) {
    char heading[64];
    snprintf(heading, sizeof(heading), "Available %s", kind);
    gemu_print_table(heading, devs, n);
}

static void list_displays(unsigned mask) {
    /* Build a temporary table of only the supported entries */
    GemuDevDesc tmp[N_DISPLAYS];
    int n = 0;
    for (int i = 0; i < N_DISPLAYS; i++)
        if (mask & GEMU_DISP_F(display_table[i].type)) {
            tmp[n].name = display_table[i].name;
            tmp[n++].desc = display_table[i].desc;
        }
    gemu_print_table("Available display backends", tmp, n);
}

static void split_machine_spec(const char *spec, char *machine, size_t machine_sz,
                               const char **opts) {
    const char *comma = strchr(spec, ',');
    size_t len = comma ? (size_t)(comma - spec) : strlen(spec);
    if (len >= machine_sz) len = machine_sz - 1;
    memcpy(machine, spec, len);
    machine[len] = '\0';
    *opts = comma ? comma + 1 : NULL;
}

/* ── Validation helpers ──────────────────────────────────────────────────── */

static bool is_help(const char *s) {
    return strcmp(s, "?") == 0 || strcmp(s, "help") == 0;
}

static bool dev_validate(const char *prog, const char *flag,
                         const GemuDevDesc *devs, int n, const char *val) {
    for (int i = 0; i < n; i++)
        if (strcmp(devs[i].name, val) == 0) return true;
    gemu_err("%s: unknown %s '%s' (try %s ?)\n", prog, flag, val, flag);
    return false;
}

static bool parse_display(const GemuArgsDef *def, const char *v, GemuArgs *out) {
    /* TYPE[,OPTION...], as QEMU's -display */
    const char *opts = strchr(v, ',');
    size_t name_len = opts ? (size_t)(opts - v) : strlen(v);
    bool found = false;
    for (int d = 0; d < N_DISPLAYS; d++)
        if ((def->display_mask & GEMU_DISP_F(display_table[d].type)) &&
            strlen(display_table[d].name) == name_len &&
            strncmp(display_table[d].name, v, name_len) == 0) {
            out->display_type = display_table[d].type;
            found = true;
            break;
        }
    if (!found) {
        gemu_err("%s: unknown display '%.*s' (try -display ?)\n", def->prog, (int)name_len, v);
        return false;
    }
    while (opts) {
        const char *opt = opts + 1;
        opts = strchr(opt, ',');
        size_t len = opts ? (size_t)(opts - opt) : strlen(opt);
        if (len == 16 && strncmp(opt, "show-menubar=off", 16) == 0) {
            gemu_display_set_show_menubar(false);
        } else if (len == 15 && strncmp(opt, "show-menubar=on", 15) == 0) {
            gemu_display_set_show_menubar(true);
#ifdef GEMU_DOS
        } else if (len > 9 && strncmp(opt, "menu-key=", 9) == 0) {
            static char key[32];
            size_t kl = len - 9 < sizeof key ? len - 9 : 0;
            memcpy(key, opt + 9, kl);
            key[kl] = 0;
            if (!kl || !gemu_key_from_name(key)) {
                gemu_err("%s: -display %.*s: no key named '%.*s' (as in GEMU.INI: Escape, F12,\n"
                         "  Right Ctrl...)\n", def->prog, (int)name_len, v, (int)(len - 9), opt + 9);
                return false;
            }
            gemu_display_set_menu_key(key);
        } else {
            gemu_err("%s: -display %.*s: unknown option '%.*s' (supported: show-menubar=on|off,\n"
                     "  menu-key=KEY)\n", def->prog, (int)name_len, v, (int)len, opt);
            return false;
        }
#else
        } else {
            gemu_err("%s: -display %.*s: unknown option '%.*s' (supported: show-menubar=on|off)\n",
                     def->prog, (int)name_len, v, (int)len, opt);
            return false;
        }
#endif
    }
    return true;
}

/* ── Address:file argument helper ────────────────────────────────────────── */

int gemu_parse_addr_arg(const char *prog, const char *arg,
                        uint32_t *addr, const char **path) {
    const char *colon = strchr(arg, ':');
    if (!colon || (colon == arg + 1 && isalpha((unsigned char)arg[0]))) {
        *path = arg;
        return 0;
    }
    if (colon == arg) {
        gemu_err("%s: expected ADDR:FILE, got '%s'\n", prog, arg);
        return -1;
    }
    *addr = strtoul(arg, NULL, 0);              /* (stops at the colon) */
    *path = colon + 1;
    if (!**path) {
        gemu_err("%s: missing file path in '%s'\n", prog, arg);
        return -1;
    }
    return 1;
}

/* ── Main parser ─────────────────────────────────────────────────────────── */

bool gemu_args_parse(int argc, char **argv,
                     const GemuArgsDef *def, GemuArgs *out,
                     int *rem_argc, char **rem_argv) {
    static const GemuDevDesc accels[] = {
        { "interpreter", "Interpret guest instructions one at a time" },
    };
    static const char *const with_value[] = { "-M", "-cpu", "-vga", "-accel", "-display", "-scale", "-name",
                                          "-monitor" };
    *rem_argc = 0;
    if (def->block_devices && def->block_own_images) gemu_drive_set_own_images();

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = NULL;

        /* ── Block devices (QEMU's -drive and its legacy shorthands) ── */
        if (def->block_devices) {
            static const struct {
                const char *opt; GemuDriveInterface iface; int index; GemuDriveMedia media;
            } legacy[] = {
                { "-hda",    GEMU_DRIVE_IF_IDE,    0, GEMU_DRIVE_MEDIA_DISK },
                { "-hdb",    GEMU_DRIVE_IF_IDE,    1, GEMU_DRIVE_MEDIA_DISK },
                { "-hdc",    GEMU_DRIVE_IF_IDE,    2, GEMU_DRIVE_MEDIA_DISK },
                { "-hdd",    GEMU_DRIVE_IF_IDE,    3, GEMU_DRIVE_MEDIA_DISK },
                { "-cdrom",  GEMU_DRIVE_IF_IDE,    2, GEMU_DRIVE_MEDIA_CDROM },
                { "-fda",    GEMU_DRIVE_IF_FLOPPY, 0, GEMU_DRIVE_MEDIA_DISK },
                { "-floppy", GEMU_DRIVE_IF_FLOPPY, 0, GEMU_DRIVE_MEDIA_DISK },
                { "-fdb",    GEMU_DRIVE_IF_FLOPPY, 1, GEMU_DRIVE_MEDIA_DISK },
            };
            bool handled = false;
            if (strcmp(a, "-snapshot") == 0) {
                gemu_drive_snapshot_all();
                continue;
            }
            if (strcmp(a, "-nodefaults") == 0) {
                gemu_drive_set_nodefaults();
                continue;
            }
            for (size_t k = 0; k < GEMU_ARRAY_LEN(legacy); k++) {
                if (strcmp(a, legacy[k].opt) != 0) continue;
                if (i + 1 >= argc) {
                    gemu_err("%s: %s requires an argument\n", def->prog, a);
                    return false;
                }
                if (!gemu_drive_add_legacy(legacy[k].iface, legacy[k].index,
                                           legacy[k].media, argv[++i]))
                    return false;
                handled = true;
                break;
            }
            if (handled) continue;
            if (strcmp(a, "-drive") == 0) {
                if (i + 1 >= argc) {
                    gemu_err("%s: -drive requires an argument\n", def->prog);
                    return false;
                }
                gemu_drive_set_default_if((GemuDriveInterface)def->block_default_if);
                if (!gemu_drive_add(argv[++i])) return false;
                continue;
            }
        }

        for (size_t k = 0; k < GEMU_ARRAY_LEN(with_value); k++)
            if (strcmp(a, with_value[k]) == 0) {
                if (i + 1 >= argc) {
                    gemu_err("%s: %s requires an argument\n", def->prog, a);
                    return false;
                }
                v = argv[++i];
            }

        if (strcmp(a, "-h") == 0 || strcmp(a, "-help") == 0 ||
            strcmp(a, "--help") == 0) {
            print_usage(def);
            gemu_exit(0);
        } else if (strcmp(a, "-S") == 0) {
            gemu_monitor_set_start_paused(true);
        } else if (strcmp(a, "-no-shutdown") == 0) {
            out->no_shutdown = true;
        } else if (strcmp(a, "-monitor") == 0) {
            if (is_help(v)) {
#ifdef GEMU_DOS
                gemu_out("Monitor backends:\n"
                         "  stdio   the monitor's screen, shown from the start\n"
                         "  vc      the same\n"
                         "  none    disable monitor\n"
                         "Without -monitor, Ctrl+Alt+2 shows the monitor's screen, Ctrl+Alt+1\n"
                         "the machine's (Ctrl+Alt+3 with two pictures, as the Atari 2600's).\n");
#else
                gemu_out("Monitor backends:\n"
                         "  stdio   the monitor window, open from the start (Windows 3.1\n"
                         "          programs have no console)\n"
                         "  vc      the same\n"
                         "  none    disable monitor\n"
                         "Without -monitor, Ctrl+Alt+2 opens the monitor window (Ctrl+Alt+3\n"
                         "with two pictures to choose from, as the Atari 2600's).\n");
#endif
                gemu_exit(0);
            }
            if (!gemu_monitor_set_default(v)) {
                gemu_err("%s: unknown -monitor '%s' (try -monitor ?)\n", def->prog, v);
                return false;
            }
        } else if (strcmp(a, "--no-frame-skips") == 0 || strcmp(a, "-no-frame-skips") == 0) {
            gemu_display_set_frame_skip(false);
        } else if (strcmp(a, "-name") == 0) {
            char name[64];
            snprintf(name, sizeof(name), "%.*s", (int)strcspn(v, ","), v);
            gemu_set_vm_name(name);
        } else if (strcmp(a, "-M") == 0) {
            static char machine_name[64];
            if (is_help(v)) {
                list_devices("machines", def->machines, def->n_machines);
                gemu_exit(0);
            }
            split_machine_spec(v, machine_name, sizeof(machine_name), &out->machine_opts);
            if (!dev_validate(def->prog, "-M", def->machines, def->n_machines, machine_name))
                return false;
            out->machine = machine_name;
        } else if (strcmp(a, "-cpu") == 0) {
            if (is_help(v)) {
                list_devices("CPUs", def->cpus, def->n_cpus);
                gemu_exit(0);
            }
            if (def->n_cpus == 0) {
                gemu_err("%s: -cpu not supported\n", def->prog);
                return false;
            }
            if (!dev_validate(def->prog, "-cpu", def->cpus, def->n_cpus, v))
                return false;
            out->cpu = v;
        } else if (strcmp(a, "-vga") == 0) {
            if (is_help(v)) {
                list_devices("video chips", def->vgas, def->n_vgas);
                gemu_exit(0);
            }
            if (def->n_vgas == 0) {
                gemu_err("%s: -vga not supported\n", def->prog);
                return false;
            }
            if (!dev_validate(def->prog, "-vga", def->vgas, def->n_vgas, v))
                return false;
            out->vga = v;
        } else if (strcmp(a, "-accel") == 0) {
            if (is_help(v)) {
                list_devices("accelerators", accels, 1);
                gemu_exit(0);
            }
            if (!dev_validate(def->prog, "-accel", accels, 1, v))
                return false;
            out->accel = v;
        } else if (strcmp(a, "-display") == 0) {
            if (is_help(v)) {
                list_displays(def->display_mask);
                gemu_exit(0);
            }
            if (!parse_display(def, v, out))
                return false;
        } else if (strcmp(a, "-scale") == 0) {
            int s = atoi(v);
            out->display_scale = s < 1 ? 1 : s;
        } else if (a[0] != '-') {
            out->rom_path = a;                  /* positional: ROM path */
        } else {
            /* Unknown flag: pass back to the caller */
            rem_argv[(*rem_argc)++] = argv[i];
            /* if the next token looks like a value (no leading -), consume it too */
            if (i + 1 < argc && argv[i + 1][0] != '-')
                rem_argv[(*rem_argc)++] = argv[++i];
        }
    }
    return true;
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
    OPT("-h, -help",         "Show this help");
#undef OPT

    gemu_out("\nUse '-M ?' to list all available machines.\n"
             "Use '-M <machine> -h' for machine-specific options and examples.\n");
}
