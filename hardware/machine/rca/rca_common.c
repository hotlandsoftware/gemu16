/* What the RCA machines share: see rca_common.h. */
#include "rca_common.h"
#include "audio/tone.h"
#include "gemu/dev/scheduler.h"
#include "gemu/dev/state.h"
#include <string.h>

/* ── Memory in a save state ──────────────────────────────────────────────── */

static bool page_used(const uint8_t *p) {
    for (unsigned i = 0; i < 256; i++)
        if (p[i]) return true;
    return false;
}

static void pages_save(void *ud, GemuStateWriter *w) {
    const RcaPages *pg = ud;
    uint8_t map[32];
    memset(map, 0, sizeof map);
    for (unsigned p = 0; p < pg->pages; p++)
        if (page_used(pg->mem + (p << 8))) map[p >> 3] |= 1u << (p & 7);
    gemu_state_write(w, map, (pg->pages + 7) / 8);
    for (unsigned p = 0; p < pg->pages; p++)
        if (map[p >> 3] >> (p & 7) & 1) gemu_state_write(w, pg->mem + (p << 8), 256);
}

static bool pages_check(void *ud, GemuStateReader *r) {
    const RcaPages *pg = ud;
    uint8_t map[32];
    uint32_t n = 0;
    if (!gemu_state_read(r, map, (pg->pages + 7) / 8)) return false;
    for (unsigned p = 0; p < pg->pages; p++) n += map[p >> 3] >> (p & 7) & 1;
    return gemu_state_left(r) == n * 256;
}

static bool pages_load(void *ud, GemuStateReader *r) {
    const RcaPages *pg = ud;
    uint8_t map[32];
    if (!gemu_state_read(r, map, (pg->pages + 7) / 8)) return false;
    for (unsigned p = 0; p < pg->pages; p++) {
        if (!(map[p >> 3] >> (p & 7) & 1)) memset(pg->mem + (p << 8), 0, 256);
        else if (!gemu_state_read(r, pg->mem + (p << 8), 256)) return false;
    }
    return true;
}

bool rca_state_pages(GemuDevice *d, const char *name, RcaPages *p) {
    return gemu_state_add_custom(d, name, pages_save, pages_check, pages_load, p);
}

/* ── The sound ───────────────────────────────────────────────────────────── */

void rca_sound_init(RcaSound *snd, GemuMachine *m, GemuDevice *tone, const Cdp1802 *cpu,
                    unsigned hz) {
    memset(snd, 0, sizeof *snd);
    snd->machine = m;
    snd->tone = tone;
    snd->cpu = cpu;
    snd->hz = hz;
}

void rca_sound_gate(RcaSound *snd, bool on) {
    uint32_t now = snd->cpu->cycle_count;
    if (on && !snd->on_since) snd->on_since = now ? now : 1;
    if (!on && snd->on_since) {
        snd->on_cycles += (unsigned)(now - snd->on_since);
        snd->on_since = 0;
    }
    snd->gate = on;
    if (snd->tone) gemu_tone_set_gate(snd->tone, on);
}

void rca_sound_freq(RcaSound *snd, unsigned hz) {
    snd->hz = hz;
    if (snd->tone) gemu_tone_set_freq(snd->tone, hz);
}

/* wavcapture: what GEMU's mixer records, 44.1 kHz mono - the tone's
 * stream, or silence without one - written at the end of each frame. */
static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static bool wav_header(FILE *f, uint32_t samples) {
    static const uint8_t fmt[44] = {
        'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0,
        1, 0, 1, 0, 0x44, 0xAC, 0, 0, 0x88, 0x58, 0x01, 0, 2, 0, 16, 0, 'd', 'a', 't', 'a', 0, 0, 0, 0 };
    uint8_t h[44];
    memcpy(h, fmt, sizeof h);
    put32(h + 4, 36 + samples * 2);
    put32(h + 40, samples * 2);
    return fwrite(h, 1, sizeof h, f) == sizeof h;
}

/* The frame's sound into the recording (GEMU's gemu_mixer_run: its first
 * run, time going back or a second's gap start again from now). */
static void mix(RcaSound *snd) {
    const int16_t *kept = NULL;
    unsigned n_kept = 0;
    if (snd->tone) {
        gemu_tone_sync(snd->tone);
        kept = gemu_tone_take(snd->tone, &n_kept);
    }
    uint64_t target = gemu_cycles_in((uint32_t)GEMU_TONE_RATE, gemu_now(snd->machine));
    if (!snd->mix_synced || target < snd->mix_pos || target - snd->mix_pos > GEMU_TONE_RATE) {
        snd->mix_pos = target;
        snd->mix_synced = true;
        return;
    }
    uint32_t n = (uint32_t)(target - snd->mix_pos);
    snd->mix_pos = target;
    if (!snd->wav) return;
    static uint8_t buf[512];
    unsigned k = 0;
    for (uint32_t i = 0; i < n; i++) {
        int v = i < n_kept ? kept[i] : n_kept ? kept[n_kept - 1] : 0;   /* past the end: held */
        buf[k++] = (uint8_t)v;
        buf[k++] = (uint8_t)((unsigned)v >> 8);
        if (k == sizeof buf || i + 1 == n) {
            fwrite(buf, 1, k, snd->wav);
            k = 0;
        }
    }
    snd->wav_samples += n;
}

void rca_sound_frame(RcaSound *snd, unsigned frame_cycles, uint32_t mcycle_hz) {
    uint32_t now = snd->cpu->cycle_count;
    if (snd->on_since) {
        snd->on_cycles += (unsigned)(now - snd->on_since);
        snd->on_since = now ? now : 1;
    }
    bool on = snd->on_cycles >= frame_cycles / 2;
    snd->on_cycles = 0;
    if (snd->tone) {
        unsigned ms = (unsigned)(frame_cycles * 1000UL / mcycle_hz);
        if (!on || !snd->beeper.sounding)   snd->tone_ms = RCA_TONE_MS;
        else if (snd->tone_ms > 200u + ms)  snd->tone_ms -= ms;
        gemu_beeper_frame(&snd->beeper, "gemu-rca", snd->hz, on ? snd->tone_ms : 0);
    }
    mix(snd);
}

void rca_sound_pause(RcaSound *snd) { gemu_beeper_off(&snd->beeper); }

void rca_sound_post_load(RcaSound *snd) {
    snd->mix_synced = true;
    snd->mix_pos = gemu_cycles_in((uint32_t)GEMU_TONE_RATE, gemu_now(snd->machine));
}

static bool wav_running(void *ud) { return ((const RcaSound *)ud)->wav != NULL; }

static bool wav_start(void *ud, const char *path) {
    RcaSound *snd = ud;
    if (snd->wav || !(snd->wav = fopen(path, "wb"))) return false;
    wav_header(snd->wav, 0);
    snd->wav_samples = 0;
    if (snd->tone) gemu_tone_keep(snd->tone, true);
    return true;
}

static bool wav_stop(void *ud) {
    RcaSound *snd = ud;
    if (!snd->wav) return false;
    if (snd->tone) gemu_tone_keep(snd->tone, false);
    bool ok = fseek(snd->wav, 0, SEEK_SET) == 0 && wav_header(snd->wav, snd->wav_samples);
    ok = fclose(snd->wav) == 0 && ok;
    snd->wav = NULL;
    return ok;
}

void rca_sound_set_wav(RcaSound *snd, GemuMonitor *mon) {
    GemuMonWav wav;
    wav.start = wav_start;
    wav.stop = wav_stop;
    wav.running = wav_running;
    wav.ud = snd;
    gemu_monitor_set_wav(mon, &wav);
}

void rca_sound_close(RcaSound *snd) {
    gemu_beeper_off(&snd->beeper);
    wav_stop(snd);
}
