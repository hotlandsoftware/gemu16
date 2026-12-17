#include "gemu/gemu.h"
#include "gemu/args.h"
#include "gemu/console.h"
#include "gemu/monitor.h"
#include "gemu/util.h"
#include "gemu/video_win16.h"
#include <commdlg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

HINSTANCE gemu_win16_instance, gemu_win16_previous;
int       gemu_win16_show;

int chip8_setup(int argc, char *argv[]);
int rca_setup(int argc, char *argv[]);
int mos_setup(int argc, char *argv[]);

typedef int (*SetupFn)(int argc, char *argv[]);

typedef struct {
    const char *name;
    SetupFn     fn;
    const char *desc;
} MachineEntry;

static const MachineEntry MACHINES[] = {
    { "5clown", mos_setup, "Five Clown (1993) [working]" },
    { "7mezzo", mos_setup, "7 e Mezzo (alias for magicfly) [working]" },
    { "altair2", rca_setup, "Cidelsa Altair II (1981)" },
    { "apollo80", rca_setup, "Academy Apollo 80 (1978) [working]" },
    { "apple1", mos_setup, "Apple I (1976)" },
    { "atari2600", mos_setup, "Atari 2600/Video Computer System (1977) (NTSC) [working]" },
    { "atari2600pal", mos_setup, "Atari 2600 Video Computer System (1978) (PAL) [working]" },
    { "atari2600secam", mos_setup, "Atari 2600 Video Computer System (1983) (SECAM) [working]" },
    { "atari400", mos_setup, "Atari 400 (1979) (OS rev B) [imperfect]" },
    { "atari400a", mos_setup, "Atari 400 (1979) (OS rev A) (alias for atari400) [imperfect]" },
    { "atari800", mos_setup, "Atari 800 (1979) (alias for atari400) [imperfect]" },
    { "chip8", chip8_setup, "Generic CHIP-8 interpreter [working]" },
    { "cm1200", rca_setup, "Conic M-1200 (1978) (alias for studio2)" },
    { "dendy", mos_setup, "Dendy NES Famiclone (1992) (alias for nes) [working]" },
    { "destroyer", rca_setup, "Cidelsa Destroyer (1981)" },
    { "famicom", mos_setup, "Nintendo Family Computer (1983) (alias for nes) [working]" },
    { "kim1", mos_setup, "KIM-1 single-board computer (1976) [working]" },
    { "magicfly", mos_setup, "Magic Fly [working]" },
    { "mos", mos_setup, "Generic MOS 6502 machine (flat 64 KB) [preliminary]" },
    { "mpt02", rca_setup, "Victory MPT-02 (1978) (alias for studio2)" },
    { "mpt02j", rca_setup, "Hanimex MPT-02 (1978) (alias for studio2)" },
    { "mtc9016", rca_setup, "Mustang 9016 (1978) (alias for studio2)" },
    { "nes", mos_setup, "Nintendo Entertainment System (1985) (NTSC) [working]" },
    { "nespal", mos_setup, "Nintendo Entertainment System (1986) (PAL) (alias for nes) [working]" },
    { "pecom32", rca_setup, "Pecom 32 (1985)" },
    { "pecom64", rca_setup, "Pecom 64 (1985) (alias for pecom32)" },
    { "rca", rca_setup, "Generic RCA COSMAC machine (flat 64 KB) [preliminary]" },
    { "sm1200", rca_setup, "Sheen M1200 (1978) (alias for studio2)" },
    { "studio2", rca_setup, "RCA Studio II (1977)" },
    { "vip", rca_setup, "RCA COSMAC VIP (1977)" },
    { "visicom", rca_setup, "Visicom COM-100 (1978) (alias for studio2) [working]" },
    { "vsskatekids", mos_setup, "VS. Skate Kid Bros. (1988) (arcade hack) (alias for nes) [working]" },
    { "vssmb", mos_setup, "VS. Super Mario Bros. (1986) (arcade) (alias for nes) [working]" },
};

#define N_MACHINES ((int)(sizeof MACHINES / sizeof *MACHINES))

/* ── Usage / machine listing ─────────────────────────────────────────────── */

static void print_machines(void) {
    GemuDevDesc tmp[N_MACHINES];
    for (int i = 0; i < N_MACHINES; i++) {
        tmp[i].name = MACHINES[i].name;
        tmp[i].desc = MACHINES[i].desc;
    }
    gemu_print_table("Available machines (-M <machine>)", tmp, N_MACHINES);
}

static void print_usage(void) {
    gemu_out("GEMU v" GEMU_VERSION_STR " - Generic EMUlator\n"
             "Usage: GEMU -M <machine> [options] [rom]\n\n");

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

static void machine_spec_name(const char *spec, char *out, size_t out_sz) {
    const char *comma = strchr(spec, ',');
    size_t len = comma ? (size_t)(comma - spec) : strlen(spec);
    if (len >= out_sz) len = out_sz - 1;
    memcpy(out, spec, len);
    out[len] = '\0';
}

/* ── No arguments ────────────────────────────────────────────────────────────
 * GEMU opens its Machine Manager then.  Here, started from Program Manager
 * or File Manager by a double click, it asks for a program: its
 * extension says which machine, or else the kind of files listed.  NULL:
 * cancelled. */
static const char *choose_program(char *path, size_t len) {
    OPENFILENAME ofn;
    memset(&ofn, 0, sizeof(ofn));
    path[0] = 0;
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = "CHIP-8 programs (*.ch8;*.8o)\0*.ch8;*.8o\0"
                      "COSMAC VIP programs (*.bin;*.rom;*.vip)\0*.bin;*.rom;*.vip\0All files (*.*)\0*.*\0";
    ofn.lpstrFile   = path;
    ofn.nMaxFile    = len;
    ofn.lpstrTitle  = "GEMU - Open a program";
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileName(&ofn)) return NULL;
    if (gemu_path_has_ext(path, ".ch8") || gemu_path_has_ext(path, ".8o")) return "chip8";
    if (gemu_path_has_ext(path, ".bin") || gemu_path_has_ext(path, ".rom") ||
        gemu_path_has_ext(path, ".vip")) return "vip";
    return ofn.nFilterIndex == 2 ? "vip" : "chip8";
}

/* ── Entry point ─────────────────────────────────────────────────────────── */

static int gemu_main(int argc, char *argv[]) {
    if (argc == 1) {
        static char path[260];
        static char *args[] = { "GEMU", "-M", "chip8", "-rom", path, NULL };
        const char *machine = choose_program(path, sizeof(path));
        if (!machine) return 0;
        args[2] = (char *)machine;
        return gemu_main(5, args);
    }

    /* -D FILE: taken out here, so no machine sees it */
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "-D") == 0) {
            if (i + 1 >= argc) {
                gemu_err("gemu: -D requires an argument\n");
                return 1;
            }
            if (!gemu_log_open(argv[i + 1])) {
                gemu_err("gemu: cannot write '%s'\n", argv[i + 1]);
                return 1;
            }
            memmove(&argv[i], &argv[i + 2], (size_t)(argc - i - 1) * sizeof(*argv));  /* and the NULL */
            argc -= 2;
            i--;
        }

    /* Scan for -M <machine> */
    const char *machine_name = NULL;
    for (int i = 1; i < argc - 1; i++)
        if (strcmp(argv[i], "-M") == 0) {
            machine_name = argv[i + 1];
            break;
        }

    if (!machine_name) {
        print_usage();
        return 1;
    }

    /* -M ? lists all machines */
    if (strcmp(machine_name, "?") == 0) {
        print_machines();
        return 0;
    }

    /* Dispatch via -M */
    char base_machine[64];
    machine_spec_name(machine_name, base_machine, sizeof(base_machine));
    for (int i = 0; i < N_MACHINES; i++)
        if (strcmp(base_machine, MACHINES[i].name) == 0) {
            gemu_monitor_set_machine(base_machine);
            return MACHINES[i].fn(argc, argv);
        }
    gemu_err("gemu: unknown machine '%s' (use -M ? to list)\n", base_machine);
    return 1;
}

/* WinMain gets its command line in one piece, without the program's name:
 * split it at blanks, except inside double quotes. */
static int split_command_line(const char *s, char *buf, char *argv[], int max) {
    int argc = 0;
    argv[argc++] = "GEMU";
    while (argc < max - 1) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        argv[argc++] = buf;
        bool quoted = false;
        for (; *s && (quoted || (*s != ' ' && *s != '\t')); s++) {
            if (*s == '"') quoted = !quoted;
            else *buf++ = *s;
        }
        *buf++ = 0;
    }
    argv[argc] = NULL;
    return argc;
}

int PASCAL WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command_line, int show) {
    static char *argv[GEMU_MAX_ARGS];
    gemu_win16_instance = instance;
    gemu_win16_previous = previous;
    gemu_win16_show = show;

    char *buf = malloc(strlen(command_line) + 2);
    if (!buf) return 1;
    int ret = gemu_main(split_command_line(command_line, buf, argv, GEMU_MAX_ARGS), argv);
    gemu_console_show();
    return ret;
}
