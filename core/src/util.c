#include "gemu/util.h"
#include "gemu/video_win16.h"
#include <mmsystem.h>
#include <string.h>

static unsigned host_sleeps;

/* GetTickCount moves in 55 ms steps on Windows 3.1; this doesn't. */
uint32_t gemu_host_ms(void) { return timeGetTime(); }

unsigned gemu_sleeps(void) { return host_sleeps; }

void gemu_sleep_ms(unsigned ms) {
    uint32_t t0 = gemu_host_ms();
    host_sleeps++;
    do gemu_video_win16_poll(); while (gemu_host_ms() - t0 < ms);
}

bool gemu_path_has_ext(const char *path, const char *ext) {
    size_t n = strlen(path), e = strlen(ext);
    return n >= e && stricmp(path + n - e, ext) == 0;
}
