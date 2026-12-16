/* The runs of tests/fiveclown_core.c, for this port and for GEMU itself
 * (which gives tests/fiveclown_golden.inc): Five Clown on GEMU's stand-ins
 * (fiveclown_standin.inc) - frames, both CPUs, the main NMI's fills of
 * video and colour RAM, the inputs and DIP switches it reads, the sound
 * latch, the picture, the NVRAM kept between runs - then with a sound
 * program and an OKI ROM of this file's own, the OKI's sound through the
 * mixer, and a monitor session.  What each reports is a line (line()) or
 * the monitor's output (mon_note()/mon_flush()).
 *
 * Before it come okim6295.c and machine_5clown.c, with gemu_audio_open(),
 * _queue() and _close() their calls to fc_audio_open(), _queue() and
 * _close() (declared before them, as FC_AUDIO_DECLS below), and from the
 * side including it:
 *   CHECK(expr), line(text)
 *   CYCLES(cpu), INSNS(cpu)   the CPU's counts, 64-bit
 *   FC_RGB(s, x, y)           pixel (x, y)'s colour, 0xRRGGBB
 *   FC_NVRAM_EXT              the NVRAM file's extension (".nvram")
 *   FC_DISPLAY                a display type for MosConfig (no window)
 *   mon_note(text), mon_flush(), mon_begin(monitor)   as in mos_script.inc
 *   QUIET(expr)               expr, with what it prints left out
 */
#include "fiveclown_standin.inc"

/* (for the including side, before okim6295.c and machine_5clown.c)
 * #define FC_AUDIO_DECLS \
 *     static GemuAudioOut *fc_audio_open(const char *who, long rate); \
 *     static void fc_audio_queue(GemuAudioOut *a, const float *samples, size_t n); \
 *     static void fc_audio_close(GemuAudioOut *a); */

/* The sound program (this file's own, at $E000): counts NMIs at $00 and
 * keeps the latch ($02), the OKI's status ($01, and at $10 + count mod 16);
 * every 16th NMI starts phrase 1 on channel 1, 6 later phrase 2 on channels
 * 2 and 3 (-9 dB); on the 12th of 32 it stops channels 1 and 2, on the 26th
 * asks for phrase 3 (whose end is past the ROM) on channel 4.  The idle
 * loop counts at $03. */
static const unsigned char fc_snd_prog[] = {
    0x78, 0xD8, 0xA2, 0xFF, 0x9A, 0xA9, 0x00, 0x85, 0x00, 0x85, 0x03, 0xE6, 0x03, 0x4C, 0x0B, 0xE0,
    0x48, 0x8A, 0x48, 0xAD, 0x06, 0x0E, 0x85, 0x02, 0xAD, 0x06, 0x0C, 0x85, 0x01, 0xA5, 0x00, 0x29,
    0x0F, 0xAA, 0xA5, 0x01, 0x95, 0x10, 0xE6, 0x00, 0xA5, 0x00, 0x29, 0x0F, 0xD0, 0x0A, 0xA9, 0x81,
    0x8D, 0x04, 0x0C, 0xA9, 0x10, 0x8D, 0x04, 0x0C, 0xA5, 0x00, 0x29, 0x0F, 0xC9, 0x06, 0xD0, 0x0A,
    0xA9, 0x82, 0x8D, 0x04, 0x0C, 0xA9, 0x63, 0x8D, 0x04, 0x0C, 0xA5, 0x00, 0x29, 0x1F, 0xC9, 0x0C,
    0xD0, 0x05, 0xA9, 0x30, 0x8D, 0x04, 0x0C, 0xA5, 0x00, 0x29, 0x1F, 0xC9, 0x1A, 0xD0, 0x0A, 0xA9,
    0x83, 0x8D, 0x04, 0x0C, 0xA9, 0x88, 0x8D, 0x04, 0x0C, 0x68, 0xAA, 0x68, 0x40, 0x40,
};
static const unsigned char fc_snd_vectors[6] = { 0x10, 0xE0, 0x00, 0xE0, 0x6D, 0xE0 };

static uint32_t fc_hash(uint32_t h, uint8_t b) {
    return (h ^ b) * 16777619UL;
}

static void fc_write(const char *name, const unsigned char *data, unsigned len) {
    FILE *f = fopen(name, "wb");
    CHECK(f && fwrite(data, 1, len, f) == len);
    fclose(f);
}

/* The OKI ROM's byte i, as the board stores it (encrypted: the machine's
 * load undoes b & 2 ? b ^ 2 : b ^ 0x12).  The phrase table: phrase 1 is
 * $0400-$0FFF, 2 is $1000-$13FF, 3 starts at $2000 and ends at $1FFFF;
 * the rest, ADPCM nibbles from an LCG. */
static uint8_t fc_oki_byte(uint32_t i) {
    static const uint8_t table[32] = {
        0, 0, 0, 0, 0, 0, 0, 0,
        0x00, 0x04, 0x00, 0x00, 0x0F, 0xFF, 0, 0,
        0x00, 0x10, 0x00, 0x00, 0x13, 0xFF, 0, 0,
        0x00, 0x20, 0x00, 0x01, 0xFF, 0xFF, 0, 0,
    };
    uint8_t p;
    if (i < 32) p = table[i];
    else if (i < 0x400) p = 0;
    else p = (uint8_t)(((uint32_t)(i * 1103515245UL + 12345UL) >> 11) ^ (i >> 5));
    return (p & 2) ? (uint8_t)(p ^ 0x12) : (uint8_t)(p ^ 0x02);
}

static void fc_write_files(void) {
    FILE *f = fopen("FC-PRG.ROM", "wb");
    CHECK(f);
    for (unsigned i = 0; i < 0x6000u; i++) CHECK(fputc(0x20, f) != EOF);
    CHECK(fwrite(mos_standin_5clown_prg_top, 1, 0x2000u, f) == 0x2000u);
    fclose(f);
    fc_write("FC-AUDIO.ROM", mos_standin_5clown_audio, sizeof mos_standin_5clown_audio);
    fc_write("FC-GFX.ROM", mos_standin_5clown_gfx, sizeof mos_standin_5clown_gfx);
    fc_write("FC-PROMS.ROM", mos_standin_5clown_proms, sizeof mos_standin_5clown_proms);
    f = fopen("FC-SND.ROM", "wb");
    CHECK(f);
    for (unsigned i = 0; i < 0x2000u; i++)
        CHECK(fputc(i < sizeof fc_snd_prog ? fc_snd_prog[i]
                    : i >= 0x1FFAu ? fc_snd_vectors[i - 0x1FFAu] : 0xEA, f) != EOF);
    fclose(f);
    f = fopen("FC-OKI.ROM", "wb");
    CHECK(f);
    for (uint32_t i = 0; i < 0x10000UL; i++) CHECK(fputc(fc_oki_byte(i), f) != EOF);
    fclose(f);
}

static void fc_remove_files(void) {
    remove("FC-PRG.ROM");
    remove("FC-AUDIO.ROM");
    remove("FC-GFX.ROM");
    remove("FC-PROMS.ROM");
    remove("FC-SND.ROM");
    remove("FC-OKI.ROM");
}

static uint32_t fc_crc(const char *path, long *len) {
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
static int fc_dev;                      /* (an audio output, opened) */
static uint32_t fc_snd_hash, fc_snd_n;
static long fc_snd_peak;
static GemuAudioOut *fc_audio_open(const char *who, long rate) {
    (void)who;
    CHECK(rate == 44100);
    return (GemuAudioOut *)&fc_dev;
}
static void fc_audio_close(GemuAudioOut *a) {
    CHECK(!a || a == (GemuAudioOut *)&fc_dev);
}
static void fc_audio_queue(GemuAudioOut *a, const float *samples, size_t n) {
    CHECK(a == (GemuAudioOut *)&fc_dev);
    for (size_t i = 0; i < n; i++) {
        long v = (long)(samples[i] * 32767.0f);
        fc_snd_hash = fc_hash(fc_hash(fc_snd_hash, (uint8_t)v), (uint8_t)(v >> 8));
        fc_snd_n++;
        if (v > fc_snd_peak) fc_snd_peak = v;
        if (-v > fc_snd_peak) fc_snd_peak = -v;
    }
}

static void fc_nvram_path(char *out, size_t len) {
    gemu_config_path(out, len, "5clown" FC_NVRAM_EXT);
}

/* oki: the sound program and the OKI ROM for the stand-in's sound CPU,
 * soundhw: the OKI (-soundhw msm6295) */
static MosConfig fc_config(bool oki, bool soundhw, const char *opts) {
    MosConfig c;
    memset(&c, 0, sizeof c);
    c.machine = MOS_MACHINE_5CLOWN;
    c.cpu = MOS_CPU_6502;
    c.display_type = FC_DISPLAY;
    c.sound_hw_mask = soundhw ? MOS_SOUNDHW_OKI6295 : 0;
    c.machine_opts = opts;
    c.roms[0].path = "FC-PRG.ROM";   c.roms[0].region = "prg";
    c.roms[1].path = oki ? "FC-SND.ROM" : "FC-AUDIO.ROM";
    c.roms[1].region = "audiocpu";
    c.roms[2].path = "FC-GFX.ROM";   c.roms[2].region = "gfxbanks";
    c.roms[3].path = "FC-PROMS.ROM"; c.roms[3].region = "proms";
    c.n_roms = 4;
    if (oki) {
        c.roms[4].path = "FC-OKI.ROM";
        c.roms[4].region = "oki6295";
        c.n_roms = 5;
    }
    return c;
}

/* One frame of fiveclown_run, with no window: the monitor served, the
 * buttons held (and the coin pressed), the coin's pulse counted down, the
 * frame run. */
static void fc_frame(FiveClownState *s, uint32_t held, bool coin) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_RESET) {
            fiveclown_nvram_save(s);
            mos6502_reset(s->cpu);
            mos6502_reset(s->audiocpu);
        } else if (cmd == GEMU_MON_STEP) {
            for (uint32_t n = gemu_monitor_step_count(s->monitor); n; n--)
                mos6502_step(s->cpu);
            fiveclown_render(s);
        }
    }
    s->held_actions = held;
    if (coin) s->coin_latch = 15;
    if (s->coin_latch > 0) s->coin_latch--;
    if (!gemu_monitor_is_paused(s->monitor)) fiveclown_frame(s);
}

static void fc_report(FiveClownState *s, const char *what, int frame) {
    char o[240];
    const Mos6502 *c = s->cpu, *a = s->audiocpu;
    const Okim6295 *k = &s->oki;
    uint32_t hn = 2166136261UL, ha = hn, hv = hn, hc = hn, hp = hn;
    for (unsigned i = 0; i < FIVECLOWN_NVRAM_SIZE; i++) hn = fc_hash(hn, s->nvram[i]);
    for (unsigned i = 0; i < sizeof s->audio_ram; i++) ha = fc_hash(ha, s->audio_ram[i]);
    for (unsigned i = 0; i < FIVECLOWN_VRAM_SIZE; i++) {
        hv = fc_hash(hv, s->videoram[i]);
        hc = fc_hash(hc, s->colorram[i]);
    }
    for (int y = 0; y < FIVECLOWN_FB_HEIGHT; y++)
        for (int x = 0; x < FIVECLOWN_FB_WIDTH; x++) {
            uint32_t rgb = FC_RGB(s, x, y);
            hp = fc_hash(fc_hash(fc_hash(hp, (uint8_t)rgb), (uint8_t)(rgb >> 8)), (uint8_t)(rgb >> 16));
        }
    snprintf(o, sizeof o,
             "%-5s %3d fr %lu main %lu/%lu A%02X X%02X Y%02X SP%02X P%02X PC%04X "
             "audio %lu/%lu A%02X X%02X Y%02X SP%02X P%02X PC%04X",
             what, frame, (unsigned long)s->frame, (unsigned long)CYCLES(c),
             (unsigned long)INSNS(c), c->A, c->X, c->Y, c->SP, c->P, c->PC,
             (unsigned long)CYCLES(a), (unsigned long)INSNS(a), a->A, a->X, a->Y, a->SP, a->P,
             a->PC);
    line(o);
    snprintf(o, sizeof o,
             "%-5s %3d nv %08lX ar %08lX vr %08lX cr %08lX px %08lX mux %02X latch %02X "
             "nmi %d coin %d crtc %02X:%02X",
             what, frame, (unsigned long)hn, (unsigned long)ha, (unsigned long)hv,
             (unsigned long)hc, (unsigned long)hp, s->mux_data, s->main_latch_d800,
             s->audio_nmi_line, s->coin_latch, s->crtc_addr, s->crtc_regs[0x0A]);
    line(o);
    if (k->audio_dev) {
        snprintf(o, sizeof o,
                 "%-5s %3d oki %d%d%d%d pend %d/%02X ch0 %05lX-%05lX %d %ld/%ld/%d buf %d "
                 "snd %lu/%08lX peak %ld",
                 what, frame, k->ch[0].playing, k->ch[1].playing, k->ch[2].playing,
                 k->ch[3].playing, k->cmd_pending, k->cmd_phrase, (unsigned long)k->ch[0].pos,
                 (unsigned long)k->ch[0].end, k->ch[0].low_nibble, (long)k->ch[0].signal,
                 (long)k->ch[0].step_index, k->ch[0].attenuation, k->frame_n,
                 (unsigned long)fc_snd_n, (unsigned long)fc_snd_hash, fc_snd_peak);
        line(o);
    }
}

static void fc_session(const char *what, const MosConfig *c, int frames) {
    FiveClownState *s;
    QUIET(s = fiveclown_create(c));
    CHECK(s);
    fc_snd_n = 0;
    fc_snd_hash = 2166136261UL;
    fc_snd_peak = 0;
    fc_report(s, what, 0);
    for (int f = 1; f <= frames; f++) {
        uint32_t held = f > 30 && f < 40 ? GEMU_ACTION(FIVECLOWN_ACT_BET) | GEMU_ACTION(FIVECLOWN_ACT_START)
                      : f >= 40 && f < 44 ? GEMU_ACTION(FIVECLOWN_ACT_DUP) : 0;
        fc_frame(s, held, f == 20);
        if (f <= 3 || f % 10 == 0) fc_report(s, what, f);
    }
    QUIET(fiveclown_destroy(s));
}

static void fc_nvram_report(void) {
    char path[200], o[120];
    long len;
    fc_nvram_path(path, sizeof path);
    uint32_t crc = fc_crc(path, &len);
    snprintf(o, sizeof o, "5clown nvram: %ld bytes, CRC %08lX", len, (unsigned long)crc);
    line(o);
}

static void fc_refused(const char *opts) {
    char o[80];
    FiveClownState *s;
    MosConfig c = fc_config(false, false, opts);
    QUIET(s = fiveclown_create(&c));
    snprintf(o, sizeof o, "%s: %s", opts, s ? "created" : "refused");
    line(o);
    if (s) QUIET(fiveclown_destroy(s));
}

static void fiveclown_runs(void) {
    char path[200];
    MosConfig c;
    fc_nvram_path(path, sizeof path);
    remove(path);

    c = fc_config(false, false, NULL);
    fc_session("fc", &c, 60);
    fc_nvram_report();
    /* again: from the NVRAM it kept */
    fc_session("fc2", &c, 12);
    fc_nvram_report();
    c = fc_config(false, false, "dip1=0x5A,dip2=0xC7,dip4=1");
    fc_session("dip", &c, 4);
    remove(path);

    /* the sound program; the OKI heard, then not (no -soundhw msm6295, or
     * no OKI ROM) */
    c = fc_config(true, true, NULL);
    fc_session("oki", &c, 70);
    c = fc_config(true, false, NULL);
    fc_session("oki0", &c, 20);
    c = fc_config(false, true, NULL);
    fc_session("oki1", &c, 3);
    remove(path);

    /* -M settings it hasn't */
    fc_refused("dip5=1");
    fc_refused("dip1=0x100");
    fc_refused("dip3=-1");
}

/* ── The monitor ─────────────────────────────────────────────────────────── */

static const char *const fcmon_script[] = {
    "info qtree", "info board", "info oki", "info cpu", "info mtree",
    "x 0 16", "x e000 16", "x fffa 6", "x 2000 4", "x 800 2", "x 1000 8", "x 1800 8",
    "x c400 1", "x cc00 1", "x d400 1", "x 844 4", "x d800 1",
    "poke e000 0", "x e000 1", "poke 1000 41", "x 1000 1", "poke 10 99",
    "@frames 5", "info board", "x 0 2", "x 10 2",
    "coin", "dipswitch", "dipswitch 2 c7", "dipswitch 4 1", "dipswitch 5 1", "dipswitch",
    "@frames 2", "x 10 2", "info board",
    "stop", "info status", "step", "info cpu", "step 4", "info cpu", "cont",
    "@break", "@frames 2", "info status", "info cpu", "delete", "cont",
    "@frames 3", "savevm S.ST", "poke 0 aa", "loadvm S.ST", "x 0 1", "info board", "info oki",
    "screendump S.PPM", "@crc S.PPM", "@rm S.PPM",
    "system_reset", "info cpu", "@frames 2", "info cpu", "info board",
    "@rm S.ST",
    NULL
};

static FiveClownState *fcmon_s;
static MosConfig fcmon_cfg;

static void fcmon_command(const char *l) {
    char o[100];
    snprintf(o, sizeof o, "(gemu) %s\n", l);
    mon_note(o);
    CHECK(gemu_monitor_enqueue_command(fcmon_s->monitor, l));
    fc_frame(fcmon_s, 0, false);
}

static void fcmon_sessions(void) {
    char o[100];
    gemu_monitor_set_machine("5clown");
    fcmon_cfg = fc_config(true, true, NULL);
    QUIET(fcmon_s = fiveclown_create(&fcmon_cfg));
    CHECK(fcmon_s);
    mon_begin(fcmon_s->monitor);
    for (int i = 0; fcmon_script[i]; i++) {
        const char *l = fcmon_script[i];
        if (!strncmp(l, "@frames ", 8)) {
            for (int n = atoi(l + 8); n > 0; n--) fc_frame(fcmon_s, 0, false);
            fc_frame(fcmon_s, 0, false);
        } else if (!strcmp(l, "@break")) {
            /* at the main CPU's NMI handler */
            snprintf(o, sizeof o, "break %02x%02x", mos_standin_5clown_prg_top[0x1FFB] ^ 0x20,
                     mos_standin_5clown_prg_top[0x1FFA] ^ 0x20);
            fcmon_command(o);
        } else if (!strncmp(l, "@rm ", 4)) {
            CHECK(remove(l + 4) == 0);
        } else if (!strncmp(l, "@crc ", 5)) {
            long len;
            uint32_t crc = fc_crc(l + 5, &len);
            snprintf(o, sizeof o, "=== %s: %ld bytes, CRC %08lX\n", l + 5, len, (unsigned long)crc);
            mon_note(o);
        } else {
            fcmon_command(l);
        }
        mon_flush();
    }
    QUIET(fiveclown_destroy(fcmon_s));
    fcmon_s = NULL;
}

static void fiveclown_script(void) {
    char path[200];
    fc_write_files();
    fiveclown_runs();
    fcmon_sessions();
    fc_remove_files();
    fc_nvram_path(path, sizeof path);
    remove(path);
}
