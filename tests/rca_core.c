/*
 * The Studio II, the Pecom 32/64 and Destroyer, 16-bit, against GEMU itself
 * (2cd32cf, 64-bit Linux): rca_golden.inc is what GEMU reports for the runs
 * and monitor sessions of rca_script.inc - memory, picture, registers,
 * flags, how many machine cycles and instructions went by, and what the
 * monitor says.  GEMU steps its CPU a machine cycle at a time with the
 * machine's timing in each, this port from one change of the timing to the
 * next.
 */
#include "../hardware/machine/rca/machine_studio2.c"
#include "../hardware/machine/rca/machine_pecom.c"
#include "../hardware/machine/rca/machine_destroyer.c"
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
uint32_t gemu_display_poll(GemuDisplay *d) { (void)d; return 0; }
uint32_t gemu_display_pop_raw_key(GemuDisplay *d) { (void)d; return 0; }
bool     gemu_display_is_key_held(GemuDisplay *d, const char *name) { (void)d; (void)name; return false; }
void     gemu_display_wait(GemuDisplay *d) { (void)d; }
bool     gemu_display_should_quit(const GemuDisplay *d) { (void)d; return true; }
bool     gemu_display_reset_requested(const GemuDisplay *d) { (void)d; return false; }
void     gemu_display_clear_flags(GemuDisplay *d) { (void)d; }

/* A sound card that counts. */
static unsigned played, stopped;
GemuToneOut *gemu_tone_open(const char *who, unsigned hz) { (void)who; (void)hz; return (GemuToneOut *)&played; }
void gemu_tone_close(GemuToneOut *t) { (void)t; }
void gemu_tone_play(GemuToneOut *t, unsigned ms) { (void)ms; if (t) played++; }
void gemu_tone_stop(GemuToneOut *t) { if (t) stopped++; }

typedef char far_16_bit_build[sizeof(int) == 2 && sizeof(void *) == 4 ? 1 : -1];

static unsigned checks;
#define CHECK(expr) do { checks++; if (!(expr)) { \
    printf("FAILED: %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

static const char *const golden[] = {
#include "rca_golden.inc"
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

static void vis_pixels(Cdp1869 *vis, uint8_t *buf) {
    bool dirty = vis->dirty;
    cdp1869_render(vis, buf);
    vis->dirty = dirty;
}
#define STUDIO2_STEP(s)   studio2_step_instruction(s)
#define PECOM_STEP(s)     pecom_step_instruction(s)
#define DESTROYER_STEP(s) destroyer_step_instruction(s)
#define QUIET(expr)       (expr)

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

#include "rca_script.inc"

/* The bus as GEMU's has it; save states; the board's timing edges. */
static void core_checks(void) {
    RcaConfig c = rca_config(RCA_MACHINE_STUDIO2, RCA_VGA_CDP1861);
    rca_write_standins();
    RcaStudio2State *s = rca_studio2_create(&c), *t = rca_studio2_create(&c);
    CHECK(s && t && s->core->tone);
    GemuTime t0 = gemu_machine_time(s->core->machine);
    uint32_t c0 = s->cpu->cycle_count;
    for (int i = 0; i < 60; i++) studio2_frame(s);
    CHECK(s->cpu->cycle_count - c0 == 60UL * CDP1861_MCYCLES_PER_FRAME);
    CHECK(gemu_machine_time(s->core->machine) - t0 == 60 * gemu_clocks(STUDIO2_MCYCLE_HZ, CDP1861_MCYCLES_PER_FRAME));
    CHECK(gemu_space_read8(s->core->bus, 0x0000) == standin_studio2[0]);
    gemu_space_write8(s->core->bus, 0x0812, 0x5A);
    CHECK(s->ram[0x012] == 0x5A && gemu_space_read8(s->core->bus, 0xFE12) == 0x5A);
    gemu_space_write8(s->core->bus, 0x0000, 0x00);
    CHECK(gemu_space_read8(s->core->bus, 0x0000) == standin_studio2[0]);
    uint8_t *a, *b;
    size_t na, nb;
    CHECK(gemu_machine_save_state(s->core->machine, &a, &na));
    for (int i = 0; i < 20; i++) studio2_frame(s);
    CHECK(gemu_machine_load_state(s->core->machine, a, na));
    CHECK(gemu_machine_save_state(s->core->machine, &b, &nb));
    CHECK(na == nb && !memcmp(a, b, na));
    free(b);
    CHECK(gemu_machine_load_state(t->core->machine, a, na));
    free(a);
    for (int i = 0; i < 30; i++) { studio2_frame(s); studio2_frame(t); }
    CHECK(!memcmp(s->ram, t->ram, sizeof s->ram) && !memcmp(s->vram, t->vram, sizeof s->vram) &&
          s->cpu->cycle_count == t->cpu->cycle_count);
    rca_studio2_destroy(t);
    rca_studio2_destroy(s);

    /* the Pecom's and Destroyer's state, with the beam in the middle of a frame */
    /* (one machine at a time: two don't fit in DOS) */
    RcaConfig pc = rca_config(RCA_MACHINE_PECOM32, RCA_VGA_CDP1869);
    RcaPecom32State *p = rca_pecom32_create(&pc);
    uint8_t *snap = malloc(PECOM32_RAM1_SIZE), page[sizeof p->vis->page_ram];
    CHECK(p && snap);
    /* the VIS at PAL: the display lines 44-259, 14 machine cycles a line */
    CHECK(p->vis->t_predisplay == 43 * 14 && p->vis->t_display == 44 * 14 &&
          cdp1869_display_end(p->vis) == 260 * 14 && cdp1869_next_edge(p->vis, 0) == 43 * 14 &&
          cdp1869_next_edge(p->vis, 260 * 14) == PECOM32_MCYCLES_PER_FRAME);
    for (int i = 0; i < 30; i++) pecom_frame(p);
    gemu_machine_run_until(p->core->machine, gemu_machine_time(p->core->machine) + gemu_clocks(PECOM_MCYCLE_HZ, 1000));
    CHECK(p->frame_cycle >= 1000);
    CHECK(gemu_machine_save_state(p->core->machine, &a, &na));
    uint32_t fc = p->frame_cycle;
    for (int i = 0; i < 10; i++) pecom_frame(p);
    memcpy(snap, p->ram1, PECOM32_RAM1_SIZE);
    memcpy(page, p->vis->page_ram, sizeof page);
    uint32_t cyc = p->cpu->cycle_count;
    rca_pecom32_destroy(p);
    p = rca_pecom32_create(&pc);
    CHECK(p && gemu_machine_load_state(p->core->machine, a, na));
    free(a);
    CHECK(!p->boot_mirror && p->frame_cycle == fc);
    for (int i = 0; i < 10; i++) pecom_frame(p);
    CHECK(!memcmp(p->ram1, snap, PECOM32_RAM1_SIZE) && p->cpu->cycle_count == cyc &&
          !memcmp(p->vis->page_ram, page, sizeof page));
    rca_pecom32_destroy(p);

    /* typed characters: the Pecom's key and its SHIFT/CAPS lines, and the
     * host key that types it */
    static const struct { char c; const char *key; int mode; const char *host; } typed[] = {
        { 'a',  "a",      PECOM_TYPE_LOWER, "a" },      { 'P',  "p", PECOM_TYPE_UPPER, "p" },
        { '7',  "7",      PECOM_TYPE_LOWER, "7" },      { ':',  ":", PECOM_TYPE_LOWER, ";" },
        { '*',  ":",      PECOM_TYPE_SHIFT, "8" },      { '+',  ";", PECOM_TYPE_SHIFT, "=" },
        { '-',  "=",      PECOM_TYPE_SHIFT, "-" },      { '"',  "2", PECOM_TYPE_SHIFT, "'" },
        { '\'', "7",      PECOM_TYPE_SHIFT, "'" },      { '<',  ",", PECOM_TYPE_SHIFT, "," },
        { '?',  "/",      PECOM_TYPE_SHIFT, "/" },      { ' ',  "Space", PECOM_TYPE_LOWER, "Space" },
        { '\r', "Return", PECOM_TYPE_LOWER, "Return" }, { '\b', "End", PECOM_TYPE_LOWER, "Backspace" },
    };
    for (size_t i = 0; i < sizeof typed / sizeof typed[0]; i++) {
        const char *key, *host;
        int mode;
        CHECK(pecom_typed((uint8_t)typed[i].c, &key, &mode, &host) && !strcmp(key, typed[i].key) &&
              mode == typed[i].mode && !strcmp(host, typed[i].host));
    }
    {
        const char *key, *host;
        int mode;
        CHECK(!pecom_typed('@', &key, &mode, &host) && !pecom_typed('[', &key, &mode, &host) &&
              !pecom_typed(0x1B, &key, &mode, &host) && !pecom_typed(0xE9, &key, &mode, &host));
    }

    RcaConfig dc = rca_config(RCA_MACHINE_DESTROYER, RCA_VGA_CDP1869);
    RcaDestroyerState *d = rca_destroyer_create(&dc);
    CHECK(d);
    /* the VIS's beam on this board (emma02's countdown, turned around) */
    CHECK(DESTROYER_MCYCLES_PER_FRAME == 8947 && d->vis->t_predisplay == 1234 &&
          d->vis->t_display == 1262 && cdp1869_display_end(d->vis) == 8947 - (7685 - 6194));
    for (int i = 0; i < 30; i++) destroyer_frame(d);
    d->in1 = 0x12;
    gemu_machine_run_until(d->core->machine, gemu_machine_time(d->core->machine) + gemu_clocks(DESTROYER_MCYCLE_HZ, 3000));
    CHECK(gemu_machine_save_state(d->core->machine, &a, &na));
    fc = d->frame_cycle;
    for (int i = 0; i < 10; i++) destroyer_frame(d);
    for (unsigned i = 0; i < 0x1000; i++) snap[i] = d->mem[0x2000 + i];
    cyc = d->cpu->cycle_count;
    rca_destroyer_destroy(d);
    d = rca_destroyer_create(&dc);
    CHECK(d && gemu_machine_load_state(d->core->machine, a, na));
    free(a);
    CHECK(d->in1 == 0x12 && d->frame_cycle == fc);
    for (int i = 0; i < 10; i++) destroyer_frame(d);
    bool same = d->cpu->cycle_count == cyc;
    for (unsigned i = 0; i < 0x1000; i++) same = same && snap[i] == d->mem[0x2000 + i];
    CHECK(same);
    free(snap);
    rca_destroyer_destroy(d);
}

int main(void) {
    rca_script();
    CHECK(at_line == N_GOLDEN);
    core_checks();
    remove("S2.ROM");
    remove("PECOM.ROM");
    remove("PECOM2.ROM");
    remove("DESTROY.ROM");
    printf("rca_core: %u checks passed\n", checks);
    return 0;
}
