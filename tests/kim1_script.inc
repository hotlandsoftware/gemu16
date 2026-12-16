/* The runs of tests/kim1_core.c, for this port and for GEMU itself (which
 * gives tests/kim1_golden.inc): the KIM-1 on the stand-in ROMs of
 * kim1_standin.inc, the panel's keys pressed and typed, routines run with
 * GO (the tape to a file and back, the TTY), the keypad held, the
 * expansion RAM, and monitor sessions.  What each reports is a line
 * (line()) or the monitor's output (mon_note()/mon_flush()).
 *
 * Before it come machine_kim1.c and, from the side including it:
 *   CHECK(expr), line(text)
 *   CYCLES(cpu), INSNS(cpu)   the CPU's counts, 64-bit
 *   K_DISPLAY                 a display type for MosConfig (no window)
 *   PX_ROW(s, y)              row y of the panel's colour indices
 *   mon_note(text), mon_flush(), mon_begin(monitor)   as in mos_script.inc
 *   QUIET(expr)               expr, with what it prints left out
 */
#include "kim1_standin.inc"

static uint32_t khash(uint32_t h, uint8_t b) {
    return (h ^ b) * (uint32_t)16777619UL;
}

static void k_write(const char *name, const unsigned char *data, unsigned len) {
    FILE *f = fopen(name, "wb");
    CHECK(f && fwrite(data, 1, len, f) == len);
    fclose(f);
}

/* A file's length and CRC-32, and the file gone. */
static uint32_t k_crc(const char *path, long *len) {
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

/* ── A serial terminal: what's written, hashed; what's read, from a string ── */

static uint32_t kser_hash;
static unsigned kser_count;
static const char *kser_in = "";
static void kser_write(void *ud, uint8_t ch) {
    (void)ud;
    kser_hash = khash(kser_hash, ch);
    kser_count++;
}
static uint8_t kser_read(void *ud) { (void)ud; return *kser_in ? (uint8_t)*kser_in++ : 0; }
static bool kser_avail(void *ud) { (void)ud; return *kser_in != 0; }
static void kser_poll(void *ud) { (void)ud; }
static bool kser_quit(void *ud) { (void)ud; return true; }   /* (GETCH never waits) */
static uint32_t kser_fwd(void *ud) { (void)ud; return 0; }
static GemuSerial kser = {
    NULL, kser_write, kser_read, kser_avail, kser_poll, kser_quit, kser_fwd,
};

static MosConfig k_config(const char *tape, uint32_t mem_size) {
    MosConfig c;
    memset(&c, 0, sizeof c);
    c.machine = MOS_MACHINE_KIM1;
    c.cpu = MOS_CPU_6502;
    c.display_type = K_DISPLAY;
    c.roms[0].path = "K003.BIN";
    c.roms[0].addr = 0x1800;
    c.roms[1].path = "K002.BIN";
    c.roms[1].addr = 0x1C00;
    c.n_roms = 2;
    c.tape_path = tape;
    c.mem_size = mem_size;
    c.serial = &kser;
    return c;
}

/* GEMU's run loop, but for the display: the keys held, and those typed
 * (raw), then a frame. */
static void k_frame(Kim1State *s, uint32_t held, uint32_t raw) {
    s->keypad_held = held;
    kim1_queue_keypress(s, (held & ~s->keypad_prev) | raw);
    s->keypad_prev = held;
    GemuMachine *m = s->core->machine;
    gemu_machine_run_until(m, gemu_machine_time(m) + GEMU_SEC(1) / KIM1_FRAME_HZ);
    gemu_screen_frame_begin(s->core->screen);
}

static void k_riot(char *o, size_t n, const M6530 *r) {
    snprintf(o, n, "%02X/%02X %02X/%02X t%02X/%u%c%c%c@%lu", r->pa, r->ddra, r->pb, r->ddrb,
             r->reload, (unsigned)r->prescale, r->running ? 'r' : '-', r->irq_en ? 'i' : '-',
             r->irq_flag ? 'f' : '-', (unsigned long)r->next_fire);
}

static void k_report(Kim1State *s, const char *what, int frame, bool panel) {
    char o[320], r3[48], r2[48];
    uint32_t h = 2166136261UL;
    const Mos6502 *c = s->cpu;
    for (unsigned a = 0; a < 0x400; a++) h = khash(h, s->ram[a]);
    for (unsigned a = 0; a < 64; a++) h = khash(khash(h, s->rriot_003->ram[a]), s->rriot_002->ram[a]);
    if (s->ext_ram)
        for (uint32_t a = 0x400; a < s->ext_ram_top; a++) h = khash(h, s->ext_ram[a - 0x400]);
    k_riot(r3, sizeof r3, s->rriot_003);
    k_riot(r2, sizeof r2, s->rriot_002);
    snprintf(o, sizeof o, "%-5s %3d cyc %lu insn %lu A%02X X%02X Y%02X SP%02X P%02X PC%04X %s "
             "mem %08lX seg %02X%02X%02X%02X%02X%02X 003 %s 002 %s panel %04X %c%c%c pc %04X "
             "ser %08lX/%u",
             what, frame, (unsigned long)CYCLES(c), (unsigned long)INSNS(c),
             c->A, c->X, c->Y, c->SP, c->P, c->PC, c->irq ? "irq" : "-",
             (unsigned long)h, s->seg_cache[0], s->seg_cache[1], s->seg_cache[2],
             s->seg_cache[3], s->seg_cache[4], s->seg_cache[5], r3, r2,
             s->kim_panel_addr, s->kim_address_mode ? 'a' : 'd',
             s->kim_running_user ? 'u' : '-', s->kim_key_pending ? 'k' : '-',
             s->kim_saved_pc, (unsigned long)kser_hash, kser_count);
    line(o);
    if (panel) {
        kim1_render_fb(s);
        h = 2166136261UL;
        for (int y = 0; y < KIM1_FB_HEIGHT; y++) {
            const uint8_t *row = PX_ROW(s, y);
            for (int x = 0; x < KIM1_FB_WIDTH; x++) h = khash(h, row[x]);
        }
        snprintf(o, sizeof o, "%-5s %3d panel %08lX", what, frame, (unsigned long)h);
        line(o);
    }
}

/* The panel's keys by what they're typed as (kim1_raw_key_to_action). */
static uint32_t k_key(char ch) { return kim1_raw_key_to_action((uint8_t)ch); }

/* A session: at frame f, the keys typed in steps[] whose frame it is (one
 * a frame), and keys held over frames [held_from, held_to). */
typedef struct { int frame; const char *keys; } KStep;

static void k_session(Kim1State *s, const char *what, const KStep *steps, int frames,
                      uint32_t held, int held_from, int held_to) {
    const char *pending = "";
    int st = 0;
    for (int f = 1; f <= frames; f++) {
        if (steps[st].keys && steps[st].frame == f) pending = steps[st++].keys;
        uint32_t raw = *pending ? k_key(*pending++) : 0;
        k_frame(s, f >= held_from && f < held_to ? held : 0, raw);
        if (f <= 3 || f % 5 == 0) k_report(s, what, f, f % 20 == 0);
    }
}

static void kim1_runs(void) {
    MosConfig c;
    Kim1State *s;
    char o[120];
    long len;
    uint32_t crc;

    k_write("K002.BIN", kim_standin_002, sizeof kim_standin_002);
    k_write("K003.BIN", kim_standin_003, sizeof kim_standin_003);

    /* The tape as a file: the pattern filled in, dumped, changed, loaded */
    static const KStep tape_steps[] = {
        { 10, "<1de0g" }, { 25, "s" }, { 27, "<1d80g" }, { 40, "s" },
        { 42, "<0205>77+" }, { 55, "<1db0g" }, { 62, "s" }, { 64, "<0205" },
        { 75, "s<1dc0g" }, { 90, "r" }, { 95, "p" }, { 100, "+" }, { 0, NULL },
    };
    kser_in = "Z";
    c = k_config("KTAPE.BIN", 0);
    QUIET(s = kim1_create(&c));
    CHECK(s);
    k_report(s, "start", 0, true);
    k_session(s, "tape", tape_steps, 120, KIM1_ACT_8 | KIM1_ACT_AD, 30, 38);
    crc = k_crc("KTAPE.BIN", &len);
    snprintf(o, sizeof o, "KTAPE.BIN: %ld bytes, CRC %08lX", len, (unsigned long)crc);
    line(o);
    kim1_destroy(s);

    /* The tape as a WAV; the keypad held while the program reads it */
    kser_in = "";
    c = k_config("KTAPE.WAV", 0);
    QUIET(s = kim1_create(&c));
    CHECK(s);
    static const KStep wav_steps[] = {
        { 5, "<1de0g" }, { 15, "s<1d80g" }, { 30, "s<0201>00" }, { 40, "<1db0g" },
        { 50, "s<0201" }, { 0, NULL },
    };
    k_session(s, "wav", wav_steps, 60, KIM1_ACT_B | KIM1_ACT_GO | KIM1_ACT_PLUS, 3, 12);
    crc = k_crc("KTAPE.WAV", &len);
    snprintf(o, sizeof o, "KTAPE.WAV: %ld bytes, CRC %08lX", len, (unsigned long)crc);
    line(o);
    kim1_destroy(s);

    /* Expansion RAM: 8 KB, a program in it run from the panel */
    c = k_config(NULL, 0x2000);
    QUIET(s = kim1_create(&c));
    CHECK(s);
    static const KStep ext_steps[] = {
        { 3, "<0800>e6+f0+4c+00+08+" }, { 30, "<0800g" }, { 40, "s<00f0" }, { 0, NULL },
    };
    k_session(s, "ext", ext_steps, 50, 0, 0, 0);
    kim1_destroy(s);
}

/* ── Monitor sessions ────────────────────────────────────────────────────── */

static const char *const kmon_script[] = {
    "info qtree", "info roms", "info board", "info riot003", "info riot002", "info cpu",
    "info mtree", "@frames 5",
    "x 1c00 16", "x 1700 16", "x 1780 8", "x 1ff8 8", "x fff8 8", "x 2000 4",
    "poke 1780 5a", "x 1780 1", "x 3780 1", "poke 1c00 0", "x 1c00 1", "poke 0 11", "x 2000 1",
    "hexeditor",
    "stop", "info status", "step", "info cpu", "step 3", "info cpu", "info riot003", "cont",
    "break 1e00", "@frames 30", "info status", "info cpu", "delete", "cont", "@frames 1",
    "watch f0", "@frames 2", "info status", "delete", "cont", "@frames 2",
    "screendump S.PPM", "@crc S.PPM",
    "savevm S.ST", "@frames 4", "poke f0 aa", "loadvm S.ST", "x f0 4", "info board",
    "@rm S.ST", "@frames 3",
    "system_reset", "info cpu", "info riot002",
    NULL
};

static Kim1State *kmon_s;
static MosConfig kmon_cfg;

static void kmon_poll(void) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(kmon_s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_RESET) {
            mos6502_reset(kmon_s->cpu);
            KIM1_SYNC_C0(kmon_s);
            kim1_reset_rriots(kmon_s);
        } else if (cmd == GEMU_MON_STEP) {
            uint32_t n = gemu_monitor_step_count(kmon_s->monitor);
            for (uint32_t i = 0; i < n; i++) kim1_step_insn(kmon_s);
        }
    }
}

static void kmon_sessions(void) {
    char o[80];
    gemu_monitor_set_machine("kim1");
    kmon_cfg = k_config(NULL, 0);
    QUIET(kmon_s = kim1_create(&kmon_cfg));
    CHECK(kmon_s);
    mon_begin(kmon_s->monitor);
    for (int i = 0; kmon_script[i]; i++) {
        const char *l = kmon_script[i];
        if (!strncmp(l, "@frames ", 8)) {
            for (int n = atoi(l + 8); n > 0; n--) {
                kmon_poll();
                if (!gemu_monitor_is_paused(kmon_s->monitor)) k_frame(kmon_s, 0, 0);
            }
            kmon_poll();
        } else if (!strncmp(l, "@rm ", 4)) {
            CHECK(remove(l + 4) == 0);
        } else if (!strncmp(l, "@crc ", 5)) {
            long len;
            uint32_t crc = k_crc(l + 5, &len);
            snprintf(o, sizeof o, "=== %s: %ld bytes, CRC %08lX\n", l + 5, len, (unsigned long)crc);
            mon_note(o);
        } else {
            snprintf(o, sizeof o, "(gemu) %s\n", l);
            mon_note(o);
            CHECK(gemu_monitor_enqueue_command(kmon_s->monitor, l));
            kmon_poll();
        }
        mon_flush();
    }
    kim1_destroy(kmon_s);
    kmon_s = NULL;
}

static void kim1_script(void) {
    kim1_runs();
    kmon_sessions();
    remove("K002.BIN");
    remove("K003.BIN");
}
