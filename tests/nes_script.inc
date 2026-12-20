/* The runs of tests/nes_core.c, for this port and for GEMU itself (which
 * gives tests/nes_golden.inc): the stand-in program (nes_standin.inc) on
 * NROM, MMC1 with CHR RAM and MMC3 cartridges made here, on the NES, the
 * PAL NES, the Dendy and the Famicom (its keyboard and microphone), with a
 * Super NES pad and a Zapper, on a VS. System board from chips and on the
 * Disk System from a disk (the built-in BIOS) - frames, the CPU, the RAM,
 * the PPU's memories and picture, the APU and its samples, the mapper; the
 * pads - then a monitor session.  What each reports is a line (line()) or
 * the monitor's output (mon_note() / mon_flush()).
 *
 * Before it come machine_nes.c and nes_frontend.c, and from the side
 * including them:
 *   CHECK(expr), line(text)
 *   N_CYCLES(s), N_INSNS(s)     the CPU's counts, 64-bit
 *   N_FRAME(s)                  the PPU's frame count, 64-bit
 *   N_DISPLAY                   a display type for MosConfig (no window)
 *   mon_note(text), mon_flush(), mon_begin(monitor)   as in mos_script.inc
 *   QUIET(expr)                 expr, with what it prints left out
 */
#include "nes_standin.inc"

static uint32_t ns_hash(uint32_t h, uint8_t b) {
    return (h ^ b) * 16777619UL;
}

/* text: without its CRs (DOS ends a text file's lines CR LF) */
static uint32_t ns_crc(const char *path, long *len) {
    FILE *f = fopen(path, "rb");
    uint32_t crc = 0xFFFFFFFFUL;
    int ch;
    *len = 0;
    if (!f) return 0;
    while ((ch = fgetc(f)) != EOF) {
        crc ^= (uint8_t)ch;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1)));
        (*len)++;
    }
    fclose(f);
    return ~crc;
}

static unsigned char ns_buf[8192];

/* 8K bank n of the PRG: the program in banks 0 and 2 (at $C000, its DMC
 * sample at $D000), the vectors at the end of banks 1 and 3, the rest a
 * pattern of the bank's own */
static void ns_prg_bank(unsigned n, bool fds) {
    for (unsigned o = 0; o < 8192u; o++)
        ns_buf[o] = (unsigned char)(((o ^ (o >> 8)) + n * 37u + (o >> 11) * 11u) & 0xFF);
    if (fds || !(n & 1)) {
        if (fds) memcpy(ns_buf, nes_standin_fds_code, sizeof nes_standin_fds_code);
        else     memcpy(ns_buf, nes_standin_cart_code, sizeof nes_standin_cart_code);
        for (unsigned i = 0; i < 256u; i++)            /* the DMC's sample */
            ns_buf[0x1000 + i] = (unsigned char)((i * 73u) ^ (i >> 2));
    }
    if (fds) memcpy(ns_buf + 0x1FFA, nes_standin_fds_vec, 6);
    else if (n & 1) memcpy(ns_buf + 0x1FFA, nes_standin_cart_vec, 6);
}

/* CHR bank n (8K): tiles of a pattern, each with its edges opaque; the
 * sprites' tile 1 solid (sprite 0 hits) */
static void ns_chr_bank(unsigned n) {
    for (unsigned o = 0; o < 8192u; o++) {
        unsigned t = o >> 4, r = o & 7;
        ns_buf[o] = (unsigned char)(((t * 7u + r * 13u) ^ (o & 8 ? t >> 1 : r << 3)) + n * 91u);
        if (!(o & 8)) ns_buf[o] |= 0x81;
    }
    for (unsigned r = 0; r < 16; r++) ns_buf[0x1010 + r] = 0xFF;
}

static void ns_put(FILE *f, unsigned len) {
    CHECK(fwrite(ns_buf, 1, len, f) == len);
}

/* An iNES cartridge: 32K of PRG, 8K of CHR ROM (or none: CHR RAM) */
static void ns_write_cart(const char *name, unsigned mapper, bool chr_rom, uint8_t flags6) {
    FILE *f = fopen(name, "wb");
    unsigned char head[16];
    memset(head, 0, sizeof head);
    memcpy(head, "NES\x1a", 4);
    head[4] = 2;
    head[5] = chr_rom ? 1 : 0;
    head[6] = (unsigned char)(((mapper & 0x0F) << 4) | flags6);
    head[7] = (unsigned char)(mapper & 0xF0);
    CHECK(f && fwrite(head, 1, 16, f) == 16);
    for (unsigned n = 0; n < 4; n++) {
        ns_prg_bank(n, false);
        ns_put(f, 8192);
    }
    if (chr_rom) {
        ns_chr_bank(0);
        ns_put(f, 8192);
    }
    fclose(f);
}

/* The VS. System board's chips: the same PRG in four 8K sockets, two CHR
 * banks, a 2C04 palette */
static const char *const ns_vs_prg[4] = { "NSVS1D.ROM", "NSVS1C.ROM", "NSVS1B.ROM", "NSVS1A.ROM" };
static const char *const ns_vs_chr[2] = { "NSVS2B.ROM", "NSVS2A.ROM" };
static void ns_write_vs(void) {
    for (unsigned n = 0; n < 4; n++) {
        FILE *f = fopen(ns_vs_prg[n], "wb");
        CHECK(f);
        ns_prg_bank(n, false);
        ns_put(f, 8192);
        fclose(f);
    }
    for (unsigned n = 0; n < 2; n++) {
        FILE *f = fopen(ns_vs_chr[n], "wb");
        CHECK(f);
        ns_chr_bank(n);
        ns_put(f, 8192);
        fclose(f);
    }
    FILE *f = fopen("NSVS.PAL", "wb");
    CHECK(f);
    for (unsigned i = 0; i < 192u; i++) ns_buf[i] = (unsigned char)((i * 5u + (i >> 3)) & 7);
    ns_put(f, 192);
    fclose(f);
}

/* A Disk System disk (.fds, one side): the program at $C000 (8K, its
 * vectors at $DFFA), a pattern at $6000, CHR */
static void ns_write_fds(const char *name) {
    static const unsigned char info_tail[] = { 0x01, 'T', 'S', 'T', ' ', 0x00, 0x00, 0x00, 0x00, 0x0F };
    FILE *f = fopen(name, "wb");
    unsigned char head[56];
    uint32_t used = 0;
    memset(head, 0, 16);
    memcpy(head, "FDS\x1a", 4);
    head[4] = 1;
    CHECK(f && fwrite(head, 1, 16, f) == 16);
    /* block 1: the disk's information */
    memset(head, 0, sizeof head);
    head[0] = 0x01;
    memcpy(head + 1, "*NINTENDO-HVC*", 14);
    memcpy(head + 15, info_tail, sizeof info_tail);
    CHECK(fwrite(head, 1, 56, f) == 56);
    used += 56;
    /* block 2: three files */
    head[0] = 0x02;
    head[1] = 3;
    CHECK(fwrite(head, 1, 2, f) == 2);
    used += 2;
    for (unsigned n = 0; n < 3; n++) {
        static const uint16_t addr[3] = { 0xC000u, 0x6000u, 0x0000u };
        static const uint16_t size[3] = { 0x2000u, 0x1000u, 0x2000u };
        memset(head, 0, 17);
        head[0] = 0x03;
        head[1] = (unsigned char)n;
        head[2] = (unsigned char)n;
        memcpy(head + 3, n == 0 ? "MAIN    " : n == 1 ? "DATA    " : "CHR     ", 8);
        head[11] = (unsigned char)(addr[n] & 0xFF);
        head[12] = (unsigned char)(addr[n] >> 8);
        head[13] = (unsigned char)(size[n] & 0xFF);
        head[14] = (unsigned char)(size[n] >> 8);
        head[15] = n == 2 ? 1 : 0;
        head[16] = 0x04;
        CHECK(fwrite(head, 1, 17, f) == 17);
        if (n == 0) ns_prg_bank(0, true);
        else if (n == 1) ns_prg_bank(5, false);
        else ns_chr_bank(2);
        ns_put(f, size[n]);
        used += 17u + size[n];
    }
    memset(ns_buf, 0, sizeof ns_buf);
    while (used < 65500UL) {
        unsigned n = 65500UL - used > sizeof ns_buf ? (unsigned)sizeof ns_buf : (unsigned)(65500UL - used);
        ns_put(f, n);
        used += n;
    }
    fclose(f);
}

static MosConfig ns_config(const char *cart) {
    MosConfig c;
    memset(&c, 0, sizeof c);
    c.machine = MOS_MACHINE_NES;
    c.cpu = MOS_CPU_2A03;
    c.vga = MOS_VGA_RP2C02;
    c.sound = MOS_SOUND_2A03;
    c.display_type = N_DISPLAY;
    c.cart_path = cart;
    c.ports[0] = NES_DEVICE_CONTROLLER;
    c.n_ports = 1;
    return c;
}

/* The mixer's output: a hash of its samples, and how many */
static uint32_t ns_snd_hash;
static uint32_t ns_snd_n;
static void ns_capture(void *ud, const float *samples, size_t frames) {
    (void)ud;
    for (size_t i = 0; i < frames; i++) {
        /* to 1/32768ths: what a 16-bit device gets */
        long v = (long)(samples[i] * 32768.0f);
        ns_snd_hash = ns_hash(ns_hash(ns_snd_hash, (uint8_t)(v & 0xFF)), (uint8_t)((v >> 8) & 0xFF));
    }
    ns_snd_n += (uint32_t)frames;
}

static NesState *ns_new(MosConfig *c) {
    NesState *s;
    QUIET(s = nes_core_create(c));
    CHECK(s);
    if (s->fds_enabled) QUIET(nes_fds_disk_inserted(s));
    nes_reset(s);
    ns_snd_hash = 2166136261UL;
    ns_snd_n = 0;
    gemu_mixer_set_output(s->core->machine, APU2A03_SAMPLE_RATE, 1, ns_capture, NULL);
    return s;
}

/* Where the machine is: the CPU, its RAM, the PPU's memories, registers
 * and picture, the APU's channels, the mapper, the samples so far */
static void ns_report(NesState *s, const char *tag) {
    char o[400];
    uint32_t rh = 2166136261UL, vh = rh, oh = rh, ph = rh, xh = rh, ch = rh;
    nes_sync(s);
    for (unsigned a = 0; a < 0x800u; a++) rh = ns_hash(rh, s->ram[a]);
    for (unsigned a = 0; a < 0x1000u; a++) vh = ns_hash(vh, s->ppu.vram[a]);
    for (unsigned a = 0; a < 256u; a++) oh = ns_hash(oh, s->ppu.oam[a]);
    for (unsigned a = 0; a < 32u; a++) ph = ns_hash(ph, s->ppu.palette[a]);
    for (uint32_t a = 0; a < (uint32_t)RP2C02_WIDTH * RP2C02_HEIGHT; a++)
        xh = ns_hash(xh, s->ppu.pixels[a]);
    for (uint32_t a = 0; a < 0x2000u; a++) ch = ns_hash(ch, nes_cart_chr_read((uint16_t)a, &s->cart));
    const Apu2a03 *p = &s->apu;
    snprintf(o, sizeof o, "%s f%llu l%ld d%ld c%llu i%llu pc%04X a%02X x%02X y%02X p%02X s%02X "
             "ram%08lX vr%08lX oam%08lX pal%08lX px%08lX chr%08lX "
             "ct%02X mk%02X st%02X v%04X t%04X x%u w%d "
             "p%u,%u,%u/%u,%u,%u t%u,%u n%u,%04X d%u,%04X,%u fc%u,%lu,%d "
             "snd%lu,%08lX",
             tag, (unsigned long long)N_FRAME(s), (long)s->ppu.scanline, (long)s->ppu.dot,
             (unsigned long long)N_CYCLES(s), (unsigned long long)N_INSNS(s),
             s->cpu.PC, s->cpu.A, s->cpu.X, s->cpu.Y, s->cpu.P, s->cpu.SP,
             (unsigned long)rh, (unsigned long)vh, (unsigned long)oh, (unsigned long)ph,
             (unsigned long)xh, (unsigned long)ch,
             s->ppu.ppuctrl, s->ppu.ppumask, s->ppu.ppustatus, s->ppu.v, s->ppu.t, s->ppu.x, s->ppu.w,
             p->pulse[0].timer_period, p->pulse[0].len, p->pulse[0].vol,
             p->pulse[1].timer_period, p->pulse[1].len, p->pulse[1].env_dec,
             p->tri.timer_period, p->tri.lin, p->noise.len, p->noise.lfsr,
             p->dmc.level, p->dmc.cur_addr, p->dmc.bytes_rem,
             p->fc_step, (unsigned long)p->fc_div, p->fc_irq,
             (unsigned long)ns_snd_n, (unsigned long)ns_snd_hash);
    line(o);
}

/* The run loop's frame, without the window: the VS. coins counted down,
 * a frame run */
static void ns_frames(NesState *s, int n) {
    while (n-- > 0) {
        if (s->cfg->is_arcade) {
            if (s->vs_coin_latch[0] > 0) s->vs_coin_latch[0]--;
            if (s->vs_coin_latch[1] > 0) s->vs_coin_latch[1]--;
        }
        nes_run_frame(s);
    }
}

/* A run: frames and reports, then the pads */
static void ns_session(NesState *s, const char *name, int input) {
    char t[40];
    static const int at[] = { 1, 2, 5, 12, 30, 60 };
    int done = 0;
    for (int i = 0; i < 6; i++) {
        ns_frames(s, at[i] - done);
        done = at[i];
        snprintf(t, sizeof t, "%s@%d", name, done);
        ns_report(s, t);
    }
    if (!input) return;
    s->ctrl_state[0] = NES_BTN_RIGHT | NES_BTN_A;
    s->ctrl_state[1] = NES_BTN_B;
    ns_frames(s, 5);
    snprintf(t, sizeof t, "%s:right+a", name);
    ns_report(s, t);
    s->ctrl_state[0] = NES_BTN_DOWN | NES_BTN_LEFT | NES_BTN_START;
    s->ctrl_state[1] = 0;
    ns_frames(s, 4);
    snprintf(t, sizeof t, "%s:down+left", name);
    ns_report(s, t);
    s->ctrl_state[0] = 0;
    nes_reset(s);
    ns_frames(s, 10);
    snprintf(t, sizeof t, "%s:reset", name);
    ns_report(s, t);
}

static void ns_runs(void) {
    char o[160];
    ns_write_cart("NSNROM.NES", 0, true, 0x01);
    ns_write_cart("NSMMC1.NES", 1, false, 0x02);
    ns_write_cart("NSMMC3.NES", 4, true, 0x00);
    ns_write_vs();
    ns_write_fds("NSDISK.FDS");

    /* the NES: NROM, vertical; MMC1, CHR RAM and battery RAM; MMC3 */
    MosConfig c = ns_config("NSNROM.NES");
    NesState *s = ns_new(&c);
    ns_session(s, "nrom", 1);
    nes_core_destroy(s);
    c = ns_config("NSMMC1.NES");
    s = ns_new(&c);
    ns_session(s, "mmc1", 0);
    snprintf(o, sizeof o, "mmc1: chr ram %d, $6000 %02X", s->cart.chr_is_ram,
             nes_cart_read(&s->cart, 0x6000, 0x5A));
    line(o);
    nes_core_destroy(s);
    c = ns_config("NSMMC3.NES");
    s = ns_new(&c);
    ns_session(s, "mmc3", 1);
    nes_core_destroy(s);

    /* the PAL NES and the Dendy */
    c = ns_config("NSNROM.NES");
    c.cpu = MOS_CPU_2A07;
    c.is_pal = true;
    s = ns_new(&c);
    ns_session(s, "pal", 0);
    nes_core_destroy(s);
    c = ns_config("NSNROM.NES");
    c.cpu = MOS_CPU_UA6527P;              /* the Dendy's (its machine's -cpu) */
    c.is_pal = c.is_dendy = true;
    s = ns_new(&c);
    ns_session(s, "dendy", 0);
    nes_core_destroy(s);

    /* the Famicom: its keyboard, its microphone */
    c = ns_config("NSMMC3.NES");
    c.famicom_keyboard = true;
    c.ports[1] = NES_DEVICE_FC2_MIC;
    c.n_ports = 2;
    s = ns_new(&c);
    s->kb_keys[0][0] = 0x04;
    s->kb_keys[6][1] = 0x08;
    s->mic_noise = true;
    ns_session(s, "fc", 1);
    nes_core_destroy(s);

    /* a Super NES pad; a Zapper in port 2 */
    c = ns_config("NSNROM.NES");
    c.ports[0] = NES_DEVICE_SNES_CONTROLLER;
    s = ns_new(&c);
    s->ctrl_ext[0] = 0x05;
    ns_session(s, "snes", 1);
    nes_core_destroy(s);
    c = ns_config("NSNROM.NES");
    c.ports[1] = NES_DEVICE_ZAPPER;
    c.n_ports = 2;
    s = ns_new(&c);
    s->zapper_x = 70;
    s->zapper_y = 45;
    s->zapper_trigger_ttl = 4;
    ns_session(s, "zapper", 0);
    nes_core_destroy(s);

    /* the VS. System: its chips, a coin, the DIP switches */
    c = ns_config(NULL);
    c.is_arcade = true;
    c.vga = MOS_VGA_RP2C04_0004;
    for (int i = 0; i < 4; i++) {
        c.roms[i].path = ns_vs_prg[i];
        c.roms[i].region = "prg";
        c.roms[i].addr = (uint32_t)i * 0x2000u;
    }
    for (int i = 0; i < 2; i++) {
        c.roms[4 + i].path = ns_vs_chr[i];
        c.roms[4 + i].region = "gfx1";
        c.roms[4 + i].addr = (uint32_t)i * 0x2000u;
    }
    c.roms[6].path = "NSVS.PAL";
    c.roms[6].region = "ppu1:palette";
    c.roms[6].addr = 0;
    c.n_roms = 7;
    s = ns_new(&c);
    s->vs_coin_latch[0] = 15;
    s->vs_dip = 0x5A;
    ns_session(s, "vs", 1);
    nes_core_destroy(s);

    /* the Disk System: the built-in BIOS boots the disk */
    c = ns_config(NULL);
    c.fds_enabled = true;
    c.fda_path = "NSDISK.FDS";
    s = ns_new(&c);
    ns_session(s, "fds", 1);
    snprintf(o, sizeof o, "fds: $6000 %02X, $C000 %02X, ram %02X %02X",
             s->fds.ram[0], s->fds.ram[0x6000], s->ram[0x07], s->ram[0x09]);
    line(o);
    nes_core_destroy(s);

    /* what's refused */
    c = ns_config("NSVS.PAL");
    QUIET(s = nes_core_create(&c));
    snprintf(o, sizeof o, "palette as a cartridge: %s", s ? "taken" : "refused");
    line(o);
    if (s) nes_core_destroy(s);
    c = ns_config("NSMISSNG.NES");
    QUIET(s = nes_core_create(&c));
    snprintf(o, sizeof o, "no file: %s", s ? "taken" : "refused");
    line(o);
    if (s) nes_core_destroy(s);
    c = ns_config("NSNROM.NES");
    c.machine_opts = "frame_irq";
    QUIET(s = nes_core_create(&c));
    snprintf(o, sizeof o, "-machine frame_irq: %s", s ? "taken" : "refused");
    line(o);
    if (s) nes_core_destroy(s);
}

/* ── Monitor session ─────────────────────────────────────────────────────── */

static const char *const nsmon_script[] = {
    "info qtree", "info cpu", "info mtree", "info status", "@frames 3",
    "x 0 16", "x 200 16", "x c000 16", "x fff0 16", "x 2002 1", "x 4015 1",
    "disas", "disas c000 6", "mapperdump", "ppudump",
    "stop", "info status", "step", "info cpu", "step 10", "info cpu", "cont", "@frames 2",
    "break c20b", "@frames 3", "info status", "delete", "break c1f0", "@frames 3", "info status",
    "info cpu", "x 9 1", "delete", "cont", "@frames 2",
    "watch 1", "@frames 2", "info status", "delete", "cont", "@frames 1",
    "sendkey right-a 4", "@frames 6", "x 2 2", "x 204 4", "sendkey bogus",
    "gamegenie add SXIOPO lives", "gamegenie list", "gamegenie add ZZZ", "@frames 2",
    "gamegenie off SXIOPO", "gamegenie list", "gamegenie delete SXIOPO", "gamegenie list",
    "screendump S.PPM", "@crc S.PPM", "@rm S.PPM",
    "savevm NSSTATE.SAV", "@frames 4", "info cpu", "loadvm NSSTATE.SAV", "info cpu", "@rm NSSTATE.SAV",
    "info block", "eject cartridge", "info block",
    "change cartridge NSMMC3.NES", "info block", "@frames 5", "mapperdump", "ppudump",
    "cartpin 46 open", "@frames 2", "cartpin 46 flaky", "@frames 2", "cartpin 46 good",
    "cartpin 99 open", "@frames 1",
    "system_reset", "info cpu", "@frames 2", "info registers",
    NULL
};

static NesState *nsmon_s;

/* The run loop's handling of the monitor's commands and its frame, without
 * the window */
static void nsmon_poll(void) {
    NesState *s = nsmon_s;
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_RESET) {
            nes_reset(s);
        } else if (cmd == GEMU_MON_STEP) {
            for (uint32_t n = gemu_monitor_step_count(s->monitor); n; n--)
                nes_step_insn(s);
            nes_sync(s);
        }
    }
}

static void nsmon_session(void) {
    char o[100];
    MosConfig c = ns_config("NSNROM.NES");
    gemu_monitor_set_machine("nes");
    QUIET(nsmon_s = nes_create(&c));
    CHECK(nsmon_s);
    ns_snd_hash = 2166136261UL;
    ns_snd_n = 0;
    gemu_mixer_set_output(nsmon_s->core->machine, APU2A03_SAMPLE_RATE, 1, ns_capture, NULL);
    mon_begin(nsmon_s->monitor);
    for (int i = 0; nsmon_script[i]; i++) {
        const char *l = nsmon_script[i];
        if (!strncmp(l, "@frames ", 8)) {
            for (int n = atoi(l + 8); n > 0; n--) {
                nsmon_poll();
                nes_apply_pins(nsmon_s);
                nes_handle_keys(nsmon_s, 0);
                if (!gemu_monitor_is_paused(nsmon_s->monitor))
                    nes_run_frame(nsmon_s);
            }
            nsmon_poll();
        } else if (!strncmp(l, "@rm ", 4)) {
            CHECK(remove(l + 4) == 0);
        } else if (!strncmp(l, "@crc ", 5)) {
            long len;
            uint32_t crc = ns_crc(l + 5, &len);
            snprintf(o, sizeof o, "=== %s: %ld bytes, CRC %08lX\n", l + 5, len, (unsigned long)crc);
            mon_note(o);
        } else {
            snprintf(o, sizeof o, "(gemu) %s\n", l);
            mon_note(o);
            CHECK(gemu_monitor_enqueue_command(nsmon_s->monitor, l));
            nsmon_poll();
        }
        mon_flush();
    }
    ns_report(nsmon_s, "monitor");
    QUIET(nes_destroy(nsmon_s));
    nsmon_s = NULL;
}

static void nes_script(void) {
    ns_runs();
    nsmon_session();
    remove("NSNROM.NES");
    remove("NSMMC1.NES");
    remove("NSMMC3.NES");
    remove("NSDISK.FDS");
    remove("NSVS.PAL");
    for (int i = 0; i < 4; i++) remove(ns_vs_prg[i]);
    for (int i = 0; i < 2; i++) remove(ns_vs_chr[i]);
}
