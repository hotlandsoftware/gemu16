#pragma once
#include "mos6502.h"
#include "mos6502cfg.h"
#include "tia.h"
#include "controller/m6532.h"
#include "a2600_cart.h"
#include "gemu/monitor.h"
#include "gemu/gemu_display.h"
#include "gemu/util.h"
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

/*
 * Atari 2600 (Video Computer System) - 6507 @ 1.19 MHz, TIA video/sound/
 * inputs, 6532 RIOT (128 bytes RAM, joystick and console switch ports,
 * timer), cartridge ROM.  No BIOS: the cartridge is all the software.
 *
 * The 6507 has 13 address pins, so the map repeats every 8 KB:
 *   A12=1               cartridge ($1000-$1FFF, bank-switched)
 *   A12=0, A7=0         TIA (writes: A5-A0, reads: A3-A0)
 *   A12=0, A7=1, A9=0   RIOT RAM ($80-$FF, also the stack at $180-$1FF)
 *   A12=0, A7=1, A9=1   RIOT ports and timer ($280-$297)
 *
 * The TIA keeps the beam and the frames, colour clock by colour clock,
 * TIA_CLOCKS_PER_CPU to a CPU cycle; it is run up to the CPU when the CPU
 * touches it (a2600_bus.h), and WSYNC holds the CPU (RDY) for
 * tia_wsync_cycles(), to the end of the scanline.  Frames are what the
 * program makes them (VSYNC to VSYNC); the window shows 240 lines centred
 * on the part the program un-blanks, each TIA pixel two pixels wide.
 *
 * Controllers (-device): cx40 (default) / cx10 joysticks and cx30 paddles,
 * one per jack - a table of kinds in a2600_input.c.  Cartridges: a table of
 * bank-switching schemes in a2600_cart.c.  Console switches: Reset, Select, Color/B&W and the two
 * difficulty switches (keys, `sendkey reset`, `dipswitch`).
 *
 * GEMU16 (GEMU's hardware/mos/a2600/atari2600.h): the picture is the TIA's
 * colour bytes in the screen's own rows (px), shown through ipal - GEMU's
 * indexed window path, its ARGB frame (fb) made only for a screendump; the
 * CPU's counts are 32-bit (a26_cycles(): GEMU's 64-bit one); GEMU's hex
 * editor is GTK's (none here, as with GEMU's other displays).
 */

#define A2600_COLOR_HZ_NTSC 3579545.0
#define A2600_COLOR_HZ_PAL  3546894.0
#define A2600_FB_W (TIA_WIDTH * 2)
#define A2600_FB_H 240

enum {
    A26_ACT_P1_UP = 0, A26_ACT_P1_DOWN, A26_ACT_P1_LEFT, A26_ACT_P1_RIGHT, A26_ACT_P1_FIRE,
    A26_ACT_P2_UP,     A26_ACT_P2_DOWN, A26_ACT_P2_LEFT, A26_ACT_P2_RIGHT, A26_ACT_P2_FIRE,
    A26_ACT_RESET, A26_ACT_SELECT, A26_ACT_COLOR, A26_ACT_LEFT_DIFF, A26_ACT_RIGHT_DIFF,
    A26_NUM_ACTIONS
};

/* Debugger state (a2600_debug.c). */
#define A26_FULL_W (TIA_LINE_CLOCKS * 2)   /* full-frame view: every color clock */
#define A26_FULL_H TIA_MAX_LINES
#define A26_HISTORY 16

typedef struct {
    int      lines, vsync_end, first_lit, last_lit;
    uint64_t cycles;
} A26FrameStats;

typedef struct {
    int       break_line;      /* stop when the beam reaches it; -1 = off */
    uint32_t  stop_lines;      /* "scanline N": lines left before stopping */
    uint32_t  stop_frames;     /* "frame N": frames left before stopping */
    int       last_line;
    FILE     *trace;
    char      trace_path[256];
    bool      frame_watch;     /* report scanline-count changes */
    A26FrameStats hist[A26_HISTORY];
    int       hist_n, hist_pos;
    bool      autoreload;
    long      cart_mtime;      /* (GEMU: int64_t) */
    uint32_t  last_check_ms;
    /* The full-frame view, A26_FULL_W x A26_FULL_H as indices into
     * full_pal (GEMU: ARGB), in four quarters of 80 lines (36K each: a
     * malloc() is at most 64K); NULL until it is first shown */
#define A26_FULL_PARTS 4
    uint8_t  *full_px[A26_FULL_PARTS];
    uint8_t  *full_rows[A26_FULL_H];
    uint32_t  full_pal[256];
} A26Debug;

struct A26Core;

typedef struct Atari2600State {
    struct A26Core *core;   /* the core machine (stage T) */
    Mos6502   cpu;
    uint32_t  step_lo;      /* cpu.cycle_count as this instruction began (a26_cycles()) */
    Tia       tia;
    M6532     riot;
    A2600Cart cart;
    const MosConfig *cfg;

    uint8_t   bus;          /* last value on the data bus (saved; the CPU keeps it as data_bus) */
    uint16_t  last_addr;
    bool      wsync;        /* WSYNC written: hold the CPU to the end of the line */
    uint8_t   bus_fast;     /* cartridge fast path (a2600_bus.c) */
    uint16_t  bus_fast_mask;

    /* Console switches */
    bool      color;        /* Color (true) / B&W */
    bool      diff_a[2];    /* left/right difficulty: A (true) or B */

    uint32_t  held;          /* display actions held this frame */
    uint32_t  prev_held;
    uint32_t  inject_mask;   /* sendkey: actions to hold... */
    int       inject_frames; /* ...for this many frames */
    double    paddle[4];     /* 0 = fully clockwise ... 1 = counter-clockwise */

    double    color_hz;      /* NTSC or PAL color clock */
    bool      pal;           /* PAL palette in use (machine, or detected) */
    int       window_start;  /* first frame line shown */
    uint64_t  frame_start_cycle;

    char      cart_path[260];
    uint32_t  lut[128];      /* palette in use, ARGB */
    /* The picture as the TIA's colour bytes, each doubled, shown through
     * ipal (lut for every byte): the screen's rows (GEMU: px, no_argb) */
    uint8_t **px;
    uint32_t  ipal[256];

    A26Debug     dbg;

    GemuDisplay *display;
    GemuMonitor *monitor;
} Atari2600State;

/* The CPU's cycles: GEMU's 64-bit count (the low word may have gone round
 * in the instruction in progress, before cycle_hi follows it). */
static inline uint64_t a26_cycles(const Atari2600State *s) {
    uint32_t hi = s->cpu.cycle_hi;
    if (s->cpu.cycle_count < s->step_lo) hi++;
    return gemu_u64(hi, s->cpu.cycle_count);   /* (GEMU16: no 64-bit shift) */
}
/* ...and after one, which (mos6502_step(), _reset()) moved cycle_hi on. */
static inline void a26_cycles_done(Atari2600State *s) {
    s->step_lo = s->cpu.cycle_count;
}

/* a2600_input.c: the controller a -device / device_add name is
 * (A2600_CTRL_NONE: none by that name). */
A2600Controller a26_controller_by_name(const char *name);
/* machine_atari2600.c: the TIA's core screen (stage T4) */
struct GemuScreen *a26_screen(Atari2600State *s);

/* machine_atari2600.c, for the debugger */
bool a26_reload_cart(Atari2600State *s, char *err, size_t err_len);
uint8_t a26_peek(const Atari2600State *s, uint16_t addr);
const uint32_t *a26_palette(const Atari2600State *s);   /* 128 ARGB entries */

/* a2600_debug.c */
void a26_debug_init(Atari2600State *s);
void a26_debug_destroy(Atari2600State *s);
void a26_debug_bind(Atari2600State *s);
bool a26_debug_before_step(Atari2600State *s);   /* true = stop here */
bool a26_debug_after_step(Atari2600State *s);
bool a26_debug_frame_done(Atari2600State *s, uint64_t cycles);
void a26_debug_poll(Atari2600State *s);           /* once per host frame */
void a26_debug_present(Atari2600State *s);
bool a26_debug_full_dump(Atari2600State *s, const char *path, bool *ok);
void a26_debug_toggle_colors(void *ud);
void a26_debug_reload(void *ud);

Atari2600State *atari2600_create (const MosConfig *cfg);
void            atari2600_run    (Atari2600State *s, const MosConfig *cfg);
void            atari2600_destroy(Atari2600State *s);
