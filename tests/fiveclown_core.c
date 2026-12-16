/*
 * Five Clown, 16-bit, against GEMU itself (df4cd18, 64-bit Linux):
 * fiveclown_golden.inc is what GEMU reports for the runs and monitor
 * session of fiveclown_script.inc - both CPUs' registers and counts, the
 * NVRAM, the sound CPU's RAM, video and colour RAM, the picture's colours,
 * the OKI's channels and sound each few frames, the NVRAM file, and what
 * the monitor says.  GEMU steps both CPUs an instruction at a time; this
 * port does only for breakpoints (the main CPU) and while the OKI is heard
 * (the sound CPU) (fc_checks: the same either way).  A Windows program:
 * the machine (its 64 KB OKI ROM and 256x256 screen) and the program
 * don't fit in DOS's 640K; it writes OUT.TXT and ends Windows
 * (tests/run_win.sh).
 */
#include "gemu/video_win16.h"           /* (windows.h, first) */
#include "gemu/audio_out.h"
static GemuAudioOut *fc_audio_open(const char *who, long rate);
static void fc_audio_queue(GemuAudioOut *a, const float *samples, size_t n);
static void fc_audio_close(GemuAudioOut *a);
#define gemu_audio_open  fc_audio_open
#define gemu_audio_queue fc_audio_queue
#define gemu_audio_close fc_audio_close
#include "../hardware/device/audio/okim6295.c"
#include "../hardware/machine/mos/machine_5clown.c"
#undef gemu_audio_open
#undef gemu_audio_queue
#undef gemu_audio_close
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
void     gemu_display_wait(GemuDisplay *d) { (void)d; }
bool     gemu_display_should_quit(const GemuDisplay *d) { (void)d; return true; }
bool     gemu_display_reset_requested(const GemuDisplay *d) { (void)d; return false; }
void     gemu_display_clear_flags(GemuDisplay *d) { (void)d; }
void     gemu_display_set_show_menubar(bool on) { (void)on; }
void     gemu_display_set_frame_skip(bool on) { (void)on; }
void     gemu_set_vm_name(const char *name) { (void)name; }
/* (GEMU's ~/.gemu: here) */
void gemu_config_path(char *out, size_t len, const char *file) { snprintf(out, len, "%s", file); }
void gemu_ensure_parent_dir(const char *path) { (void)path; }

typedef char far_16_bit_build[sizeof(int) == 2 && sizeof(void *) == 4 ? 1 : -1];

static unsigned checks;
#define CHECK(expr) do { checks++; if (!(expr)) { \
    printf("FAILED: %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

static const char *const golden[] = {
#include "fiveclown_golden.inc"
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
#define FC_RGB(s, x, y)  (fiveclown_pal(s)[(s)->px[y][x]] & 0xFFFFFFUL)
#define FC_NVRAM_EXT     ".nvr"
#define FC_DISPLAY       GEMU_DISPLAY_WIN16

/* What the machine says outside QUIET: lines GEMU would print among the
 * runs' (none, but each would be compared). */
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

#include "fiveclown_script.inc"

/* ── What isn't GEMU's to say ────────────────────────────────────────────── */

typedef struct FcSum {
    uint32_t state, pixels, main_cyc, main_insn, audio_cyc, audio_insn, snd;
    uint64_t frame;
} FcSum;

static FcSum fc_sum(FiveClownState *s) {
    FcSum m;
    const Mos6502 *c[2];
    uint32_t h = 2166136261UL, p = h;
    c[0] = s->cpu;
    c[1] = s->audiocpu;
    for (unsigned i = 0; i < FIVECLOWN_NVRAM_SIZE; i++) h = fc_hash(fc_hash(h, s->nvram[i]), s->audio_ram[i]);
    for (unsigned i = 0; i < FIVECLOWN_VRAM_SIZE; i++)
        h = fc_hash(fc_hash(h, s->videoram[i]), s->colorram[i]);
    for (int k = 0; k < 2; k++) {
        h = fc_hash(fc_hash(fc_hash(fc_hash(fc_hash(h, c[k]->A), c[k]->X), c[k]->Y), c[k]->SP), c[k]->P);
        h = fc_hash(fc_hash(h, (uint8_t)c[k]->PC), (uint8_t)(c[k]->PC >> 8));
    }
    for (int k = 0; k < 4; k++)
        h = fc_hash(fc_hash(fc_hash(h, s->oki.ch[k].playing), (uint8_t)s->oki.ch[k].pos),
                    (uint8_t)s->oki.ch[k].signal);
    for (int y = 0; y < FIVECLOWN_FB_HEIGHT; y++)
        for (int x = 0; x < FIVECLOWN_FB_WIDTH; x++) p = fc_hash(p, s->px[y][x]);
    m.state = h;
    m.pixels = p;
    m.main_cyc = s->cpu->cycle_count;
    m.main_insn = s->cpu->insn_count;
    m.audio_cyc = s->audiocpu->cycle_count;
    m.audio_insn = s->audiocpu->insn_count;
    m.snd = fc_snd_hash;
    m.frame = s->frame;
    return m;
}

static bool fc_same(const FcSum *a, const FcSum *b) {
    return a->state == b->state && a->pixels == b->pixels && a->main_cyc == b->main_cyc &&
           a->main_insn == b->main_insn && a->audio_cyc == b->audio_cyc &&
           a->audio_insn == b->audio_insn && a->snd == b->snd && a->frame == b->frame;
}

/* frames from power-on (the NVRAM file gone), with a breakpoint nobody
 * reaches or not */
static FcSum fc_run(const MosConfig *c, bool brk, int frames) {
    char path[40];
    FiveClownState *s;
    FcSum m;
    fc_nvram_path(path, sizeof path);
    remove(path);
    fc_snd_hash = 2166136261UL;
    QUIET(s = fiveclown_create(c));
    CHECK(s);
    if (brk) {
        CHECK(gemu_monitor_enqueue_command(s->monitor, "break 1fff"));
        while (gemu_monitor_poll(s->monitor) != GEMU_MON_NONE) {}
    }
    for (int f = 0; f < frames; f++) fc_frame(s, f == 7 ? GEMU_ACTION(FIVECLOWN_ACT_START) : 0, f == 3);
    m = fc_sum(s);
    QUIET(fiveclown_destroy(s));
    return m;
}

/* The CPUs' own runs, and an instruction at a time (a breakpoint nobody
 * reaches): the same, silent and heard.  A state saved and loaded into
 * another machine runs on the same. */
static void fc_checks(void) {
    MosConfig c = fc_config(false, false, NULL), o = fc_config(true, true, NULL);
    FcSum a, b;
    char path[40];
    fc_write_files();
    fc_nvram_path(path, sizeof path);

    a = fc_run(&c, false, 25);
    b = fc_run(&c, true, 25);
    CHECK(fc_same(&a, &b) && a.frame == 25);
    a = fc_run(&o, false, 25);
    b = fc_run(&o, true, 25);
    CHECK(fc_same(&a, &b) && a.frame == 25);

    for (int k = 0; k < 2; k++) {
        const MosConfig *cc = k ? &o : &c;
        FiveClownState *s;
        uint8_t *st;
        size_t n;
        remove(path);
        QUIET(s = fiveclown_create(cc));
        CHECK(s);
        for (int f = 0; f < 20; f++) fc_frame(s, 0, f == 2);
        CHECK(gemu_machine_save_state(s->core->machine, &st, &n));
        fc_snd_hash = 2166136261UL;
        for (int f = 0; f < 6; f++) fc_frame(s, 0, false);
        a = fc_sum(s);
        QUIET(fiveclown_destroy(s));
        QUIET(s = fiveclown_create(cc));
        CHECK(s && gemu_machine_load_state(s->core->machine, st, n));
        free(st);
        fc_snd_hash = 2166136261UL;
        for (int f = 0; f < 6; f++) fc_frame(s, 0, false);
        b = fc_sum(s);
        CHECK(fc_same(&a, &b) && a.frame == 26);
        QUIET(fiveclown_destroy(s));
    }

    /* the DIP switches as settings, on the bus */
    FiveClownState *u;
    c.machine_opts = "dip2=0xC7,dip4=1";
    QUIET(u = fiveclown_create(&c));
    CHECK(u && u->dip2 == 0xC7 && u->dip4 == 1 && u->dip1 == 0xFF && u->dip3 == 0xD7);
    CHECK(gemu_space_read8(u->core->bus, 0xCC00) == 0xC7 && gemu_space_read8(u->core->bus, 0xC400) == 0xFF);
    QUIET(fiveclown_destroy(u));
    remove(path);
    fc_remove_files();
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
    fiveclown_script();
    CHECK(at_line == N_GOLDEN);
    fc_checks();
    printf("fiveclown_core: %u checks passed\n", checks);
    return 0;
}
