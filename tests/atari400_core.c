/*
 * The Atari 400/800, 16-bit, against GEMU itself (df4cd18, 64-bit Linux):
 * atari400_golden.inc is what GEMU reports for the runs and monitor session
 * of atari400_script.inc - the CPU, all the RAM, ANTIC's picture, POKEY,
 * the PIA, the Axlon banks, the disk and Maxflash cartridges, on the
 * stand-in OS, and what the monitor says.  Then GEMU's own checks of the
 * core machine (tests/atari400_core.c there: save states - in files here,
 * as with Axlon's banks a state is over 1 MB - the scheduler's frames, the
 * screen, settings refused), and the cycle count going round 2^32.  A
 * Windows program (the Axlon banks are a megabyte): it writes OUT.TXT and
 * ends Windows (tests/run_win.sh).
 */
#include "gemu/video_win16.h"           /* (windows.h, first) */
#include "../hardware/machine/mos/machine_atari400.c"
#include <stdarg.h>

/* ── The parts of GEMU it's built without ────────────────────────────────── */
#include "mon_stubs.inc"
void gemu_exit(int code) { exit(code); }
uint32_t gemu_host_ms(void) { return 0; }
void     gemu_sleep_ms(unsigned ms) { (void)ms; }
GemuDisplay *gemu_display_create(GemuDisplayType t, const GemuDisplayConfig *c) { (void)t; (void)c; return NULL; }
void     gemu_display_destroy(GemuDisplay *d) { (void)d; }
void     gemu_display_render_indexed_rows(GemuDisplay *d, const uint8_t *const *rows,
                                          const uint32_t *pal, unsigned mask, int w, int h)
    { (void)d; (void)rows; (void)pal; (void)mask; (void)w; (void)h; }
uint32_t gemu_display_poll(GemuDisplay *d) { (void)d; return 0; }
uint32_t gemu_display_last_pressed(const GemuDisplay *d) { (void)d; return 0; }
uint32_t gemu_display_pop_raw_key(GemuDisplay *d) { (void)d; return 0; }
bool     gemu_display_is_key_held(GemuDisplay *d, const char *name) { (void)d; (void)name; return false; }
void     gemu_display_wait(GemuDisplay *d) { (void)d; }
bool     gemu_display_should_quit(const GemuDisplay *d) { (void)d; return true; }
bool     gemu_display_reset_requested(const GemuDisplay *d) { (void)d; return false; }
void     gemu_display_clear_flags(GemuDisplay *d) { (void)d; }
void     gemu_display_set_show_menubar(bool on) { (void)on; }
void     gemu_display_set_frame_skip(bool on) { (void)on; }
void     gemu_set_vm_name(const char *name) { (void)name; }

typedef char far_16_bit_build[sizeof(int) == 2 && sizeof(void *) == 4 ? 1 : -1];

static unsigned checks;
#define CHECK(expr) do { checks++; if (!(expr)) { \
    printf("FAILED: %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

static const char *const golden[] = {
#include "atari400_golden.inc"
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

#define A4_CYCLES(s)    mos6502_cycles(&(s)->cpu)
#define A4_INSNS(s)     mos6502_insns(&(s)->cpu)
#define A4_RAM(s, a)    A400_RAM(s, a)
#define A4_PX(s, x, y)  ((s)->antic.rows[y][x])
#define A4_AXLON(s, i)  ((s)->axlon_ram[i])
#define A4_DISPLAY      GEMU_DISPLAY_WIN16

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

#include "atari400_script.inc"

/* ── GEMU's checks of the core machine ───────────────────────────────────── */

static const char *os_path = "CORE-OS.ROM", *cart_path = "CORE-C.ROM", *atr_path = "CORE-D.ATR";

static MosConfig cfg_for(bool cart, bool axlon) {
    MosConfig c;
    memset(&c, 0, sizeof c);
    c.machine = MOS_MACHINE_ATARI400;
    c.cpu = MOS_CPU_6502;
    c.display_type = GEMU_DISPLAY_WIN16;
    c.mem_size = 0x4000;
    c.roms[0].path = os_path;
    c.roms[0].addr = 0xD800;
    c.n_roms = 1;
    c.cart_path = cart ? cart_path : NULL;
    c.atari810 = true;
    c.fda_path = atr_path;
    c.axlon1056 = axlon;
    c.generic_keyboard = true;
    return c;
}

static Atari400State *make(const MosConfig *c) {
    Atari400State *s;
    QUIET(s = atari400_create(c));
    return s;
}

static void steps(Atari400State *s, long n) {
    for (long i = 0; i < n; i++) a400_insn(s);
}

/* The same state saved: files (with Axlon's banks a state is over 1 MB:
 * GEMU's checks save it in memory) */
static bool same_files(const char *p, const char *q) {
    long np, nq;
    uint32_t cp = a4_crc(p, &np, false), cq = a4_crc(q, &nq, false);
    return np > 0 && np == nq && cp == cq;
}
#define SAVE(s, path) gemu_machine_save_file((s)->core->machine, path)
#define LOAD(s, path) gemu_machine_load_file((s)->core->machine, path)

static bool same_ram(const Atari400State *a, const Atari400State *b) {
    for (unsigned k = 0; k < ATARI400_RAM_MAX / 1024u; k++)
        if (memcmp(a->ram_kb[k], b->ram_kb[k], 1024)) return false;
    return true;
}

static bool same_picture(const Atari400State *a, const Atari400State *b) {
    for (int y = 0; y < ANTIC_FB_H; y++)
        if (memcmp(a->antic.rows[y], b->antic.rows[y], ANTIC_FB_W)) return false;
    return true;
}

static bool same_axlon(const Atari400State *a, const Atari400State *b) {
    if (!a->axlon_ram) return true;
    for (uint32_t at = 0; at < (uint32_t)A400_AXLON_EXT_BANKS * A400_AXLON_BANK_SIZE; at += 0x4000u)
        if (memcmp((const uint8_t *)(a->axlon_ram + at), (const uint8_t *)(b->axlon_ram + at), 0x4000u))
            return false;
    return true;
}

static bool same_machine(const Atari400State *a, const Atari400State *b) {
    return a->cpu.PC == b->cpu.PC && a->cpu.A == b->cpu.A && a->cpu.X == b->cpu.X &&
           a->cpu.Y == b->cpu.Y && a->cpu.SP == b->cpu.SP && a->cpu.P == b->cpu.P &&
           mos6502_cycles(&a->cpu) == mos6502_cycles(&b->cpu) && same_ram(a, b) &&
           !memcmp(&a->pokey, &b->pokey, sizeof a->pokey) &&
           a->antic.nmien == b->antic.nmien && a->antic.dlist == b->antic.dlist &&
           same_picture(a, b) && a->axlon_bank == b->axlon_bank && a->cart_bank == b->cart_bank &&
           same_axlon(a, b);
}

/* What only the machine's time tells apart: the same machine d cycles on */
static bool same_but_time(const Atari400State *a, const Atari400State *b, uint64_t d) {
    return a->cpu.PC == b->cpu.PC && a->cpu.A == b->cpu.A && a->cpu.X == b->cpu.X &&
           a->cpu.Y == b->cpu.Y && a->cpu.SP == b->cpu.SP && a->cpu.P == b->cpu.P &&
           mos6502_cycles(&b->cpu) - mos6502_cycles(&a->cpu) == d &&
           b->frame_start - a->frame_start == d && a->line == b->line && a->frame == b->frame &&
           same_ram(a, b) && !memcmp(&a->pokey, &b->pokey, sizeof a->pokey) &&
           same_picture(a, b) && a->cart_bank == b->cart_bank;
}

static void core_checks(void) {
    a4_write(os_path, a400_standin_os, sizeof a400_standin_os);
    a4_write(cart_path, a400_standin_cart, sizeof a400_standin_cart);
    a4_write_atr(atr_path);
    MosConfig c1 = cfg_for(true, true), c2 = cfg_for(true, true), c3 = cfg_for(false, true),
              c4 = cfg_for(true, false);

    Atari400State *s = make(&c1);
    CHECK(s && s->core && s->core->machine && s->core->axlon && s->core->fdd);
    steps(s, 200000L);
    antic_render_frame(&s->antic);
    /* the OS ran: the cartridge's line, Axlon's markers, the SIO read */
    CHECK(A400_RAM(s, 0x2000 + 40) == 0x30 && A400_RAM(s, 0x2000 + 86) == 0x5C);
    CHECK(A400_RAM(s, 0x2050) == 0x11 && A400_RAM(s, 0x2051) == 0xA5 && A400_RAM(s, 0x2052) == 0x5A);
    CHECK(A400_RAM(s, 0x2054) == 0x01 && A400_RAM(s, 0x2000 + 120) == 1);

    /* save, run on, load: back where it was; save again: the same bytes */
    CHECK(SAVE(s, "CORE-A.ST"));
    uint64_t cyc = mos6502_cycles(&s->cpu);
    uint8_t bank = s->axlon_bank;
    s->antic.colbk ^= 0x0E;
    steps(s, 30000L);
    antic_render_frame(&s->antic);
    CHECK(mos6502_cycles(&s->cpu) != cyc);
    CHECK(LOAD(s, "CORE-A.ST"));
    CHECK(mos6502_cycles(&s->cpu) == cyc && s->axlon_bank == bank);
    CHECK(SAVE(s, "CORE-B.ST"));
    CHECK(same_files("CORE-A.ST", "CORE-B.ST"));

    /* another machine with the same cartridge and Axlon: loads it and runs
     * on exactly as the first */
    Atari400State *t = make(&c2);
    CHECK(t);
    steps(t, 777);
    t->axlon_ram[12345] = 0x77;
    CHECK(LOAD(t, "CORE-A.ST"));
    CHECK(same_machine(s, t));
    steps(s, 100000L);
    steps(t, 100000L);
    CHECK(same_machine(s, t));

    /* no cartridge, or no Axlon: refused, untouched */
    Atari400State *u = make(&c3);
    CHECK(u);
    steps(u, 500);
    uint64_t ucyc = mos6502_cycles(&u->cpu);
    CHECK(!LOAD(u, "CORE-A.ST"));
    CHECK(strstr(gemu_machine_error(u->core->machine), "cartridge"));
    CHECK(mos6502_cycles(&u->cpu) == ucyc);
    Atari400State *v = make(&c4);
    CHECK(v && !v->core->axlon);
    CHECK(!LOAD(v, "CORE-A.ST"));
    remove("CORE-A.ST");
    remove("CORE-B.ST");

    /* T3: frames through the scheduler are the instructions a second
     * machine steps by hand; the machine's time is the CPU's cycles at its
     * clock; a frame is 262 lines of 114 cycles */
    MosConfig c5 = cfg_for(true, false), c6 = cfg_for(true, false);
    Atari400State *f = make(&c5), *g = make(&c6);
    CHECK(f && g);
    GemuTime t0 = gemu_machine_time(f->core->machine);
    uint64_t c0 = mos6502_cycles(&f->cpu), fr0 = f->frame;
    uint32_t sf0 = gemu_screen_frame_number(a400_screen(f));
    for (int i = 0; i < 100; i++) a400_run_frame(f);
    CHECK(f->frame == fr0 + 100 && !f->core->stopped && f->line == 0);
    /* T4: ANTIC's screen began each of those frames, and shows its picture */
    CHECK(gemu_screen_frame_number(a400_screen(f)) == sf0 + 100);
    const GemuBitmap *bmp = gemu_screen_render(a400_screen(f));
    CHECK(bmp->width == ANTIC_FB_W && bmp->height == ANTIC_FB_H);
    bool same = true;
    for (int y = 0; y < ANTIC_FB_H; y++)
        same &= !memcmp(bmp->rows[y], f->antic.rows[y], ANTIC_FB_W);
    CHECK(same && bmp->pal == antic_palette_rgb);
    int vpos = gemu_screen_vpos(a400_screen(f));
    CHECK(vpos >= 0 && vpos < f->antic.lines_total);
    CHECK(A400_RAM(f, 0x80) >= 99);                      /* the stand-in OS's VBI count */
    while (mos6502_insns(&g->cpu) < mos6502_insns(&f->cpu)) a400_insn(g);
    CHECK(mos6502_cycles(&g->cpu) == mos6502_cycles(&f->cpu) && g->cpu.PC == f->cpu.PC &&
          g->frame == f->frame);
    CHECK(same_machine(f, g));
    uint64_t ran = mos6502_cycles(&f->cpu) - c0;
    GemuTime took = gemu_machine_time(f->core->machine) - t0;
    GemuTime want = gemu_clocks((uint32_t)ATARI400_CPU_HZ_NTSC, ran);
    CHECK(took + 1000 >= want && took <= want + 1000);
    CHECK(ran >= 100UL * 262u * 114u && ran < 100UL * 262u * 114u + 300u);
    /* a pause stops the run after an instruction, mid-frame; the beam is
     * where stepping the same instructions puts it (the next run carries on
     * from there, not from line 0) */
    uint64_t fr1 = f->frame;
    for (int i = 0; i < 40; i++) a400_insn(f);
    gemu_monitor_pause(f->monitor);
    a400_run_frame(f);
    CHECK(f->core->stopped && f->frame == fr1 && f->line > 0);
    while (mos6502_insns(&g->cpu) < mos6502_insns(&f->cpu)) a400_insn(g);
    CHECK(g->line == f->line && g->frame_start == f->frame_start && same_machine(f, g));
    /* a watchpoint stops the run after the CPU's access, mid-frame: the
     * stand-in OS's VBI counts frames at $80 (and its main loop reads it) */
    CHECK(gemu_monitor_enqueue_command(f->monitor, "watch 80"));
    CHECK(gemu_monitor_enqueue_command(f->monitor, "cont"));
    while (gemu_monitor_poll(f->monitor) != GEMU_MON_NONE) {}
    CHECK(!gemu_monitor_is_paused(f->monitor));
    fr1 = f->frame;
    a400_run_frame(f);
    CHECK(f->core->stopped && gemu_monitor_is_paused(f->monitor) && f->frame == fr1);
    CHECK(gemu_monitor_enqueue_command(f->monitor, "delete"));
    CHECK(gemu_monitor_enqueue_command(f->monitor, "wwatch 80"));
    CHECK(gemu_monitor_enqueue_command(f->monitor, "cont"));
    while (gemu_monitor_poll(f->monitor) != GEMU_MON_NONE) {}
    uint8_t vbi0 = A400_RAM(f, 0x80);
    a400_run_frame(f);
    CHECK(f->core->stopped && gemu_monitor_is_paused(f->monitor));
    CHECK(A400_RAM(f, 0x80) == (uint8_t)(vbi0 + 1) && f->line == ANTIC_VBI_LINE);
    CHECK(gemu_monitor_enqueue_command(f->monitor, "delete"));
    CHECK(gemu_monitor_enqueue_command(f->monitor, "cont"));
    while (gemu_monitor_poll(f->monitor) != GEMU_MON_NONE) {}
    fr1 = f->frame;
    a400_run_frame(f);
    CHECK(!f->core->stopped && f->frame == fr1 + 1);
    atari400_destroy(g);
    atari400_destroy(f);

    /* T7: the 400 has no settings: any is refused */
    MosConfig cb = cfg_for(false, false);
    cb.machine_opts = "frame_irq";
    CHECK(!make(&cb));

    atari400_destroy(v);
    atari400_destroy(u);
    atari400_destroy(t);
    atari400_destroy(s);

    /* GEMU16: the cycle count going round 2^32 (a 32-bit count, and a
     * count of its wraps) - in a WSYNC, the SIO trap, a line's end - is the
     * same machine as one that hasn't */
    MosConfig c7 = cfg_for(true, false), c8 = cfg_for(true, false);
    Atari400State *p = make(&c7), *q = make(&c8);
    CHECK(p && q);
    for (int i = 0; i < 3; i++) a400_run_frame(p);
    CHECK(SAVE(p, "CORE-A.ST") && LOAD(q, "CORE-A.ST"));
    remove("CORE-A.ST");
    uint64_t d = 0x100000000ULL - mos6502_cycles(&q->cpu) - 20000u;
    uint64_t qc = mos6502_cycles(&q->cpu) + d;
    q->cpu.cycle_count = (uint32_t)qc;
    q->cpu.cycle_hi = (uint32_t)(qc >> 32);
    q->frame_start += d;
    CHECK(q->cpu.cycle_count == 0xFFFFFFFFUL - 19999u && q->cpu.cycle_hi == 0);
    same = true;
    for (int i = 0; i < 4; i++) {
        steps(p, 3000L);
        steps(q, 3000L);
        same &= same_but_time(p, q, d);
    }
    CHECK(q->cpu.cycle_hi == 1 && same);
    for (int i = 0; i < 5; i++) {
        a400_run_frame(p);
        a400_run_frame(q);
    }
    CHECK(same_but_time(p, q, d));
    atari400_destroy(q);
    atari400_destroy(p);

    remove(os_path);
    remove(cart_path);
    remove(atr_path);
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
    atari400_script();
    CHECK(at_line == N_GOLDEN);
    core_checks();
    printf("atari400_core: %u checks passed\n", checks);
    return 0;
}
