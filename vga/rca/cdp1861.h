#pragma once
#include "cdp1802.h"
#include <stdint.h>
#include <stdbool.h>

typedef struct Cdp1861 {
    uint16_t lines_total;    /* 262 = NTSC, 312 = PAL; set before the first run */
    uint16_t line_counter;
    uint8_t  mcycle;         /* machine-cycle counter within scan line (0-13) */
    bool     display_on;     /* set via IN 1 (enable) / OUT 1 (disable) */
    bool     int_fired;      /* true after interrupt fired this frame; gates DMA */
    bool     int_with_display; /* wiring: no interrupt while the display is off */
    uint16_t display_addr;   /* byte position within the framebuffer (0..1023) */
} Cdp1861;

void cdp1861_init(Cdp1861 *vdc);
void cdp1861_reset(Cdp1861 *vdc);

/* Run the CPU and the video chip together for up to n machine cycles;
 * returns how many (fewer when one of the CPU's callbacks asked to stop:
 * cdp1802_yield).  Its DMA goes to the CPU's dma_out; display_addr is the
 * first byte's place in the frame. */
unsigned cdp1861_run(Cdp1861 *vdc, Cdp1802 *cpu, unsigned n);

/*
 * Enable/disable the display.
 *
 * On the COSMAC VIP: IN 1 enables, OUT 1 disables (SC lines of the 1802 drive
 * the CDP1861 enable pin directly). Q output is NOT the display enable -
 * Q drives the audio tone generator.  (From a CPU callback, yield after it:
 * cdp1861_run() has looked ahead.)
 */
static inline void cdp1861_set_display(Cdp1861 *vdc, bool on) {
    if (!on) {
        vdc->display_addr = 0;
        vdc->int_fired    = false;
    }
    vdc->display_on = on;
}
