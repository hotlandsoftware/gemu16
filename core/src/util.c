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

void gemu_pace_reset(GemuPace *p) { p->paced = false; }

void gemu_pace_frame(GemuPace *p, unsigned hz) {
    uint32_t now = gemu_host_ms();
    if (!p->paced) {
        p->paced = true;
        p->base_ms = now;
        p->frames = 0;
        return;
    }
    if (++p->frames == hz) {         /* whole seconds: no rounding adds up */
        p->base_ms += 1000;
        p->frames = 0;
    }
    uint32_t due = p->base_ms + (uint32_t)p->frames * 1000 / hz;
    long late = (long)(now - due);
    if (late < 0)
        gemu_sleep_ms((unsigned)-late);
    else if (late > 250) {           /* far behind: start over from here */
        p->base_ms = now;
        p->frames = 0;
    }
}

bool gemu_path_has_ext(const char *path, const char *ext) {
    size_t n = strlen(path), e = strlen(ext);
    return n >= e && stricmp(path + n - e, ext) == 0;
}
