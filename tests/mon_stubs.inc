/* The console and the monitor's window, for the DOS tests: what the
 * monitor shows (its output, and the console's while a command runs: the
 * tap) goes to mon_text; the console's other output to stdout. */
#include "gemu/console.h"
#include "gemu/monitor.h"
#include "monitor_priv.h"
#include <stdarg.h>

static void (*con_tap)(const char *s, bool err, void *ud);
static void *con_tap_ud;
void gemu_console_tap(void (*fn)(const char *s, bool err, void *ud), void *ud) {
    con_tap = fn;
    con_tap_ud = ud;
}
static void con_say(bool err, bool log, const char *fmt, va_list ap) {
    static char buf[512];
    vsnprintf(buf, sizeof buf, fmt, ap);
    if (con_tap) con_tap(buf, err, con_tap_ud);
    else if (!log) fputs(buf, stdout);
}
void gemu_out(const char *fmt, ...) { va_list ap; va_start(ap, fmt); con_say(false, false, fmt, ap); va_end(ap); }
void gemu_err(const char *fmt, ...) { va_list ap; va_start(ap, fmt); con_say(true, false, fmt, ap); va_end(ap); }
void gemu_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); con_say(false, true, fmt, ap); va_end(ap); }

static char mon_text[16384];
static void mon_sink(void *ud, const char *s) {
    size_t n = strlen(mon_text);
    (void)ud;
    snprintf(mon_text + n, sizeof mon_text - n, "%s", s);
}
void gemu_monitor_start(GemuMonitor *mon) { mon_set_sink(mon, mon_sink, NULL); }
void gemu_monitor_stop(GemuMonitor *mon) { mon_set_sink(mon, NULL, NULL); }
void gemu_monitor_window_show(GemuMonitor *mon) { (void)mon; }

const char *gemu_vm_name(void) { return NULL; }
void gemu_display_set_monitor(GemuDisplay *d, GemuMonitor *m) { (void)d; (void)m; }
void gemu_display_set_paused(GemuDisplay *d, bool paused) { (void)d; (void)paused; }
void gemu_display_reset_input_bindings_ud(void *ud) { (void)ud; }
