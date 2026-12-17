#pragma once
#include "display.h"
#include <stdbool.h>
#include <stdint.h>

/*
 * Universal argument parser shared by all machine families.
 *
 * Each family registers its supported devices and flags via GemuArgsDef.
 * gemu_args_parse() handles -M, -cpu, -vga, -accel, -display, -scale, -name, -S,
 * -monitor, -no-shutdown and -h (-D is main.c's), and for a family with
 * block devices QEMU's -drive and its shorthands (gemu/drive.h).  GEMU's
 * -vnc, -gmp and -nic families of options aren't ported: they're unknown
 * options here.
 * Family-specific flags (e.g. chip8's -hz) are returned unmodified in
 * rem_argv[0..(*rem_argc)-1]; rem_argv must have room for argc entries.
 */

#define GEMU_MAX_ARGS 64      /* (DOS stops a command line at 126 characters) */

typedef struct {
    const char *name;
    const char *desc;
} GemuDevDesc;

/* Print "  <name>  <desc>" rows under a heading, with the name column
 * auto-sized. */
void gemu_print_table(const char *heading, const GemuDevDesc *devs, int n);
/* the general usage text, for "Usage: PROG -M <machine> ..." (the launcher and
 * every core print it) */
void gemu_print_usage(const char *prog);

/* Bitmask helper: GEMU_DISP_F(GEMU_DISPLAY_WIN16) | GEMU_DISP_F(...) */
#define GEMU_DISP_F(t) (1u << (unsigned)(t))

typedef struct {
    const char        *prog;            /* program name shown in usage */
    const GemuDevDesc *machines;
    int                n_machines;
    const GemuDevDesc *cpus;            /* NULL / n_cpus=0 → -cpu not listed */
    int                n_cpus;
    const GemuDevDesc *vgas;            /* NULL / n_vgas=0 → -vga not listed */
    int                n_vgas;
    unsigned           display_mask;    /* bitfield of supported GemuDisplayType */
    bool               block_devices;   /* -drive, -hda..-hdd, -cdrom, -fda/-fdb, -snapshot */
    int                block_default_if; /* GemuDriveInterface for -drive without if= */
    bool               block_own_images; /* the machines load their own images (.atr) */
    const char        *extra_help;      /* optional family-specific usage text */
} GemuArgsDef;

/*
 * Caller initialises GemuArgs with its own defaults before calling.
 * gemu_args_parse only writes fields that were explicitly given on the
 * command line.
 */
typedef struct {
    const char     *rom_path;
    const char     *machine;       /* NULL until -M given */
    const char     *machine_opts;  /* comma tail from -M machine,opt,... */
    const char     *cpu;           /* NULL until -cpu given */
    const char     *vga;           /* NULL until -vga given */
    const char     *accel;         /* NULL until -accel given (validated) */
    GemuDisplayType display_type;
    int             display_scale;
    bool            no_shutdown;   /* -no-shutdown */
} GemuArgs;

/*
 * Parse argc/argv.
 * -h/-help/--help, -M ?, -cpu ?, -vga ?, -display ? all print and gemu_exit(0).
 * Returns false and prints an error message on invalid input.
 */
bool gemu_args_parse(int argc, char **argv,
                     const GemuArgsDef *def, GemuArgs *out,
                     int *rem_argc, char **rem_argv);

/*
 * Parse an "ADDR:FILE" or plain "FILE" argument.  (A single letter before
 * the colon is a drive, as in C:\VIP\GAME.BIN, not an address.)
 *
 * Returns  1: *addr set from the hex/decimal prefix, *path points to the
 *             character after the colon.
 * Returns  0: no address - *addr is unchanged, *path == arg.
 * Returns -1: malformed input (empty addr or empty path after colon);
 *             an error is printed using prog as the program name.
 */
int gemu_parse_addr_arg(const char *prog, const char *arg,
                        uint32_t *addr, const char **path);
