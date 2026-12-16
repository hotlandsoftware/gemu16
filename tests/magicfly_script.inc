/* The runs of tests/magicfly_core.c, for this port and for GEMU itself
 * (which gives tests/magicfly_golden.inc): Magic Fly and 7 e Mezzo on GEMU's
 * stand-ins (magicfly_standin.inc) - frames, the NMI's fills of video and
 * colour RAM, the DIP switches it reads, the picture, the DAC's sound
 * through the mixer, the NVRAM kept between runs - and a monitor session.
 * What each reports is a line (line()) or the monitor's output
 * (mon_note()/mon_flush()).
 *
 * Before it come machine_magicfly.c, with gemu_audio_open(), _queue() and
 * _close() its calls to mf_audio_open(), _queue() and _close() (declared
 * before it, as MF_AUDIO_DECLS gives them), and from the side including it:
 *   CHECK(expr), line(text)
 *   CYCLES(cpu), INSNS(cpu)   the CPU's counts, 64-bit
 *   MF_RGB(s, i)              pixel i's colour, 0xRRGGBB
 *   MF_NVRAM_EXT              the NVRAM file's extension (".nvram")
 *   MF_DISPLAY                a display type for MosConfig (no window)
 *   mon_note(text), mon_flush(), mon_begin(monitor)   as in mos_script.inc
 *   QUIET(expr)               expr, with what it prints left out
 */
#include "magicfly_standin.inc"

/* (for the including side, before machine_magicfly.c)
 * #define MF_AUDIO_DECLS \
 *     static GemuAudioOut *mf_audio_open(const char *who, long rate); \
 *     static void mf_audio_queue(GemuAudioOut *a, const float *samples, size_t n); \
 *     static void mf_audio_close(GemuAudioOut *a); */

static uint32_t mhash(uint32_t h, uint8_t b) {
    return (h ^ b) * 16777619UL;
}

static void mf_write(const char *name, const unsigned char *data, unsigned len) {
    FILE *f = fopen(name, "wb");
    CHECK(f && fwrite(data, 1, len, f) == len);
    fclose(f);
}

static uint32_t mf_crc(const char *path, long *len) {
    uint32_t crc = 0xFFFFFFFFUL;
    int c;
    FILE *f = fopen(path, "rb");
    *len = 0;
    if (!f) return 0;
    while ((c = fgetc(f)) != EOF) {
        crc ^= (uint8_t)c;
        for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (0xEDB88320UL & (0 - (crc & 1)));
        (*len)++;
    }
    fclose(f);
    return ~crc;
}

/* The sound: what the mixer handed the audio output */
static int mf_dev;                      /* (an audio output, opened) */
static uint32_t mf_snd_hash, mf_snd_n;
static GemuAudioOut *mf_audio_open(const char *who, long rate) {
    (void)who;
    CHECK(rate == 44100);
    return (GemuAudioOut *)&mf_dev;
}
static void mf_audio_close(GemuAudioOut *a) {
    CHECK(!a || a == (GemuAudioOut *)&mf_dev);
}
static void mf_audio_queue(GemuAudioOut *a, const float *samples, size_t n) {
    CHECK(a == (GemuAudioOut *)&mf_dev);
    for (size_t i = 0; i < n; i++) {
        long v = (long)(samples[i] * 32767.0f);
        mf_snd_hash = mhash(mhash(mf_snd_hash, (uint8_t)v), (uint8_t)(v >> 8));
        mf_snd_n++;
    }
}

static void mf_nvram_path(char *out, size_t len, bool mezzo) {
    gemu_config_path(out, len, mezzo ? "7mezzo" MF_NVRAM_EXT : "magicfly" MF_NVRAM_EXT);
}

static MosConfig mf_config(bool mezzo, bool sound, const char *opts) {
    static const char *const regions[] = { "maincpu", "gfx0", "gfx1", "gfx2" };
    static const char *const files[] = { "MF-PRG.ROM", "MF-GFX0.ROM", "MF-GFX1.ROM", "MF-GFX2.ROM" };
    MosConfig c;
    memset(&c, 0, sizeof c);
    c.machine = MOS_MACHINE_MAGICFLY;
    c.cpu = MOS_CPU_6502;
    c.display_type = MF_DISPLAY;
    c.is_7mezzo = mezzo;
    c.sound = sound ? MOS_SOUND_PCSPK : MOS_SOUND_NONE;
    c.machine_opts = opts;
    for (int i = 0; i < 4; i++) {
        c.roms[i].path = files[i];
        c.roms[i].region = regions[i];
    }
    c.n_roms = 4;
    return c;
}

/* One frame of magicfly_run, with no window: the monitor served, the
 * buttons held (and the coin pressed), the coin's pulse counted down, the
 * frame run. */
static void mf_frame(MagicflyState *s, uint32_t held, bool coin) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_RESET) {
            magicfly_nvram_save(s);
            mos6502_reset(s->cpu);
        } else if (cmd == GEMU_MON_STEP) {
            for (uint32_t n = gemu_monitor_step_count(s->monitor); n; n--)
                magicfly_step_insn(s);
            magicfly_render(s);
        }
    }
    s->held_actions = held;
    if (coin) s->coin_latch = 15;
    if (s->coin_latch > 0) s->coin_latch--;
    if (!gemu_monitor_is_paused(s->monitor)) magicfly_frame(s);
}

static void mf_report(MagicflyState *s, const char *what, int frame) {
    char o[240];
    const Mos6502 *c = s->cpu;
    uint32_t hn = 2166136261UL, hv = hn, hc = hn, hp = hn;
    for (unsigned i = 0; i < MAGICFLY_NVRAM_SIZE; i++) hn = mhash(hn, s->nvram[i]);
    for (unsigned i = 0; i < MAGICFLY_VRAM_SIZE; i++) {
        hv = mhash(hv, s->videoram[i]);
        hc = mhash(hc, s->colorram[i]);
    }
    for (unsigned i = 0; i < (unsigned)MAGICFLY_FB_WIDTH * MAGICFLY_FB_HEIGHT; i++) {
        uint32_t rgb = MF_RGB(s, i);
        hp = mhash(mhash(mhash(hp, (uint8_t)rgb), (uint8_t)(rgb >> 8)), (uint8_t)(rgb >> 16));
    }
    snprintf(o, sizeof o,
             "%-6s %3d fr %lu cyc %lu insn %lu A%02X X%02X Y%02X SP%02X P%02X PC%04X nv %08lX "
             "vr %08lX cr %08lX px %08lX sel %X dsw %02X coin %d dac %d/%d crtc %02X:%02X "
             "snd %lu/%08lX",
             what, frame, (unsigned long)s->frame, (unsigned long)CYCLES(c),
             (unsigned long)INSNS(c), c->A, c->X, c->Y, c->SP, c->P, c->PC, (unsigned long)hn,
             (unsigned long)hv, (unsigned long)hc, (unsigned long)hp, s->input_selector, s->dsw0,
             s->coin_latch, s->dac_bit, s->dac_frame_n, s->crtc_addr, s->crtc_regs[0x0A],
             (unsigned long)mf_snd_n, (unsigned long)mf_snd_hash);
    line(o);
}

static void mf_session(const char *what, const MosConfig *c, int frames) {
    MagicflyState *s;
    QUIET(s = magicfly_create(c));
    CHECK(s);
    mf_snd_n = 0;
    mf_snd_hash = 2166136261UL;
    mf_report(s, what, 0);
    for (int f = 1; f <= frames; f++) {
        mf_frame(s, f > 30 && f < 40 ? GEMU_ACTION(MAGICFLY_ACT_DEAL) : 0, f == 20);
        if (f <= 3 || f % 10 == 0) mf_report(s, what, f);
    }
    QUIET(magicfly_destroy(s));
}

static void mf_nvram_report(bool mezzo) {
    char path[200], o[120];
    long len;
    mf_nvram_path(path, sizeof path, mezzo);
    uint32_t crc = mf_crc(path, &len);
    snprintf(o, sizeof o, "%s nvram: %ld bytes, CRC %08lX", mezzo ? "7mezzo" : "magicfly", len,
             (unsigned long)crc);
    line(o);
}

static void magicfly_runs(void) {
    char path[200];
    MosConfig c;
    mf_write("MF-PRG.ROM", mos_standin_magicfly_prg, sizeof mos_standin_magicfly_prg);
    mf_write("MF-GFX0.ROM", mos_standin_magicfly_gfx0, sizeof mos_standin_magicfly_gfx0);
    mf_write("MF-GFX1.ROM", mos_standin_magicfly_gfx1, sizeof mos_standin_magicfly_gfx1);
    mf_write("MF-GFX2.ROM", mos_standin_magicfly_gfx2, sizeof mos_standin_magicfly_gfx2);
    mf_nvram_path(path, sizeof path, false);
    remove(path);
    mf_nvram_path(path, sizeof path, true);
    remove(path);

    c = mf_config(false, true, NULL);
    mf_session("mf", &c, 60);
    mf_nvram_report(false);
    /* again: from the NVRAM it kept */
    mf_session("mf2", &c, 12);
    mf_nvram_report(false);

    c = mf_config(true, false, "dsw=0x5A");
    mf_session("7m", &c, 40);
    mf_nvram_report(true);
    c = mf_config(true, true, NULL);
    mf_session("7m2", &c, 12);

    /* -M settings it hasn't */
    MagicflyState *s;
    c = mf_config(false, false, "dsw=0x1FF");
    QUIET(s = magicfly_create(&c));
    line(s ? "dsw=0x1FF: created" : "dsw=0x1FF: refused");
    if (s) QUIET(magicfly_destroy(s));
    c = mf_config(false, false, "speed=2");
    QUIET(s = magicfly_create(&c));
    line(s ? "speed=2: created" : "speed=2: refused");
    if (s) QUIET(magicfly_destroy(s));
}

/* ── The monitor ─────────────────────────────────────────────────────────── */

static const char *const mfmon_script[] = {
    "info qtree", "info board", "info cpu", "info mtree",
    "x 0 16", "x c000 16", "x fffa 6", "x 800 2", "x 1000 8", "x 1800 8", "x 2800 1",
    "poke c000 0", "x c000 1", "poke 1000 41", "x 1000 1", "poke 10 99",
    "@frames 5", "info board", "x 0 2", "x 10 2",
    "coin", "dipswitch", "dipswitch 7f", "dipswitch", "@frames 2", "x 10 2", "info board",
    "stop", "info status", "step", "info cpu", "step 4", "info cpu", "cont",
    "break c016", "@frames 2", "info status", "info cpu", "delete", "cont",
    "@frames 3", "savevm S.ST", "poke 0 aa", "loadvm S.ST", "x 0 1", "info board",
    "screendump S.PPM", "@crc S.PPM", "@rm S.PPM",
    "system_reset", "info cpu", "@frames 2", "info cpu", "info board",
    "@rm S.ST",
    NULL
};

static MagicflyState *mfmon_s;
static MosConfig mfmon_cfg;

static void mfmon_sessions(void) {
    char o[100];
    gemu_monitor_set_machine("magicfly");
    mfmon_cfg = mf_config(false, true, NULL);
    QUIET(mfmon_s = magicfly_create(&mfmon_cfg));
    CHECK(mfmon_s);
    mon_begin(mfmon_s->monitor);
    for (int i = 0; mfmon_script[i]; i++) {
        const char *l = mfmon_script[i];
        if (!strncmp(l, "@frames ", 8)) {
            for (int n = atoi(l + 8); n > 0; n--) mf_frame(mfmon_s, 0, false);
            mf_frame(mfmon_s, 0, false);
        } else if (!strncmp(l, "@rm ", 4)) {
            CHECK(remove(l + 4) == 0);
        } else if (!strncmp(l, "@crc ", 5)) {
            long len;
            uint32_t crc = mf_crc(l + 5, &len);
            snprintf(o, sizeof o, "=== %s: %ld bytes, CRC %08lX\n", l + 5, len, (unsigned long)crc);
            mon_note(o);
        } else {
            snprintf(o, sizeof o, "(gemu) %s\n", l);
            mon_note(o);
            CHECK(gemu_monitor_enqueue_command(mfmon_s->monitor, l));
            mf_frame(mfmon_s, 0, false);
        }
        mon_flush();
    }
    QUIET(magicfly_destroy(mfmon_s));
    mfmon_s = NULL;
}

static void magicfly_script(void) {
    char path[200];
    magicfly_runs();
    mfmon_sessions();
    remove("MF-PRG.ROM");
    remove("MF-GFX0.ROM");
    remove("MF-GFX1.ROM");
    remove("MF-GFX2.ROM");
    mf_nvram_path(path, sizeof path, false);
    remove(path);
    mf_nvram_path(path, sizeof path, true);
    remove(path);
}
