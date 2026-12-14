#pragma once
/*
 * A machine's beeper, frame by frame, on gemu/tone_out.h: opens the sound
 * card for the first tone, and while there's a tone and the card is busy
 * tries again once a second.  Zeroed is silent.
 */
#include "gemu/tone_out.h"

typedef struct {
    GemuToneOut *tone;
    bool         sounding;
    uint8_t      retry;         /* frames until the card is tried again */
} GemuBeeper;

/* This frame's sound: ms of tone from now on as far as the machine knows
 * (gemu_tone_play()), 0 for none. */
void gemu_beeper_frame(GemuBeeper *b, const char *who, unsigned hz, unsigned ms);
/* Silent, and the sound card is free for other programs (a pause, the end):
 * a tone that's still on next frame opens it again. */
void gemu_beeper_off(GemuBeeper *b);
