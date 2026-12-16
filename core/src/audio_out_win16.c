/* Audio output with fade-out on underrun on waveOut, Windows 3.1's - see
 * gemu/audio_out.h.  GEMU's audio_out_win32.c, without its playback thread:
 * the same ring, fade and crossfade, and the same rule for handing a
 * buffer to waveOut (only with a whole buffer's worth in the ring, unless
 * the device is nearly out), applied whenever the machine queues samples
 * or asks what's queued - once a frame, at least.  So the buffers are
 * longer (~23 ms at 44.1 kHz) and more of them are kept ahead.
 *
 * 16-bit samples at the rate asked for if the card plays them, else 8-bit;
 * else half or a quarter of the rate, each sample the average of two or
 * four. */
#include "gemu/audio_out.h"
#include "gemu/console.h"
#include <windows.h>
#include <mmsystem.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define RING      8192u   /* samples: 186 ms at 44.1 kHz mono (GEMU: 0.7 s; 32 KB here) */
#define FRAMES    1024u   /* input sample frames per waveOut buffer */
#define NBUFS     6u      /* waveOut buffers: ~140 ms at 44.1 kHz */
#define MIN_AHEAD 2u      /* buffers the device keeps before one goes back short */

/* The driver uses these at interrupt time: global, shareable memory. */
typedef struct {
    WAVEHDR hdr[NBUFS];
    BYTE    pcm[1];               /* NBUFS buffers of bytes_per_buf */
} Shared;

struct GemuAudioOut {
    HWAVEOUT    wo;
    HGLOBAL     mem;
    Shared FAR *sh;
    unsigned    prepared;
    bool        busy[NBUFS];      /* with the device */
    unsigned    bits, decim;      /* 16 or 8; input frames per output frame */
    unsigned    bytes_per_buf;
    float       mixbuf[FRAMES * 2];
    float       ring[RING];
    unsigned    r, w;             /* free-running: w - r samples are waiting */
    uint32_t    underruns;
    unsigned    channels;
    float       last[2];          /* last sample per channel */
    float       tail[2];          /* faded level per channel */
    float       gain;             /* the stream's share of the mix: 0 after an underrun, ramping to 1 */
    float       fade, ramp;       /* per-sample decay and ramp step */
    bool        starved;
};

static uint32_t all_underruns;    /* every device's (gemu_audio_underruns_all) */

/* audio_out.c's SDL audio callback: n samples from the ring into out. */
static void mix(GemuAudioOut *a, float *out, unsigned n) {
    unsigned r = a->r, w = a->w;
    for (unsigned i = 0; i < n; i += a->channels) {
        bool available = w - r >= a->channels;
        if (available) {
            a->starved = false;
            if (a->gain < 1.0f) {
                a->gain += a->ramp;
                if (a->gain > 1.0f) a->gain = 1.0f;
            }
        } else {
            if (!a->starved) {
                a->starved = true;
                a->underruns++;
                all_underruns++;
            }
            a->gain = 0.0f;
        }
        for (unsigned c = 0; c < a->channels; c++) {
            float s;
            if (available) {
                s = a->ring[r++ & (RING - 1)];
                a->tail[c] *= a->fade;
                s = s * a->gain + a->tail[c] * (1.0f - a->gain);
            } else {
                s = a->last[c] * a->fade;
                a->tail[c] = s;
            }
            out[i + c] = a->last[c] = s;
        }
    }
    a->r = r;
}

/* Mix into buffer i and hand it to waveOut. */
static void submit(GemuAudioOut *a, unsigned i) {
    unsigned n = FRAMES * a->channels, outn = n / a->decim;
    BYTE FAR *pcm = a->sh->pcm + (size_t)i * a->bytes_per_buf;
    mix(a, a->mixbuf, n);
    for (unsigned k = 0; k < outn; k++) {
        /* (output sample k: channel k % channels of frame k / channels) */
        unsigned c = k % a->channels, f = k / a->channels;
        float s = 0.0f;
        for (unsigned j = 0; j < a->decim; j++)
            s += a->mixbuf[(f * a->decim + j) * a->channels + c];
        s /= (float)a->decim;
        if (s > 1.0f) s = 1.0f;
        if (s < -1.0f) s = -1.0f;
        if (a->bits == 16) ((int16_t FAR *)pcm)[k] = (int16_t)(s * 32767.0f);
        else pcm[k] = (BYTE)(int)(128.0f + s * 127.0f);
    }
    WAVEHDR FAR *h = &a->sh->hdr[i];
    h->dwFlags &= ~WHDR_DONE;
    a->busy[i] = true;
    if (waveOutWrite(a->wo, h, sizeof(WAVEHDR)) != 0) {
        h->dwFlags |= WHDR_DONE;
        a->busy[i] = false;
    }
}

/* The playback thread's turn: buffers back from the device refilled. */
static void pump(GemuAudioOut *a) {
    unsigned queued = 0;
    const unsigned whole = FRAMES * a->channels;
    for (unsigned i = 0; i < NBUFS; i++) {
        if (!a->busy[i]) continue;
        if (((volatile WAVEHDR FAR *)&a->sh->hdr[i])->dwFlags & WHDR_DONE) a->busy[i] = false;
        else queued++;
    }
    for (unsigned i = 0; i < NBUFS; i++) {
        if (a->busy[i]) continue;
        if (a->w - a->r < whole && queued >= MIN_AHEAD) break;
        submit(a, i);
        queued++;
    }
}

static UINT try_open(GemuAudioOut *a, int32_t rate, unsigned channels, unsigned bits, unsigned decim,
                     DWORD flags) {
    PCMWAVEFORMAT f;
    f.wf.wFormatTag = WAVE_FORMAT_PCM;
    f.wf.nChannels = (WORD)channels;
    f.wf.nSamplesPerSec = (DWORD)rate / decim;
    f.wf.nBlockAlign = (WORD)(channels * bits / 8);
    f.wf.nAvgBytesPerSec = f.wf.nSamplesPerSec * f.wf.nBlockAlign;
    f.wBitsPerSample = (WORD)bits;
    return waveOutOpen(flags & WAVE_FORMAT_QUERY ? NULL : &a->wo, (UINT)WAVE_MAPPER,
                       (const WAVEFORMAT FAR *)&f, 0, 0, flags);
}

GemuAudioOut *gemu_audio_open(const char *who, int32_t rate) {
    return gemu_audio_open_channels(who, rate, 1);
}

GemuAudioOut *gemu_audio_open_channels(const char *who, int32_t rate, unsigned channels) {
    static const unsigned decims[] = { 1, 2, 4 }, bitses[] = { 16, 8 };
    UINT err = 0;
    if (rate <= 0 || (channels != 1 && channels != 2)) return NULL;
    GemuAudioOut *a = calloc(1, sizeof(*a));
    if (!a) return NULL;
    a->channels = channels;
    /* Fade with a ~3 ms time constant; crossfade back in over ~2 ms. */
    a->fade = 1.0f - 1.0f / (0.003f * (float)rate);
    a->ramp = 1.0f / (0.002f * (float)rate);
    a->starved = true;   /* the start isn't an underrun; it ramps in like one */
    for (unsigned d = 0; d < 3 && !a->bits; d++)
        for (unsigned b = 0; b < 2 && !a->bits; b++) {
            err = try_open(a, rate, channels, bitses[b], decims[d], WAVE_FORMAT_QUERY);
            if (!err) {
                a->bits = bitses[b];
                a->decim = decims[d];
            }
        }
    if (a->bits) err = try_open(a, rate, channels, a->bits, a->decim, 0);
    if (!a->bits || err) {
        gemu_log("%s: no audio output (waveOutOpen failed: %u)\n", who, err);
        free(a);
        return NULL;
    }
    a->bytes_per_buf = FRAMES / a->decim * channels * (a->bits / 8);
    a->mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_SHARE | GMEM_ZEROINIT,
                         sizeof(Shared) + (DWORD)NBUFS * a->bytes_per_buf);
    a->sh = a->mem ? (Shared FAR *)GlobalLock(a->mem) : NULL;
    for (; a->sh && a->prepared < NBUFS; a->prepared++) {
        WAVEHDR FAR *h = &a->sh->hdr[a->prepared];
        h->lpData = (LPSTR)(a->sh->pcm + (size_t)a->prepared * a->bytes_per_buf);
        h->dwBufferLength = a->bytes_per_buf;
        if (waveOutPrepareHeader(a->wo, h, sizeof(*h)) != 0) break;
        h->dwFlags |= WHDR_DONE;          /* free */
    }
    if (a->prepared < NBUFS) {
        gemu_log("%s: no audio output (out of memory)\n", who);
        gemu_audio_close(a);
        return NULL;
    }
    pump(a);                              /* the device starts with silence */
    return a;
}

void gemu_audio_close(GemuAudioOut *a) {
    if (!a) return;
    waveOutReset(a->wo);
    while (a->prepared) waveOutUnprepareHeader(a->wo, &a->sh->hdr[--a->prepared], sizeof(WAVEHDR));
    waveOutClose(a->wo);
    if (a->sh) GlobalUnlock(a->mem);
    if (a->mem) GlobalFree(a->mem);
    free(a);
}

void gemu_audio_flush(GemuAudioOut *a) {
    if (!a) return;
    a->r = a->w = 0;
    a->last[0] = a->last[1] = a->tail[0] = a->tail[1] = a->gain = 0;
    a->starved = true;
}

void gemu_audio_queue(GemuAudioOut *a, const float *samples, size_t n) {
    if (!a) return;
    size_t room = RING - (a->w - a->r);
    if (n > room) n = room;   /* full: a run loop that isn't pacing - drop the rest */
    n -= n % a->channels;
    for (size_t i = 0; i < n; i++) a->ring[a->w++ & (RING - 1)] = samples[i];
    pump(a);
}

uint32_t gemu_audio_queued(const GemuAudioOut *a) {
    if (!a) return 0;
    pump((GemuAudioOut *)a);
    return (uint32_t)(a->w - a->r) * sizeof(float);
}

uint32_t gemu_audio_underruns(const GemuAudioOut *a) { return a ? a->underruns : 0; }
uint32_t gemu_audio_underruns_all(void) { return all_underruns; }
