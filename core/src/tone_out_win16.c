/* The tone on waveOut, Windows 3.1's: see gemu/tone_out.h.  Without
 * MMSYSTEM (Windows 3.0 without its Multimedia Extensions), on the PC
 * speaker: SOUND.DRV's voice (win16_dll.c). */
#include "gemu/tone_out.h"
#include "gemu/console.h"
#include "gemu/util.h"
#include "win16_dll.h"
#include <windows.h>
#include <mmsystem.h>
#include <stdbool.h>
#include <stdlib.h>

#define RATE     11025u           /* 8-bit mono: every sound card plays it */
#define LEVEL    23               /* 6000 / 32767 of 127 */
#define GRACE_MS 200u             /* more than the machine asks for */
#define LONG_MS  (GEMU_TONE_MAX_MS + GRACE_MS)
#define LATE_MS  150u             /* of those, gone by before it counts as held */
#define HOLD_MS  2000u            /* a held tone's buffers */
#define HDRS     4u

/* The driver uses these at interrupt time: global, shareable memory. */
typedef struct {
    WAVEHDR hdr[HDRS];
    BYTE    wave[1];              /* LONG_MS of tone, every header's */
} Shared;

struct GemuToneOut {
    HWAVEOUT    wo;
    HGLOBAL     mem;
    Shared FAR *sh;
    unsigned    len;              /* of wave */
    unsigned    period;           /* samples: buffers are a whole number of these */
    unsigned    prepared;         /* headers the driver knows */
    unsigned    next;             /* header to use */
    bool        on;
    bool        hold;             /* on for longer than it was to be */
    uint32_t    end_ms;           /* when it was to end */
    bool        speaker;          /* SOUND.DRV's, not waveOut */
    unsigned    hz;
};

static unsigned ms_to_samples(const GemuToneOut *t, unsigned ms) {
    unsigned n = (unsigned)((uint32_t)ms * RATE / 1000);
    return n - n % t->period;
}

static bool prepare(GemuToneOut *t) {
    t->mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_SHARE | GMEM_ZEROINIT, sizeof(Shared) + t->len);
    t->sh = t->mem ? (Shared FAR *)GlobalLock(t->mem) : NULL;
    if (!t->sh) return false;
    unsigned at = 0;
    for (unsigned i = 0; i < t->len; i++) {
        t->sh->wave[i] = (BYTE)(at < t->period / 2 ? 128 + LEVEL : 128 - LEVEL);
        if (++at == t->period) at = 0;
    }
    for (; t->prepared < HDRS; t->prepared++) {
        WAVEHDR FAR *h = &t->sh->hdr[t->prepared];
        h->lpData = (LPSTR)t->sh->wave;
        h->dwBufferLength = t->len;
        if (waveOutPrepareHeader(t->wo, h, sizeof(*h)) != 0) return false;
        h->dwFlags |= WHDR_DONE;          /* free */
    }
    return true;
}

GemuToneOut *gemu_tone_open(const char *who, unsigned hz) {
    static UINT said;                     /* a busy device is tried again and again */
    GemuToneOut *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->period = (RATE + hz / 2) / hz;
    t->hz = hz;
    if (!gemu_win16_has_mmsystem()) {
        if (!gemu_win16_speaker_open()) {
            gemu_log("%s: no audio output (no MMSYSTEM, and the speaker is in use)\n", who);
            free(t);
            return NULL;
        }
        t->speaker = true;
        gemu_log("%s: audio output opened (the PC speaker)\n", who);
        return t;
    }
    t->len = ms_to_samples(t, LONG_MS);

    PCMWAVEFORMAT f;
    f.wf.wFormatTag = WAVE_FORMAT_PCM;
    f.wf.nChannels = 1;
    f.wf.nSamplesPerSec = f.wf.nAvgBytesPerSec = RATE;
    f.wf.nBlockAlign = 1;
    f.wBitsPerSample = 8;
    UINT err = waveOutOpen(&t->wo, (UINT)WAVE_MAPPER, (const WAVEFORMAT FAR *)&f, 0, 0, 0);
    if (err) {
        if (err != said) gemu_log("%s: no audio output (waveOutOpen failed: %u)\n", who, err);
        said = err;
        free(t);
        return NULL;
    }
    said = 0;
    if (!prepare(t)) {
        gemu_log("%s: no audio output (out of memory)\n", who);
        gemu_tone_close(t);
        return NULL;
    }
    gemu_log("%s: audio output opened\n", who);
    return t;
}

void gemu_tone_close(GemuToneOut *t) {
    if (!t) return;
    if (t->speaker) {
        gemu_win16_speaker_close();
        free(t);
        return;
    }
    waveOutReset(t->wo);
    while (t->prepared) waveOutUnprepareHeader(t->wo, &t->sh->hdr[--t->prepared], sizeof(WAVEHDR));
    waveOutClose(t->wo);
    if (t->sh) GlobalUnlock(t->mem);
    if (t->mem) GlobalFree(t->mem);
    free(t);
}

/* Queues `ms` of tone, if there's a header for it. */
static void put(GemuToneOut *t, unsigned ms) {
    WAVEHDR FAR *h = &t->sh->hdr[t->next];
    if (!(((volatile WAVEHDR FAR *)h)->dwFlags & WHDR_DONE)) return;
    h->dwBufferLength = ms_to_samples(t, ms);
    h->dwFlags &= ~WHDR_DONE;
    if (waveOutWrite(t->wo, h, sizeof(*h)) != 0)
        h->dwFlags |= WHDR_DONE;
    else
        t->next = (t->next + 1) % HDRS;
}

static unsigned queued(const GemuToneOut *t) {
    unsigned n = 0;
    for (unsigned i = 0; i < HDRS; i++)
        n += !(((volatile WAVEHDR FAR *)&t->sh->hdr[i])->dwFlags & WHDR_DONE);
    return n;
}

void gemu_tone_play(GemuToneOut *t, unsigned ms) {
    if (!t) return;
    if (ms > GEMU_TONE_MAX_MS) ms = GEMU_TONE_MAX_MS;
    uint32_t now = gemu_host_ms();
    if (t->speaker) {
        /* queued for as long as it was to go on (and a little); again only
         * when that's changed: each start clicks */
        if (!t->on || (long)(now + ms - t->end_ms) > 0) {
            gemu_win16_speaker_play(t->hz, ms + GRACE_MS);
            t->end_ms = now + ms + GRACE_MS;
            t->on = true;
        }
        return;
    }
    if (!t->on) {
        t->on = true;
        t->end_ms = now + ms;
        put(t, ms + GRACE_MS);
        return;
    }
    /* A program that sets its timer again and again, or a computer too slow
     * for the machine: start over with more.  A buffer added to a short one
     * would only be heard from the driver's next half on; two long ones in
     * the queue are always ahead of it. */
    if (!t->hold) {
        if ((long)(now + ms - t->end_ms) < (long)LATE_MS) return;
        waveOutReset(t->wo);
        t->hold = true;
    }
    while (queued(t) < 2) {
        unsigned was = t->next;
        put(t, HOLD_MS);
        if (t->next == was) break;
    }
}

void gemu_tone_stop(GemuToneOut *t) {
    if (!t || !t->on) return;
    if (t->speaker) {
        gemu_win16_speaker_stop();
        t->on = false;
        return;
    }
    waveOutReset(t->wo);
    t->on = t->hold = false;
}
