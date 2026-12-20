/*
 * The KIM-1, 16-bit, against GEMU itself (df4cd18, 64-bit Linux):
 * kim1_golden.inc is what GEMU reports for the runs and monitor sessions of
 * kim1_script.inc - the registers, memory, display, both 6530s, the panel,
 * the tape files and the terminal's output each few frames, the panel's
 * picture, and what the monitor says.  GEMU's 6530s tick after every
 * instruction; this port's CPU runs to the next underflow (kim1_checks:
 * the same either way).  A Windows program, like GEMU16's KIM-1: the
 * panel (520x960) and the program don't fit in DOS's 640K; it writes
 * OUT.TXT and ends Windows (tests/run_win.sh).
 */
#include "gemu/video_win16.h"           /* (windows.h, first) */
#include "../hardware/machine/mos/machine_kim1.c"
#include <stdarg.h>

/* ── The parts of GEMU it's built without ────────────────────────────────── */
#include "mon_stubs.inc"
void gemu_exit(int code) { exit(code); }
uint32_t gemu_host_ms(void) { return 0; }
void     gemu_sleep_ms(unsigned ms) { (void)ms; }
GemuDisplay *gemu_display_create(GemuDisplayType t, const GemuDisplayConfig *c) { (void)t; (void)c; return NULL; }
void     gemu_display_destroy(GemuDisplay *d) { (void)d; }
void     gemu_display_render_indexed(GemuDisplay *d, const uint8_t *px, const uint32_t *pal,
                                     unsigned mask, int w, int h)
    { (void)d; (void)px; (void)pal; (void)mask; (void)w; (void)h; }
void     gemu_display_render_indexed_rows(GemuDisplay *d, const uint8_t *const *rows,
                                          const uint32_t *pal, unsigned mask, int w, int h)
    { (void)d; (void)rows; (void)pal; (void)mask; (void)w; (void)h; }
uint32_t gemu_display_poll(GemuDisplay *d) { (void)d; return 0; }
uint32_t gemu_display_pop_raw_key(GemuDisplay *d) { (void)d; return 0; }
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

typedef char far_16_bit_build[sizeof(int) == 2 && sizeof(void *) == 4 ? 1 : -1];

static unsigned checks;
#define CHECK(expr) do { checks++; if (!(expr)) { \
    printf("FAILED: %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

static const char *const golden[] = {
#include "kim1_golden.inc"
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

#define CYCLES(c)        mos6502_cycles(c)
#define INSNS(c)         mos6502_insns(c)
#define K_DISPLAY        GEMU_DISPLAY_WIN16
#define PX_ROW(s, y)     ((s)->px[y])
#define KIM1_SYNC_C0(s)  ((s)->run_c0 = (s)->cpu->cycle_count)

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

/* What the machine says as it runs (the tape's messages), a line at a
 * time: GEMU's printf()s, in its output among the runs' lines.  (The
 * monitor's sessions take the tap over.) */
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

#include "kim1_script.inc"

/* ── What isn't GEMU's to say ────────────────────────────────────────────── */

static void k_hash_state(Kim1State *s, uint32_t *h) {
    *h = 2166136261UL;
    for (unsigned a = 0; a < 0x400; a++) *h = khash(*h, s->ram[a]);
    for (unsigned a = 0; a < 64; a++)
        *h = khash(khash(*h, s->rriot_003->ram[a]), s->rriot_002->ram[a]);
    *h = khash(khash(khash(*h, s->cpu->A), s->cpu->X), s->cpu->SP);
    *h = khash(khash(*h, (uint8_t)s->cpu->PC), (uint8_t)(s->cpu->PC >> 8));
    *h = khash(*h, s->rriot_003->irq_flag);
    for (int i = 0; i < KIM1_NUM_DIGITS; i++) *h = khash(*h, s->seg_cache[i]);
}

/* A machine, saying nothing (there's no window). */
static Kim1State *k_create(const MosConfig *c) {
    Kim1State *s;
    gemu_console_tap(con_drop, NULL);
    s = kim1_create(c);
    gemu_console_tap(NULL, NULL);
    return s;
}

/* The monitor's keymap and digits (GEMU's kim1_core: now kim1_mon's) */
static void kim1_mon_checks(void) {
    CHECK(kim1_raw_key_to_action('a') == KIM1_ACT_A);
    CHECK(kim1_raw_key_to_action('G') == KIM1_ACT_GO);
    CHECK(kim1_raw_key_to_action('<') == KIM1_ACT_AD);
    CHECK(!kim1_raw_key_to_action('z'));
    CHECK(kim1_hex_to_segments(0x0) == 0x3F);
    CHECK(kim1_hex_to_segments(0x18) == kim1_hex_to_segments(0x8));
}

/* The CPU's own runs, to each underflow, and GEMU's instruction at a time
 * with the monitor's hooks (forced by a breakpoint or a watch nobody
 * reaches): the same; a state saved and loaded into another machine runs
 * on the same; the bus as GEMU's has it; the cycle count round 2^32. */
static void kim1_checks(void) {
    MosConfig c;
    Kim1State *s, *t;
    uint32_t hs, ht;
    kim1_mon_checks();
    k_write("K002.BIN", kim_standin_002, sizeof kim_standin_002);
    k_write("K003.BIN", kim_standin_003, sizeof kim_standin_003);
    for (int pass = 0; pass < 2; pass++) {
        c = k_config(NULL, pass ? 0x1000 : 0);
        s = k_create(&c);
        t = k_create(&c);
        CHECK(s && t);
        CHECK(gemu_monitor_enqueue_command(t->monitor, pass ? "watch 1fff" : "break 1fff"));
        while (gemu_monitor_poll(t->monitor) != GEMU_MON_NONE) {}
        for (int f = 0; f < 90; f++) {
            uint32_t raw = f == 20 ? k_key('s') : f == 21 ? k_key('<') : 0;
            k_frame(s, f > 40 && f < 50 ? KIM1_ACT_C : 0, raw);
            k_frame(t, f > 40 && f < 50 ? KIM1_ACT_C : 0, raw);
        }
        CHECK(t->core->direct == !pass && s->core->direct);
        k_hash_state(s, &hs);
        k_hash_state(t, &ht);
        CHECK(hs == ht && s->cpu->cycle_count == t->cpu->cycle_count &&
              s->cpu->insn_count == t->cpu->insn_count);
        kim1_destroy(t);
        kim1_destroy(s);
    }

    /* A state saved, run on, loaded into another machine: the same after */
    c = k_config(NULL, 0);
    s = k_create(&c);
    CHECK(s);
    for (int f = 0; f < 20; f++) k_frame(s, 0, 0);
    uint8_t *st;
    size_t n;
    CHECK(gemu_machine_save_state(s->core->machine, &st, &n));
    for (int f = 0; f < 10; f++) k_frame(s, 0, 0);
    k_hash_state(s, &hs);
    uint32_t cyc = s->cpu->cycle_count;
    kim1_destroy(s);
    t = k_create(&c);
    CHECK(t && gemu_machine_load_state(t->core->machine, st, n));
    free(st);
    for (int f = 0; f < 10; f++) k_frame(t, 0, 0);
    k_hash_state(t, &ht);
    CHECK(hs == ht && t->cpu->cycle_count == cyc);

    /* the bus: RAM and its mirrors, the 6530s' RAM, ROM that drops writes */
    gemu_space_write8(t->core->bus, 0x0123, 0x5A);
    CHECK(t->ram[0x123] == 0x5A && gemu_space_read8(t->core->bus, 0x2123) == 0x5A &&
          gemu_space_read8(t->core->bus, 0xE123) == 0x5A);
    gemu_space_write8(t->core->bus, 0x37C1, 0x66);
    CHECK(t->rriot_002->ram[1] == 0x66);
    gemu_space_write8(t->core->bus, 0x1D00, 0x00);
    CHECK(gemu_space_read8(t->core->bus, 0xFD00) == kim_standin_002[0x100]);
    CHECK(gemu_space_read8(t->core->bus, 0x0800) == 0);
    CHECK(t->cpu->direct[0x00] == (MOS6502_DIRECT_RD | MOS6502_DIRECT_WR) &&
          t->cpu->direct[0x03] == (MOS6502_DIRECT_RD | MOS6502_DIRECT_WR) &&
          t->cpu->direct[0x04] == 0 && t->cpu->direct[0x17] == 0 && t->cpu->direct[0x20] == 0);
    kim1_destroy(t);

    /* the cycle count going round 2^32 in a run: the 6530s' time goes on */
    c = k_config(NULL, 0);
    s = k_create(&c);
    t = k_create(&c);
    CHECK(s && t);
    t->cpu->cycle_count = s->cpu->cycle_count = 0xFFFF0000UL;
    s->run_c0 = t->run_c0 = 0xFFFF0000UL;
    s->rriot_003->next_fire = t->rriot_003->next_fire = 0xFFFF0000UL + 1000;
    CHECK(gemu_monitor_enqueue_command(t->monitor, "break 1fff"));
    while (gemu_monitor_poll(t->monitor) != GEMU_MON_NONE) {}
    for (int f = 0; f < 10; f++) {
        k_frame(s, 0, 0);
        k_frame(t, 0, 0);
    }
    k_hash_state(s, &hs);
    k_hash_state(t, &ht);
    CHECK(s->cpu->cycle_hi == 1 && t->cpu->cycle_hi == 1 && hs == ht &&
          s->rriot_003->next_fire == t->rriot_003->next_fire &&
          s->rriot_003->next_fire > 0x100000000ULL);
    kim1_destroy(t);
    kim1_destroy(s);

    /* A WAV tape read back as written (GEMU's decoder couldn't, before:
     * fixed in both), at its own address and, ID $FF, at another */
    c = k_config("KRT.WAV", 0);
    s = k_create(&c);
    CHECK(s);
    for (unsigned a = 0x200; a < 0x3C0; a++) s->ram[a] = (uint8_t)(a * 37 ^ a >> 3);
    s->rriot_002->ram[0x35] = 0x00;     /* $0200-$03BF, ID $42 */
    s->rriot_002->ram[0x36] = 0x02;
    s->rriot_002->ram[0x37] = 0xBF;
    s->rriot_002->ram[0x38] = 0x03;
    s->rriot_002->ram[0x39] = 0x42;
    s->ram[0xFA] = s->ram[0xFB] = 0x55;
    QUIET(kim1_tape_save(s));           /* (a .wav name: the tones) */
    CHECK(s->ram[0xFA] == 0 && s->ram[0xFB] == 0);
    for (int k = 0; k < 2; k++) {
        unsigned at = k ? 0x100 : 0x200;
        memset(s->ram + 0x100, 0, 0x2C0);
        s->ram[0xFA] = s->ram[0xFB] = 0x55;
        s->rriot_002->ram[0x35] = 0x00;
        s->rriot_002->ram[0x36] = (uint8_t)(at >> 8);
        s->rriot_002->ram[0x39] = k ? 0xFF : 0x42;
        QUIET(kim1_tape_load(s));
        CHECK(s->ram[0xFA] == 0 && s->ram[0xFB] == 0);
        for (unsigned a = 0x200; a < 0x3C0; a++)
            CHECK(s->ram[a - 0x200 + at] == (uint8_t)(a * 37 ^ a >> 3));
    }
    kim1_destroy(s);
    remove("KRT.WAV");
    remove("K002.BIN");
    remove("K003.BIN");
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
    kim1_script();
    CHECK(at_line == N_GOLDEN);
    kim1_checks();
    printf("kim1_core: %u checks passed\n", checks);
    return 0;
}
