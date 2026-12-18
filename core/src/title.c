/*
 * title.c - the VM's name (-name) and the windows' titles made from it
 * (gemu/gemu_display.h).  GEMU's, from gemu_display.c, here on their own so
 * that GEMU.EXE, the launcher, whose dialogs have titles but which has no
 * display, needn't link the display and what it uses (the menus, the
 * monitor) - in Windows 3.0's real mode the launcher's code is in memory
 * beside the core it starts.
 */
#include "gemu/gemu_display.h"
#include <stdio.h>

static char vm_name[64];

void gemu_set_vm_name(const char *name) { snprintf(vm_name, sizeof(vm_name), "%s", name ? name : ""); }
const char *gemu_vm_name(void) { return vm_name[0] ? vm_name : NULL; }

void gemu_window_title(char *buf, size_t len, const char *role, bool paused) {
    snprintf(buf, len, "GEMU%s%s%s%s%s%s",
             vm_name[0] ? " (" : "", vm_name, vm_name[0] ? ")" : "",
             role ? " - " : "", role ? role : "",
             paused ? " [Paused]" : "");
}
