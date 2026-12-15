#pragma once
/*
 * What the RCA machines share here, where GEMU has its core's own: memory
 * in a save state a page at a time, and the sound - the tone device to the
 * PC speaker a frame at a time, and to the monitor's wavcapture as GEMU's
 * mixer records it.
 */
#include "cdp1802.h"
#include "gemu/beeper.h"
#include "gemu/dev/device.h"
#include "gemu/monitor.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* ── Memory in a save state ──────────────────────────────────────────────────
 * The pages that aren't all zero (a whole state has to fit a segment, and
 * most programs use a few KB): a map of the pages, then those pages.  mem
 * is pages * 256 bytes, in one segment. */
typedef struct {
    uint8_t *mem;
    unsigned pages;         /* 1-256 */
} RcaPages;

bool rca_state_pages(GemuDevice *d, const char *name, RcaPages *p);

/* ── The sound ───────────────────────────────────────────────────────────────
 * A gate (Q, or a tone generator's on and off) and a pitch.  The PC speaker
 * plays the frame's tone if the gate was on for half of it or more (GEMU's
 * starts and stops on the sample; this can't be streamed, see
 * gemu/tone_out.h).  Nobody knows how long it will stay on: the beeper
 * hears of a second, and then of a little more each frame.
 * The tone device (NULL: -soundhw none, silence) is the same gate and pitch
 * as GEMU's: its stream is what wavcapture records, a frame at a time. */
#define RCA_TONE_MS 1000u

typedef struct {
    GemuMachine *machine;
    GemuDevice  *tone;
    const Cdp1802 *cpu;      /* its cycle count: when the gate changes */
    unsigned     hz;
    bool         gate;
    uint32_t     on_since;   /* the cycle the gate went on, or the frame's first */
    unsigned     on_cycles;  /* it was on for in this frame, before that */
    unsigned     tone_ms;    /* what's left of the tone's first length */
    GemuBeeper   beeper;
    FILE        *wav;        /* wavcapture: GEMU's mixer, a frame at a time */
    uint32_t     wav_samples;
    uint64_t     mix_pos;    /* the next sample to mix */
    bool         mix_synced;
} RcaSound;

void rca_sound_init(RcaSound *snd, GemuMachine *m, GemuDevice *tone, const Cdp1802 *cpu,
                    unsigned hz);
void rca_sound_gate(RcaSound *snd, bool on);
void rca_sound_freq(RcaSound *snd, unsigned hz);
/* The end of a frame of frame_cycles machine cycles at mcycle_hz: the
 * speaker, and the frame's samples into the recording. */
void rca_sound_frame(RcaSound *snd, unsigned frame_cycles, uint32_t mcycle_hz);
/* Paused: silent, the sound card free. */
void rca_sound_pause(RcaSound *snd);
/* After a load the mixer goes on from the loaded moment (GEMU's
 * gemu_streams_after_load). */
void rca_sound_post_load(RcaSound *snd);
/* The monitor's wavcapture / stopcapture. */
void rca_sound_set_wav(RcaSound *snd, GemuMonitor *mon);
/* The end: silent, a recording finished. */
void rca_sound_close(RcaSound *snd);
