#include "machine_mos.h"
#include "gemu/dev/space_cache.h"
#include "mos6502_dev.h"
#include "gemu/console.h"
#include "gemu/memory.h"
#include "gemu/gemu_display.h"
#include "gemu/dev/device.h"
#include "gemu/dev/line.h"
#include "gemu/dev/option.h"
#include "gemu/dev/scheduler.h"
#include "gemu/dev/space.h"
#include "gemu/dev/state.h"
#include "gemu/util.h"
#include <i86.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GENERIC_HZ 1000000UL  /* the CPU's clock */
#define GENERIC_FRAME_HZ 60u  /* host frames: serial polled, monitor served */

#define IS_ROM(s, off) ((s)->rom_map[(uint16_t)(off) >> 3] >> ((off) & 7u) & 1u)

/* ── IRQ aggregator ──────────────────────────────────────────────────────── */

static void generic_irq_line(MosGenericState *s, bool level);
void mos_generic_destroy(MosGenericState *s);
static void generic_update_irq(MosGenericState *s) {
    generic_irq_line(s,
        (s->timer_pending  && (s->timer_ctrl  & 0x02u)) ||
        (s->serial_rxq_cnt && (s->serial_ctrl & 0x01u)));
}

/* ── Timer ───────────────────────────────────────────────────────────────── */

static uint32_t timer_period(MosGenericState *s) {
    return s->timer_reload ? (uint32_t)s->timer_reload : 0x10000UL;
}

/* Call once per instruction in the run loop. */
static void generic_timer_tick(MosGenericState *s) {
    if (!(s->timer_ctrl & 0x01u)) return;
    if ((int32_t)(s->cpu->cycle_count - s->timer_next_fire) < 0) return;

    s->timer_pending = true;

    if (s->timer_ctrl & 0x04u)        /* auto-reload: advance from last fire */
        s->timer_next_fire += timer_period(s);
    else
        s->timer_ctrl &= ~0x01u;      /* one-shot: disable */

    generic_update_irq(s);
}

/* ── Serial ──────────────────────────────────────────────────────────────── */

/* The terminal's input into the RX FIFO. Call once per frame. */
static void generic_poll_serial(MosGenericState *s) {
    while (s->serial_rxq_cnt < 16u) {
        int b = gemu_terminal_read();
        if (b < 0) break;

        s->serial_rxq[s->serial_rxq_w] = (uint8_t)b;
        s->serial_rxq_w = (uint8_t)((s->serial_rxq_w + 1u) & 15u);
        s->serial_rxq_cnt++;
    }
    if (s->serial_rxq_cnt) generic_update_irq(s);
}

static void generic_putc(uint8_t val) { gemu_terminal_write(&val, 1); }

/* ── Memory callbacks ────────────────────────────────────────────────────── */

/* The I/O page ($DF00-$DFFF) as a handler: the timer and the serial port. */
static uint8_t io_r8(void *ud, uint32_t off) {
    MosGenericState *s = ud;
    switch (off) {
    case 0x00u:  /* $DF00 timer reload lo */
        return (uint8_t)(s->timer_reload);
    case 0x01u:  /* $DF01 timer reload hi */
        return (uint8_t)(s->timer_reload >> 8);
    case 0x02u:  /* $DF02 timer control + pending */
        return (uint8_t)(s->timer_ctrl | (s->timer_pending ? 0x80u : 0u));
    case 0x10u:  /* $DF10 serial RX data */
        if (s->serial_rxq_cnt) {
            uint8_t b = s->serial_rxq[s->serial_rxq_r];
            s->serial_rxq_r   = (uint8_t)((s->serial_rxq_r + 1u) & 15u);
            s->serial_rxq_cnt--;
            generic_update_irq(s);
            return b;
        }
        return 0;
    case 0x11u:  /* $DF11 serial status */
        return (uint8_t)(0x02u | (s->serial_rxq_cnt ? 0x01u : 0u));  /* TX always ready */
    case 0x12u:  /* $DF12 serial control */
        return s->serial_ctrl;
    }
    return 0;
}

/* Monitor memory view: RAM/ROM directly; in the $DFxx I/O page only the
 * side-effect-free timer/serial status registers ($DF10 pops the RX FIFO). */
static bool generic_mon_read(void *ud, uint64_t addr, uint8_t *val) {
    MosGenericState *s = ud;
    if (addr > 0xFFFF) return false;
    if (addr >= GENERIC_IO_BASE && addr <= GENERIC_IO_END) {
        switch ((unsigned)addr - GENERIC_IO_BASE) {
        case 0x00u: *val = (uint8_t)(s->timer_reload);      return true;
        case 0x01u: *val = (uint8_t)(s->timer_reload >> 8); return true;
        case 0x02u: *val = (uint8_t)(s->timer_ctrl | (s->timer_pending ? 0x80u : 0u)); return true;
        case 0x11u: *val = (uint8_t)(0x02u | (s->serial_rxq_cnt ? 0x01u : 0u)); return true;
        case 0x12u: *val = s->serial_ctrl; return true;
        }
        return false;
    }
    *val = s->mem[(uint32_t)addr % s->mem_size];
    return true;
}

/* Writes go to RAM only (not ROM, the I/O page or the $F001 debug port). */
static bool generic_mon_write(void *ud, uint64_t addr, uint8_t val) {
    MosGenericState *s = ud;
    if (addr > 0xFFFF || addr == 0xF001u) return false;
    if (addr >= GENERIC_IO_BASE && addr <= GENERIC_IO_END) return false;
    uint32_t off = (uint32_t)addr % s->mem_size;
    if (IS_ROM(s, off)) return false;
    s->mem[off] = val;
    return true;
}

static void generic_mon_cpu_state(void *ud, char *buf, size_t len) {
    const MosGenericState *s = ud;
    mos6502_format_state(s->cpu, buf, len);
}

static void io_w8(void *ud, uint32_t off, uint8_t val) {
    MosGenericState *s = ud;
    switch (off) {
    case 0x00u:  /* $DF00 timer reload lo */
        s->timer_reload = (uint16_t)((s->timer_reload & 0xFF00u) | val);
        break;
    case 0x01u:  /* $DF01 timer reload hi */
        s->timer_reload = (uint16_t)((s->timer_reload & 0x00FFu) | ((uint16_t)val << 8));
        break;
    case 0x02u: {  /* $DF02 timer control */
        bool was_enabled = (s->timer_ctrl & 0x01u) != 0;
        bool now_enabled = (val           & 0x01u) != 0;
        if (val & 0x80u)                 /* write 1 to bit7 = clear pending */
            s->timer_pending = false;
        s->timer_ctrl = (uint8_t)(val & 0x7Fu);   /* bit7 is status-only, not stored */
        if (!was_enabled && now_enabled)  /* rising enable edge: arm timer */
            s->timer_next_fire = s->cpu->cycle_count + timer_period(s);
        generic_update_irq(s);
        s->cpu->run_stop = true;         /* (the run is to end at the next expiry) */
        break;
    }
    case 0x10u:  /* $DF10 serial TX data */
        generic_putc(val);
        break;
    case 0x12u:  /* $DF12 serial control */
        s->serial_ctrl = val;
        generic_update_irq(s);
        break;
    /* $DF11 serial status is read-only; $DF13-$DFFF reserved */
    }
}

/* Legacy debug port: a write to $F001 goes to the terminal (test ROMs);
 * reads are the memory under it. */
static void debug_w8(void *ud, uint32_t off, uint8_t val) {
    (void)ud; (void)off;
    generic_putc(val);
}
/* ROM: writes dropped, reads the memory under it. */
static void rom_w8(void *ud, uint32_t off, uint8_t val) { (void)ud; (void)off; (void)val; }

static const GemuHandlers io_handlers    = { .r8 = io_r8, .w8 = io_w8 };
static const GemuHandlers debug_handlers = { .w8 = debug_w8 };
static const GemuHandlers rom_handlers   = { .w8 = rom_w8 };

/* ── The core machine ────────────────────────────────────────────────────────
 * board (mos-generic-board): the memory, the timer and the serial port;
 * cpu (mos6502): the CPU and the machine's executor at 1 MHz.
 * The bus, "program" (16 bits): the memory repeated every mem_size bytes
 * (an address decodes as addr % mem_size); over it, at priority 1, a
 * write-dropping handler on each ROM (the reads are the memory), and at
 * priority 2 the I/O page and the debug port.  The timer's and the serial
 * port's interrupt is the board's "irq" line to the CPU's.  The CPU reads
 * (and writes) the memory's pages below mem_size itself where the bus has
 * nothing over them (direct[]), unless the monitor watches memory. */
typedef struct MosGenericCore {
    GemuMachine *machine;
    GemuDevice  *board, *cpu;
    GemuSpace   *bus;
    GemuSpaceCache       cache;
    GemuLine    *irq;
    bool         direct;
} MosGenericCore;

static void generic_irq_line(MosGenericState *s, bool level) {
    gemu_line_set(s->core->irq, level);
}

static uint8_t generic_mem_read(uint16_t addr, void *ud) {
    MosGenericState *s = ud;
    gemu_monitor_check_read(s->monitor, addr);
    return gemu_space_cache_read8(&s->core->cache, addr);
}

static void generic_mem_write(uint16_t addr, uint8_t val, void *ud) {
    MosGenericState *s = ud;
    gemu_monitor_check_write(s->monitor, addr);
    gemu_space_cache_write8(&s->core->cache, addr, val);
}

/* direct[]: a page the CPU reads in mem itself is all memory (below
 * mem_size, not the I/O page, not the debug port's); one it writes, all RAM
 * too. */
static void generic_direct(MosGenericState *s, bool on) {
    Mos6502 *cpu = s->cpu;
    s->core->direct = on;
    memset(cpu->direct, 0, sizeof cpu->direct);
    if (!on) return;
    for (unsigned p = 0; p < 256; p++) {
        uint32_t base = (uint32_t)p << 8;
        if (base + 256 > s->mem_size || p == (GENERIC_IO_BASE >> 8)) continue;
        uint8_t f = MOS6502_DIRECT_RD;
        if (p != 0xF0u && !s->rom_map[base >> 3] && !s->rom_map[(base >> 3) + 1] &&
            !s->rom_map[(base >> 3) + 2] && !s->rom_map[(base >> 3) + 3]) {
            unsigned i;
            for (i = 4; i < 32 && !s->rom_map[(base >> 3) + i]; i++) {}
            if (i == 32) f |= MOS6502_DIRECT_WR;
        }
        cpu->direct[p] = f;
    }
}

static void generic_board_describe(GemuDevice *d, char *buf, size_t len) {
    const MosGenericState *s = *(MosGenericState **)d->priv;
    snprintf(buf, len, "%u KB memory\n"
             "timer: reload %04X, control %02X%s, next at cycle %lu\n"
             "serial: control %02X, %u byte(s) waiting",
             (unsigned)(s->mem_size / 1024), s->timer_reload, s->timer_ctrl,
             s->timer_pending ? ", IRQ pending" : "", (unsigned long)s->timer_next_fire,
             s->serial_ctrl, s->serial_rxq_cnt);
}

static const GemuDeviceType generic_board_type = {
    .name = "mos-generic-board", .desc = "Generic 6502 board (memory, timer, serial port)",
    .size = sizeof(MosGenericState *), .describe = generic_board_describe,
};

#define B(field) ok &= GEMU_STATE_MEMBER(d, "", s, field)
/* The board's state: the memory (ROM included: it is in the same array),
 * the timer and the serial port.  Not saved: rom_map (from the ROMs). */
static bool generic_board_state(MosGenericState *s, GemuDevice *d) {
    bool ok = gemu_state_pages(d, "mem", &s->mem_pages);
    B(timer_reload); B(timer_ctrl); B(timer_pending); B(timer_next_fire);
    B(serial_ctrl); B(serial_rxq); B(serial_rxq_r); B(serial_rxq_w); B(serial_rxq_cnt);
    return ok;
}
#undef B

static bool generic_bus_build(MosGenericState *s) {
    MosGenericCore *c = s->core;
    if (!(c->bus = gemu_space_new(c->machine, "program", 16, 8, GEMU_LITTLE_ENDIAN)))
        return false;
    c->cache.space = c->bus;
    for (uint32_t base = 0; base < 0x10000UL; base += s->mem_size) {
        uint32_t n = 0x10000UL - base < s->mem_size ? 0x10000UL - base : s->mem_size;
        GemuMapping *mp = gemu_space_map_ram(c->bus, base, n, s->mem, 0, 0);
        if (!mp) return false;
        gemu_mapping_set_name(mp, "memory");
    }
    return gemu_space_map(c->bus, GENERIC_IO_BASE, 0x100, &io_handlers, s, 2, 0) &&
           gemu_space_map(c->bus, 0xF001, 1, &debug_handlers, s, 2, 0);
}

/* The ROMs' write protection: a handler that drops writes over each ROM,
 * wherever the memory repeats.  After loading them (create, reset). */
static void generic_rom_maps(MosGenericState *s) {
    MosGenericCore *c = s->core;
    if (!c || !c->bus) return;
    for (GemuMapping *mp = gemu_space_mappings(c->bus), *next; mp; mp = next) {
        next = mp->next;
        if (mp->ud == s && mp->h.w8 == rom_w8) gemu_mapping_remove(mp);
    }
    for (uint32_t off = 0; off < s->mem_size; ) {
        if (!IS_ROM(s, off)) { off++; continue; }
        uint32_t end = off;
        while (end < s->mem_size && IS_ROM(s, end)) end++;
        for (uint32_t base = 0; base + off < 0x10000UL; base += s->mem_size) {
            uint32_t n = end - off;
            if (base + off + n > 0x10000UL) n = 0x10000UL - (base + off);
            gemu_space_map(c->bus, base + off, n, &rom_handlers, s, 1, 0);
        }
        off = end;
    }
    if (c->direct) generic_direct(s, true);
}

static bool generic_stop_before(MosGenericState *s) {
    return gemu_monitor_check_exec(s->monitor, s->cpu->PC);
}
static void generic_insn(MosGenericState *s) {
    mos6502_step(s->cpu);
    generic_timer_tick(s);
}
static bool generic_stop_after(MosGenericState *s) {
    return gemu_monitor_is_paused(s->monitor);
}

/* The executor's run: GEMU's instruction at a time, with its hooks, while
 * the monitor has breakpoints or watchpoints; else the CPU's own run, to
 * the timer's next expiry at most (GEMU ticks it after each instruction:
 * a run stops at the first instruction to end there or later). */
static uint32_t generic_run_cycles(void *ud, uint32_t n) {
    MosGenericState *s = ud;
    Mos6502 *cpu = s->cpu;
    uint32_t c0 = cpu->cycle_count;
    bool watch = gemu_monitor_has_mem_breakpoints(s->monitor);
    if (s->core->direct == watch) generic_direct(s, !watch);
    if (watch || gemu_monitor_has_exec_breakpoints(s->monitor)) {
        while (cpu->cycle_count - c0 < n) {
            if (generic_stop_before(s)) { gemu_machine_stop(s->core->machine); break; }
            generic_insn(s);
            if (generic_stop_after(s)) { gemu_machine_stop(s->core->machine); break; }
        }
        return cpu->cycle_count - c0;
    }
    while (cpu->cycle_count - c0 < n) {
        uint32_t left = n - (cpu->cycle_count - c0);
        if (s->timer_ctrl & 0x01u) {
            int32_t until = (int32_t)(s->timer_next_fire - cpu->cycle_count);
            if (until < 1) until = 1;
            if ((uint32_t)until < left) left = (uint32_t)until;
        }
        mos6502_run(cpu, left);
        generic_timer_tick(s);
    }
    return cpu->cycle_count - c0;
}

static bool generic_core_fail(MosGenericCore *c) {
    gemu_err("gemu-6502: core machine: %s\n", gemu_machine_error(c->machine)[0]
             ? gemu_machine_error(c->machine) : "a device couldn't be added");
    return false;
}

static bool generic_core_build(MosGenericState *s) {
    MosGenericCore *c = s->core = calloc(1, sizeof *c);
    if (!c || !(c->machine = gemu_machine_new("mos")))
        return false;
    static const GemuDeviceType *const set_types[] = { &generic_board_type };
    static char set[1][GEMU_OPTS_ROUTE_LEN], why[512];
    if (!gemu_opts_route(s->cfg->machine_opts, set_types, 1, set, why, sizeof why)) {
        gemu_err("gemu: %s\n", why);
        return false;
    }
    static const char *const variant[] = { "6502", "2a03", "2a07", "6501", "6507" };
    char cpu_opts[32];
    snprintf(cpu_opts, sizeof cpu_opts, "variant=%s", variant[s->cfg->cpu]);
    bool ok = (c->board = gemu_device_add(c->machine, &generic_board_type, "board", NULL, NULL)) &&
              (c->cpu = gemu_device_add(c->machine, &gemu_mos6502_type, "cpu", NULL, cpu_opts));
    if (ok) {
        *(MosGenericState **)c->board->priv = s;
        ok = generic_board_state(s, c->board);
    }
    if (!ok) return generic_core_fail(c);
    bool inited = gemu_machine_init(c->machine);
    if (inited) {
        s->cpu = gemu_mos6502(c->cpu);
        s->cpu->mem_read  = generic_mem_read;
        s->cpu->mem_write = generic_mem_write;
        s->cpu->mem_ud    = s;
        s->cpu->mem       = s->mem;
    }
    ok = inited && generic_bus_build(s) &&
         (c->irq = gemu_line_out(c->board, "irq")) && gemu_line_connect(c->irq, c->cpu, "irq", 0) &&
         gemu_mos6502_exec(c->cpu, GENERIC_HZ, generic_run_cycles, s);
    if (!ok || !gemu_machine_start(c->machine))
        return generic_core_fail(c);
    gemu_monitor_attach_machine(s->monitor, c->machine, "program");
    return true;
}

static void generic_core_free(MosGenericState *s) {
    if (!s->core) return;
    gemu_machine_free(s->core->machine);
    free(s->core);
    s->core = NULL;
}

/* ── ROM loading ─────────────────────────────────────────────────────────── */

static bool load_roms(MosGenericState *s, const MosConfig *cfg) {
    for (int i = 0; i < cfg->n_roms; i++) {
        uint32_t off = (cfg->roms[i].addr & 0xFFFFu) % s->mem_size;
        GemuMemory tmp;
        tmp.data = s->mem + (unsigned)off;
        tmp.size = s->mem_size - off;
        uint32_t len = 0;
        if (!gemu_mem_load_file(&tmp, 0, cfg->roms[i].path, &len)) {
            gemu_err("gemu-6502: failed to load '%s'\n", cfg->roms[i].path);
            return false;
        }
        for (uint32_t a = off; a < off + len; a++)
            s->rom_map[(uint16_t)a >> 3] |= (uint8_t)(1u << (a & 7u));
        gemu_log("gemu-6502: %lu bytes @ 0x%04X  <- %s\n",
                 (unsigned long)len, (unsigned)off, cfg->roms[i].path);
        gemu_monitor_register_rom(s->monitor, off, len, cfg->roms[i].path);
    }
    return true;
}

/* ── Machine lifecycle ───────────────────────────────────────────────────── */

MosGenericState *mos_generic_create(const MosConfig *cfg) {
    MosGenericState *s = calloc(1, sizeof(*s));
    if (!s) return NULL;

    s->cfg      = cfg;
    s->mem_size = cfg->mem_size ? cfg->mem_size : 0x10000UL;

    /* a segment of its own, from its start (the CPU's direct[] reads) */
    s->mem = halloc((long)s->mem_size, 1);
    if (!s->mem) {          /* (the C heap may be keeping what was freed) */
        _heapshrink();
        s->mem = halloc((long)s->mem_size, 1);
    }
    if (!s->mem || FP_OFF(s->mem)) {
        gemu_err("gemu-6502: out of memory\n");
        if (s->mem) hfree(s->mem);
        free(s);
        return NULL;
    }
    for (uint32_t p = 0; p < s->mem_size; p += 256) memset(s->mem + (unsigned)p, 0, 256);
    s->mem_pages.mem = s->mem;
    s->mem_pages.pages = (unsigned)(s->mem_size >> 8);

    s->monitor = gemu_monitor_create();
    GemuMonMemory mm;
    memset(&mm, 0, sizeof mm);
    mm.read = generic_mon_read;
    mm.write = generic_mon_write;
    mm.ud = s;
    mm.addr_bits = 16;
    gemu_monitor_set_memory(s->monitor, &mm);
    gemu_monitor_set_cpu_state_cb(s->monitor, generic_mon_cpu_state, s);

    if (!generic_core_build(s) || !load_roms(s, cfg)) {
        mos_generic_destroy(s);
        return NULL;
    }
    generic_rom_maps(s);

    mos6502_reset(s->cpu);

    if (cfg->has_start_addr)
        s->cpu->PC = cfg->start_addr;

    return s;
}

static void mos_generic_reset(MosGenericState *s, const MosConfig *cfg) {
    gemu_monitor_clear_roms(s->monitor);
    memset(s->rom_map, 0, sizeof s->rom_map);
    load_roms(s, cfg);
    generic_rom_maps(s);

    s->timer_ctrl    = 0;
    s->timer_pending = false;
    s->serial_ctrl   = 0;
    s->serial_rxq_r  = 0;
    s->serial_rxq_w  = 0;
    s->serial_rxq_cnt = 0;
    generic_update_irq(s);

    mos6502_reset(s->cpu);
    if (cfg->has_start_addr)
        s->cpu->PC = cfg->start_addr;
}

void mos_generic_destroy(MosGenericState *s) {
    generic_core_free(s);
    gemu_monitor_destroy(s->monitor);
    if (s->mem) hfree(s->mem);
    free(s);
}

/* ── Run loop ────────────────────────────────────────────────────────────── *
 * Per host frame (1/60 s): the terminal brought up to date, the serial port
 * polled, the monitor served, the machine run for 1/60 s of its time (the
 * cpu device's executor), then paced to real time.  The monitor's step runs
 * instructions directly.  The terminal closed (GEMU's Ctrl+C) ends it. */

/* One frame of mos_generic_run, the terminal aside. */
static bool generic_frame(MosGenericState *s, const MosConfig *cfg) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if      (cmd == GEMU_MON_QUIT)   { if (cfg->no_shutdown) gemu_monitor_shutdown_or_pause(s->monitor, true); else return false; }
        else if (cmd == GEMU_MON_RESET)  mos_generic_reset(s, cfg);
        else if (cmd == GEMU_MON_STEP) {
            for (uint32_t n = gemu_monitor_step_count(s->monitor); n; n--)
                generic_insn(s);
        }
    }

    GemuMachine *m = s->core->machine;
    if (!gemu_monitor_is_paused(s->monitor)) {
        generic_poll_serial(s);
        gemu_machine_run_until(m, gemu_machine_time(m) + GEMU_SEC(1) / GENERIC_FRAME_HZ);
        gemu_machine_pace(m, 0);
    } else {
        gemu_machine_pace_reset(m);
        gemu_sleep_ms(1000u / GENERIC_FRAME_HZ);
    }
    return true;
}

void mos_generic_run(MosGenericState *s, const MosConfig *cfg) {
    char title[96];
    gemu_window_title(title, sizeof title, NULL, false);
    if (!gemu_terminal_open(title, s->monitor)) {
        gemu_err("gemu-6502: cannot open the terminal window\n");
        return;
    }
    gemu_monitor_start(s->monitor);

    while (gemu_terminal_poll() && generic_frame(s, cfg)) {}

    gemu_log("gemu-6502: %llu cycles, %llu instructions\n",
             (unsigned long long)mos6502_cycles(s->cpu),
             (unsigned long long)mos6502_insns(s->cpu));

    gemu_monitor_stop(s->monitor);
    gemu_terminal_close();
}
