#pragma once
#include "cdp1802.h"
#include "cdp1861.h"
#include "cdp1869.h"
#include "rca.h"
#include "storage/tape.h"
#include "gemu/dev/space.h"

/* ── COSMAC VIP machine state ────────────────────────────────────────────── */

#define VIP_MEM_SIZE 0x10000UL

struct RcaVipCore;

typedef struct RcaVipState {
    struct RcaVipCore *core;   /* the core machine */
    Cdp1802 *cpu;              /* the cpu device's */
    Cdp1861 *vdc;              /* the vdc device's (CDP1861), or NULL */
    Cdp1869 *vis;              /* the vis device's (a VP-590's CDP1869), or NULL */
    RcaConfig *cfg;
    struct GemuDisplay *display;   /* NULL before and after the run */
    uint8_t *mem;              /* VIP_MEM_SIZE: a segment */

    /* Compact cassette tape */
    VipTape  tape;

    /* The CDP1861's picture: 64 x 128 pixels, 8 to a byte */
    uint8_t  vram[CDP1861_BYTES_PER_LINE * CDP1861_DISPLAY_H];
    bool     draw_flag;

    /* Hex keypad state */
    uint8_t  keys[16];    /* 1 = pressed */
    int      key_down;    /* the lowest key held, -1 = none */
    int      ascii_key;   /* pending ASCII key, -1 = none */

    /* Simple front-panel inputs used by VIP loaders/monitors. */
    bool     ef2_down;
} RcaVipState;

/* ── Public API ──────────────────────────────────────────────────────────── */

RcaVipState *rca_vip_create(RcaConfig *cfg);
void         rca_vip_destroy(RcaVipState *s);
void         rca_machine_run(RcaVipState *s);
