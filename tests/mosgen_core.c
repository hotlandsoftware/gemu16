/*
 * The generic 6502 (-M mos), 16-bit, against GEMU itself (df4cd18, 64-bit
 * Linux): mosgen_golden.inc is what GEMU reports for the runs and monitor
 * session of mosgen_script.inc - registers, counts, memory, the timer and
 * the serial port each few frames, what goes out to the terminal, and what
 * the monitor says.  GEMU ticks the timer after every instruction; this
 * port's CPU runs to its next expiry (gen_checks: the same either way).
 */
#include "gemu/console.h"
/* (the machine's terminal: the test's) */
static void k_term_write(const unsigned char *p, unsigned n);
static int  k_term_read(void);
#define gemu_terminal_write k_term_write
#define gemu_terminal_read  k_term_read
#include "../hardware/machine/mos/machine_mos.c"
#undef gemu_terminal_write
#undef gemu_terminal_read
#include <stdarg.h>

/* ── The parts of GEMU it's built without ────────────────────────────────── */
#include "mon_stubs.inc"
#include "drive_stubs.inc"
void gemu_exit(int code) { exit(code); }
uint32_t gemu_host_ms(void) { return 0; }
void     gemu_sleep_ms(unsigned ms) { (void)ms; }
bool gemu_terminal_open(const char *title, GemuMonitor *mon) { (void)title; (void)mon; return false; }
bool gemu_terminal_poll(void) { return false; }
void gemu_terminal_close(void) {}
void gemu_display_set_show_menubar(bool on) { (void)on; }
void gemu_display_set_frame_skip(bool on) { (void)on; }
void gemu_set_vm_name(const char *name) { (void)name; }
void gemu_window_title(char *buf, size_t n, const char *what, bool paused)
    { (void)what; (void)paused; snprintf(buf, n, "GEMU"); }

typedef char far_16_bit_build[sizeof(int) == 2 && sizeof(void *) == 4 ? 1 : -1];

static unsigned checks;
#define CHECK(expr) do { checks++; if (!(expr)) { \
    printf("FAILED: %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

static const char *const golden[] = {
#include "mosgen_golden.inc"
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

static void con_drop(const char *text, bool err, void *ud) { (void)text; (void)err; (void)ud; }
#define QUIET(expr) do { gemu_console_tap(con_drop, NULL); expr; gemu_console_tap(NULL, NULL); } while (0)

static const char *g_typed = "";
static void g_feed(const char *text) { g_typed = text; }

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

static void g_out_put(uint8_t c);
static void k_term_write(const unsigned char *p, unsigned n) { while (n--) g_out_put(*p++); }
static int  k_term_read(void) { return *g_typed ? (uint8_t)*g_typed++ : -1; }

#include "mosgen_script.inc"

/* ── What isn't GEMU's to say ────────────────────────────────────────────── */

static uint32_t g_hash_state(MosGenericState *s) {
    uint32_t h = 2166136261UL;
    for (uint32_t a = 0; a < s->mem_size; a++) h = ghash(h, s->mem[(unsigned)a]);
    h = ghash(ghash(ghash(ghash(h, s->cpu->A), s->cpu->X), s->cpu->SP), s->cpu->P);
    h = ghash(ghash(h, (uint8_t)s->cpu->PC), (uint8_t)(s->cpu->PC >> 8));
    h = ghash(ghash(h, s->timer_ctrl), s->timer_pending);
    return h;
}

/* The CPU's own runs, to each timer expiry, and GEMU's instruction at a
 * time with the monitor's hooks (forced by a breakpoint or a watch nobody
 * reaches): the same; a state saved and loaded into another machine runs
 * on the same; the bus. */
static void gen_checks(void) {
    MosConfig c;
    MosGenericState *s, *t;
    g_write("GEN.ROM", mos_standin_generic, sizeof mos_standin_generic);
    for (int pass = 0; pass < 2; pass++) {
        c = g_config(pass ? 0x8000 : 0, MOS_CPU_6502);
        QUIET(s = mos_generic_create(&c));
        QUIET(t = mos_generic_create(&c));
        CHECK(s && t);
        CHECK(gemu_monitor_enqueue_command(t->monitor, pass ? "watch 5fff" : "break 1fff"));
        while (gemu_monitor_poll(t->monitor) != GEMU_MON_NONE) {}
        for (int f = 0; f < 30; f++) {
            g_frame(s);
            g_frame(t);
        }
        CHECK(t->core->direct == !pass && s->core->direct);
        CHECK(g_hash_state(s) == g_hash_state(t) && s->cpu->cycle_count == t->cpu->cycle_count &&
              s->cpu->insn_count == t->cpu->insn_count && s->timer_next_fire == t->timer_next_fire);
        mos_generic_destroy(t);
        mos_generic_destroy(s);
    }
    g_out_n = 0;

    /* a state saved, run on, loaded into another machine: the same after */
    c = g_config(0, MOS_CPU_6502);
    QUIET(s = mos_generic_create(&c));
    CHECK(s);
    for (int f = 0; f < 7; f++) g_frame(s);
    uint8_t *st;
    size_t n;
    CHECK(gemu_machine_save_state(s->core->machine, &st, &n));
    for (int f = 0; f < 5; f++) g_frame(s);
    uint32_t hs = g_hash_state(s), cyc = s->cpu->cycle_count;
    mos_generic_destroy(s);
    QUIET(t = mos_generic_create(&c));
    CHECK(t && gemu_machine_load_state(t->core->machine, st, n));
    free(st);
    for (int f = 0; f < 5; f++) g_frame(t);
    CHECK(g_hash_state(t) == hs && t->cpu->cycle_count == cyc);

    /* direct[]: RAM pages read and written, the ROM's read, the I/O page
     * and the debug port's not; the bus drops writes to ROM */
    CHECK(t->cpu->direct[0x00] == (MOS6502_DIRECT_RD | MOS6502_DIRECT_WR) &&
          t->cpu->direct[0xDE] == (MOS6502_DIRECT_RD | MOS6502_DIRECT_WR) &&
          t->cpu->direct[0xDF] == 0 && t->cpu->direct[0xF0] == MOS6502_DIRECT_RD &&
          t->cpu->direct[0xF1] == MOS6502_DIRECT_RD && t->cpu->direct[0xFF] == MOS6502_DIRECT_RD);
    gemu_space_write8(t->core->bus, 0xF100, 0x12);
    CHECK(t->mem[0xF100] == mos_standin_generic[0x100]);
    gemu_space_write8(t->core->bus, 0x1234, 0x77);
    CHECK(t->mem[0x1234] == 0x77);
    mos_generic_destroy(t);
    g_out_n = 0;
    remove("GEN.ROM");
}

int main(void) {
    mosgen_script();
    CHECK(at_line == N_GOLDEN);
    gen_checks();
    printf("mosgen_core: %u checks passed\n", checks);
    return 0;
}
