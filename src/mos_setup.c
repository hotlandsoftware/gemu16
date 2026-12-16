#include "mos6502cfg.h"
#include "machine_apple1.h"
#include "romdb.h"
#include "gemu/gemu.h"
#include "gemu/args.h"
#include "gemu/console.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* GEMU's data/machine/mos XML files: what each machine is, and its
 * defaults (the ones here: the Apple I). */
typedef struct {
    const char *name;
    const char *canonical;
    const char *cpu;
    const char *chargen;
    const char *ram;
    const char *devices;
} MachineDef;

static const MachineDef machine_defs[] = {
    { "apple1", "apple1", "6502", "auto", "8K", "a1ci" },
};

/* ── Device registry ─────────────────────────────────────────────────────── */

static const GemuDevDesc machines[] = {
    { "apple1", "Apple I (1976)" },
};
static const GemuDevDesc cpus[] = {
    {"6501", "MOS Technology 6501"},
    {"6502", "MOS Technology 6502"},
    {"6507", "MOS Technology 6507 (6502 with 13 address pins, no IRQ/NMI)"},
    {"2a03", "Ricoh 2A03 (6502-like, no decimal mode)"},
    {"2a07", "Ricoh 2A07 (PAL NES CPU/APU, no decimal mode)"},
};
static const GemuDevDesc chargens[] = {
    { "auto", "Use ROM character generator when present, otherwise fallback [working]" },
    { "cm2140-compat", "Signetics 2513 CM2140 character generator (compatibility, no ROM) [working]" },
    { "cm2140", "Signetics 2513 CM2140 character generator [working]" },
};
static const GemuDevDesc devices[] = {
    { "a1ci", "Apple I Cassette Interface [working]" },
    { "none", "Disable default input devices [working]" },
};
#define COUNT(a) (int)(sizeof (a) / sizeof *(a))

static const GemuArgsDef def = {
    .prog         = "gemu",
    .machines     = machines, .n_machines = COUNT(machines),
    .cpus         = cpus,     .n_cpus     = COUNT(cpus),
    .display_mask = GEMU_DISP_F(GEMU_DISPLAY_WIN16),
    .extra_help =
        "\nArguments:\n"
        "  -m SIZE            Amount of memory i.e. 4K, 32K, 64K, 1M, etc.\n"
        "                     Bare number (64) is treated as kilobytes. Default: 64K.\n"
        "  -rom ADDR:FILE     Load a ROM image at CPU address ADDR\n"
        "  -rom FILE          Load a ROM image\n"
        "  -rom DIR           Directory containing ROM files (identified by SHA256)\n"
        "  -start ADDR        Override reset vector and start execution at ADDR\n"
        "  -symbols FILE      Load assembler labels for the monitor (DASM -s, VICE)\n"
        "  -tape [ADDR:]FILE  Insert a cassette tape\n"
        "  -cg NAME           Character generator\n"
        "  -device NAME       Attach a device (use -device ? to list)\n"
        "ADDR is decimal, or hexadecimal after 0x.  One letter before a colon is\n"
        "a drive: C:\\APPLE1\\BASIC.BIN, 0xE000:C:\\APPLE1\\BASIC.BIN.\n"
        "\nExample commands:\n"
        "  GEMU -M apple1\n"
        "  GEMU -M apple1 -rom 0xFF00:WOZMON.BIN -rom 0xE000:BASIC.BIN\n"
        "  GEMU -M apple1 -m 32K -tape 0x0300:GAME.BIN\n",
};

/* ── Memory size parsing ─────────────────────────────────────────────────── */

static uint32_t parse_size(const char *s) {
    char *end;
    uint32_t v = (uint32_t)strtoul(s, &end, 0);
    if      (*end == 'K' || *end == 'k') v *= 1024u;
    else if (*end == 'M' || *end == 'm') v *= 1024UL * 1024u;
    else if (*end == '\0')               v *= 1024u;
    if (v == 0 || v > 0x10000UL) {
        gemu_err("gemu: -m: invalid size '%s' (must be 1\x96" "64, with optional K/M suffix)\n", s);
        return 0;
    }
    return v;
}

static bool parse_cpu(const char *name, MosCpuType *out) {
    if (strcmp(name, "6501") == 0) { *out = MOS_CPU_6501; return true; }
    if (strcmp(name, "6502") == 0) { *out = MOS_CPU_6502; return true; }
    if (strcmp(name, "6507") == 0) { *out = MOS_CPU_6507; return true; }
    if (strcmp(name, "2a03") == 0) { *out = MOS_CPU_2A03; return true; }
    if (strcmp(name, "2a07") == 0) { *out = MOS_CPU_2A07; return true; }
    return false;
}

static bool parse_cg(const char *name, MosCharGenType *out) {
    if (strcmp(name, "auto") == 0) {
        *out = MOS_CG_AUTO;
        return true;
    }
    if (strcmp(name, "cm2140") == 0 || strcmp(name, "s2513") == 0 ||
        strcmp(name, "signetics2513") == 0) {
        *out = MOS_CG_CM2140;
        return true;
    }
    if (strcmp(name, "cm2140-compat") == 0) {
        *out = MOS_CG_CM2140_COMPAT;
        return true;
    }
    return false;
}

/* GEMU's other mos devices, for its messages: the machines they're for. */
static const char *const other_devices[][2] = {
    { "atari810", "atari400" }, { "axlon1056", "atari400" }, { "keyboard", "atari400" },
    { "cx40", "atari2600" }, { "cx10", "atari2600" }, { "cx30", "atari2600" },
};

static bool attach_device(MosConfig *cfg, const char *name) {
    if (strcmp(name, "none") == 0) {
        cfg->a1ci = false;
        return true;
    }
    if (strcmp(name, "a1ci") == 0) {
        cfg->a1ci = true;
        return true;
    }
    for (int i = 0; i < COUNT(other_devices); i++)
        if (strcmp(name, other_devices[i][0]) == 0) {
            gemu_err("gemu: -device %s is supported by %s only\n", name, other_devices[i][1]);
            return false;
        }
    if (strcmp(name, "wozmon") == 0) {
        gemu_err("gemu: -device wozmon is currently supported by KIM-1 only\n");
        return false;
    }
    if (strcmp(name, "crt") == 0 || strcmp(name, "cheap-crt") == 0) {
        gemu_err("gemu: -device %s is not supported on this machine\n", name);
        return false;
    }
    gemu_err("gemu: unknown device '%s' (try -device ?)\n", name);
    return false;
}

static bool wants_no_default_devices(char **rem, int nrem) {
    for (int i = 0; i + 1 < nrem; i++)
        if (strcmp(rem[i], "-device") == 0 && strcmp(rem[i + 1], "none") == 0)
            return true;
    return false;
}

/* ── ROM argument parsing ────────────────────────────────────────────────── */

static bool add_rom(MosConfig *cfg, uint32_t addr, const char *path) {
    if (cfg->n_roms >= MOS_MAX_ROM_LOADS) {
        gemu_err("gemu: too many -rom loads (max %d)\n", MOS_MAX_ROM_LOADS);
        return false;
    }
    cfg->roms[cfg->n_roms].addr = addr;
    cfg->roms[cfg->n_roms].path = path;
    cfg->roms[cfg->n_roms].region = NULL;
    cfg->n_roms++;
    return true;
}

static bool romdb_add_mos(const char *path, const char *region, uint32_t addr, void *ud) {
    MosConfig *cfg = ud;
    if (cfg->n_roms >= MOS_MAX_ROM_LOADS) {
        gemu_err("gemu: too many ROMs (max %d)\n", MOS_MAX_ROM_LOADS);
        return false;
    }
    char *p = malloc(strlen(path) + 1);
    if (!p) return false;
    strcpy(p, path);
    cfg->roms[cfg->n_roms].path = p;
    cfg->roms[cfg->n_roms].addr = addr;
    cfg->roms[cfg->n_roms].region = region;
    cfg->n_roms++;
    return true;
}

static bool parse_rom_arg(MosConfig *cfg, const char *arg) {
    uint32_t addr = 0;
    const char *path;
    if (gemu_parse_addr_arg("gemu", arg, &addr, &path) < 0) return false;
    return add_rom(cfg, addr, path);
}

static bool is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool load_rom_arg(MosConfig *cfg, const char *arg, const char *romdb_machine) {
    if (is_dir(arg) || romdb_is_zip(arg)) {
        int n = romdb_load_dir(arg, romdb_machine, romdb_add_mos, cfg);
        if (n < 0) return false;
        if (n == 0) {
            gemu_err("gemu: no known ROMs in '%s' for machine '%s'\n", arg, romdb_machine);
            return false;
        }
        return true;
    }
    return parse_rom_arg(cfg, arg);
}

static bool is_help(const char *v) {
    return strcmp(v, "?") == 0 || strcmp(v, "help") == 0;
}

/* GEMU's core says so for a machine without -M settings (here the core
 * doesn't take settings). */
static bool no_settings(const char *opts) {
    char name[32];
    size_t n = 0;
    if (*opts == '-' || *opts == '+') opts++;
    while (opts[n] && opts[n] != ',' && opts[n] != '=' && n < sizeof name - 1) {
        name[n] = opts[n];
        n++;
    }
    name[n] = 0;
    gemu_err("apple1: core machine: unknown -M setting '%s'; this machine has no settings\n", name);
    return false;
}

/* ── mos_setup ───────────────────────────────────────────────────────────── */

int mos_setup(int argc, char *argv[]) {
    static MosConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.machine      = MOS_MACHINE_GENERIC;
    cfg.cpu          = MOS_CPU_6502;
    cfg.display_type = GEMU_DISPLAY_WIN16;

    GemuArgs args;
    memset(&args, 0, sizeof(args));
    args.display_type  = cfg.display_type;
    args.display_scale = 0;              /* 0 = 1x unless -scale */
    const char *romdb_machine = "mos";

    char *rem[GEMU_MAX_ARGS]; int nrem = 0;
    if (!gemu_args_parse(argc, argv, &def, &args, &nrem, rem))
        return 1;
    cfg.machine_opts = args.machine_opts && *args.machine_opts ? args.machine_opts : NULL;
    bool devices_none = wants_no_default_devices(rem, nrem);

    if (args.machine) {
        for (int i = 0; i < COUNT(machine_defs); i++) {
            const MachineDef *md = &machine_defs[i];
            if (strcmp(args.machine, md->name) != 0) continue;
            romdb_machine = md->name;
            if (strcmp(md->canonical, "apple1") == 0) cfg.machine = MOS_MACHINE_APPLE1;
            cfg.machine_name = md->name;
            if (!args.cpu && md->cpu && !parse_cpu(md->cpu, &cfg.cpu)) {
                gemu_err("gemu: machine '%s' has unknown default cpu '%s'\n", md->name, md->cpu);
                return 1;
            }
            if (md->chargen && !parse_cg(md->chargen, &cfg.char_gen)) {
                gemu_err("gemu: machine '%s' has unknown default chargen '%s'\n",
                         md->name, md->chargen);
                return 1;
            }
            if (md->ram && md->ram[0]) {
                uint32_t sz = parse_size(md->ram);
                if (!sz) return 1;
                cfg.mem_size = sz;
            }
            if (!devices_none && md->devices && !attach_device(&cfg, md->devices))
                return 1;
            break;
        }
    }

    if (args.cpu && !parse_cpu(args.cpu, &cfg.cpu)) {
        gemu_err("gemu: unknown -cpu '%s' (use -cpu ? to list)\n", args.cpu);
        return 1;
    }

    for (int i = 0; i < nrem; i++) {
        if (strcmp(rem[i], "-m") == 0) {
            if (i + 1 >= nrem) { gemu_err("gemu: -m requires an argument\n"); return 1; }
            uint32_t sz = parse_size(rem[++i]);
            if (!sz) return 1;
            cfg.mem_size = sz;
        } else if (strcmp(rem[i], "-rom") == 0) {
            if (i + 1 >= nrem) { gemu_err("gemu: -rom requires an argument\n"); return 1; }
            if (!load_rom_arg(&cfg, rem[++i], romdb_machine)) return 1;
        } else if (strcmp(rem[i], "-start") == 0) {
            if (i + 1 >= nrem) { gemu_err("gemu: -start requires an argument\n"); return 1; }
            cfg.start_addr     = (uint16_t)strtoul(rem[++i], NULL, 0);
            cfg.has_start_addr = true;
        } else if (strcmp(rem[i], "-symbols") == 0) {
            if (i + 1 >= nrem) { gemu_err("gemu: -symbols requires an argument\n"); return 1; }
            cfg.symbols_path = rem[++i];
        } else if (strcmp(rem[i], "-tape") == 0) {
            if (i + 1 >= nrem) { gemu_err("gemu: -tape requires an argument\n"); return 1; }
            const char *path = NULL;
            uint32_t addr = 0;
            int r = gemu_parse_addr_arg("gemu", rem[++i], &addr, &path);
            if (r < 0) return 1;
            if (r == 0 && cfg.machine == MOS_MACHINE_APPLE1) addr = 0x0280u;
            cfg.tape_addr = (uint16_t)addr;
            cfg.tape_path = path;
            cfg.tape_addr_explicit = r == 1;
        } else if (strcmp(rem[i], "-cg") == 0) {
            if (i + 1 >= nrem) { gemu_err("gemu: -cg requires an argument\n"); return 1; }
            const char *name = rem[++i];
            if (strcmp(name, "?") == 0) {
                gemu_print_table("Available character generators", chargens, COUNT(chargens));
                return 0;
            }
            if (!parse_cg(name, &cfg.char_gen)) {
                gemu_err("gemu: unknown -cg '%s' (use -cg ? to list)\n", name);
                return 1;
            }
            cfg.char_gen_explicit = true;
        } else if (strcmp(rem[i], "-device") == 0) {
            if (i + 1 >= nrem) { gemu_err("gemu: -device requires an argument\n"); return 1; }
            const char *name = rem[++i];
            if (is_help(name)) {
                gemu_print_table("Available devices", devices, COUNT(devices));
                return 0;
            }
            if (!attach_device(&cfg, name)) return 1;
        } else {
            gemu_err("gemu: unknown option '%s' (try -h)\n", rem[i]);
            return 1;
        }
    }

    if (args.rom_path && !load_rom_arg(&cfg, args.rom_path, romdb_machine))
        return 1;

    cfg.display_type  = args.display_type;
    cfg.display_scale = args.display_scale;
    cfg.no_shutdown   = args.no_shutdown;

    if (cfg.machine != MOS_MACHINE_APPLE1) {
        gemu_err("gemu: mos generic machine not yet implemented\n");
        return 1;
    }
    if (cfg.tape_path && !cfg.a1ci) {
        gemu_err("gemu: Apple I -tape requires -device a1ci\n");
        return 1;
    }
    if (cfg.machine_opts && !no_settings(cfg.machine_opts))
        return 1;

    Apple1State *s = apple1_create(&cfg);
    if (!s) return 1;
    apple1_run(s, &cfg);
    apple1_destroy(s);
    return 0;
}
