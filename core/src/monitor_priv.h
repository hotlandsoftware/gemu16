#pragma once
/* Internals shared by monitor.c (queue, output, registries) and
 * monitor_cmds.c (command table, dispatch, built-in commands): GEMU's
 * monitor_priv.h without the threads and the sockets.  Not a public header. */
#include "gemu/monitor.h"
#include <stdio.h>

#define MON_QUEUE_SIZE   16
#define MON_LINE_MAX     256
#define MEDIA_DEVICE_MAX 12   /* (an Atari: 8 floppies and the cartridge; GEMU 16) */
#define ROM_ENTRY_MAX    16
#define BP_MAX           32
#define MON_BIND_MAX     32   /* (the Atari 2600 binds 19) */
#define INPUT_PORT_MAX   12   /* input ports and drive bays (an Atari: 1 + 8; GEMU 16) */

typedef struct {
    uint32_t addr;
    uint32_t size;
    char     file[260];
} MonRomEntry;

typedef struct {
    int        id;
    GemuBpType type;
    uint32_t   addr;
} MonBpEntry;

typedef struct {
    char     name[48];
    uint32_t value;
} MonSymbol;

/* QEMU's tray, per media device: eject leaves it open, change closes it. */
typedef struct {
    bool open;
} MonTray;

typedef enum {
    MON_ENTRY_CMD,   /* a control command (a menu's reset or quit) */
    MON_ENTRY_TEXT,  /* a command line to parse and run */
} MonEntryType;

typedef struct {
    MonEntryType type;
    GemuMonCmd   cmd;
    char         text[MON_LINE_MAX];
} MonEntry;

typedef struct {
    const char    *name;   /* canonical name from the command table */
    GemuMonHandler fn;
    void          *ud;
} MonBinding;

struct GemuMonitor {
    MonEntry        queue[MON_QUEUE_SIZE];
    int             head, tail;
    bool            paused;
    uint32_t        last_step_count;
    GemuMonCmd      pending;          /* a captured command's, for the next poll */

    /* Output: into the capture while capturing (a menu's command), else to
     * the sink (the monitor window's transcript). */
    char           *capture;
    size_t          capture_len, capture_size;
    void          (*sink)(void *ud, const char *text);
    void           *sink_ud;
    bool            running_cmd;      /* in mon_dispatch: the console's text is ours */

    GemuMediaDevice media[MEDIA_DEVICE_MAX];
    MonTray         tray[MEDIA_DEVICE_MAX];
    int             n_media;
    GemuInputPort   ports[INPUT_PORT_MAX];   /* monitor_input.c */
    int             n_ports;
    void          (*input_reset_cb)(void *ud);
    void           *input_reset_ud;
    MonRomEntry     rom_entries[ROM_ENTRY_MAX];
    int             n_rom_entries;
    MonBpEntry      bp_entries[BP_MAX];
    int             n_bps;
    int             next_bp_id;
    bool            has_exec_bp;
    bool            bp_resume_skip;   /* step over the breakpoint just hit */
    uint32_t        bp_resume_addr;
    bool            has_mem_bp;
    void          (*cpu_state_cb)(void *ud, char *buf, size_t buf_len);
    void           *cpu_state_ud;
    bool          (*screendump_cb)(void *ud, const char *path);
    void           *screendump_ud;
    GemuMonMemory   mem;
    bool            has_mem;
    MonBinding      bindings[MON_BIND_MAX];
    int             n_bindings;
    GemuMachine    *machine;          /* a core machine (monitor_dev.c), or NULL */
    char            default_space[32];
    GemuMonWav      wav;
    bool            has_wav;

    MonSymbol      *syms;            /* symbols loaded from an assembler's output */
    int             n_syms, cap_syms;
    char            sym_path[260];
    long            sym_mtime;       /* its time when loaded (GEMU's int64_t) */
    uint32_t        addr_mask;       /* address lines decoded (mirrors); 0 = all */
};

/* monitor.c */
void mon_printf(const GemuMonitor *mon, const char *fmt, ...);
const char *mon_machine_name(void);   /* NULL when unknown */
/* Where the monitor's text goes when it isn't captured (the window's
 * transcript; a test's stdout). */
void mon_set_sink(GemuMonitor *mon, void (*sink)(void *ud, const char *text), void *ud);
/* "monitor" from -monitor: 0 default, 1 open the window at start, -1 none */
int  mon_window_mode(void);

/* monitor_cmds.c */
/* Parse and run one command line. */
GemuMonCmd mon_dispatch(GemuMonitor *mon, const char *line);
bool       mon_is_table_command(const char *word);

/* monitor_dev.c - core machines (gemu_monitor_attach_machine) */
bool mon_dev_info(GemuMonitor *mon, const char *sub, const char *rest);
void mon_dev_info_help(GemuMonitor *mon, void (*row)(GemuMonitor *, const char *syn,
                                                     const char *help));
/* A device type's command, and help's section and description of them:
 * GEMU's device types have commands, these don't (yet). */
bool mon_dev_dispatch(GemuMonitor *mon, const char *verb, const char *args);
void mon_dev_help(GemuMonitor *mon, void (*row)(GemuMonitor *, const char *syn,
                                                const char *help));
bool mon_dev_help_command(GemuMonitor *mon, const char *word);
GemuMonCmd mon_dev_wavcapture(GemuMonitor *mon, const char *args);
GemuMonCmd mon_dev_stopcapture(GemuMonitor *mon, const char *args);
GemuMonCmd mon_dev_savevm(GemuMonitor *mon, const char *args);
GemuMonCmd mon_dev_loadvm(GemuMonitor *mon, const char *args);
bool mon_dev_has_spaces(const GemuMonitor *mon);
bool mon_dev_view(GemuMonitor *mon, const char *cmd, const char *tok, GemuMonMemory *view,
                  const char **addr_text);

/* monitor_input.c - device_add / device_del on the input ports */
bool mon_input_add(GemuMonitor *mon, const char *driver, const char *id,
                   const char *bus, const char **klass, char *desc, size_t desc_len);
bool mon_input_del(GemuMonitor *mon, const char *id, char *gone_id, char *gone_port,
                   const char **klass, char *desc, size_t desc_len);
GemuMonCmd mon_cmd_device_add(GemuMonitor *mon, const char *args);
GemuMonCmd mon_cmd_device_del(GemuMonitor *mon, const char *args);
void       mon_input_qtree(GemuMonitor *mon);

/* monitor_symbols.c */
GemuMonCmd mon_cmd_symbols(GemuMonitor *mon, const char *args);
