#include "vip.h"
#include "input/rca_keyboard.h"
#include "gemu/gemu.h"
#include "gemu/args.h"
#include "gemu/console.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Device registry ─────────────────────────────────────────────────────── */

static const GemuDevDesc machines[] = {
    {"vip", "RCA COSMAC VIP (1977)"},
};
static const GemuDevDesc cpus[] = {
    {"cdp1802", "RCA CDP1802 COSMAC"},
};
static const GemuDevDesc vgas[] = {
    {"cdp1861", "RCA CDP1861 Pixie (64x128 px, DMA-driven, NTSC 60 Hz)"},
    {"cdp1869", "RCA CDP1869/1870 VIS (tile-based colour display, PAL/NTSC)"},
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
        "ADDR is decimal, or hexadecimal after 0x.  One letter before a colon is\n"
        "a drive: C:\\VIP\\GAME.BIN, 0x0200:C:\\VIP\\GAME.BIN.\n"
        "\nExample commands:\n"
        "  GEMU -M vip -device vip-keypad -rom GAME.BIN\n"
        "  GEMU -M vip -vga cdp1869 -rom FPBCOLOR.BIN\n"
        "  GEMU -M vip -device keypad -rom 0x8000:MONITOR.ROM -rom 0x0000:CHIP8.BIN\n"
        "       -rom 0x0200:GAME.CH8   (with nothing at 0x0000: the monitor)\n",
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
static void infer_rom_addr(const char *path, uint32_t *addr) {
    uint8_t header[3];
    FILE *f = fopen(path, "rb");
    if (!f) {
        gemu_err("gemu: failed to open '%s'\n", path);
        return;
    }
    if (fread(header, 1, sizeof(header), f) == sizeof(header) &&
        header[0] == 0xF8 && header[2] >= 0xB0 && header[2] <= 0xBF)
        *addr = (uint32_t)header[1] << 8;
    fclose(f);
}

static bool parse_rom_arg(RcaConfig *cfg, const char *arg) {
    uint32_t addr = 0;
    const char *path;
    int r = gemu_parse_addr_arg("gemu", arg, &addr, &path);
    if (r < 0) return false;
    if (r == 0) infer_rom_addr(arg, &addr);
    return add_rom(cfg, addr, path);
}

static bool parse_soundhw(const char *name, RcaSoundHwType *out) {
    if (strcmp(name, "pcspk") == 0) { *out = RCA_SOUND_PCSPK; return true; }
    if (strcmp(name, "none")  == 0) { *out = RCA_SOUND_NONE;  return true; }
    return false;
}

static bool is_help(const char *v) {
    return strcmp(v, "?") == 0 || strcmp(v, "help") == 0;
}

/* ── rca_setup ───────────────────────────────────────────────────────────── */

int rca_setup(int argc, char *argv[]) {
    static const char *const with_value[] = {
        "-rom", "-load-addr", "-start", "-device", "-soundhw", "-tape" };
    static RcaConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.machine  = RCA_MACHINE_COSMAC_VIP;
    cfg.cpu      = RCA_CPU_CDP1802;
    cfg.vga      = RCA_VGA_CDP1861;
    cfg.keyboard = RCA_KEYBOARD_VP601;
    cfg.sound_hw = RCA_SOUND_PCSPK;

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
    if (args.vga && strcmp(args.vga, "cdp1869") == 0) cfg.vga = RCA_VGA_CDP1869;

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
            if (!parse_rom_arg(&cfg, v)) return 1;
        } else if (strcmp(a, "-load-addr") == 0) {
            positional_addr = strtoul(v, NULL, 0);
        } else if (strcmp(a, "-start") == 0) {
            cfg.start_addr = (uint16_t)strtoul(v, NULL, 0);
            cfg.has_start_addr = true;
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
    if (cfg.n_roms == 0) {
        gemu_err("gemu: no ROMs provided for 'vip' (-rom [ADDR:]FILE)\n");
        return 1;
    }

    RcaVipState *s = rca_vip_create(&cfg);
    if (!s) return 1;
    rca_machine_run(s);
    rca_vip_destroy(s);
    return 0;
}
