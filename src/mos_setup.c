#include "mos6502cfg.h"
#include "machine_mos.h"
#include "machine_apple1.h"
#include "machine_kim1.h"
#include "machine_magicfly.h"
#include "machine_5clown.h"
#include "atari2600.h"
#include "atari400.h"
#include "nes.h"
#include "romdb.h"
#include "terminal/vt100.h"
#include "gemu/gemu.h"
#include "gemu/args.h"
#include "gemu/console.h"
#include "gemu/drive.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "programs.h"

/* What this build has of the family (all but in the real-mode builds'
 * programs: src/programs.h): the NES's machines, the VT100 terminal (the
 * Apple I's, the KIM-1's, the generic machine's -device vt100) */
#if defined(WITH_NES) || defined(WITH_FAMI) || defined(WITH_VS)
#define MOS_NES
#endif
#if defined(WITH_APPLE1) || defined(WITH_KIM1) || defined(WITH_NONE)
#define MOS_VT100
#else
#define vt100_destroy(vt) ((void)(vt))
#endif

/* GEMU's data/machine/mos XML files: what each machine is, and its
 * defaults (the ones here). */
typedef struct {
    const char *name;
    const char *canonical;
    const char *cpu;
    const char *vga;
    const char *soundhw;
    const char *chargen;
    const char *tv;
    const char *ram;
    const char *devices;
} MachineDef;

static const MachineDef machine_defs[] = {
    { "5clown", "5clown", "6502", NULL, "ay8910,msm6295", NULL, NULL, NULL, NULL },
    { "7mezzo", "magicfly", "6502", NULL, "pcspk", NULL, NULL, NULL, NULL },
    { "apple1", "apple1", "6502", NULL, NULL, "auto", NULL, "8K", "a1ci" },
    { "atari2600", "atari2600", "6507", NULL, "tia", NULL, "ntsc", NULL, "cx40" },
    { "atari2600pal", "atari2600", "6507", NULL, "tia", NULL, "pal", NULL, "cx40" },
    { "atari2600secam", "atari2600", "6507", NULL, "tia", NULL, "secam", NULL, "cx40" },
    { "atari400", "atari400", "6502", NULL, NULL, NULL, "ntsc", "16K", "keyboard,atari810" },
    { "atari400a", "atari400", "6502", NULL, NULL, NULL, "ntsc", "16K", "keyboard,atari810" },
    { "atari800", "atari400", "6502", NULL, NULL, NULL, "ntsc", "48K", "keyboard,atari810" },
    { "dendy", "nes", "ua6527p", "rp2c02", "2a03", NULL, "dendy", NULL, "nes-controller" },
    { "famicom", "nes", "2a03", "rp2c02", "2a03", NULL, "ntsc", NULL, "nes-controller" },
    { "kim1", "kim1", "6502", NULL, NULL, NULL, NULL, NULL, NULL },
    { "magicfly", "magicfly", "6502", NULL, "pcspk", NULL, NULL, NULL, NULL },
    { "mos", "mos", "6502", NULL, NULL, NULL, NULL, "64K", NULL },
    { "nes", "nes", "2a03", "rp2c02", "2a03", NULL, "ntsc", NULL, "nes-controller" },
    { "nespal", "nes", "2a07", "rp2c02", "2a03", NULL, "pal", NULL, "nes-controller" },
    { "vsskatekids", "nes", "2a03", "rp2c04-0004", "2a03", NULL, "vs", NULL, "nes-controller" },
    { "vssmb", "nes", "2a03", "rp2c04-0004", "2a03", NULL, "vs", NULL, "nes-controller" },
};

/* ── Device registry ─────────────────────────────────────────────────────── */

static const GemuDevDesc machines[] = {
    { "5clown", "Five Clown (1993) [working]" },
    { "7mezzo", "7 e Mezzo (alias for magicfly) [working]" },
    { "apple1", "Apple I (1976)" },
    { "atari2600", "Atari 2600/Video Computer System (1977) (NTSC) [working]" },
    { "atari2600pal", "Atari 2600 Video Computer System (1978) (PAL) [working]" },
    { "atari2600secam", "Atari 2600 Video Computer System (1983) (SECAM) [working]" },
    { "atari400", "Atari 400 (1979) (OS rev B) [imperfect]" },
    { "atari400a", "Atari 400 (1979) (OS rev A) (alias for atari400) [imperfect]" },
    { "atari800", "Atari 800 (1979) (alias for atari400) [imperfect]" },
    { "dendy", "Dendy NES Famiclone (1992) [working]" },
    { "famicom", "Nintendo Family Computer (1983) [working]" },
    { "kim1", "KIM-1 single-board computer (1976) [working]" },
    { "magicfly", "Magic Fly [working]" },
    { "mos", "Generic MOS 6502 machine (flat 64 KB) [preliminary]" },
    { "nes", "Nintendo Entertainment System (1985) (NTSC) [working]" },
    { "nespal", "Nintendo Entertainment System (1986) (PAL) [working]" },
    { "vsskatekids", "VS. Skate Kid Bros. (1988) (arcade hack) [working]" },
    { "vssmb", "VS. Super Mario Bros. (1986) (arcade) [working]" },
};
static const GemuDevDesc cpus[] = {
    {"6501", "MOS Technology 6501"},
    {"6502", "MOS Technology 6502"},
    {"6507", "MOS Technology 6507 (6502 with 13 address pins, no IRQ/NMI)"},
    {"2a03", "Ricoh 2A03 (6502-like, no decimal mode)"},
    {"2a07", "Ricoh 2A07 (PAL NES CPU/APU, no decimal mode)"},
    {"ua6527p", "UMC UA6527P (Dendy CPU/APU, no decimal mode)"},
};
static const GemuDevDesc vgas[] = {
    { "rp2c02", "Ricoh RP2C02 (NES/Famicom PPU, 256x240 px, 64-colour palette) [working]" },
    { "rp2c04-0004", "Ricoh RP2C04-0004 (VS. System RGB PPU, no odd-frame dot skip) [working]" },
};
static const GemuDevDesc chargens[] = {
    { "auto", "Use ROM character generator when present, otherwise fallback [working]" },
    { "cm2140-compat", "Signetics 2513 CM2140 character generator (compatibility, no ROM) [working]" },
    { "cm2140", "Signetics 2513 CM2140 character generator [working]" },
};
static const GemuDevDesc devices[] = {
    { "a1ci", "Apple I Cassette Interface [working] [apple1]" },
    { "atari810", "Atari 810 floppy disk drive [working] [atari400, atari400a, atari800]" },
    { "axlon1056", "1056K Axlon-compatible memory expansion [working] [atari400, atari400a, atari800]" },
    { "cx10", "Atari CX10 joystick (1977; same wiring as the CX40) [working] [atari2600, atari2600pal, atari2600secam]" },
    { "cx30", "Atari CX30 paddle controllers (pair; mouse or left/right keys) [working] [atari2600, atari2600pal, atari2600secam]" },
    { "cx40", "Atari CX40 joystick (default) [working] [atari2600, atari2600pal, atari2600secam]" },
    { "famicom-keyboard", "72-key Famicom Computer Keyboard [working] [famicom]" },
    { "famicom-mic", "Famicom Microphone Controller [working] [nes, famicom]" },
    { "fds", "Famicom Disk System [working] [nes, famicom]" },
    { "keyboard", "Generic QWERTY keyboard [working] [atari400, atari400a, atari800, vip]" },
    { "keypad", "Hex keypad [working] [kim1, vip]" },
    { "kim-keypad", "KIM-1 hex keypad (23 keys) [working] [kim1]" },
    { "nes-controller", "NES/Famicom Standard Controller [working] [nes, famicom]" },
    { "none", "Disable default input devices [working] [5clown, 7mezzo, apple1, atari2600, atari2600pal, atari2600secam, atari400, atari400a, atari800, dendy, famicom, kim1, magicfly, mos, nes, nespal, vsskatekids, vssmb]" },
    { "rob", "R.O.B. (Robotic Operating Buddy) (second window) [working] [nes, famicom]" },
    { "rob-famicom", "Family Computer Robot (R.O.B.) (second window) [working] [nes, famicom]" },
    { "snes-controller", "Super NES/Famicom Controller [working] [nes, famicom]" },
    { "vt100", "DEC VT100 serial terminal (second window) [working] [mos, nes, kim1]" },
    { "wozmon", "Wozniak 'Woz' Monitor [imperfect] [kim1]" },
    { "zapper", "NES Zapper (light gun) [working] [nes, famicom]" },
};
static const GemuDevDesc soundhws[] = {
    { "2a03", "Ricoh 2A03 APU (default) [working] [dendy, famicom, nes, nespal, vsskatekids, vssmb]" },
    { "ay8910", "General Instrument AY-3-8910 PSG (stub, no synthesis yet) [skeleton] [5clown]" },
    { "msm6295", "OKI MSM6295 ADPCM [working] [5clown]" },
    { "none", "Disable sound output [working] [all]" },
    { "pcspk", "Primitive 1-bit speaker [working] [7mezzo, magicfly]" },
    { "tia", "Atari TIA two-channel sound [working] [atari2600, atari2600pal, atari2600secam]" },
};
#define COUNT(a) (int)(sizeof (a) / sizeof *(a))

static const GemuArgsDef def = {
    .prog         = "gemu",
    .machines     = machines, .n_machines = COUNT(machines),
    .cpus         = cpus,     .n_cpus     = COUNT(cpus),
    .vgas         = vgas,     .n_vgas     = COUNT(vgas),
    .display_mask = GEMU_DISP_F(GEMU_DISPLAY_WIN16),
    /* -drive/-fda/-floppy: the NES's Famicom Disk System and the Atari
     * 810 load their own .fds/.atr images from the drive's file. */
    .block_devices    = true,
    .block_default_if = GEMU_DRIVE_IF_FLOPPY,
    .block_own_images = true,
    .extra_help =
        "\nArguments:\n"
        "  -m SIZE            Amount of memory i.e. 4K, 32K, 64K, 1M, etc.\n"
        "                     Bare number (64) is treated as kilobytes. Default: 64K.\n"
        "  -rom ADDR:FILE     Load a ROM image at CPU address ADDR\n"
        "  -rom FILE          Load a ROM image (or optional FDS BIOS with -device fds)\n"
        "  -rom DIR           Directory containing ROM files (identified by SHA256)\n"
        "  -start ADDR        Override reset vector and start execution at ADDR\n"
        "  -cartridge FILE    Insert a cartridge (NES: a .nes file; Atari 2600: a\n"
        "                     .bin/.a26 ROM image; Atari 400/800: a raw 4/8/16K\n"
        "                     image or a .car)\n"
        "  -symbols FILE      Load assembler labels for the monitor (DASM -s, VICE)\n"
        "  -fda FILE          Insert a floppy disk image (-floppy is an alias;\n"
        "                     also -drive file=FILE[,if=floppy]): NES -device fds,\n"
        "                     Atari 400/800 -device atari810 (-fdb, -drive\n"
        "                     if=floppy,index=N: drive D<N+1>:, up to D8:)\n"
        "  -tape [ADDR:]FILE  Insert a cassette tape\n"
        "  -cg NAME           Character generator\n"
        "  -vga NAME          Graphics card\n"
        "  -soundhw CHIP      Insert a sound card (2a03: NES, the default; ay8910,\n"
        "                     msm6295: 5clown; pcspk: magicfly, 7mezzo; tia: Atari\n"
        "                     2600; none)\n"
        "  -M nes,-FEATURE    Disable NES feature: sweep_registers, dmc_channel,\n"
        "                     frame_irq, odd_frame_skip\n"
        "  -device NAME       Attach a device (use -device ? to list)\n"
        "ADDR is decimal, or hexadecimal after 0x.  One letter before a colon is\n"
        "a drive: C:\\APPLE1\\BASIC.BIN, 0xE000:C:\\APPLE1\\BASIC.BIN.\n"
        "\nExample commands:\n"
        "  GEMU -M apple1\n"
        "  GEMU -M apple1 -rom 0xFF00:WOZMON.BIN -rom 0xE000:BASIC.BIN\n"
        "  GEMU -M apple1 -m 32K -tape 0x0300:GAME.BIN\n"
        "  GEMU -M atari2600 -cartridge GAME.BIN -device cx40 -device cx30\n"
        "  GEMU -M atari800 -rom C:\\ROMS\\A400 -fda DISK.ATR\n"
        "  GEMU -M kim1 -rom C:\\ROMS\\KIM1\n"
        "  GEMU -M magicfly -rom C:\\ROMS\\MAGICFLY\n"
        "  GEMU -M nes -cartridge GAME.NES\n"
        "  GEMU -M nes -device fds -fda GAME.FDS -device nes-controller\n"
        "  GEMU -M mos -rom 0xF000:TEST.ROM\n",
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
    if (strcmp(name, "ua6527p") == 0) { *out = MOS_CPU_UA6527P; return true; }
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

/* -soundhw: GEMU's parse_soundhw, for the chips here. */
static bool parse_soundhw(const char *hw, MosSoundType *out, uint32_t *mask) {
    if (strcmp(hw, "none") == 0) {
        *out = MOS_SOUND_NONE;
        *mask = 0;
        return true;
    }
    if (strcmp(hw, "2a03") == 0) {
        *out = MOS_SOUND_2A03;
        return true;
    }
    if (strcmp(hw, "pcspk") == 0) {
        *out = MOS_SOUND_PCSPK;
        return true;
    }
    if (strcmp(hw, "tia") == 0) {
        *out = MOS_SOUND_TIA;
        return true;
    }
    /* Composable arcade sound cards (comma-separated, independently present
     * chips that OR together, e.g. "ay8910,msm6295" for 5clown's PSG and
     * ADPCM): these only ever set *mask. */
    char buf[128];
    if (strlen(hw) >= sizeof buf) return false;
    strcpy(buf, hw);
    uint32_t new_mask = 0;
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        if      (strcmp(tok, "ay8910")  == 0) new_mask |= MOS_SOUNDHW_AY8910;
        else if (strcmp(tok, "msm6295") == 0) new_mask |= MOS_SOUNDHW_OKI6295;
        else return false;
    }
    if (new_mask == 0) return false;
    *mask = new_mask;
    return true;
}

/* -device NAME, or (dflt) one of the machine's default devices. */
static bool attach_device(MosConfig *cfg, bool *want_vt100, const char *name, bool dflt) {
    if (strcmp(name, "none") == 0) {
        cfg->devices_none = true;
        cfg->generic_keyboard = false;
        cfg->kim_keyboard = false;
        cfg->fds_enabled = false;
        cfg->atari810 = false;
        cfg->axlon1056 = false;
        *want_vt100 = false;
        cfg->want_wozmon = false;
        cfg->a1ci = false;
        cfg->n_ports = 0;
        cfg->n_a2600_ports = 0;
        cfg->a2600_ports[0] = cfg->a2600_ports[1] = A2600_CTRL_NONE;
        return true;
    }
    /* Atari 2600 controllers: one per jack, left first. */
#ifdef WITH_A2600
    A2600Controller a2600_dev = a26_controller_by_name(name);
#else
    A2600Controller a2600_dev = A2600_CTRL_NONE;
#endif
    if (a2600_dev != A2600_CTRL_NONE) {
        if (cfg->machine != MOS_MACHINE_ATARI2600) {
            gemu_err("gemu: -device %s is supported by atari2600 only\n", name);
            return false;
        }
        if (cfg->n_a2600_ports >= A2600_PORTS) {
            gemu_err("gemu: both controller jacks are already occupied\n");
            return false;
        }
        cfg->devices_none = false;
        cfg->a2600_ports[cfg->n_a2600_ports++] = a2600_dev;
        return true;
    }
    if (strcmp(name, "fds") == 0) {
        cfg->devices_none = false;
        cfg->fds_enabled = true;
        return true;
    }
    /* The Atari 400/800's */
    if (strcmp(name, "atari810") == 0 || strcmp(name, "axlon1056") == 0 ||
        strcmp(name, "keyboard") == 0) {
        if (cfg->machine != MOS_MACHINE_ATARI400) {
            gemu_err("gemu: -device %s is supported by atari400 only\n", name);
            return false;
        }
        cfg->devices_none = false;
        if (name[0] == 'a' && name[1] == 't') {
            cfg->atari810 = true;
            /* each one given is a drive (D1:, D2:, ...); the default is D1: */
            if (!dflt && ++cfg->atari810_given > MOS_ATARI_MAX_DRIVES) {
                gemu_err("gemu: -device atari810: at most %d drives (D1: to D%d:)\n",
                         MOS_ATARI_MAX_DRIVES, MOS_ATARI_MAX_DRIVES);
                return false;
            }
        }
        else if (name[0] == 'a')              cfg->axlon1056 = true;
        else                                  cfg->generic_keyboard = true;
        return true;
    }
    if (strcmp(name, "vt100") == 0) {
        cfg->devices_none = false;
        *want_vt100 = true;
        return true;
    }
    if (strcmp(name, "wozmon") == 0) {
        cfg->devices_none = false;
        cfg->want_wozmon = true;
        return true;
    }
    if (strcmp(name, "a1ci") == 0) {
        cfg->devices_none = false;
        cfg->a1ci = true;
        return true;
    }
    if (strcmp(name, "kim-keypad") == 0 || strcmp(name, "keypad") == 0) {
        cfg->devices_none = false;
        cfg->kim_keyboard = true;
        return true;
    }
    /* (GEMU16: not yet the NES's CRT picture) */
    if (strcmp(name, "crt") == 0 || strcmp(name, "cheap-crt") == 0) {
        gemu_err("gemu: -device %s is not supported on this machine\n", name);
        return false;
    }

    /* The NES's, in its controller ports: taken on any machine, as GEMU
     * does (only the NES looks at them) */
    static const struct { const char *name; NesDeviceType type; } nes_devs[] = {
        {"nes-controller",   NES_DEVICE_CONTROLLER},
        {"zapper",           NES_DEVICE_ZAPPER},
        {"rob",              NES_DEVICE_ROB},
        {"rob-famicom",      NES_DEVICE_ROB_FAMICOM},
        {"famicom-mic",      NES_DEVICE_FC2_MIC},
        {"mouse",            NES_DEVICE_MOUSE},
        {"subor-mouse",      NES_DEVICE_MOUSE},
        {"snes-controller",  NES_DEVICE_SNES_CONTROLLER},
    };
    /* The Famicom keyboard plugs into the expansion port: the controllers
     * stay as they are */
    if (strcmp(name, "famicom-keyboard") == 0) {
        cfg->devices_none = false;
        cfg->famicom_keyboard = true;
        return true;
    }
    NesDeviceType type = NES_DEVICE_NONE;
    for (int d = 0; d < COUNT(nes_devs); d++)
        if (strcmp(name, nes_devs[d].name) == 0) { type = nes_devs[d].type; break; }
    if (type == NES_DEVICE_NONE) {
        gemu_err("gemu: unknown device '%s' (try -device ?)\n", name);
        return false;
    }
    if (cfg->n_ports >= NES_PORTS) {
        gemu_err("gemu: all %d controller ports are already occupied\n", NES_PORTS);
        return false;
    }
    cfg->devices_none = false;
    cfg->ports[cfg->n_ports++] = type;
    return true;
}

/* A machine's default devices: a list, "keyboard,atari810" */
static bool attach_default_devices(MosConfig *cfg, bool *want_vt100, const char *devices) {
    if (cfg->devices_none) return true;
    if (!devices || !devices[0]) return true;
    char buf[128];
    snprintf(buf, sizeof(buf), "%s", devices);
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        while (*tok == ' ' || *tok == '\t') tok++;
        if (*tok && !attach_device(cfg, want_vt100, tok, true))
            return false;
    }
    return true;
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

#ifdef WITH_APPLE1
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
#endif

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
    cfg.devices_none = wants_no_default_devices(rem, nrem);

    bool want_vt100 = false;
    if (args.machine) {
        for (int i = 0; i < COUNT(machine_defs); i++) {
            const MachineDef *md = &machine_defs[i];
            if (strcmp(args.machine, md->name) != 0) continue;
            const char *canon = md->canonical;
            romdb_machine = md->name;
            if      (strcmp(canon, "apple1") == 0)   cfg.machine = MOS_MACHINE_APPLE1;
            else if (strcmp(canon, "nes") == 0)      cfg.machine = MOS_MACHINE_NES;
            else if (strcmp(canon, "mos") == 0)      cfg.machine = MOS_MACHINE_GENERIC;
            else if (strcmp(canon, "kim1") == 0)     cfg.machine = MOS_MACHINE_KIM1;
            else if (strcmp(canon, "5clown") == 0)   cfg.machine = MOS_MACHINE_5CLOWN;
            else if (strcmp(canon, "magicfly") == 0) cfg.machine = MOS_MACHINE_MAGICFLY;
            else if (strcmp(canon, "atari2600") == 0) cfg.machine = MOS_MACHINE_ATARI2600;
            else if (strcmp(canon, "atari400") == 0) cfg.machine = MOS_MACHINE_ATARI400;
            cfg.is_dendy = md->tv && strcmp(md->tv, "dendy") == 0;
            cfg.is_arcade = md->tv && strcmp(md->tv, "vs") == 0;
            cfg.is_pal   = cfg.is_dendy || (md->tv && strcmp(md->tv, "pal") == 0);
            cfg.is_secam = md->tv && strcmp(md->tv, "secam") == 0;
            cfg.is_7mezzo = strcmp(md->name, "7mezzo") == 0;
            cfg.machine_name = md->name;
            if (!args.cpu && md->cpu && !parse_cpu(md->cpu, &cfg.cpu)) {
                gemu_err("gemu: machine '%s' has unknown default cpu '%s'\n", md->name, md->cpu);
                return 1;
            }
            if (!args.vga && md->vga) {
                if      (strcmp(md->vga, "rp2c02")      == 0) cfg.vga = MOS_VGA_RP2C02;
                else if (strcmp(md->vga, "rp2c04-0004") == 0) cfg.vga = MOS_VGA_RP2C04_0004;
            }
            if (md->soundhw && !parse_soundhw(md->soundhw, &cfg.sound, &cfg.sound_hw_mask)) {
                gemu_err("gemu: machine '%s' has unknown default soundhw '%s'\n",
                         md->name, md->soundhw);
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
            /* A -device for a controller port replaces the default
             * controller(s): the 2600's joystick, the NES pad. */
            static const char *const a2600_ctrls[] = { "cx40", "cx10", "cx30", NULL };
            static const char *const nes_ctrls[] = {
                "nes-controller", "zapper", "rob", "rob-famicom",
                "famicom-mic", "mouse", "subor-mouse", "snes-controller", NULL };
            const char *const *ctrls =
                cfg.machine == MOS_MACHINE_ATARI2600 ? a2600_ctrls :
                cfg.machine == MOS_MACHINE_NES ? nes_ctrls : NULL;
            bool user_ctrl = false;
            for (int r = 0; ctrls && r + 1 < nrem; r++)
                for (int c = 0; strcmp(rem[r], "-device") == 0 && ctrls[c]; c++)
                    if (strcmp(rem[r + 1], ctrls[c]) == 0) user_ctrl = true;
            if (!user_ctrl && !attach_default_devices(&cfg, &want_vt100, md->devices))
                return 1;
            break;
        }
    }

    if (args.cpu && !parse_cpu(args.cpu, &cfg.cpu)) {
        gemu_err("gemu: unknown -cpu '%s' (use -cpu ? to list)\n", args.cpu);
        return 1;
    }

    if (args.vga) {
        if      (strcmp(args.vga, "rp2c02")      == 0) cfg.vga = MOS_VGA_RP2C02;
        else if (strcmp(args.vga, "rp2c04-0004") == 0) cfg.vga = MOS_VGA_RP2C04_0004;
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
        } else if (strcmp(rem[i], "-cartridge") == 0) {
            if (i + 1 >= nrem) { gemu_err("gemu: -cartridge requires an argument\n"); return 1; }
            cfg.cart_path = rem[++i];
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
            if (!attach_device(&cfg, &want_vt100, name, false)) return 1;
        } else if (strcmp(rem[i], "-soundhw") == 0) {
            if (i + 1 >= nrem) { gemu_err("gemu: -soundhw requires an argument\n"); return 1; }
            const char *hw = rem[++i];
            if (is_help(hw)) {
                gemu_print_table("Available sound hardware", soundhws, COUNT(soundhws));
                return 0;
            }
            if (!parse_soundhw(hw, &cfg.sound, &cfg.sound_hw_mask)) {
                gemu_err("gemu: unknown -soundhw '%s' (use -soundhw ? to list)\n", hw);
                return 1;
            }
            cfg.sound_explicit = true;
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

    if (cfg.machine == MOS_MACHINE_NES) {
        if (!cfg.devices_none && cfg.n_ports == 0) {
            cfg.ports[cfg.n_ports++] = NES_DEVICE_CONTROLLER;
        } else if (!cfg.devices_none && cfg.n_ports == 1 &&
                   (cfg.ports[0] == NES_DEVICE_ZAPPER || cfg.ports[0] == NES_DEVICE_ROB ||
                    cfg.ports[0] == NES_DEVICE_ROB_FAMICOM)) {
            /* Zapper and R.O.B. go in port 2, with a controller to play */
            cfg.ports[1] = cfg.ports[0];
            cfg.ports[0] = NES_DEVICE_CONTROLLER;
            cfg.n_ports  = 2;
        }
    }

    /* The floppy drives from -fda / -fdb / -drive (gemu/drive.h): the NES's
     * FDS takes floppy0, the Atari's 810s floppy0-7 (D1: to D8:, a disk for
     * one adding the drives up to it).  An empty one (-drive if=floppy)
     * starts without a disk. */
    GemuDrive *floppy0 = gemu_drive_get(GEMU_DRIVE_IF_FLOPPY, 0, 0);
    bool atari_floppy = false;
    if (cfg.machine == MOS_MACHINE_ATARI400) {
        int n = cfg.atari810 ? (cfg.atari810_given > 1 ? cfg.atari810_given : 1) : 0;
        for (int u = 0; u < MOS_ATARI_MAX_DRIVES; u++) {
            GemuDrive *d = u ? gemu_drive_get(GEMU_DRIVE_IF_FLOPPY, 0, u) : floppy0;
            if (!d) continue;
            atari_floppy = true;
            if (u + 1 > n) n = u + 1;
            if (gemu_drive_filename(d)[0]) cfg.atari_disk[u].path = gemu_drive_filename(d);
            cfg.atari_disk[u].readonly = gemu_drive_readonly(d);
            cfg.atari_disk[u].snapshot = gemu_drive_snapshot(d);
        }
        cfg.atari_drives = n;
    } else if (floppy0 && gemu_drive_filename(floppy0)[0]) {
        cfg.fda_path = gemu_drive_filename(floppy0);
    }
    if (!gemu_drive_check_unclaimed(args.machine ? args.machine : "nes"))
        return 1;
    if (floppy0 && cfg.machine != MOS_MACHINE_NES && cfg.machine != MOS_MACHINE_ATARI400) {
        gemu_err("gemu: -fda: machine type '%s' has no floppy drive\n",
                 args.machine ? args.machine : "?");
        return 1;
    }

    if (cfg.machine == MOS_MACHINE_NES) {
        if (!cfg.cart_path && !cfg.fds_enabled) {
            bool have_chips = cfg.is_arcade && cfg.n_roms > 0;
            if (!have_chips) {
                if (cfg.is_arcade)
                    gemu_err("gemu: arcade machine requires a ROM set: -rom /path/to/roms/\n");
                else
                    gemu_err("gemu: NES requires -cartridge FILE.nes or -device fds\n");
                return 1;
            }
        }
        if (floppy0 && !cfg.fds_enabled) {
            gemu_err("gemu: -fda requires -device fds\n");
            return 1;
        }
    } else if (cfg.machine == MOS_MACHINE_ATARI2600) {
        if (!cfg.cart_path) {
            gemu_err("gemu: atari2600 requires -cartridge FILE (a .bin/.a26 ROM image)\n");
            return 1;
        }
    } else if (cfg.machine == MOS_MACHINE_ATARI400 && atari_floppy && !cfg.atari810) {
        gemu_err("gemu: a floppy (-fda, -fdb, -drive if=floppy) requires -device atari810\n");
        return 1;
    } else if (cfg.machine != MOS_MACHINE_APPLE1 && cfg.n_roms == 0) {
        gemu_err("gemu: no ROM specified\n"
                 "  Load a single file:  -rom ADDR:FILE\n"
                 "  Load from directory: -rom /path/to/roms/\n");
        return 1;
    }
    if (cfg.want_wozmon && cfg.machine != MOS_MACHINE_KIM1) {
        gemu_err("gemu: -device wozmon is currently supported by KIM-1 only\n");
        return 1;
    }
    if (cfg.a1ci && cfg.machine != MOS_MACHINE_APPLE1) {
        gemu_err("gemu: -device a1ci is supported by Apple I only\n");
        return 1;
    }
    if (cfg.tape_path && cfg.machine == MOS_MACHINE_APPLE1 && !cfg.a1ci) {
        gemu_err("gemu: Apple I -tape requires -device a1ci\n");
        return 1;
    }
    if (cfg.want_wozmon) {
        if (!cfg.has_start_addr) {
            cfg.start_addr     = 0x1AA0u;
            cfg.has_start_addr = true;
        }
        want_vt100 = true;    /* WozMon requires a serial terminal for I/O */
    }

    Vt100State *vt100 = NULL;
#ifndef MOS_VT100
    if (want_vt100) {
        gemu_err("gemu: -device vt100 is not available here\n");
        return 1;
    }
#else
    GemuSerial  vt100_serial;
    if (want_vt100) {
        /* The Apple I does all its I/O through the terminal, so it's the main
         * window there; elsewhere it's a serial console beside the machine's. */
        const char *vt_role = cfg.machine == MOS_MACHINE_APPLE1 ? NULL
                            : cfg.want_wozmon ? "Wozniak Monitor"
                            : "VT100 Terminal";
        vt100 = vt100_create(cfg.display_type, vt_role);
        if (!vt100) return 1;
        vt100_as_serial(vt100, &vt100_serial);
        cfg.serial = &vt100_serial;
    }
#endif

    int rc = 0;
    switch (cfg.machine) {
#ifdef WITH_APPLE1
    case MOS_MACHINE_APPLE1: {
        Apple1State *s = NULL;
        if (!cfg.machine_opts || no_settings(cfg.machine_opts))
            s = apple1_create(&cfg);
        if (!s) { vt100_destroy(vt100); return 1; }
        apple1_run(s, &cfg);
        apple1_destroy(s);
        break;
    }
#endif
#ifdef WITH_KIM1
    case MOS_MACHINE_KIM1: {
        Kim1State *s = kim1_create(&cfg);
        if (!s) { vt100_destroy(vt100); return 1; }
        kim1_run(s, &cfg);
        kim1_destroy(s);
        break;
    }
#endif
#ifdef WITH_MFLY
    case MOS_MACHINE_MAGICFLY: {
        MagicflyState *s = magicfly_create(&cfg);
        if (!s) { vt100_destroy(vt100); return 1; }
        magicfly_run(s, &cfg);
        magicfly_destroy(s);
        break;
    }
#endif
#ifdef WITH_5CLOWN
    case MOS_MACHINE_5CLOWN: {
        FiveClownState *s = fiveclown_create(&cfg);
        if (!s) { vt100_destroy(vt100); return 1; }
        fiveclown_run(s, &cfg);
        fiveclown_destroy(s);
        break;
    }
#endif
#ifdef WITH_A2600
    case MOS_MACHINE_ATARI2600: {
        Atari2600State *s = atari2600_create(&cfg);
        if (!s) { vt100_destroy(vt100); return 1; }
        atari2600_run(s, &cfg);
        atari2600_destroy(s);
        break;
    }
#endif
#ifdef MOS_NES
    case MOS_MACHINE_NES: {
        NesState *s = nes_create(&cfg);
        if (!s) { vt100_destroy(vt100); return 1; }
        nes_run(s, &cfg);
        nes_destroy(s);
        break;
    }
#endif
#ifdef WITH_A400
    case MOS_MACHINE_ATARI400: {
        Atari400State *s = atari400_create(&cfg);
        if (!s) { vt100_destroy(vt100); return 1; }
        atari400_run(s, &cfg);
        atari400_destroy(s);
        break;
    }
#endif
#ifdef WITH_NONE
    case MOS_MACHINE_GENERIC: {
        MosGenericState *s = mos_generic_create(&cfg);
        if (!s) { vt100_destroy(vt100); return 1; }
        mos_generic_run(s, &cfg);
        mos_generic_destroy(s);
        break;
    }
#endif
    default:
        gemu_err("gemu: machine '%s' not yet implemented\n", cfg.machine_name);
        rc = 1;
    }

    vt100_destroy(vt100);
    return rc;
}
