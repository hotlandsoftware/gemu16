/* A machine's beeper: see gemu/beeper.h. */
#include "gemu/beeper.h"
#include <stddef.h>

#define FRAMES_A_SECOND 60

void gemu_beeper_frame(GemuBeeper *b, const char *who, unsigned hz, unsigned ms) {
    bool on = ms > 0;
    if (!b->sounding) b->retry = 0;
    if (on && !b->tone && b->retry-- == 0) {    /* another program may have it */
        b->tone = gemu_tone_open(who, hz);
        b->retry = FRAMES_A_SECOND - 1;
    }
    if (on)
        gemu_tone_play(b->tone, ms);
    else if (b->sounding)
        gemu_tone_stop(b->tone);
    b->sounding = on;
}

void gemu_beeper_off(GemuBeeper *b) {
    gemu_tone_close(b->tone);
    b->tone = NULL;
    b->sounding = false;
}
