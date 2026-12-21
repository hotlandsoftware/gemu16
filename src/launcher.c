/*
 * launcher.c - GEMU.EXE, the launcher.  The machines are in the cores,
 * GCFAMILY.EXE (main.c, once per family: GCCHIP8, GCRCA, GCMOS), each
 * installed or not on its own; GEMU.EXE knows every machine (machines.inc)
 * and which family's core runs it, and:
 *
 *   GEMU -M NAME ...   starts NAME's core with the whole command line
 *   GEMU -M ?          lists the machines of the cores it finds
 *   GEMU               asks for a program (GEMU's Machine Manager is a
 *                      window of its own; here, as before, a file to run)
 *   GEMU -h            the usage, and which cores are there
 *
 * Cores are found beside GEMU.EXE, then on PATH.  (GEMU's launcher on Win32s
 * can't start one - it can't wait for it; Windows 3.1 itself can, WinExec,
 * and GEMU.EXE needn't wait: the core is on its own from there.  In DOS
 * the core takes GEMU.EXE's place, its memory too.)
 *
 * In the real-mode builds the machines are in programs, GPROGRAM.EXE (GNES,
 * GVIP ...: src/programs.h), and those are what GEMU.EXE starts instead.
 */
#include "gemu/gemu.h"
#include "gemu/args.h"
#include "gemu/console.h"
#include "gemu/util.h"
#ifdef GEMU_DOS
#include "gemu/dos.h"
#include "dos_text.h"
#include <io.h>
#include <process.h>
#else
#include "gemu/video_win16.h"
#include <commdlg.h>
#endif
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifndef GEMU_DOS
HINSTANCE gemu_win16_instance, gemu_win16_previous;
int       gemu_win16_show;
#endif

typedef struct { const char *name, *family, *desc; } LauncherMachine;

/* (family: the core's GCFAMILY; real mode's, the program's GPROGRAM) */
#ifdef GEMU_REALMODE
#define GEMU_MACHINE(family, program, name, desc) { name, #program, desc },
#define CORE_PREFIX "G"
#else
#define GEMU_MACHINE(family, program, name, desc) { name, #family, desc },
#define CORE_PREFIX "GC"
#endif
static const LauncherMachine machines[] = {
#include "machines.inc"
    { NULL, NULL, NULL }
};
#undef GEMU_MACHINE

/* in no real-mode program (machines.inc's NONE) */
static bool no_program(const LauncherMachine *m) {
#ifdef GEMU_REALMODE
    return strcmp(m->family, "NONE") == 0;
#else
    (void)m;
    return false;
#endif
}

/* ── Installed cores ─────────────────────────────────────────────────────── */

#define MAX_FAMILIES 16
static struct { const char *family; char *path; } cores[MAX_FAMILIES];
static int n_cores;

/* "GCMOS.EXE" (real mode: "GNES.EXE") */
static const char *core_name(const char *family, char *buf, size_t len) {
    snprintf(buf, len, CORE_PREFIX "%s.EXE", family);
    return buf;
}

/* dir (len bytes) and name, if the file is there (malloc'd), else NULL */
static char *try_in(const char *dir, size_t len, const char *name) {
    char *p = malloc(len + 1 + strlen(name) + 1);
    if (!p) return NULL;
    memcpy(p, dir, len);
    size_t at = len;
    if (len && dir[len - 1] != '\\' && dir[len - 1] != '/' && dir[len - 1] != ':') p[at++] = '\\';
    strcpy(p + at, name);
#ifdef GEMU_DOS
    if (access(p, 0) == 0) return p;
#else
    OFSTRUCT of;
    if (OpenFile(p, &of, OF_EXIST) != HFILE_ERROR) return p;
#endif
    free(p);
    return NULL;
}

/* family's core: beside GEMU.EXE, then in a PATH directory (malloc'd), or NULL */
static char *core_path(const char *family) {
    char name[16], self[260];
    core_name(family, name, sizeof name);
#ifdef GEMU_DOS
    snprintf(self, sizeof self, "%s", gemu_dos_argv0);
    int n = (int)strlen(self);
#else
    int n = GetModuleFileName(gemu_win16_instance, self, sizeof self);
#endif
    if (n > 0) {
        while (n > 0 && self[n - 1] != '\\' && self[n - 1] != ':') n--;
        char *p = try_in(self, (size_t)n, name);
        if (p) return p;
    }
    for (const char *path = getenv("PATH"); path && *path; ) {
        const char *end = strchr(path, ';');
        size_t len = end ? (size_t)(end - path) : strlen(path);
        if (len) {
            char *p = try_in(path, len, name);
            if (p) return p;
        }
        if (!end) break;
        path = end + 1;
    }
    return NULL;
}

/* family's core, looked for once (NULL: not installed) */
static const char *core_of(const char *family) {
    for (int i = 0; i < n_cores; i++)
        if (strcmp(cores[i].family, family) == 0)
            return cores[i].path;
    if (n_cores == MAX_FAMILIES) return core_path(family);
    cores[n_cores].family = family;
    cores[n_cores].path = core_path(family);
    return cores[n_cores++].path;
}

static const LauncherMachine *machine_find(const char *name) {
    for (const LauncherMachine *m = machines; m->name; m++)
        if (strcmp(m->name, name) == 0)
            return m;
    return NULL;
}

/* the families, once each, in table order */
static int families(const char **out, int max) {
    int n = 0;
    for (const LauncherMachine *m = machines; m->name; m++) {
        if (no_program(m)) continue;
        bool seen = false;
        for (int i = 0; i < n && !seen; i++) seen = strcmp(out[i], m->family) == 0;
        if (!seen && n < max) out[n++] = m->family;
    }
    return n;
}

static void no_cores(void) {
#ifdef GEMU_REALMODE
    gemu_err("gemu: no programs installed (GPROGRAM.EXE beside GEMU.EXE or on PATH)\n");
#else
    gemu_err("gemu: no cores installed (GCFAMILY.EXE beside GEMU.EXE or on PATH)\n");
#endif
}

/* ── Listings ────────────────────────────────────────────────────────────── */

static int list_machines(void) {
    int n = 0;
    for (const LauncherMachine *m = machines; m->name; m++) n++;
    GemuDevDesc *rows = calloc((size_t)n + 1, sizeof *rows);
    if (!rows) return 1;
    int k = 0;
    for (const LauncherMachine *m = machines; m->name; m++)
        if (!no_program(m) && core_of(m->family)) {
            rows[k].name = m->name;
            rows[k].desc = m->desc;
            k++;
        }
    if (k)
        gemu_print_table("Available machines (-M <machine>)", rows, k);
    else
        no_cores();
    free(rows);
    return 0;
}

static void usage(void) {
    gemu_print_usage("GEMU");
    const char *fam[MAX_FAMILIES];
    int n = families(fam, MAX_FAMILIES);
    char name[16];
    gemu_out("\nLoaded cores:\n");
    for (int i = 0; i < n; i++) {
        const char *p = core_of(fam[i]);
        gemu_out("  %-18s %s\n", core_name(fam[i], name, sizeof name), p ? p : "not installed");
    }
}

/* ── Running a core ──────────────────────────────────────────────────────── */

#ifdef GEMU_DOS
static int split_command_line(const char *s, char *buf, char *argv[], int max);

/* The core with args (the command line after the program's name, as
 * typed), in GEMU.EXE's place: DOS frees GEMU.EXE's memory for it (a few
 * hundred bytes stay), and its exit code is GEMU.EXE's.  Back here only
 * if it couldn't be started. */
static int run_core(const char *core, const char *args) {
    static char *argv[GEMU_MAX_ARGS];
    char *buf = malloc(strlen(args) + 2);
    if (!buf) return 1;
    split_command_line(args, buf, argv, GEMU_MAX_ARGS);
    argv[0] = (char *)core;
    execv(core, (const char *const *)argv);
    gemu_err("gemu: can't run %s (%s)\n", core, strerror(errno));
    free(buf);
    return 1;
}
#else
/* The core with args (the command line after the program's name, as
 * typed): started, and on its own from there. */
static int run_core(const char *core, const char *args) {
#ifdef GEMU_WIN2
    /* (no WinExec: LoadModule, the program and a DOS-style parameter block,
       the command tail a length byte, the text and a CR) */
    static char tail[128];
    static UINT show[2];
    struct { UINT env; LPSTR cmd; UINT FAR *show; DWORD reserved; } pb;
    size_t n = strlen(args);
    if (n > 126) n = 126;
    tail[0] = (char)n;
    memcpy(tail + 1, args, n);
    tail[n + 1] = '\r';
    show[0] = 2;
    show[1] = (UINT)gemu_win16_show;
    pb.env = 0;
    pb.cmd = tail;
    pb.show = show;
    pb.reserved = 0;
    UINT r = (UINT)LoadModule(core, &pb);
#else
    size_t len = strlen(core) + 1 + strlen(args) + 1;
    char *cmd = malloc(len);
    if (!cmd) return 1;
    snprintf(cmd, len, "%s %s", core, args);
    UINT r = WinExec(cmd, gemu_win16_show);
    free(cmd);
#endif
    if (r < 32) {
        gemu_err("gemu: can't run %s (%s)\n", core,
#ifdef GEMU_REALMODE
                 /* (some programs fit in real mode only with large-frame EMS) */
                 r == 0 || r == 8 ? "out of memory: it may need expanded memory (EMS)" :
#else
                 r == 0 || r == 8 ? "out of memory" :
#endif
                 r == 2 || r == 3 ? "file not found" : "error starting it");
        return 1;
    }
    return 0;
}
#endif

/* ── No arguments ────────────────────────────────────────────────────────────
 * GEMU opens its Machine Manager then.  Here, started from Program Manager
 * or File Manager by a double click, it asks for a program: its
 * extension says which machine, or else the kind of files listed.  NULL:
 * cancelled. */
#ifdef GEMU_DOS
static const char *choose_program(char *path, size_t len) {
    static const char *const kinds[] = { "CHIP-8 (.ch8, .8o)", "COSMAC VIP (.bin, .rom, .vip)" };
    dos_init();
    bool ok = dos_choose_file("GEMU - Open a program", path, len);
    const char *machine = NULL;
    if (ok) {
        if (gemu_path_has_ext(path, ".ch8") || gemu_path_has_ext(path, ".8o")) machine = "chip8";
        else if (gemu_path_has_ext(path, ".bin") || gemu_path_has_ext(path, ".rom") ||
                 gemu_path_has_ext(path, ".vip")) machine = "vip";
        else {
            int k = dos_choose("GEMU - Open a program", "Which machine runs it?", kinds, 2, 0);
            machine = k == 0 ? "chip8" : k == 1 ? "vip" : NULL;
        }
    }
    dos_shutdown();
    return machine;
}
#else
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
#endif

/* ── Entry point ─────────────────────────────────────────────────────────── */

static void machine_spec_name(const char *spec, char *out, size_t out_sz) {
    const char *comma = strchr(spec, ',');
    size_t len = comma ? (size_t)(comma - spec) : strlen(spec);
    if (len >= out_sz) len = out_sz - 1;
    memcpy(out, spec, len);
    out[len] = '\0';
}

/* -M NAME's core started with args, or why not */
static int start_machine(const char *spec, const char *args) {
    char base[64];
    machine_spec_name(spec, base, sizeof base);
    const LauncherMachine *m = machine_find(base);
    if (!m) {
        gemu_err("gemu: unknown machine '%s' (use -M ? to list)\n", base);
        return 1;
    }
    if (no_program(m)) {
        gemu_err("gemu: machine '%s' is not available in Real Mode\n", base);
        return 1;
    }
    const char *core = core_of(m->family);
    if (!core) {
        char name[16];
        gemu_err("gemu: %s runs in %s, which isn't installed (beside GEMU.EXE or on PATH)\n",
                 m->name, core_name(m->family, name, sizeof name));
        return 1;
    }
    return run_core(core, args);
}

/* The command line's words, as main.c splits them (blanks, but inside
 * double quotes): only looked at - the core gets the line as typed. */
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

static int launcher_main(const char *command_line) {
    static char *argv[GEMU_MAX_ARGS];
    char *buf = malloc(strlen(command_line) + 2);
    if (!buf) return 1;
    int argc = split_command_line(command_line, buf, argv, GEMU_MAX_ARGS);

    if (argc == 1) {
        static char path[260], args[300];
        const char *machine = choose_program(path, sizeof path);
        if (!machine) return 0;
        snprintf(args, sizeof args, "-M %s -rom %s", machine, path);
        return start_machine(machine, args);
    }

    const char *machine = NULL;
    bool help = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-M") == 0 && i + 1 < argc && !machine)
            machine = argv[i + 1];
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "-help") || !strcmp(argv[i], "--help"))
            help = true;
    }
    if (machine && strcmp(machine, "?") == 0)
        return list_machines();
    if (!machine) {
        usage();
        return help ? 0 : 1;
    }
    return start_machine(machine, command_line);
}

#ifdef GEMU_DOS
/* (DOS: the command line as typed, from the PSP) */
int main(int argc, char *argv[]) {
    static char tail[130];
    (void)argc;
    gemu_dos_argv0 = argv[0];
    getcmd(tail);
    int ret = launcher_main(tail);
    gemu_console_show();
    return ret;
}
#else
int PASCAL WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command_line, int show) {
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
#endif
    int ret = launcher_main(command_line);
    gemu_console_show();
    return ret;
}
#endif
