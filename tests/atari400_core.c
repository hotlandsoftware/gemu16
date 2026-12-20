/*
 * The Atari 400/800, 16-bit, against GEMU itself (df4cd18, 64-bit Linux):
 * atari400_golden.inc is what GEMU reports for the runs and monitor session
 * of atari400_script.inc - the CPU, all the RAM, ANTIC's picture, POKEY,
 * the PIA, the Axlon banks, the disk and Maxflash cartridges, on the
 * stand-in OS, and what the monitor says.  Then GEMU's own checks of the
 * core machine (tests/atari400_core.c there: save states - in files here,
 * as with Axlon's banks a state is over 1 MB - the scheduler's frames, the
 * screen, settings refused, the monitor's view of the bus, ANTIC's text
 * rows, POKEY's timers, ANTIC's beam, the Maxflash cartridge), and the
 * cycle count going round 2^32.  A
 * Windows program (the Axlon banks are a megabyte): it writes OUT.TXT and
 * ends Windows (tests/run_win.sh).
 */
#include "gemu/video_win16.h"           /* (windows.h, first) */
#include "../hardware/machine/mos/machine_atari400.c"
#include "../core/src/gemu_display_priv.h"   /* the menu bar, built for a display */
#include "gemu/menu.h"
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
int      gemu_display_head(const GemuDisplay *d) { (void)d; return 0; }
void     gemu_display_select_head(GemuDisplay *d, int head) { (void)d; (void)head; }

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
    c.atari_disk[0].path = atr_path;     /* D1: */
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
           same_picture(a, b) && a->axlon_bank == b->axlon_bank && a->cart.bank == b->cart.bank &&
           same_axlon(a, b);
}

/* What only the machine's time tells apart: the same machine d cycles on */
static bool same_but_time(const Atari400State *a, const Atari400State *b, uint64_t d) {
    return a->cpu.PC == b->cpu.PC && a->cpu.A == b->cpu.A && a->cpu.X == b->cpu.X &&
           a->cpu.Y == b->cpu.Y && a->cpu.SP == b->cpu.SP && a->cpu.P == b->cpu.P &&
           mos6502_cycles(&b->cpu) - mos6502_cycles(&a->cpu) == d &&
           b->line_end - a->line_end == d && a->antic.scanline == b->antic.scanline &&
           a->frame == b->frame && same_ram(a, b) &&
           !memcmp(&a->pokey, &b->pokey, sizeof a->pokey) &&
           same_picture(a, b) && a->cart.bank == b->cart.bank;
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
    /* the monitor's view is the bus's, without its side effects: the same
     * bytes outside open bus and the I/O pages (the cartridge, Axlon's
     * bank, the OS), none inside; writes to RAM and Axlon's bank only */
    {
        uint8_t bank0 = s->axlon_bank, keep, v;
        uint32_t at4 = 4UL * A400_AXLON_BANK_SIZE;
        bool same_view = true;
        a400_write(0xCFFF, 5, s);                    /* an Axlon bank in the window */
        for (uint32_t addr = 0; addr < 0x10000UL; addr++) {
            bool none = addr >= 0xC000u && addr < 0xD800u;   /* open bus, I/O */
            bool got = a400_mon_read(s, addr, &v);
            if (none ? got : !got || v != a400_read((uint16_t)addr, s)) same_view = false;
        }
        CHECK(same_view && s->axlon_bank == 5);
        keep = s->axlon_ram[at4];
        CHECK(a400_mon_write(s, 0x2000, A400_RAM(s, 0x2000)) && a400_mon_write(s, 0x4000, 0x5A));
        CHECK(s->axlon_ram[at4] == 0x5A);
        s->axlon_ram[at4] = keep;
        CHECK(!a400_mon_write(s, 0xA000, 0) && !a400_mon_write(s, 0xD800, 0) &&
              !a400_mon_write(s, 0xD400, 0) && !a400_mon_write(s, 0xCFFF, 0));
        CHECK(s->axlon_bank == 5);                   /* the monitor's write selected nothing */
        a400_write(0xCFFF, bank0, s);
    }
    /* the text view: the display list's 12 mode 2 rows from $2000, then 2
     * of mode 6 (every other column) */
    {
        static uint8_t codes[24 * 40];
        bool same_rows = true;
        CHECK(antic_text_rows(&s->antic, codes, 24, 40) == 14);
        for (unsigned i = 0; i < 12u * 40u; i++)
            if (codes[i] != A400_RAM(s, 0x2000u + i)) same_rows = false;
        CHECK(same_rows);
        CHECK(codes[12 * 40 + 2] == A400_RAM(s, 0x2000 + 480 + 1) && codes[12 * 40 + 3] == 0);
    }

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
    CHECK(f->frame == fr0 + 100 && !f->core->stopped && f->antic.scanline == 0);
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
    CHECK(f->core->stopped && f->frame == fr1 && f->antic.scanline > 0);
    while (mos6502_insns(&g->cpu) < mos6502_insns(&f->cpu)) a400_insn(g);
    CHECK(g->antic.scanline == f->antic.scanline && g->line_end == f->line_end && same_machine(f, g));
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
    CHECK(A400_RAM(f, 0x80) == (uint8_t)(vbi0 + 1) && f->antic.scanline == ANTIC_VBI_LINE);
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
    q->line_end += d;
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
}

/* ── GEMU's checks of the 810s (74e48bb) ─────────────────────────────────── */

/* One SIO request to the 810s, as the OS's SIO routine is entered: the
 * device control block, a JSR's return address ($1235) on the stack, PC at
 * $E459.  The status the trap hands back. */
static uint8_t sio(Atari400State *s, uint8_t unit, uint8_t cmd, uint16_t buf,
                   uint16_t count, uint16_t aux) {
    A400_RAM(s, 0x0300) = 0x31;                  /* DDEVIC: disk */
    A400_RAM(s, 0x0301) = unit;                  /* DUNIT */
    A400_RAM(s, 0x0302) = cmd;                   /* DCOMND */
    A400_RAM(s, 0x0304) = (uint8_t)buf;   A400_RAM(s, 0x0305) = (uint8_t)(buf >> 8);
    A400_RAM(s, 0x0308) = (uint8_t)count; A400_RAM(s, 0x0309) = (uint8_t)(count >> 8);
    A400_RAM(s, 0x030A) = (uint8_t)aux;   A400_RAM(s, 0x030B) = (uint8_t)(aux >> 8);
    s->cpu.SP = 0xFD;
    A400_RAM(s, 0x01FE) = 0x34;
    A400_RAM(s, 0x01FF) = 0x12;
    s->cpu.PC = 0xE459;
    CHECK(a400_sio_service(s));
    CHECK(s->cpu.PC == 0x1235);                  /* back to the caller */
    return A400_RAM(s, 0x0303);                  /* DSTATS */
}

static void ram_put(Atari400State *s, uint16_t at, const uint8_t *p, unsigned n) {
    for (unsigned i = 0; i < n; i++) A400_RAM(s, at + i) = p[i];
}
static bool ram_is(Atari400State *s, uint16_t at, const uint8_t *p, unsigned n) {
    for (unsigned i = 0; i < n; i++) if (A400_RAM(s, at + i) != p[i]) return false;
    return true;
}

/* The submenu of m whose label starts with prefix, or NULL. */
static const GemuMenu *submenu_of(const GemuMenu *m, const char *prefix) {
    for (int i = 0; m && i < m->n; i++)
        if (m->items[i].type == GEMU_MENU_SUBMENU &&
            !strncmp(m->items[i].label, prefix, strlen(prefix)))
            return m->items[i].submenu;
    return NULL;
}

static bool has_item(const GemuMenu *m, const char *label) {
    for (int i = 0; m && i < m->n; i++)
        if (!strcmp(m->items[i].label, label)) return true;
    return false;
}

/* A blank single-density ATR of `sectors` 128-byte sectors. */
static const char *blank_atr(const char *name, unsigned sectors) {
    unsigned bytes = sectors * 128u;
    unsigned char *img = calloc(1, 16 + bytes);
    FILE *f = fopen(name, "wb");
    CHECK(img && f);
    img[0] = 0x96; img[1] = 0x02;
    img[2] = (unsigned char)(bytes / 16); img[3] = (unsigned char)(bytes / 16 >> 8);
    img[4] = 128;
    CHECK(fwrite(img, 1, 16 + bytes, f) == 16 + bytes);
    fclose(f);
    free(img);
    return name;
}

/* Sector `sec` (single density) of the image file, as written back. */
static void file_sector(const char *path, unsigned sec, uint8_t out[128]) {
    FILE *f = fopen(path, "rb");
    CHECK(f && fseek(f, 16 + (long)(sec - 1) * 128, SEEK_SET) == 0 &&
          fread(out, 1, 128, f) == 128);
    fclose(f);
}

/* The 810s: D1: to D8:, sector writes through to the image (not with
 * snapshot=on, nor to a write-protected disk), status, format. */
static void drives_checks(void) {
    const char *blank = blank_atr("CORE-BL.ATR", 10);
    static uint8_t got[128], pat[128];
    static char err[200];
    for (int i = 0; i < 128; i++) pat[i] = (uint8_t)(i * 7 + 1);

    MosConfig c = cfg_for(false, false);
    c.atari_drives = 3;                          /* D1: to D3: */
    c.atari_disk[1].path = blank;                /* D2: */
    Atari400State *s = make(&c);
    CHECK(s && s->sio.drive[2].present && !s->sio.drive[3].present &&
          s->sio.drive[0].data && s->sio.drive[1].data && !s->sio.drive[2].data);

    /* status: motor on, not write-protected, single density */
    CHECK(sio(s, 2, 'S', 0x2000, 4, 0) == 0x01);
    CHECK(A400_RAM(s, 0x2000) == 0x10 && A400_RAM(s, 0x2002) == 0xE0);
    /* a sector written goes to the file, and reads back */
    ram_put(s, 0x2000, pat, 128);
    CHECK(sio(s, 2, 'W', 0x2000, 128, 5) == 0x01);
    CHECK(sio(s, 2, 'R', 0x3000, 128, 5) == 0x01 && ram_is(s, 0x3000, pat, 128));
    file_sector(blank, 5, got);
    CHECK(!memcmp(got, pat, 128));
    CHECK(sio(s, 2, 'P', 0x2000, 128, 6) == 0x01);       /* put: the same, unverified */
    /* errors: no such sector; no disk, as no drive (the OS then boots
     * the cartridge, BASIC or Memo Pad); no such command */
    CHECK(sio(s, 2, 'R', 0x3000, 128, 11) == 0x90);
    CHECK(sio(s, 3, 'R', 0x3000, 128, 1) == 0x8A);
    CHECK(sio(s, 3, 'S', 0x2000, 4, 0) == 0x8A);
    CHECK(sio(s, 4, 'S', 0x2000, 4, 0) == 0x8A);
    CHECK(sio(s, 2, 'X', 0x2000, 128, 1) == 0x8B);
    /* format: every sector blank, no bad sectors ($FF list) */
    CHECK(sio(s, 2, '!', 0x2000, 128, 0) == 0x01 && A400_RAM(s, 0x2000) == 0xFF &&
          A400_RAM(s, 0x207F) == 0xFF);
    file_sector(blank, 5, got);
    CHECK(got[0] == 0 && got[127] == 0);
    atari400_destroy(s);

    /* write-protected (readonly=on): refused, as the drive refuses it */
    c.atari_disk[1].readonly = true;
    s = make(&c);
    CHECK(s);
    CHECK(sio(s, 2, 'S', 0x2000, 4, 0) == 0x01 && (A400_RAM(s, 0x2000) & 0x08));
    ram_put(s, 0x2000, pat, 128);
    CHECK(sio(s, 2, 'W', 0x2000, 128, 5) == 0x90);
    CHECK(sio(s, 2, '!', 0x2000, 128, 0) == 0x90);
    atari400_destroy(s);

    /* snapshot=on: written in memory, the file untouched */
    c.atari_disk[1].readonly = false;
    c.atari_disk[1].snapshot = true;
    s = make(&c);
    CHECK(s);
    ram_put(s, 0x2000, pat, 128);
    CHECK(sio(s, 2, 'W', 0x2000, 128, 5) == 0x01);
    CHECK(sio(s, 2, 'R', 0x3000, 128, 5) == 0x01 && ram_is(s, 0x3000, pat, 128));
    file_sector(blank, 5, got);
    CHECK(got[0] == 0);
    atari400_destroy(s);

    /* while it runs: the bays d1-d8, an 810 plugged in and out */
    c = cfg_for(false, false);
    s = make(&c);
    CHECK(s);
    int bays = 0, d4 = -1;
    for (int i = 0; i < gemu_monitor_input_port_count(s->monitor); i++) {
        const GemuInputPort *p = gemu_monitor_input_port_get(s->monitor, i);
        if (!p->storage) continue;
        bays++;
        if (!strcmp(p->name, "d4")) d4 = i;
    }
    CHECK(bays == 8 && d4 >= 0);
    const GemuInputPort *bay = gemu_monitor_input_port_get(s->monitor, d4);
    CHECK(!bay->driver[0] && !strcmp(bay->media, "floppy3") && !s->sio.drive[3].present);
    CHECK(a400_drive_change(&s->sio.drive[3], blank, err, sizeof err) == GEMU_MEDIA_ERR);  /* no drive */
    gemu_monitor_enqueue_command(s->monitor, "device_add atari810,bus=d4");
    QUIET(while (gemu_monitor_poll(s->monitor) != GEMU_MON_NONE) {});
    CHECK(s->sio.drive[3].present && !strcmp(bay->driver, "atari810"));
    CHECK(sio(s, 4, 'S', 0x2000, 4, 0) == 0x8A);                /* no disk yet */
    GemuMediaResult r;
    QUIET(r = a400_drive_change(&s->sio.drive[3], blank, err, sizeof err));
    CHECK(r == GEMU_MEDIA_OK);
    CHECK(sio(s, 4, 'R', 0x3000, 128, 1) == 0x01);
    /* the menus: Blocks > Add drive..., the drives' slots (not an empty
     * bay's) with Remove drive; the bays aren't Input's */
    {
        static GemuDisplay disp;
        memset(&disp, 0, sizeof disp);
        disp.monitor = s->monitor;
        GemuMenu *bar = gemu_display_build_menubar(&disp);
        const GemuMenu *blocks = submenu_of(bar, "Blocks");
        CHECK(has_item(blocks, "Add drive..."));
        CHECK(submenu_of(blocks, "floppy0:") && submenu_of(blocks, "floppy3:") &&
              !submenu_of(blocks, "floppy1:"));
        CHECK(has_item(submenu_of(blocks, "floppy3:"), "Remove drive"));
        CHECK(submenu_of(bar, "Input") && !submenu_of(submenu_of(bar, "Input"), "D1:"));
        gemu_menu_free(bar);
    }
    gemu_monitor_enqueue_command(s->monitor, "device_del d4");
    QUIET(while (gemu_monitor_poll(s->monitor) != GEMU_MON_NONE) {});
    CHECK(!s->sio.drive[3].present && !s->sio.drive[3].data && !bay->driver[0]);
    CHECK(sio(s, 4, 'S', 0x2000, 4, 0) == 0x8A);                /* gone, disk and all */
    atari400_destroy(s);

    /* the eighth drive is the last */
    c = cfg_for(false, false);
    c.atari_drives = MOS_ATARI_MAX_DRIVES;
    c.atari_disk[7].path = blank;
    s = make(&c);
    CHECK(s && s->sio.drive[7].present && s->sio.drive[7].data);
    CHECK(sio(s, 8, 'S', 0x2000, 4, 0) == 0x01);
    CHECK(sio(s, 9, 'S', 0x2000, 4, 0) == 0x8A);
    atari400_destroy(s);
    remove(blank);
}

/* ── GEMU's checks of the separated parts (59b10e9) ──────────────────────── */

/* POKEY's timers on its own clocks (AUDCTL): a period in CPU cycles. */
static void pokey_checks(void) {
    static const struct { uint8_t audctl, audf0, audf1; int timer; uint32_t period; } t[] = {
        { 0x00, 9, 0, 0, 10UL * 28u },            /* 64 kHz */
        { 0x01, 9, 0, 0, 10UL * 114u },           /* 15 kHz */
        { 0x40, 9, 0, 0, 9UL + 4u },              /* channel 1 at 1.79 MHz */
        { 0x10, 0x34, 0x12, 1, 0x1235UL * 28u },  /* 1+2 joined, 64 kHz */
        { 0x50, 0x34, 0x12, 1, 0x1234UL + 7u },   /* 1+2 joined, 1.79 MHz */
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        Pokey p;
        pokey_init(&p);
        pokey_write(&p, 0x08, t[i].audctl);
        pokey_write(&p, 0x00, t[i].audf0);
        pokey_write(&p, 0x02, t[i].audf1);
        uint8_t bit = t[i].timer ? POKEY_IRQ_TIMER2 : POKEY_IRQ_TIMER1;
        pokey_write(&p, 0x0E, bit);               /* IRQEN */
        pokey_write(&p, 0x09, 0);                 /* STIMER */
        pokey_run(&p, t[i].period - 1);
        CHECK(!(p.irq_pending & bit));
        pokey_run(&p, 1);
        CHECK(p.irq_pending & bit);
        /* the next one a period on, however the cycles come */
        pokey_write(&p, 0x0E, 0);
        pokey_write(&p, 0x0E, bit);
        for (uint32_t n = 0; n + 3 < t[i].period; n += 3) pokey_run(&p, 3);
        CHECK(!(p.irq_pending & bit));
        pokey_run(&p, 3);
        CHECK(p.irq_pending & bit);
    }
}

/* ANTIC's beam: a line begins once; the VBI's NMI on its line when NMIEN
 * has it; WSYNC is taken once; the frame ends after lines_total lines.
 * (GEMU16: the frame's memory, antic_alloc(), for the frame painted) */
static void beam_checks(void) {
    static uint8_t mem[16];
    static Antic a;
    AnticLine l;
    int frames = 0, nmis = 0;
    antic_init(&a, (AnticMemRead)NULL, mem, false);
    CHECK(antic_alloc(&a));
    a.dmactl = 0;                                 /* no display list DMA: no reads */
    antic_reg_write(&a, 0x0E, ANTIC_NMI_VBI);
    for (int i = 0; i < ANTIC_LINES_NTSC; i++) {
        CHECK(antic_line_begin(&a, &l) && l.cpu_cycles == ANTIC_CYCLES_PER_LINE);
        CHECK(!antic_line_begin(&a, &l));
        if (l.nmi) { nmis++; CHECK(a.scanline == ANTIC_VBI_LINE); }
        CHECK(antic_reg_read(&a, 0x0B) == (uint8_t)(a.scanline >> 1));   /* VCOUNT */
        frames += antic_line_end(&a);
    }
    CHECK(frames == 1 && nmis == 1 && a.scanline == 0 && (a.nmist & ANTIC_NMI_VBI));
    antic_reg_write(&a, 0x0A, 0);                 /* WSYNC */
    CHECK(antic_take_wsync(&a) && !antic_take_wsync(&a));
    antic_free(&a);
}

/* A Maxflash 1 Mbit cartridge (CAR type 41): 16 banks of 8K at $A000; CCTL
 * $D500-$D51F picks the bank (bit 4 switches it off), the rest of the page
 * isn't its.  (GEMU16: the image written a bank at a time) */
static void cart_checks(void) {
    static unsigned char hdr[16], bank[0x2000];
    const char *path = "CORE-MF.CAR";
    FILE *f = fopen(path, "wb");
    CHECK(f);
    memcpy(hdr, "CART", 4);
    hdr[7] = 41;
    CHECK(fwrite(hdr, 1, sizeof hdr, f) == sizeof hdr);
    for (int b = 0; b < 16; b++) {
        memset(bank, 0x40 + b, sizeof bank);
        CHECK(fwrite(bank, 1, sizeof bank, f) == sizeof bank);
    }
    fclose(f);
    MosConfig c = cfg_for(false, false);
    c.cart_path = path;
    Atari400State *s = make(&c);
    CHECK(s && a400_cart_banked(&s->cart));
    CHECK(a400_read(0xA000, s) == 0x40 && a400_read(0xBFFF, s) == 0x40);
    a400_write(0xD503, 0, s);
    CHECK(s->cart.bank == 3 && a400_read(0xA123, s) == 0x43);
    uint8_t v;
    CHECK(a400_mon_read(s, 0xA123, &v) && v == 0x43);
    a400_read(0xD523, s);                         /* not the 1 Mbit cartridge's */
    CHECK(s->cart.bank == 3 && s->cart.enabled);
    a400_read(0xD51F, s);                         /* bank 15, switched off */
    CHECK(s->cart.bank == 15 && !s->cart.enabled && a400_read(0xA000, s) == 0xFF);
    char st[96];
    a400_cart_status(&s->cart, st, sizeof st);
    CHECK(!strcmp(st, "128K Maxflash cartridge at $A000, bank 15 (disabled)"));
    a400_reset(s);
    CHECK(s->cart.bank == 0 && s->cart.enabled && a400_read(0xA000, s) == 0x40);
    /* (GEMU16: the CPU's view has the bank too) */
    CHECK(s->mem[0xA123] == 0x40);
    atari400_destroy(s);
    remove(path);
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
    drives_checks();
    pokey_checks();
    beam_checks();
    cart_checks();
    remove(os_path);
    remove(cart_path);
    remove(atr_path);
    printf("atari400_core: %u checks passed\n", checks);
    return 0;
}
