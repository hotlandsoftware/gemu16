/*
 * Magic Fly and 7 e Mezzo, 16-bit, against GEMU itself (df4cd18, 64-bit
 * Linux): magicfly_golden.inc is what GEMU reports for the runs and monitor
 * session of magicfly_script.inc - the registers, NVRAM, video and colour
 * RAM, the picture's colours and the DAC's sound each few frames, the NVRAM
 * file, and what the monitor says.  GEMU steps the CPU an instruction at a
 * time; this port does only while the DAC is heard or there are
 * breakpoints (mf_checks: the same either way).  A Windows program: two
 * machines (each with its 64 KB screen) and the program no longer fit in
 * DOS's 640K; it writes OUT.TXT and ends Windows (tests/run_win.sh).
 */
#include "gemu/video_win16.h"           /* (windows.h, first) */
#include "gemu/audio_out.h"
static GemuAudioOut *mf_audio_open(const char *who, long rate);
static void mf_audio_queue(GemuAudioOut *a, const float *samples, size_t n);
static void mf_audio_close(GemuAudioOut *a);
#define gemu_audio_open  mf_audio_open
#define gemu_audio_queue mf_audio_queue
#define gemu_audio_close mf_audio_close
#include "../hardware/machine/mos/machine_magicfly.c"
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
void     gemu_display_render_indexed(GemuDisplay *d, const uint8_t *px, const uint32_t *pal,
                                     unsigned mask, int w, int h)
    { (void)d; (void)px; (void)pal; (void)mask; (void)w; (void)h; }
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
#include "magicfly_golden.inc"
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

#define CYCLES(c)     mos6502_cycles(c)
#define INSNS(c)      mos6502_insns(c)
#define MF_RGB(s, i)  ((s)->palette[(s)->px[i]] & 0xFFFFFFUL)
#define MF_NVRAM_EXT  ".nvr"
#define MF_DISPLAY    GEMU_DISPLAY_WIN16

static void con_drop(const char *text, bool err, void *ud) { (void)text; (void)err; (void)ud; }
#define QUIET(expr) do { gemu_console_tap(con_drop, NULL); expr; gemu_console_tap(NULL, NULL); } while (0)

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

#include "magicfly_script.inc"

/* ── What isn't GEMU's to say ────────────────────────────────────────────── */

static uint32_t mf_hash_state(MagicflyState *s) {
    uint32_t h = 2166136261UL;
    for (unsigned i = 0; i < MAGICFLY_NVRAM_SIZE; i++) h = mhash(h, s->nvram[i]);
    for (unsigned i = 0; i < MAGICFLY_VRAM_SIZE; i++)
        h = mhash(mhash(h, s->videoram[i]), s->colorram[i]);
    h = mhash(mhash(mhash(mhash(h, s->cpu->A), s->cpu->X), s->cpu->SP), s->cpu->P);
    return mhash(mhash(h, (uint8_t)s->cpu->PC), (uint8_t)(s->cpu->PC >> 8));
}

/* Silent, the CPU's own runs; with a breakpoint nobody reaches, an
 * instruction at a time: the same.  A state saved and loaded into another
 * machine runs on the same. */
static void mf_checks(void) {
    MosConfig c = mf_config(false, false, NULL);
    MagicflyState *s, *t;
    char path[40];
    mf_write("MF-PRG.ROM", mos_standin_magicfly_prg, sizeof mos_standin_magicfly_prg);
    mf_write("MF-GFX0.ROM", mos_standin_magicfly_gfx0, sizeof mos_standin_magicfly_gfx0);
    mf_write("MF-GFX1.ROM", mos_standin_magicfly_gfx1, sizeof mos_standin_magicfly_gfx1);
    mf_write("MF-GFX2.ROM", mos_standin_magicfly_gfx2, sizeof mos_standin_magicfly_gfx2);
    mf_nvram_path(path, sizeof path, false);
    QUIET(s = magicfly_create(&c));
    QUIET(t = magicfly_create(&c));
    CHECK(s && t);
    CHECK(gemu_monitor_enqueue_command(t->monitor, "break 1fff"));
    while (gemu_monitor_poll(t->monitor) != GEMU_MON_NONE) {}
    for (int f = 0; f < 25; f++) {
        mf_frame(s, 0, f == 3);
        mf_frame(t, 0, f == 3);
    }
    CHECK(mf_hash_state(s) == mf_hash_state(t) && s->cpu->cycle_count == t->cpu->cycle_count &&
          s->cpu->insn_count == t->cpu->insn_count && s->frame == t->frame);
    for (unsigned i = 0; i < (unsigned)MAGICFLY_FB_WIDTH * MAGICFLY_FB_HEIGHT; i++)
        CHECK(s->px[i] == t->px[i]);
    QUIET(magicfly_destroy(t));

    uint8_t *st;
    size_t n;
    CHECK(gemu_machine_save_state(s->core->machine, &st, &n));
    for (int f = 0; f < 6; f++) mf_frame(s, 0, false);
    uint32_t hs = mf_hash_state(s), cyc = s->cpu->cycle_count;
    uint64_t fr = s->frame;
    QUIET(magicfly_destroy(s));
    QUIET(t = magicfly_create(&c));
    CHECK(t && gemu_machine_load_state(t->core->machine, st, n));
    free(st);
    for (int f = 0; f < 6; f++) mf_frame(t, 0, false);
    CHECK(mf_hash_state(t) == hs && t->cpu->cycle_count == cyc && t->frame == fr);
    QUIET(magicfly_destroy(t));
    remove(path);
    remove("MF-PRG.ROM");
    remove("MF-GFX0.ROM");
    remove("MF-GFX1.ROM");
    remove("MF-GFX2.ROM");
}

static void win_done(void) {
    fflush(stdout);
    ExitWindows(0, 0);
}

int PASCAL WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    (void)inst; (void)prev; (void)cmd; (void)show;
    if (!freopen("OUT.TXT", "w", stdout)) return 1;
    atexit(win_done);
    magicfly_script();
    CHECK(at_line == N_GOLDEN);
    mf_checks();
    printf("magicfly_core: %u checks passed\n", checks);
    return 0;
}
