/*
 * GEMU Lite: the real-mode builds (Windows 3.0's real mode, Windows 2:
 * GEMU_LITE, with GEMU_REALMODE).  Real mode keeps the whole program in
 * 640 KB, code and all, so these leave out what the emulation doesn't need:
 *
 *   the monitor's commands     only what the menus use (monitor_cmds.c):
 *                              Pause, Reset, Quit, Blocks, Input
 *   the monitor window         Ctrl+Alt+2 says it isn't here (below)
 *   save states                devices register, nothing is kept (dev/state.c)
 *   breakpoints, symbols       (monitor_cmds.c)
 *   screenshots                (below; no Screenshot menu item)
 *   drives (-drive, -hda ...)  (args.c; none of these machines has bays)
 *   the ROM database           -rom FILE only, not -rom DIRECTORY (below)
 *
 * In their place, these.  And a warning as a core starts, unless
 * --disable-warnings: gemu_lite_warning().
 */
#include "monitor_priv.h"
#include "romdb.h"
#include "gemu/console.h"
#include "gemu/drive.h"
#include "gemu/screendump.h"
#include "gemu/video_win16.h"
#include "list_dialog_win16.h"
#include <string.h>

/* ── The warning ─────────────────────────────────────────────────────────── */

void gemu_lite_warning(void) {
    gemu_win16_message_box(0, "GEMU is running in Real Mode. Most features will be unavailable.\n"
                  "Use --disable-warnings to suppress this warning.",
               "GEMU Lite", MB_OK | MB_ICONEXCLAMATION | MB_TASKMODAL);
}

static void not_here(const char *what) {
    char text[96];
    strcpy(text, what);
    strcat(text, " is not available in GEMU Lite.");
    gemu_win16_message_box(0, text, "GEMU Lite", MB_OK | MB_ICONINFORMATION | MB_TASKMODAL);
}

/* ── The monitor window (monitor_win16.c) ────────────────────────────────── */

void gemu_monitor_window_show(GemuMonitor *mon) {
    if (mon && gemu_monitor_window_enabled()) not_here("The monitor");
}

void gemu_monitor_start(GemuMonitor *mon) {
    (void)mon;
    if (mon_window_mode() > 0) not_here("The monitor");    /* -monitor stdio */
}

void gemu_monitor_stop(GemuMonitor *mon) {
    (void)mon;
}

/* ── The monitor and core machines (monitor_dev.c) ───────────────────────── */

void gemu_monitor_attach_machine(GemuMonitor *mon, GemuMachine *m, const char *default_space) {
    (void)default_space;
    if (mon) mon->machine = m;
}

/* ── Screenshots (screendump.c) ──────────────────────────────────────────── */

bool gemu_screendump_mono(const char *path, const uint8_t *pixels, int w, int h) {
    (void)path; (void)pixels; (void)w; (void)h;
    return false;
}

bool gemu_screendump_indexed(const char *path, const uint8_t *px, const uint32_t *pal,
                             unsigned mask, int w, int h) {
    (void)path; (void)px; (void)pal; (void)mask; (void)w; (void)h;
    return false;
}

/* ── Drives (core/src/drive.c) ───────────────────────────────────────────────
 * None: no -drive, -fda ... to make one (args.c) */

GemuDrive *gemu_drive_get(GemuDriveInterface iface, int bus, int unit) {
    (void)iface; (void)bus; (void)unit;
    return NULL;
}

bool gemu_drive_check_unclaimed(const char *machine) {
    (void)machine;
    return true;
}

const char *gemu_drive_filename(const GemuDrive *d) {
    (void)d;
    return "";
}

bool gemu_drive_readonly(const GemuDrive *d) {
    (void)d;
    return false;
}

bool gemu_drive_snapshot(const GemuDrive *d) {
    (void)d;
    return false;
}

/* ── The ROM database (hardware/romdb.c) ─────────────────────────────────── */

void romdb_print_needed(const char *machine_alias) {
    gemu_err("gemu: no ROMs provided for '%s' (-rom FILE)\n", machine_alias);
}

int romdb_load_dir(const char *dir, const char *machine, RomDbAddFn fn, void *ud) {
    (void)machine; (void)fn; (void)ud;
    gemu_err("gemu: -rom %s: ROM directories are not available in GEMU Lite "
             "(give each ROM file with -rom FILE)\n", dir);
    return -1;
}

bool romdb_is_zip(const char *path) {
    (void)path;
    return false;
}
