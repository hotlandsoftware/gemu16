#include "chip8.h"
#include "gemu/memory.h"
#include "gemu/gemu_display.h"
#include "gemu/console.h"
#include "gemu/util.h"
#include "gemu/tone_out.h"
#include "octo.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static const uint8_t chip8_font[CHIP8_FONT_BYTES] = {
    0xF0, 0x90, 0x90, 0x90, 0xF0, /* 0 */
    0x20, 0x60, 0x20, 0x20, 0x70, /* 1 */
    0xF0, 0x10, 0xF0, 0x80, 0xF0, /* 2 */
    0xF0, 0x10, 0xF0, 0x10, 0xF0, /* 3 */
    0x90, 0x90, 0xF0, 0x10, 0x10, /* 4 */
    0xF0, 0x80, 0xF0, 0x10, 0xF0, /* 5 */
    0xF0, 0x80, 0xF0, 0x90, 0xF0, /* 6 */
    0xF0, 0x10, 0x20, 0x40, 0x40, /* 7 */
    0xF0, 0x90, 0xF0, 0x90, 0xF0, /* 8 */
    0xF0, 0x90, 0xF0, 0x10, 0xF0, /* 9 */
    0xF0, 0x90, 0xF0, 0x90, 0x90, /* A */
    0xE0, 0x90, 0xE0, 0x90, 0xE0, /* B */
    0xF0, 0x80, 0x80, 0x80, 0xF0, /* C */
    0xE0, 0x90, 0x90, 0x90, 0xE0, /* D */
    0xF0, 0x80, 0xF0, 0x80, 0xF0, /* E */
    0xF0, 0x80, 0xF0, 0x80, 0x80, /* F */
};

/* ── The machine ─────────────────────────────────────────────────────────────
 * The interpreter runs the frame's instructions (-hz is instructions a
 * frame); its delay and sound timers count down at each frame's end, also
 * while the program waits for a key (Fx0A).  The tone sounds while the sound
 * timer runs.  GEMU's CHIP-8 is silent; the pitch is its COSMAC VIP's. */
#define CHIP8_TONE_HZ 250

struct Chip8Machine {
    Chip8State   *cpu;
    const Chip8Config *cfg;
    uint32_t      pal[2];       /* the display's colours: off, on */
    GemuPace      pace;
    GemuToneOut  *tone;         /* opened by the program's first tone */
    bool          sounding;
    uint8_t       retry;        /* frames until the card is tried again */
};

/* ── ROM loading (raw .ch8 or compiled .8o) ──────────────────────────────── */

/* An Octo source in memory, without its comments: they can be most of a
 * file, and it has to fit a segment. */
#define SRC_MAX 60000u

static char *read_source(const char *path, char *errbuf, size_t ebsz) {
    FILE *fp = fopen(path, "r");
    if (!fp) { snprintf(errbuf, ebsz, "cannot open '%s'", path); return NULL; }
    char *src = malloc(SRC_MAX);
    if (!src) { fclose(fp); snprintf(errbuf, ebsz, "OOM"); return NULL; }
    unsigned n = 0;
    bool comment = false;
    int ch;
    while ((ch = getc(fp)) != EOF) {
        if (ch == '#') comment = true;
        if (ch == '\n') comment = false;
        if (comment) continue;
        if (n + 1 >= SRC_MAX) {
            snprintf(errbuf, ebsz, "'%s' is too long (60000 characters at most)", path);
            free(src); fclose(fp);
            return NULL;
        }
        src[n++] = (char)ch;
    }
    src[n] = '\0';
    fclose(fp);
    return src;
}

/* Returns bytes loaded, or 0 on error (fills errbuf). */
static size_t chip8_load_rom(uint8_t *mem, const char *path, char *errbuf, size_t ebsz)
{
    if (gemu_path_has_ext(path, ".8o")) {
        char *src = read_source(path, errbuf, ebsz);
        if (!src) return 0;
        int max = CHIP8_MEM_SIZE - CHIP8_ROM_BASE;
        int n = octo_compile(src, mem + CHIP8_ROM_BASE, max, errbuf, (int)ebsz);
        free(src);
        if (n == 0) snprintf(errbuf, ebsz, "'%s' has no program in it", path);
        return (n >= 0) ? (size_t)n : 0;
    }

    GemuMemory tmp;
    tmp.data = mem;
    tmp.size = CHIP8_MEM_SIZE;
    size_t rom_len = 0;
    if (!gemu_mem_load_file(&tmp, CHIP8_ROM_BASE, path, &rom_len) || !rom_len)
        { snprintf(errbuf, ebsz, "failed to load '%s'", path); return 0; }
    return rom_len;
}

/* The 60 Hz timers: at each frame's end. */
static void chip8_timers_tick(Chip8State *c) {
    if (c->delay > 0) c->delay--;
    if (c->sound > 0) c->sound--;
}

/* The frame's sound: the tone, for as long as the timer will run. */
static void chip8_sound(Chip8Machine *s) {
    bool on = s->cpu->sound > 0;
    if (!s->sounding) s->retry = 0;
    if (on && !s->tone && s->retry-- == 0) {    /* another program may have it */
        s->tone = gemu_tone_open("gemu-chip8", CHIP8_TONE_HZ);
        s->retry = CHIP8_TIMER_HZ - 1;
    }
    if (on)
        gemu_tone_play(s->tone, (unsigned)(s->cpu->sound * 1000UL / CHIP8_TIMER_HZ));
    else if (s->sounding)
        gemu_tone_stop(s->tone);
    s->sounding = on;
}

/* Silent, and the sound card is free for other programs. */
static void chip8_sound_off(Chip8Machine *s) {
    gemu_tone_close(s->tone);
    s->tone = NULL;
    s->sounding = false;        /* a tone that's still on opens it again */
}

Chip8Machine *chip8_machine_create(const Chip8Config *cfg) {
    Chip8Machine *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->cfg = cfg;
    s->pal[0] = cfg->bg_argb;
    s->pal[1] = cfg->fg_argb;
    if (!(s->cpu = calloc(1, sizeof(*s->cpu)))) {
        gemu_err("gemu-chip8: out of memory\n");
        chip8_machine_destroy(s);
        return NULL;
    }
    gemu_tb_cache_init(&s->cpu->tb_cache, free);
    s->cpu->PC = CHIP8_ROM_BASE;
    s->cpu->rng = 0xDEADBEEFUL;
    s->cpu->draw_flag = true;

    memcpy(s->cpu->mem + CHIP8_FONT_BASE, chip8_font, CHIP8_FONT_BYTES);
    s->cpu->quirk_shift = cfg->quirk_shift;
    s->cpu->quirk_jump  = cfg->quirk_jump;

    char errbuf[256] = {0};
    size_t rom_len = chip8_load_rom(s->cpu->mem, cfg->rom_path, errbuf, sizeof(errbuf));
    if (!rom_len) {
        gemu_err("gemu-chip8: %s\n", errbuf);
        chip8_machine_destroy(s);
        return NULL;
    }
    gemu_log("gemu-chip8: loaded %u bytes from '%s'\n", (unsigned)rom_len, cfg->rom_path);
    return s;
}

static void chip8_machine_reset(Chip8Machine *m, const Chip8Config *cfg) {
    Chip8State *s = m->cpu;
    memset(s->V,         0, sizeof(s->V));
    memset(s->stack,     0, sizeof(s->stack));
    memset(s->vram,      0, sizeof(s->vram));
    memset(s->keys,      0, sizeof(s->keys));
    memset(s->keys_prev, 0, sizeof(s->keys_prev));
    s->I = 0; s->PC = CHIP8_ROM_BASE; s->SP = 0;
    s->delay = 0; s->sound = 0;
    s->draw_flag = true; s->wait_key = false;
    s->insn_count = s->tb_hits = s->tb_misses = 0;

    gemu_tb_cache_flush(&s->tb_cache);

    memset(s->mem + CHIP8_ROM_BASE, 0, CHIP8_MEM_SIZE - CHIP8_ROM_BASE);
    char errbuf[256]; chip8_load_rom(s->mem, cfg->rom_path, errbuf, sizeof(errbuf));

    gemu_log("gemu-chip8: reset\n");
}

void chip8_machine_destroy(Chip8Machine *s) {
    if (!s) return;
    chip8_sound_off(s);
    if (s->cpu) gemu_tb_cache_flush(&s->cpu->tb_cache);
    free(s->cpu);
    free(s);
}

/* The keypad's keys held (bit k = key k), for SKP/SKNP. */
static void chip8_set_keys(Chip8Machine *s, uint32_t held) {
    memcpy(s->cpu->keys_prev, s->cpu->keys, CHIP8_NUM_KEYS);
    for (int k = 0; k < CHIP8_NUM_KEYS; k++)
        s->cpu->keys[k] = (uint8_t)((held >> k) & 1);
}

static uint8_t lowest_bit(uint32_t v) {
    uint8_t n = 0;
    while (!(v & 1)) { v >>= 1; n++; }
    return n;
}

/* One frame: a key pressed this frame ends a key wait (the lowest one),
 * then the machine runs the frame's time (the timers count at its end). */
static void chip8_frame(Chip8Machine *s, uint32_t pressed) {
    Chip8State *c = s->cpu;
    if (c->wait_key && pressed) {
        c->V[c->wait_reg] = lowest_bit(pressed);
        c->wait_key = false;
        c->PC += 2;
    }
    chip8_run(c, (unsigned)s->cfg->cpu_hz);
    chip8_sound(s);
    chip8_timers_tick(c);
}

/* ── Hex-keypad action table ─────────────────────────────────────────────── */
/*
 * CHIP-8 hex keypad → keyboard:
 *   Keypad   1 2 3 C     Keyboard   1 2 3 4
 *            4 5 6 D                Q W E R
 *            7 8 9 E                A S D F
 *            A 0 B F                Z X C V
 */
static const GemuActionDef chip8_actions[CHIP8_NUM_KEYS] = {
    { "0", GEMU_ACTION(0),  "x" }, { "1", GEMU_ACTION(1),  "1" },
    { "2", GEMU_ACTION(2),  "2" }, { "3", GEMU_ACTION(3),  "3" },
    { "4", GEMU_ACTION(4),  "q" }, { "5", GEMU_ACTION(5),  "w" },
    { "6", GEMU_ACTION(6),  "e" }, { "7", GEMU_ACTION(7),  "a" },
    { "8", GEMU_ACTION(8),  "s" }, { "9", GEMU_ACTION(9),  "d" },
    { "A", GEMU_ACTION(10), "z" }, { "B", GEMU_ACTION(11), "c" },
    { "C", GEMU_ACTION(12), "4" }, { "D", GEMU_ACTION(13), "r" },
    { "E", GEMU_ACTION(14), "f" }, { "F", GEMU_ACTION(15), "v" },
};

/* ── Run loop ─────────────────────────────────────────────────────────────── */

/* The display to the window if the program drew since the last time. */
static void chip8_present(Chip8Machine *s, GemuDisplay *display) {
    if (!s->cpu->draw_flag) return;
    s->cpu->draw_flag = false;
    gemu_display_render_indexed(display, s->cpu->vram, s->pal, 1,
                                CHIP8_DISPLAY_W, CHIP8_DISPLAY_H);
}

void chip8_machine_run(Chip8Machine *s, const Chip8Config *cfg) {
    GemuDisplayConfig dc;
    memset(&dc, 0, sizeof(dc));
    dc.fb_width    = CHIP8_DISPLAY_W;
    dc.fb_height   = CHIP8_DISPLAY_H;
    dc.scale       = cfg->display_scale;
    dc.actions     = chip8_actions;
    dc.n_actions   = CHIP8_NUM_KEYS;
    dc.ini_section = "chip8-keypad";
    GemuDisplay *display = gemu_display_create(cfg->display_type, &dc);
    if (!display) {
        gemu_err("gemu-chip8: failed to create display\n");
        return;
    }

    uint32_t frames = 0, t0 = gemu_host_ms();
    while (true) {
        uint32_t pressed = 0;
        uint32_t held = gemu_display_poll(display);
        if (gemu_display_should_quit(display)) break;
        if (gemu_display_reset_requested(display)) {
            chip8_machine_reset(s, cfg);
            gemu_display_clear_flags(display);
        }
        chip8_set_keys(s, held);
        if (s->cpu->wait_key) pressed = gemu_display_last_pressed(display);

        bool paused = gemu_display_is_paused(display);
        if (!paused) { chip8_frame(s, pressed); frames++; }
        chip8_present(s, display);

        /* Pace to the machine's time; paused, sleep until something happens. */
        if (!paused) {
            gemu_pace_frame(&s->pace, CHIP8_TIMER_HZ);
        } else {
            gemu_pace_reset(&s->pace);
            chip8_sound_off(s);
            gemu_display_wait(display);
        }
    }

    gemu_log("gemu-chip8: %lu instructions executed, %lu TB hits, %lu misses\n",
             (unsigned long)s->cpu->insn_count,
             (unsigned long)s->cpu->tb_hits,
             (unsigned long)s->cpu->tb_misses);
    gemu_log("gemu-chip8: %lu frames in %lu ms\n",
             (unsigned long)frames, (unsigned long)(gemu_host_ms() - t0));
    gemu_display_destroy(display);
}
