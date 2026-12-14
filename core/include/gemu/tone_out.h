#pragma once
/*
 * A square-wave tone on the sound card: what the machines with a beeper
 * need (GEMU's "tone" device, at its level, +-6000 of 32767).
 *
 * The tone is written ahead in one piece and cut off when it's over, rather
 * than made frame by frame like GEMU's audio: Windows 3.1's Sound Blaster
 * 1.5 driver plays from two halves of 2048 bytes, fills one only when it has
 * finished with it, calls a buffer done when it has copied it, and clicks
 * when a half is made up of several buffers.  A stream through it is
 * either a fifth of a second late and more, or crackles.
 */
#include <stdbool.h>
#include <stdint.h>

typedef struct GemuToneOut GemuToneOut;

/* Open the default device for a tone of `hz`.  NULL (the reason is logged)
 * when there's no audio; callers then run silently.  While it's open no other
 * program can play sounds, so open it when there's something to play. */
GemuToneOut *gemu_tone_open(const char *who, unsigned hz);
void         gemu_tone_close(GemuToneOut *t);    /* silent at once */

/* The tone is on, for `ms` (at most GEMU_TONE_MAX_MS) from now as far as the
 * machine knows: call it every frame while it is, and gemu_tone_stop() when
 * it's over.  Should the machine not get to that (a menu is open), it ends by
 * itself: soon after that time, or if it went on for longer than the first
 * call said, some seconds later. */
#define GEMU_TONE_MAX_MS 4300u
void gemu_tone_play(GemuToneOut *t, unsigned ms);
void gemu_tone_stop(GemuToneOut *t);
