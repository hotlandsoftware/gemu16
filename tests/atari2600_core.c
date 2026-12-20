/*
 * The Atari 2600, 16-bit, against GEMU itself (df4cd18, 64-bit Linux):
 * atari2600_golden.inc is what GEMU reports for the runs and monitor
 * session of atari2600_script.inc - the CPU, RIOT, TIA, sound, cartridge
 * and picture each few frames on three test cartridges, and what the
 * monitor says.  Then GEMU's own checks of the core machine
 * (tests/atari2600_core.c there: save states - in files here, as 100K is
 * more than a segment holds - the scheduler's frames, the
 * screen, the mixer's sound, savevm/loadvm, the switches as settings), and
 * the cycle count going round 2^32.  A Windows program: three consoles
 * (each with the TIA's two 50K frames) and the program don't fit in DOS's
 * 640K; it writes OUT.TXT and ends Windows (tests/run_win.sh).
 */
#include "gemu/video_win16.h"           /* (windows.h, first) */
#include "gemu/audio_out.h"
#include "../hardware/machine/mos/machine_atari2600.c"
#include <math.h>
#include <stdarg.h>

/* ── The parts of GEMU it's built without ────────────────────────────────── */
#include "mon_stubs.inc"
void gemu_exit(int code) { exit(code); }
uint32_t gemu_host_ms(void) { return 0; }
void     gemu_sleep_ms(unsigned ms) { (void)ms; }
GemuDisplay *gemu_display_create(GemuDisplayType t, const GemuDisplayConfig *c) { (void)t; (void)c; return NULL; }
void     gemu_display_destroy(GemuDisplay *d) { (void)d; }
void     gemu_display_set_input(GemuDisplay *d, const GemuDisplayConfig *c) { (void)d; (void)c; }
void     gemu_display_render_indexed_rows(GemuDisplay *d, const uint8_t *const *rows,
                                          const uint32_t *pal, unsigned mask, int w, int h)
    { (void)d; (void)rows; (void)pal; (void)mask; (void)w; (void)h; }
void     gemu_display_render_head_rows(GemuDisplay *d, int head, const uint8_t *const *rows,
                                       const uint32_t *pal, unsigned mask, int w, int h)
    { (void)d; (void)head; (void)rows; (void)pal; (void)mask; (void)w; (void)h; }
void     gemu_display_set_heads(GemuDisplay *d, const GemuDisplayHead *h, int n) { (void)d; (void)h; (void)n; }
int      gemu_display_head(const GemuDisplay *d) { (void)d; return 0; }
void     gemu_display_select_head(GemuDisplay *d, int head) { (void)d; (void)head; }
bool     gemu_display_head_shown(const GemuDisplay *d, int head) { (void)d; (void)head; return false; }
void     gemu_display_add_debug_item(GemuDisplay *d, const char *label, void (*fn)(void *), void *ud)
    { (void)d; (void)label; (void)fn; (void)ud; }
uint32_t gemu_display_poll(GemuDisplay *d) { (void)d; return 0; }
void     gemu_display_wait(GemuDisplay *d) { (void)d; }
bool     gemu_display_should_quit(const GemuDisplay *d) { (void)d; return true; }
bool     gemu_display_reset_requested(const GemuDisplay *d) { (void)d; return false; }
void     gemu_display_clear_flags(GemuDisplay *d) { (void)d; }
GemuPointerState gemu_display_get_pointer(const GemuDisplay *d) {
    GemuPointerState p;
    (void)d;
    memset(&p, 0, sizeof p);
    p.x = p.y = -1;
    return p;
}
void     gemu_display_set_show_menubar(bool on) { (void)on; }
void     gemu_display_set_frame_skip(bool on) { (void)on; }
void     gemu_set_vm_name(const char *name) { (void)name; }
/* The host's audio: open, taking what it's given */
static int a26_dev;
GemuAudioOut *gemu_audio_open(const char *who, int32_t rate) {
    (void)who;
    return rate == TIA_SOUND_RATE ? (GemuAudioOut *)&a26_dev : NULL;
}
void     gemu_audio_queue(GemuAudioOut *a, const float *samples, size_t n) { (void)a; (void)samples; (void)n; }
uint32_t gemu_audio_queued(const GemuAudioOut *a) { (void)a; return 0; }
void     gemu_audio_close(GemuAudioOut *a) { (void)a; }

typedef char far_16_bit_build[sizeof(int) == 2 && sizeof(void *) == 4 ? 1 : -1];

static unsigned checks;
#define CHECK(expr) do { checks++; if (!(expr)) { \
    printf("FAILED: %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

static const char *const golden[] = {
#include "atari2600_golden.inc"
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

#define A26_CYCLES(s)    mos6502_cycles(&(s)->cpu)
#define A26_INSNS(s)     mos6502_insns(&(s)->cpu)
#define A26_RGB(s, x, y) ((s)->ipal[(s)->px[y][x]] & 0xFFFFFFUL)
#define A26_DISPLAY      GEMU_DISPLAY_WIN16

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

#include "atari2600_script.inc"

/* ── GEMU's checks of the core machine ───────────────────────────────────── */

static MosConfig cfg_for(const char *cart) {
    MosConfig c;
    memset(&c, 0, sizeof c);
    c.machine = MOS_MACHINE_ATARI2600;
    c.cpu = MOS_CPU_6507;
    c.display_type = GEMU_DISPLAY_WIN16;
    c.sound = MOS_SOUND_NONE;
    c.cart_path = cart;
    c.a2600_ports[0] = A2600_CTRL_CX40;
    c.a2600_ports[1] = A2600_CTRL_NONE;
    return c;
}

static Atari2600State *make(const MosConfig *c) {
    Atari2600State *s;
    QUIET(s = atari2600_create(c));
    return s;
}

static void steps(Atari2600State *s, long n) {
    for (long i = 0; i < n; i++) {
        a26_bus_step(s);
        if (s->tia.frame_ready) a26_end_frame(s);
    }
    a26_bus_sync(s);
}

/* The same state saved: files (a 2600's state is 100K, more than a
 * segment holds: GEMU's checks save it in memory) */
static bool same_files(const char *p, const char *q) {
    long np, nq;
    uint32_t cp = a26_crc(p, &np, false), cq = a26_crc(q, &nq, false);
    return np > 0 && np == nq && cp == cq;
}
#define SAVE(s, path) gemu_machine_save_file((s)->core->machine, path)
#define LOAD(s, path) gemu_machine_load_file((s)->core->machine, path)

static bool same_picture(const Atari2600State *a, const Atari2600State *b) {
    for (int y = 0; y < A2600_FB_H; y++)
        if (memcmp(a->px[y], b->px[y], A2600_FB_W)) return false;
    return !memcmp(a->ipal, b->ipal, sizeof a->ipal);
}

static bool same_tia_frames(const Tia *a, const Tia *b) {
    for (int f = 0; f < 2; f++)
        for (int y = 0; y < TIA_MAX_LINES; y++)
            if (memcmp(a->fb[f][y], b->fb[f][y], TIA_WIDTH)) return false;
    return true;
}

/* Everything a run shows: CPU, RAM, the TIA's frame and beam, the cart */
static bool same_console(const Atari2600State *a, const Atari2600State *b) {
    return a->cpu.PC == b->cpu.PC && a->cpu.A == b->cpu.A && a->cpu.X == b->cpu.X &&
           a->cpu.Y == b->cpu.Y && a->cpu.SP == b->cpu.SP && a->cpu.P == b->cpu.P &&
           a26_cycles(a) == a26_cycles(b) &&
           !memcmp(a->riot.ram, b->riot.ram, sizeof a->riot.ram) &&
           a->tia.clock == b->tia.clock && a->tia.frame_count == b->tia.frame_count &&
           same_tia_frames(&a->tia, &b->tia) &&
           !memcmp(&a->tia.sound.ch, &b->tia.sound.ch, sizeof a->tia.sound.ch) &&
           !memcmp(a->cart.bank, b->cart.bank, sizeof a->cart.bank) &&
           same_picture(a, b);
}

/* What only the machine's time tells apart: the same console d cycles on */
static bool same_but_time(const Atari2600State *a, const Atari2600State *b, uint64_t d) {
    return a->cpu.PC == b->cpu.PC && a->cpu.A == b->cpu.A && a->cpu.X == b->cpu.X &&
           a->cpu.Y == b->cpu.Y && a->cpu.SP == b->cpu.SP && a->cpu.P == b->cpu.P &&
           a26_cycles(b) - a26_cycles(a) == d && b->tia.clock - a->tia.clock == d * 3u &&
           !memcmp(a->riot.ram, b->riot.ram, sizeof a->riot.ram) &&
           a->riot.timer_value == b->riot.timer_value &&
           a->tia.frame_count == b->tia.frame_count && a->tia.scanline == b->tia.scanline &&
           a->tia.hctr == b->tia.hctr && same_tia_frames(&a->tia, &b->tia) &&
           !memcmp(&a->tia.sound.ch, &b->tia.sound.ch, sizeof a->tia.sound.ch) &&
           !memcmp(a->cart.bank, b->cart.bank, sizeof a->cart.bank) &&
           !memcmp(a->cart.ram, b->cart.ram, 128) && same_picture(a, b);
}

/* t: d cycles later, every time it keeps moved on with it */
static void move_time(Atari2600State *t, uint64_t d) {
    uint64_t c = a26_cycles(t) + d;
    t->cpu.cycle_count = (uint32_t)c;
    t->cpu.cycle_hi = (uint32_t)(c >> 32);
    a26_cycles_done(t);
    t->tia.clock += d * 3u;
    t->tia.pot_start += d * 3u;
    t->tia.sound_clock += d * 3u;
    for (int i = 0; i < TIA_DELAY_QUEUE; i++) t->tia.dq[i].when += d * 3u;
    t->riot.timer_start += d;
    t->riot.flag_cleared += d;
    t->frame_start_cycle += d;
}

static float *cap;
static unsigned cap_n, cap_cap;
static void capture(void *ud, const float *samples, size_t frames) {
    (void)ud;
    for (size_t i = 0; i < frames && cap_n < cap_cap; i++) cap[cap_n++] = samples[i];
}

/* GEMU's checks of the separated parts (7604727): the cartridge's schemes
 * through their table, the controllers through theirs, WSYNC's cycles, the
 * Supercharger's RAM hooks.  (8.3 names, and GEMU's ".f8sc" an image its
 * detection makes F8 with the Superchip.) */

/* A cartridge image of size bytes, byte i = pattern(i) */
static const char *make_cart(const char *name, unsigned size, uint8_t (*pattern)(unsigned)) {
    unsigned char *img = malloc(size);
    CHECK(img);
    for (unsigned i = 0; i < size; i++) img[i] = pattern(i);
    a26_write(name, img, size);
    free(img);
    return name;
}
static uint8_t pat_low(unsigned i) { return (uint8_t)(i * 13u + (i >> 12)); }
/* each 4K bank's first 256 bytes equal (the Superchip's RAM) */
static uint8_t pat_sc(unsigned i) { return (i & 0xF00u) ? pat_low(i) : 0; }

/* The Supercharger's BIOS hotspot loads into its own console's RAM, with
 * another console made after it (its RAM hooks are the cartridge's, not
 * the last console's). */
static void supercharger_checks(void) {
    unsigned n = 8448u * 2u;
    unsigned char *img = calloc(1, n);
    CHECK(img);
    for (unsigned l = 0; l < 2; l++) {
        unsigned char *h = img + l * 8448u + 8192u;
        h[0] = 0x34; h[1] = 0xF2; h[2] = 0x0D;   /* start $F234, bank configuration */
        h[3] = 1; h[5] = (unsigned char)l;       /* one page, load number l */
        unsigned char sum = 0;
        for (int i = 0; i < 8; i++) if (i != 4) sum = (unsigned char)(sum + h[i]);
        h[4] = (unsigned char)(0x55 - sum);      /* the header checksum */
    }
    a26_write("CORE-AR.AR", img, n);
    free(img);
    MosConfig c1 = cfg_for("CORE-AR.AR"), c2 = cfg_for("CORE-AR.AR");
    Atari2600State *a = make(&c1), *b = make(&c2);
    CHECK(a && b && a->cart.type == A26_CART_AR && b->cart.type == A26_CART_AR);
    a->riot.ram[0x00] = 1;                       /* $80: load 1 */
    b->riot.ram[0x7E] = b->riot.ram[0x7F] = 0x99;
    QUIET(a26_cart_read(&a->cart, 0x1850, 0, a26_cycles(a)));
    CHECK(a->riot.ram[0x7E] == 0x34 && a->riot.ram[0x7F] == 0xF2 && a->riot.ram[0x00] == 0x0D);
    CHECK(b->riot.ram[0x7E] == 0x99 && b->riot.ram[0x7F] == 0x99);
    atari2600_destroy(b);
    atari2600_destroy(a);
    remove("CORE-AR.AR");
}

/* Fast paths as the schemes have them; the DPC's registers peeked without
 * clocking them. */
static void scheme_checks(void) {
    static const struct { const char *name; unsigned size; uint8_t (*pat)(unsigned); A26FastKind fast; } t[] = {
        { "CORE-S.4K", 4096, pat_low, A26_FAST_PLAIN }, { "CORE-S.2K", 2048, pat_low, A26_FAST_PLAIN },
        { "CORE-S.F8", 8192, pat_low, A26_FAST_BANKED }, { "CORE-SC.A26", 8192, pat_sc, A26_FAST_NONE },
        { "CORE-S.E0", 8192, pat_low, A26_FAST_NONE }, { "CORE-S.DPC", 10240, pat_low, A26_FAST_NONE },
    };
    static A2600Cart c;              /* (35 KB: not on the program's small stack) */
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        bool ok;
        memset(&c, 0, sizeof c);
        c.cpu_hz = 1193182.0;
        QUIET(ok = a26_cart_load(&c, make_cart(t[i].name, t[i].size, t[i].pat)));
        CHECK(ok);
        CHECK(a26_cart_fast_kind(&c) == t[i].fast);
        if (t[i].pat == pat_sc) CHECK(c.type == A26_CART_F8 && c.sc);
        if (t[i].fast == A26_FAST_BANKED) {
            a26_cart_read(&c, 0x1FF8, 0, 0);        /* bank 0 */
            CHECK(a26_cart_fast_rom(&c) == (const uint8_t *)c.rom &&
                  a26_cart_peek(&c, 0x1123) == c.rom[0x123]);
        }
        if (c.type == A26_CART_DPC) {
            A26Dpc before = c.dpc;
            uint8_t r = a26_cart_peek(&c, 0x1000);   /* RANDOM */
            CHECK(r == c.dpc.random && a26_cart_peek(&c, 0x1000) == r);
            a26_cart_peek(&c, 0x1008);               /* a display fetcher */
            CHECK(!memcmp(&before, &c.dpc, sizeof before));
        }
        a26_cart_free(&c);
        remove(t[i].name);
    }
}

/* The controllers through their table: the RIOT's port A lines and the
 * TIA's inputs for a joystick on the left and paddles on the right. */
static void controller_checks(void) {
    CHECK(a26_controller_by_name("cx30") == A2600_CTRL_CX30 &&
          a26_controller_by_name("cx10") == A2600_CTRL_CX10 &&
          a26_controller_by_name("joystick") == A2600_CTRL_NONE);
    MosConfig c = cfg_for(NULL);
    c.a2600_ports[1] = A2600_CTRL_CX30;
    Atari2600State *s = make(&c);
    CHECK(s);
    CHECK(a26_read_pa(s) == 0xFF);
    s->held = GEMU_ACTION(A26_ACT_P1_UP) | GEMU_ACTION(A26_ACT_P1_RIGHT) | GEMU_ACTION(A26_ACT_P1_FIRE);
    a26_input_frame(s);
    /* left: up (bit 4) and right (bit 7); right jack: P1 turns its first
     * paddle, whose button is pin 4 (bit 3) */
    CHECK(a26_read_pa(s) == (uint8_t)~(0x10u | 0x80u | 0x08u));
    CHECK(s->tia.fire[0] && !s->tia.fire[1]);
    CHECK(s->tia.pot_charge[0] == UINT32_MAX && s->tia.pot_charge[1] == UINT32_MAX &&
          s->tia.pot_charge[2] != UINT32_MAX && s->tia.pot_charge[3] != UINT32_MAX);
    /* the right paddle turned (P1's right: clockwise) charges faster */
    uint32_t before = s->tia.pot_charge[2];
    a26_input_frame(s);
    CHECK(s->tia.pot_charge[2] < before);
    atari2600_destroy(s);
}

/* WSYNC: the CPU cycles to the next line's start from each colour clock. */
static void wsync_checks(void) {
    Tia *t = calloc(1, sizeof *t);   /* (off the program's small stack) */
    static const struct { int hctr; uint32_t cycles; } w[] = {
        { 0, 0 }, { 1, 76 }, { 3, 75 }, { 226, 1 }, { 227, 1 }, { 225, 1 }, { 224, 2 },
    };
    CHECK(t);
    for (unsigned i = 0; i < sizeof w / sizeof w[0]; i++) {
        t->hctr = w[i].hctr;
        CHECK(tia_wsync_cycles(t) == w[i].cycles);
    }
    free(t);
}

static void core_checks(void) {
    a26_write("CORE-F8.A26", a2600_test_f8, sizeof a2600_test_f8);
    a26_write("CORE-4K.A26", a2600_test_4k, sizeof a2600_test_4k);
    a26_write("CORE-F6.A26", a2600_test_f6sc, sizeof a2600_test_f6sc);
    MosConfig c1 = cfg_for("CORE-F8.A26"), c2 = cfg_for("CORE-F8.A26"), c3 = cfg_for("CORE-4K.A26");

    Atari2600State *s = make(&c1);
    CHECK(s && s->core && s->core->machine);
    CHECK(s->cart.type == A26_CART_F8);
    steps(s, 300000L);
    CHECK(s->riot.ram[0] != 0 && s->tia.frame_count > 10);
    /* the monitor's view is the bus's peeks: the chips as the 6507 decodes
     * them (A12 the cartridge, A7 = 0 the TIA, A9 the RIOT's RAM or ports),
     * mirrors included; writes reach the RIOT's RAM only */
    bool same_view = true;
    for (uint16_t addr = 0; addr < 0x2000u; addr++) {
        uint8_t v = 0, want;
        if (addr & 0x1000u)        want = a26_cart_peek(&s->cart, addr);
        else if (!(addr & 0x80u))  want = tia_peek(&s->tia, addr);
        else if (!(addr & 0x200u)) want = s->riot.ram[addr & 0x7Fu];
        else                       want = m6532_peek(&s->riot, addr, a26_cycles(s));
        same_view &= a26_mon_read(s, addr, &v) && v == want && a26_peek(s, addr) == want;
    }
    CHECK(same_view);
    uint8_t keep = s->riot.ram[0x7F];
    CHECK(a26_mon_write(s, 0x01FF, 0x5A) && s->riot.ram[0x7F] == 0x5A);   /* the stack's mirror */
    s->riot.ram[0x7F] = keep;
    CHECK(!a26_mon_write(s, 0x0002, 0) && !a26_mon_write(s, 0x0280, 0) && !a26_mon_write(s, 0x1000, 0));

    /* save, run on, load: back where it was; save again: the same bytes */
    CHECK(SAVE(s, "CORE-A.ST"));
    uint64_t cyc = a26_cycles(s), frames = s->tia.frame_count;
    uint8_t ram0 = s->riot.ram[0];
    steps(s, 50000L);
    CHECK(a26_cycles(s) != cyc && s->riot.ram[0] != ram0);
    CHECK(LOAD(s, "CORE-A.ST"));
    CHECK(a26_cycles(s) == cyc && s->tia.frame_count == frames && s->riot.ram[0] == ram0);
    CHECK(SAVE(s, "CORE-B.ST"));
    CHECK(same_files("CORE-A.ST", "CORE-B.ST"));

    /* another console, the same cartridge: loads it and runs on exactly as
     * the first (a picture made by the post_load included) */
    Atari2600State *t = make(&c2);
    CHECK(t);
    steps(t, 1234);
    CHECK(LOAD(t, "CORE-A.ST"));
    CHECK(same_console(s, t));
    steps(s, 200000L);
    steps(t, 200000L);
    CHECK(same_console(s, t));
    build_frame(s); build_frame(t);
    CHECK(same_picture(s, t));
    CHECK(SAVE(t, "CORE-B.ST") && SAVE(s, "CORE-C.ST"));
    CHECK(same_files("CORE-B.ST", "CORE-C.ST"));

    /* a 4K cartridge refuses the F8's state, untouched */
    Atari2600State *u = make(&c3);
    CHECK(u && u->cart.type == A26_CART_4K);
    steps(u, 1000);
    uint64_t ucyc = a26_cycles(u);
    CHECK(!LOAD(u, "CORE-A.ST"));
    CHECK(strstr(gemu_machine_error(u->core->machine), "2600 cartridge"));
    CHECK(a26_cycles(u) == ucyc);
    remove("CORE-A.ST");
    remove("CORE-B.ST");
    remove("CORE-C.ST");
    atari2600_destroy(u);
    atari2600_destroy(t);

    /* T3: frames through the scheduler are the instructions a second
     * console steps by hand; the machine's time is the CPU's cycles at the
     * colour clock, three to a cycle */
    MosConfig c4 = cfg_for("CORE-F8.A26"), c5 = cfg_for("CORE-F8.A26");
    Atari2600State *f = make(&c4), *g = make(&c5);
    CHECK(f && g);
    GemuTime t0 = gemu_machine_time(f->core->machine);
    uint64_t c0 = a26_cycles(f), fr0 = f->tia.frame_count;
    uint64_t sf0 = gemu_screen_frame_number(a26_screen(f));
    bool each = true;
    for (int i = 0; i < 60; i++) {
        a26_run_frame(f);
        each &= f->tia.frame_ready && !f->core->stopped;
        a26_end_frame(f);
    }
    CHECK(each);
    a26_bus_sync(f);
    CHECK(f->tia.frame_count == fr0 + 60);
    /* T4: the TIA's screen began each of those frames, and shows the window */
    CHECK(gemu_screen_frame_number(a26_screen(f)) == sf0 + 60);
    update_window(f);
    build_frame(f);
    const GemuBitmap *bmp = gemu_screen_render(a26_screen(f));
    CHECK(bmp->width == A2600_FB_W && bmp->height == A2600_FB_H && bmp->rows == f->px);
    int vpos = gemu_screen_vpos(a26_screen(f));
    CHECK(vpos >= 0 && vpos < 262);
    while (mos6502_insns(&g->cpu) < mos6502_insns(&f->cpu)) steps(g, 1);
    update_window(g);
    build_frame(g);
    CHECK(a26_cycles(g) == a26_cycles(f) && same_console(f, g));
    uint64_t ran = a26_cycles(f) - c0;
    GemuTime took = gemu_machine_time(f->core->machine) - t0;
    GemuTime want = gemu_clocks((uint32_t)A2600_COLOR_HZ_NTSC, ran * 3u);
    CHECK(took + 1000 >= want && took <= want + 1000);
    CHECK(ran / 60 > 19000 && ran / 60 < 20500);     /* 262 lines of 76 cycles */
    atari2600_destroy(g);
    atari2600_destroy(f);

    /* T5: the TIA's samples reach the mixer's output unchanged and in order:
     * one console runs frames with the mixer's output captured, another is
     * stepped by hand and its TIA's samples compared as they come (GEMU: 120
     * frames, kept; here 20, the most a segment holds) */
    MosConfig ct = cfg_for("CORE-F8.A26"), cr = cfg_for("CORE-F8.A26");
    ct.sound = cr.sound = MOS_SOUND_TIA;
    cap_cap = 15000;
    cap = malloc(cap_cap * sizeof *cap);
    CHECK(cap);
    Atari2600State *A = make(&ct);
    CHECK(A && A->tia.sound.dev);
    gemu_mixer_set_output(A->core->machine, TIA_SOUND_RATE, 1, capture, NULL);
    for (int i = 0; i < 20; i++) a26_frame(A);
    uint64_t a_insns = mos6502_insns(&A->cpu);
    atari2600_destroy(A);
    CHECK(cap_n > 18u * 700u && cap_n < cap_cap);
    Atari2600State *B = make(&cr);
    CHECK(B && B->tia.sound.dev);
    /* the mixer's first run syncs to the machine's time and drops what came
     * before it: the capture is the last cap_n raw samples */
    unsigned long raw_n = 0;
    while (mos6502_insns(&B->cpu) < a_insns) {
        steps(B, 1);
        raw_n += (unsigned long)B->tia.sound.buf_n;
        B->tia.sound.buf_n = 0;
    }
    CHECK(raw_n >= cap_n);
    unsigned long skip = raw_n - cap_n, at = 0;
    unsigned diff = 0, nonzero = 0;
    atari2600_destroy(B);
    B = make(&cr);
    CHECK(B);
    while (mos6502_insns(&B->cpu) < a_insns) {
        steps(B, 1);
        for (int i = 0; i < B->tia.sound.buf_n; i++, at++)
            if (at >= skip) {
                diff += cap[at - skip] != B->tia.sound.buf[i];
                nonzero += cap[at - skip] != 0.0f;
            }
        B->tia.sound.buf_n = 0;
    }
    CHECK(at == raw_n && diff == 0 && nonzero > cap_n / 4);
    free(cap);
    atari2600_destroy(B);

    /* T6: savevm/loadvm through the file (100K: more than a segment); an
     * old-format file is refused, the console untouched */
    Atari2600State *w = make(&c2);
    CHECK(w);
    steps(w, 30000L);
    QUIET(a26_cmd_savevm(w->monitor, "CORE-ST.BIN", w));
    long len;
    a26_crc("CORE-ST.BIN", &len, false);
    CHECK(len > 100000L);
    uint64_t wcyc = a26_cycles(w);
    uint8_t wram[128];
    memcpy(wram, w->riot.ram, sizeof wram);
    steps(w, 30000L);
    CHECK(a26_cycles(w) != wcyc);
    QUIET(a26_cmd_loadvm(w->monitor, "CORE-ST.BIN", w));
    CHECK(a26_cycles(w) == wcyc && !memcmp(w->riot.ram, wram, sizeof wram));
    FILE *of = fopen("CORE-OLD.BIN", "wb");
    uint64_t om = A26_OLD_SNAPSHOT_MAGIC;
    uint32_t ov = 2;
    CHECK(of && fwrite(&om, sizeof om, 1, of) == 1 && fwrite(&ov, sizeof ov, 1, of) == 1);
    fclose(of);
    steps(w, 1000);
    wcyc = a26_cycles(w);
    QUIET(a26_cmd_loadvm(w->monitor, "CORE-OLD.BIN", w));
    CHECK(a26_cycles(w) == wcyc);
    remove("CORE-ST.BIN");
    remove("CORE-OLD.BIN");
    atari2600_destroy(w);

    /* T7: the switches' power-on positions as settings; a setting no
     * device has, or a bad value, stops the console being made */
    MosConfig cs = cfg_for("CORE-4K.A26");
    cs.machine_opts = "left_difficulty=a,-color";
    Atari2600State *sw = make(&cs);
    CHECK(sw && !sw->color && sw->diff_a[0] && !sw->diff_a[1]);
    CHECK(!(a26_read_pb(sw) & 0x08u) && (a26_read_pb(sw) & 0x40u) && !(a26_read_pb(sw) & 0x80u));
    atari2600_destroy(sw);
    cs.machine_opts = "bogus";
    CHECK(!make(&cs));
    cs.machine_opts = "right_difficulty=c";
    CHECK(!make(&cs));
    atari2600_destroy(s);

    supercharger_checks();
    scheme_checks();
    controller_checks();
    wsync_checks();

    /* GEMU16: the cycle count going round 2^32 (a 32-bit count, and a
     * count of its wraps) - in a WSYNC, a timer, a bank switch - is the
     * same console as one that hasn't: on the F6 (every timer, and WSYNC
     * on every line) */
    MosConfig c6 = cfg_for("CORE-F6.A26"), c7 = cfg_for("CORE-F6.A26");
    Atari2600State *p = make(&c6), *q = make(&c7);
    CHECK(p && q && p->cart.sc);
    for (int i = 0; i < 3; i++) a26_frame(p);
    CHECK(SAVE(p, "CORE-A.ST") && LOAD(q, "CORE-A.ST"));
    remove("CORE-A.ST");
    uint64_t d = 0x100000000ULL - a26_cycles(q) - 3000u;
    move_time(q, d);
    CHECK(q->cpu.cycle_count == 0xFFFFFFFFUL - 2999u && q->cpu.cycle_hi == 0);
    bool same = true;
    for (int i = 0; i < 4; i++) {
        steps(p, 5000L);
        steps(q, 5000L);
        same &= same_but_time(p, q, d);
    }
    CHECK(q->cpu.cycle_hi == 1 && same);
    for (int i = 0; i < 3; i++) {
        a26_frame(p);
        a26_frame(q);
    }
    CHECK(same_but_time(p, q, d));
    atari2600_destroy(q);
    atari2600_destroy(p);

    remove("CORE-F8.A26");
    remove("CORE-4K.A26");
    remove("CORE-F6.A26");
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
    atari2600_script();
    CHECK(at_line == N_GOLDEN);
    core_checks();
    printf("atari2600_core: %u checks passed\n", checks);
    return 0;
}
