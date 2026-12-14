/* The runs of tests/vip_core.c, for this port and for GEMU itself (which
 * gives tests/vip_golden.inc): programs, keys and what is reported.  Before
 * it come the machine's .c, pixels() and line(). */

static uint32_t rnd_state;
static uint32_t rnd(void) {
    rnd_state ^= rnd_state << 13;
    rnd_state ^= rnd_state >> 17;
    rnd_state ^= rnd_state << 5;
    return rnd_state;
}

static uint32_t hash_add(uint32_t h, uint8_t b) { return (h ^ b) * (uint32_t)16777619; }

/* GEMU's stand-in program (tests/data/rca/standin.py): the interrupt routine
 * counts frames at 0600, the main loop draws, reads the keypad to 0601 and
 * toggles Q. */
static const unsigned char standin[171] = {
    0xF8, 0x00, 0xB1, 0xF8, 0x42, 0xA1, 0xF8, 0x07, 0xB2, 0xF8, 0xFF, 0xA2, 0xF8, 0x00, 0xB3, 0xF8,
    0x80, 0xA3, 0xD3, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x72, 0x70, 0x22, 0x78, 0x22, 0x52, 0xF8, 0x01, 0xB0, 0xF8, 0x00, 0xA0, 0xF8, 0x06, 0xB7, 0xF8,
    0x00, 0xA7, 0x07, 0xFC, 0x01, 0x57, 0x30, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xE2, 0xF8, 0x01, 0xB4, 0xF8, 0x00, 0xA4, 0x85, 0x54, 0x14, 0x15, 0x94, 0xFB, 0x05, 0x3A, 0x96,
    0xF8, 0x01, 0xB4, 0xF8, 0x00, 0xA4, 0xF8, 0x06, 0xB8, 0xF8, 0x01, 0xA8, 0xE8, 0x69, 0xE2, 0x85,
    0x3A, 0x87, 0x31, 0xA7, 0x7B, 0x30, 0x87, 0x7A, 0xC0, 0x00, 0x87,
};

/* Every flag input: R4 = 0400, where a byte goes for each change of EF3 (the
 * count of passes since, the tape's rate) and each key EF4 announces (IN 3);
 * passes with EF1 or EF2 low are counted in R6 and R7. */
static const unsigned char inputs[] = {
    0xF8, 0x04, 0xB4, 0xF8, 0x00, 0xA4, 0xE4,           /* 00 */
    0x15, 0x3C, 0x0B, 0x16,                             /* 07 loop: INC 5; BN1; INC 6 */
    0x3D, 0x0E, 0x17,                                   /* 0B BN2; INC 7 */
    0x3F, 0x12, 0x6B, 0x14,                             /* 0E BN4; INP 3; INC 4 */
    0x31, 0x1D,                                         /* 12 BQ (EF3 was high) */
    0x36, 0x07,                                         /* 14 still low */
    0x7B, 0x85, 0x54, 0x14, 0xF8, 0x00, 0xA5,           /* 16 now high: the count */
    0x3E, 0x07,                                         /* 1D still high */
    0x7A, 0x85, 0x54, 0x14, 0xF8, 0x00, 0xA5,           /* 1F now low */
    0x30, 0x07,
};

/* A monitor at 8000h (vip_monitor_rom()): the reset, OUT 4, the keypad on
 * OUT 2 and EF3.  It starts as RCA's does, then copies 0000h to 0500h and has
 * 0501h say whether key 7 is held and 0502h whether EF4 is low. */
static const unsigned char monitor_rom[] = {
    0xF8, 0x80, 0xB2, 0xF8, 0x08, 0xA2, 0xE2, 0xD2,     /* on at 8008 with R2 */
    0x64, 0x00,                                         /* OUT 4: the RAM at 0000h */
    0xF8, 0x00, 0xB4, 0xA4, 0xF8, 0x05, 0xB6, 0xF8, 0x00, 0xA6,
    0x04, 0x56, 0x16,                                   /* 0500 = (0000) */
    0x62, 0x07,                                         /* OUT 2: key 7 */
    0xF8, 0x00, 0x3E, 0x1F, 0xF8, 0x01, 0x56, 0x16,     /* 19: 0501 = EF3 low */
    0xF8, 0x00, 0x3F, 0x27, 0xF8, 0x01, 0x56, 0x26,     /* 21: 0502 = EF4 low */
    0x30, 0x19,
};

static void write_monitor(void) {
    FILE *f = fopen("VIPMON.ROM", "wb");
    CHECK(f && fwrite(monitor_rom, 1, sizeof monitor_rom, f) == sizeof monitor_rom);
    fclose(f);
}

static void ignore_panic(Cdp1802 *c, const char *why, void *ud) { (void)c; (void)why; (void)ud; }

static void write_tape(void) {
    FILE *f = fopen("VIP.TAP", "wb");
    CHECK(f);
    for (int i = 0; i < 100; i++) fputc((int)(rnd() & 0xFF), f);
    fclose(f);
}

static RcaConfig vip_config(RcaVgaType vga, RcaKeyboardType kb) {
    RcaConfig c;
    memset(&c, 0, sizeof c);
    c.machine = RCA_MACHINE_COSMAC_VIP;
    c.cpu = RCA_CPU_CDP1802;
    c.vga = vga;
    c.keyboard = kb;
    return c;
}

static void report(RcaVipState *s, const char *what, int run, int frames) {
    char o[200];
    const Cdp1802 *c = s->cpu;
    uint32_t h = 2166136261UL, hp = h, hr = h, n;
    uint8_t mask;
    for (uint32_t a = 0; a < 0x10000; a++) h = hash_add(h, s->mem[a]);
    const uint8_t *px = pixels(s, &n, &mask);
    for (uint32_t i = 0; i < n; i++) hp = hash_add(hp, (uint8_t)(px[i] & mask));
    for (int r = 0; r < 16; r++) hr = hash_add(hash_add(hr, (uint8_t)c->R[r]), (uint8_t)(c->R[r] >> 8));
    snprintf(o, sizeof o, "%s%d %d %08lX %08lX %08lX D%02X%d P%X X%X T%02X I%d Q%d EF%d%d%d%d %d %lu %lu",
             what, run, frames, (unsigned long)h, (unsigned long)hp, (unsigned long)hr,
             c->D, c->DF, c->P, c->X, c->T, c->IE, c->Q, c->EF[0], c->EF[1], c->EF[2], c->EF[3],
             s->ascii_key, (unsigned long)c->cycle_count, (unsigned long)c->insn_count);
    line(o);
}

static void script(void) {
    /* the stand-in, 5 held for a while, then B */
    static const int at[] = { 1, 2, 10, 44, 60, 100, 300 };
    RcaConfig c = vip_config(RCA_VGA_CDP1861, RCA_KEYBOARD_KEYPAD);
    RcaVipState *s = rca_vip_create(&c);
    CHECK(s);
    memcpy(s->mem, standin, sizeof standin);
    int done = 0;
    for (int i = 0; i < (int)(sizeof at / sizeof at[0]); i++) {
        for (; done < at[i]; done++) {
            s->keys[5] = done >= 40 && done < 50;
            s->keys[0xB] = done >= 45 && done < 80;
            vip_frame(s);
        }
        report(s, "standin", 0, done);
    }
    rca_vip_destroy(s);

    /* the flag inputs: a tape played to its end, keys typed */
    rnd_state = 1802;
    write_tape();
    c = vip_config(RCA_VGA_CDP1861, RCA_KEYBOARD_BOTH);
    c.tape_path = "VIP.TAP";
    c.tape_addr = 0x0345;
    s = rca_vip_create(&c);
    CHECK(s);
    memcpy(s->mem, inputs, sizeof inputs);
    for (done = 1; done <= 150; done++) {
        s->keys[3] = done == 20;
        s->ef2_down = done % 8 == 3;
        if (done % 10 == 5) s->ascii_key = 0x20 + done % 64;
        vip_frame(s);
        if (done % 25 == 0) report(s, "inputs", 0, done);
    }
    rca_vip_destroy(s);

    /* a monitor ROM: the real wiring.  Some runs go on
     * from it into noise, or have the stand-in at 0000h. */
    write_monitor();
    for (int run = 0; run < 24; run++) {
        bool vis = run % 4 == 3;
        rnd_state = (uint32_t)(run + 1) * 0x7F4A7C15UL;
        write_tape();
        c = vip_config(vis ? RCA_VGA_CDP1869 : RCA_VGA_CDP1861, RCA_KEYBOARD_BOTH);
        if (run % 2) c.tape_path = "VIP.TAP";
        c.roms[0].path = "VIPMON.ROM";
        c.roms[0].addr = 0x8000;
        c.n_roms = 1;
        s = rca_vip_create(&c);
        CHECK(s && s->real_wiring && s->boot);
        s->cpu->panic = ignore_panic;
        if (run % 3) {
            for (uint32_t a = 0; a < 0x10000; a++) {
                uint32_t r = rnd();
                static const unsigned char often[] = {
                    0x69, 0x61, 0x62, 0x62, 0x62, 0x64, 0x6B, 0x35, 0x36, 0x36, 0x36, 0x37, 0x3D,
                    0x3E, 0x3E, 0x3E, 0x3F, 0x70 };
                if (a < 0x8000 || a >= 0x8017)
                    s->mem[a] = (uint8_t)(r >> 8 & 7 ? r : often[(r >> 16) % sizeof often]);
            }
            if (run % 3 == 2) memcpy(s->mem, standin, sizeof standin);
        }
        for (done = 1; done <= 12; done++) {
            for (int k = 0; k < 16; k++) s->keys[k] = rnd() % 3 == 0;
            s->ef2_down = rnd() % 4 == 0;
            if (rnd() % 2) s->ascii_key = (int)(rnd() % 96 + 32);
            vip_frame(s);
            if (done % 4 == 0 || done < 3) report(s, "monitor", run, done);
        }
        rca_vip_destroy(s);
    }
    remove("VIPMON.ROM");

    /* programs that are noise, with more of the instructions that matter;
     * every other one behind the stand-in's interrupt routine */
    for (int run = 0; run < VIP_RUNS; run++) {
        static const unsigned char often[] = {
            0x69, 0x69, 0x69, 0x61, 0x6B, 0x00, 0x70, 0x71, 0x78, 0x79, 0x7A, 0x7B, 0x34, 0x35,
            0x36, 0x37, 0x3C, 0x3D, 0x3E, 0x3F, 0x63, 0x64, 0x65, 0x66, 0x67, 0xC0, 0xC7, 0xCC };
        bool vis = run % 3 == 2, tape = run % 4 == 1;
        rnd_state = (uint32_t)(run + 1) * 0x9E3779B9UL;
        if (tape) write_tape();
        c = vip_config(vis ? RCA_VGA_CDP1869 : RCA_VGA_CDP1861,
                       run % 5 == 4 ? RCA_KEYBOARD_KEYPAD : RCA_KEYBOARD_BOTH);
        if (tape) c.tape_path = "VIP.TAP";
        s = rca_vip_create(&c);
        CHECK(s);
        s->cpu->panic = ignore_panic;
        for (uint32_t a = 0; a < 0x10000; a++) {
            uint32_t r = rnd();
            s->mem[a] = (uint8_t)(r >> 8 & 15 ? r : often[(r >> 16) % sizeof often]);
        }
        if (run % 2) memcpy(s->mem, standin, 0x58);
        for (done = 1; done <= 6; done++) {
            for (int k = 0; k < 16; k++) s->keys[k] = rnd() % 8 == 0;
            s->ef2_down = rnd() % 2;
            if (rnd() % 2 && c.keyboard == RCA_KEYBOARD_BOTH) s->ascii_key = (int)(rnd() % 96 + 32);
            vip_frame(s);
            if (done % 3 == 0) report(s, "noise", run, done);
        }
        rca_vip_destroy(s);
    }
    remove("VIP.TAP");

    /* the VP-590's registers and memories */
    rnd_state = 1869;
    c = vip_config(RCA_VGA_CDP1869, RCA_KEYBOARD_KEYPAD);
    s = rca_vip_create(&c);
    CHECK(s);
    memcpy(s->mem, inputs, sizeof inputs);
    for (done = 1; done <= 24; done++) {
        Cdp1802 *cpu = s->cpu;
        uint32_t h = 2166136261UL;
        vip_frame(s);                       /* (ends in the blanking: memory is open) */
        for (int i = 0; i < 1500; i++) {
            uint16_t a = (uint16_t)(0xF400 + rnd() % 0xC00);
            if (i % 500 == 0) {
                cpu->memory_addr = (uint16_t)rnd();
                cpu->io_out((uint8_t)(3 + rnd() % 5), (uint8_t)(rnd() % (done % 4 ? 256 : 16)), cpu->io_ud);
                cpu->q_out((uint8_t)(rnd() & 1), cpu->io_ud);
            }
            cpu->mem_write(a, (uint8_t)rnd(), cpu->io_ud);
            h = hash_add(h, cpu->mem_read((uint16_t)(0xF400 + rnd() % 0xC00), cpu->io_ud));
        }
        s->mem[0x7000] = (uint8_t)h;
        report(s, "vis", 0, done);
    }
    rca_vip_destroy(s);
}
