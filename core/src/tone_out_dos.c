/* The tone on the PC speaker, for DOS: see gemu/tone_out.h.  The PIT's
 * counter 2 makes the square wave; it's stopped when the time asked for
 * is up (checked whenever anything idles - once a frame at least). */
#include "gemu/tone_out.h"
#include "gemu/console.h"
#include "gemu/dos.h"
#include "gemu/util.h"
#include <conio.h>
#include <stdlib.h>

#define GRACE_MS 20u              /* a frame more than asked: no gap between two */

struct GemuToneOut {
    unsigned divisor;
    bool     on;
    uint32_t end_ms;
};

static GemuToneOut *playing;      /* the speaker's: one at a time */

static void speaker_off(void) {
    outp(0x61, inp(0x61) & 0xFC);
}

static void tone_idle(void) {
    if (playing && (int32_t)(gemu_host_ms() - playing->end_ms) >= 0) gemu_tone_stop(playing);
}

GemuToneOut *gemu_tone_open(const char *who, unsigned hz) {
    GemuToneOut *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    if (hz < 20) hz = 20;
    t->divisor = (unsigned)(1193182ul / hz);
    dos_idle_add(tone_idle);
    gemu_log("%s: audio output opened (the PC speaker)\n", who);
    return t;
}

void gemu_tone_close(GemuToneOut *t) {
    if (!t) return;
    gemu_tone_stop(t);
    free(t);
}

void gemu_tone_play(GemuToneOut *t, unsigned ms) {
    if (!t) return;
    if (ms > GEMU_TONE_MAX_MS) ms = GEMU_TONE_MAX_MS;
    uint32_t end = gemu_host_ms() + ms + GRACE_MS;
    if (t->on && playing == t) {
        if ((int32_t)(end - t->end_ms) > 0) t->end_ms = end;
        return;
    }
    if (playing && playing != t) playing->on = false;
    playing = t;
    t->on = true;
    t->end_ms = end;
    outp(0x43, 0xB6);             /* counter 2, square wave */
    outp(0x42, t->divisor & 0xFF);
    outp(0x42, (t->divisor >> 8) & 0xFF);
    outp(0x61, inp(0x61) | 3);    /* the speaker on, from the counter */
}

void gemu_tone_stop(GemuToneOut *t) {
    if (!t || !t->on) return;
    t->on = false;
    if (playing == t) {
        speaker_off();
        playing = NULL;
    }
}
