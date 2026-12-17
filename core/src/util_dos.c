/* (GEMU16) The DOS programs' util.c: see gemu/util.h. */
#include "gemu/util.h"
#include "gemu/dos.h"
#include <stdio.h>
#include <string.h>

static unsigned host_sleeps;

uint32_t gemu_host_ms(void) {
    dos_init();                   /* (the PIT's counter: in mode 2 from here) */
    return dos_ms();
}

unsigned gemu_sleeps(void) { return host_sleeps; }

void gemu_sleep_ms(unsigned ms) {
    uint32_t t0 = gemu_host_ms();
    host_sleeps++;
    do dos_pump(); while (gemu_host_ms() - t0 < ms);
}

bool gemu_path_has_ext(const char *path, const char *ext) {
    size_t n = strlen(path), e = strlen(ext);
    return n >= e && stricmp(path + n - e, ext) == 0;
}

void gemu_config_path(char *out, size_t len, const char *file) {
    char dir[144];
    snprintf(dir, sizeof dir, "%s", gemu_dos_argv0);
    char *sep = strrchr(dir, '\\');
    if (!sep) sep = strrchr(dir, ':');
    if (sep) sep[1] = 0;
    else dir[0] = 0;
    snprintf(out, len, "%s%s", dir, file);
}

void gemu_ensure_parent_dir(const char *path) { (void)path; }
