/* The runs of tests/mosgen_core.c, for this port and for GEMU itself (which
 * gives tests/mosgen_golden.inc): the generic 6502 (-M mos) on GEMU's
 * stand-in (mosgen_standin.inc) - the timer's interrupts, what goes out of
 * the serial and debug ports, what comes in, memory smaller than 64K and
 * repeating, the CPU's variants, a start address - and a monitor session.
 * What each reports is a line (line()) or the monitor's output
 * (mon_note()/mon_flush()).
 *
 * Before it come machine_mos.c and, from the side including it:
 *   CHECK(expr), line(text)
 *   CYCLES(cpu), INSNS(cpu)   the CPU's counts, 64-bit
 *   g_feed(text)              what's typed at the terminal, from now on
 *   mon_note(text), mon_flush(), mon_begin(monitor)   as in mos_script.inc
 *   QUIET(expr)               expr, with what it prints left out
 * and machine_mos.c's terminal output goes to g_out_put().
 */
#include "mosgen_standin.inc"

static uint32_t ghash(uint32_t h, uint8_t b) {
    return (h ^ b) * 16777619UL;
}

static void g_write(const char *name, const unsigned char *data, unsigned len) {
    FILE *f = fopen(name, "wb");
    CHECK(f && fwrite(data, 1, len, f) == len);
    fclose(f);
}

/* What the machine wrote to the terminal, since it was last reported */
static char g_out[2048];
static unsigned g_out_n;
static void g_out_put(uint8_t c) {
    if (g_out_n + 4 < sizeof g_out) {
        if (c >= 0x20 && c < 0x7F) g_out[g_out_n++] = (char)c;
        else g_out_n += (unsigned)sprintf(g_out + g_out_n, "<%02X>", c);
        g_out[g_out_n] = 0;
    }
}

static MosConfig g_config(uint32_t mem_size, MosCpuType cpu) {
    MosConfig c;
    memset(&c, 0, sizeof c);
    c.machine = MOS_MACHINE_GENERIC;
    c.cpu = cpu;
    c.mem_size = mem_size;
    c.roms[0].path = "GEN.ROM";
    c.roms[0].addr = 0xF000;
    c.n_roms = 1;
    return c;
}

/* One host frame, as mos_generic_run's: the monitor served, the serial
 * port polled, the machine run for 1/60 s. */
static void g_frame(MosGenericState *s) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_RESET) mos_generic_reset(s, s->cfg);
        else if (cmd == GEMU_MON_STEP) {
            for (uint32_t n = gemu_monitor_step_count(s->monitor); n; n--)
                generic_insn(s);
        }
    }
    if (!gemu_monitor_is_paused(s->monitor)) {
        GemuMachine *m = s->core->machine;
        generic_poll_serial(s);
        gemu_machine_run_until(m, gemu_machine_time(m) + GEMU_SEC(1) / GENERIC_FRAME_HZ);
    }
}

static void g_report(MosGenericState *s, const char *what, int frame) {
    char o[200];
    const Mos6502 *c = s->cpu;
    uint32_t h = 2166136261UL;
    for (uint32_t a = 0; a < s->mem_size; a++) h = ghash(h, s->mem[(unsigned)a]);
    snprintf(o, sizeof o,
             "%-6s %3d cyc %lu insn %lu A%02X X%02X Y%02X SP%02X P%02X PC%04X%s mem %08lX "
             "t %04X/%02X%s@%lu ser %02X %u/%u/%u",
             what, frame, (unsigned long)CYCLES(c), (unsigned long)INSNS(c), c->A, c->X, c->Y,
             c->SP, c->P, c->PC, c->irq ? " irq" : "", (unsigned long)h, s->timer_reload,
             s->timer_ctrl, s->timer_pending ? "p" : "", (unsigned long)s->timer_next_fire,
             s->serial_ctrl, s->serial_rxq_cnt, s->serial_rxq_r, s->serial_rxq_w);
    line(o);
    if (g_out_n) {
        snprintf(o, sizeof o, "%-6s %3d out %s", what, frame, g_out);
        line(o);
        g_out_n = 0;
        g_out[0] = 0;
    }
}

typedef struct { int frame; const char *typed; } GStep;

static void g_session(const char *what, const MosConfig *c, const GStep *steps, int frames) {
    MosGenericState *s;
    QUIET(s = mos_generic_create(c));
    CHECK(s);
    g_report(s, what, 0);
    for (int f = 1; f <= frames; f++) {
        for (const GStep *st = steps; st && st->typed; st++)
            if (st->frame == f) g_feed(st->typed);
        g_frame(s);
        if (f <= 3 || f % 5 == 0) g_report(s, what, f);
    }
    mos_generic_destroy(s);
    g_feed("");
}

static void mosgen_runs(void) {
    static const GStep typed[] = { { 12, "hi there" }, { 30, "0123456789ABCDEFGHIJ" }, { 0, NULL } };
    MosConfig c;
    g_write("GEN.ROM", mos_standin_generic, sizeof mos_standin_generic);

    c = g_config(0, MOS_CPU_6502);
    g_session("64k", &c, typed, 40);

    /* 32K: the ROM at $7000, and again at $F000 (the memory repeats) */
    c = g_config(0x8000, MOS_CPU_2A03);
    g_session("32k", &c, NULL, 20);

    /* 4K, all ROM: no RAM for the stack, the I/O page over it */
    c = g_config(0x1000, MOS_CPU_6507);
    g_session("4k", &c, NULL, 10);

    /* from the main loop: the timer never set */
    c = g_config(0, MOS_CPU_6502);
    c.has_start_addr = true;
    c.start_addr = 0xF01D;
    g_session("start", &c, NULL, 10);
}

/* ── The monitor ─────────────────────────────────────────────────────────── */

static const char *const gmon_script[] = {
    "info qtree", "info roms", "info board", "info cpu", "info mtree",
    "x f000 16", "x fff8 8", "x df00 4", "x df10 4", "x f001 1",
    "poke f000 0", "x f000 1", "poke 200 5a", "x 200 1", "poke df00 a0",
    "@frames 10", "info board", "x 300 8",
    "stop", "info status", "step", "info cpu", "step 3", "info cpu", "cont",
    "break f037", "@frames 2", "info status", "info cpu", "delete", "cont",
    "watch 200", "@frames 1", "info status", "info cpu", "delete", "cont",
    "@frames 5", "savevm S.ST", "poke 10 aa", "loadvm S.ST", "x 10 3",
    "@frames 3",
    "@type xyz", "@frames 1", "info board", "poke df12 1", "@frames 2", "info board", "info cpu",
    "poke df12 0", "x df10 1", "x df11 1",
    "system_reset", "info cpu", "info board", "@frames 5", "info board",
    "@rm S.ST",
    NULL
};

static MosGenericState *gmon_s;
static MosConfig gmon_cfg;

static void gmon_out(void) {
    if (g_out_n) {
        mon_note("out: ");
        mon_note(g_out);
        mon_note("\n");
        g_out_n = 0;
        g_out[0] = 0;
    }
}

static void gmon_sessions(void) {
    char o[80];
    gemu_monitor_set_machine("mos");
    gmon_cfg = g_config(0, MOS_CPU_6502);
    QUIET(gmon_s = mos_generic_create(&gmon_cfg));
    CHECK(gmon_s);
    mon_begin(gmon_s->monitor);
    for (int i = 0; gmon_script[i]; i++) {
        const char *l = gmon_script[i];
        if (!strncmp(l, "@frames ", 8)) {
            for (int n = atoi(l + 8); n > 0; n--) g_frame(gmon_s);
            g_frame(gmon_s);
            gmon_out();
        } else if (!strncmp(l, "@type ", 6)) {
            g_feed(l + 6);
        } else if (!strncmp(l, "@rm ", 4)) {
            CHECK(remove(l + 4) == 0);
        } else {
            snprintf(o, sizeof o, "(gemu) %s\n", l);
            mon_note(o);
            CHECK(gemu_monitor_enqueue_command(gmon_s->monitor, l));
            g_frame(gmon_s);
            gmon_out();
        }
        mon_flush();
    }
    mos_generic_destroy(gmon_s);
    gmon_s = NULL;
    g_feed("");
}

static void mosgen_script(void) {
    mosgen_runs();
    gmon_sessions();
    remove("GEN.ROM");
}
