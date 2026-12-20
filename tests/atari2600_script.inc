/* The runs of tests/atari2600_core.c, for this port and for GEMU itself
 * (which gives tests/atari2600_golden.inc): the Atari 2600 on the test
 * cartridges (atari2600_standin.inc) - frames, the CPU, the RIOT's RAM,
 * ports and timer, the TIA's beam, collisions, both sound channels and the
 * sound through the mixer, the bank registers and the Superchip's RAM, the
 * picture's colours and the TIA's whole frame; the joysticks, paddles and
 * console switches; NTSC, PAL and SECAM - then a monitor session.  What
 * each reports is a line (line()) or the monitor's output (mon_note() /
 * mon_flush()).
 *
 * Before it comes machine_atari2600.c, and from the side including it:
 *   CHECK(expr), line(text)
 *   A26_CYCLES(s), A26_INSNS(s)   the CPU's counts, 64-bit
 *   A26_RGB(s, x, y)              the window's pixel (x, y), 0xRRGGBB
 *   A26_DISPLAY                   a display type for MosConfig (no window)
 *   mon_note(text), mon_flush(), mon_begin(monitor)   as in mos_script.inc
 *   QUIET(expr)                   expr, with what it prints left out
 */
#include "atari2600_standin.inc"

static uint32_t a26_hash(uint32_t h, uint8_t b) {
    return (h ^ b) * 16777619UL;
}

static void a26_write(const char *name, const unsigned char *data, unsigned len) {
    FILE *f = fopen(name, "wb");
    CHECK(f && fwrite(data, 1, len, f) == len);
    fclose(f);
}

/* text: without its CRs (DOS ends a text file's lines CR LF, as GEMU's
 * Windows build does) */
static uint32_t a26_crc(const char *path, long *len, bool text) {
    FILE *f = fopen(path, "rb");
    uint32_t crc = 0xFFFFFFFFUL;
    int ch;
    *len = 0;
    if (!f) return 0;
    while ((ch = fgetc(f)) != EOF) {
        if (text && ch == '\r') continue;
        crc ^= (uint8_t)ch;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1)));
        (*len)++;
    }
    fclose(f);
    return ~crc;
}

/* The sound: what the mixer handed the host, a frame at a time - how many
 * samples, and their sum (to a hundredth: the two builds' doubles may part
 * in the last bit) */
static unsigned long a26_snd_n;
static double a26_snd_sum;
static void a26_capture(void *ud, const float *samples, size_t frames) {
    (void)ud;
    for (size_t i = 0; i < frames; i++) a26_snd_sum += samples[i];
    a26_snd_n += (unsigned long)frames;
}

static MosConfig a26_config(const char *cart, A2600Controller left, A2600Controller right) {
    MosConfig c;
    memset(&c, 0, sizeof c);
    c.machine = MOS_MACHINE_ATARI2600;
    c.cpu = MOS_CPU_6507;
    c.display_type = A26_DISPLAY;
    c.sound = MOS_SOUND_TIA;
    c.cart_path = cart;
    c.a2600_ports[0] = left;
    c.a2600_ports[1] = right;
    c.n_a2600_ports = right != A2600_CTRL_NONE ? 2 : left != A2600_CTRL_NONE ? 1 : 0;
    return c;
}

static Atari2600State *a26_new(MosConfig *c) {
    Atari2600State *s;
    QUIET(s = atari2600_create(c));
    CHECK(s);
    gemu_mixer_set_output(s->core->machine, TIA_SOUND_RATE, 1, a26_capture, NULL);
    return s;
}

/* One frame, as the run loop has it: the actions held, then the frame */
static void a26_frame_with(Atari2600State *s, uint32_t held) {
    s->held = held;
    a26_input_frame(s);
    a26_frame(s);
}

static void a26_report(Atari2600State *s, const char *what, int f, bool full) {
    char o[200];
    uint32_t h = 2166136261UL, pic = 2166136261UL;
    const Tia *t = &s->tia;
    for (int i = 0; i < 128; i++) h = a26_hash(h, s->riot.ram[i]);
    snprintf(o, sizeof o, "%s %d: PC=%04X A=%02X X=%02X Y=%02X SP=%02X P=%02X cyc=%llu ins=%llu "
             "ram=%08lX in=%02X %02X %02X tim=%02X %02X",
             what, f, s->cpu.PC, s->cpu.A, s->cpu.X, s->cpu.Y, s->cpu.SP, s->cpu.P,
             (unsigned long long)A26_CYCLES(s), (unsigned long long)A26_INSNS(s),
             (unsigned long)h, s->riot.ram[2], s->riot.ram[3], s->riot.ram[4],
             s->riot.ram[5], s->riot.ram[6]);
    line(o);
    snprintf(o, sizeof o, "%s %d: frame=%llu lines=%d lit=%d-%d win=%d pal=%d color=%d diff=%d%d "
             "bank=%u,%u,%u,%u cx=%02X%02X%02X%02X%02X%02X%02X%02X",
             what, f, (unsigned long long)t->frame_count, t->frame_lines, t->done_first_lit,
             t->done_last_lit, s->window_start, s->pal, s->color, s->diff_a[0], s->diff_a[1],
             s->cart.bank[0], s->cart.bank[1], s->cart.bank[2], s->cart.bank[3],
             t->cx[0], t->cx[1], t->cx[2], t->cx[3], t->cx[4], t->cx[5], t->cx[6], t->cx[7]);
    line(o);
    for (int i = 0; i < 2; i++) {
        const TiaChannel *ch = &t->sound.ch[i];
        snprintf(o, sizeof o, "%s %d: ch%d c=%X f=%02X v=%X div=%02X noise=%02X pulse=%X en=%d fb=%d b4=%d hold=%d",
                 what, f, i, ch->audc, ch->audf, ch->audv, ch->div_counter, ch->noise_counter,
                 ch->pulse_counter, ch->clock_enable, ch->noise_feedback, ch->noise_bit4,
                 ch->pulse_hold);
        line(o);
    }
    snprintf(o, sizeof o, "%s %d: sound %lu samples, sum %ld", what, f, a26_snd_n,
             (long)floor(a26_snd_sum * 100.0 + 0.5));
    line(o);
    a26_snd_n = 0;
    a26_snd_sum = 0;
    for (int y = 0; y < A2600_FB_H; y++)
        for (int x = 0; x < A2600_FB_W; x += 2) {
            uint32_t rgb = A26_RGB(s, x, y);
            pic = a26_hash(a26_hash(a26_hash(pic, (uint8_t)rgb), (uint8_t)(rgb >> 8)),
                           (uint8_t)(rgb >> 16));
        }
    snprintf(o, sizeof o, "%s %d: picture %08lX (%06lX %06lX %06lX)", what, f, (unsigned long)pic,
             (unsigned long)A26_RGB(s, 0, 0), (unsigned long)A26_RGB(s, 160, 120),
             (unsigned long)A26_RGB(s, 318, 239));
    line(o);
    if (!full) return;
    /* the TIA's last whole frame, every line it keeps */
    const uint8_t (*fr)[TIA_WIDTH] = tia_frame(&s->tia);
    uint32_t fh = 2166136261UL;
    for (int y = 0; y < TIA_MAX_LINES; y++)
        for (int x = 0; x < TIA_WIDTH; x++) fh = a26_hash(fh, fr[y][x]);
    uint32_t sc = 2166136261UL;
    for (unsigned i = 0; i < 128; i++) sc = a26_hash(sc, s->cart.ram[i]);
    snprintf(o, sizeof o, "%s %d: tia frame %08lX sc=%d ram %08lX riot ora=%02X ddra=%02X "
             "orb=%02X ddrb=%02X int=%02X stat=%02X pb=%02X",
             what, f, (unsigned long)fh, s->cart.sc, (unsigned long)sc, s->riot.ora, s->riot.ddra,
             s->riot.orb, s->riot.ddrb, a26_peek(s, 0x284), a26_peek(s, 0x285), a26_read_pb(s));
    line(o);
    snprintf(o, sizeof o, "%s %d: inpt %02X %02X %02X %02X %02X %02X paddles %d %d %d %d",
             what, f, a26_peek(s, 0x08), a26_peek(s, 0x09), a26_peek(s, 0x0A), a26_peek(s, 0x0B),
             a26_peek(s, 0x0C), a26_peek(s, 0x0D),
             (int)floor(s->paddle[0] * 1000.0 + 0.5), (int)floor(s->paddle[1] * 1000.0 + 0.5),
             (int)floor(s->paddle[2] * 1000.0 + 0.5), (int)floor(s->paddle[3] * 1000.0 + 0.5));
    line(o);
}

/* What's held, frame by frame: a list of (from, to, actions) */
typedef struct { int from, to; uint32_t held; } A26Held;

static uint32_t a26_held_at(const A26Held *h, int f) {
    uint32_t bits = 0;
    for (; h && h->to; h++)
        if (f >= h->from && f < h->to) bits |= h->held;
    return bits;
}

static void a26_session(Atari2600State *s, const char *what, int frames, const A26Held *held,
                        int every) {
    for (int f = 1; f <= frames; f++) {
        a26_frame_with(s, a26_held_at(held, f));
        if (f <= 2 || f % every == 0) a26_report(s, what, f, f % (every * 4) == 0 || f == frames);
    }
}

#define A26A(n) GEMU_ACTION(A26_ACT_##n)

static void a26_runs(void) {
    MosConfig c;
    Atari2600State *s;
    char o[120];

    a26_write("T4K.A26", a2600_test_4k, sizeof a2600_test_4k);
    a26_write("TF8.A26", a2600_test_f8, sizeof a2600_test_f8);
    a26_write("TF6.A26", a2600_test_f6sc, sizeof a2600_test_f6sc);

    /* F8, NTSC: the joystick, both difficulty switches, B&W, Select and
     * Reset, held as the run loop sees them */
    static const A26Held f8_held[] = {
        { 5, 12, A26A(P1_RIGHT) | A26A(P1_FIRE) }, { 12, 16, A26A(P1_UP) | A26A(P1_LEFT) },
        { 14, 15, A26A(LEFT_DIFF) }, { 18, 19, A26A(COLOR) }, { 20, 23, A26A(SELECT) },
        { 24, 26, A26A(RESET) }, { 27, 28, A26A(RIGHT_DIFF) }, { 30, 31, A26A(COLOR) },
        { 32, 36, A26A(P2_DOWN) | A26A(P2_FIRE) }, { 0, 0, 0 },
    };
    c = a26_config("TF8.A26", A2600_CTRL_CX40, A2600_CTRL_CX10);
    s = a26_new(&c);
    snprintf(o, sizeof o, "f8: type=%d banks=%lu sc=%d PC=%04X", s->cart.type,
             (unsigned long)s->cart.banks, s->cart.sc, s->cpu.PC);
    line(o);
    a26_session(s, "f8", 40, f8_held, 3);
    atari2600_destroy(s);

    /* 4K, PAL: two paddle pairs, turned by the keys */
    static const A26Held pad_held[] = {
        { 3, 20, A26A(P1_LEFT) }, { 10, 30, A26A(P2_RIGHT) }, { 25, 40, A26A(P1_RIGHT) },
        { 30, 33, A26A(P1_FIRE) | A26A(P2_FIRE) }, { 0, 0, 0 },
    };
    c = a26_config("T4K.A26", A2600_CTRL_CX30, A2600_CTRL_CX30);
    c.is_pal = true;
    s = a26_new(&c);
    a26_session(s, "4k-pal", 45, pad_held, 5);
    atari2600_destroy(s);

    /* F6 with the Superchip, NTSC then SECAM: everything the TIA draws, the
     * paddles read through the dump transistors */
    static const A26Held f6_held[] = {
        { 2, 40, A26A(P1_RIGHT) }, { 20, 60, A26A(P2_LEFT) }, { 50, 52, A26A(COLOR) },
        { 0, 0, 0 },
    };
    c = a26_config("TF6.A26", A2600_CTRL_CX30, A2600_CTRL_CX40);
    s = a26_new(&c);
    snprintf(o, sizeof o, "f6sc: type=%d banks=%lu sc=%d ram=%lu PC=%04X", s->cart.type,
             (unsigned long)s->cart.banks, s->cart.sc, (unsigned long)s->cart.ram_size, s->cpu.PC);
    line(o);
    a26_session(s, "f6sc", 70, f6_held, 4);
    atari2600_destroy(s);

    c = a26_config("TF6.A26", A2600_CTRL_CX40, A2600_CTRL_NONE);
    c.is_secam = true;
    s = a26_new(&c);
    a26_session(s, "f6sc-secam", 20, NULL, 5);
    atari2600_destroy(s);

    /* a PAL program on an NTSC console: the palette follows its lines */
    c = a26_config("T4K.A26", A2600_CTRL_NONE, A2600_CTRL_NONE);
    s = a26_new(&c);
    a26_session(s, "4k", 12, NULL, 6);
    atari2600_destroy(s);
}

/* ── Monitor session ─────────────────────────────────────────────────────── */

static const char *const a26mon_script[] = {
    "info qtree", "info board", "info cpu", "info mtree", "info status", "@frames 3",
    "tia", "riot", "mapperdump", "dipswitch", "frameinfo", "x 80 16", "x f000 16", "x fff0 16",
    "x 1ff6 4", "disas", "disas f100 6",
    "poke 85 5a", "x 85 1", "poke 1ff9 0", "mapperdump",
    "stop", "info status", "step", "info cpu", "step 5", "info cpu", "tia", "riot", "cont",
    "@frames 2",
    "break f150", "@frames 3", "info status", "info cpu", "delete", "cont", "@frames 1",
    "breakline 100", "@frames 2", "info status", "tia", "breakline off", "cont", "@frames 1",
    "scanline 10", "@frames 1", "info status", "tia", "cont", "@frames 1",
    "frame 3", "@frames 5", "info status", "frameinfo", "cont", "@frames 1",
    "frameinfo watch on", "@frames 3", "frameinfo watch off",
    "watch 85", "@frames 2", "info status", "delete", "cont", "@frames 1",
    "sendkey reset", "@frames 3", "sendkey select", "@frames 2", "x 80 8",
    "dipswitch color off", "dipswitch left a", "dipswitch", "@frames 2", "dipswitch color on",
    "debugcolors on", "@frames 1", "debugcolors off", "@frames 1",
    "hide p0", "@frames 1", "hide", "hide none", "@frames 1",
    "trace T.TXT", "@frames 1", "trace off", "@text T.TXT", "@rm T.TXT",
    "view", "view full", "view tv", "hexeditor",
    "screendump S.PPM", "@crc S.PPM", "@rm S.PPM",
    "savevm S.ST", "@frames 4", "poke 85 aa", "loadvm S.ST", "x 85 1", "info cpu", "tia",
    "@rm S.ST", "@frames 2",
    "info block", "eject cartridge", "info block", "change cartridge T4K.A26", "info block",
    "@frames 3", "mapperdump", "x 80 8", "reload", "@frames 2",
    "system_reset", "info cpu", "riot",
    NULL
};

static Atari2600State *a26mon_s;

/* The run loop's handling of the monitor's commands, without the window */
static void a26mon_poll(void) {
    Atari2600State *s = a26mon_s;
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_RESET) {
            a26_power_on(s);
        } else if (cmd == GEMU_MON_STEP) {
            a26_fast_refresh(s);
            for (uint32_t n = gemu_monitor_step_count(s->monitor); n; n--) {
                a26_bus_step(s);
                if (s->tia.frame_ready) a26_end_frame(s);
            }
            a26_bus_sync(s);
            if (s->tia.frame_ready) a26_end_frame(s);
            update_window(s);
            build_frame(s);
        }
    }
}

static void a26mon_session(void) {
    char o[100];
    MosConfig c = a26_config("TF6.A26", A2600_CTRL_CX40, A2600_CTRL_CX30);
    gemu_monitor_set_machine("atari2600");
    a26mon_s = a26_new(&c);
    mon_begin(a26mon_s->monitor);
    for (int i = 0; a26mon_script[i]; i++) {
        const char *l = a26mon_script[i];
        if (!strncmp(l, "@frames ", 8)) {
            for (int n = atoi(l + 8); n > 0; n--) {
                a26mon_poll();
                bool paused = gemu_monitor_is_paused(a26mon_s->monitor);
                a26_input_frame(a26mon_s);
                a26_debug_poll(a26mon_s);
                if (!paused) a26_frame(a26mon_s);
                a26_snd_n = 0;
                a26_snd_sum = 0;
            }
            a26mon_poll();
        } else if (!strncmp(l, "@rm ", 4)) {
            CHECK(remove(l + 4) == 0);
        } else if (!strncmp(l, "@crc ", 5) || !strncmp(l, "@text ", 6)) {
            bool text = l[1] == 't';
            long len;
            uint32_t crc = a26_crc(l + 5 + text, &len, text);
            snprintf(o, sizeof o, "=== %s: %ld bytes, CRC %08lX\n", l + 5 + text, len,
                     (unsigned long)crc);
            mon_note(o);
        } else {
            snprintf(o, sizeof o, "(gemu) %s\n", l);
            mon_note(o);
            CHECK(gemu_monitor_enqueue_command(a26mon_s->monitor, l));
            a26mon_poll();
        }
        mon_flush();
    }
    atari2600_destroy(a26mon_s);
    a26mon_s = NULL;
}

static void atari2600_script(void) {
    a26_runs();
    a26mon_session();
    remove("T4K.A26");
    remove("TF8.A26");
    remove("TF6.A26");
}
