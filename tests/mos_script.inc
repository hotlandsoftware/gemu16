/* The runs of tests/mos_core.c, for this port and for GEMU itself (which
 * gives tests/mos_golden.inc): the 6502 on random instructions, the Apple I
 * on its built-in monitor and on GEMU's stand-in ROM with keys typed, and
 * monitor sessions.  What each reports is a line (line()) or the monitor's
 * output (mon_note()/mon_flush()).
 *
 * Before it come machine_apple1.c and, from the side including it:
 *   CHECK(expr), line(text)
 *   CYCLES(cpu), INSNS(cpu)   the CPU's counts, 64-bit
 *   A1_DISPLAY                a display type for MosConfig
 *   big_mem()                 64 KB, zeroed, for the CPU runs
 *   mon_note(text), mon_flush(), mon_begin(monitor)   as in
 *                             vip_monitor_script.inc
 *   QUIET(expr)               expr, with what it prints left out
 * With REAL_ROMS the Apple I also runs the Woz monitor (WOZ.ROM, its two
 * PROMs' nibbles, not in this repository: a check by hand). */

static uint32_t mrnd_state;
static uint32_t mrnd(void) {
    mrnd_state ^= mrnd_state << 13;
    mrnd_state ^= mrnd_state >> 17;
    mrnd_state ^= mrnd_state << 5;
    return mrnd_state;
}

static uint32_t mhash_byte(uint32_t h, uint8_t b) {
    return (h ^ b) * (uint32_t)16777619UL;
}

static void mos_write(const char *name, const unsigned char *data, unsigned len) {
    FILE *f = fopen(name, "wb");
    CHECK(f && fwrite(data, 1, len, f) == len);
    fclose(f);
}

/* ── The 6502 on random instructions ─────────────────────────────────────────
 * Every opcode but the KILs, four times on each of four variants (a 6502,
 * a 2A03, a 6507, a 6502 polling interrupts each cycle with its dummy
 * reads), from random registers and operands, IRQ and NMI now and then:
 * every bus access in order, and the registers and counts after. */

static uint8_t *fz_mem;
static uint32_t fz_trace;

static uint8_t fz_read(uint16_t a, void *ud) {
    (void)ud;
    fz_trace = mhash_byte(mhash_byte(mhash_byte(fz_trace, 'r'), (uint8_t)a), (uint8_t)(a >> 8));
    return fz_mem[a];
}
static void fz_write(uint16_t a, uint8_t v, void *ud) {
    (void)ud;
    fz_trace = mhash_byte(mhash_byte(mhash_byte(mhash_byte(fz_trace, 'w'), (uint8_t)a),
                                     (uint8_t)(a >> 8)), v);
    fz_mem[a] = v;
}

static bool fz_kil(unsigned op) {
    return (op & 0x0F) == 0x02 && op != 0x82 && op != 0xA2 && op != 0xC2 && op != 0xE2;
}

static void cpu_fuzz(void) {
    static Mos6502 cpu;
    char o[160];
    fz_mem = big_mem();
    mrnd_state = 0x6502ABCDUL;
    for (unsigned p = 0; p < 256; p++)
        for (unsigned i = 0; i < 256; i++) fz_mem[p << 8 | i] = (uint8_t)mrnd();
    for (int v = 0; v < 4; v++) {
        mos6502_init(&cpu);
        cpu.mem_read = fz_read;
        cpu.mem_write = fz_write;
        cpu.decimal_disable = v == 1;
        cpu.addr_mask = v == 2 ? 0x1FFFu : 0xFFFFu;
        cpu.no_int_pins = v == 2;
        cpu.cycle_polling = cpu.dummy_cycles = v == 3;
        fz_trace = 2166136261UL;
        for (unsigned n = 0; n < 1024; n++) {
            unsigned op = n & 0xFF;
            uint32_t r = mrnd();
            if (fz_kil(op)) continue;
            cpu.A = (uint8_t)r; cpu.X = (uint8_t)(r >> 8); cpu.Y = (uint8_t)(r >> 16);
            cpu.SP = (uint8_t)(r >> 24);
            r = mrnd();
            cpu.P = (uint8_t)(r | MOS6502_P_U);
            cpu.PC = (uint16_t)(r >> 8);
            cpu.irq = (r >> 24 & 7) == 0;
            cpu.nmi = (r >> 24 & 15) == 1;
            uint16_t pc = (uint16_t)(cpu.PC & cpu.addr_mask);
            fz_mem[pc] = (uint8_t)op;
            for (int k = 0; k < (int)(r >> 28 & 3) + 1; k++) mos6502_step(&cpu);
            fz_trace = mhash_byte(mhash_byte(mhash_byte(mhash_byte(fz_trace, cpu.A), cpu.X),
                                             cpu.Y), cpu.SP);
            fz_trace = mhash_byte(mhash_byte(mhash_byte(fz_trace, cpu.P), (uint8_t)cpu.PC),
                                  (uint8_t)(cpu.PC >> 8));
            if ((n & 127) == 127) {
                snprintf(o, sizeof o, "cpu v%d %4u trace %08lX A%02X X%02X Y%02X SP%02X P%02X PC%04X "
                         "cyc %lu insn %lu irq%d nmi%d", v, n + 1, (unsigned long)fz_trace,
                         cpu.A, cpu.X, cpu.Y, cpu.SP, cpu.P, cpu.PC,
                         (unsigned long)CYCLES(&cpu), (unsigned long)INSNS(&cpu),
                         cpu.irq, cpu.nmi);
                line(o);
            }
        }
    }
    /* BCD: every pair of digits, both carries, ADC and SBC */
    {
        static const uint8_t prog[] = { 0x69, 0, 0xE9, 0 };
        uint32_t h = 2166136261UL;
        mos6502_init(&cpu);
        cpu.mem_read = fz_read;
        cpu.mem_write = fz_write;
        for (unsigned a = 0; a < 256; a++)
            for (unsigned b = 0; b < 256; b += 3)
                for (unsigned c = 0; c < 2; c++) {
                    memcpy(fz_mem + 0x200, prog, sizeof prog);
                    fz_mem[0x201] = fz_mem[0x203] = (uint8_t)b;
                    cpu.PC = 0x200;
                    cpu.A = (uint8_t)a;
                    cpu.P = (uint8_t)(MOS6502_P_U | MOS6502_P_D | c);
                    mos6502_step(&cpu);
                    h = mhash_byte(mhash_byte(h, cpu.A), cpu.P);
                    cpu.P = (uint8_t)((cpu.P & ~MOS6502_P_C) | c);
                    mos6502_step(&cpu);
                    h = mhash_byte(mhash_byte(h, cpu.A), cpu.P);
                }
        snprintf(o, sizeof o, "cpu bcd %08lX cyc %lu", (unsigned long)h, (unsigned long)CYCLES(&cpu));
        line(o);
    }
}

/* ── The Apple I ─────────────────────────────────────────────────────────── */

#include "mos_standin.inc"

static uint8_t *a1_pix;          /* A1_FB_W x A1_FB_H */

static MosConfig a1_config(void) {
    MosConfig c;
    memset(&c, 0, sizeof c);
    c.machine = MOS_MACHINE_APPLE1;
    c.cpu = MOS_CPU_6502;
    c.display_type = A1_DISPLAY;
    c.char_gen = MOS_CG_AUTO;
    c.mem_size = 8u * 1024u;
    c.a1ci = true;
    return c;
}

static void a1_rom(MosConfig *c, const char *path, uint32_t addr, const char *region) {
    c->roms[c->n_roms].path = path;
    c->roms[c->n_roms].addr = addr;
    c->roms[c->n_roms].region = region;
    c->n_roms++;
}

/* GEMU's run loop, but for the display: a frame. */
static void a1_frame(Apple1State *s) {
    if (s->native_monitor) {
        apple1_monitor_poll(s);
    } else {
        apple1_poll_keyboard(s);
        GemuMachine *m = s->core->machine;
        gemu_machine_run_until(m, gemu_machine_time(m) + gemu_clocks(APPLE1_HZ, APPLE1_CPF));
        gemu_screen_frame_begin(s->core->screen);
    }
}

static void a1_type(Apple1State *s, const char *text) {
    for (; *text; text++) apple1_display_kpush(s->display, (uint8_t)*text);
}

static void a1_report(Apple1State *s, const char *what, int frame) {
    char o[200];
    uint32_t h = 2166136261UL;
    const Mos6502 *c = s->cpu;
    apple1_display_render_px(s->display, a1_pix, (frame & 1) != 0);
    for (unsigned i = 0; i < (unsigned)A1_FB_W * A1_FB_H; i++) h = mhash_byte(h, a1_pix[i]);
    for (unsigned a = 0; a < 0x1000; a++) h = mhash_byte(h, s->mem[a]);
    snprintf(o, sizeof o, "%-6s %4d %08lX at %2d,%2d %s key %02X PIA %02X %02X %02X %02X "
             "A%02X X%02X Y%02X SP%02X P%02X PC%04X cyc %lu insn %lu",
             what, frame, (unsigned long)h, s->display->row, s->display->col,
             s->native_monitor ? "mon" : "cpu", s->key_data,
             s->pia->cra, s->pia->ddrb, s->pia->crb, s->pia->orb,
             c->A, c->X, c->Y, c->SP, c->P, c->PC,
             (unsigned long)CYCLES(c), (unsigned long)INSNS(c));
    line(o);
}

/* Keys a few at a time, some while one is still waiting. */
static void a1_session(Apple1State *s, const char *what, const char *const *keys, int frames) {
    int k = 0;
    for (int f = 1; f <= frames; f++) {
        if (keys[k] && f % 7 == 0) a1_type(s, keys[k++]);
        a1_frame(s);
        if (f % 10 == 0 || f <= 3) a1_report(s, what, f);
    }
}

static void apple1_runs(void) {
    /* The built-in monitor: an echo program typed in, run, and fed */
    static const char *const romless[] = {
        "0:AD 11 D0 10 FB AD 10 ", "D0 20 EF FF 4C 00 00\r", "0.F\r", "0:\r", "FFF8.7\r", "R\r",
        "HELLO", ", WORLD\r", "abc", "\x7F" "def\r", NULL };
    MosConfig c = a1_config();
    Apple1State *s;
    QUIET(s = apple1_create(&c));
    CHECK(s && s->native_monitor);
    a1_session(s, "romls", romless, 120);
    apple1_reset_machine(s);
    a1_report(s, "reset", 0);
    a1_type(s, "0R\r");
    a1_frame(s);
    a1_frame(s);
    a1_report(s, "rerun", 2);
    apple1_destroy(s);

    /* GEMU's stand-in at $FF00: the PIA set up as the Woz monitor does, a
     * banner, keys echoed and a counter */
    static const char *const stand[] = {
        "A", "BC", "\r", "hello", "\r", "12345678901234567890123456789012345678901", NULL };
    mos_write("A1STAND.ROM", mos_standin_apple1, sizeof mos_standin_apple1);
    c = a1_config();
    a1_rom(&c, "A1STAND.ROM", 0xFF00, NULL);
    QUIET(s = apple1_create(&c));
    CHECK(s && !s->native_monitor);
    a1_session(s, "stand", stand, 300);
    apple1_reset_machine(s);
    a1_report(s, "reset", 0);
    for (int f = 1; f <= 30; f++) a1_frame(s);
    a1_report(s, "stand", 330);
    apple1_destroy(s);

    /* Other configurations: 4K and 48K, a 2A03, a tape at $0280 and at an
     * address, -start */
    {
        static const unsigned char tape[] = { 0xA9, 0xD8, 0x20, 0xEF, 0xFF, 0x4C, 0x80, 0x02 };
        mos_write("T.BIN", tape, sizeof tape);
        c = a1_config();
        c.mem_size = 4u * 1024u;
        c.cpu = MOS_CPU_2A03;
        c.tape_path = "T.BIN";
        c.tape_addr = 0x0280;
        QUIET(s = apple1_create(&c));
        CHECK(s);
        static const char *const run280[] = { "280R\r", NULL };
        a1_session(s, "tape", run280, 20);
        apple1_destroy(s);
        c = a1_config();
        c.mem_size = 48u * 1024u;
        c.tape_path = "T.BIN";
        c.tape_addr = 0x8000;
        c.tape_addr_explicit = true;
        c.has_start_addr = true;
        c.start_addr = 0x8000;
        a1_rom(&c, "A1STAND.ROM", 0xFF00, NULL);
        QUIET(s = apple1_create(&c));
        CHECK(s);
        static const char *const none[] = { NULL };
        a1_session(s, "start", none, 12);
        apple1_destroy(s);
        c = a1_config();
        c.mem_size = 4u * 1024u;
        c.tape_path = "T.BIN";
        c.tape_addr = 0x0FFC;
        c.tape_addr_explicit = true;
        QUIET(s = apple1_create(&c));
        line(s ? "tape at 0FFC: loaded" : "tape at 0FFC: refused");
        apple1_destroy(s);
        c = a1_config();
        c.mem_size = 56u * 1024u;
        QUIET(s = apple1_create(&c));
        line(s ? "56K: made" : "56K: refused");
        apple1_destroy(s);
        c = a1_config();
        c.a1ci = false;
        c.tape_path = "T.BIN";
        QUIET(s = apple1_create(&c));
        line(s ? "tape without a1ci: made" : "tape without a1ci: refused");
        apple1_destroy(s);
    }
#ifdef REAL_ROMS
    {
        static const char *const woz[] = {
            "FF00.FF1F\r", "0:A9 0 AA 20 EF FF E8 8A 4C 2 0\r", "0.A\r", "0R\r", NULL };
        c = a1_config();
        a1_rom(&c, "WOZ.ROM", 0xFF00, NULL);
        QUIET(s = apple1_create(&c));
        CHECK(s && s->have_monitor_rom);
        a1_session(s, "woz", woz, 120);
        apple1_destroy(s);
    }
#endif
}

/* ── Monitor sessions ────────────────────────────────────────────────────────
 * "@romless", "@stand" start a machine; "@frames N" runs it for N frames
 * (while not paused); "@type TEXT" types; "@crc FILE" reports a file's
 * CRC-32 and removes it, "@rm FILE" removes one. */

static const char *const amon_script[] = {
    "@romless",
    "info qtree", "info roms", "info board", "info pia", "info cpu", "info media", "info block",
    "info mtree",
    "@type 300:A9 C1 20 EF FF 4C 0 3\r", "@frames 2", "x /8xb 300", "x d010 4", "x 1ff0 16",
    "x e000 4", "poke 2000 1", "poke 400 5a", "x 400 1", "poke d012 1",
    "sendkey", "sendkey 3-0-0-r-enter", "@frames 3", "info cpu", "info board",
    "sendkey foo", "sendkey cls", "sendkey 0x41-dash-space-tab-bs", "@frames 2", "info board",
    "stop", "info status", "step", "info cpu", "step 3", "info cpu", "cont",
    "break 305", "@frames 2", "info status", "info cpu", "delete", "cont", "@frames 1",
    "screendump S.PPM", "@crc S.PPM",
    "memsave 300 8 M.BIN", "@crc M.BIN",
    "change tape NOFILE.BIN", "change tape T.BIN", "info block", "x 280 8",
    "change tape 0x1000:T.BIN", "x 1000 8", "change tape 0x1ffc:T.BIN", "info block",
    "eject tape", "info block",
    "savevm S.ST", "@frames 4", "poke 400 aa", "loadvm S.ST", "x 400 1", "info board",
    "@rm S.ST",
    "sendkey reset", "info board", "system_reset", "info cpu",
    "@stand",
    "info qtree", "info roms", "info board", "info mtree",
    "@frames 5", "stop", "info cpu", "info pia", "x d010 4", "x ff00 16", "poke ff00 0", "x ff00 1",
    "sendkey h-i", "cont", "@frames 5", "info board", "info pia",
    "watch d012", "@frames 3", "info status", "info cpu", "delete", "cont",
    "savevm S.ST", "@frames 4", "stop", "poke 20 aa", "loadvm S.ST", "x 20 2", "info cpu",
    "@rm S.ST", "cont", "@frames 2",
    "system_reset", "info cpu", "info pia",
    NULL
};

static uint32_t amon_crc(const char *path, long *len) {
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

static MosConfig amon_cfg;
static Apple1State *amon_s;

/* The machine's loop, but for the display: the monitor's commands between frames. */
static void amon_poll(void) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(amon_s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_RESET) {
            apple1_reset_machine(amon_s);
        } else if (cmd == GEMU_MON_STEP) {
            uint32_t n = gemu_monitor_step_count(amon_s->monitor);
            for (uint32_t i = 0; i < n; i++) apple1_insn(amon_s);
        }
    }
}

static void amon_machine(const char *what) {
    if (amon_s) apple1_destroy(amon_s);
    gemu_monitor_set_machine("apple1");
    amon_cfg = a1_config();
    if (!strcmp(what, "@stand")) a1_rom(&amon_cfg, "A1STAND.ROM", 0xFF00, NULL);
    QUIET(amon_s = apple1_create(&amon_cfg));
    CHECK(amon_s);
    mon_begin(amon_s->monitor);
}

static void amon_sessions(void) {
    char o[80];
    static const unsigned char tape[] = { 0xA9, 0xD8, 0x20, 0xEF, 0xFF, 0x4C, 0x80, 0x02 };
    mos_write("T.BIN", tape, sizeof tape);
    for (int i = 0; amon_script[i]; i++) {
        const char *l = amon_script[i];
        if (!strcmp(l, "@romless") || !strcmp(l, "@stand")) {
            snprintf(o, sizeof o, "=== %s\n", l + 1);
            mon_note(o);
            amon_machine(l);
        } else if (!strncmp(l, "@frames ", 8)) {
            for (int n = atoi(l + 8); n > 0; n--) {
                amon_poll();
                if (!gemu_monitor_is_paused(amon_s->monitor)) a1_frame(amon_s);
            }
            amon_poll();
        } else if (!strncmp(l, "@type ", 6)) {
            a1_type(amon_s, l + 6);
        } else if (!strncmp(l, "@rm ", 4)) {
            CHECK(remove(l + 4) == 0);
        } else if (!strncmp(l, "@crc ", 5)) {
            long len;
            uint32_t crc = amon_crc(l + 5, &len);
            snprintf(o, sizeof o, "=== %s: %ld bytes, CRC %08lX\n", l + 5, len, (unsigned long)crc);
            mon_note(o);
        } else {
            snprintf(o, sizeof o, "(gemu) %s\n", l);
            mon_note(o);
            CHECK(gemu_monitor_enqueue_command(amon_s->monitor, l));
            amon_poll();
        }
        mon_flush();
    }
    apple1_destroy(amon_s);
    amon_s = NULL;
}

static void mos_script(void) {
    a1_pix = malloc((size_t)A1_FB_W * A1_FB_H);
    CHECK(a1_pix);
    cpu_fuzz();
    apple1_runs();
    amon_sessions();
    remove("A1STAND.ROM");
    remove("T.BIN");
    free(a1_pix);
}
