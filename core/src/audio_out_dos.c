/*
 * Audio output with fade-out on underrun on a Sound Blaster, for DOS - see
 * gemu/audio_out.h.  GEMU's audio_out.c's ring, fade and crossfade (as
 * audio_out_win16.c has them); the card plays a ring of its own, 8-bit
 * mono by auto-initialising DMA (a DSP 2.0 or later: the Sound Blaster
 * 2.0, Pro, 16 and those like them), at the rate asked for or a half,
 * third... of it, up to 22 kHz, each sample the average of those.
 *
 * DOS has no threads: the card's ring is filled from GEMU's whenever the
 * machine queues samples or asks what's queued, and whenever anything
 * idles (gemu/dos.h) - kept LEAD_MS ahead of what the card plays, as
 * SDL's callback is asked for its next buffer; past that, silence, so a
 * wait (a menu, a message) is quiet, not the last few milliseconds again.
 *
 * The card is BLASTER's (A220 I5 D1 ...); no BLASTER, no sound.
 */
#include "gemu/audio_out.h"
#include "gemu/console.h"
#include "gemu/dos.h"
#include "gemu/util.h"
#include <conio.h>
#include <dos.h>
#include <i86.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define RING      8192u   /* samples: 186 ms at 44.1 kHz mono */
#define DMA_BYTES 8192u   /* the card's ring: 370 ms at 22 kHz */
#define MAX_RATE  22050   /* 8-bit mono, auto-init, normal speed: every DSP 2.0 */
#define LEAD_MS   60u     /* filled this far ahead of the card */
#define SIL_BYTES 4096u   /* and silence after that */
#define CHUNK     256u    /* output samples mixed at a time */

struct GemuAudioOut {
    unsigned    decim, channels;
    int32_t     out_rate;
    float       mixbuf[CHUNK * 8 * 2];
    float       ring[RING];
    unsigned    r, w;             /* free-running: w - r samples are waiting */
    uint32_t    underruns;
    float       last[2], tail[2], gain, fade, ramp;
    bool        starved;
    /* the card's ring: what it has played and what's been written, counted
     * from the start (its position read from the DMA controller) */
    uint32_t    played, written, silenced;
    unsigned    last_pos, lead;
    uint32_t    last_pump_ms;
};

static uint32_t all_underruns;

/* ── The card ────────────────────────────────────────────────────────────── */

static unsigned sb_base, sb_irq, sb_dma;
static bool sb_running;
static GemuAudioOut *the_out;
static uint8_t DOSFAR *dma_buf;
static uint32_t dma_phys;
#ifdef __386__
static uint16_t dma_sel;
#else
static unsigned dma_seg;
#endif
static void (__interrupt __far *old_irq)(void);
static unsigned old_mask;

static void dsp_write(uint8_t v) {
    for (unsigned n = 0; n < 0xFFFFu && (inp(sb_base + 0xC) & 0x80); n++) {}
    outp(sb_base + 0xC, v);
}

static int dsp_read(void) {
    for (unsigned n = 0; n < 0xFFFFu; n++)
        if (inp(sb_base + 0xE) & 0x80) return inp(sb_base + 0xA);
    return -1;
}

static bool dsp_reset(void) {
    outp(sb_base + 0x6, 1);
    for (int i = 0; i < 16; i++) inp(sb_base + 0x6);    /* 3 us, on any bus */
    outp(sb_base + 0x6, 0);
    for (unsigned n = 0; n < 1000; n++)
        if (dsp_read() == 0xAA) return true;
    return false;
}

static bool blaster(void) {
    const char *s = getenv("BLASTER");
    if (!s) return false;
    sb_base = 0; sb_irq = 0; sb_dma = 9;
    while (*s) {                     /* words: a letter, then its number */
        char c = *s;
        if (c == 'A' || c == 'a') sb_base = (unsigned)strtoul(s + 1, NULL, 16);
        else if (c == 'I' || c == 'i') sb_irq = (unsigned)strtoul(s + 1, NULL, 10);
        else if (c == 'D' || c == 'd') sb_dma = (unsigned)strtoul(s + 1, NULL, 10);
        while (*s && *s != ' ') s++;
        while (*s == ' ') s++;
    }
    return sb_base && sb_irq && sb_irq < 16 && sb_dma < 4;
}

static void __interrupt __far sb_isr(void) {
    inp(sb_base + 0xE);              /* the DSP's 8-bit interrupt acknowledged */
    if (sb_irq >= 8) outp(0xA0, 0x20);
    outp(0x20, 0x20);
}

static unsigned irq_vector(void) { return sb_irq < 8 ? 8 + sb_irq : 0x70 + sb_irq - 8; }
static unsigned pic_port(void) { return sb_irq < 8 ? 0x21 : 0xA1; }

/* DMA_BYTES of conventional memory, not across a 64 KB page (DMA can't) */
static bool dma_alloc(void) {
    unsigned paras = DMA_BYTES * 2 / 16;
#ifdef __386__
    union REGS r;
    memset(&r, 0, sizeof r);
    r.w.ax = 0x0100;                 /* DPMI: DOS memory */
    r.w.bx = (uint16_t)paras;
    int386(0x31, &r, &r);
    if (r.w.cflag) return false;
    dma_sel = r.w.dx;
    uint32_t phys = (uint32_t)r.w.ax << 4;
#else
    if (_dos_allocmem(paras, &dma_seg) != 0) return false;
    uint32_t phys = (uint32_t)dma_seg << 4;
#endif
    if ((phys & 0xFFFFu) + DMA_BYTES > 0x10000ul) phys = (phys + 0xFFFFul) & ~0xFFFFul;
    dma_phys = phys;
    dma_buf = DOS_PTR(phys >> 4, phys & 15);
    memset(dma_buf, 128, DMA_BYTES);
    return true;
}

static void dma_free(void) {
#ifdef __386__
    union REGS r;
    memset(&r, 0, sizeof r);
    r.w.ax = 0x0101;
    r.w.dx = dma_sel;
    int386(0x31, &r, &r);
#else
    _dos_freemem(dma_seg);
#endif
    dma_buf = NULL;
}

/* Where the card is in its ring */
static unsigned dma_pos(void) {
    unsigned port = sb_dma * 2 + 1, a, b;
    do {
        outp(0x0C, 0);
        a = inp(port); a |= (unsigned)inp(port) << 8;
        outp(0x0C, 0);
        b = inp(port); b |= (unsigned)inp(port) << 8;
    } while (a - b > 2 && b - a > 2);
    unsigned left = (b + 1) & 0xFFFFu;          /* bytes to the ring's end */
    return left > DMA_BYTES ? 0 : (DMA_BYTES - left) % DMA_BYTES;
}

static void sb_stop(void) {
    if (!sb_running) return;
    sb_running = false;
    dsp_write(0xD0);                 /* halt */
    dsp_write(0xDA);                 /* out of auto-init */
    dsp_write(0xD3);                 /* speaker off */
    outp(0x0A, 4 | sb_dma);          /* the DMA channel masked */
    dsp_reset();
    outp(pic_port(), (inp(pic_port()) & ~(1u << (sb_irq & 7))) | (old_mask & (1u << (sb_irq & 7))));
    _dos_setvect(irq_vector(), old_irq);
    dma_free();
}

static bool sb_start(int32_t rate) {
    static const uint8_t page_port[4] = { 0x87, 0x83, 0x81, 0x82 };
    if (!dma_alloc()) return false;
    old_irq = _dos_getvect(irq_vector());
    _dos_setvect(irq_vector(), sb_isr);
    old_mask = (unsigned)inp(pic_port());
    outp(pic_port(), old_mask & ~(1u << (sb_irq & 7)));

    outp(0x0A, 4 | sb_dma);          /* mask */
    outp(0x0C, 0);                   /* the flip-flop */
    outp(0x0B, 0x58 | sb_dma);       /* single, auto-init, memory to card */
    outp(sb_dma * 2, dma_phys & 0xFF);
    outp(sb_dma * 2, (dma_phys >> 8) & 0xFF);
    outp(page_port[sb_dma], (dma_phys >> 16) & 0xFF);
    outp(sb_dma * 2 + 1, (DMA_BYTES - 1) & 0xFF);
    outp(sb_dma * 2 + 1, ((DMA_BYTES - 1) >> 8) & 0xFF);
    outp(0x0A, sb_dma);              /* unmask */

    dsp_write(0xD1);                 /* speaker on */
    dsp_write(0x40);                 /* the rate, as a time constant */
    dsp_write((uint8_t)(256 - 1000000l / rate));
    dsp_write(0x48);                 /* interrupt each half */
    dsp_write((DMA_BYTES / 2 - 1) & 0xFF);
    dsp_write(((DMA_BYTES / 2 - 1) >> 8) & 0xFF);
    dsp_write(0x1C);                 /* 8-bit auto-init output */
    sb_running = true;
    static bool registered;
    if (!registered) atexit(sb_stop);
    registered = true;
    return true;
}

/* ── GEMU's ring (audio_out_win16.c's) ───────────────────────────────────── */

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

/* n output bytes from GEMU's ring into the card's, at a->written */
static void fill(GemuAudioOut *a, unsigned n) {
    unsigned per = a->decim * a->channels;
    while (n) {
        unsigned k = n < CHUNK ? n : CHUNK;
        mix(a, a->mixbuf, k * per);
        for (unsigned i = 0; i < k; i++) {
            float s = 0.0f;
            for (unsigned j = 0; j < per; j++) s += a->mixbuf[i * per + j];
            s /= (float)per;
            if (s > 1.0f) s = 1.0f;
            if (s < -1.0f) s = -1.0f;
            dma_buf[a->written++ % DMA_BYTES] = (uint8_t)(int)(128.0f + s * 127.0f);
        }
        n -= k;
    }
}

static void pump(GemuAudioOut *a) {
    if (!a || !sb_running) return;
    uint32_t now = gemu_host_ms();
    unsigned pos = dma_pos();
    if (now - a->last_pump_ms > (uint32_t)(DMA_BYTES * 1000ul / (uint32_t)a->out_rate) * 3 / 4) {
        /* (away for most of the card's ring: where it is, we don't know but
         * this - start from it) */
        a->played = a->written = a->silenced = pos;
    } else {
        a->played += (pos - a->last_pos + DMA_BYTES) % DMA_BYTES;
    }
    a->last_pos = pos;
    a->last_pump_ms = now;
    if ((int32_t)(a->written - a->played) < 0) a->written = a->played;   /* behind: catch up */
    uint32_t ahead = a->written - a->played;
    if (ahead < a->lead) fill(a, (unsigned)(a->lead - ahead));
    if (a->silenced < a->written) a->silenced = a->written;
    while (a->silenced - a->written < SIL_BYTES) dma_buf[a->silenced++ % DMA_BYTES] = 128;
}

static void pump_idle(void) { pump(the_out); }

GemuAudioOut *gemu_audio_open(const char *who, int32_t rate) {
    return gemu_audio_open_channels(who, rate, 1);
}

GemuAudioOut *gemu_audio_open_channels(const char *who, int32_t rate, unsigned channels) {
    if (rate <= 0 || (channels != 1 && channels != 2)) return NULL;
    if (the_out) {
        gemu_log("%s: no audio output (the Sound Blaster is playing another)\n", who);
        return NULL;
    }
    if (!blaster()) {
        gemu_log("%s: no audio output (no BLASTER setting)\n", who);
        return NULL;
    }
    if (!dsp_reset()) {
        gemu_log("%s: no audio output (no Sound Blaster at %X)\n", who, sb_base);
        return NULL;
    }
    dsp_write(0xE1);
    int major = dsp_read(), minor = dsp_read();
    if (major < 2) {
        gemu_log("%s: no audio output (the Sound Blaster's DSP %d.%02d is older than 2.0)\n",
                 who, major, minor);
        return NULL;
    }
    GemuAudioOut *a = calloc(1, sizeof(*a));
    if (!a) return NULL;
    a->channels = channels;
    a->decim = 1;
    while (rate / (int32_t)a->decim > MAX_RATE) a->decim++;
    a->out_rate = rate / (int32_t)a->decim;
    a->lead = (unsigned)((uint32_t)a->out_rate * LEAD_MS / 1000u);
    a->fade = 1.0f - 1.0f / (0.003f * (float)rate);
    a->ramp = 1.0f / (0.002f * (float)rate);
    a->starved = true;
    dos_init();
    if (!sb_start(a->out_rate)) {
        gemu_log("%s: no audio output (out of memory)\n", who);
        free(a);
        return NULL;
    }
    the_out = a;
    a->last_pump_ms = gemu_host_ms();
    dos_idle_add(pump_idle);
    gemu_log("%s: audio output opened (Sound Blaster at %X, DSP %d.%02d, %ld Hz)\n",
             who, sb_base, major, minor, (long)a->out_rate);
    pump(a);
    return a;
}

void gemu_audio_close(GemuAudioOut *a) {
    if (!a) return;
    if (a == the_out) {
        dos_idle_remove(pump_idle);
        sb_stop();
        the_out = NULL;
    }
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
