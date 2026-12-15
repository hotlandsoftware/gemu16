#pragma once
/*
 * A gated square-wave tone as a core device: GEMU's audio/tone.h, the RCA
 * machines' beeper, Q turning a fixed-pitch tone on and off.  GEMU streams
 * it (mono, 44.1 kHz) to its mixer: a square wave at the set frequency
 * while the gate is on, silence otherwise, +-6000 of 32767.  Here the PC
 * speaker plays it a frame at a time (gemu/beeper.h), and the stream is
 * for the monitor's wavcapture: while the machine records, the tone keeps
 * its samples since the last mix (GEMU's stream buffer), to the sample,
 * from the gate's changes.
 * Option "freq" (Hz) is the pitch at power-on.
 */
#include "gemu/dev/device.h"
#include <stdbool.h>
#include <stdint.h>

#define GEMU_TONE_RATE 44100UL

extern const GemuDeviceType gemu_tone_type;

void gemu_tone_set_gate(GemuDevice *d, bool on);
void gemu_tone_set_freq(GemuDevice *d, unsigned hz);
bool gemu_tone_gate(GemuDevice *d);

/* Keep the samples (true) or only the phase.  Either way the stream is
 * brought up to the machine's time by a gate change and gemu_tone_sync(). */
void gemu_tone_keep(GemuDevice *d, bool keep);
void gemu_tone_sync(GemuDevice *d);
/* The samples kept since the last take (n of them; NULL: none), forgotten
 * by the next call. */
const int16_t *gemu_tone_take(GemuDevice *d, unsigned *n);
