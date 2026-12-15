#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* CDP1802 machine-cycle frequency */
#define CDP1802_CLOCK_HZ          1760000UL
#define CDP1802_CLOCKS_PER_MCYCLE 8u
#define CDP1802_MCYCLES_PER_SEC   (CDP1802_CLOCK_HZ / CDP1802_CLOCKS_PER_MCYCLE)

/* NTSC frame: 262 lines x 14 machine cycles (~60 Hz) */
#define CDP1861_LINES_TOTAL        262
#define CDP1861_MCYCLES_PER_LINE   14
#define CDP1861_MCYCLES_PER_FRAME  (CDP1861_LINES_TOTAL * CDP1861_MCYCLES_PER_LINE)
/* PAL (the Studio II's clones): 312 lines, 50 Hz */
#define CDP1861_PAL_LINES_TOTAL       312
#define CDP1861_PAL_MCYCLES_PER_FRAME (CDP1861_PAL_LINES_TOTAL * CDP1861_MCYCLES_PER_LINE)

#define CDP1861_DISPLAY_W          64
#define CDP1861_DISPLAY_H          128
#define CDP1861_BYTES_PER_LINE     (CDP1861_DISPLAY_W / 8)
#define CDP1861_FIRST_LINE         64
#define CDP1861_LAST_LINE          191

#define CDP1802_DMA_QUEUE_CAP      2048u

typedef enum {
    CDP1802_S_EXECUTE,   /* reset-init lands here first */
    CDP1802_S_FETCH,
    CDP1802_S_DMA,
    CDP1802_S_INTERRUPT,
} Cdp1802CycleState;

/* GEMU's steps a machine cycle at a time and calls the machine in each one
 * (on_sync): 220,000 calls a second.  Here the machine says for how many
 * cycles nothing outside changes, and cdp1802_run() goes through those
 * an instruction at a time; cycle for cycle it's the same CPU (tests/
 * vip_core.c). */
typedef struct Cdp1802 {
    /* Registers */
    uint8_t  D;
    uint8_t  DF;
    uint8_t  B;
    uint8_t  P;           /* program-counter register selector */
    uint16_t R[16];
    uint8_t  X;           /* data-pointer register selector */
    uint8_t  N;           /* low nibble of the fetched instruction ... */
    uint8_t  I;           /* ... and high (between fetch and execute) */
    uint8_t  T;           /* saved X,P at interrupt time */
    uint8_t  IE;          /* interrupt enable */
    uint8_t  Q;           /* Q flip-flop */
    uint8_t  EF[4];       /* external flag inputs EF1-EF4 */

    /* Execution state */
    uint8_t  state;       /* Cdp1802CycleState */
    uint8_t  exec_left;   /* execute-cycles remaining for current insn */
    bool     idle;
    bool     init_pending; /* true = waiting for first execute after reset */

    /* Pending external requests (GEMU's DMA queue has a callback for every
     * byte; they all go to the one place, so a count will do) */
    bool     dma_out_pending;
    bool     irq_pending;
    bool     yield;       /* cdp1802_yield() */
    uint16_t dma_next;    /* bytes asked for, not queued yet */
    uint16_t dma_count;   /* queued */

    /* Flat memory (caller-owned): 64 KB from the start of a segment */
    uint8_t *mem;
    uint16_t memory_addr; /* OUT: the memory address on the bus */

    /* Callbacks (all optional) */
    uint8_t (*io_in)(uint8_t port, void *ud);
    void    (*io_out)(uint8_t port, uint8_t val, void *ud);
    uint8_t (*mem_read)(uint16_t addr, void *ud);      /* both or none */
    void    (*mem_write)(uint16_t addr, uint8_t val, void *ud);
    void    (*q_out)(uint8_t q, void *ud);
    void    (*panic)(struct Cdp1802 *cpu, const char *reason, void *ud);
    void    *io_ud;
    void    *panic_ud;
    /* DMA-out: n bytes on their way from memory to the device */
    void    (*dma_out)(const uint8_t *bytes, unsigned n, void *ud);
    void    *dma_ud;

    uint32_t cycle_count;   /* (goes round after 5 hours: compare differences) */
    uint32_t insn_count;
} Cdp1802;

void cdp1802_init(Cdp1802 *cpu, uint8_t *mem);
void cdp1802_reset(Cdp1802 *cpu);
/* Run n machine cycles, in which nothing outside the CPU changes but by what
 * it does itself.  Returns how many it ran: fewer when a callback called
 * cdp1802_yield(), after that instruction. */
unsigned cdp1802_run(Cdp1802 *cpu, unsigned n);
/* The monitor's info cpu: D, DF, P, X, T, IE, Q, EF, the count, R0-RF */
void cdp1802_format_state(const Cdp1802 *cpu, char *buf, size_t len);
static inline void cdp1802_yield(Cdp1802 *cpu) { cpu->yield = true; }

/* Called by peripherals to queue requests */
void cdp1802_request_dma_out(Cdp1802 *cpu, uint16_t count);
static inline void cdp1802_request_irq(Cdp1802 *cpu) { cpu->irq_pending = true; }
