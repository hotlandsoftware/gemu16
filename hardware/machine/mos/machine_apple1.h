#pragma once
#include "mos6502.h"
#include "mos6502cfg.h"
#include "controller/pia6821.h"
#include "gemu/monitor.h"
#include "gemu/state_pages.h"
#include <stdint.h>
#include <stdbool.h>

typedef struct Apple1Display Apple1Display;

struct Apple1Core;

/* GEMU's, but for 16 bits: the memory is a segment of its own, the ROM map
 * a bit per address, and curses isn't here (the window is the terminal).
 * A serial terminal (-device vt100) types into it, as in GEMU's window. */
typedef struct Apple1State {
    struct Apple1Core *core;   /* the core machine */
    Mos6502         *cpu;      /* the cpu device's */
    const MosConfig *cfg;
    GemuMonitor     *monitor;
    Apple1Display   *display;
    uint8_t         *mem;      /* 64 KB: a segment */
    GemuPages        mem_pages;  /* it, in a save state */
    uint8_t          rom_map[0x10000 / 8];   /* a bit per address: ROM */
    uint32_t         ram_size;
    char             tape_path[260];
    uint16_t         tape_addr;
    uint32_t         tape_size;
    char             mon_line[128];
    int              mon_len;
    uint16_t         mon_last_addr;
    /* The 6821 at $D010-$D013: the keyboard on port A (a key's code, bit 7
     * set, latched in key_data; its strobe on CA1), the display on port B
     * (PB0-6 the character, PB7 busy). */
    Pia6821         *pia;      /* the pia device's */
    uint8_t          key_data;
    bool             have_monitor_rom;
    bool             native_monitor;
    bool             quit_requested;
} Apple1State;

/* Whether address a is ROM (rom_map: a bit per address). */
#define IS_ROM(s, a)   ((s)->rom_map[(uint16_t)(a) >> 3] >> ((a) & 7u) & 1u)

Apple1State *apple1_create (const MosConfig *cfg);
void         apple1_destroy(Apple1State *s);
void         apple1_run    (Apple1State *s, const MosConfig *cfg);
