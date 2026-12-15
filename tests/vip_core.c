/*
 * The COSMAC VIP, 16-bit, against GEMU itself (2ffcb42, 64-bit Linux):
 * vip_golden.inc is what GEMU reports for the programs, keys and tapes of
 * vip_script.inc - memory, picture, registers, flags and how many machine
 * cycles and instructions went by.  GEMU steps its CPU a machine cycle at a
 * time, this port an instruction at a time.
 * (With GEMU's later fix to the CDP1861: in 2ffcb42 itself the picture
 * drifts, see vga/rca/cdp1861.c.)
 */
#include "../hardware/machine/rca/machine_vip.c"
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
void     gemu_display_wait(GemuDisplay *d) { (void)d; }
bool     gemu_display_should_quit(const GemuDisplay *d) { (void)d; return true; }
bool     gemu_display_reset_requested(const GemuDisplay *d) { (void)d; return false; }
void     gemu_display_clear_flags(GemuDisplay *d) { (void)d; }
bool     gemu_display_is_paused(const GemuDisplay *d) { (void)d; return false; }
void     gemu_display_set_input(GemuDisplay *d, const GemuDisplayConfig *c) { (void)d; (void)c; }

/* A sound card that counts. */
static unsigned played, stopped, last_ms;
GemuToneOut *gemu_tone_open(const char *who, unsigned hz) { (void)who; (void)hz; return (GemuToneOut *)&played; }
void gemu_tone_close(GemuToneOut *t) { (void)t; }
void gemu_tone_play(GemuToneOut *t, unsigned ms) { if (t) { played++; last_ms = ms; } }
void gemu_tone_stop(GemuToneOut *t) { if (t) stopped++; }

typedef char far_16_bit_build[sizeof(int) == 2 && sizeof(void *) == 4 ? 1 : -1];

static unsigned checks;
#define CHECK(expr) do { checks++; if (!(expr)) { \
    printf("FAILED: %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

static const char *const golden[] = {
#include "vip_golden.inc"
};
static unsigned at_line;

static void line(const char *l) {
    checks++;
    if (at_line >= sizeof golden / sizeof golden[0] || strcmp(l, golden[at_line]) != 0) {
        printf("FAILED: line %u\n  here %s\n  GEMU %s\n", at_line + 1, l,
               at_line < sizeof golden / sizeof golden[0] ? golden[at_line] : "(no more)");
        exit(1);
    }
    at_line++;
}

static const uint8_t *pixels(RcaVipState *s, uint32_t *n, uint8_t *mask) {
    const GemuBitmap *b = gemu_screen_render(s->core->screen);
    *n = (uint32_t)b->width * b->height;
    *mask = (uint8_t)b->mask;
    return b->pix;
}

#define VIP_RUNS 60
#include "vip_script.inc"

/* The monitor's sessions: its output (mon_text) against GEMU's, a line at
 * a time. */
static const char *const mon_golden[] = {
#include "vip_mon_golden.inc"
};
static unsigned mon_at;

static void mon_note(const char *text) { mon_sink(NULL, text); }
static void mon_flush(void) {
    char *l = mon_text, *nl;
    while ((nl = strchr(l, '\n')) != NULL) {
        *nl = 0;
        checks++;
        if (mon_at >= sizeof mon_golden / sizeof mon_golden[0] || strcmp(l, mon_golden[mon_at]) != 0) {
            printf("FAILED: monitor line %u\n  here %s\n  GEMU %s\n", mon_at + 1, l,
                   mon_at < sizeof mon_golden / sizeof mon_golden[0] ? mon_golden[mon_at] : "(no more)");
            exit(1);
        }
        mon_at++;
        l = nl + 1;
    }
    memmove(mon_text, l, strlen(l) + 1);
}
static void mon_begin(RcaVipState *s) { gemu_monitor_start(s->monitor); }
static void mon_reset(RcaVipState *s) { rca_vip_reset(s); }
#include "vip_monitor_script.inc"

static void state_checks(void) {
    RcaConfig c = vip_config(RCA_VGA_CDP1861, RCA_KEYBOARD_KEYPAD);
    RcaVipState *s = rca_vip_create(&c), *t = rca_vip_create(&c);
    uint8_t *a, *b;
    size_t na, nb;
    CHECK(s && t);
    memcpy(s->mem, standin, sizeof standin);
    memset(t->mem + 0x4000, 0x55, 0x1000);                /* goes: not in the state */
    for (int i = 0; i < 61; i++) vip_frame(s);
    GemuTime t0 = gemu_machine_time(s->core->machine);
    uint32_t c0 = s->cpu->cycle_count;
    for (int i = 0; i < 60; i++) vip_frame(s);
    CHECK(s->cpu->cycle_count - c0 == 60UL * CDP1861_MCYCLES_PER_FRAME);
    CHECK(gemu_machine_time(s->core->machine) - t0 == 60 * gemu_clocks(VIP_MCYCLE_HZ, CDP1861_MCYCLES_PER_FRAME));
    /* in the middle of a line's DMA */
    while (!s->cpu->dma_count)
        gemu_machine_run_until(s->core->machine, gemu_machine_time(s->core->machine) + gemu_clocks(VIP_MCYCLE_HZ, 1));
    CHECK(gemu_machine_save_state(s->core->machine, &a, &na));
    for (int i = 0; i < 20; i++) vip_frame(s);
    CHECK(gemu_machine_load_state(s->core->machine, a, na));
    CHECK(gemu_machine_save_state(s->core->machine, &b, &nb));
    CHECK(na == nb && !memcmp(a, b, na));
    CHECK(gemu_machine_load_state(t->core->machine, a, na));
    free(a);
    free(b);
    for (int i = 0; i < 30; i++) { vip_frame(s); vip_frame(t); }
    CHECK(!memcmp(s->mem, t->mem, 0x8000u) && !memcmp(s->mem + 0x8000u, t->mem + 0x8000u, 0x8000u));
    CHECK(!memcmp(s->vram, t->vram, sizeof s->vram) && s->cpu->cycle_count == t->cpu->cycle_count &&
          s->cpu->insn_count == t->cpu->insn_count && !memcmp(s->cpu->R, t->cpu->R, sizeof s->cpu->R));
    rca_vip_destroy(s);
    rca_vip_destroy(t);
}

/* The reset latch of a VIP with a monitor ROM comes back with a state. */
static void monitor_checks(void) {
    RcaConfig c = vip_config(RCA_VGA_CDP1861, RCA_KEYBOARD_KEYPAD);
    uint8_t *a;
    size_t na;
    write_monitor();
    c.roms[0].path = "VIPMON.ROM";
    c.roms[0].addr = 0x8000;
    c.n_roms = 1;
    RcaVipState *s = rca_vip_create(&c);
    CHECK(s && s->real_wiring && s->boot && s->cpu->mem_read == vip_boot_read);
    CHECK(gemu_machine_save_state(s->core->machine, &a, &na));
    s->keys[7] = 1;
    vip_frame(s);
    CHECK(!s->boot && !s->cpu->mem_read && s->key_latch == 7 && s->mem[0x501] == 1);
    CHECK(gemu_machine_load_state(s->core->machine, a, na));
    CHECK(s->boot && s->cpu->mem_read == vip_boot_read && s->key_latch == 0 && !s->mem[0x501]);
    vip_frame(s);
    CHECK(!s->boot && !s->cpu->mem_read && s->mem[0x501] == 1);
    rca_vip_reset(s);
    CHECK(s->boot && s->vdc->int_with_display && s->cpu->mem_read == vip_boot_read);
    rca_vip_destroy(s);
    free(a);
    c.has_start_addr = true;                 /* told to start somewhere else: as without one */
    c.start_addr = 0;
    s = rca_vip_create(&c);
    CHECK(s && !s->real_wiring && !s->boot && !s->cpu->mem_read);
    rca_vip_destroy(s);
    remove("VIPMON.ROM");
}

/* Q's tone, by the frame. */
static void sound_checks(void) {
    static const uint8_t idle[] = { 0x00, 0x30, 0x00 };
    RcaConfig c = vip_config(RCA_VGA_CDP1861, RCA_KEYBOARD_KEYPAD);
    c.sound_hw = RCA_SOUND_PCSPK;
    RcaVipState *s = rca_vip_create(&c);
    CHECK(s);
    memcpy(s->mem, idle, sizeof idle);
    vip_frame(s);
    CHECK(!played && !stopped);
    vip_q_out(1, s);
    for (int i = 0; i < 30; i++) vip_frame(s);
    CHECK(played == 30 && !stopped && last_ms < 600);
    for (int i = 0; i < 300; i++) vip_frame(s);
    CHECK(played == 330 && !stopped && last_ms >= 200);
    vip_q_out(0, s);
    vip_frame(s);
    CHECK(played == 330 && stopped == 1);
    vip_q_out(1, s);
    vip_frame(s);
    CHECK(played == 331 && last_ms == VIP_TONE_MS);
    rca_vip_reset(s);                       /* Q goes off */
    vip_frame(s);
    CHECK(played == 331 && stopped == 2);
    rca_vip_destroy(s);
}

/* ROM images: 64 KB of one, and one that doesn't fit. */
static void rom_checks(void) {
    static uint8_t block[256];
    FILE *f = fopen("BIG.ROM", "wb");
    CHECK(f);
    for (unsigned i = 0; i < 256; i++) {
        memset(block, (int)i, sizeof block);
        CHECK(fwrite(block, 1, sizeof block, f) == sizeof block);
    }
    fclose(f);
    RcaConfig c = vip_config(RCA_VGA_CDP1861, RCA_KEYBOARD_KEYPAD);
    c.roms[0].path = "BIG.ROM";
    c.n_roms = 1;
    c.has_start_addr = true;
    c.start_addr = 0x8000;
    RcaVipState *s = rca_vip_create(&c);
    CHECK(s);
    CHECK(s->mem[0] == 0 && s->mem[0x7FFF] == 0x7F && s->mem[0xFFFFu] == 0xFF);
    CHECK(s->cpu->R[s->cpu->P] == 0x8000 && s->cpu->state == CDP1802_S_FETCH);
    rca_vip_destroy(s);
    remove("BIG.ROM");
}

int main(void) {
    setbuf(stdout, NULL);
    script();
    CHECK(at_line == sizeof golden / sizeof golden[0]);
    state_checks();
    monitor_checks();
    sound_checks();
    rom_checks();
    mon_sessions();
    CHECK(mon_at == sizeof mon_golden / sizeof mon_golden[0]);
    printf("vip_core: %u checks passed\n", checks);
    return 0;
}
