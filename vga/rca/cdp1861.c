#include "cdp1861.h"
#include <string.h>

#define PER_LINE CDP1861_MCYCLES_PER_LINE
#define AT(line, mc) ((line) * PER_LINE + (mc))

void cdp1861_init(Cdp1861 *vdc) {
    memset(vdc, 0, sizeof(*vdc));
    vdc->lines_total = CDP1861_LINES_TOTAL;     /* default: NTSC */
}

void cdp1861_reset(Cdp1861 *vdc) {
    vdc->line_counter = 0;
    vdc->mcycle       = 0;
    vdc->display_addr = 0;
    vdc->display_on   = false;
    vdc->int_fired    = false;
}

static void advance(Cdp1861 *vdc, unsigned n) {
    n += vdc->mcycle;
    if (n >= PER_LINE) {
        vdc->line_counter += n / PER_LINE;
        n %= PER_LINE;
        if (vdc->line_counter >= vdc->lines_total) vdc->line_counter -= vdc->lines_total;
    }
    vdc->mcycle = (uint8_t)n;
}

/* A machine cycle's signals to the CPU. */
static void sync(Cdp1861 *vdc, Cdp1802 *cpu) {
    uint16_t lc = vdc->line_counter;
    uint8_t  mc = vdc->mcycle;

    /* EF1 (EFX pin, active-low): driven LOW (EF=0) during the blanking
     * windows near frame boundaries; HIGH (EF=1) during active display. */
    cpu->EF[0] = !((lc >= 60 && lc <= 63) || (lc >= 188 && lc <= 191));

    /* The interrupt, at machine cycle 2 of line 62, display on or not.
     * (Gating it on display_on is a deadlock on machines, the Pecom 32 for
     * one, where the interrupt routine is the only code that turns the
     * display on.)  The real chip does hold it back while the display is
     * off, and the VIP's monitor ROM counts on that: it points R1 at its
     * interrupt routine just before it turns the display on. */
    if (lc == 62 && mc == 2 && (vdc->display_on || !vdc->int_with_display)) {
        cdp1802_request_irq(cpu);
        vdc->int_fired = true;
    }

    /* DMA-out at machine cycle 4 of each active line, but only after the
     * frame interrupt and with the display on: without that the first DMA
     * goes out with an uninitialised R[0].
     *
     * The line's place in the frame is fixed here: the CPU finishes its
     * instruction first, so the last bytes can arrive when line_counter has
     * moved on. */
    if (vdc->display_on && vdc->int_fired &&
        lc >= CDP1861_FIRST_LINE && lc <= CDP1861_LAST_LINE && mc == 4) {
        vdc->display_addr = (lc - CDP1861_FIRST_LINE) * CDP1861_BYTES_PER_LINE;
        cdp1802_request_dma_out(cpu, 8);
    }

    advance(vdc, 1);
}

/* How many of the next cycles' sync()s would do nothing but count. */
static unsigned quiet(const Cdp1861 *vdc) {
    static const unsigned edges[] = { AT(60, 0), AT(62, 2), AT(64, 0), AT(188, 0), AT(192, 0) };
    unsigned lc = vdc->line_counter, mc = vdc->mcycle, now = AT(lc, mc), i = 0;
    while (i < 5 && edges[i] < now) i++;
    unsigned n = (i < 5 ? edges[i] : AT(vdc->lines_total + 60u, 0)) - now;
    if (vdc->display_on && vdc->int_fired && lc >= CDP1861_FIRST_LINE && lc <= CDP1861_LAST_LINE) {
        unsigned m = mc <= 4 ? 4 - mc : PER_LINE + 4 - mc;          /* the next DMA */
        if (m < n) n = m;
    }
    return n;
}

unsigned cdp1861_run(Cdp1861 *vdc, Cdp1802 *cpu, unsigned n) {
    unsigned left = n;
    do {
        sync(vdc, cpu);
        unsigned k = 1 + quiet(vdc), done;
        if (k > left) k = left;
        done = cdp1802_run(cpu, k);
        advance(vdc, done - 1);
        left -= done;
    } while (left && !cpu->yield);
    return n - left;
}
