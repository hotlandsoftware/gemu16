#pragma once
/*
 * The CDP1802 as a core device: it owns its Cdp1802 and registers its state.
 * The machine sets the memory (cdp1802's mem, or mem_read/mem_write) and the
 * callbacks after adding it.  The EF inputs stay fields the machine sets;
 * interrupt and DMA requests stay cdp1802_request_irq/_dma_out, the chip's
 * own handshake.
 *
 * gemu_cdp1802_exec() makes it the machine's executor at hz machine cycles
 * a second.  run goes up to n (> 0) machine cycles with the machine's
 * extras (the EF inputs, the beam) and returns how many it went; NULL =
 * cdp1802_run.  (GEMU's has a hook for every cycle and some for its
 * monitor.)
 */
#include "cdp1802.h"
#include "gemu/dev/device.h"
#include "gemu/dev/scheduler.h"

extern const GemuDeviceType gemu_cdp1802_type;

Cdp1802      *gemu_cdp1802(GemuDevice *d);
GemuExecutor *gemu_cdp1802_exec(GemuDevice *d, uint32_t hz,
                                unsigned (*run)(void *ud, unsigned n), void *ud);
