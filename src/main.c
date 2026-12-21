/*
 * main.c - a core: GCFAMILY.EXE (GCCHIP8, GCRCA, GCMOS), the emulator of one
 * family's machines (built once per family, HAVE_FAMILY its one define).
 * GEMU.EXE, the launcher (launcher.c), starts it for -M NAME; it runs on
 * its own as well, with the same command line.
 *
 * In the real-mode builds, a program instead: GPROGRAM.EXE (GNES, GVIP ...),
 * one machine or a few of a family's, which runs its default machine
 * without -M (src/programs.h).
 */
#include "gemu/gemu.h"
#include "gemu/args.h"
#include "gemu/console.h"
#include "gemu/monitor.h"
#include "gemu/util.h"
#ifdef GEMU_DOS
#include "gemu/dos.h"
#else
#include "gemu/video_win16.h"
#endif
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "programs.h"

#ifndef GEMU_DOS
HINSTANCE gemu_win16_instance, gemu_win16_previous;
int       gemu_win16_show;
#endif

#if defined(HAVE_CHIP8)
#define CORE_NAME "GCCHIP8"
int chip8_setup(int argc, char *argv[]);
#elif defined(HAVE_RCA)
#define CORE_NAME "GCRCA"
int rca_setup(int argc, char *argv[]);
#elif defined(HAVE_MOS)
#define CORE_NAME "GCMOS"
int mos_setup(int argc, char *argv[]);
#else
#error "a core: HAVE_CHIP8, HAVE_RCA or HAVE_MOS"
#endif
#ifdef GEMU_PROGRAM
#undef CORE_NAME
#define CORE_NAME GEMU_PROGRAM
#endif

typedef int (*SetupFn)(int argc, char *argv[]);

typedef struct {
    const char *name;
    SetupFn     fn;
    const char *desc;
} MachineEntry;

/* This core's family's machines (a program's: of those, its own) */
#ifdef HAVE_CHIP8
#define M_CHIP8(name, desc) { name, chip8_setup, desc },
#else
#define M_CHIP8(name, desc)
#endif
#ifdef HAVE_RCA
#define M_RCA(name, desc) { name, rca_setup, desc },
#else
#define M_RCA(name, desc)
#endif
#ifdef HAVE_MOS
#define M_MOS(name, desc) { name, mos_setup, desc },
#else
#define M_MOS(name, desc)
#endif
#define GEMU_MACHINE(family, program, name, desc) GEMU_IN_##program(M_##family(name, desc))

static const MachineEntry MACHINES[] = {
#include "machines.inc"
};
#undef GEMU_MACHINE

#ifdef GEMU_ONLY
/* Every machine's program, to say which one has a machine this hasn't */
typedef struct { const char *name, *program; } MachineProgram;
#define GEMU_MACHINE(family, program, name, desc) { name, #program },
static const MachineProgram PROGRAMS[] = {
#include "machines.inc"
};
#undef GEMU_MACHINE
#endif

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

static void machine_spec_name(const char *spec, char *out, size_t out_sz) {
    const char *comma = strchr(spec, ',');
    size_t len = comma ? (size_t)(comma - spec) : strlen(spec);
    if (len >= out_sz) len = out_sz - 1;
    memcpy(out, spec, len);
    out[len] = '\0';
}

/* ── Entry point ─────────────────────────────────────────────────────────── */

#ifdef GEMU_LITE
void gemu_lite_warning(void);                 /* core/src/lite.c */
#endif

static int gemu_main(int argc, char *argv[]) {
    /* --disable-warnings: taken out here, so no machine sees it (GEMU's) */
    bool warnings = true;
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "--disable-warnings") == 0) {
            warnings = false;
            memmove(&argv[i], &argv[i + 1], (size_t)(argc - i) * sizeof(*argv));  /* and the NULL */
            argc--;
            i--;
        }
#ifdef GEMU_LITE
    /* GEMU Lite: real mode (core/src/lite.c) */
    if (warnings) gemu_lite_warning();
#else
    (void)warnings;
#endif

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

    /* -display ? without -M: the displays this core's machines take.  They
     * all share one family parser, which lists them and exits. */
    if (!machine_name && N_MACHINES > 0)
        for (int i = 1; i < argc - 1; i++)
            if (strcmp(argv[i], "-display") == 0 &&
                (strcmp(argv[i + 1], "?") == 0 || strcmp(argv[i + 1], "help") == 0)) {
                char *list[4];
                list[0] = argv[0]; list[1] = argv[i]; list[2] = argv[i + 1]; list[3] = NULL;
                return MACHINES[0].fn(3, list);
            }

#ifdef GEMU_PROGRAM_DEFAULT
    /* A program's machine without -M, its default (with nothing at all
     * given, the usage still) */
    static char *with_m[GEMU_MAX_ARGS + 2];
    if (!machine_name && argc > 1 && argc < GEMU_MAX_ARGS) {
        with_m[0] = argv[0];
        with_m[1] = "-M";
        with_m[2] = GEMU_PROGRAM_DEFAULT;
        memcpy(&with_m[3], &argv[1], (size_t)argc * sizeof(*argv));   /* and the NULL */
        argv = with_m;
        argc += 2;
        machine_name = GEMU_PROGRAM_DEFAULT;
    }
#endif

    if (!machine_name) {
        gemu_print_usage(argv[0]);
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
#ifdef GEMU_ONLY
    for (int i = 0; i < (int)(sizeof PROGRAMS / sizeof *PROGRAMS); i++)
        if (strcmp(base_machine, PROGRAMS[i].name) == 0) {
            if (strcmp(PROGRAMS[i].program, "NONE") == 0)
                gemu_err("gemu: machine '%s' is not available in Real Mode\n", base_machine);
            else
                gemu_err("gemu: machine '%s' is in G%s.EXE, not %s\n",
                         base_machine, PROGRAMS[i].program, CORE_NAME);
            return 1;
        }
#endif
    gemu_err("gemu: unknown machine '%s' (use -M ? to list)\n", base_machine);
    return 1;
}

#ifdef GEMU_DOS
/* (DOS: the words as typed, the program's own path kept for GEMU.INI and
 * the files beside it) */
int main(int argc, char *argv[]) {
    gemu_dos_argv0 = argv[0];
    argv[0] = CORE_NAME;
    int ret = gemu_main(argc, argv);
    gemu_console_show();
    return ret;
}
#else
/* WinMain gets its command line in one piece, without the program's name:
 * split it at blanks, except inside double quotes. */
static int split_command_line(const char *s, char *buf, char *argv[], int max) {
    int argc = 0;
    argv[argc++] = CORE_NAME;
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
#ifdef GEMU_REALMODE
    /* Real mode moves a program's memory while it waits for a message; the
       large model's far pointers into DGROUP (its statics, its stack) must
       stay where they point. */
    LockData(0);
    /* ...and the C library's heap segments too: grown only where they are
       (in protected mode a segment that moves keeps its selector, so the
       library lets GlobalReAlloc move it; in real mode the library's far
       pointers into it would be left at its old address) */
    __win_realloc_flags = 0;
    /* The launcher's WinExec() returns when this first yields: yield at once,
       so that it ends, and gives back its memory, before the machine is
       made (in 640 KB there isn't room for both). */
    {
        MSG msg;
        for (int i = 0; i < 4; i++) {
            while (PeekMessage(&msg, 0, 0, 0, PM_REMOVE)) DispatchMessage(&msg);
            Yield();
        }
    }
#endif

    char *buf = malloc(strlen(command_line) + 2);
    if (!buf) return 1;
    int ret = gemu_main(split_command_line(command_line, buf, argv, GEMU_MAX_ARGS), argv);
    gemu_console_show();
    return ret;
}
#endif
