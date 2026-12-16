/*
 * The 6502 and the Apple I, 16-bit, against GEMU itself (df4cd18, 64-bit
 * Linux): mos_golden.inc is what GEMU reports for the runs and monitor
 * sessions of mos_script.inc - every bus access of the 6502 on random
 * instructions, the terminal's picture, memory, registers, the PIA, how
 * many cycles and instructions went by, and what the monitor says.  GEMU's
 * CPU calls the bus for every access and the machine before every
 * instruction; this port's goes to RAM and ROM itself, and stops by itself
 * for the ROMless monitor's echo (core_checks: the same either way).
 */
#include "../hardware/machine/mos/machine_apple1.c"
#include <stdarg.h>

/* ── The parts of GEMU it's built without ────────────────────────────────── */
#include "mon_stubs.inc"
#include "drive_stubs.inc"
void gemu_exit(int code) { exit(code); }
uint32_t gemu_host_ms(void) { return 0; }
void     gemu_sleep_ms(unsigned ms) { (void)ms; }
GemuDisplay *gemu_display_create(GemuDisplayType t, const GemuDisplayConfig *c) { (void)t; (void)c; return NULL; }
void     gemu_display_destroy(GemuDisplay *d) { (void)d; }
void     gemu_display_render_indexed(GemuDisplay *d, const uint8_t *px, const uint32_t *pal,
                                     unsigned mask, int w, int h)
    { (void)d; (void)px; (void)pal; (void)mask; (void)w; (void)h; }
uint32_t gemu_display_poll(GemuDisplay *d) { (void)d; return 0; }
uint32_t gemu_display_pop_raw_key(GemuDisplay *d) { (void)d; return 0; }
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
#include "mos_golden.inc"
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

#define CYCLES(c)  mos6502_cycles(c)
#define INSNS(c)   mos6502_insns(c)
#define A1_DISPLAY GEMU_DISPLAY_WIN16
#define QUIET(expr) (expr)

static uint8_t *big_mem(void) {
    uint8_t *m = halloc(0x10000L, 1);
    if (!m) {
        _heapshrink();
        m = halloc(0x10000L, 1);
    }
    CHECK(m && !FP_OFF(m));
    for (unsigned p = 0; p < 256; p++) memset(m + (p << 8), 0, 256);
    return m;
}

/* The monitor's output, a line at a time, against GEMU's: the golden lines
 * after the runs'. */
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

#include "mos_script.inc"

/* ── What isn't GEMU's to say ────────────────────────────────────────────── */

/* The CPU reading and writing memory itself (direct[]) is the CPU calling
 * the bus: random instructions on both, the same registers, counts and
 * memory after. */
static uint8_t *cb_mem;
static uint8_t cb_read(uint16_t a, void *ud) { return ((uint8_t *)ud)[a]; }
static void cb_write(uint16_t a, uint8_t v, void *ud) {
    if ((a >> 8) % 3 != 1) ((uint8_t *)ud)[a] = v;     /* (those pages are ROM) */
}

static void direct_checks(void) {
    static Mos6502 a, b;
    hfree(fz_mem);                              /* (the script's, done with) */
    fz_mem = NULL;
    uint8_t *dm = big_mem();
    cb_mem = big_mem();
    mrnd_state = 0x1802BEEFUL;
    for (unsigned p = 0; p < 256; p++)
        for (unsigned i = 0; i < 256; i++) dm[p << 8 | i] = cb_mem[p << 8 | i] = (uint8_t)mrnd();
    mos6502_init(&a);
    mos6502_init(&b);
    a.mem_read = b.mem_read = cb_read;
    a.mem_write = b.mem_write = cb_write;
    a.mem = dm;
    a.mem_ud = dm;
    b.mem_ud = cb_mem;
    for (unsigned p = 0; p < 256; p++)          /* some pages direct, some not */
        a.direct[p] = (uint8_t)(p % 3 == 0 ? MOS6502_DIRECT_RD | MOS6502_DIRECT_WR
                              : p % 3 == 1 ? MOS6502_DIRECT_RD : 0);
    for (unsigned n = 0; n < 4096; n++) {
        uint32_t r = mrnd();
        unsigned op = n & 0xFF;
        if (fz_kil(op)) continue;
        a.A = b.A = (uint8_t)r; a.X = b.X = (uint8_t)(r >> 8); a.Y = b.Y = (uint8_t)(r >> 16);
        a.SP = b.SP = (uint8_t)(r >> 24);
        r = mrnd();
        a.P = b.P = (uint8_t)(r | MOS6502_P_U);
        a.PC = b.PC = (uint16_t)(r >> 8);
        dm[a.PC] = cb_mem[a.PC] = (uint8_t)op;
        mos6502_step(&a);
        mos6502_step(&b);
        CHECK(a.A == b.A && a.X == b.X && a.Y == b.Y && a.SP == b.SP && a.P == b.P &&
              a.PC == b.PC && a.cycle_count == b.cycle_count && a.insn_count == b.insn_count);
        if (n % 64 == 0)
            for (unsigned p = 0; p < 256; p++) CHECK(!memcmp(dm + (p << 8), cb_mem + (p << 8), 256));
    }
    /* mos6502_run: whole instructions, stopping at the trap */
    static const uint8_t loop[] = { 0xE8, 0xD0, 0xFD, 0x4C, 0x00, 0x02 };   /* INX; BNE; JMP */
    memcpy(cb_mem + 0x200, loop, sizeof loop);
    b.PC = 0x200;
    b.irq = b.nmi = false;
    uint32_t c0 = b.cycle_count;
    CHECK(mos6502_run(&b, 1000) >= 1000 && b.cycle_count - c0 < 1000 + 7);
    b.trap_pc = 0x203;
    b.trap_on = true;
    mos6502_run(&b, 100000UL);
    CHECK(b.PC == 0x203 && b.X == 0);
    CHECK(mos6502_run(&b, 10) == 0);
    /* the counts' wrap */
    b.trap_on = false;
    b.cycle_count = 0xFFFFFFF0UL;
    b.cycle_hi = 0;
    mos6502_run(&b, 100);
    CHECK(b.cycle_hi == 1 && mos6502_cycles(&b) > 0x100000000ULL);
    hfree(dm);
    hfree(cb_mem);
}

/* The Apple I's own way and GEMU's (an instruction at a time, with the
 * monitor's hooks: forced by a breakpoint or a watch nobody reaches) run the same;
 * save states; the bus as GEMU's has it. */
static void a1_hash_state(Apple1State *s, uint32_t *h) {
    *h = 2166136261UL;
    for (unsigned p = 0; p < 256; p++)
        for (unsigned i = 0; i < 256; i++) *h = mhash_byte(*h, s->mem[p << 8 | i]);
    *h = mhash_byte(mhash_byte(mhash_byte(*h, s->cpu->A), s->cpu->X), s->cpu->SP);
    *h = mhash_byte(mhash_byte(*h, (uint8_t)s->cpu->PC), (uint8_t)(s->cpu->PC >> 8));
    for (int r = 0; r < A1_ROWS; r++)
        for (int c = 0; c < A1_COLS; c++) *h = mhash_byte(*h, s->display->screen[r][c]);
}

static void apple1_checks(void) {
    static const char *const keys[] = { "0:A9 C1 20 EF FF E8 D0 F8 4C 0 0\r", "R\r", NULL };
    MosConfig c;
    Apple1State *s, *t;
    uint32_t hs, ht;
    mos_write("A1STAND.ROM", mos_standin_apple1, sizeof mos_standin_apple1);
    /* (one machine at a time: two don't fit in DOS's memory with the test) */
    for (int pass = 0; pass < 2; pass++) {
        uint32_t cyc[2], insn[2], h[2];
        c = a1_config();
        if (pass) a1_rom(&c, "A1STAND.ROM", 0xFF00, NULL);
        for (int k = 0; k < 2; k++) {
            s = apple1_create(&c);
            CHECK(s);
            if (k) {
                CHECK(gemu_monitor_enqueue_command(s->monitor, pass ? "watch 1800" : "break e000"));
                while (gemu_monitor_poll(s->monitor) != GEMU_MON_NONE) {}
            }
            for (int f = 0; f < 60; f++) {
                if (f % 9 == 1) a1_type(s, pass ? "XY" : keys[f / 9 % 2]);
                a1_frame(s);
            }
            CHECK(s->core->direct == !(k && pass));
            a1_hash_state(s, &h[k]);
            cyc[k] = s->cpu->cycle_count;
            insn[k] = s->cpu->insn_count;
            apple1_destroy(s);
        }
        CHECK(h[0] == h[1] && cyc[0] == cyc[1] && insn[0] == insn[1]);
    }

    /* A state saved, run on, loaded into another machine: the same after */
    c = a1_config();
    a1_rom(&c, "A1STAND.ROM", 0xFF00, NULL);
    s = apple1_create(&c);
    CHECK(s);
    a1_type(s, "HELLO");
    for (int f = 0; f < 20; f++) a1_frame(s);
    uint8_t *st;
    size_t n;
    CHECK(gemu_machine_save_state(s->core->machine, &st, &n));
    for (int f = 0; f < 10; f++) a1_frame(s);
    a1_hash_state(s, &hs);
    uint32_t cyc = s->cpu->cycle_count;
    apple1_destroy(s);
    t = apple1_create(&c);
    CHECK(t && gemu_machine_load_state(t->core->machine, st, n));
    free(st);
    for (int f = 0; f < 10; f++) a1_frame(t);
    a1_hash_state(t, &ht);
    CHECK(hs == ht && t->cpu->cycle_count == cyc);

    /* the bus: RAM, ROM that drops writes, the PIA, nothing else */
    gemu_space_write8(t->core->bus, 0x0123, 0x5A);
    CHECK(t->mem[0x123] == 0x5A && gemu_space_read8(t->core->bus, 0x0123) == 0x5A);
    gemu_space_write8(t->core->bus, 0xFF00, 0x00);
    CHECK(gemu_space_read8(t->core->bus, 0xFF00) == mos_standin_apple1[0]);
    CHECK(gemu_space_read8(t->core->bus, 0xD011) == t->pia->cra);
    CHECK(gemu_space_read8(t->core->bus, 0x8000) == 0 && gemu_space_read8(t->core->bus, 0xD014) == 0);
    CHECK(t->cpu->direct[0x00] == (MOS6502_DIRECT_RD | MOS6502_DIRECT_WR) &&
          t->cpu->direct[0x1F] == (MOS6502_DIRECT_RD | MOS6502_DIRECT_WR) &&
          t->cpu->direct[0x20] == 0 && t->cpu->direct[0xD0] == 0 &&
          t->cpu->direct[0xFF] == MOS6502_DIRECT_RD);
    apple1_destroy(t);
    remove("A1STAND.ROM");
}

int main(void) {
    mos_script();
    CHECK(at_line == N_GOLDEN);
    direct_checks();
    apple1_checks();
    printf("mos_core: %u checks passed\n", checks);
    return 0;
}
