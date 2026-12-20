#pragma once
/*
 * The 2600's core machine (stage T), shared by machine_atari2600.c (the
 * devices, state, executor, screen and stream) and a2600_bus.c (the bus).
 * (GEMU's a2600_core.h; GEMU16: the space's decode cached by a
 * GemuSpaceCache, GEMU's slots by page; the CPU's reads without a call from
 * view, its direct[] pages.)
 */
#include "atari2600.h"
#include "gemu/dev/device.h"
#include "gemu/dev/scheduler.h"
#include "gemu/dev/screen.h"
#include "gemu/dev/space.h"
#include "gemu/dev/space_cache.h"
#include "gemu/dev/stream.h"

typedef struct A26Core {
    GemuMachine *machine;
    GemuDevice  *board, *cpu, *tia, *riot, *cart;
    /* T2: the 6507's bus, 13 bits */
    GemuSpace   *bus;
    GemuMapping *rom_map[2];   /* the cartridge's ROM as plain memory (its fast path) */
    const uint8_t *rom_at;     /* where rom_map[0] points (a26_cart_fast_rom()) */
    /* reads, writes: how each page is served (a2600_bus.c) */
    GemuSpaceCache cache;
    /* the CPU's reads without a call (a26_fast_refresh()): the ROM in
     * view's $1000-$1FFF, the pages marked in the CPU's direct[] */
    uint8_t     *view;
    const uint8_t *view_at;    /* the a26_cart_fast_rom() view holds a copy of; NULL: none */
    /* T3: the 6507 runs the machine, in colour clocks (a26_exec_run()) */
    GemuExecutor *exec;
    uint32_t     run_start;    /* cpu.cycle_count when this run began */
    bool         stopped;      /* the last run ended at a breakpoint, a debugger stop or a pause */
    /* T4: the TIA's picture, the 240-line window as the TV shows it */
    GemuScreen  *screen;
    int          screen_lines, screen_top;   /* the raw timing as last set */
    /* T5: the TIA's sound */
    GemuStream  *sound;
} A26Core;

bool a26_bus_build(Atari2600State *s);   /* the space and its mappings */
void a26_maps_sync(Atari2600State *s);   /* the ROM windows, after a cartridge change or a load */
