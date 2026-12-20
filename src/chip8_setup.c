#include "chip8.h"
#include "octo.h"
#include "gemu/gemu.h"
#include "gemu/args.h"
#include "gemu/console.h"
#include "gemu/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Device registry ─────────────────────────────────────────────────────── */

static const GemuDevDesc machines[] = {
    {"chip8", "Generic CHIP-8 interpreter"},
};
static const GemuDevDesc cpus[] = {
    {"chip8", "CHIP-8 bytecode interpreter (TCG-accelerated)"},
};
static const GemuArgsDef def = {
    .prog       = "gemu",
    .machines   = machines,  .n_machines = (int)(sizeof machines / sizeof *machines),
    .cpus       = cpus,      .n_cpus     = 1,
    .display_mask = GEMU_DISP_F(GEMU_DISPLAY_WIN16),
    .extra_help =
        "\nCHIP-8 options:\n"
        "  -rom FILE         The program (.ch8, or Octo source .8o); a bare FILE\n"
        "                    works too\n"
        "  -hz N, -speed N   Instructions per frame (default 10; 30 for .8o)\n"
        "  -fg RRGGBB, -bg RRGGBB  Pixel colours\n"
        "  -quirk-shift      8XY6/8XYE shift VX in place, as on SCHIP (default:\n"
        "                    VX = VY shifted, as on the COSMAC VIP)\n"
        "  -quirk-jump       BXNN jumps to XNN + VX, as on SCHIP (default: BNNN\n"
        "                    jumps to NNN + V0)\n"
        "Memory is the VIP's 4 KB; programs load at 200h.\n"
        "\nExample:\n"
        "  GEMU -M chip8 -rom PONG.CH8\n",
};

/* ── Chip8-specific extra flags ──────────────────────────────────────────── */

int chip8_setup(int argc, char *argv[]) {
    Chip8Config cfg = {
        .cpu_hz        = 0,
        .display_type  = GEMU_DISPLAY_WIN16,
        .display_scale = 0,          /* 0 = 1x unless -scale */
        .quirk_shift   = false,
        .quirk_jump    = false,
        .fg_argb       = 0,
        .bg_argb       = 0xFF000000UL,
    };

    GemuArgs args;
    memset(&args, 0, sizeof(args));
    args.display_type  = cfg.display_type;
    args.display_scale = cfg.display_scale;

    char *rem[GEMU_MAX_ARGS]; int nrem = 0;
    if (!gemu_args_parse(argc, argv, &def, &args, &nrem, rem))
        return 1;
    if (args.machine_opts) {
        gemu_err("gemu: -M machine feature options are not supported for CHIP-8 machines\n");
        return 1;
    }

    cfg.rom_path     = args.rom_path;
    cfg.display_type = args.display_type;
    cfg.no_shutdown  = args.no_shutdown;
    cfg.display_scale = args.display_scale;

    for (int i = 0; i < nrem; i++) {
        if (strcmp(rem[i], "-rom") == 0) {
            if (i + 1 >= nrem) { gemu_err("gemu: -rom requires an argument\n"); return 1; }
            if (cfg.rom_path && strcmp(cfg.rom_path, rem[i + 1]) != 0) {
                gemu_err("gemu: two programs given ('%s' and -rom '%s'); give one\n",
                        cfg.rom_path, rem[i + 1]);
                return 1;
            }
            cfg.rom_path = rem[++i];
        } else if ((strcmp(rem[i], "-hz") == 0 || strcmp(rem[i], "-speed") == 0) && i + 1 < nrem) {
            int cpf = atoi(rem[++i]);
            cfg.cpu_hz = (cpf > 0) ? cpf : -1;
        } else if (strcmp(rem[i], "-m") == 0) {
            gemu_err("gemu: -m: CHIP-8 memory is fixed at 4 KB (12-bit addresses)\n");
            return 1;
        } else if (strcmp(rem[i], "-quirk-shift") == 0) {
            cfg.quirk_shift = true;
        } else if (strcmp(rem[i], "-quirk-jump") == 0) {
            cfg.quirk_jump = true;
        } else if (strcmp(rem[i], "-fg") == 0 && i + 1 < nrem) {
            cfg.fg_argb = 0xFF000000UL | (uint32_t)strtoul(rem[++i], NULL, 16);
        } else if (strcmp(rem[i], "-bg") == 0 && i + 1 < nrem) {
            cfg.bg_argb = 0xFF000000UL | (uint32_t)strtoul(rem[++i], NULL, 16);
        } else {
            gemu_err("gemu: unknown option '%s' (try -h)\n", rem[i]);
            return 1;
        }
    }

    {
        bool is_8o = cfg.rom_path && gemu_path_has_ext(cfg.rom_path, ".8o");
        if (cfg.cpu_hz <= 0)
            cfg.cpu_hz = is_8o ? OCTO_DEFAULT_CPF : CHIP8_DEFAULT_CPF;
        if (!cfg.fg_argb)
            cfg.fg_argb = is_8o ? OCTO_DEFAULT_FG_ARGB : 0xFFFFFFFFUL;
    }

    if (!cfg.rom_path) {
        gemu_err("gemu: no ROM specified (-rom FILE)\n");
        return 1;
    }

    Chip8Machine *s = chip8_machine_create(&cfg);
    if (!s) return 1;

    chip8_machine_run(s, &cfg);
    chip8_machine_destroy(s);

    return 0;
}
