/* The runs of tests/rca_core.c, for this port and for GEMU itself (which
 * gives tests/rca_golden.inc): the Studio II, the Pecom 32/64 and Destroyer
 * on GEMU's stand-in programs, inputs changing every frame, and monitor
 * sessions on each.  What each reports is a line (line()) or the monitor's
 * output (mon_note()/mon_flush()).
 *
 * Before it come the machines' .c files and, from the side including it:
 *   CHECK(expr), line(text)
 *   vis_pixels(vis, buf)   the CDP1869's picture into buf, 240x216, its
 *                          dirty flag left as it was
 *   STUDIO2_STEP(s), PECOM_STEP(s), DESTROYER_STEP(s)   the monitor's step
 *   mon_note(text), mon_flush(), mon_begin(monitor)     as in
 *                          vip_monitor_script.inc
 *   QUIET(expr)            expr, with what it prints left out
 * With REAL_ROMS the machines run the ROM images named below (not in this
 * repository: a check by hand) instead of the stand-ins. */
#include "rca_standin.inc"

static uint32_t rrnd_state;
static uint32_t rrnd(void) {
    rrnd_state ^= rrnd_state << 13;
    rrnd_state ^= rrnd_state >> 17;
    rrnd_state ^= rrnd_state << 5;
    return rrnd_state;
}

static uint32_t rhash(const uint8_t *p, unsigned n) {
    uint32_t h = 2166136261UL;
    for (unsigned i = 0; i < n; i++) h = (h ^ p[i]) * (uint32_t)16777619UL;
    return h;
}

static void rca_write(const char *name, const unsigned char *data, unsigned len, unsigned size) {
    FILE *f = fopen(name, "wb");
    CHECK(f && fwrite(data, 1, len, f) == len);
    for (unsigned i = len; i < size; i++) fputc(0, f);
    fclose(f);
}

static void rca_cfg_rom(RcaConfig *c, const char *path, uint32_t addr) {
    c->roms[c->n_roms].path = path;
    c->roms[c->n_roms].addr = addr;
    c->n_roms++;
}

static RcaConfig rca_config(RcaMachineType m, RcaVgaType vga) {
    RcaConfig c;
    memset(&c, 0, sizeof c);
    c.machine = m;
    c.cpu = RCA_CPU_CDP1802;
    c.vga = vga;
    c.sound_hw = RCA_SOUND_PCSPK;
#ifdef REAL_ROMS
    if (m == RCA_MACHINE_STUDIO2) {
        rca_cfg_rom(&c, "S2A.ROM", 0x000); rca_cfg_rom(&c, "S2B.ROM", 0x200);
        rca_cfg_rom(&c, "S2C.ROM", 0x400); rca_cfg_rom(&c, "S2D.ROM", 0x600);
    } else if (m == RCA_MACHINE_PECOM32) {
        rca_cfg_rom(&c, "P32.ROM", 0);
    } else {
        rca_cfg_rom(&c, "DESA.ROM", 0x0000); rca_cfg_rom(&c, "DESB.ROM", 0x0800);
        rca_cfg_rom(&c, "DESC.ROM", 0x1000); rca_cfg_rom(&c, "DESD.ROM", 0x1800);
    }
#else
    rca_cfg_rom(&c, m == RCA_MACHINE_STUDIO2 ? "S2.ROM" : m == RCA_MACHINE_PECOM32 ? "PECOM.ROM" : "DESTROY.ROM", 0);
#endif
    return c;
}

static void rca_write_standins(void) {
    rca_write("S2.ROM", standin_studio2, sizeof standin_studio2, STANDIN_STUDIO2_SIZE);
    rca_write("PECOM.ROM", standin_pecom, sizeof standin_pecom, STANDIN_PECOM_SIZE);
    rca_write("DESTROY.ROM", standin_destroyer, sizeof standin_destroyer, STANDIN_DESTROYER_SIZE);
    /* the Pecom 64's second chip: a pattern */
    static unsigned char second[256];
    for (unsigned i = 0; i < sizeof second; i++) second[i] = (unsigned char)(i * 7 + 1);
    rca_write("PECOM2.ROM", second, sizeof second, 0x4000);
}

static void cpu_line(char *o, size_t n, const Cdp1802 *c) {
    snprintf(o, n, " D%02X DF%d P%X X%X IE%d Q%d R0 %04X R3 %04X R4 %04X R5 %04X EF%d%d%d%d cyc %lu insn %lu",
             c->D, c->DF, c->P, c->X, c->IE, c->Q, c->R[0], c->R[3], c->R[4], c->R[5],
             c->EF[0], c->EF[1], c->EF[2], c->EF[3],
             (unsigned long)c->cycle_count, (unsigned long)c->insn_count);
}

static uint8_t *rca_pix;          /* CDP1869_VISIBLE_W x _H */

static uint32_t vis_hash(Cdp1869 *vis) {
    vis_pixels(vis, rca_pix);
    uint32_t h = 0;
    for (unsigned y = 0; y < CDP1869_VISIBLE_H; y++)
        h = (h ^ rhash(rca_pix + y * CDP1869_VISIBLE_W, CDP1869_VISIBLE_W)) * (uint32_t)16777619UL;
    return h;
}

/* ── Runs ────────────────────────────────────────────────────────────────── */

static void studio2_report(RcaStudio2State *s, const char *what, int frame) {
    char o[200], c[140];
    cpu_line(c, sizeof c, s->cpu);
    snprintf(o, sizeof o, "studio2 %s %4d ram %08lX vram %08lX latch %u%s", what, frame,
             (unsigned long)rhash(s->ram, sizeof s->ram), (unsigned long)rhash(s->vram, sizeof s->vram),
             s->keylatch, c);
    line(o);
}

static void studio2_runs(void) {
    for (int pal = 0; pal < 2; pal++) {
        RcaConfig c = rca_config(RCA_MACHINE_STUDIO2, RCA_VGA_CDP1861);
        c.tv_mode = pal ? RCA_TV_PAL : RCA_TV_NTSC;
        RcaStudio2State *s;
        QUIET(s = rca_studio2_create(&c));
        CHECK(s);
        rrnd_state = 12345 + pal;
        for (int f = 1; f <= 400; f++) {
            if (f > 100) {                      /* a key or two, now and then */
                uint32_t r = rrnd();
                memset(s->keys_a, 0, sizeof s->keys_a);
                memset(s->keys_b, 0, sizeof s->keys_b);
                if (r & 1) s->keys_a[(r >> 1) % 10] = true;
                if (r & 0x100) s->keys_b[(r >> 9) % 10] = true;
            }
            if (f == 250) rca_studio2_reset(s, &c);
            studio2_frame(s);
            if (f <= 3 || f % 50 == 0) studio2_report(s, pal ? "PAL" : "NTSC", f);
        }
        rca_studio2_destroy(s);
    }
}

static void pecom_report(RcaPecom32State *s, const char *what, int frame) {
    char o[220], c[140];
    cpu_line(c, sizeof c, s->cpu);
    snprintf(o, sizeof o, "pecom %s %4d ram1 %08lX ram2 %08lX vis %08lX%s%s", what, frame,
             (unsigned long)rhash(s->ram1, PECOM32_RAM1_SIZE),
             (unsigned long)rhash(s->ram2, PECOM32_RAM2_SIZE),
             (unsigned long)vis_hash(s->vis), s->boot_mirror ? " boot" : "", c);
    line(o);
}

static void pecom_runs(void) {
    for (int p64 = 0; p64 < 2; p64++) {
        RcaConfig c = rca_config(RCA_MACHINE_PECOM32, RCA_VGA_CDP1869);
        if (p64) rca_cfg_rom(&c, "PECOM2.ROM", 0x4000);
#ifdef REAL_ROMS
        if (p64) break;
#endif
        RcaPecom32State *s;
        QUIET(s = rca_pecom32_create(&c));
        CHECK(s);
        rrnd_state = 777 + p64;
        for (int f = 1; f <= 300; f++) {
            if (f > 60) {                       /* the keyboard */
                uint32_t r = rrnd();
                memset(s->keys, 0, sizeof s->keys);
                if (r & 1) s->keys[0x0A + (r >> 1) % 26] |= (uint8_t)(1u << ((r >> 8) & 1));
                s->key_shift = (r >> 10 & 7) == 0;
                s->key_ctrl  = (r >> 13 & 7) == 0;
                s->key_esc   = (r >> 16 & 15) == 0;
                if ((r >> 20 & 31) == 0) s->caps_locked = !s->caps_locked;
            }
            if (f == 200) rca_pecom32_reset(s, &c);
            pecom_frame(s);
            if (f <= 3 || f % 50 == 0) pecom_report(s, p64 ? "64" : "32", f);
        }
        rca_pecom32_destroy(s);
    }
}

static void destroyer_report(RcaDestroyerState *s, int frame) {
    char o[220], c[140];
    cpu_line(c, sizeof c, s->cpu);
    snprintf(o, sizeof o, "destroyer %4d ram %08lX vis %08lX in %02X %02X coins %d %d%s", frame,
             (unsigned long)rhash(s->mem + 0x2000, 0xF400u - 0x2000u),
             (unsigned long)vis_hash(s->vis), s->in0, s->in1, s->coin1_latch, s->coin2_latch, c);
    line(o);
}

static void destroyer_runs(void) {
    RcaConfig c = rca_config(RCA_MACHINE_DESTROYER, RCA_VGA_CDP1869);
    RcaDestroyerState *s;
    QUIET(s = rca_destroyer_create(&c));
    CHECK(s);
    rrnd_state = 4242;
    for (int f = 1; f <= 300; f++) {
        uint32_t held = 0;
        if (f > 60) {
            uint32_t r = rrnd();
            held = r & 0x1F;                    /* starts, left, right, fire */
            if ((r >> 8 & 15) == 0) held |= 1UL << 5;      /* service */
            if ((r >> 12 & 31) == 0) held |= 1UL << 6;     /* coins */
            if ((r >> 17 & 31) == 0) held |= 1UL << 7;
        }
        destroyer_apply_held(s, held);
        destroyer_sync_inputs(s);
        if (f == 200) rca_destroyer_reset(s, &c);
        destroyer_frame(s);
        if (f <= 3 || f % 50 == 0) destroyer_report(s, f);
    }
    rca_destroyer_destroy(s);
}

/* ── Monitor sessions ────────────────────────────────────────────────────────
 * "@studio2", "@studio2pal", "@pecom", "@pecom64", "@destroyer" start a
 * machine; "@frames N" runs it for N frames (while not paused); "@crc FILE"
 * reports a file's CRC-32 and removes it, "@rm FILE" removes one. */

static const char *const rmon_script[] = {
    "@studio2",
    "info qtree", "info roms", "info board", "info vdc", "info tone", "info media", "info block",
    "info mtree",
    "@frames 3", "stop", "info cpu", "info board",
    "x /8xb 0", "x 800 16", "x fe00 8", "x c00 4", "x 400 4",
    "poke 0 1", "x 0 1", "poke 810 aa", "x 810 2", "x fe10 2", "poke c00 1",
    "memsave 0 64 M.BIN", "@crc M.BIN",
    "change cartridge NOFILE.BIN", "change cartridge CART.BIN", "info board", "info block",
    "x 400 4", "x c00 4", "info mtree",
    "change cartridge CART2.BIN", "info board", "x c00 4", "poke c00 1",
    "eject cartridge", "info board", "x 400 4", "info block",
    "break 4c", "cont", "@frames 2", "info status", "info cpu", "delete",
    "step", "info cpu", "step 3", "info cpu",
    "screendump S.PPM", "@crc S.PPM",
    "cont", "@frames 3", "savevm S.ST", "@frames 4", "stop", "poke 880 aa", "loadvm S.ST",
    "x 880 1", "info cpu", "@rm S.ST",
    "cont", "wavcapture W.WAV", "@frames 20", "info tone", "stopcapture", "@crc W.WAV",
    "system_reset", "info cpu", "dipswitch",
    "@studio2pal",
    "info vdc", "info board", "@frames 2", "info vdc", "info cpu",
    "@pecom",
    "info qtree", "info roms", "info board", "info vis", "info tone", "info media", "info mtree",
    "@frames 3", "stop", "info cpu", "info board",
    "x 0 8", "x 8000 8", "x c000 4", "x f400 4", "x f800 8",
    "poke 8000 1", "poke 0 1", "poke 100 55", "x 100 1", "poke c000 66", "x c000 1",
    "poke f800 41", "x f800 2",
    "screendump S.PPM", "dipswitch",
    "step", "info cpu", "step 2", "info cpu", "break 8040", "cont", "@frames 2", "info cpu", "delete",
    "cont", "@frames 3", "savevm S.ST", "@frames 4", "stop", "poke 600 aa", "loadvm S.ST",
    "x 600 1", "info board", "@rm S.ST",
    "cont", "wavcapture W.WAV", "@frames 20", "stopcapture", "@crc W.WAV",
    "system_reset", "info board", "x 0 4",
    "@pecom64",
    "info board", "info mtree", "x c000 4", "poke c000 1", "x c000 1",
    "@destroyer",
    "info qtree", "info roms", "info board", "info vis", "info tone", "info mtree",
    "dipswitch", "dipswitch list", "dipswitch lives 2", "dipswitch lives 9", "dipswitch foo 1",
    "dipswitch lives", "dipswitch LIVES 4 x", "dipswitch coinage 0x40", "dipswitch bonus 0x0c",
    "info board",
    "@frames 3", "stop", "info cpu",
    "x 0 4", "x 2000 8", "x f400 1", "x f800 4", "poke 0 1", "poke 2000 77", "x 2000 1",
    "step", "info cpu", "break 47", "cont", "@frames 2", "info cpu", "delete",
    "screendump S.PPM", "@crc S.PPM",
    "cont", "@frames 3", "savevm S.ST", "@frames 4", "stop", "poke 2080 aa", "loadvm S.ST",
    "x 2080 1", "info board", "@rm S.ST",
    "cont", "wavcapture W.WAV", "@frames 10", "stopcapture", "@crc W.WAV",
    "system_reset", "info board", "dipswitch",
    NULL
};

static uint32_t rmon_crc(const char *path, long *len) {
    static unsigned char buf[512];
    uint32_t crc = 0xFFFFFFFFUL;
    size_t n;
    FILE *f = fopen(path, "rb");
    *len = -1;
    if (!f) return 0;
    *len = 0;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        *len += (long)n;
        for (size_t i = 0; i < n; i++) {
            crc ^= buf[i];
            for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1)));
        }
    }
    fclose(f);
    remove(path);
    return ~crc;
}

/* The one machine of a session */
static RcaConfig rmon_cfg;
static RcaStudio2State *rmon_s2;
static RcaPecom32State *rmon_pc;
static RcaDestroyerState *rmon_ds;

static GemuMonitor *rmon_monitor(void) {
    return rmon_s2 ? rmon_s2->monitor : rmon_pc ? rmon_pc->monitor : rmon_ds->monitor;
}

/* The machine's loop, but for the display: the monitor's commands between frames. */
static void rmon_poll(void) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(rmon_monitor())) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_RESET) {
            if (rmon_s2) rca_studio2_reset(rmon_s2, &rmon_cfg);
            if (rmon_pc) rca_pecom32_reset(rmon_pc, &rmon_cfg);
            if (rmon_ds) rca_destroyer_reset(rmon_ds, &rmon_cfg);
        } else if (cmd == GEMU_MON_STEP) {
            uint32_t n = gemu_monitor_step_count(rmon_monitor());
            for (uint32_t i = 0; i < n; i++) {
                if (rmon_s2) STUDIO2_STEP(rmon_s2);
                if (rmon_pc) PECOM_STEP(rmon_pc);
                if (rmon_ds) DESTROYER_STEP(rmon_ds);
            }
        }
    }
}

static void rmon_end(void) {
    if (rmon_s2) rca_studio2_destroy(rmon_s2);
    if (rmon_pc) rca_pecom32_destroy(rmon_pc);
    if (rmon_ds) rca_destroyer_destroy(rmon_ds);
    rmon_s2 = NULL;
    rmon_pc = NULL;
    rmon_ds = NULL;
}

static void rmon_machine(const char *what) {
    static const unsigned char cart_a[] = { 0x11, 0x22, 0x33, 0x44 };
    rmon_end();
    if (!strncmp(what, "@studio2", 8)) {
        gemu_monitor_set_machine("studio2");
        rmon_cfg = rca_config(RCA_MACHINE_STUDIO2, RCA_VGA_CDP1861);
        rmon_cfg.tv_mode = strcmp(what, "@studio2pal") ? RCA_TV_NTSC : RCA_TV_PAL;
        rca_write("CART.BIN", cart_a, sizeof cart_a, 0x400);      /* raw, one bank */
        {
            static unsigned char st2[0x100 + 3 * 0x100];
            memset(st2, 0, sizeof st2);
            memcpy(st2, "RCA2", 4);
            st2[4] = 4;                                            /* blocks: header + 3 */
            st2[64] = 0x04; st2[65] = 0x0C; st2[66] = 0x02;        /* the last: a bad target */
            for (unsigned i = 0x100; i < sizeof st2; i++) st2[i] = (unsigned char)(i >> 8 ^ i);
            rca_write("CART2.BIN", st2, sizeof st2, sizeof st2);
        }
        QUIET(rmon_s2 = rca_studio2_create(&rmon_cfg));
        CHECK(rmon_s2);
    } else if (!strncmp(what, "@pecom", 6)) {
        gemu_monitor_set_machine(strcmp(what, "@pecom64") ? "pecom32" : "pecom64");
        rmon_cfg = rca_config(RCA_MACHINE_PECOM32, RCA_VGA_CDP1869);
        if (!strcmp(what, "@pecom64")) rca_cfg_rom(&rmon_cfg, "PECOM2.ROM", 0x4000);
        QUIET(rmon_pc = rca_pecom32_create(&rmon_cfg));
        CHECK(rmon_pc);
    } else {
        gemu_monitor_set_machine("destroyer");
        rmon_cfg = rca_config(RCA_MACHINE_DESTROYER, RCA_VGA_CDP1869);
        QUIET(rmon_ds = rca_destroyer_create(&rmon_cfg));
        CHECK(rmon_ds);
    }
    mon_begin(rmon_monitor());
}

static void rmon_frame(void) {
    if (rmon_s2) studio2_frame(rmon_s2);
    if (rmon_pc) pecom_frame(rmon_pc);
    if (rmon_ds) destroyer_frame(rmon_ds);
}

static void rmon_sessions(void) {
    char o[80];
    for (int i = 0; rmon_script[i]; i++) {
        const char *l = rmon_script[i];
        if (!strncmp(l, "@studio2", 8) || !strncmp(l, "@pecom", 6) || !strcmp(l, "@destroyer")) {
            snprintf(o, sizeof o, "=== %s\n", l + 1);
            mon_note(o);
            rmon_machine(l);
        } else if (!strncmp(l, "@frames ", 8)) {
            for (int n = atoi(l + 8); n > 0; n--) {
                rmon_poll();
                if (!gemu_monitor_is_paused(rmon_monitor())) rmon_frame();
            }
            rmon_poll();
        } else if (!strncmp(l, "@rm ", 4)) {
            CHECK(remove(l + 4) == 0);
        } else if (!strncmp(l, "@crc ", 5)) {
            long len;
            uint32_t crc = rmon_crc(l + 5, &len);
            snprintf(o, sizeof o, "=== %s: %ld bytes, CRC %08lX\n", l + 5, len, (unsigned long)crc);
            mon_note(o);
        } else {
            snprintf(o, sizeof o, "(gemu) %s\n", l);
            mon_note(o);
            CHECK(gemu_monitor_enqueue_command(rmon_monitor(), l));
            rmon_poll();
        }
        mon_flush();
    }
    rmon_end();
    remove("CART.BIN");
    remove("CART2.BIN");
}

static void rca_script(void) {
    rca_pix = malloc((size_t)CDP1869_VISIBLE_W * CDP1869_VISIBLE_H);
    CHECK(rca_pix);
    rca_write_standins();
    studio2_runs();
    pecom_runs();
    destroyer_runs();
    rmon_sessions();
    remove("S2.ROM");
    remove("PECOM.ROM");
    remove("PECOM2.ROM");
    remove("DESTROY.ROM");
    free(rca_pix);
}
