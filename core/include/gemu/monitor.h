#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "gemu/args.h"

/*
 * GEMU monitor - QEMU-style commands: GEMU's gemu/monitor.h, 16-bit.
 *
 * GEMU reads them on a thread of its own, from a terminal (or telnet, or
 * GMP).  Windows 3.1 has neither threads nor a terminal: here they're typed
 * in the monitor window (monitor_win16.c, Ctrl+Alt+2), which queues them,
 * and the machine's loop runs them between frames with gemu_monitor_poll(),
 * as GEMU's does.  Telnet and GMP aren't ported.
 *
 * Every command is declared once, in the table in monitor_cmds.c, so 'help'
 * lists the same set on every machine, GEMU's.  A command is built in
 * (break, info, x, screendump, ...), or the machine's (gemu_monitor_bind),
 * or one that some of GEMU's machines have and these don't: it says "not
 * supported on this machine", as GEMU's own does on them.
 */

typedef enum {
    GEMU_MON_NONE = 0,
    GEMU_MON_RESET,
    GEMU_MON_QUIT,
    GEMU_MON_STOP,  /* halt emulation  */
    GEMU_MON_CONT,  /* resume          */
    GEMU_MON_STEP,  /* one instruction */
} GemuMonCmd;

typedef struct GemuMonitor GemuMonitor;

typedef enum {
    GEMU_MEDIA_OK = 0,
    GEMU_MEDIA_OK_RESET,
    GEMU_MEDIA_ERR,
} GemuMediaResult;

/* A drive: the Blocks menu's, and change / eject / info block's. */
typedef struct GemuMediaDevice {
    const char *name;
    const char *kind;
    char        file[260];   /* current media path; empty string = no media loaded */
    void       *ud;

    GemuMediaResult (*change)(void *ud, const char *arg,
                              char *err, size_t err_len);
    GemuMediaResult (*eject)(void *ud, char *err, size_t err_len);
    GemuMediaResult (*flip)(void *ud, char *err, size_t err_len);
    void (*status)(void *ud, char *buf, size_t buf_len);
} GemuMediaDevice;

GemuMonitor *gemu_monitor_create(void);
void         gemu_monitor_destroy(GemuMonitor *mon);

/* The process-wide monitor spec (-monitor): "stdio" or "vc" opens the
 * monitor window as the machine starts, "none" disables the monitor (its
 * window doesn't open); the default leaves the window for Ctrl+Alt+2. */
bool         gemu_monitor_set_default(const char *spec);
/* -S: monitors created from now on start paused, as QEMU's -S. */
void         gemu_monitor_set_start_paused(bool paused);
/* The machine's name (-M), for info machine and help. */
void         gemu_monitor_set_machine(const char *name);

void         gemu_monitor_enqueue_reset(GemuMonitor *mon);
void         gemu_monitor_enqueue_quit(GemuMonitor *mon);
/* Queue a command line to run at the next gemu_monitor_poll() (menus). */
bool         gemu_monitor_enqueue_command(GemuMonitor *mon, const char *line);
/* Run a command line now, its output into out (menus: what went wrong).
 * The command's result is the run loop's, as from gemu_monitor_poll(): it
 * is queued for it. */
void         gemu_monitor_run_captured(GemuMonitor *mon, const char *line,
                                       char *out, size_t out_len);

int          gemu_monitor_media_count(const GemuMonitor *mon);
const GemuMediaDevice *gemu_monitor_media_get(const GemuMonitor *mon, int index);
void         gemu_monitor_shutdown_or_pause(GemuMonitor *mon, bool no_shutdown);

/* ── Machine-provided commands ─────────────────────────────────────────── */
typedef GemuMonCmd (*GemuMonHandler)(GemuMonitor *mon, const char *args, void *ud);
bool         gemu_monitor_bind(GemuMonitor *mon, const char *name,
                               GemuMonHandler fn, void *ud);

/* Print to the monitor (its window), or into a capture. */
void         gemu_monitor_printf(const GemuMonitor *mon, const char *fmt, ...);

/* Memory view backing x, xp, peek, poke and memsave: as GEMU's. */
typedef struct GemuMonMemory {
    bool   (*read)(void *ud, uint64_t addr, uint8_t *val);
    bool   (*write)(void *ud, uint64_t addr, uint8_t val);   /* optional */
    void    *ud;
    unsigned addr_bits;
    bool     big_endian;
} GemuMonMemory;
void         gemu_monitor_set_memory(GemuMonitor *mon, const GemuMonMemory *mem);

/* A core machine: info qtree / mtree / <path>, "space:addr", savevm and
 * loadvm (gemu/dev/state.h). */
typedef struct GemuMachine GemuMachine;
void         gemu_monitor_attach_machine(GemuMonitor *mon, GemuMachine *m,
                                         const char *default_space);
/* wavcapture / stopcapture: the machine's sound to a WAV file.  start
 * returns false when it can't (no sound, or the file can't be written). */
typedef struct {
    bool (*start)(void *ud, const char *path);
    bool (*stop)(void *ud);           /* false: wasn't recording */
    bool (*running)(void *ud);
    void  *ud;
} GemuMonWav;
void         gemu_monitor_set_wav(GemuMonitor *mon, const GemuMonWav *wav);

bool         gemu_monitor_register_media(GemuMonitor *mon, const GemuMediaDevice *dev);
GemuMediaDevice *gemu_monitor_find_media(GemuMonitor *mon, const char *name);

/* ── Ports: device_add / device_del, and the Input and Blocks menus ──────
 * A port holds one device, plugged in and out with device_add/device_del
 * (and the menus): an input device's (a controller port: Input menu), or -
 * storage - a drive bay's (Blocks menu: Add drive..., and Remove drive on
 * the drive's media slot, which isn't listed while the bay is empty). */
typedef struct GemuInputPort {
    const char *name;                  /* the bus: "keypad", "d2" */
    const char *label;                 /* for the menus: "Hex keypad", "D2:" (NULL: name) */
    const GemuDevDesc *drivers;        /* what fits; ends with a NULL name */
    char        driver[32];            /* plugged in now; "" = nothing */
    char        id[32];                /* its id (device_add id=...); may be "" */
    void       *ud;
    int         arg;                   /* passed to plug: which port */
    bool      (*plug)(void *ud, int arg, const char *driver,
                      char *err, size_t err_len);
    bool        storage;               /* a drive bay, not an input port */
    const char *media;                 /* storage: the media slot its drive is (floppy1) */
} GemuInputPort;
bool         gemu_monitor_register_input_port(GemuMonitor *mon, const GemuInputPort *port);
int          gemu_monitor_input_port_count(const GemuMonitor *mon);
const GemuInputPort *gemu_monitor_input_port_get(const GemuMonitor *mon, int index);

void         gemu_monitor_set_input_reset_cb(GemuMonitor *mon, void (*cb)(void *ud), void *ud);
void         gemu_monitor_set_cpu_state_cb(GemuMonitor *mon,
                                           void (*cb)(void *ud, char *buf, size_t buf_len),
                                           void *ud);
void         gemu_monitor_register_rom(GemuMonitor *mon, uint32_t addr, uint32_t size,
                                       const char *file);
void         gemu_monitor_clear_roms(GemuMonitor *mon);

/* ── Breakpoints / watchpoints ────────────────────────────────────────── */
typedef enum {
    GEMU_BP_EXEC  = 1,
    GEMU_BP_READ  = 2,
    GEMU_BP_WRITE = 4,
} GemuBpType;

bool gemu_monitor_check_exec (GemuMonitor *mon, uint32_t addr);
bool gemu_monitor_check_read (GemuMonitor *mon, uint32_t addr);
bool gemu_monitor_check_write(GemuMonitor *mon, uint32_t addr);
bool gemu_monitor_has_exec_breakpoints(const GemuMonitor *mon);
bool gemu_monitor_has_mem_breakpoints (const GemuMonitor *mon);
void gemu_monitor_pause(GemuMonitor *mon);
void gemu_monitor_set_addr_mask(GemuMonitor *mon, uint32_t mask);

/* ── Symbols (monitor_symbols.c) ──────────────────────────────────────── */
int         gemu_monitor_load_symbols(GemuMonitor *mon, const char *path);
/* Load the symbols' file again if it changed since (true: it did, and loaded). */
bool        gemu_monitor_reload_symbols_if_changed(GemuMonitor *mon);
void        gemu_monitor_clear_symbols(GemuMonitor *mon);
const char *gemu_monitor_symbol_name(const GemuMonitor *mon, uint32_t addr);
bool        gemu_monitor_symbol_value(const GemuMonitor *mon, const char *name, uint32_t *value);
bool        gemu_monitor_parse_addr(const GemuMonitor *mon, const char *text, uint64_t *out);

/* Opens the monitor window if -monitor asked for it. */
void         gemu_monitor_start(GemuMonitor *mon);
void         gemu_monitor_stop(GemuMonitor *mon);

/* Run queued commands until one needs the run loop's attention (reset,
 * quit, stop, cont, step) and return it, or GEMU_MON_NONE once the queue
 * is empty.  Also updates the paused flag for STOP/CONT/STEP. */
GemuMonCmd   gemu_monitor_poll(GemuMonitor *mon);
uint32_t     gemu_monitor_step_count(const GemuMonitor *mon);
bool         gemu_monitor_is_paused(const GemuMonitor *mon);

void gemu_monitor_set_screendump_cb(GemuMonitor *mon,
                                    bool (*cb)(void *ud, const char *path), void *ud);

/* ── The monitor window (monitor_win16.c) ───────────────────────────────
 * Opens it (or brings it to the front) for the monitor; the window shows
 * everything the monitor printed, and queues the lines typed. */
void gemu_monitor_window_show(GemuMonitor *mon);
bool gemu_monitor_window_enabled(void);       /* not -monitor none */
