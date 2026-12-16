#pragma once
#include "mos6502.h"
#include "mos6502cfg.h"
#include "gemu/monitor.h"
#include "gemu/state_pages.h"
#include <stdint.h>
#include <stdbool.h>

/*
 * Generic 6502 machine: flat address space (default 64 KB, override with -m).
 *   RAM: 0x0000-0xDEFF  (up to mem_size bytes, writable by default)
 *   I/O: 0xDF00-0xDFFF  (memory-mapped peripherals, always present)
 *   ROM: overlaid at load time - those ranges become read-only
 *
 * I/O map:
 *   $DF00  Timer reload low byte   (W) / current count low  (R)
 *   $DF01  Timer reload high byte  (W) / current count high (R)
 *   $DF02  Timer control           (R/W)
 *            bit 0  enable (1=counting)
 *            bit 1  IRQ enable
 *            bit 2  auto-reload on expiry (0=disable on expiry)
 *            bit 7  IRQ pending - write 1 to clear, read to test
 *   $DF10  Serial data             (W=TX to the terminal, R=RX from it)
 *   $DF11  Serial status           (R)
 *            bit 0  RX byte available
 *            bit 1  TX ready (always 1)
 *   $DF12  Serial control          (R/W)
 *            bit 0  RX IRQ enable
 *
 * Timer counts down in CPU cycles; reload=0 treated as 65536.
 * The CPU runs at 1 MHz.
 * GEMU's terminal is its stdin and stdout; here the console window
 * (gemu_terminal_open), a line at a time as a terminal's.
 *
 * Legacy debug port: write a byte to $F001 -> the terminal (test ROM compat).
 */

#define GENERIC_IO_BASE 0xDF00u
#define GENERIC_IO_END  0xDFFFu

struct MosGenericCore;

typedef struct MosGenericState {
    struct MosGenericCore *core;   /* the core machine */
    Mos6502         *cpu;          /* the cpu device's */
    const MosConfig *cfg;
    uint8_t         *mem;      /* flat address space (a segment of its own, mem_size bytes) */
    uint8_t          rom_map[0x2000]; /* bit set: read-only at that offset of mem */
    uint32_t         mem_size; /* size of mem[] */
    GemuPages        mem_pages;

    /* Timer ($DF00-$DF02) */
    uint16_t timer_reload;     /* countdown period in CPU cycles (0 = 65536) */
    uint8_t  timer_ctrl;       /* control register (bits 0-2; bit7 is pending, not stored) */
    bool     timer_pending;    /* IRQ pending flag */
    uint32_t timer_next_fire;  /* cpu.cycle_count when next expiry occurs */

    /* Serial ($DF10-$DF12) */
    uint8_t  serial_ctrl;      /* control register */
    uint8_t  serial_rxq[16];   /* RX circular FIFO */
    uint8_t  serial_rxq_r;     /* read index (0-15) */
    uint8_t  serial_rxq_w;     /* write index (0-15) */
    uint8_t  serial_rxq_cnt;   /* bytes currently in FIFO */

    GemuMonitor     *monitor;
} MosGenericState;

MosGenericState *mos_generic_create (const MosConfig *cfg);
void             mos_generic_destroy(MosGenericState *s);
void             mos_generic_run    (MosGenericState *s, const MosConfig *cfg);
