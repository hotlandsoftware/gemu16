#include "chip8.h"
#include "chip8_dev.h"
#include "gemu/dev/device.h"
#include "gemu/dev/scheduler.h"
#include "gemu/dev/screen.h"
#include "gemu/memory.h"
#include "gemu/gemu_display.h"
#include "gemu/console.h"
#include "gemu/util.h"
#include "gemu/beeper.h"
#include "gemu/monitor.h"
#include "gemu/screendump.h"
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

/* ── The core machine ────────────────────────────────────────────────────────
 * cpu (chip8): the interpreter, the machine's executor at the frame's
 * instructions times 60 a second (-hz is instructions a frame); its delay
 * and sound timers count down on a 60 Hz core timer, at each frame's end,
 * also while the program waits for a key (Fx0A); the board's "screen" is
 * the 64x32 display.  The tone sounds while the sound
 * timer runs.  GEMU's CHIP-8 is silent; the pitch is its COSMAC VIP's. */
#define CHIP8_TONE_HZ 250

struct Chip8Machine {
    GemuMachine  *machine;
    GemuDevice   *board, *cpu_dev;
    GemuTimer    *timers;
    GemuScreen   *screen;
    Chip8State   *cpu;          /* the device's */
    const Chip8Config *cfg;
    uint32_t      pal[2];       /* the display's colours: off, on */
    GemuBeeper    beeper;
    GemuMonitor  *monitor;
};

/* ── ROM loading (raw .ch8 or compiled .8o) ──────────────────────────────── */

/* An Octo source in memory, without its comments: they can be most of a
 * file, and it has to fit a segment. */
#define SRC_MAX 60000u

static char *read_source(const char *path, char *errbuf, size_t ebsz) {
    FILE *fp = fopen(path, "r");
    if (!fp) { snprintf(errbuf, ebsz, "cannot open '%s'", path); return NULL; }
    /* (as big as the file, not SRC_MAX always: Windows 3.0's real mode has
       little memory to spare) */
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    rewind(fp);
    unsigned room = size >= 0 && size < (long)SRC_MAX ? (unsigned)size + 1 : SRC_MAX;
    char *src = malloc(room);
    if (!src) { fclose(fp); snprintf(errbuf, ebsz, "OOM"); return NULL; }
    unsigned n = 0;
    bool comment = false;
    int ch;
    while ((ch = getc(fp)) != EOF) {
        if (ch == '#') comment = true;
        if (ch == '\n') comment = false;
        if (comment) continue;
        if (n + 1 >= room) {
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
    uint32_t rom_len = 0;
    if (!gemu_mem_load_file(&tmp, CHIP8_ROM_BASE, path, &rom_len) || !rom_len)
        { snprintf(errbuf, ebsz, "failed to load '%s'", path); return 0; }
    return (size_t)rom_len;
}

/* The 60 Hz timers: at each frame's end, after the frame's sound. */
static void chip8_timers_tick(void *ud, int param) {
    Chip8Machine *s = ud;
    Chip8State *c = s->cpu;
    (void)param;
    /* the tone, for as long as the timer will run */
    gemu_beeper_frame(&s->beeper, "gemu-chip8", CHIP8_TONE_HZ,
                      (unsigned)(c->sound * 1000UL / CHIP8_TIMER_HZ));
    if (c->delay > 0) c->delay--;
    if (c->sound > 0) c->sound--;
}

static void chip8_screen_update(void *ud, GemuBitmap *bmp, const GemuRect *clip) {
    const Chip8Machine *s = ud;
    memcpy(bmp->pix + clip->y0 * CHIP8_DISPLAY_W, s->cpu->vram + clip->y0 * CHIP8_DISPLAY_W,
           (size_t)(clip->y1 - clip->y0) * CHIP8_DISPLAY_W);
}

/* ── The monitor ─────────────────────────────────────────────────────────── */

static bool chip8_stop_before(void *ud) {
    Chip8Machine *s = ud;
    return gemu_monitor_check_exec(s->monitor, s->cpu->PC);
}

static bool chip8_screendump(void *ud, const char *path) {
    Chip8Machine *s = ud;
    return gemu_screendump_mono(path, s->cpu->vram, CHIP8_DISPLAY_W, CHIP8_DISPLAY_H);
}

static bool chip8_mon_read(void *ud, uint64_t addr, uint8_t *val) {
    const Chip8Machine *s = ud;
    if (addr >= CHIP8_MEM_SIZE) return false;
    *val = s->cpu->mem[(unsigned)addr];
    return true;
}

static bool chip8_mon_write(void *ud, uint64_t addr, uint8_t val) {
    Chip8Machine *s = ud;
    if (addr >= CHIP8_MEM_SIZE) return false;
    s->cpu->mem[(unsigned)addr] = val;
    gemu_tb_cache_flush(&s->cpu->tb_cache);   /* poked code must be re-translated */
    return true;
}

static void chip8_mon_cpu_state(void *ud, char *buf, size_t len) {
    const Chip8State *c = ((const Chip8Machine *)ud)->cpu;
    int n = snprintf(buf, len, "PC=%03X I=%03X SP=%X DT=%02X ST=%02X\n",
                     c->PC, c->I, c->SP, c->delay, c->sound);
    for (int r = 0; r < CHIP8_NUM_REGS && n >= 0 && (size_t)n < len; r++)
        n += snprintf(buf + n, len - (size_t)n, "V%X=%02X%s", r, c->V[r],
                      r == CHIP8_NUM_REGS - 1 ? "" : " ");
}

/* The monitor's step: one instruction, saying which. */
static void chip8_exec_single(Chip8Machine *m) {
    Chip8State *s = m->cpu;
    if (s->PC + 1 >= CHIP8_MEM_SIZE) {
        gemu_monitor_printf(m->monitor, "step: PC out of bounds (0x%04X)\n", s->PC);
        return;
    }
    uint16_t raw = (uint16_t)((s->mem[s->PC] << 8) | s->mem[s->PC + 1]);
    gemu_monitor_printf(m->monitor, "step @ PC=0x%04X  [%04X]\n", s->PC, raw);
    chip8_exec_one(s);
}

static const GemuDeviceType chip8_board_type = {
    .name = "chip8-board", .desc = "CHIP-8 board (the display, the keypad)",
    .size = 0, .stateless = true,
};

static bool chip8_core_build(Chip8Machine *s) {
    if (!(s->machine = gemu_machine_new("chip8"))) return false;
    uint32_t hz = (uint32_t)s->cfg->cpu_hz * CHIP8_TIMER_HZ;
    bool ok = (s->board = gemu_device_add(s->machine, &chip8_board_type, "board", NULL, NULL)) != NULL &&
              (s->cpu_dev = gemu_device_add(s->machine, &gemu_chip8_type, "cpu", NULL, NULL)) != NULL &&
              (s->timers = gemu_timer_new(s->cpu_dev, chip8_timers_tick, s)) != NULL &&
              gemu_machine_init(s->machine);
    if (ok) {
        s->cpu = gemu_chip8(s->cpu_dev);
        ok = gemu_chip8_exec(s->cpu_dev, hz) &&
             (s->screen = gemu_screen_new(s->board, "screen")) != NULL &&
             gemu_screen_set_size(s->screen, CHIP8_DISPLAY_W, CHIP8_DISPLAY_H);
    }
    if (ok) {
        gemu_screen_set_update(s->screen, chip8_screen_update, s);
        gemu_screen_set_palette(s->screen, s->pal, 2);
        ok = gemu_machine_start(s->machine);
    }
    if (ok) {
        gemu_timer_start_clocks(s->timers, CHIP8_TIMER_HZ, 1, 1, 0);
        gemu_monitor_attach_machine(s->monitor, s->machine, NULL);
    } else
        gemu_err("gemu-chip8: core machine: %s\n", gemu_machine_error(s->machine)[0]
                 ? gemu_machine_error(s->machine) : "a device couldn't be added");
    return ok;
}

Chip8Machine *chip8_machine_create(const Chip8Config *cfg) {
    Chip8Machine *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->cfg = cfg;
    s->pal[0] = cfg->bg_argb;
    s->pal[1] = cfg->fg_argb;
    s->monitor = gemu_monitor_create();
    if (!s->monitor) {
        chip8_machine_destroy(s);
        return NULL;
    }
    gemu_monitor_set_screendump_cb(s->monitor, chip8_screendump, s);
    GemuMonMemory mem;
    memset(&mem, 0, sizeof(mem));
    mem.read = chip8_mon_read;
    mem.write = chip8_mon_write;
    mem.ud = s;
    mem.addr_bits = 12;
    mem.big_endian = true;
    gemu_monitor_set_memory(s->monitor, &mem);
    gemu_monitor_set_cpu_state_cb(s->monitor, chip8_mon_cpu_state, s);
    if (!chip8_core_build(s)) {
        chip8_machine_destroy(s);
        return NULL;
    }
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
    gemu_monitor_register_rom(s->monitor, CHIP8_ROM_BASE, (uint32_t)rom_len, cfg->rom_path);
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
    gemu_beeper_off(&s->beeper);
    if (s->machine) gemu_machine_free(s->machine);
    gemu_monitor_destroy(s->monitor);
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
    gemu_chip8_set_stop_before(s->cpu_dev,
        gemu_monitor_has_exec_breakpoints(s->monitor) ? chip8_stop_before : NULL, s);
    /* to the timers' tick, exactly (1/60 s added up frame by frame would
     * drift from it by rounding) */
    gemu_machine_run_until(s->machine, gemu_timer_expires(s->timers));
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

/* The board's screen to the window if the program drew since the last time. */
static void chip8_present(Chip8Machine *s, GemuDisplay *display) {
    if (!s->cpu->draw_flag) return;
    s->cpu->draw_flag = false;
    const GemuBitmap *b = gemu_screen_render(s->screen);
    gemu_display_render_indexed(display, b->pix, b->pal, b->mask, b->width, b->height);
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
    gemu_display_set_monitor(display, s->monitor);
    gemu_monitor_set_input_reset_cb(s->monitor, gemu_display_reset_input_bindings_ud, display);
    gemu_monitor_start(s->monitor);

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

        bool quit = false;
        GemuMonCmd cmd;
        while (!quit && (cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
            if (cmd == GEMU_MON_QUIT) {
                if (cfg->no_shutdown) gemu_monitor_shutdown_or_pause(s->monitor, true);
                else                  quit = true;
            } else if (cmd == GEMU_MON_RESET) {
                chip8_machine_reset(s, cfg);
            } else if (cmd == GEMU_MON_STEP) {
                uint32_t n = gemu_monitor_step_count(s->monitor);
                for (uint32_t i = 0; i < n; i++) chip8_exec_single(s);
            }
        }
        if (quit) break;
        bool paused = gemu_monitor_is_paused(s->monitor);
        gemu_display_set_paused(display, paused);
        if (!paused) { chip8_frame(s, pressed); frames++; }
        chip8_present(s, display);

        /* Pace to the machine's time; paused, sleep until something happens. */
        if (!paused) {
            gemu_machine_pace(s->machine, 0);
        } else {
            gemu_machine_pace_reset(s->machine);
            gemu_beeper_off(&s->beeper);
            gemu_display_wait(display);
        }
    }

    gemu_log("gemu-chip8: %lu instructions executed, %lu TB hits, %lu misses\n",
             (unsigned long)s->cpu->insn_count,
             (unsigned long)s->cpu->tb_hits,
             (unsigned long)s->cpu->tb_misses);
    gemu_log("gemu-chip8: %lu frames in %lu ms\n",
             (unsigned long)frames, (unsigned long)(gemu_host_ms() - t0));
    gemu_monitor_stop(s->monitor);
    gemu_display_destroy(display);
}
