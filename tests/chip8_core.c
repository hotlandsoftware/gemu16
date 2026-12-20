/*
 * The CHIP-8 machine, 16-bit: GEMU's tests/chip8_core.c, built as a DOS
 * program with the emulator's own compiler settings and run in DOSBox-X
 * (make check).
 *
 * "golden" below is what GEMU itself (2ffcb42, 64-bit Linux) reports for the
 * same programs, keys and frames: the memory and the display (as FNV-1a),
 * every register and the instruction count.
 */
#include "../hardware/machine/chip8/machine_chip8.c"
#include "gemu/dev/state.h"
#include "octo.h"
#include <stdarg.h>

/* ── The parts of GEMU it's built without ────────────────────────────────── */
#include "mon_stubs.inc"
GemuDisplay *gemu_display_create(GemuDisplayType t, const GemuDisplayConfig *c) { (void)t; (void)c; return NULL; }
void     gemu_display_destroy(GemuDisplay *d) { (void)d; }
void     gemu_display_render_indexed(GemuDisplay *d, const uint8_t *px, const uint32_t *pal,
                                     unsigned mask, int w, int h)
    { (void)d; (void)px; (void)pal; (void)mask; (void)w; (void)h; }
uint32_t gemu_display_poll(GemuDisplay *d) { (void)d; return 0; }
uint32_t gemu_display_last_pressed(const GemuDisplay *d) { (void)d; return 0; }
void     gemu_display_wait(GemuDisplay *d) { (void)d; }
bool     gemu_display_should_quit(const GemuDisplay *d) { (void)d; return true; }
bool     gemu_display_reset_requested(const GemuDisplay *d) { (void)d; return false; }
void     gemu_display_clear_flags(GemuDisplay *d) { (void)d; }
bool     gemu_display_is_paused(const GemuDisplay *d) { (void)d; return false; }
uint32_t gemu_host_ms(void) { return 0; }
void     gemu_sleep_ms(unsigned ms) { (void)ms; }
void     gemu_exit(int code) { exit(code); }
bool     gemu_path_has_ext(const char *path, const char *ext) {
    size_t n = strlen(path), e = strlen(ext);
    return n >= e && strcmp(path + n - e, ext) == 0;
}

/* A sound card that counts, or none. */
static bool card = true;
static unsigned opened, closed, played, stopped, last_ms;
GemuToneOut *gemu_tone_open(const char *who, unsigned hz) {
    (void)who; (void)hz;
    opened++;
    return card ? (GemuToneOut *)&card : NULL;
}
void gemu_tone_close(GemuToneOut *t) { if (t) closed++; }
void gemu_tone_play(GemuToneOut *t, unsigned ms) { if (t) { played++; last_ms = ms; } }
void gemu_tone_stop(GemuToneOut *t) { if (t) stopped++; }

/* the emulator's model, or this tests nothing */
typedef char far_16_bit_build[sizeof(int) == 2 && sizeof(void *) == 4 ? 1 : -1];

static unsigned checks;
#define CHECK(expr) do { checks++; if (!(expr)) { \
    printf("FAILED: line %d: %s\n", __LINE__, #expr); exit(1); \
} } while (0)

/* 200: CLS; VA=0 VB=5 I=font '0'
 * 208: loop: DRW VA,VB,5; VA+=6; if VA!=60 skip to nowrap; VA=0 VB+=6
 * 214: nowrap: V0=3; DT=V0; ST=V0
 * 21A: wait: V1=DT; until V1==0
 * 220: V2=RND; I=300h; store V0-V4; V3=5; if key 5 is held: V4=K
 * 22E: nokey: VC++; back to loop until VC==32; then V5=K; VC=0; CLS; loop */
static const unsigned char standin[] = {
    0x00, 0xE0, 0x6A, 0x00, 0x6B, 0x05, 0xA0, 0x50, 0xDA, 0xB5, 0x7A, 0x06, 0x3A, 0x3C,
    0x12, 0x14, 0x6A, 0x00, 0x7B, 0x06, 0x60, 0x03, 0xF0, 0x15, 0xF0, 0x18, 0xF1, 0x07,
    0x31, 0x00, 0x12, 0x1A, 0xC2, 0xFF, 0xA3, 0x00, 0xF4, 0x55, 0x63, 0x05, 0xE3, 0x9E,
    0x12, 0x2E, 0xF4, 0x0A, 0x7C, 0x01, 0x3C, 0x20, 0x12, 0x08, 0xF5, 0x0A, 0x6C, 0x00,
    0x00, 0xE0, 0x12, 0x08,
};

static uint32_t hash(const uint8_t *p, size_t n) {
    uint32_t h = 2166136261UL;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619UL;
    return h;
}

static void report(Chip8Machine *s, int frames, char *o, size_t len) {
    const Chip8State *c = s->cpu;
    int n = snprintf(o, len, "%d %08lX %08lX %03X %03X %X %02X %02X %d ", frames,
                     (unsigned long)hash(c->mem, sizeof c->mem),
                     (unsigned long)hash(c->vram, sizeof c->vram),
                     c->PC, c->I, c->SP, c->delay, c->sound, c->wait_key);
    for (int r = 0; r < 16; r++) n += snprintf(o + n, len - n, "%02X", c->V[r]);
    snprintf(o + n, len - n, " %lu", (unsigned long)c->insn_count);
}

static const char *const golden[] = {
#include "chip8_golden.inc"
};

/* The keypad: key 5 held over frames 40-49 (SKP: the program waits for a
 * key), 7 pressed at 60; A pressed at 200 and 400 (the round's end wait);
 * for the demo, 9 (right), 5 (up) and D held for a while too. */
static void keys_at(int f, uint32_t *held, uint32_t *pressed) {
    *held = (f >= 40 && f < 50) ? 1UL << 5 : 0;
    *pressed = f == 60 ? 1UL << 7 : (f == 200 || f == 400) ? 1UL << 0xA : 0;
    if (f >= 210 && f < 240) *held |= 1UL << 9;
    if (f >= 290 && f < 310) *held |= 1UL << 0xD;
    *held |= *pressed;
}

static Chip8Config config(const char *path, int cpf) {
    Chip8Config c;
    memset(&c, 0, sizeof c);
    c.rom_path = path;
    c.cpu_hz = cpf;
    c.fg_argb = 0xFFFFFFFFUL;
    c.bg_argb = 0xFF000000UL;
    return c;
}

/* Run a program over the script, next to GEMU's report of it. */
static int play(const char *path, int cpf, int g) {
    static const int at[] = { 1, 10, 45, 61, 100, 200, 225, 300, 500 };
    Chip8Config c = config(path, cpf);
    Chip8Machine *s = chip8_machine_create(&c);
    CHECK(s);
    int done = 0;
    for (size_t i = 0; i < sizeof at / sizeof at[0]; i++, g++) {
        char line[160];
        while (done < at[i]) {
            uint32_t held, pressed;
            keys_at(done, &held, &pressed);
            chip8_set_keys(s, held);
            chip8_frame(s, pressed);
            done++;
        }
        report(s, done, line, sizeof line);
        checks++;
        if (strcmp(line, golden[g]) != 0) {
            printf("FAILED: %s\n  here %s\n  GEMU %s\n", path, line, golden[g]);
            exit(1);
        }
    }
    chip8_machine_destroy(s);
    return g;
}

/* The machine saved in the middle of the demo's script and loaded into
 * another machine, which then goes on just as the first: timers, frames,
 * keys, the blocks of a program it wasn't loaded with. */
static void state_checks(void) {
    Chip8Config c = config("DEMO.8o", OCTO_DEFAULT_CPF), d = config("CHIP8.CH8", OCTO_DEFAULT_CPF);
    Chip8Machine *a = chip8_machine_create(&c), *b = chip8_machine_create(&d);
    uint8_t *st;
    size_t n;
    CHECK(a && b);
    for (int f = 0; f < 222; f++) {
        uint32_t held, pressed;
        keys_at(f, &held, &pressed);
        chip8_set_keys(a, held);
        chip8_frame(a, pressed);
        if (f < 50) chip8_frame(b, 0);
    }
    CHECK(gemu_machine_save_state(a->machine, &st, &n));
    CHECK(!gemu_machine_load_state(b->machine, st, n - 1));       /* cut off: refused */
    CHECK(gemu_machine_load_state(b->machine, st, n));
    CHECK(gemu_machine_time(a->machine) == gemu_machine_time(b->machine));
    free(st);
    for (int f = 222; f < 500; f++) {
        char la[160], lb[160];
        uint32_t held, pressed;
        keys_at(f, &held, &pressed);
        chip8_set_keys(a, held);
        chip8_frame(a, pressed);
        chip8_set_keys(b, held);
        chip8_frame(b, pressed);
        if (f % 20) continue;
        report(a, f, la, sizeof la);
        report(b, f, lb, sizeof lb);
        CHECK(!strcmp(la, lb));
        CHECK(!memcmp(gemu_screen_render(a->screen)->pix, b->cpu->vram, sizeof b->cpu->vram));
    }
    chip8_machine_destroy(a);
    chip8_machine_destroy(b);
}

/* One instruction at 200h on a bare CPU. */
static Chip8State *one(Chip8State *q, uint16_t op, bool shift, bool jump) {
    memset(q, 0, sizeof *q);
    q->quirk_shift = shift;
    q->quirk_jump = jump;
    q->PC = 0x200;
    q->mem[0x200] = (uint8_t)(op >> 8);
    q->mem[0x201] = (uint8_t)op;
    q->V[1] = 0x81; q->V[2] = 0x43; q->V[0] = 0x10; q->V[3] = 0x05;
    return q;
}

/* -quirk-shift and -quirk-jump: the VIP's behaviour, then SCHIP's */
static void quirk_checks(void) {
    Chip8State *qp = malloc(sizeof *qp);
    CHECK(qp);
#define q (*qp)
    chip8_exec_one(one(&q, 0x8126, false, false));      /* V1 = V2 >> 1, VF = V2 bit 0 */
    CHECK(q.V[1] == 0x21 && q.V[0xF] == 1 && q.V[2] == 0x43 && q.PC == 0x202);
    chip8_exec_one(one(&q, 0x8126, true, false));       /* V1 >>= 1 */
    CHECK(q.V[1] == 0x40 && q.V[0xF] == 1);
    chip8_exec_one(one(&q, 0x812E, false, false));      /* V1 = V2 << 1, VF = V2 bit 7 */
    CHECK(q.V[1] == 0x86 && q.V[0xF] == 0);
    chip8_exec_one(one(&q, 0x812E, true, false));       /* V1 <<= 1 */
    CHECK(q.V[1] == 0x02 && q.V[0xF] == 1);
    chip8_exec_one(one(&q, 0x8F16, false, false));      /* VF is the flag, written last */
    CHECK(q.V[0xF] == 1);
    chip8_exec_one(one(&q, 0xB300, false, false));      /* NNN + V0 */
    CHECK(q.PC == 0x310);
    chip8_exec_one(one(&q, 0xB300, false, true));       /* XNN + VX: 300h + V3 */
    CHECK(q.PC == 0x305);
    chip8_exec_one(one(&q, 0xBFFF, false, false));      /* 12-bit wrap */
    CHECK(q.PC == 0x00F);
#undef q
    free(qp);
}

/* Programs gone wrong must come back: on Windows 3.1 a loop that doesn't
 * end, or a write past a segment, takes everything down. */
static void stray_checks(void) {
    static const unsigned char end[] = { 0x1F, 0xFF };              /* JP FFF */
    static const unsigned char ret[] = { 0x00, 0xEE };              /* RET, nothing called */
    static const unsigned char call[] = { 0x22, 0x00 };             /* calls itself for ever */
    static const unsigned char bcd[] = { 0xAF, 0xFF, 0xF0, 0x33, 0x12, 0x00 };   /* I = FFF; BCD */
    static const struct { const unsigned char *p; size_t n; } progs[] = {
        { end, sizeof end }, { ret, sizeof ret }, { call, sizeof call }, { bcd, sizeof bcd } };
    for (size_t i = 0; i < sizeof progs / sizeof progs[0]; i++) {
        FILE *f = fopen("STRAY.CH8", "wb");
        CHECK(f && fwrite(progs[i].p, 1, progs[i].n, f) == progs[i].n);
        fclose(f);
        Chip8Config c = config("STRAY.CH8", 10);
        Chip8Machine *s = chip8_machine_create(&c);
        CHECK(s);
        for (int k = 0; k < 300; k++) chip8_frame(s, 0);
        int lit = 0;
        for (int k = 0; k < CHIP8_DISPLAY_W * CHIP8_DISPLAY_H; k++) lit += s->cpu->vram[k];
        CHECK(lit == 0);
        chip8_machine_destroy(s);
    }
    remove("STRAY.CH8");
}

/* The tone: from the frame the program sets the sound timer, for as many
 * frames as it set. */
static void sound_checks(void) {
    /* 5 frames' wait, ST = 60, then a key wait: the timer runs on */
    static const char src[] = ": main v0 := 5 delay := v0 loop v0 := delay if v0 != 0 then again "
                              "v0 := 60 buzzer := v0 v1 := key loop again";
    FILE *f = fopen("BEEPS.8o", "w");
    CHECK(f && fputs(src, f) >= 0);
    fclose(f);
    Chip8Config c = config("BEEPS.8o", 30);
    Chip8Machine *s = chip8_machine_create(&c);
    CHECK(s);
    opened = closed = played = stopped = 0;
    int k = 0;
    for (; k < 4; k++) chip8_frame(s, 0);
    CHECK(opened == 0);                       /* the card is left alone until then */
    while (!opened && k < 10) { chip8_frame(s, 0); k++; }
    CHECK(opened == 1 && played == 1 && last_ms == 1000);
    for (k = 1; k < 60; k++) chip8_frame(s, 0);
    CHECK(played == 60 && last_ms == 16 && stopped == 0);
    for (k = 0; k < 10; k++) chip8_frame(s, 0);
    CHECK(played == 60 && stopped == 1 && opened == 1);
    gemu_beeper_off(&s->beeper);                       /* as a pause does */
    chip8_frame(s, 0);
    CHECK(closed == 1 && opened == 1 && stopped == 1);
    s->cpu->sound = 3;                        /* paused during a tone: it goes on after */
    chip8_frame(s, 0);
    gemu_beeper_off(&s->beeper);
    chip8_frame(s, 0);
    CHECK(opened == 3 && closed == 2 && played == 62 && last_ms == 33);
    chip8_frame(s, 0); chip8_frame(s, 0);
    CHECK(stopped == 2);
    gemu_beeper_off(&s->beeper);
    s->cpu->sound = 3;                        /* no card: a try a tone, and it runs on */
    card = false;
    for (k = 0; k < 4; k++) chip8_frame(s, 0);
    CHECK(opened == 4 && s->cpu->sound == 0 && played == 63);
    s->cpu->sound = 255;                      /* a long one: a try a second */
    for (k = 0; k < 60; k++) chip8_frame(s, 0);
    CHECK(opened == 5 && played == 63);
    card = true;
    chip8_frame(s, 0);
    CHECK(opened == 6 && played == 64 && last_ms == 3250);
    s->cpu->sound = 255;
    chip8_frame(s, 0);
    CHECK(last_ms == 4250 && last_ms <= GEMU_TONE_MAX_MS);
    chip8_machine_destroy(s);
    CHECK(closed == 4);
    remove("BEEPS.8o");
}

/* Octo: errors, and the things the port's tables do differently. */
static int octo(const char *src, uint8_t *out, char *err) {
    err[0] = 0;
    return octo_compile(src, out, CHIP8_MEM_SIZE - CHIP8_ROM_BASE, err, 256);
}

static void octo_checks(void) {
    uint8_t *out = malloc(CHIP8_MEM_SIZE);
    char err[256];
    CHECK(out);
    /* a macro's last word, its argument, in a macro's last word */
    CHECK(octo(":macro set R V { R := V } :macro both V { set v1 V set v2 V } both 7 : main exit",
               out, err) == 6);
    CHECK(out[0] == 0x61 && out[1] == 7 && out[2] == 0x62 && out[3] == 7);
    /* forward and backward labels */
    CHECK(octo("jump end-it : back 1 2 : end-it jump back", out, err) == 6);
    CHECK(out[0] == 0x12 && out[1] == 0x04 && out[4] == 0x12 && out[5] == 0x02);
    CHECK(octo("jump nowhere", out, err) == -1 && strstr(err, "nowhere"));
    CHECK(octo("loop", out, err) == -1 && strstr(err, "unclosed"));
    CHECK(octo(":macro m { m } m", out, err) == -1 && strstr(err, "recursion"));
    CHECK(octo(":org 0xFFF 1 2", out, err) == -1 && strstr(err, "overflow"));
    /* 1000 labels: GEMU's table of them wouldn't fit a segment */
    char *src = malloc(20000), *p = src;
    CHECK(src);
    for (int i = 0; i < 1000; i++) p += sprintf(p, ": label%d %d ", i, i & 0xFF);
    strcpy(p, "jump label999");
    CHECK(octo(src, out, err) == 1002);
    CHECK(out[999] == (999 & 0xFF) && out[1000] == 0x15 && out[1001] == 0xE7);
    free(src);
    free(out);
}

/* The monitor's session: its output (mon_text) against GEMU's. */
static const char *const mon_golden[] = {
#include "chip8_mon_golden.inc"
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
static void mon_begin(Chip8Machine *s) { gemu_monitor_start(s->monitor); }
static Chip8Config mon_cfg;
static Chip8Machine *mon_create(const char *path) {
    mon_cfg = config(path, CHIP8_DEFAULT_CPF);
    return chip8_machine_create(&mon_cfg);
}
static void mon_step(Chip8Machine *s) { chip8_exec_single(s); }
#include "chip8_monitor_script.inc"

int main(void) {
    setbuf(stdout, NULL);
    FILE *f = fopen("CHIP8.CH8", "wb");
    CHECK(f && fwrite(standin, 1, sizeof standin, f) == sizeof standin);
    fclose(f);
    int g = play("CHIP8.CH8", CHIP8_DEFAULT_CPF, 0);
    g = play("DEMO.8o", OCTO_DEFAULT_CPF, g);
    CHECK(g == sizeof golden / sizeof golden[0]);
    state_checks();
    remove("CHIP8.CH8");
    quirk_checks();
    stray_checks();
    sound_checks();
    octo_checks();
    mon_sessions();
    CHECK(mon_at == sizeof mon_golden / sizeof mon_golden[0]);
    printf("chip8_core: %u checks passed\n", checks);
    return 0;
}
