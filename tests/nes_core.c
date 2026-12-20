/*
 * The NES family, 16-bit, against GEMU itself (8e7177f, 64-bit Linux):
 * nes_golden.inc is what GEMU reports for the runs and monitor session of
 * nes_script.inc - the CPU, the RAM, the PPU's memories and picture, the
 * APU and its samples, the mappers, the pads, the VS. System and the Disk
 * System, on the stand-in program, and what the monitor says.  Then GEMU's
 * own checks of the core console (tests/nes_core.c there: save states - in
 * files here, as the machine saves them - the scheduler's frames, the
 * screen, the pin window's clock, the APU's samples through the mixer, the
 * Family BASIC keyboard), and the cycle count going round 2^32.  A Windows
 * program (the cartridge's memory is huge): it writes OUT.TXT and ends
 * Windows (tests/run_win.sh).
 */
#include "gemu/video_win16.h"           /* (windows.h, first) */
/* (two static nes_monitor_setup()s: the console's and the front end's) */
#define nes_monitor_setup nes_core_monitor_setup
#include "../hardware/machine/mos/machine_nes.c"
#undef nes_monitor_setup
#include "../hardware/machine/mos/nes/nes_frontend.c"
#include <stdarg.h>

/* ── The parts of GEMU it's built without ────────────────────────────────── */
#include "mon_stubs.inc"
void gemu_exit(int code) { exit(code); }
uint32_t gemu_host_ms(void) { return 0; }
void     gemu_sleep_ms(unsigned ms) { (void)ms; }
GemuDisplay *gemu_display_create(GemuDisplayType t, const GemuDisplayConfig *c) { (void)t; (void)c; return NULL; }
void     gemu_display_destroy(GemuDisplay *d) { (void)d; }
void     gemu_display_render_indexed(GemuDisplay *d, const uint8_t *pix, const uint32_t *pal,
                                     unsigned mask, int w, int h)
    { (void)d; (void)pix; (void)pal; (void)mask; (void)w; (void)h; }
uint32_t gemu_display_poll(GemuDisplay *d) { (void)d; return 0; }
GemuPointerState gemu_display_get_pointer(const GemuDisplay *d) {
    GemuPointerState p;
    (void)d;
    memset(&p, 0, sizeof p);
    return p;
}
bool     gemu_display_is_key_held(GemuDisplay *d, const char *name) { (void)d; (void)name; return false; }
void     gemu_display_wait(GemuDisplay *d) { (void)d; }
bool     gemu_display_should_quit(const GemuDisplay *d) { (void)d; return true; }
bool     gemu_display_reset_requested(const GemuDisplay *d) { (void)d; return false; }
void     gemu_display_clear_flags(GemuDisplay *d) { (void)d; }
void     gemu_display_set_show_menubar(bool on) { (void)on; }
void     gemu_display_set_frame_skip(bool on) { (void)on; }
void     gemu_set_vm_name(const char *name) { (void)name; }
bool     gemu_ask_yes_no(const char *title, const char *text) { (void)title; (void)text; return false; }
void     gemu_display_set_input(GemuDisplay *d, const GemuDisplayConfig *cfg) { (void)d; (void)cfg; }
/* (as util.c: next to the program) */
void     gemu_config_path(char *out, size_t len, const char *file) { snprintf(out, len, "%s", file); }
void     gemu_ensure_parent_dir(const char *path) { (void)path; }
/* the host's sound: a device that takes what it's given (GEMU's, with
 * SDL's dummy driver) */
static int audio_dummy;
GemuAudioOut *gemu_audio_open(const char *who, int32_t rate) { (void)who; (void)rate; return (GemuAudioOut *)&audio_dummy; }
void     gemu_audio_close(GemuAudioOut *a) { (void)a; }
void     gemu_audio_flush(GemuAudioOut *a) { (void)a; }
void     gemu_audio_queue(GemuAudioOut *a, const float *samples, size_t n) { (void)a; (void)samples; (void)n; }
uint32_t gemu_audio_queued(const GemuAudioOut *a) { (void)a; return 0; }

typedef char far_16_bit_build[sizeof(int) == 2 && sizeof(void *) == 4 ? 1 : -1];

static unsigned checks;
#define CHECK(expr) do { checks++; if (!(expr)) { \
    printf("FAILED: %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

static const char *const golden[] = {
#include "nes_golden.inc"
};
#define N_GOLDEN (sizeof golden / sizeof golden[0])
static unsigned at_line;

static void line(const char *l) {
    checks++;
    if (at_line >= N_GOLDEN || strcmp(l, golden[at_line]) != 0) {
        printf("FAILED: line %u\n  here %s\n  GEMU %s\n", at_line + 1, l,
               at_line < N_GOLDEN ? golden[at_line] : "(no more)");
        exit(1);
    }
    at_line++;
}

#define N_CYCLES(s)  nes_cycles(s)
#define N_INSNS(s)   mos6502_insns(&(s)->cpu)
#define N_FRAME(s)   ((s)->ppu.frame)
#define N_DISPLAY    GEMU_DISPLAY_WIN16

static void mon_note(const char *text) { mon_sink(NULL, text); }
static void mon_flush(void) {
    char *l = mon_text, *nl;
    while ((nl = strchr(l, '\n')) != NULL) {
        *nl = 0;
        line(l);
        l = nl + 1;
    }
    memmove(mon_text, l, strlen(l) + 1);
}
static void mon_begin(GemuMonitor *mon) { gemu_monitor_start(mon); }

/* What the machine says as it runs, a line at a time: GEMU's printf()s,
 * in its output among the runs' lines */
static char con_line[256];
static void con_lines(const char *text, bool err, void *ud) {
    (void)err;
    (void)ud;
    for (; *text; text++) {
        size_t n = strlen(con_line);
        if (*text == '\n') {
            line(con_line);
            con_line[0] = 0;
        } else if (n + 1 < sizeof con_line) {
            con_line[n] = *text;
            con_line[n + 1] = 0;
        }
    }
}

static void con_drop(const char *text, bool err, void *ud) { (void)text; (void)err; (void)ud; }
#define QUIET(expr) do { gemu_console_tap(con_drop, NULL); expr; \
                         gemu_console_tap(con_lines, NULL); } while (0)

#include "nes_script.inc"

/* ── GEMU's checks of the core console ───────────────────────────────────── */

/* An iNES file: PRG of NOPs ending in a loop at the reset vector's target
 * that writes the PPU and the MMC3's registers. */
static const char *rom_file(const char *name, unsigned mapper, unsigned prg16, unsigned chr8) {
    static const uint8_t loop[] = {
        0xA9, 0x80, 0x8D, 0x00, 0x20,     /* LDA #$80; STA $2000 (NMI on) */
        0xA9, 0x06, 0x8D, 0x00, 0x80,     /* LDA #6; STA $8000 (MMC3: R6) */
        0xEE, 0x00, 0x03,                 /* INC $0300 */
        0xAD, 0x00, 0x03, 0x8D, 0x01, 0x80, /* LDA $0300; STA $8001 */
        0x4C, 0x00, 0xC0,                 /* JMP $C000 */
    };
    FILE *f = fopen(name, "wb");
    unsigned char head[16];
    memset(head, 0, sizeof head);
    memcpy(head, "NES\x1a", 4);
    head[4] = (uint8_t)prg16; head[5] = (uint8_t)chr8;
    head[6] = (uint8_t)((mapper & 15) << 4); head[7] = (uint8_t)(mapper & 0xF0);
    CHECK(f && fwrite(head, 1, 16, f) == 16);
    /* (GEMU: the image in memory; here 8K at a time) */
    for (unsigned b = 0; b < prg16 * 2u; b++) {
        memset(ns_buf, 0xEA, 8192);
        if (b == prg16 * 2u - 2u)          /* the last 16 KB, at $C000 */
            memcpy(ns_buf, loop, sizeof loop);
        if (b == prg16 * 2u - 1u) {
            ns_buf[8192 - 4] = 0x00; ns_buf[8192 - 3] = 0xC0; /* reset vector: $C000 */
            ns_buf[8192 - 6] = 0x13; ns_buf[8192 - 5] = 0xC0; /* NMI: the JMP (keeps looping) */
        }
        ns_put(f, 8192);
    }
    for (unsigned b = 0; b < chr8; b++) {
        for (unsigned i = 0; i < 8192u; i++)
            ns_buf[i] = (uint8_t)(((uint32_t)b * 8192u + i) * 7u);
        ns_put(f, 8192);
    }
    fclose(f);
    return name;
}

/* An NROM that plays pulse 1 with a period that keeps moving. */
static const char *tone_file(const char *name) {
    static const uint8_t code[] = {
        0xA9, 0x01, 0x8D, 0x15, 0x40,     /* LDA #1; STA $4015 (pulse 1 on) */
        0xA9, 0xBF, 0x8D, 0x00, 0x40,     /* LDA #$BF; STA $4000 (duty, constant volume 15) */
        0xA9, 0x00, 0x8D, 0x01, 0x40,     /* LDA #0; STA $4001 (sweep off) */
        0xA9, 0x01, 0x8D, 0x03, 0x40,     /* LDA #1; STA $4003 (period high, length) */
        0xEE, 0x00, 0x03,                 /* loop ($C014): INC $0300 */
        0xAD, 0x00, 0x03, 0x8D, 0x02, 0x40, /* LDA $0300; STA $4002 (period low) */
        0xA2, 0x00, 0xCA, 0xD0, 0xFD,     /* LDX #0; DEX; BNE (a pause) */
        0x4C, 0x14, 0xC0,                 /* JMP loop */
    };
    FILE *f = fopen(name, "wb");
    unsigned char head[16];
    memset(head, 0, sizeof head);
    memcpy(head, "NES\x1a", 4);
    head[4] = 1; head[5] = 1;
    CHECK(f && fwrite(head, 1, 16, f) == 16);
    memset(ns_buf, 0xEA, 8192);
    memcpy(ns_buf, code, sizeof code);
    ns_put(f, 8192);
    memset(ns_buf, 0xEA, 8192);
    ns_buf[8192 - 4] = 0x00; ns_buf[8192 - 3] = 0xC0;
    ns_buf[8192 - 6] = 0x00; ns_buf[8192 - 5] = 0xC0;
    ns_put(f, 8192);
    memset(ns_buf, 0, 8192);
    ns_put(f, 8192);
    fclose(f);
    return name;
}

/* The mixer's output, kept (huge: two seconds of it) */
#define CAP_MAX 100000UL
static float __huge *cap;
static uint32_t cap_n;
static void capture(void *ud, const float *samples, size_t frames) {
    (void)ud;
    for (size_t i = 0; i < frames && cap_n < CAP_MAX; i++) cap[cap_n++] = samples[i];
}

static MosConfig cfg_for(const char *rom) {
    MosConfig c;
    memset(&c, 0, sizeof c);
    c.machine = MOS_MACHINE_NES;
    c.cpu = MOS_CPU_2A03;
    c.display_type = GEMU_DISPLAY_WIN16;
    c.cart_path = rom;
    c.ports[0] = NES_DEVICE_CONTROLLER;
    return c;
}

static NesState *make(const MosConfig *c) {
    NesState *s;
    QUIET(s = nes_core_create(c));
    return s;
}

/* The same state saved: files (GEMU's checks save it in memory) */
static bool same_files(const char *p, const char *q) {
    long np, nq;
    uint32_t cp = ns_crc(p, &np), cq = ns_crc(q, &nq);
    return np > 0 && np == nq && cp == cq;
}
#define SAVE(s, path) gemu_machine_save_file((s)->core->machine, path)
#define LOAD(s, path) gemu_machine_load_file((s)->core->machine, path)

static bool same_picture(const NesState *a, const NesState *b) {
    return !memcmp(a->ppu.pixels, b->ppu.pixels, RP2C02_WIDTH * RP2C02_HEIGHT);
}

static bool same_cart(const NesState *a, const NesState *b) {
    return !memcmp(a->cart.prg_off, b->cart.prg_off, sizeof a->cart.prg_off);
}

/* What only the machine's time tells apart: the same console d cycles on */
static bool same_but_time(NesState *a, NesState *b, uint64_t d) {
    nes_sync(a);
    nes_sync(b);
    return a->cpu.PC == b->cpu.PC && a->cpu.A == b->cpu.A && a->cpu.X == b->cpu.X &&
           a->cpu.Y == b->cpu.Y && a->cpu.SP == b->cpu.SP && a->cpu.P == b->cpu.P &&
           nes_cycles(b) - nes_cycles(a) == d && a->ppu.frame == b->ppu.frame &&
           a->ppu.scanline == b->ppu.scanline && a->ppu.dot == b->ppu.dot &&
           !memcmp(a->ram, b->ram, sizeof a->ram) && same_picture(a, b) &&
           !memcmp(a->ppu.vram, b->ppu.vram, sizeof a->ppu.vram) &&
           a->apu.fc_div == b->apu.fc_div && a->apu.dmc.cur_addr == b->apu.dmc.cur_addr &&
           a->apu.pulse[0].timer == b->apu.pulse[0].timer && same_cart(a, b);
}

/* Moves the console d cycles on in time: the CPU's count and every count
 * kept against it (at a quiet point: synced, no idle loop remembered) */
static void shift_cycles(NesState *s, uint64_t d) {
    nes_sync(s);
    nes_set_cycles(s, nes_cycles(s) + d);
    s->ppu_synced_cpu_cycle += d;
    s->apu_synced_cpu_cycle += d;
    if (s->apu_deadline) s->apu_deadline += d;
    if (s->ppu_deadline) s->ppu_deadline += d;
    s->apu.cycle += d;
    s->core->loop.pc = 0;
}

static void core_checks(void) {
    const char *mmc3 = rom_file("CORE-M3.NES", 4, 8, 8);
    const char *nrom = rom_file("CORE-NR.NES", 0, 2, 1);
    MosConfig c1 = cfg_for(mmc3), c2 = cfg_for(mmc3), c3 = cfg_for(nrom);

    NesState *s = make(&c1);
    CHECK(s && s->core && s->core->machine);
    nes_reset(s);
    for (long i = 0; i < 200000L; i++) nes_step_insn(s);
    nes_sync(s);
    CHECK(s->ram[0x300] != 0 && s->ppu.frame > 0);

    /* save, load, save: the same bytes */
    CHECK(SAVE(s, "CORE-A.ST"));
    uint8_t ram300 = s->ram[0x300];
    uint64_t cyc = nes_cycles(s);
    for (long i = 0; i < 50000L; i++) nes_step_insn(s);
    CHECK(nes_cycles(s) != cyc);
    CHECK(LOAD(s, "CORE-A.ST"));
    CHECK(s->ram[0x300] == ram300 && nes_cycles(s) == cyc);
    CHECK(SAVE(s, "CORE-B.ST"));
    CHECK(same_files("CORE-A.ST", "CORE-B.ST"));

    /* into a second console with the same cartridge: the same bytes again,
     * and it runs on exactly as the first */
    NesState *t = make(&c2);
    CHECK(t);
    nes_reset(t);
    CHECK(LOAD(t, "CORE-A.ST"));
    CHECK(SAVE(t, "CORE-B.ST"));
    CHECK(same_files("CORE-A.ST", "CORE-B.ST"));
    for (long i = 0; i < 30000L; i++) { nes_step_insn(s); nes_step_insn(t); }
    nes_sync(s); nes_sync(t);
    CHECK(s->cpu.PC == t->cpu.PC && nes_cycles(s) == nes_cycles(t));
    CHECK(!memcmp(s->ram, t->ram, sizeof s->ram));
    CHECK(same_picture(s, t));
    CHECK(same_cart(s, t));

    /* another cartridge: refused, untouched */
    NesState *u = make(&c3);
    CHECK(u);
    nes_reset(u);
    u->ram[5] = 0x5a;
    CHECK(!LOAD(u, "CORE-A.ST"));
    CHECK(strstr(gemu_machine_error(u->core->machine), "mapper"));
    CHECK(u->ram[5] == 0x5a);

    /* N6: the front end's save states are the core state */
    bool ok;
    QUIET(ok = nes_snapshot_save_file(s, "CORE-S.ST"));
    CHECK(ok);
    uint16_t pc = s->cpu.PC;
    uint8_t px = s->ppu.pixels[1000];
    for (int i = 0; i < 1000; i++) nes_step_insn(s);
    memset(s->ppu.pixels, 0, RP2C02_WIDTH * RP2C02_HEIGHT);
    QUIET(ok = nes_snapshot_load_file(s, "CORE-S.ST"));
    CHECK(ok && s->cpu.PC == pc && s->core && s->core->machine);
    CHECK(s->ppu.pixels[1000] == px);               /* the frame worked out again */
    /* into another console */
    QUIET(ok = nes_snapshot_load_file(t, "CORE-S.ST"));
    CHECK(ok && t->cpu.PC == pc);
    remove("CORE-S.ST");
    /* the format before N6: refused */
    {
        uint8_t old[64];
        uint64_t old_magic = NES_OLD_SNAPSHOT_MAGIC;
        FILE *f = fopen("CORE-O.ST", "wb");
        memset(old, 0, sizeof old);
        memcpy(old, &old_magic, 8);
        old[8] = 6;
        CHECK(f && fwrite(old, 1, sizeof old, f) == sizeof old);
        fclose(f);
    }
    uint16_t pc2 = s->cpu.PC;
    QUIET(ok = nes_snapshot_load_file(s, "CORE-O.ST"));
    CHECK(!ok && s->cpu.PC == pc2);
    remove("CORE-O.ST");

    /* N3: frames through the scheduler (the executor) are exactly the
     * instructions a console stepping by hand runs */
    NesState *f = make(&c1), *g = make(&c2);
    CHECK(f && g);
    nes_reset(f);
    nes_reset(g);
    uint64_t f0 = f->ppu.frame;
    uint32_t sf0 = gemu_screen_frame_number(nes_screen(f));
    GemuTime t0 = gemu_machine_time(f->core->machine);
    uint64_t c0 = nes_cycles(f);
    for (int i = 0; i < 100; i++) nes_run_frame(f);
    CHECK(f->ppu.frame == f0 + 100);
    /* N4: the PPU's screen began each of those frames, and shows its picture */
    CHECK(gemu_screen_frame_number(nes_screen(f)) == sf0 + 100);
    const GemuBitmap *bmp = gemu_screen_render(nes_screen(f));
    CHECK(bmp->width == RP2C02_WIDTH && bmp->height == RP2C02_HEIGHT);
    bool same = true;
    for (int y = 0; y < RP2C02_HEIGHT; y++)
        for (int x = 0; x < RP2C02_WIDTH; x++)
            same &= bmp->rows[y][x] == (f->ppu.pixels[(size_t)y * RP2C02_WIDTH + x] & 0x3F);
    CHECK(same);
    int vpos = gemu_screen_vpos(nes_screen(f));
    CHECK(vpos >= 0 && vpos < f->ppu.lines_total);
    while (mos6502_insns(&g->cpu) < mos6502_insns(&f->cpu)) nes_step_insn(g);
    nes_sync(g);
    CHECK(nes_cycles(g) == nes_cycles(f) && g->cpu.PC == f->cpu.PC);
    CHECK(!memcmp(f->ram, g->ram, sizeof f->ram));
    CHECK(same_picture(f, g));
    /* the machine's time is the CPU's cycles at its clock (to within the
     * picosecond rounding of each run's end) */
    uint64_t ran = nes_cycles(f) - c0;
    GemuTime took = gemu_machine_time(f->core->machine) - t0;
    GemuTime want = gemu_clocks(f->pins.clock_hz, ran);
    CHECK(took + 1000 >= want && took <= want + 1000);
    /* the pin window's clock re-clocks the executor: half the clock, a
     * frame's cycles take twice the time */
    GemuTime t1 = gemu_machine_time(f->core->machine);
    uint64_t cy1 = nes_cycles(f);
    f->pins.clock_hz /= 2;
    nes_apply_pins(f);
    nes_run_frame(f);
    GemuTime slow = gemu_machine_time(f->core->machine) - t1;
    GemuTime at_half = gemu_clocks(f->pins.clock_hz, nes_cycles(f) - cy1);
    /* (within one cycle: the new clock starts from the machine's time,
     * which a run that ended on its target can have just passed) */
    GemuTime cycle = gemu_clocks(f->pins.clock_hz, 1);
    CHECK(slow + cycle + 1000 >= at_half && slow <= at_half + cycle + 1000);
    nes_core_destroy(f);
    nes_core_destroy(g);

    /* N5: the APU's samples reach the mixer's output unchanged and in order:
     * one console runs frames with the mixer's output captured, another is
     * stepped by hand and its APU's samples taken straight from its buffer
     * (what the console queued to the host before N5) */
    const char *tone = tone_file("CORE-T.NES");
    MosConfig ct = cfg_for(tone), cr = cfg_for(tone);
    ct.sound = cr.sound = MOS_SOUND_2A03;     /* the APU at its clock (a dummy host device) */
    NesState *A = make(&ct), *B = make(&cr);
    CHECK(A && B);
    nes_reset(A);
    nes_reset(B);
    cap = (float __huge *)gemu_huge_alloc(CAP_MAX * sizeof(float));
    float __huge *raw = (float __huge *)gemu_huge_alloc(CAP_MAX * sizeof(float));
    CHECK(cap && raw);
    cap_n = 0;
    gemu_mixer_set_output(A->core->machine, APU2A03_SAMPLE_RATE, 1, capture, NULL);
    for (int i = 0; i < 120; i++) nes_run_frame(A);
    uint32_t raw_n = 0;
    while (mos6502_insns(&B->cpu) < mos6502_insns(&A->cpu)) {
        nes_step_insn(B);
        nes_sync(B);
        uint32_t n = (uint32_t)B->apu.frame_n;
        if (raw_n + n > CAP_MAX) n = CAP_MAX - raw_n;
        for (uint32_t k = 0; k < n; k++) raw[raw_n + k] = B->apu.frame_buf[k];
        raw_n += n;
        B->apu.frame_n = 0;
    }
    CHECK(raw_n < CAP_MAX);
    CHECK(cap_n > 100UL * 700u && raw_n >= cap_n);
    /* the mixer's first run syncs to the machine's time and drops what came
     * before it: the capture is the raw samples from where it began */
    uint32_t skip = raw_n - cap_n, diff = 0, nonzero = 0;
    for (uint32_t i = 0; i < cap_n; i++) {
        diff += cap[i] != raw[skip + i];
        nonzero += cap[i] != 0.0f;
    }
    CHECK(diff == 0 && nonzero > cap_n / 4);
    gemu_huge_free((uint8_t __huge *)raw);
    gemu_huge_free((uint8_t __huge *)cap);
    cap = NULL;
    nes_core_destroy(A);
    nes_core_destroy(B);
    remove(tone);

    nes_core_destroy(s);

    /* the Family BASIC keyboard on the expansion port, scanned as NES 64
     * does ($05 reset, $04 column 0, $06 column 1, $04 the next row); the
     * controller stays in port 1 */
    MosConfig ck = cfg_for(nrom);
    ck.famicom_keyboard = true;
    NesState *k = make(&ck);
    CHECK(k && k->cfg->ports[0] == NES_DEVICE_CONTROLLER);
    nes_reset(k);
    k->kb_keys[0][0] = 0x04;                       /* RETURN: row 0, column 0, D2 */
    k->kb_keys[6][1] = 0x08;                       /* E: row 6, column 1, D3 */
    uint8_t rows[10][2];
    bus_io_w(k, 0x16, 0x05);
    for (int r = 0; r < 10; r++) {
        bus_io_w(k, 0x16, 0x04);
        rows[r][0] = bus_io_r(k, 0x17) & 0x1E;
        bus_io_w(k, 0x16, 0x06);
        rows[r][1] = bus_io_r(k, 0x17) & 0x1E;
    }
    CHECK(rows[0][0] == (0x1E & ~0x04) && rows[0][1] == 0x1E);
    CHECK(rows[6][1] == (0x1E & ~0x08) && rows[6][0] == 0x1E && rows[5][1] == 0x1E);
    CHECK(rows[9][0] == 0x1E && rows[9][1] == 0x1E);       /* past the last row: none */
    bus_io_w(k, 0x16, 0x00);                                /* disabled: 0, no keyboard */
    CHECK((bus_io_r(k, 0x17) & 0x1E) == 0);
    /* the scan position is state; without the keyboard nothing changes */
    bus_io_w(k, 0x16, 0x05);
    bus_io_w(k, 0x16, 0x06);
    bus_io_w(k, 0x16, 0x04);                                /* row 1 */
    CHECK(SAVE(k, "CORE-K.ST"));
    bus_io_w(k, 0x16, 0x05);
    CHECK(LOAD(k, "CORE-K.ST") && k->kb_row == 1 && k->kb_enabled);
    remove("CORE-K.ST");
    nes_core_destroy(k);

    /* the regions (nes_regions): CPU cycles over ten PPU frames with
     * rendering off (no dot dropped): 262 lines of 341 dots at three dots a
     * CPU cycle (NTSC), 312 lines at 3.2 (PAL), 312 lines at three (Dendy);
     * the PPU's VBlank line and odd-frame dot and the APU's tables follow.
     * Then a CPU chip in another region's board: its divider of that
     * board's crystal (21.477272 MHz / 16, 26.601712 MHz / 12) and its APU. */
    static const struct {
        bool pal, dendy; MosCpuType cpu; uint32_t hz; uint32_t dots10, num, den;
        int vblank; bool skip, apu_pal;
    } regions[] = {
        { false, false, MOS_CPU_2A03,    1789773uL, 10uL * 262u * 341u,  3, 1, 241, true,  false },
        { true,  false, MOS_CPU_2A07,    1662607uL, 10uL * 312u * 341u, 16, 5, 241, false, true  },
        { true,  true,  MOS_CPU_UA6527P, 1773447uL, 10uL * 312u * 341u,  3, 1, 291, false, false },
        { false, false, MOS_CPU_2A07,    1342330uL, 10uL * 262u * 341u,  4, 1, 241, true,  true  },
        { true,  false, MOS_CPU_2A03,    2216809uL, 10uL * 312u * 341u, 12, 5, 241, false, false },
    };
    for (size_t i = 0; i < sizeof regions / sizeof regions[0]; i++) {
        MosConfig cr2 = cfg_for(nrom);
        cr2.is_pal = regions[i].pal;
        cr2.is_dendy = regions[i].dendy;
        cr2.cpu = regions[i].cpu;
        NesState *r = make(&cr2);
        CHECK(r && r->pins.clock_hz == regions[i].hz);
        if (!r) continue;
        CHECK(r->ppu.vblank_line == regions[i].vblank && r->ppu.no_odd_skip == !regions[i].skip);
        CHECK(r->apu.pal == regions[i].apu_pal);
        nes_reset(r);
        while (r->ppu.frame < 2) nes_step_insn(r);
        nes_sync(r);
        uint64_t f0 = r->ppu.frame, c0 = nes_cycles(r);
        while (r->ppu.frame < f0 + 10) { nes_step_insn(r); nes_sync(r); }
        uint32_t want = regions[i].dots10 * regions[i].den / regions[i].num;
        uint32_t got = (uint32_t)(nes_cycles(r) - c0);   /* to within the instructions at each end */
        CHECK(got + 8 >= want && got <= want + 8);
        /* the APU's noise and DMC rates */
        apu2a03_write(&r->apu, 0x400E, 0x0F);
        apu2a03_write(&r->apu, 0x4010, 0x00);
        CHECK(r->apu.noise.period == (regions[i].apu_pal ? 3778 : 4068));
        CHECK(r->apu.dmc.period == (regions[i].apu_pal ? 398 : 428));
        nes_core_destroy(r);
    }

    nes_core_destroy(t);
    nes_core_destroy(u);

    /* GEMU16: the cycle count going round 2^32 (a 32-bit count, and a
     * count of its wraps) - mid-instruction, in a DMA, a frame's end - is
     * the same console as one that hasn't */
    MosConfig c7 = cfg_for(mmc3), c8 = cfg_for(mmc3);
    NesState *p = make(&c7), *q = make(&c8);
    CHECK(p && q);
    nes_reset(p);
    nes_reset(q);
    for (int i = 0; i < 3; i++) nes_run_frame(p);
    nes_sync(p);
    CHECK(SAVE(p, "CORE-A.ST") && LOAD(q, "CORE-A.ST"));
    uint64_t d = (0x100000000ULL - nes_cycles(q) - 20000u) & ~1ULL;   /* (even: the APU's get/put) */
    shift_cycles(q, d);
    CHECK(q->cpu.cycle_hi == 0 && q->cpu.cycle_count > 0xFFFFFFFFUL - 20001u);
    same = same_but_time(p, q, d);
    for (int i = 0; i < 4; i++) {
        for (int n = 0; n < 1500; n++) { nes_step_insn(p); nes_step_insn(q); }
        same &= same_but_time(p, q, d);
    }
    CHECK(q->cpu.cycle_hi == 1 && same);
    for (int i = 0; i < 5; i++) {
        nes_run_frame(p);
        nes_run_frame(q);
    }
    CHECK(same_but_time(p, q, d));
    nes_core_destroy(q);
    nes_core_destroy(p);

    remove("CORE-A.ST");
    remove("CORE-B.ST");
    remove(mmc3);
    remove(nrom);
}

static void win_done(void) {
    fflush(stdout);
    ExitWindows(0, 0);
}

int PASCAL WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    (void)inst; (void)prev; (void)cmd; (void)show;
    if (!freopen("OUT.TXT", "w", stdout)) return 1;
    atexit(win_done);
    gemu_console_tap(con_lines, NULL);
    nes_script();
    CHECK(at_line == N_GOLDEN);
    core_checks();
    printf("nes_core: %u checks passed\n", checks);
    return 0;
}
