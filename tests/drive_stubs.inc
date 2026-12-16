#include "gemu/drive.h"

/* The drives' options (core/src/drive.c), for a DOS test that parses no
 * command line: args.c's calls, refused.  (drive.c is 15K that 640K has no
 * room for beside a machine or two.) */
bool gemu_drive_add(const char *opts) { (void)opts; return false; }
bool gemu_drive_add_legacy(GemuDriveInterface iface, int index, GemuDriveMedia media,
                           const char *file) {
    (void)iface; (void)index; (void)media; (void)file;
    return false;
}
void gemu_drive_set_default_if(GemuDriveInterface iface) { (void)iface; }
void gemu_drive_set_nodefaults(void) {}
void gemu_drive_set_own_images(void) {}
void gemu_drive_snapshot_all(void) {}
