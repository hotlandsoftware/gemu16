#include "destroyer.h"
#include "cdp1802_dev.h"
#include "cdp1869_dev.h"
#include "audio/tone.h"
#include "gemu/console.h"
#include "gemu/dev/device.h"
#include "gemu/dev/scheduler.h"
#include "gemu/dev/screen.h"
#include "gemu/dev/space.h"
#include "gemu/dev/state.h"
#include "gemu/gemu_display.h"
#include "gemu/memory.h"
#include "gemu/screendump.h"
#include "gemu/util.h"
#include <i86.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── The core machine ────────────────────────────────────────────────────────
 * board (destroyer-board): the RAM, the inputs and DIP switches, the coin
 * latches, the beam (frame_cycle); cpu (cdp1802): the machine's executor at
 * 447,350 machine cycles a second; vis (cdp1869); tone (with -soundhw
 * pcspk): the VIS's tone generator, its pitch from OUT 4.
 * The bus, "program": the ROM at $0000-$1FFF (writes dropped), RAM from
 * $2000, the VIS's character RAM ($F400) and page RAM ($F800).  The CPU
 * reads and writes through destroyer_mem_read/_write, the same decode, for
 * speed.  The board's "screen" is the VIS's 240x216 bitmap turned a quarter
 * (the cabinet's monitor is on its side): 216x240.
 *
 * GEMU goes a machine cycle at a time, the VIS's timing for the cycle
 * (non-display, EF1, the interrupt at the start of VBlank) before each.
 * Here destroyer_run_span() goes from one change of those to the next: they
 * change at a few places on the beam, and with the VIS's registers (OUT
 * 3-7, after which the CPU yields). */
typedef struct RcaDestroyerCore {
    GemuMachine   *machine;
    GemuDevice    *board, *cpu, *vis, *tone;
    GemuSpace     *bus;
    GemuScreen    *screen;
} RcaDestroyerCore;

#define DESTROYER_N_ACTIONS 8

static const GemuActionDef destroyer_actions[DESTROYER_N_ACTIONS] = {
    { "Start1",  GEMU_ACTION(0), "1"     },
    { "Start2",  GEMU_ACTION(1), "2"     },
    { "Left",    GEMU_ACTION(2), "Left"  },
    { "Right",   GEMU_ACTION(3), "Right" },
    { "Fire",    GEMU_ACTION(4), "Space" },
    { "Service", GEMU_ACTION(5), "F2"    },
    { "Coin1",   GEMU_ACTION(6), "5"     },
    { "Coin2",   GEMU_ACTION(7), "6"     },
};

#define DESTROYER_CPU_HZ 3579000UL
#define DESTROYER_FRAME_HZ 50u
#define DESTROYER_MCYCLES_PER_FRAME ((DESTROYER_CPU_HZ / CDP1802_CLOCKS_PER_MCYCLE) / DESTROYER_FRAME_HZ)
#define DESTROYER_MCYCLE_HZ (DESTROYER_MCYCLES_PER_FRAME * DESTROYER_FRAME_HZ)
#define DESTROYER_PAL_LINES 312u
/* Lines-from-end constants matching emma02's nonDisplayPeriodEndLine_/preDisplayPeriodLine_ */
#define DESTROYER_PREDISPLAY_LINE     269u   /* EF1 asserts 1 line before display */
#define DESTROYER_NONDISPLAY_END_LINE 268u   /* non-display ends; active display begins */
#define DESTROYER_ROTATED_W           CDP1869_VISIBLE_H
#define DESTROYER_ROTATED_H           CDP1869_VISIBLE_W
/* Where the beam is at those (as an emma02 countdown, turned around) */
#define DESTROYER_PREDISPLAY_CYCLE (unsigned)(DESTROYER_MCYCLES_PER_FRAME - \
    DESTROYER_MCYCLES_PER_FRAME * DESTROYER_PREDISPLAY_LINE / DESTROYER_PAL_LINES)
#define DESTROYER_DISPLAY_CYCLE    (unsigned)(DESTROYER_MCYCLES_PER_FRAME - \
    DESTROYER_MCYCLES_PER_FRAME * DESTROYER_NONDISPLAY_END_LINE / DESTROYER_PAL_LINES)

/* CDP1869 dot clock: 5.7143 MHz for Destroyer (PAL) */
#define DESTROYER_DOT_HZ 5714300UL

/* cdp1869_rgb(i, 15): full brightness */
static const uint32_t destroyer_palette[8] = {
    0xFF000000UL, 0xFF00FF00UL, 0xFF0000FFUL, 0xFF00FFFFUL,
    0xFFFF0000UL, 0xFFFFFF00UL, 0xFFFF00FFUL, 0xFFFFFFFFUL,
};

typedef struct {
    const char *value;
    const char *desc;
    uint8_t bits;
} DestroyerDipOption;

typedef struct {
    const char *name;
    const char *desc;
    uint8_t mask;
    const DestroyerDipOption *options;
    size_t n_options;
} DestroyerDip;

static const DestroyerDipOption destroyer_difficulty_opts[] = {
    {"very-hard", "Very hard", 0x00},
    {"hard",      "Hard",      0x01},
    {"easy",      "Easy",      0x02},
    {"very-easy", "Very easy", 0x03},
};

static const DestroyerDipOption destroyer_bonus_opts[] = {
    {"5000",  "5000",  0x0c},
    {"7000",  "7000",  0x08},
    {"10000", "10000", 0x04},
    {"14000", "14000", 0x00},
};

static const DestroyerDipOption destroyer_lives_opts[] = {
    {"1", "1", 0x30},
    {"2", "2", 0x20},
    {"3", "3", 0x10},
    {"4", "4", 0x00},
};

static const DestroyerDipOption destroyer_coinage_opts[] = {
    {"a1-b2",     "Slot A: 1, Slot B: 2",     0xc0},
    {"a1.5-b3",   "Slot A: 1.5, Slot B: 3",   0x80},
    {"a2-b4",     "Slot A: 2, Slot B: 4",     0x40},
    {"a2.5-b5",   "Slot A: 2.5, Slot B: 5",   0x00},
};

static const DestroyerDip destroyer_dips[] = {
    {"difficulty", "Difficulty", 0x03, destroyer_difficulty_opts,
     sizeof(destroyer_difficulty_opts) / sizeof(destroyer_difficulty_opts[0])},
    {"bonus", "Bonus life", 0x0c, destroyer_bonus_opts,
     sizeof(destroyer_bonus_opts) / sizeof(destroyer_bonus_opts[0])},
    {"lives", "Lives", 0x30, destroyer_lives_opts,
     sizeof(destroyer_lives_opts) / sizeof(destroyer_lives_opts[0])},
    {"coinage", "Coinage", 0xc0, destroyer_coinage_opts,
     sizeof(destroyer_coinage_opts) / sizeof(destroyer_coinage_opts[0])},
};

static void destroyer_cpu_panic(Cdp1802 *cpu, const char *reason, void *ud) {
    char state[256];
    gemu_device_describe(((RcaDestroyerState *)ud)->core->cpu, state, sizeof(state));
    gemu_err("gemu-rca: %s at %04X\n%s\n", reason, (uint16_t)(cpu->R[cpu->P] - 1), state);
    gemu_exit(1);
}

/* ── Memory ──────────────────────────────────────────────────────────────── */

static uint8_t destroyer_mem_read(uint16_t addr, void *ud) {
    RcaDestroyerState *s = ud;
    if (addr < 0xf400u) return s->mem[addr];
    if (addr < 0xf800u) return cdp1869_char_read(s->vis, (uint16_t)(addr - 0xf400));
    return cdp1869_page_read(s->vis, (uint16_t)(addr - 0xf800));
}

static void destroyer_mem_write(uint16_t addr, uint8_t val, void *ud) {
    RcaDestroyerState *s = ud;
    if (addr <= 0x1fff)
        return;
    if (addr < 0xf400u) {
        s->mem[addr] = val;
        return;
    }
    if (addr < 0xf800u) {
        cdp1869_char_write(s->vis, (uint16_t)(addr - 0xf400), val);
        return;
    }
    cdp1869_page_write(s->vis, (uint16_t)(addr - 0xf800), val);
}

/* ── I/O ─────────────────────────────────────────────────────────────────── */

static uint8_t destroyer_io_in(uint8_t port, void *ud) {
    RcaDestroyerState *s = ud;
    if (port == 1)
        return (uint8_t)(s->in0 | (!s->vis->pcb ? 0x80u : 0x00u));
    if (port == 2)
        return s->in1;
    return 0xff;
}

static void destroyer_update_sound(RcaDestroyerState *s) {
    const Cdp1869 *vis = s->vis;
    if (vis->tone_off || vis->tone_amp == 0) {
        rca_sound_gate(&s->snd, false);
        return;
    }
    /* f = (dot_hz / 2) / (512 >> tone_freq_sel) / (tone_div + 1) */
    unsigned prescaler = 512u >> vis->tone_freq_sel;
    unsigned long freq = (DESTROYER_DOT_HZ / 2u) / prescaler / ((unsigned)vis->tone_div + 1u);
    if (freq < 20u)    freq = 20u;
    if (freq > 20000u) freq = 20000u;
    rca_sound_freq(&s->snd, (unsigned)freq);
    rca_sound_gate(&s->snd, true);
}

static void destroyer_io_out(uint8_t port, uint8_t val, void *ud) {
    RcaDestroyerState *s = ud;
    if (port >= 3 && port <= 7) {
        cdp1869_out(s->vis, port, s->cpu->memory_addr, val);
        if (port == 4)
            destroyer_update_sound(s);
        cdp1802_yield(s->cpu);                /* (the display may have moved) */
    }
}

static void destroyer_q_out(uint8_t q, void *ud) {
    RcaDestroyerState *s = ud;
    s->vis->q = q & 1u;
}

/* ── DIP switches: the monitor's dipswitch ───────────────────────────────── */

static const DestroyerDip *destroyer_find_dip(const char *name) {
    for (size_t i = 0; i < sizeof(destroyer_dips) / sizeof(destroyer_dips[0]); i++)
        if (stricmp(name, destroyer_dips[i].name) == 0)
            return &destroyer_dips[i];
    return NULL;
}

static const DestroyerDipOption *destroyer_current_dip_option(
    const RcaDestroyerState *s, const DestroyerDip *dip) {
    uint8_t bits = s->in1 & dip->mask;
    for (size_t i = 0; i < dip->n_options; i++)
        if (dip->options[i].bits == bits)
            return &dip->options[i];
    return NULL;
}

static void destroyer_list_dips(const RcaDestroyerState *s) {
    GemuMonitor *mon = s->monitor;
    gemu_monitor_printf(mon, "Destroyer DIP switches:\n");
    for (size_t i = 0; i < sizeof(destroyer_dips) / sizeof(destroyer_dips[0]); i++) {
        const DestroyerDip *dip = &destroyer_dips[i];
        const DestroyerDipOption *cur = destroyer_current_dip_option(s, dip);
        gemu_monitor_printf(mon, "  %-10s %-12s current: %s\n", dip->name, dip->desc,
               cur ? cur->value : "unknown");
        gemu_monitor_printf(mon, "             values:");
        for (size_t j = 0; j < dip->n_options; j++)
            gemu_monitor_printf(mon, " %s", dip->options[j].value);
        gemu_monitor_printf(mon, "\n");
    }
}

static bool destroyer_parse_raw_dip_value(const char *text, uint8_t mask, uint8_t *bits) {
    if (!text || !*text)
        return false;
    char *end = NULL;
    unsigned long v = strtoul(text, &end, 0);
    if (!end || *end != '\0' || v > 0xffu)
        return false;
    *bits = (uint8_t)v & mask;
    return true;
}

static bool destroyer_set_dip(RcaDestroyerState *s, const char *name, const char *value) {
    const DestroyerDip *dip = destroyer_find_dip(name);
    if (!dip) {
        gemu_monitor_printf(s->monitor, "unknown DIP switch '%s' (try 'dipswitch list')\n", name);
        return true;
    }

    uint8_t bits = 0;
    bool found = false;
    for (size_t i = 0; i < dip->n_options; i++) {
        if (stricmp(value, dip->options[i].value) == 0) {
            bits = dip->options[i].bits;
            found = true;
            break;
        }
    }
    if (!found)
        found = destroyer_parse_raw_dip_value(value, dip->mask, &bits);
    if (!found) {
        gemu_monitor_printf(s->monitor, "invalid value '%s' for DIP '%s' (try 'dipswitch list')\n",
               value, name);
        return true;
    }

    s->in1 = (uint8_t)((s->in1 & ~dip->mask) | (bits & dip->mask));
    const DestroyerDipOption *cur = destroyer_current_dip_option(s, dip);
    gemu_monitor_printf(s->monitor, "DIP %s = %s\n", dip->name, cur ? cur->value : value);
    return true;
}

static GemuMonCmd destroyer_cmd_dipswitch(GemuMonitor *mon, const char *args, void *ud) {
    RcaDestroyerState *s = ud;
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", args);

    char *name = strtok(buf, " \t");
    char *value = strtok(NULL, " \t");
    char *extra = strtok(NULL, " \t");

    if (!name || stricmp(name, "list") == 0) {
        destroyer_list_dips(s);
        return GEMU_MON_NONE;
    }
    if (!value || extra) {
        gemu_monitor_printf(mon, "usage: dipswitch list | dipswitch <name> <value>\n");
        return GEMU_MON_NONE;
    }
    destroyer_set_dip(s, name, value);
    return GEMU_MON_NONE;
}

/* ── The monitor's view ──────────────────────────────────────────────────── */

/* Side-effect-free.  Character RAM reads through the CDP1869 latch the PCB
 * bit, so that window is not inspectable. */
static bool destroyer_mon_read(void *ud, uint64_t addr, uint8_t *val) {
    RcaDestroyerState *s = ud;
    if (addr > 0xffffu) return false;
    if (addr >= 0xf400 && addr <= 0xf7ff) return false;
    if (addr >= 0xf800) {
        *val = cdp1869_page_read(s->vis, (uint16_t)(addr - 0xf800));
        return true;
    }
    *val = s->mem[(uint16_t)addr];
    return true;
}

static bool destroyer_mon_write(void *ud, uint64_t addr, uint8_t val) {
    if (addr > 0xffffu || addr <= 0x1fffu) return false;   /* ROM */
    destroyer_mem_write((uint16_t)addr, val, ud);
    return true;
}

static void destroyer_mon_cpu_state(void *ud, char *buf, size_t len) {
    cdp1802_format_state(((const RcaDestroyerState *)ud)->cpu, buf, len);
}

/* ── The beam ────────────────────────────────────────────────────────────── */

/*
 * Return the cycle (counting from frame start) at which the active display ends.
 * Accounts for 2x pixel scaling (fresvert/freshorz): the CDP1869 doubles each
 * character row/column when those flags are clear, halving the number of unique
 * scan lines that need to be rendered and therefore the display window in cycles.
 */
static unsigned destroyer_display_end_cycle(const Cdp1869 *vis) {
    unsigned pixel_w = vis->freshorz ? 1u : 2u;
    unsigned pixel_h = vis->fresvert ? 1u : 2u;
    unsigned non_display_end = (unsigned)
        (DESTROYER_MCYCLES_PER_FRAME * DESTROYER_NONDISPLAY_END_LINE / DESTROYER_PAL_LINES);
    unsigned display_period = (unsigned)
        (DESTROYER_MCYCLES_PER_FRAME * CDP1869_VISIBLE_H / DESTROYER_PAL_LINES);
    return non_display_end - (display_period / (pixel_w * pixel_h));
}

/* The VIS's signals for the machine cycle at frame_cycle; display_end is
 * where the display ends (destroyer_display_end_cycle, turned around). */
static void destroyer_video_timing(RcaDestroyerState *s, unsigned frame_cycle, unsigned display_end) {
    /* non_display: true during VBlank so CPU can access page/char RAM */
    s->vis->non_display = frame_cycle < DESTROYER_DISPLAY_CYCLE ||
                          frame_cycle >= display_end ||
                          s->vis->dispoff;

    /* EF1 (active-low) goes asserted one line before display starts */
    s->cpu->EF[0] = !(frame_cycle >= DESTROYER_PREDISPLAY_CYCLE && frame_cycle < display_end &&
                      !s->vis->dispoff);

    /* IRQ fires at the START of VBlank (= end of active display) */
    if (frame_cycle == display_end && !s->vis->dispoff)
        cdp1802_request_irq(s->cpu);
}

/* The executor's run: from one change of the VIS's signals to the next. */
static unsigned destroyer_run_span(RcaDestroyerState *s, unsigned n) {
    unsigned done = 0;
    do {
        unsigned fc = (unsigned)s->frame_cycle;
        unsigned display_end = (unsigned)DESTROYER_MCYCLES_PER_FRAME - destroyer_display_end_cycle(s->vis);
        destroyer_video_timing(s, fc, display_end);
        unsigned next = fc < DESTROYER_PREDISPLAY_CYCLE ? DESTROYER_PREDISPLAY_CYCLE
                      : fc < DESTROYER_DISPLAY_CYCLE    ? DESTROYER_DISPLAY_CYCLE
                      : fc < display_end                ? display_end
                      : (unsigned)DESTROYER_MCYCLES_PER_FRAME;
        unsigned k = next - fc;
        if (k > n - done) k = n - done;
        unsigned ran = cdp1802_run(s->cpu, k);
        done += ran;
        if ((s->frame_cycle += ran) >= DESTROYER_MCYCLES_PER_FRAME) s->frame_cycle = 0;
    } while (done < n && !s->cpu->yield);
    return done;
}

/* With breakpoints, a machine cycle at a time, as GEMU's always goes, to
 * stop before an instruction at one. */
static unsigned destroyer_run(void *ud, unsigned n) {
    RcaDestroyerState *s = ud;
    if (!gemu_monitor_has_exec_breakpoints(s->monitor))
        return destroyer_run_span(s, n);
    unsigned done = 0;
    while (done < n) {
        if (s->cpu->state == CDP1802_S_FETCH &&
            gemu_monitor_check_exec(s->monitor, s->cpu->R[s->cpu->P])) {
            gemu_machine_stop(s->core->machine);
            break;
        }
        done += destroyer_run_span(s, 1);
    }
    return done;
}

/* The monitor's step: to the instruction's end (bounded, in case of IDL). */
static void destroyer_step_instruction(RcaDestroyerState *s) {
    uint32_t start = s->cpu->insn_count;
    for (int i = 0; i < 1024 && s->cpu->insn_count == start; i++)
        destroyer_run_span(s, 1);
}

/* ── The picture ─────────────────────────────────────────────────────────── */

/* The VIS's picture into s->bitmap, the dirty flag as it was. */
static void destroyer_render(RcaDestroyerState *s) {
    bool dirty = s->vis->dirty;
    cdp1869_render(s->vis, s->bitmap);
    s->vis->dirty = dirty;
}

static void destroyer_rotate_bitmap(const RcaDestroyerState *s, uint8_t *to) {
    for (int y = 0; y < CDP1869_VISIBLE_H; y++) {
        const uint8_t *from = &s->bitmap[y * CDP1869_VISIBLE_W];
        uint8_t *col = &to[DESTROYER_ROTATED_W - 1 - y];
        for (int x = 0; x < CDP1869_VISIBLE_W; x++, col += DESTROYER_ROTATED_W)
            *col = *from++;
    }
}

static bool destroyer_screendump(void *ud, const char *path) {
    RcaDestroyerState *s = ud;
    if (s->cfg->vga != RCA_VGA_CDP1869) {
        destroyer_render(s);
        return gemu_screendump_mono(path, s->bitmap, CDP1869_VISIBLE_W, CDP1869_VISIBLE_H);
    }
    /* the turned picture is 216x240 */
    bool dirty = s->vis->dirty;
    const GemuBitmap *b = gemu_screen_render(s->core->screen);
    s->vis->dirty = dirty;
    return gemu_screendump_mono(path, b->pix, DESTROYER_ROTATED_W, DESTROYER_ROTATED_H);
}

static void destroyer_screen_update(void *ud, GemuBitmap *bmp, const GemuRect *clip) {
    RcaDestroyerState *s = ud;
    (void)clip;
    cdp1869_render(s->vis, s->bitmap);
    destroyer_rotate_bitmap(s, bmp->pix);
}

/* ── The board ───────────────────────────────────────────────────────────── */

static void destroyer_sync_inputs(RcaDestroyerState *s) {
    s->in0 = 0x7f; /* bit 7 is the active-high CDP1869 PCB callback */
    if (s->start1) s->in0 &= (uint8_t)~0x02u;
    if (s->start2) s->in0 &= (uint8_t)~0x04u;
    if (s->right)  s->in0 &= (uint8_t)~0x08u;
    if (s->left)   s->in0 &= (uint8_t)~0x10u;
    if (s->fire)   s->in0 &= (uint8_t)~0x20u;

    s->cpu->EF[1] = !s->service;
    s->cpu->EF[2] = !(s->coin2 || s->coin2_latch > 0);
    s->cpu->EF[3] = !(s->coin1 || s->coin1_latch > 0);
}

static void destroyer_default_inputs(RcaDestroyerState *s) {
    s->in0 = 0x7f;
    s->in1 = 0xd6;             /* easy, 10000 bonus, 3 lives, default coinage */
    s->service = false;
    s->coin1 = false;
    s->coin2 = false;
    s->start1 = false;
    s->start2 = false;
    s->left = false;
    s->right = false;
    s->fire = false;
    s->coin1_latch = 0;
    s->coin2_latch = 0;
}

static uint8_t dvis_char_r(void *ud, uint32_t off) {
    return cdp1869_char_read(((RcaDestroyerState *)ud)->vis, (uint16_t)off);
}
static void dvis_char_w(void *ud, uint32_t off, uint8_t v) {
    cdp1869_char_write(((RcaDestroyerState *)ud)->vis, (uint16_t)off, v);
}
static uint8_t dvis_page_r(void *ud, uint32_t off) {
    return cdp1869_page_read(((RcaDestroyerState *)ud)->vis, (uint16_t)off);
}
static void dvis_page_w(void *ud, uint32_t off, uint8_t v) {
    cdp1869_page_write(((RcaDestroyerState *)ud)->vis, (uint16_t)off, v);
}
static const GemuHandlers dvis_char_handlers = { .r8 = dvis_char_r, .w8 = dvis_char_w };
static const GemuHandlers dvis_page_handlers = { .r8 = dvis_page_r, .w8 = dvis_page_w };

/* (Unmapped writes are dropped: the ROM's mapping is read-only.) */
static bool destroyer_bus_build(RcaDestroyerState *s) {
    RcaDestroyerCore *c = s->core;
    GemuSpace *b = c->bus = gemu_space_new(c->machine, "program", 16, 8, GEMU_BIG_ENDIAN);
    if (!b) return false;
    return gemu_space_map_ram(b, 0x0000, 0x2000, s->mem, GEMU_MAP_READONLY, 0) &&
           gemu_space_map_ram(b, 0x2000, 0xF400 - 0x2000, s->mem + 0x2000, 0, 0) &&
           gemu_space_map(b, 0xF400, 0x400, &dvis_char_handlers, s, 0, 0) &&
           gemu_space_map(b, 0xF800, 0x800, &dvis_page_handlers, s, 0, 0);
}

static void destroyer_board_describe(GemuDevice *d, char *buf, size_t len) {
    const RcaDestroyerState *s = *(RcaDestroyerState **)d->priv;
    snprintf(buf, len, "Destroyer; inputs %02X, DIP switches %02X; coin latches %d/%d; "
             "frame cycle %lu of %u", s->in0, s->in1, s->coin1_latch, s->coin2_latch,
             (unsigned long)s->frame_cycle, (unsigned)DESTROYER_MCYCLES_PER_FRAME);
}

/* After a load the mixer goes on from the loaded moment. */
static void destroyer_board_post_load(GemuDevice *d) {
    rca_sound_post_load(&(*(RcaDestroyerState **)d->priv)->snd);
}

static const GemuDeviceType destroyer_board_type = {
    .name = "destroyer-board", .desc = "Destroyer board (RAM, inputs, DIP switches)",
    .size = sizeof(RcaDestroyerState *), .describe = destroyer_board_describe,
    .post_load = destroyer_board_post_load,
};

#define B(field) ok &= GEMU_STATE_MEMBER(d, "", s, field)
/* The board's state: the memory (the ROM part is loaded again anyway), the
 * DIP switches, the coin latches, the beam.  Not saved: the inputs held
 * (the host's). */
static bool destroyer_board_state(RcaDestroyerState *s, GemuDevice *d) {
    bool ok = gemu_state_pages(d, "mem", &s->mem_pages);
    B(in1); B(coin1_latch); B(coin2_latch); B(frame_cycle);
    return ok;
}
#undef B

/* The VIS's settings on this board (cdp1869_reset puts some back). */
static void destroyer_vis_setup(RcaDestroyerState *s) {
    cdp1869_set_page_ram_mask(s->vis, 0x03ffu);
    cdp1869_set_char_stride(s->vis, 8u);
    cdp1869_set_block_cpu_access(s->vis, false);
}

static bool destroyer_core_fail(RcaDestroyerCore *c) {
    gemu_err("gemu-rca: destroyer: core machine: %s\n", gemu_machine_error(c->machine)[0]
             ? gemu_machine_error(c->machine) : "a device couldn't be added");
    return false;
}

static bool destroyer_core_build(RcaDestroyerState *s) {
    const RcaConfig *cfg = s->cfg;
    RcaDestroyerCore *c = s->core = calloc(1, sizeof *c);
    if (!c || !(c->machine = gemu_machine_new("destroyer"))) {
        gemu_err("gemu-rca: out of memory\n");
        return false;
    }
    bool ok = (c->board = gemu_device_add(c->machine, &destroyer_board_type, "board", NULL, NULL)) != NULL &&
              (c->cpu = gemu_device_add(c->machine, &gemu_cdp1802_type, "cpu", NULL, NULL)) != NULL &&
              (c->vis = gemu_device_add(c->machine, &gemu_cdp1869_type, "vis", NULL, NULL)) != NULL;
    if (ok && cfg->sound_hw != RCA_SOUND_NONE)
        ok = (c->tone = gemu_device_add(c->machine, &gemu_tone_type, "tone", NULL, "freq=440")) != NULL;
    if (ok) {
        *(RcaDestroyerState **)c->board->priv = s;
        ok = destroyer_board_state(s, c->board);
    }
    if (!ok || !gemu_machine_init(c->machine))
        return destroyer_core_fail(c);
    s->cpu = gemu_cdp1802(c->cpu);
    s->vis = gemu_cdp1869(c->vis);
    rca_sound_init(&s->snd, c->machine, c->tone, s->cpu, 440);
    Cdp1802 *cpu = s->cpu;
    cpu->mem_read  = destroyer_mem_read;
    cpu->mem_write = destroyer_mem_write;
    cpu->io_in     = destroyer_io_in;
    cpu->io_out    = destroyer_io_out;
    cpu->q_out     = destroyer_q_out;
    cpu->io_ud     = cpu->panic_ud = s;
    cpu->panic     = destroyer_cpu_panic;
    destroyer_vis_setup(s);
    ok = destroyer_bus_build(s) &&
         gemu_cdp1802_exec(c->cpu, DESTROYER_MCYCLE_HZ, destroyer_run, s) != NULL &&
         (c->screen = gemu_screen_new(c->board, "screen")) != NULL &&
         gemu_screen_set_size(c->screen, DESTROYER_ROTATED_W, DESTROYER_ROTATED_H);
    if (ok) {
        gemu_screen_set_update(c->screen, destroyer_screen_update, s);
        gemu_screen_set_palette(c->screen, destroyer_palette, 8);
    }
    if (!ok || !gemu_machine_start(c->machine))
        return destroyer_core_fail(c);
    gemu_monitor_attach_machine(s->monitor, c->machine, "program");
    return true;
}

/* One frame: the machine run to the frame's end (from wherever the beam
 * is), then, at a frame's end, VBlank for the host's turn (page and
 * character RAM writable, EF1 off) and the coin latches count down; the
 * frame's sound out. */
static void destroyer_frame(RcaDestroyerState *s) {
    RcaDestroyerCore *c = s->core;
    unsigned left = (unsigned)(DESTROYER_MCYCLES_PER_FRAME - s->frame_cycle);
    gemu_machine_run_until(c->machine,
                           gemu_machine_time(c->machine) + gemu_clocks(DESTROYER_MCYCLE_HZ, left));
    if (s->frame_cycle == 0) {
        s->vis->non_display = true;
        s->cpu->EF[0] = true;
        if (s->coin1_latch > 0) s->coin1_latch--;
        if (s->coin2_latch > 0) s->coin2_latch--;
        gemu_screen_frame_begin(c->screen);
    }
    rca_sound_frame(&s->snd, left, DESTROYER_MCYCLE_HZ);
}

/* ── Lifecycle ───────────────────────────────────────────────────────────── */

static bool destroyer_load_roms(RcaDestroyerState *s, const RcaConfig *cfg, bool say) {
    GemuMemory tmp;
    tmp.data = s->mem;
    tmp.size = DESTRYER_MEM_SIZE;
    for (int i = 0; i < cfg->n_roms; i++) {
        uint32_t len = 0;
        if (!gemu_mem_load_file(&tmp, cfg->roms[i].addr, cfg->roms[i].path, &len)) {
            if (!say) continue;
            gemu_err("gemu-rca: failed to load '%s'\n", cfg->roms[i].path);
            return false;
        }
        if (say) {
            gemu_log("gemu-rca: %lu bytes @ 0x%04lX  <- %s\n",
                     (unsigned long)len, (unsigned long)cfg->roms[i].addr, cfg->roms[i].path);
            gemu_monitor_register_rom(s->monitor, cfg->roms[i].addr, len, cfg->roms[i].path);
        }
    }
    return true;
}

RcaDestroyerState *rca_destroyer_create(const RcaConfig *cfg) {
    RcaDestroyerState *s = calloc(1, sizeof(*s));
    if (!s) return NULL;

    s->cfg = cfg;
    destroyer_default_inputs(s);

    /* (the CPU's addresses are offsets into it) */
    s->mem = halloc((long)DESTRYER_MEM_SIZE, 1);
    if (!s->mem) {          /* (the C heap may be keeping what was freed) */
        _heapshrink();
        s->mem = halloc((long)DESTRYER_MEM_SIZE, 1);
    }
    s->bitmap = malloc((size_t)CDP1869_VISIBLE_W * CDP1869_VISIBLE_H);
    if (!s->mem || FP_OFF(s->mem) || !s->bitmap) {
        gemu_err("gemu-rca: out of memory\n");
        rca_destroyer_destroy(s);
        return NULL;
    }
    for (unsigned p = 0; p < 256; p++) memset(s->mem + (p << 8), 0, 256);
    s->mem_pages.mem = s->mem;
    s->mem_pages.pages = 256;

    GemuMonitor *mon = s->monitor = gemu_monitor_create();
    if (!mon) {
        rca_destroyer_destroy(s);
        return NULL;
    }
    gemu_monitor_set_screendump_cb(mon, destroyer_screendump, s);
    gemu_monitor_bind(mon, "dipswitch", destroyer_cmd_dipswitch, s);
    GemuMonMemory mem;
    memset(&mem, 0, sizeof(mem));
    mem.read = destroyer_mon_read;
    mem.write = destroyer_mon_write;
    mem.ud = s;
    mem.addr_bits = 16;
    mem.big_endian = true;
    gemu_monitor_set_memory(mon, &mem);
    gemu_monitor_set_cpu_state_cb(mon, destroyer_mon_cpu_state, s);
    rca_sound_set_wav(&s->snd, mon);

    if (!destroyer_load_roms(s, cfg, true) || !destroyer_core_build(s)) {
        rca_destroyer_destroy(s);
        return NULL;
    }
    destroyer_sync_inputs(s);
    return s;
}

/* The DIP switches are kept. */
static void rca_destroyer_reset(RcaDestroyerState *s, const RcaConfig *cfg) {
    memset(s->mem + 0x2000, 0, 0x100);
    cdp1802_reset(s->cpu);
    cdp1869_reset(s->vis);
    destroyer_vis_setup(s);
    rca_sound_gate(&s->snd, false);
    uint8_t dips = s->in1;
    destroyer_default_inputs(s);
    s->in1 = dips;
    s->frame_cycle = 0;
    destroyer_sync_inputs(s);
    destroyer_load_roms(s, cfg, false);
}

void rca_destroyer_destroy(RcaDestroyerState *s) {
    if (!s) return;
    if (s->core) {
        if (s->core->machine) {
            rca_sound_close(&s->snd);
            gemu_machine_free(s->core->machine);
        }
        free(s->core);
    }
    gemu_monitor_destroy(s->monitor);
    if (s->mem) hfree(s->mem);
    free(s->bitmap);
    free(s);
}

static void destroyer_apply_held(RcaDestroyerState *s, uint32_t held) {
    bool old_coin1 = s->coin1;
    bool old_coin2 = s->coin2;
    s->start1  = (held >> 0) & 1;
    s->start2  = (held >> 1) & 1;
    s->left    = (held >> 2) & 1;
    s->right   = (held >> 3) & 1;
    s->fire    = (held >> 4) & 1;
    s->service = (held >> 5) & 1;
    s->coin1   = (held >> 6) & 1;
    s->coin2   = (held >> 7) & 1;
    if (s->coin1 && !old_coin1) s->coin1_latch = 15;
    if (s->coin2 && !old_coin2) s->coin2_latch = 15;
}

/* ── Run loop ────────────────────────────────────────────────────────────── */

/* The board's core screen (the turned VIS picture) to the window, when the
 * VIS has changed (running, or stepped from the monitor while paused); with
 * -vga cdp1861, a black one. */
static void destroyer_present(RcaDestroyerState *s, GemuDisplay *display, const uint8_t *black) {
    if (s->cfg->vga == RCA_VGA_CDP1869) {
        if (!s->vis->dirty) return;
        const GemuBitmap *b = gemu_screen_render(s->core->screen);
        gemu_display_render_indexed(display, b->pix, b->pal, b->mask, b->width, b->height);
    } else {
        gemu_display_render_indexed(display, black, destroyer_palette, 7,
                                    CDP1861_DISPLAY_W, CDP1861_DISPLAY_H);
    }
}

/* The monitor's commands; true: quit. */
static bool destroyer_monitor_poll(RcaDestroyerState *s, const RcaConfig *cfg) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_QUIT) {
            if (!cfg->no_shutdown) return true;
            gemu_monitor_shutdown_or_pause(s->monitor, true);
        } else if (cmd == GEMU_MON_RESET) {
            rca_destroyer_reset(s, cfg);
        } else if (cmd == GEMU_MON_STEP) {
            uint32_t n = gemu_monitor_step_count(s->monitor);
            for (uint32_t k = 0; k < n; k++) destroyer_step_instruction(s);
        }
    }
    return false;
}

void rca_destroyer_run(RcaDestroyerState *s, const RcaConfig *cfg) {
    bool turned = cfg->vga == RCA_VGA_CDP1869;
    uint8_t *black = turned ? NULL : calloc(1, CDP1861_DISPLAY_W * CDP1861_DISPLAY_H);
    GemuDisplayConfig dc;
    memset(&dc, 0, sizeof(dc));
    dc.fb_width    = turned ? DESTROYER_ROTATED_W : CDP1861_DISPLAY_W;
    dc.fb_height   = turned ? DESTROYER_ROTATED_H : CDP1861_DISPLAY_H;
    dc.scale       = cfg->display_scale;
    dc.actions     = destroyer_actions;
    dc.n_actions   = DESTROYER_N_ACTIONS;
    dc.ini_section = "destroyer";
    GemuDisplay *display = (turned || black) ? gemu_display_create(cfg->display_type, &dc) : NULL;
    if (!display) {
        gemu_err("gemu-rca: failed to create Destroyer display\n");
        free(black);
        return;
    }
    gemu_display_set_monitor(display, s->monitor);
    gemu_monitor_set_input_reset_cb(s->monitor, gemu_display_reset_input_bindings_ud, display);
    gemu_monitor_start(s->monitor);

    GemuMachine *m = s->core->machine;
    while (true) {
        /* Input */
        uint32_t held = gemu_display_poll(display);
        if (gemu_display_should_quit(display)) break;
        if (gemu_display_reset_requested(display)) {
            gemu_display_clear_flags(display);
            rca_destroyer_reset(s, cfg);
        }
        /* A/B are alternate coin keys alongside the 5/6 bindings. */
        if (gemu_display_is_key_held(display, "a")) held |= GEMU_ACTION(6);
        if (gemu_display_is_key_held(display, "b")) held |= GEMU_ACTION(7);
        destroyer_apply_held(s, held);
        destroyer_sync_inputs(s);

        if (destroyer_monitor_poll(s, cfg)) break;
        bool paused = gemu_monitor_is_paused(s->monitor);
        gemu_display_set_paused(display, paused);
        if (!paused) destroyer_frame(s);         /* the cpu device's executor */
        destroyer_present(s, display, black);    /* (paused: shows monitor steps) */

        /* Pace to the machine's time; paused, until a message comes. */
        if (!paused) {
            gemu_machine_pace(m, 0);
        } else {
            gemu_machine_pace_reset(m);
            rca_sound_pause(&s->snd);
            gemu_display_wait(display);
        }
    }

    gemu_log("gemu-rca: %lu machine cycles, %lu instructions\n",
             (unsigned long)s->cpu->cycle_count, (unsigned long)s->cpu->insn_count);
    gemu_monitor_stop(s->monitor);
    gemu_display_destroy(display);
    free(black);
}
