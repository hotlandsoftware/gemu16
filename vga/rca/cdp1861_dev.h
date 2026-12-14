#pragma once
/*
 * The CDP1861 as a core device: it owns its Cdp1861 and registers its state.
 * The machine runs it with the CPU (cdp1861_run()); its interrupt and DMA
 * requests go to the CPU through the 1802's own handshake.
 */
#include "cdp1861.h"
#include "gemu/dev/device.h"

extern const GemuDeviceType gemu_cdp1861_type;

Cdp1861 *gemu_cdp1861(GemuDevice *d);
