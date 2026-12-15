/* A gated square-wave tone as a core device: see tone.h. */
#include "audio/tone.h"
#include "gemu/dev/option.h"
#include "gemu/dev/scheduler.h"
#include "gemu/dev/state.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TONE_LEVEL 6000
#define TONE_KEEP  4096u    /* samples: past that (a long step), the last one holds */

/* The phase in 1/44100ths of a period (GEMU's is a double, 0 to 1: a
 * sample is + in its first half). */
typedef struct {
    uint8_t  gate;
    uint32_t freq;
    uint32_t phase;
    uint64_t pos;          /* the stream's next sample */
    int16_t *kept;         /* gemu_tone_keep: the samples since the last take */
    unsigned n_kept;
} Tone;

static void tone_resync(GemuDevice *d) {
    Tone *t = d->priv;
    t->pos = gemu_cycles_in((uint32_t)GEMU_TONE_RATE, gemu_now(d->machine));
    t->n_kept = 0;
}

/* The stream up to the machine's time, with the gate and pitch so far (as
 * GEMU's gemu_stream_update: going back or a second's gap starts again). */
static void tone_update(GemuDevice *d) {
    Tone *t = d->priv;
    uint64_t to = gemu_cycles_in((uint32_t)GEMU_TONE_RATE, gemu_now(d->machine));
    if (to < t->pos || to - t->pos > GEMU_TONE_RATE) {
        tone_resync(d);
        return;
    }
    unsigned n = (unsigned)(to - t->pos);
    t->pos = to;
    if (!n) return;
    if (!t->kept) {
        if (t->gate) t->phase = (uint32_t)((t->phase + (uint32_t)n * t->freq) % GEMU_TONE_RATE);
        return;
    }
    unsigned room = TONE_KEEP - t->n_kept, k = n < room ? n : room;
    int16_t *out = t->kept + t->n_kept;
    t->n_kept += k;
    if (!t->gate) {
        memset(out, 0, k * sizeof *out);
        return;
    }
    unsigned p = (unsigned)t->phase, f = (unsigned)t->freq;     /* 16 bits: under 44100 + 20000 */
    for (unsigned i = 0; i < k; i++) {
        out[i] = p < (unsigned)(GEMU_TONE_RATE / 2) ? TONE_LEVEL : -TONE_LEVEL;
        p += f;
        if (p >= (unsigned)GEMU_TONE_RATE) p -= (unsigned)GEMU_TONE_RATE;
    }
    t->phase = (uint32_t)((p + (uint32_t)(n - k) * f) % GEMU_TONE_RATE);
}

void gemu_tone_set_gate(GemuDevice *d, bool on) {
    Tone *t = d->priv;
    if (t->gate == on) return;
    tone_update(d);
    t->gate = on;
}

void gemu_tone_set_freq(GemuDevice *d, unsigned hz) {
    Tone *t = d->priv;
    if (t->freq == hz) return;
    tone_update(d);
    t->freq = hz;
}

bool gemu_tone_gate(GemuDevice *d) { return ((Tone *)d->priv)->gate != 0; }

void gemu_tone_sync(GemuDevice *d) { tone_update(d); }

void gemu_tone_keep(GemuDevice *d, bool keep) {
    Tone *t = d->priv;
    tone_update(d);
    if (keep && !t->kept) t->kept = malloc(TONE_KEEP * sizeof *t->kept);
    if (!keep) {
        free(t->kept);
        t->kept = NULL;
    }
    t->n_kept = 0;
}

const int16_t *gemu_tone_take(GemuDevice *d, unsigned *n) {
    Tone *t = d->priv;
    *n = t->n_kept;
    t->n_kept = 0;
    return *n ? t->kept : NULL;
}

static const GemuOptionDef tone_opts[] = {
    { "freq", "pitch (Hz)", GEMU_OPT_INT, "250", 1, 20000, NULL },
    { NULL, NULL, 0, NULL, 0, 0, NULL },
};

static bool tone_init(GemuDevice *d) {
    Tone *t = d->priv;
    t->freq = (uint32_t)gemu_opt_int(d, "freq");
    return GEMU_STATE_MEMBER(d, "", t, gate) && GEMU_STATE_MEMBER(d, "", t, freq) &&
           GEMU_STATE_MEMBER(d, "", t, phase);
}

static void tone_reset(GemuDevice *d, GemuResetKind kind) {
    (void)kind;
    gemu_tone_set_gate(d, false);
}

static void tone_destroy(GemuDevice *d) { free(((Tone *)d->priv)->kept); }

/* After a load: the stream starts again at the loaded moment. */
static void tone_post_load(GemuDevice *d) { tone_resync(d); }

static void tone_describe(GemuDevice *d, char *buf, size_t len) {
    const Tone *t = d->priv;
    snprintf(buf, len, "%lu Hz, %s", (unsigned long)t->freq, t->gate ? "sounding" : "silent");
}

const GemuDeviceType gemu_tone_type = {
    .name = "tone", .desc = "Gated square-wave tone (beeper)", .size = sizeof(Tone),
    .options = tone_opts, .init = tone_init, .reset = tone_reset, .destroy = tone_destroy,
    .describe = tone_describe, .post_load = tone_post_load,
};
