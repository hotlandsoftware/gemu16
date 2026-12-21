#include "programs.h"
#ifdef WITH_VIP
#include "vip.h"
#endif
#ifdef WITH_DEST
#include "destroyer.h"
#endif
#ifdef WITH_ST2
#include "studio2.h"
#endif
#ifdef WITH_PECOM
#include "pecom.h"
#endif
#include "romdb.h"
#include "input/rca_keyboard.h"
#include "gemu/gemu.h"
#include "gemu/args.h"
#include "gemu/console.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* GEMU_IN(PROGRAM, x): x if this build has src/machines.inc's PROGRAM's
 * machines (every build has all, but the real-mode builds' programs:
 * src/programs.h).  DEFAULT_MACHINE: the one without -M. */
#ifdef GEMU_PROGRAM_DEFAULT
#define DEFAULT_MACHINE GEMU_PROGRAM_DEFAULT
#else
#define DEFAULT_MACHINE "studio2"
#endif

/* GEMU's data/machine/rca XML files: what each machine is, and its defaults. */
typedef struct {
    const char *name;
    const char *canonical;
    const char *vga;
    const char *soundhw;
    const char *tv;
} MachineDef;

static const MachineDef machine_defs[] = {
    GEMU_IN(DEST, { "altair2",   "destroyer", "cdp1869", "pcspk", "pal"  },)
    GEMU_IN(ST2, { "apollo80",  "studio2",   "cdp1861", "pcspk", "pal"  },)
    GEMU_IN(ST2, { "cm1200",    "studio2",   "cdp1861", "pcspk", "pal"  },)
    GEMU_IN(DEST, { "destroyer", "destroyer", "cdp1869", "pcspk", "pal"  },)
    GEMU_IN(ST2, { "mpt02",     "studio2",   "cdp1861", "pcspk", "pal"  },)
    GEMU_IN(ST2, { "mpt02j",    "studio2",   "cdp1861", "pcspk", "pal"  },)
    GEMU_IN(ST2, { "mtc9016",   "studio2",   "cdp1861", "pcspk", "pal"  },)
    GEMU_IN(PECOM, { "pecom32",   "pecom32",   "cdp1869", "pcspk", "pal"  },)
    GEMU_IN(PECOM, { "pecom64",   "pecom32",   "cdp1869", "pcspk", "pal"  },)
    GEMU_IN(NONE, { "rca",       "rca",       NULL,      NULL,    "ntsc" },)
    GEMU_IN(ST2, { "sm1200",    "studio2",   "cdp1861", "pcspk", "pal"  },)
    GEMU_IN(ST2, { "studio2",   "studio2",   "cdp1861", "pcspk", "ntsc" },)
    GEMU_IN(VIP, { "vip",       "vip",       "cdp1861", "pcspk", "ntsc" },)
    GEMU_IN(ST2, { "visicom",   "studio2",   "cdp1861", "pcspk", "ntsc" },)
};

/* ── Device registry ─────────────────────────────────────────────────────── */

static const GemuDevDesc machines[] = {
    GEMU_IN(DEST, { "altair2", "Cidelsa Altair II (1981)" },)
    GEMU_IN(ST2, { "apollo80", "Academy Apollo 80 (1978) [working]" },)
    GEMU_IN(ST2, { "cm1200", "Conic M-1200 (1978) (alias for studio2)" },)
    GEMU_IN(DEST, { "destroyer", "Cidelsa Destroyer (1981)" },)
    GEMU_IN(ST2, { "mpt02", "Victory MPT-02 (1978) (alias for studio2)" },)
    GEMU_IN(ST2, { "mpt02j", "Hanimex MPT-02 (1978) (alias for studio2)" },)
    GEMU_IN(ST2, { "mtc9016", "Mustang 9016 (1978) (alias for studio2)" },)
    GEMU_IN(PECOM, { "pecom32", "Pecom 32 (1985)" },)
    GEMU_IN(PECOM, { "pecom64", "Pecom 64 (1985) (alias for pecom32)" },)
    GEMU_IN(NONE, { "rca", "Generic RCA COSMAC machine (flat 64 KB) [preliminary]" },)
    GEMU_IN(ST2, { "sm1200", "Sheen M1200 (1978) (alias for studio2)" },)
    GEMU_IN(ST2, { "studio2", "RCA Studio II (1977)" },)
    GEMU_IN(VIP, { "vip", "RCA COSMAC VIP (1977)" },)
    GEMU_IN(ST2, { "visicom", "Visicom COM-100 (1978) (alias for studio2) [working]" },)
};
static const GemuDevDesc cpus[] = {
    {"cdp1802", "RCA CDP1802 COSMAC"},
};
static const GemuDevDesc vgas[] = {
    {"cdp1861", "RCA CDP1861 Pixie (64x128 px, DMA-driven, NTSC 60 Hz) [working]"},
    {"cdp1869", "RCA CDP1869/1870 VIS (tile-based colour display, PAL/NTSC) [working]"},
};
static const GemuDevDesc soundhws[] = {
    {"pcspk", "Standard PC speaker / one-bit loudspeaker"},
    {"none",  "Disable sound output"},
};
static const GemuDevDesc devices[] = {
    {"keyboard",   "Generic QWERTY keyboard"},
    {"keypad",     "Hex keypad"},
    {"none",       "Disable default input devices"},
    {"vip-keypad", "COSMAC VIP 16-key hexadecimal keypad"},
    {"vp601",      "RCA COSMAC VIP VP601 ASCII/QWERTY keyboard"},
};
#define COUNT(a) (int)(sizeof (a) / sizeof *(a))

static const GemuArgsDef def = {
    .prog         = "gemu",
    .machines     = machines, .n_machines = COUNT(machines),
    .cpus         = cpus,     .n_cpus     = COUNT(cpus),
    .vgas         = vgas,     .n_vgas     = COUNT(vgas),
    .display_mask = GEMU_DISP_F(GEMU_DISPLAY_WIN16),
    .extra_help =
        "\nArguments:\n"
        "  -rom ADDR:FILE   Load a ROM/blob at address ADDR; may be repeated\n"
        "  -rom FILE        Load a ROM/blob using content address detection, or 0x0000\n"
        "  -load-addr ADDR  Load positional ROM at ADDR (default 0x0000)\n"
        "  -start ADDR      Start CDP1802 execution at ADDR\n"
        "  -device NAME     Attach device      (use -device ? to list)\n"
        "  -soundhw NAME    Sound hardware     (use -soundhw ? to list)\n"
        "  -tape FILE       Insert a cassette tape (raw binary, loaded at 0x0000)\n"
        "  -tape ADDR:FILE  Insert a cassette tape at the given load address\n"
   GEMU_IN(ST2, "  -cartridge FILE  Insert a cartridge (Studio II; raw binary or ST2 format)\n")
        "ADDR is decimal, or hexadecimal after 0x.  One letter before a colon is\n"
        "a drive: C:\\VIP\\GAME.BIN, 0x0200:C:\\VIP\\GAME.BIN.\n"
        "\nExample commands:\n"
   GEMU_IN(VIP,
        "  GEMU -M vip -device vip-keypad -rom GAME.BIN\n"
        "  GEMU -M vip -vga cdp1869 -rom FPBCOLOR.BIN\n"
        "  GEMU -M vip -device keypad -rom 0x8000:MONITOR.ROM -rom 0x0000:CHIP8.BIN\n"
        "       -rom 0x0200:GAME.CH8   (with nothing at 0x0000: the monitor)\n")
   GEMU_IN(ST2, "  GEMU -M studio2 -rom C:\\ROMS\\STUDIO2 -cartridge GAME.ST2\n"),
};

/* ── ROM load helper ─────────────────────────────────────────────────────── */

static bool add_rom(RcaConfig *cfg, uint32_t addr, const char *path) {
    if (cfg->n_roms >= RCA_MAX_ROM_LOADS) {
        gemu_err("gemu: too many -rom loads (max %d)\n", RCA_MAX_ROM_LOADS);
        return false;
    }
    cfg->roms[cfg->n_roms].addr = addr;
    cfg->roms[cfg->n_roms].path = path;
    cfg->n_roms++;
    return true;
}

/* A program that starts by loading its own page into a register's high
 * byte (LDI page, PHI Rn) says where it belongs. */
static bool infer_rom_addr(const char *path, uint32_t *addr) {
    uint8_t header[3];
    FILE *f = fopen(path, "rb");
    if (!f) {
        gemu_err("gemu: failed to open '%s'\n", path);
        return false;
    }
    bool ok = fread(header, 1, sizeof(header), f) == sizeof(header) &&
              header[0] == 0xF8 && header[2] >= 0xB0 && header[2] <= 0xBF;
    if (ok) *addr = (uint32_t)header[1] << 8;
    fclose(f);
    return ok;
}

static bool parse_rom_arg(RcaConfig *cfg, const char *arg) {
    uint32_t addr = 0;
    const char *path;
    int r = gemu_parse_addr_arg("gemu", arg, &addr, &path);
    if (r < 0) return false;
    /* (Destroyer: its 2 KB ROMs one after the other) */
    if (r == 0 && !infer_rom_addr(arg, &addr) && cfg->machine == RCA_MACHINE_DESTROYER)
        addr = (uint32_t)cfg->n_roms * 0x0800u;
    return add_rom(cfg, addr, path);
}

static bool parse_soundhw(const char *name, RcaSoundHwType *out) {
    if (strcmp(name, "pcspk") == 0) { *out = RCA_SOUND_PCSPK; return true; }
    if (strcmp(name, "none")  == 0) { *out = RCA_SOUND_NONE;  return true; }
    return false;
}

/* -rom DIR: the ROMs the database knows for the machine. */
static bool romdb_add_rca(const char *path, const char *region, uint32_t addr, void *ud) {
    RcaConfig *cfg = ud;
    (void)region;
    if (cfg->n_roms >= RCA_MAX_ROM_LOADS) {
        gemu_err("gemu: too many ROMs (max %d)\n", RCA_MAX_ROM_LOADS);
        return false;
    }
    char *p = malloc(strlen(path) + 1);
    if (!p) return false;
    strcpy(p, path);
    cfg->roms[cfg->n_roms].path = p;
    cfg->roms[cfg->n_roms].addr = addr;
    cfg->n_roms++;
    return true;
}

static bool is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_help(const char *v) {
    return strcmp(v, "?") == 0 || strcmp(v, "help") == 0;
}

/* ── rca_setup ───────────────────────────────────────────────────────────── */

int rca_setup(int argc, char *argv[]) {
    static const char *const with_value[] = {
        "-rom", "-load-addr", "-start", "-device", "-soundhw", "-tape", "-mode", "-cartridge" };
    static RcaConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.machine  = RCA_MACHINE_COSMAC_VIP;
    cfg.cpu      = RCA_CPU_CDP1802;
    cfg.vga      = RCA_VGA_CDP1861;
    cfg.keyboard = RCA_KEYBOARD_VP601;
    cfg.sound_hw = RCA_SOUND_NONE;

    GemuArgs args;
    memset(&args, 0, sizeof(args));
    args.display_type  = GEMU_DISPLAY_WIN16;
    args.display_scale = 0;              /* 0 = 1x unless -scale */

    char *rem[GEMU_MAX_ARGS]; int nrem = 0;
    if (!gemu_args_parse(argc, argv, &def, &args, &nrem, rem))
        return 1;
    if (args.machine_opts) {
        gemu_err("gemu: -M machine feature options are not supported for RCA machines\n");
        return 1;
    }
    const char *alias = args.machine ? args.machine : DEFAULT_MACHINE;
    for (int i = 0; i < COUNT(machine_defs); i++) {
        const MachineDef *md = &machine_defs[i];
        if (strcmp(alias, md->name) != 0) continue;
        if      (strcmp(md->canonical, "rca")       == 0) cfg.machine = RCA_MACHINE_GENERIC;
        else if (strcmp(md->canonical, "vip")       == 0) cfg.machine = RCA_MACHINE_COSMAC_VIP;
        else if (strcmp(md->canonical, "studio2")   == 0) cfg.machine = RCA_MACHINE_STUDIO2;
        else if (strcmp(md->canonical, "destroyer") == 0) cfg.machine = RCA_MACHINE_DESTROYER;
        else if (strcmp(md->canonical, "pecom32")   == 0) cfg.machine = RCA_MACHINE_PECOM32;
        cfg.tv_mode = strcmp(md->tv, "pal") == 0 ? RCA_TV_PAL : RCA_TV_NTSC;
        if (md->vga) cfg.vga = strcmp(md->vga, "cdp1869") == 0 ? RCA_VGA_CDP1869 : RCA_VGA_CDP1861;
        if (md->soundhw) parse_soundhw(md->soundhw, &cfg.sound_hw);
        break;
    }
    if (args.vga) cfg.vga = strcmp(args.vga, "cdp1869") == 0 ? RCA_VGA_CDP1869 : RCA_VGA_CDP1861;
    if (cfg.machine == RCA_MACHINE_DESTROYER)
        cfg.keyboard = RCA_KEYBOARD_NONE;

    uint32_t positional_addr = 0x0000;
    for (int i = 0; i < nrem; i++) {
        const char *a = rem[i], *v = NULL;
        for (int k = 0; k < COUNT(with_value); k++)
            if (strcmp(a, with_value[k]) == 0) {
                if (i + 1 >= nrem) { gemu_err("gemu: %s requires an argument\n", a); return 1; }
                v = rem[++i];
            }
        if (!v) {
            gemu_err("gemu: unknown option '%s' (try -h)\n", a);
            return 1;
        }
        if (strcmp(a, "-rom") == 0) {
            if (is_dir(v) || romdb_is_zip(v)) {
                int n = romdb_load_dir(v, alias, romdb_add_rca, &cfg);
                if (n < 0) return 1;
                if (n == 0) {
                    gemu_err("gemu: no known ROMs found in '%s' for machine '%s'\n", v, alias);
                    romdb_print_needed(alias);
                    return 1;
                }
            } else if (!parse_rom_arg(&cfg, v)) {
                return 1;
            }
        } else if (strcmp(a, "-load-addr") == 0) {
            positional_addr = strtoul(v, NULL, 0);
        } else if (strcmp(a, "-start") == 0) {
            cfg.start_addr = (uint16_t)strtoul(v, NULL, 0);
            cfg.has_start_addr = true;
        } else if (strcmp(a, "-mode") == 0) {
            if      (strcmp(v, "pal")  == 0) cfg.tv_mode = RCA_TV_PAL;
            else if (strcmp(v, "ntsc") == 0) cfg.tv_mode = RCA_TV_NTSC;
            else { gemu_err("gemu: unknown mode '%s' (pal|ntsc)\n", v); return 1; }
        } else if (strcmp(a, "-cartridge") == 0) {
            cfg.cartridge_path = v;
        } else if (strcmp(a, "-device") == 0) {
            if (is_help(v)) {
                gemu_print_table("Available devices", devices, COUNT(devices));
                return 0;
            }
            if (strcmp(v, "none") == 0) {
                cfg.keyboard = RCA_KEYBOARD_NONE;
                continue;
            }
            RcaKeyboardType kb;
            if      (strcmp(v, "vp601")      == 0) kb = RCA_KEYBOARD_VP601;
            else if (strcmp(v, "vip-keypad") == 0) kb = RCA_KEYBOARD_KEYPAD;
            else if (strcmp(v, "keypad")     == 0) kb = RCA_KEYBOARD_KEYPAD;
            else if (strcmp(v, "keyboard")   == 0) kb = RCA_KEYBOARD_GENERIC;
            else {
                gemu_err("gemu: unknown device '%s' (try -device ?)\n", v);
                return 1;
            }
            if (cfg.machine != RCA_MACHINE_COSMAC_VIP) {
                gemu_err("gemu: keyboard devices are only supported by vip\n");
                return 1;
            }
            rca_device_attach(&cfg, kb);
        } else if (strcmp(a, "-soundhw") == 0) {
            if (is_help(v)) {
                gemu_print_table("Available RCA sound hardware", soundhws, COUNT(soundhws));
                return 0;
            }
            if (!parse_soundhw(v, &cfg.sound_hw)) {
                gemu_err("gemu: unknown sound hardware '%s' (try -soundhw ?)\n", v);
                return 1;
            }
        } else {                                                 /* -tape */
            uint32_t tape_addr = 0;
            if (gemu_parse_addr_arg("gemu", v, &tape_addr, &cfg.tape_path) < 0) return 1;
            cfg.tape_addr = (uint16_t)tape_addr;
        }
    }

    if (args.rom_path && !add_rom(&cfg, positional_addr, args.rom_path))
        return 1;

    cfg.display_type  = args.display_type;
    cfg.no_shutdown   = args.no_shutdown;
    cfg.display_scale = args.display_scale;
    if (cfg.n_roms == 0 && cfg.machine != RCA_MACHINE_GENERIC) {
        romdb_print_needed(alias);
        return 1;
    }
    if (cfg.machine == RCA_MACHINE_GENERIC) {
        gemu_err("gemu: rca generic machine not yet implemented\n");
        return 1;
    }

    switch (cfg.machine) {
#ifdef WITH_PECOM
    case RCA_MACHINE_PECOM32: {
        RcaPecom32State *s = rca_pecom32_create(&cfg);
        if (!s) return 1;
        rca_pecom32_run(s, &cfg);
        rca_pecom32_destroy(s);
        break;
    }
#endif
#ifdef WITH_DEST
    case RCA_MACHINE_DESTROYER: {
        RcaDestroyerState *s = rca_destroyer_create(&cfg);
        if (!s) return 1;
        rca_destroyer_run(s, &cfg);
        rca_destroyer_destroy(s);
        break;
    }
#endif
#ifdef WITH_ST2
    case RCA_MACHINE_STUDIO2: {
        RcaStudio2State *s = rca_studio2_create(&cfg);
        if (!s) return 1;
        rca_studio2_run(s, &cfg);
        rca_studio2_destroy(s);
        break;
    }
#endif
#ifdef WITH_VIP
    case RCA_MACHINE_COSMAC_VIP: {
        RcaVipState *s = rca_vip_create(&cfg);
        if (!s) return 1;
        rca_machine_run(s);
        rca_vip_destroy(s);
        break;
    }
#endif
    default:                                   /* (not in this program) */
        gemu_err("gemu: machine '%s' is not available here\n", alias);
        return 1;
    }
    return 0;
}
