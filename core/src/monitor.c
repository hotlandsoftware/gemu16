/*
 * GEMU monitor - the queue, the output and the registries: GEMU's
 * monitor.c without its reader thread and transports.  The lines come from
 * the monitor window (monitor_win16.c) and the menus; the machine's loop
 * runs them with gemu_monitor_poll().  Parsing and running commands is
 * monitor_cmds.c, as in GEMU.
 */
#include "monitor_priv.h"
#include "gemu/console.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static int  window_mode;        /* -monitor: 0 default, 1 open at start, -1 none */
static bool start_paused;       /* -S */
static char machine_name[64];

bool gemu_monitor_set_default(const char *spec) {
    if (!spec || !spec[0] || !strcasecmp(spec, "stdio") || !strcasecmp(spec, "vc"))
        window_mode = 1;
    else if (!strcasecmp(spec, "none"))
        window_mode = -1;
    else
        return false;
    return true;
}

int  mon_window_mode(void) { return window_mode; }
bool gemu_monitor_window_enabled(void) { return window_mode >= 0; }

void gemu_monitor_set_start_paused(bool paused) { start_paused = paused; }

void gemu_monitor_set_machine(const char *name) {
    snprintf(machine_name, sizeof(machine_name), "%s", name ? name : "");
}

const char *mon_machine_name(void) {
    return machine_name[0] ? machine_name : NULL;
}

/* ── Output ──────────────────────────────────────────────────────────────── */

void mon_set_sink(GemuMonitor *mon, void (*sink)(void *ud, const char *text), void *ud) {
    mon->sink = sink;
    mon->sink_ud = ud;
}

static void capture_append(GemuMonitor *mon, const char *s, size_t n) {
    if (!mon->capture || mon->capture_len + 1 >= mon->capture_size) return;
    if (n > mon->capture_size - 1 - mon->capture_len) n = mon->capture_size - 1 - mon->capture_len;
    memcpy(mon->capture + mon->capture_len, s, n);
    mon->capture_len += n;
    mon->capture[mon->capture_len] = 0;
}

static void mon_put(GemuMonitor *mon, const char *s) {
    if (mon->capture) capture_append(mon, s, strlen(s));
    else if (mon->sink) mon->sink(mon->sink_ud, s);
}

static void mon_vprintf(const GemuMonitor *cmon, const char *fmt, va_list ap) {
    static char buf[2048];        /* (the stack is small) */
    if (!cmon) return;
    vsnprintf(buf, sizeof(buf), fmt, ap);
    mon_put((GemuMonitor *)cmon, buf);
}

void mon_printf(const GemuMonitor *mon, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    mon_vprintf(mon, fmt, ap);
    va_end(ap);
}

void gemu_monitor_printf(const GemuMonitor *mon, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    mon_vprintf(mon, fmt, ap);
    va_end(ap);
}

/* What the machine says while a command runs (gemu_err, gemu_log: GEMU's
 * stderr and stdout, which share its terminal with the monitor) is the
 * command's output too; a menu's command keeps only the errors. */
static void console_tap(const char *s, bool err, void *ud) {
    GemuMonitor *mon = ud;
    if (err || !mon->capture) mon_put(mon, s);
}

/* ── Queue ────────────────────────────────────────────────────────────────── */

static bool enqueue_entry(GemuMonitor *mon, MonEntryType type, GemuMonCmd cmd, const char *text) {
    int next = (mon->tail + 1) % MON_QUEUE_SIZE;
    if (next == mon->head) return false;
    MonEntry *e = &mon->queue[mon->tail];
    e->type = type;
    e->cmd = cmd;
    snprintf(e->text, sizeof(e->text), "%s", text ? text : "");
    mon->tail = next;
    return true;
}

static void tap_close(GemuMonitor *mon) {
    if (!mon->running_cmd) return;
    gemu_console_tap(NULL, NULL);
    mon->running_cmd = false;
}

/* A command the machine carries out (a reset, steps) keeps the tap until
 * the next poll: what the machine says doing it is the command's too. */
static GemuMonCmd run_line(GemuMonitor *mon, const char *line, bool keep) {
    mon->running_cmd = true;
    gemu_console_tap(console_tap, mon);
    GemuMonCmd cmd = mon_dispatch(mon, line);
    if (!keep || cmd == GEMU_MON_NONE) tap_close(mon);
    return cmd;
}

static void apply_cmd(GemuMonitor *mon, GemuMonCmd cmd) {
    /* Keep paused state in sync so callers can just check is_paused() */
    if (cmd == GEMU_MON_STOP || cmd == GEMU_MON_STEP) mon->paused = true;
    if (cmd == GEMU_MON_CONT) mon->paused = false;
}

GemuMonCmd gemu_monitor_poll(GemuMonitor *mon) {
    if (!mon) return GEMU_MON_NONE;
    tap_close(mon);
    if (mon->pending != GEMU_MON_NONE) {
        GemuMonCmd cmd = mon->pending;
        mon->pending = GEMU_MON_NONE;
        return cmd;
    }
    while (mon->head != mon->tail) {
        MonEntry entry = mon->queue[mon->head];
        mon->head = (mon->head + 1) % MON_QUEUE_SIZE;
        GemuMonCmd cmd = entry.type == MON_ENTRY_TEXT ? run_line(mon, entry.text, true) : entry.cmd;
        apply_cmd(mon, cmd);
        if (cmd != GEMU_MON_NONE)
            return cmd;
    }
    return GEMU_MON_NONE;
}

void gemu_monitor_run_captured(GemuMonitor *mon, const char *line, char *out, size_t out_len) {
    if (out_len) out[0] = 0;
    if (!mon) return;
    mon->capture = out;
    mon->capture_len = 0;
    mon->capture_size = out_len;
    GemuMonCmd cmd = run_line(mon, line, false);
    mon->capture = NULL;
    apply_cmd(mon, cmd);
    if (cmd != GEMU_MON_NONE) mon->pending = cmd;
}

uint32_t gemu_monitor_step_count(const GemuMonitor *mon) {
    return (mon && mon->last_step_count) ? mon->last_step_count : 1;
}

bool gemu_monitor_is_paused(const GemuMonitor *mon) {
    return mon && mon->paused;
}

/* ── Public API ───────────────────────────────────────────────────────────── */

GemuMonitor *gemu_monitor_create(void) {
    GemuMonitor *mon = calloc(1, sizeof(*mon));
    if (!mon) return NULL;
    mon->paused = start_paused;
    return mon;
}

void gemu_monitor_destroy(GemuMonitor *mon) {
    if (!mon) return;
    tap_close(mon);
    gemu_monitor_stop(mon);
    free(mon->syms);
    free(mon);
}

void gemu_monitor_pause(GemuMonitor *mon) {
    if (mon) mon->paused = true;
}

void gemu_monitor_enqueue_reset(GemuMonitor *mon) {
    if (mon) enqueue_entry(mon, MON_ENTRY_CMD, GEMU_MON_RESET, NULL);
}

void gemu_monitor_enqueue_quit(GemuMonitor *mon) {
    if (mon) enqueue_entry(mon, MON_ENTRY_CMD, GEMU_MON_QUIT, NULL);
}

bool gemu_monitor_enqueue_command(GemuMonitor *mon, const char *line) {
    return mon && line && enqueue_entry(mon, MON_ENTRY_TEXT, GEMU_MON_NONE, line);
}

int gemu_monitor_media_count(const GemuMonitor *mon) {
    return mon ? mon->n_media : 0;
}

const GemuMediaDevice *gemu_monitor_media_get(const GemuMonitor *mon, int index) {
    return mon && index >= 0 && index < mon->n_media ? &mon->media[index] : NULL;
}

void gemu_monitor_shutdown_or_pause(GemuMonitor *mon, bool no_shutdown) {
    if (!no_shutdown) {
        gemu_monitor_enqueue_quit(mon);
        return;
    }
    if (mon) mon->paused = true;
}

bool gemu_monitor_register_media(GemuMonitor *mon, const GemuMediaDevice *dev) {
    if (!mon || !dev || !dev->name || mon->n_media >= MEDIA_DEVICE_MAX)
        return false;
    mon->media[mon->n_media++] = *dev;
    return true;
}

void gemu_monitor_set_input_reset_cb(GemuMonitor *mon, void (*cb)(void *ud), void *ud) {
    if (!mon) return;
    mon->input_reset_cb = cb;
    mon->input_reset_ud = ud;
}

void gemu_monitor_set_cpu_state_cb(GemuMonitor *mon,
                                   void (*cb)(void *ud, char *buf, size_t buf_len),
                                   void *ud) {
    if (!mon) return;
    mon->cpu_state_cb = cb;
    mon->cpu_state_ud = ud;
}

void gemu_monitor_set_screendump_cb(GemuMonitor *mon,
                                    bool (*cb)(void *ud, const char *path), void *ud) {
    if (!mon) return;
    mon->screendump_cb = cb;
    mon->screendump_ud = ud;
}

void gemu_monitor_set_memory(GemuMonitor *mon, const GemuMonMemory *mem) {
    if (!mon) return;
    mon->has_mem = mem && mem->read;
    if (mon->has_mem) {
        mon->mem = *mem;
        if (mon->mem.addr_bits == 0 || mon->mem.addr_bits > 64)
            mon->mem.addr_bits = 64;
    }
}

void gemu_monitor_set_wav(GemuMonitor *mon, const GemuMonWav *wav) {
    if (!mon) return;
    mon->has_wav = wav != NULL;
    if (wav) mon->wav = *wav;
}

void gemu_monitor_register_rom(GemuMonitor *mon, uint32_t addr, uint32_t size,
                               const char *file) {
    if (!mon || mon->n_rom_entries >= ROM_ENTRY_MAX || !file) return;
    MonRomEntry *e = &mon->rom_entries[mon->n_rom_entries++];
    e->addr = addr;
    e->size = size;
    snprintf(e->file, sizeof(e->file), "%s", file);
}

void gemu_monitor_clear_roms(GemuMonitor *mon) {
    if (mon) mon->n_rom_entries = 0;
}
