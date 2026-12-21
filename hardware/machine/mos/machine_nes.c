/*
 * (GEMU's machine_nes.c.  GEMU16: the 6502's 32-bit count read as GEMU's
 * 64-bit one (nes_cycles()); no fast reads in the CPU - every access is
 * nes_cpu_read()'s; the PPU's picture is its palette-index frame, the
 * screen's colours; PRG and CHR are huge memory; cartridges are .nes files
 * (no archives); save states go to files; no MIDI out, R.O.B. or Lua yet.)
 *
 * The NES / Famicom console: CPU bus, PPU, APU and their timing, DMA, the
 * controller ports, the cartridge connector (device/cart/nes_cart.h) and
 * its faults, the FDS RAM adapter, the VS. System's inputs, reset and save
 * states.  Everything the player sees and touches (the window, input
 * bindings, dialogs, save files, netplay, frame pacing) is the front end's:
 * nes_frontend.c and nes_netplay.c, through the API in nes.h.
 */
#include "nes.h"
#include "nes_vs.h"
#include "fds.h"
#include "fds_hle.h"
#include "romdb.h"
#include "gemu/console.h"
#include "gemu/memory.h"
#include "gemu/util.h"
#include "apu2a03.h"
#include "apu2a03_state.h"
#include "rp2c02_state.h"
#include "mos6502_state.h"
#include "cart/nes_cart_state.h"
#include "fds_state.h"
#include "gemu/dev/device.h"
#include "gemu/dev/line.h"
#include "gemu/dev/option.h"
#include "gemu/dev/scheduler.h"
#include "gemu/dev/screen.h"
#include "gemu/dev/stream.h"
#include "gemu/dev/space.h"
#include "gemu/dev/state.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <math.h>
#include <strings.h>

/* (GEMU16) GEMU's 64-bit cycle count: the 6502's 32-bit cycle_count and
 * cycle_hi, which mos6502_step() moves on only at the end of an
 * instruction - in one (in_step, begun at step_c0) a count that went round
 * is a turn ahead of cycle_hi. */
static uint64_t nes_cycles(const NesState *s) {
    uint32_t lo = s->cpu.cycle_count, hi = s->cpu.cycle_hi;
    if (s->in_step && lo < s->step_c0) hi++;
    return gemu_u64(hi, lo);         /* (GEMU16: no 64-bit shift) */
}
static void nes_set_cycles(NesState *s, uint64_t n) {
    uint32_t lo = (uint32_t)n, hi = gemu_u64_hi(n);
    if (s->in_step && lo < s->step_c0) hi--;
    s->cpu.cycle_count = lo;
    s->cpu.cycle_hi = hi;
}
static void nes_set_insns(NesState *s, uint64_t n) {
    s->cpu.insn_count = (uint32_t)n;
    s->cpu.insn_hi = (uint32_t)(n >> 32);
}
/* mos6502_step(), the count as above */
static void nes_cpu_step(NesState *s) {
    s->step_c0 = s->cpu.cycle_count;
    s->in_step = true;
    mos6502_step(&s->cpu);
    s->in_step = false;
}

/* ── The regions ─────────────────────────────────────────────────────────────
 * The CPU and the PPU each divide the board's crystal: NTSC's 21.477272 MHz
 * by 12 (2A03) and 4 (2C02), three dots a CPU cycle; PAL's 26.601712 MHz by
 * 16 (2A07) and 5 (2C07), 3.2; the Dendy's 26.601712 MHz by 15 (UA6527P)
 * and 5 (UA6538), three again in PAL's 312 lines.  As Mesen 2
 * (NesConstants.h, NesCpu.cpp, NesPpu.cpp).  Another -cpu is that chip in
 * the board: its divider of the same crystal, its APU's tables - consoles
 * nobody built, timed as they would run. */
static const NesRegion nes_regions[] = {
    { "NTSC",  21477272u, RP2C02_MODEL_2C02,   4, MOS_CPU_2A03    },
    { "PAL",   26601712u, RP2C02_MODEL_2C07,   5, MOS_CPU_2A07    },
    { "Dendy", 26601712u, RP2C02_MODEL_UA6538, 5, MOS_CPU_UA6527P },
    { "VS.",   21477272u, RP2C02_MODEL_2C04,   4, MOS_CPU_2A03    },
};

static const NesRegion *nes_region_of(const MosConfig *cfg) {
    if (cfg->is_dendy) return &nes_regions[2];
    if (cfg->is_pal)   return &nes_regions[1];
    if (cfg->vga == MOS_VGA_RP2C04_0004) return &nes_regions[3];
    return &nes_regions[0];
}

/* The CPU chip: its divider of the crystal, and whether its APU is the
 * 2A07's (PAL tables).  Any other 6502 as the 2A03. */
static unsigned nes_cpu_div(MosCpuType t) {
    return t == MOS_CPU_2A07 ? 16u : t == MOS_CPU_UA6527P ? 15u : 12u;
}

/* The board's clocks for cfg's CPU: M2 (to the nearest hertz) and the PPU's
 * dots a CPU cycle, as a reduced fraction. */
static void nes_clocks_setup(NesState *s, MosCpuType cpu) {
    unsigned cd = nes_cpu_div(cpu), pd = s->region->ppu_div, g = cd, b = pd;
    while (b) { unsigned t = g % b; g = b; b = t; }
    s->cpu_hz   = (s->region->master_hz + cd / 2u) / cd;
    s->dots_num = (uint8_t)(cd / g);
    s->dots_den = (uint8_t)(pd / g);
}

/* (GEMU16) GEMU's nes_dots_at(c), c * dots_num / dots_den, without its
 * 64-bit multiply and divide (library calls here, and these run every CPU
 * cycle the PPU is kept in step): the dots in a stretch of cycles depend
 * only on where in the dots_den-cycle pattern it starts - c's phase. */
static unsigned nes_dot_phase(const NesState *s, uint64_t c) {
    uint32_t d = s->dots_den;
    if (d == 1) return 0;
    uint32_t wrap = (0xFFFFFFFFuL % d + 1u) % d;      /* 2^32 mod d */
    return (unsigned)(((gemu_u64_hi(c) % d) * wrap + (uint32_t)c % d) % d);
}

/* PPU dots in the n CPU cycles from cycle c's start: GEMU's
 * nes_dots_at(c + n) - nes_dots_at(c). */
static uint32_t nes_dots_in(const NesState *s, uint64_t c, uint32_t n) {
    if (s->dots_den == 1) return n * s->dots_num;
    uint32_t r = nes_dot_phase(s, c), q = n / s->dots_den, m = n % s->dots_den;
    return q * s->dots_num + ((r + m) * s->dots_num) / s->dots_den - (r * s->dots_num) / s->dots_den;
}

/* ── The cartridge slot ────────────────────────────────────────────────── */

/* The cartridge's /IRQ changed (the FDS sets cart_irq itself). */
static void nes_cart_irq_changed(void *ud) {
    NesState *s = ud;
    s->cart_irq = s->cart.irq;
    nes_update_irq(s);
}

static void nes_cart_wire(NesState *s) {
    s->cart.ppu = &s->ppu;
    s->cart.irq_changed = nes_cart_irq_changed;
    s->cart.ud = s;
}

/* Load a cartridge into the (empty) slot.  (GEMU16: a .nes file; GEMU
 * also reads one out of a .zip or .7z.) */
static bool nes_cart_insert(NesState *s, const char *path) {
    if (!nes_cart_load(&s->cart, path)) return false;
    snprintf(s->cart_path_buf, sizeof(s->cart_path_buf), "%s", path);
    return true;
}

#ifdef GEMU_REALMODE
/* Real mode does no floating point (no sound, no tilt), but the NES's
 * headers still name float types, and Watcom then has each object ask for
 * _fltused, whose C library module brings printf's and scanf's float
 * conversions with it (strtod and the rest: about 7 KB of fixed code).
 * Answering it here leaves them out: a %f would print nothing, and nothing
 * here prints one. */
char nes_no_fltused;
#pragma aux nes_no_fltused "_fltused_"
#endif

/* ── CPU memory map ──────────────────────────────────────────────────────── */


static uint8_t nes_cpu_read_bus(uint16_t addr, void *ud);
#ifdef GEMU_REALMODE
static uint8_t nes_lite_read(NesState *s, uint16_t addr);
static void    nes_lite_write(NesState *s, uint16_t addr, uint8_t val);
static uint8_t nes_lite_ppu_read(NesState *s, uint16_t addr);
static void    nes_lite_ppu_write(NesState *s, uint16_t addr, uint8_t val);
#endif
static void    nes_cpu_write_bus(uint16_t addr, uint8_t val, void *ud);
static GemuSpace *nes_space_cpu(const NesState *s);
static inline uint8_t *nes_page(NesState *s, uint16_t addr, bool write);
static void nes_maps_sync(NesState *s);
static GemuSpace *nes_space_ppu(const NesState *s);
static void nes_lines_irq(NesState *s, bool apu, bool cart);
static void nes_lines_nmi(NesState *s);
static GemuMachine *nes_machine(const NesState *s);
#if APU2A03_SOUND
static void nes_sound_drain(NesState *s);
#endif
static void nes_exec_clock(NesState *s, uint32_t hz);

/* ── Cartridge connector (Debug > Cartridge Pins, nes_pins.h) ─────────────── */

void nes_update_irq(NesState *s) {
    bool apu = s->apu.fc_irq || s->apu.dmc.irq_flag;
    bool cart = s->cart_irq && !(nes_pins_sample(&s->pins) & NES_PIN_BIT(NP_IRQ));
    nes_lines_irq(s, apu, cart);     /* wired-OR into the CPU's /IRQ */
    if (apu) s->pins.tp_apu_irq = true;
    if (s->cart_irq) s->pins.tp_map_irq = true;   /* the test point is on the cartridge side */
}

/* The PPU's accesses through a faulty connector (its ext_read / ext_write).
 * The cartridge sees the address with its open address pins high, enables
 * CHR when that has A13 low and /RD (or /WR) is connected, and drives
 * CIRAM's /CE and A10: /CE from /A13 (a wire on nearly every board), A10
 * from its mirroring of the address it sees.  CIRAM's A0-A9 and data come
 * straight from the PPU.  Whatever no chip drives reads as the address low
 * byte the multiplexed AD bus still holds; CHR and CIRAM both answering
 * fight (0 wins). */

static bool ciram_select(uint64_t open, uint16_t addr) {
    return (addr & 0x2000u) &&
           !(open & (NES_PIN_BIT(NP_CIRAM_CE) | NES_PIN_BIT(NP_PPU_A13N)));
}

/* The nametable address CIRAM gets: page bits from the cartridge. */
static uint16_t ciram_addr(uint16_t addr, uint16_t cart_addr) {
    return (uint16_t)(0x2000u | (cart_addr & 0x0C00u) | (addr & 0x03FFu));
}

static uint8_t ciram_rd(NesState *s, uint64_t open, uint16_t addr, uint16_t cart_addr) {
    uint16_t a = ciram_addr(addr, cart_addr);
    if (s->ppu.nt_read) return s->ppu.nt_read(a, s->ppu.nt_ud);
    if (open & NES_PIN_BIT(NP_CIRAM_A10)) return s->ppu.vram[0x400u | (addr & 0x3FFu)];   /* floats high */
    return s->ppu.vram[rp2c02_ciram_index(&s->ppu, a)];
}

static uint8_t nes_ppu_cart_rd(uint16_t addr, void *ud) {
    NesState *s = ud;
    uint64_t open = nes_pins_sample(&s->pins);
    if (!open) {
        if (addr < 0x2000u) return s->ppu.chr_read ? s->ppu.chr_read(addr, s->ppu.chr_ud) : 0;
        if (s->ppu.nt_read) return s->ppu.nt_read(addr & 0x2FFFu, s->ppu.nt_ud);
        return s->ppu.vram[rp2c02_ciram_index(&s->ppu, addr & 0x2FFFu)];
    }
    uint8_t floating = (uint8_t)addr, v = floating;
    uint16_t ca = (uint16_t)(addr | nes_pins_ppu_addr_open(open));
    bool chr = !nes_pins_dead(open) && !(ca & 0x2000u) &&
               !(open & NES_PIN_BIT(NP_PPU_RD)) && s->ppu.chr_read;
    if (chr) {
        uint8_t d = s->ppu.chr_read(ca & 0x1FFFu, s->ppu.chr_ud);
        uint8_t dopen = nes_pins_ppu_data_open(open);
        v = (uint8_t)((d & ~dopen) | (floating & dopen));
    }
    if (ciram_select(open, addr)) {
        uint8_t c = ciram_rd(s, open, addr, ca);
        v = chr ? (uint8_t)(v & c) : c;
    }
    return v;
}

static void nes_ppu_cart_wr(uint16_t addr, uint8_t val, void *ud) {
    NesState *s = ud;
    uint64_t open = nes_pins_sample(&s->pins);
    uint16_t ca = (uint16_t)(addr | nes_pins_ppu_addr_open(open));
    if (!nes_pins_dead(open) && !(ca & 0x2000u) && !(open & NES_PIN_BIT(NP_PPU_WR)) && s->ppu.chr_write)
        s->ppu.chr_write(ca & 0x1FFFu, (uint8_t)(val | nes_pins_ppu_data_open(open)), s->ppu.chr_ud);
    if (ciram_select(open, addr)) {
        uint16_t a = ciram_addr(addr, ca);
        if (s->ppu.nt_write) s->ppu.nt_write(a, val, s->ppu.nt_ud);
        else if (open & NES_PIN_BIT(NP_CIRAM_A10)) s->ppu.vram[0x400u | (addr & 0x3FFu)] = val;
        else s->ppu.vram[rp2c02_ciram_index(&s->ppu, a)] = val;
    }
}

/* The scanline counter's clock (dot 260) is the cartridge's PPU A12: none
 * while that contact is open. */
static void nes_ppu_cart_scanline(void *ud) {
    NesState *s = ud;
    if (!(nes_pins_sample(&s->pins) & NES_PIN_BIT(NP_PPU_A12)))
        nes_cart_scanline(&s->cart);
}

/* The PPU's view of the cartridge: straight to the board's callbacks with a
 * good connection, through the contacts (above) with a faulty one. */
static void nes_ppu_cart_wire(NesState *s) {
    bool faulty = s->pins_bad && !s->cfg->is_arcade;
    s->ppu.ext_read  = faulty ? nes_ppu_cart_rd : NULL;
    s->ppu.ext_write = faulty ? nes_ppu_cart_wr : NULL;
    s->ppu.ext_ud    = s;
    bool scanline = nes_cart_wants_scanline(&s->cart);
    s->ppu.irq_scanline = !scanline ? NULL : faulty ? nes_ppu_cart_scanline : nes_cart_scanline;
    s->ppu.irq_ud = faulty ? (void *)s : (void *)&s->cart;
}

/* Bring the PPU hook, the sound loop and the clock in line with the pins. */
static void nes_pins_apply(NesState *s) {
    NesPins *p = &s->pins;
    if (s->pins_seen != p->version) {
        s->pins_seen = p->version;
        s->pins_bad = nes_pins_any(p);
        bool any = s->pins_bad && !s->cfg->is_arcade;
        nes_ppu_cart_wire(s);
#if APU2A03_SOUND
        uint64_t open = nes_pins_open_mask(p);
        s->apu.mute_chip = any && (open & NES_PIN_BIT(NP_SOUND_IN)) != 0;
        s->apu.mute_out = any && ((open & NES_PIN_BIT(NP_SOUND_OUT)) || nes_pins_dead(open));
#else
        (void)any;
#endif
        s->apu_deadline = s->ppu_deadline = 0;   /* eager or not may have changed */
        nes_update_irq(s);
    }
    if (s->clock_seen != p->clock_hz) {
        s->clock_seen = p->clock_hz;
        nes_exec_clock(s, p->clock_hz);
        /* The APU resamples from the CPU clock: a slower clock makes more
         * output samples per cycle, so pacing to the audio slows everything
         * (and lowers the pitch) as on a real underclocked console. */
#if APU2A03_SOUND
        s->apu.clock_pps = (double)p->clock_hz / (double)APU2A03_SAMPLE_RATE;
#endif
    }
}

/* CPU access to cartridge space ($4020-$FFFF) through faulty contacts. */
static uint8_t nes_cart_read_faulty(NesState *s, uint16_t addr) {
    uint64_t open = nes_pins_sample(&s->pins);
    if (!open) return nes_cpu_read_bus(addr, s);
    uint8_t bus = s->cpu_bus;
    if (nes_pins_dead(open)) return bus;
    /* /ROMSEL (A15 and M2, made in the console) selects $8000-$FFFF; the
     * cartridge decodes $4020-$7FFF from A13, A14 and its M2 input. */
    if (open & NES_PIN_BIT(addr >= 0x8000u ? NP_ROMSEL : NP_M2)) return bus;
    uint16_t a = (uint16_t)((addr & 0x8000u) | ((addr | nes_pins_cpu_addr_open(open)) & 0x7FFFu));
    uint8_t d = nes_cpu_read_bus(a, s);
    uint8_t dopen = nes_pins_cpu_data_open(open);
    return (uint8_t)((d & ~dopen) | (bus & dopen));
}

static void nes_cart_write_faulty(NesState *s, uint16_t addr, uint8_t val) {
    uint64_t open = nes_pins_sample(&s->pins);
    if (!open) { nes_cpu_write_bus(addr, val, s); return; }
    if (nes_pins_dead(open) || (open & NES_PIN_BIT(NP_CPU_RW))) return;
    if (open & NES_PIN_BIT(addr >= 0x8000u ? NP_ROMSEL : NP_M2)) return;
    uint16_t a = (uint16_t)((addr & 0x8000u) | ((addr | nes_pins_cpu_addr_open(open)) & 0x7FFFu));
    nes_cpu_write_bus(a, (uint8_t)(val | nes_pins_cpu_data_open(open)), s);
}

static bool nes_cart_faulty(const NesState *s, uint16_t addr) {
    return addr >= 0x4020u && nes_pins_any(&s->pins) && !s->cfg->is_arcade;
}

static void nes_sync_ppu_to_cpu(NesState *s, uint64_t cpu_cycle);

/* The DMC asking for a byte, or its channel disabled while it waited. */
static void nes_dmc_dma_check(NesState *s) {
    if (s->apu.dmc.dma_pending && !s->dmc_dma) {
        s->dmc_dma = s->dmc_dummy = s->dma_halt = true;
    }
    if (s->apu.dmc.dma_abort) {
        s->apu.dmc.dma_abort = false;
        if (s->dmc_dma) {
            if (s->dma_halt && !s->in_dma) s->dmc_dma = s->dmc_dummy = s->dma_halt = false;
            else s->dmc_abort = true;   /* already under way: dropped at the next cycle */
        }
    }
}

/* The APU, the cartridge's expansion audio and its mapper's cycle counters,
 * one tick per CPU cycle up to `cpu_cycle`.  The cartridge's chips count
 * M2, so with that contact open (or no power) they stop. */
/* Whether the cartridge side must tick with every CPU cycle: chips that
 * count M2 (VRC IRQs and audio, FME-7 and friends, the FDS), or connector
 * faults that can stop M2.  Otherwise the APU alone runs in batches. */
static inline bool nes_apu_eager(const NesState *s) {
    return nes_cart_ticks(&s->cart) || s->fds_enabled ||
           (nes_pins_any(&s->pins) && !s->cfg->is_arcade);
}

static void nes_sync_apu_to_cpu(NesState *s, uint64_t cpu_cycle) {
    if (s->apu_synced_cpu_cycle >= cpu_cycle || s->apu_syncing) return;
    s->apu_syncing = true;   /* the DMC fetches through nes_cpu_read */
    if (!nes_apu_eager(s)) {
        while (s->apu_synced_cpu_cycle < cpu_cycle) {
            uint64_t to = cpu_cycle - s->apu_synced_cpu_cycle > 256u ? s->apu_synced_cpu_cycle + 256u
                                                                     : cpu_cycle;
            s->apu.cycle = s->apu_synced_cpu_cycle;
            apu2a03_run(&s->apu, to);
            s->apu_synced_cpu_cycle = to;
#if APU2A03_SOUND
            /* a slow clock makes a frame's audio outgrow the buffer */
            if (s->apu.frame_n > 900) nes_sound_drain(s);
#endif
        }
        nes_dmc_dma_check(s);
        s->apu_deadline = s->apu_synced_cpu_cycle + apu2a03_until_event(&s->apu);
        s->apu_syncing = false;
        nes_update_irq(s);
        return;
    }
    bool cart_ticks = nes_cart_ticks(&s->cart);
    bool m2 = true;
    if (nes_pins_any(&s->pins) && !s->cfg->is_arcade) {
        uint64_t open = nes_pins_sample(&s->pins);
        m2 = !(open & NES_PIN_BIT(NP_M2)) && !nes_pins_dead(open);
    }
    while (s->apu_synced_cpu_cycle < cpu_cycle) {
        s->apu_synced_cpu_cycle++;
#if APU2A03_SOUND
        if (!m2)
            s->apu.ext_in = 0.0f;
        else if (cart_ticks)   /* the board's counters, and its audio */
            s->apu.ext_in = nes_cart_tick(&s->cart);
        else if (s->apu.audio_dev && s->fds_enabled)
            s->apu.ext_in = fds_audio_tick(&s->fds);
#else
        if (m2 && cart_ticks) nes_cart_tick(&s->cart);   /* the board's counters */
#endif
        s->apu.cycle = s->apu_synced_cpu_cycle - 1u;   /* tick numbers the cycle */
        apu2a03_tick(&s->apu);
        nes_dmc_dma_check(s);
    }
#if APU2A03_SOUND
    if (s->apu.frame_n > 900) nes_sound_drain(s);
#endif
    s->apu_deadline = 0;   /* every cycle, from here on */
    s->apu_syncing = false;
    nes_update_irq(s);
}

/* Whether the PPU must catch up at every bus access: when its fetches can
 * do what the CPU sees at once (a board that watches them - MMC2's latches,
 * MMC5's scanline detection - or maps the nametables itself), the Disk
 * System's timer runs with it, or the connector is faulty. */
static inline bool nes_ppu_eager(const NesState *s) {
    const NesMapper *m = s->cart.ops;
    return s->fds_enabled || s->ppu.ext_read || !s->core ||
           (m && (m->chr_read || m->nt_read));
}

/* Before each bus access the rest of the console catches up with the CPU,
 * so registers, IRQ and NMI are exact to the cycle: the APU side up to its
 * start, the PPU through this cycle.  Each only as far as it must: the APU
 * from its next event (apu_deadline), the PPU from the next thing it can
 * do on its own that the CPU would see (ppu_deadline: VBlank and NMI, the
 * frame's end, the board's scanline clock) - before that, only an access
 * that reaches it (nes_sync_ppu_for()) brings it up.  Between those the
 * results are the same, cycle for cycle. */
static void nes_sync_all(NesState *s) {
    uint64_t c = nes_cycles(s) - 1;
    if (c >= s->apu_deadline || nes_apu_eager(s)) nes_sync_apu_to_cpu(s, c);
    if (nes_cycles(s) >= s->ppu_deadline || nes_ppu_eager(s))
        nes_sync_ppu_to_cpu(s, nes_cycles(s));
}

static inline uint8_t *nes_page(NesState *s, uint16_t addr, bool write);

/* Before an access the PPU may see or be changed by: everything but work
 * RAM and plain memory (a board's PRG windows) - PPU registers, the 2A03's
 * own (the Zapper looks at the picture), board registers (banking and
 * mirroring the PPU reads through, counters that look at it). */
static inline void nes_sync_ppu_for(NesState *s, uint16_t addr, bool write) {
    if (s->ppu_synced_cpu_cycle >= nes_cycles(s) || addr < 0x2000u ||
        nes_page(s, addr, write))
        return;
    nes_sync_ppu_to_cpu(s, nes_cycles(s));
}

/* ── DMA ─────────────────────────────────────────────────────────────────────
 * A DMA halts the CPU (RDY) on its next read cycle - a write can't be
 * halted - and the halted CPU keeps repeating that read.  The DMC's fetch
 * needs a halt and a dummy cycle, then a get (even) cycle; OAM DMA reads on
 * get cycles and writes $2004 on put cycles, 256 times.  Running together,
 * any DMA cycle counts as the DMC's halt or dummy cycle.
 *
 * The 2A03 reads its own registers ($4015-$4017, mirrored every $20) only
 * while the 6502's address bus is in $4000-$401F: a DMA read there sees
 * open bus unless the CPU was halted on such an address, and then reads the
 * registers too, whatever the DMA's own address (bus conflicts). */

static uint8_t dma_bus_read(NesState *s, uint16_t a) {
    nes_sync_ppu_for(s, a, false);
    uint8_t v = nes_cart_faulty(s, a) ? nes_cart_read_faulty(s, a) : nes_cpu_read_bus(a, s);
    if (a != 0x4015) s->cpu_bus = v;
    return v;
}

static uint8_t dma_read(NesState *s, uint16_t a, bool regs, uint16_t *prev) {
    uint8_t v;
    if (!regs) {
        v = (a & 0xFFE0u) == 0x4000u ? s->cpu_bus : dma_bus_read(s, a);
        *prev = a;
        return v;
    }
    uint16_t reg = (uint16_t)(0x4000u | (a & 0x1Fu));
    if (reg == 0x4015) {
        v = dma_bus_read(s, 0x4015);
        if (a != reg) (void)dma_bus_read(s, a);
    } else if (reg == 0x4016 || reg == 0x4017) {
        /* the controller sees back-to-back reads as one */
        v = *prev == reg ? s->cpu_bus : dma_bus_read(s, reg);
        if (a != reg) {
            uint8_t ext = dma_bus_read(s, a);
            v = (uint8_t)((ext & 0xE0u) | (v & ext & 0x1Fu));
        }
    } else {
        v = dma_bus_read(s, a);
    }
    *prev = reg;
    return v;
}

static void dma_cycle(NesState *s) {
    nes_set_cycles(s, nes_cycles(s) + 1u);
    nes_sync_all(s);
}

/* An access an idle loop doesn't make (nes_idle_skip()) */
static inline void nes_loop_touch(NesState *s);

static void nes_run_dma(NesState *s, uint16_t cpu_addr) {
    nes_loop_touch(s);             /* cycles stolen: not an idle pass */
    s->in_dma = true;
    nes_set_cycles(s, nes_cycles(s) - 1u);   /* the DMA's cycles come before this read */
    bool regs = (cpu_addr & 0xFFE0u) == 0x4000u;
    bool skip_dummy = cpu_addr == 0x4016 || cpu_addr == 0x4017;
    uint16_t prev = cpu_addr;
    uint8_t oam_val = 0;
    unsigned oam_n = 0;

    /* halt: the CPU's read happens and is repeated later */
    dma_cycle(s);
    if (s->dmc_abort) s->dmc_dma = s->dmc_dummy = s->dmc_abort = false;
    else (void)dma_bus_read(s, cpu_addr);
    s->dma_halt = false;

    while (s->dmc_dma || s->oam_dma) {
        if (s->dmc_abort) s->dmc_dma = s->dmc_dummy = s->dmc_abort = s->dma_halt = false;
        bool get = ((nes_cycles(s) + 1u) & 1u) == 0;
        bool dmc_ready = s->dmc_dma && !s->dma_halt && !s->dmc_dummy;
        if (s->dma_halt) s->dma_halt = false;
        else if (s->dmc_dummy) s->dmc_dummy = false;
        dma_cycle(s);
        if (get && dmc_ready) {
            uint8_t v = dma_read(s, s->apu.dmc.cur_addr, regs, &prev);
            s->dmc_dma = false;
            apu2a03_dmc_fill(&s->apu, v);
            s->apu_deadline = 0;   /* its state moved on: look again */
        } else if (get && s->oam_dma && !(oam_n & 1u)) {
            oam_val = dma_read(s, (uint16_t)(s->oam_page << 8 | oam_n >> 1), regs, &prev);
            oam_n++;
        } else if (!get && s->oam_dma && (oam_n & 1u)) {
            nes_cpu_write_bus(0x2004, oam_val, s);
            s->cpu_bus = oam_val;
            if (++oam_n == 512) s->oam_dma = false;
        } else if (!skip_dummy) {
            (void)dma_bus_read(s, cpu_addr);   /* halted: the read repeats */
        }
    }
    nes_set_cycles(s, nes_cycles(s) + 1u);   /* back to the CPU's own read */
    s->cpu.rdy_halted = true;
    s->in_dma = false;
}

/* The common access, in line: nothing to catch up (every deadline ahead:
 * while the APU or PPU is eager its deadline stays 0), no DMA, a clean
 * connector, and plain memory already in nes_page()'s cache.  NULL = take
 * the full path. */
static inline uint8_t *nes_fast_page(NesState *s, uint16_t addr, bool write);
static void nes_fast_refresh(NesState *s);

uint8_t nes_cpu_read(uint16_t addr, void *ud) {
    NesState *s = ud;
    uint8_t *p = nes_fast_page(s, addr, false);
    if (p) {
        if (s->mon_watch) gemu_monitor_check_read(s->monitor, addr);
        return s->cpu_bus = p[addr & 0xFFu];
    }
    nes_loop_touch(s);
    nes_sync_all(s);
    if (s->dma_halt && !s->in_dma) {
        nes_run_dma(s, addr);
        nes_sync_all(s);
    }
    nes_sync_ppu_for(s, addr, false);
    uint8_t v = nes_cart_faulty(s, addr) ? nes_cart_read_faulty(s, addr) : nes_cpu_read_bus(addr, ud);
    if (addr != 0x4015) s->cpu_bus = v;   /* $4015 is read over the internal bus only */
    nes_fast_refresh(s);
    return v;
}

void nes_cpu_write(uint16_t addr, uint8_t val, void *ud) {
    NesState *s = ud;
    nes_loop_touch(s);
    uint8_t *p = nes_fast_page(s, addr, true);
    if (p) {
        s->cpu_bus = val;
        if (s->mon_watch) gemu_monitor_check_write(s->monitor, addr);
        p[addr & 0xFFu] = val;
        return;
    }
    nes_sync_all(s);
    nes_sync_ppu_for(s, addr, true);
    s->cpu_bus = val;
    if (nes_cart_faulty(s, addr)) nes_cart_write_faulty(s, addr, val);
    else nes_cpu_write_bus(addr, val, ud);
    nes_fast_refresh(s);
}

static void nes_screen_frame(NesState *s);
static void nes_ppu_pages(NesState *s);

/* NMI from the PPU: onto the CPU's line. */
static void nes_ppu_take_nmi(NesState *s) {
    nes_lines_nmi(s);
    s->pins.tp_nmi = true;
    s->ppu.nmi_pending = false;
}

/* CPU cycles from ppu_synced_cpu_cycle until the PPU has run t more dots. */
static uint32_t nes_cycles_for_dots(const NesState *s, uint32_t t) {
    if (s->dots_den == 1) return (t + s->dots_num - 1u) / s->dots_num;
    /* (GEMU16: counted from the start of the cycle's pattern, r cycles back) */
    uint32_t r = nes_dot_phase(s, s->ppu_synced_cpu_cycle);
    uint32_t target = (r * s->dots_num) / s->dots_den + t;
    return (target * s->dots_den + s->dots_num - 1u) / s->dots_num - r;
}

/* When the PPU must next catch up by itself (nes_sync_all()): the CPU cycle
 * of its next event; the next cycle if a register access left NMI pending
 * (as the tick-by-tick catch-up takes it after one tick). */
static void nes_ppu_deadline_update(NesState *s) {
    if (nes_ppu_eager(s))
        s->ppu_deadline = 0;   /* every access catches it up */
    else if (s->ppu.nmi_pending)
        s->ppu_deadline = s->ppu_synced_cpu_cycle + 1;
    else
        s->ppu_deadline = s->ppu_synced_cpu_cycle + nes_cycles_for_dots(s, rp2c02_ticks_to_event(&s->ppu));
}

static void nes_sync_ppu_to_cpu(NesState *s, uint64_t cpu_cycle) {
    uint64_t frame = s->ppu.frame;
    if (!nes_ppu_eager(s)) {
        /* in one run: nothing in it can be seen before its end (the
         * deadline keeps that within the cycle of the event) */
        if (s->ppu_synced_cpu_cycle < cpu_cycle) {
            uint32_t n = nes_dots_in(s, s->ppu_synced_cpu_cycle,
                                     (uint32_t)(cpu_cycle - s->ppu_synced_cpu_cycle));
            s->ppu_synced_cpu_cycle = cpu_cycle;
            nes_ppu_pages(s);
            if (s->ppu.nmi_pending) {
                /* raised by a register access: taken after the next tick,
                 * which may also clear it (pre-render dot 1) */
                rp2c02_tick(&s->ppu);
                n--;
                if (s->ppu.nmi_pending) nes_ppu_take_nmi(s);
            }
            rp2c02_run(&s->ppu, n);
            if (s->ppu.nmi_pending) nes_ppu_take_nmi(s);
        }
        nes_ppu_deadline_update(s);
        if (s->ppu.frame != frame) nes_screen_frame(s);
        return;
    }
    s->ppu_deadline = 0;
    while (s->ppu_synced_cpu_cycle < cpu_cycle) {
        uint64_t c = ++s->ppu_synced_cpu_cycle;
        if (s->fds_enabled)
            { s->cart_irq = fds_tick(&s->fds); nes_update_irq(s); }
        unsigned dots = (unsigned)nes_dots_in(s, c - 1u, 1);
        for (unsigned i = 0; i < dots; i++) {
            rp2c02_tick(&s->ppu);
            if (s->ppu.nmi_pending) {
                nes_lines_nmi(s);
                s->pins.tp_nmi = true;
                s->ppu.nmi_pending = false;
            }
        }
    }
    if (s->ppu.frame != frame) nes_screen_frame(s);
}


/* ── The CPU's bus (stage N2) ────────────────────────────────────────────────
 *
 * A 16-bit core space, "program" (nes_core_build()):
 *   $0000-$1FFF  work RAM, 2 KB mirrored
 *   $2000-$3FFF  the PPU's registers, mirrored every 8 bytes
 *   $4000-$401F  the 2A03's own: APU, OAM DMA, the controller ports
 *   $4020-$FFFF  the cartridge slot; above it, at higher priority:
 *                  the VS. System's coin counter ($4020-$5FFF)
 *                  the Disk System's registers ($4020-$408F) and its
 *                  RAM and BIOS ($6000-$FFFF)
 *                  the Game Genie ($8000-$FFFF, while codes are on)
 * Each handler gets its offset from its mapping's base. */

/* Plain memory (work RAM, a board's PRG ROM windows, the Disk System's
 * RAM...) is read and written straight from host memory: each 256-byte page
 * the space serves from one RAM mapping is cached (nes_page()), until the
 * space's map changes.  Everything else is a space access. */
static uint8_t nes_cpu_read_bus(uint16_t addr, void *ud) {
    NesState *s = ud;
    gemu_monitor_check_read(s->monitor, addr);
    uint8_t *p = nes_page(s, addr, false);
#ifdef GEMU_REALMODE
    return p ? p[addr & 0xFFu] : nes_lite_read(s, addr);
#else
    return p ? p[addr & 0xFFu] : gemu_space_read8(nes_space_cpu(s), addr);
#endif
}

static void nes_cpu_write_bus(uint16_t addr, uint8_t val, void *ud) {
    NesState *s = ud;
    gemu_monitor_check_write(s->monitor, addr);
    uint8_t *p = nes_page(s, addr, true);
    if (p) p[addr & 0xFFu] = val;
#ifdef GEMU_REALMODE
    else nes_lite_write(s, addr, val);
#else
    else gemu_space_write8(nes_space_cpu(s), addr, val);
#endif
}

/* $2000-$2007 */
static uint8_t bus_ppu_r(void *ud, uint32_t off) {
    NesState *s = ud;
    nes_sync_ppu_to_cpu(s, nes_cycles(s));
    uint8_t v = rp2c02_read(&s->ppu, (uint8_t)(off & 7));
    nes_ppu_deadline_update(s);
    return v;
}

static void bus_ppu_w(void *ud, uint32_t off, uint8_t val) {
    NesState *s = ud;
    if (s->cfg->is_arcade) {
        uint8_t r = (uint8_t)(off & 7);
        if (r == 0 || r == 1 || r == 5 || r == 6)
            VS_DEBUG(s, "write 200%u <- %02X pc=%04X frame=%llu sl=%ld dot=%ld\n",
                     r, val, s->cpu.PC,
                     (unsigned long long)s->ppu.frame,
                     (long)s->ppu.scanline, (long)s->ppu.dot);
    }
    nes_sync_ppu_to_cpu(s, nes_cycles(s));
    rp2c02_write(&s->ppu, (uint8_t)(off & 7), val);
    nes_ppu_deadline_update(s);
}

/* A Zapper's lines: D4 the trigger (1 = half-pulled), D3 light sense (0 =
 * the photodiode sees a bright pixel near the beam). */
static uint8_t nes_zapper_bits(const NesState *s) {
    uint8_t trigger = (s->zapper_trigger_ttl > 0) ? 0x10u : 0u;
    uint8_t light   = 0x08u; /* default: not detected */
    int sl = s->ppu.scanline;
    if (sl >= 0 && sl < 240 &&
        s->zapper_x >= 0 && s->zapper_x < 256 &&
        s->zapper_y >= 0 && s->zapper_y < 240 &&
        abs(sl - s->zapper_y) <= 8) {
        /* (GEMU16: no ARGB frame; in real mode, the line if the band has it) */
        uint32_t argb = rp2c02_rgb(&s->ppu)[RP2C02_ROW(&s->ppu, s->zapper_y)[s->zapper_x] & 0x3Fu];
        uint8_t r = (uint8_t)(argb >> 16);
        uint8_t g = (uint8_t)(argb >>  8);
        uint8_t b = (uint8_t)(argb);
        uint8_t luma = (uint8_t)((r * 77u + g * 150u + b * 29u) >> 8);
        if (luma >= 85) light = 0; /* bright pixel → light detected */
    }
    return trigger | light;
}

/* $4000-$401F */
static uint8_t bus_io_r(void *ud, uint32_t off) {
    NesState *s = ud;
    uint16_t addr = (uint16_t)(0x4000u + off);
    if (addr == 0x4015) {
        nes_sync_apu_to_cpu(s, nes_cycles(s) - 1);
        s->apu_deadline = 0;
        /* bit 5 isn't driven: it reads the CPU's internal bus (and, unlike
         * every other read, this one doesn't reach the external bus) */
        uint8_t v = (uint8_t)((apu2a03_read(&s->apu, 0x4015) & ~0x20u) | (s->cpu_bus & 0x20u));
        nes_update_irq(s);
        return v;
    }
    if (s->cfg->is_arcade && (addr == 0x4016 || addr == 0x4017))
        return nes_vs_input_read(s, addr);

    /* The controller ports drive D0-D4 (whatever is plugged in uses D0, the
     * Famicom's microphone D2, the Zapper D3-D4); D5-D7 are open bus. */
    uint8_t ctrl_open = s->cpu_bus & 0xE0u;
    if (addr == 0x4016) {
        if (s->cfg->ports[0] == NES_DEVICE_ZAPPER)   /* a Zapper works in either port */
            return ctrl_open | nes_zapper_bits(s);
        if (s->cfg->ports[0] == NES_DEVICE_SNES_CONTROLLER)
            return ctrl_open | (uint8_t)snes_pad_read(&s->snes_pad[0]);
        if (s->cfg->ports[0] != NES_DEVICE_CONTROLLER) return ctrl_open;
        if (s->ctrl_strobe) return ctrl_open | ((s->ctrl_state[0] & NES_BTN_A) ? 1u : 0u);
        uint8_t bit = s->ctrl_shift[0] & 1;
        s->ctrl_shift[0] = (s->ctrl_shift[0] >> 1) | 0x80u;
        /* D2: Famicom hardwired controller 2 microphone */
        uint8_t mic = (s->cfg->ports[1] == NES_DEVICE_FC2_MIC && s->mic_noise) ? 0x04u : 0u;
        return ctrl_open | bit | mic;
    }
    if (addr == 0x4017) {
        /* the Family BASIC keyboard drives D1-D4: the selected row and
         * column's four keys, 0 = pressed (row 9: none); disabled, 0 (how
         * software tells there's no keyboard) */
        uint8_t kb = 0;
        if (s->cfg->famicom_keyboard && s->kb_enabled)
            kb = s->kb_row < 9 ? (uint8_t)(~s->kb_keys[s->kb_row][s->kb_col] & 0x1Eu) : 0x1Eu;
        ctrl_open |= kb;
        if (s->cfg->ports[1] == NES_DEVICE_ZAPPER)
            return ctrl_open | nes_zapper_bits(s);
        if (s->cfg->ports[1] == NES_DEVICE_SNES_CONTROLLER)
            return ctrl_open | (uint8_t)snes_pad_read(&s->snes_pad[1]);
        if (s->cfg->ports[1] != NES_DEVICE_CONTROLLER &&
            s->cfg->ports[1] != NES_DEVICE_FC2_MIC &&
            !nes_device_is_rob(s->cfg->ports[1]) && !s->port2_controller) return ctrl_open;
        if (s->ctrl_strobe) return ctrl_open | ((s->ctrl_state[1] & NES_BTN_A) ? 1u : 0u);
        uint8_t bit = s->ctrl_shift[1] & 1;
        s->ctrl_shift[1] = (s->ctrl_shift[1] >> 1) | 0x80u;
        return ctrl_open | bit;
    }
    return s->cpu_bus;            /* the APU's write-only registers, $4018-$401F */
}

static void bus_io_w(void *ud, uint32_t off, uint8_t val) {
    NesState *s = ud;
    uint16_t addr = (uint16_t)(0x4000u + off);
    if (addr == 0x4014) {
        VS_DEBUG(s, "write 4014 <- %02X pc=%04X dma\n", val, s->cpu.PC);
        /* OAM DMA: starts on the CPU's next read (nes_run_dma) */
        s->oam_page = val;
        s->oam_dma = s->dma_halt = true;
        return;
    }

    if (addr == 0x4016) {
        bool new_strobe = (val & 1) != 0;
        if (s->cfg->is_arcade &&
            (new_strobe != s->ctrl_strobe ||
             ((val & 0x04u) ? 0x2000u : 0u) != s->cart.chr_off[0]))
            VS_DEBUG(s, "write 4016 <- %02X pc=%04X strobe %d->%d chr=%05X\n",
                     val, s->cpu.PC, s->ctrl_strobe ? 1 : 0,
                     new_strobe ? 1 : 0, (val & 0x04u) ? 0x2000u : 0u);
        if (s->cfg->is_arcade) {
            nes_vs_strobe(s, new_strobe);
        } else if (s->ctrl_strobe && !new_strobe) {
            s->ctrl_shift[0] = s->ctrl_state[0];
            s->ctrl_shift[1] = s->ctrl_state[1];
        }
        s->ctrl_strobe = new_strobe;
        /* a Super NES pad's latch is OUT0 too */
        for (int i = 0; i < 2; i++) {
            snes_pad_set_buttons(&s->snes_pad[i],
                                 (uint16_t)(s->ctrl_state[i] | (s->ctrl_ext[i] << 8)));
            snes_pad_latch(&s->snes_pad[i], new_strobe);
        }
        if (s->cfg->famicom_keyboard) {
            /* the Family BASIC keyboard: D0 back to row 0; D1 the column,
             * the next row when it falls; D2 enables it */
            bool col = (val & 0x02u) != 0, was = s->kb_col;
            s->kb_col = col;
            s->kb_enabled = (val & 0x04u) != 0;
            if (s->kb_enabled) {
                if (was && !col) s->kb_row = (uint8_t)((s->kb_row + 1u) % 10u);
                if (val & 0x01u) s->kb_row = 0;
            }
        }
        nes_cart_out(&s->cart, val);   /* OUT0-2: the VS. System's CHR bank */
        nes_maps_sync(s);
        return;
    }

    /* APU registers */
    if (addr <= 0x4013 || addr == 0x4015 || addr == 0x4017) {
        nes_sync_apu_to_cpu(s, nes_cycles(s) - 1);
        apu2a03_write(&s->apu, addr, val);
        nes_dmc_dma_check(s);
        s->apu_deadline = 0;   /* the write may bring the next event closer */
        /* $4010/$4017 can clear APU IRQ flags */
        nes_update_irq(s);
    }
}

/* $4020-$FFFF: the cartridge slot */
static uint8_t cart_read(NesState *s, uint16_t addr) {
    if (addr < 0x8000) return nes_cart_read(&s->cart, addr, s->cpu_bus);
    if (!s->cart.prg) return s->cpu_bus;
    return nes_cart_prg(&s->cart, addr);
}
static uint8_t bus_cart_r(void *ud, uint32_t off) {
    return cart_read(ud, (uint16_t)(0x4020u + off));
}
static void bus_cart_w(void *ud, uint32_t off, uint8_t val) {
    NesState *s = ud;
    nes_cart_write(&s->cart, (uint16_t)(0x4020u + off), val);
    nes_maps_sync(s);                   /* a bank switch moves the windows */
}
#ifndef GEMU_REALMODE
static bool bus_cart_peek(void *ud, uint32_t off, uint8_t *v) {
    NesState *s = ud;
    uint16_t addr = (uint16_t)(0x4020u + off);
    if (addr < 0x6000 || !s->cart.prg) return false;   /* board registers */
    if (addr < 0x8000) return nes_cart_peek(&s->cart, addr, v);
    *v = nes_cart_prg(&s->cart, addr);
    return true;
}
#endif

/* $8000-$FFFF over the slot, while Game Genie codes are on (nes_gg_changed()) */
static uint8_t bus_gg_r(void *ud, uint32_t off) {
    NesState *s = ud;
    uint16_t addr = (uint16_t)(0x8000u + off);
    uint8_t rom = cart_read(s, addr);
    for (int i = 0; i < s->gg_count; i++) {
        if (s->gg_patches[i].addr == addr &&
            (!s->gg_patches[i].has_cmp || rom == s->gg_patches[i].cmp))
            return s->gg_patches[i].val;
    }
    return rom;
}
static void bus_gg_w(void *ud, uint32_t off, uint8_t val) {
    NesState *s = ud;
    nes_cart_write(&s->cart, (uint16_t)(0x8000u + off), val);
    nes_maps_sync(s);
}

/* $4020-$408F with the Disk System: its registers (writes to $408B up reach
 * the slot) */
static uint8_t bus_fds_reg_r(void *ud, uint32_t off) {
    NesState *s = ud;
    uint8_t v = fds_reg_read(&s->fds, (uint16_t)(0x4020u + off));
    s->cart_irq = fds_tick(&s->fds);  /* recalculate IRQ after flag clear */
    nes_update_irq(s);
    return v;
}
static void bus_fds_reg_w(void *ud, uint32_t off, uint8_t val) {
    NesState *s = ud;
    uint16_t addr = (uint16_t)(0x4020u + off);
    if (addr > 0x408Au) { nes_cart_write(&s->cart, addr, val); nes_maps_sync(s); return; }
    fds_reg_write(&s->fds, addr, val);
    /* $4025 bit 3 controls mirroring (0=vertical, 1=horizontal) */
    if (addr == 0x4025) {
        s->ppu.mirror = (val & 0x08) ? RP2C02_MIRROR_HORIZONTAL : RP2C02_MIRROR_VERTICAL;
        nes_maps_sync(s);
    }
    s->cart_irq = fds_tick(&s->fds);
    nes_update_irq(s);
}

/* $6000-$FFFF with the Disk System: its RAM, then the BIOS */
static uint8_t bus_fds_mem_r(void *ud, uint32_t off) {
    NesState *s = ud;
    uint16_t addr = (uint16_t)(0x6000u + off);
    if (addr >= 0xE000) return s->fds.bios[addr - 0xE000u];
    return s->fds.ram[addr - 0x6000u];
}
static void bus_fds_mem_w(void *ud, uint32_t off, uint8_t val) {
    NesState *s = ud;
    uint16_t addr = (uint16_t)(0x6000u + off);
    if (addr < 0xE000) s->fds.ram[addr - 0x6000u] = val;
}
#ifndef GEMU_REALMODE
static bool bus_fds_mem_peek(void *ud, uint32_t off, uint8_t *v) {
    *v = bus_fds_mem_r(ud, off);
    return true;
}
#endif

#ifndef GEMU_REALMODE
static const GemuHandlers nes_bus_ppu = { .r8 = bus_ppu_r, .w8 = bus_ppu_w };
static const GemuHandlers nes_bus_io = { .r8 = bus_io_r, .w8 = bus_io_w };
static const GemuHandlers nes_bus_cart = { .r8 = bus_cart_r, .w8 = bus_cart_w,
                                           .peek8 = bus_cart_peek };
static const GemuHandlers nes_bus_gg = { .r8 = bus_gg_r, .w8 = bus_gg_w };
static const GemuHandlers nes_bus_fds_reg = { .r8 = bus_fds_reg_r, .w8 = bus_fds_reg_w };
static const GemuHandlers nes_bus_fds_mem = { .r8 = bus_fds_mem_r, .w8 = bus_fds_mem_w,
                                              .peek8 = bus_fds_mem_peek };
#endif

/* ── The PPU's bus (stage N2) ────────────────────────────────────────────────
 * A 14-bit core space, "ppu": the pattern tables ($0000-$1FFF) through the
 * board's CHR windows, the nametables ($2000-$3EFF; $3000 up is $2000 up
 * again) through the console's 2 KB CIRAM as the board's mirroring arranges
 * it, or through the board itself when it maps its own (MMC5, four-screen;
 * GTROM's RAM behind $3000-$3EFF too).  The
 * palette is inside the PPU.  The PPU reaches it through its chr and nt
 * hooks (nes_ppu_space_*). */

static uint8_t ppu_chr_r(void *ud, uint32_t off) {
    return nes_cart_chr_read((uint16_t)off, &((NesState *)ud)->cart);
}
static void ppu_chr_w(void *ud, uint32_t off, uint8_t val) {
    nes_cart_chr_write((uint16_t)off, val, &((NesState *)ud)->cart);
}
#ifndef GEMU_REALMODE
static bool ppu_chr_peek(void *ud, uint32_t off, uint8_t *v) {
    *v = ppu_chr_r(ud, off);
    return true;
}
#endif
static uint8_t ppu_nt_r(void *ud, uint32_t off) {
    NesState *s = ud;
    uint16_t a = (uint16_t)(0x2000u + off);
    if (nes_cart_wants_nt(&s->cart)) return nes_cart_nt_read(a, &s->cart);
    return s->ppu.vram[rp2c02_ciram_index(&s->ppu, a)];
}
static void ppu_nt_w(void *ud, uint32_t off, uint8_t val) {
    NesState *s = ud;
    uint16_t a = (uint16_t)(0x2000u + off);
    if (nes_cart_wants_nt(&s->cart)) nes_cart_nt_write(a, val, &s->cart);
    else s->ppu.vram[rp2c02_ciram_index(&s->ppu, a)] = val;
}
#ifndef GEMU_REALMODE
static bool ppu_nt_peek(void *ud, uint32_t off, uint8_t *v) {
    NesState *s = ud;
    if (nes_cart_wants_nt(&s->cart)) return false;   /* MMC5's ExRAM modes have effects */
    *v = ppu_nt_r(ud, off);
    return true;
}
#endif
#ifndef GEMU_REALMODE
static const GemuHandlers nes_ppu_chr = { .r8 = ppu_chr_r, .w8 = ppu_chr_w,
                                          .peek8 = ppu_chr_peek };
static const GemuHandlers nes_ppu_nt = { .r8 = ppu_nt_r, .w8 = ppu_nt_w, .peek8 = ppu_nt_peek };
#endif

#ifdef GEMU_REALMODE
/* (GEMU16 real mode: no spaces - their pages and mappings cost some 56 KB
 * of the 200 or so Windows has, and space.c's code another 15 - but the
 * same map, decoded here: what the CPU and PPU don't find in nes_page()'s
 * and nes_ppu_page()'s plain memory, in the priority order above) */
static uint8_t nes_lite_read(NesState *s, uint16_t addr) {
    if (addr < 0x2000) return s->ram[addr & 0x07FFu];
    if (addr < 0x4000) return bus_ppu_r(s, addr & 7u);
    if (addr < 0x4020) return bus_io_r(s, addr - 0x4000u);
    if (addr >= 0x8000 && s->gg_count > 0) return bus_gg_r(s, addr - 0x8000u);
    if (s->fds_enabled) {
        if (addr < 0x4090) return bus_fds_reg_r(s, addr - 0x4020u);
        if (addr >= 0x6000) return bus_fds_mem_r(s, addr - 0x6000u);
    }
    if (s->cfg->is_arcade && addr < 0x6000) return nes_vs_bus_handlers()->r8(s, addr - 0x4020u);
    return bus_cart_r(s, addr - 0x4020u);
}
static void nes_lite_write(NesState *s, uint16_t addr, uint8_t val) {
    if (addr < 0x2000) s->ram[addr & 0x07FFu] = val;
    else if (addr < 0x4000) bus_ppu_w(s, addr & 7u, val);
    else if (addr < 0x4020) bus_io_w(s, addr - 0x4000u, val);
    else if (addr >= 0x8000 && s->gg_count > 0) bus_gg_w(s, addr - 0x8000u, val);
    else if (s->fds_enabled && addr < 0x4090) bus_fds_reg_w(s, addr - 0x4020u, val);
    else if (s->fds_enabled && addr >= 0x6000) bus_fds_mem_w(s, addr - 0x6000u, val);
    else if (s->cfg->is_arcade && addr < 0x6000) nes_vs_bus_handlers()->w8(s, addr - 0x4020u, val);
    else bus_cart_w(s, addr - 0x4020u, val);
}
static uint8_t nes_lite_ppu_read(NesState *s, uint16_t addr) {
    addr &= 0x3FFFu;
    if (addr < 0x2000) return ppu_chr_r(s, addr);
    if (addr < 0x3F00) return ppu_nt_r(s, addr - 0x2000u);
    return 0xFF;
}
static void nes_lite_ppu_write(NesState *s, uint16_t addr, uint8_t val) {
    addr &= 0x3FFFu;
    if (addr < 0x2000) ppu_chr_w(s, addr, val);
    else if (addr < 0x3F00) ppu_nt_w(s, addr - 0x2000u, val);
}
#endif

/* The PPU's hooks: its bus is the space. */
static inline uint8_t *nes_ppu_page(NesState *s, uint16_t addr, bool write);
static uint8_t nes_ppu_space_r(uint16_t addr, void *ud) {
    uint8_t *p = nes_ppu_page(ud, addr, false);
#ifdef GEMU_REALMODE
    return p ? p[addr & 0xFFu] : nes_lite_ppu_read(ud, addr);
#else
    return p ? p[addr & 0xFFu] : gemu_space_read8(nes_space_ppu(ud), addr);
#endif
}
static void nes_ppu_space_w(uint16_t addr, uint8_t val, void *ud) {
    uint8_t *p = nes_ppu_page(ud, addr, true);
    if (p) p[addr & 0xFFu] = val;
#ifdef GEMU_REALMODE
    else nes_lite_ppu_write(ud, addr, val);
#else
    else gemu_space_write8(nes_space_ppu(ud), addr, val);
#endif
}

/* ── Cartridge media device ──────────────────────────────────────────────── */

/* PPU hooks for the cartridge's mapper: scanline IRQ counters and
 * nametable mapping.  Called again when the cartridge changes. */
static void nes_install_mapper_hooks(NesState *s) {
    NesCart *c = &s->cart;
    /* the scanline clock may have come or gone, and with the board the
     * need to catch up at every access (nes_fast_page()) */
    s->apu_deadline = s->ppu_deadline = 0;
    nes_ppu_cart_wire(s);
    if (s->core) {
        /* the PPU's bus is the "ppu" space (its handlers ask the board) */
        s->ppu.chr_read  = nes_ppu_space_r;
        s->ppu.chr_write = nes_ppu_space_w;
        s->ppu.nt_read   = nes_ppu_space_r;
        s->ppu.nt_write  = nes_ppu_space_w;
        s->ppu.chr_ud = s->ppu.nt_ud = s;
    } else {
        s->ppu.nt_read  = nes_cart_wants_nt(c) ? nes_cart_nt_read : NULL;
        s->ppu.nt_write = nes_cart_wants_nt(c) ? nes_cart_nt_write : NULL;
        s->ppu.nt_ud = c;
    }
}


/* (GEMU16 real mode: what runs only now and then - setting the console up
 * and down, resets, snapshots, the monitor - is a code segment of its own,
 * machine_nes_COLD, so that while the console runs Windows needn't keep it
 * in memory with the rest) */
#ifdef GEMU_CODESEG
#pragma code_seg("machine_nes_COLD", "CODE")   /* (GEMU16 real mode: see below) */
#endif

/* ── Machine lifecycle ───────────────────────────────────────────────────── */

/* The board option nwc_dips, for mapper 105's timer (NesCart's dip) */
static uint8_t g_nwc_dips = 4;

void nes_reset(NesState *s) {
    rp2c02_reset(&s->ppu);
    if (s->fds_enabled) {
        /* FDS: horizontal mirroring until $4025 says otherwise */
        s->ppu.mirror = RP2C02_MIRROR_HORIZONTAL;
        s->ppu_synced_cpu_cycle = s->apu_synced_cpu_cycle = nes_cycles(s);
        s->apu_deadline = s->ppu_deadline = 0;
        mos6502_reset(&s->cpu);
        apu2a03_reset(&s->apu);
        nes_maps_sync(s);
        return;
    }
    s->ppu.mirror = s->cart.info.mirror;
    s->ppu_synced_cpu_cycle = s->apu_synced_cpu_cycle = nes_cycles(s);
    s->apu_deadline = s->ppu_deadline = 0;

    /* The board's banks before mos6502_reset reads the reset vector */
    s->cart.dip = g_nwc_dips;
    nes_cart_reset(&s->cart);
    nes_maps_sync(s);
    s->cart_irq = s->cart.irq;
    nes_update_irq(s);

    mos6502_reset(&s->cpu);
    if (s->cart.boot_pc) {
        /* A Magic Card trainer: called as by JSR from the reset vector, so
         * its RTS goes on into the game */
        uint16_t ret = (uint16_t)(s->cpu.PC - 1u);
        s->ram[0x100u + s->cpu.SP] = (uint8_t)(ret >> 8);
        s->ram[0x100u + (uint8_t)(s->cpu.SP - 1u)] = (uint8_t)ret;
        s->cpu.SP = (uint8_t)(s->cpu.SP - 2u);
        s->cpu.PC = s->cart.boot_pc;
    }
    VS_DEBUG(s, "reset pc=%04X nmi=%04X reset=%04X irq=%04X prgfffc=%02X%02X dip=%02X\n",
             s->cpu.PC,
             (uint16_t)(s->cart.prg[0x7FFAu] | ((uint16_t)s->cart.prg[0x7FFBu] << 8)),
             (uint16_t)(s->cart.prg[0x7FFCu] | ((uint16_t)s->cart.prg[0x7FFDu] << 8)),
             (uint16_t)(s->cart.prg[0x7FFEu] | ((uint16_t)s->cart.prg[0x7FFFu] << 8)),
             s->cart.prg[0x7FFDu], s->cart.prg[0x7FFCu], s->vs_dip);
    apu2a03_reset(&s->apu);
}

/* ── Snapshots (monitor "savevm"/"loadvm") ──────────────────────────────────
 *
 * Dumps the whole NesState verbatim (CPU/PPU/APU/mapper registers, work RAM,
 * OAM, etc. are all plain embedded arrays/scalars) plus the CHR banks when
 * they're RAM rather than ROM. Pointer/handle fields (the monitor, the
 * PRG/CHR ROM buffers, callback wiring set up once in nes_core_create(), the live
 * SDL audio device, ...) are never meaningful to persist - they're captured
 * before the struct is overwritten and spliced back in afterward, the same
 * pattern machine_i2000.c uses for its savevm/loadvm. */

/* Save states (stage N6) are the core machine's state: every part saves
 * itself (nes_core_build()), with the core's timers, the CPU's place in time
 * and the lines.  They are built in memory; the front end's savevm/loadvm
 * and its slots write and read them as files, and netplay keeps its
 * power-on state there.
 *
 * States from before N6 ("NEMSEVM1", the raw console struct) are refused,
 * as question 9 settled for the i2000's: no converter. */
#define NES_OLD_SNAPSHOT_MAGIC 0x314D5645534d454eULL /* "NEMSEVM1" */

/* (GEMU16: to and from files - a state in memory is at most 64 KB here.
 * The front end's messages are GEMU's: a file it can't open, no more.) */
bool nes_snapshot_save_file(NesState *s, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fclose(f);
    if (!s->core || !gemu_machine_save_file(nes_machine(s), path)) {
        gemu_err("nes: savevm: %s\n",
                 s->core ? gemu_machine_error(nes_machine(s)) : "no core machine");
        return false;
    }
    return true;
}

bool nes_snapshot_load_file(NesState *s, const char *path) {
    uint8_t head[12];
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t len = fread(head, 1, sizeof head, f);
    fclose(f);
    uint64_t magic = 0;
    if (len >= sizeof magic) memcpy(&magic, head, sizeof magic);
    if (magic == NES_OLD_SNAPSHOT_MAGIC) {
        uint32_t version = 0;
        if (len >= sizeof magic + sizeof version) memcpy(&version, head + sizeof magic, sizeof version);
        gemu_err("nes: loadvm: this is a save state in the old format (version %lu), "
                 "which this GEMU no longer reads; save a new one\n", (unsigned long)version);
        return false;
    }
    if (!s->core || !gemu_machine_load_file(nes_machine(s), path)) {
        gemu_err("nes: loadvm: %s\n",
                 s->core ? gemu_machine_error(nes_machine(s)) : "no core machine");
        return false;
    }
    /* the board's post_load did the windows, the Game Genie layer and the
     * APU's cache; the rest belongs to this run */
    s->pins_seen = s->pins.version - 1u;   /* the pin window's settings: reapply */
    s->clock_seen = 0;
    nes_pins_apply(s);
    return true;
}

/* ── Monitor commands and memory view ────────────────────────────────────── */

/* Side-effect-free CPU-space read for x/peek/memsave.  PPU, APU and
 * controller registers ($2000-$401F) and FDS I/O return false because
 * reading them on the bus clears flags or clocks shift registers. */
static bool nes_mon_read(void *ud, uint64_t addr64, uint8_t *val) {
    const NesState *s = ud;
    if (addr64 > 0xFFFFu) return false;
    uint16_t addr = (uint16_t)addr64;

    if (addr < 0x2000) { *val = s->ram[addr & 0x07FF]; return true; }
    if (addr < 0x4020) return false;

    if (s->fds_enabled) {
        if (addr < 0x6000) return false;
        *val = addr >= 0xE000 ? s->fds.bios[addr - 0xE000u]
                              : s->fds.ram[addr - 0x6000u];
        return true;
    }

    if (addr < 0x6000 && s->cfg->is_arcade) { *val = s->vs_coin_counter; return true; }
    uint8_t rom;
    if (!nes_cart_peek(&s->cart, addr, &rom)) return false;
    if (addr < 0x8000) { *val = rom; return true; }
    for (int i = 0; i < s->gg_count; i++) {
        if (s->gg_patches[i].addr == addr &&
            (!s->gg_patches[i].has_cmp || rom == s->gg_patches[i].cmp)) {
            rom = s->gg_patches[i].val;
            break;
        }
    }
    *val = rom;
    return true;
}

/* Writes reach internal RAM, mapped PRG-RAM and FDS RAM only. */
static bool nes_mon_write(void *ud, uint64_t addr64, uint8_t val) {
    NesState *s = ud;
    if (addr64 > 0xFFFFu) return false;
    uint16_t addr = (uint16_t)addr64;

    if (addr < 0x2000) { s->ram[addr & 0x07FF] = val; return true; }
    if (addr < 0x6000) return false;
    if (s->fds_enabled) {
        if (addr >= 0xE000) return false;
        s->fds.ram[addr - 0x6000u] = val;
        return true;
    }
    if (addr < 0x8000 && nes_cart_prg_ram_mapped(&s->cart)) {
        *nes_cart_prg_ram_at(&s->cart, addr) = val;
        return true;
    }
    return false;
}

static void nes_cpu_state(void *ud, char *buf, size_t buf_len) {
    const NesState *s = ud;
    mos6502_format_state(&s->cpu, buf, buf_len);
}


#ifndef GEMU_LITE   /* (GEMU Lite: no monitor commands but the menus' - core/src/lite.c) */
static GemuMonCmd nes_cmd_mapperdump(GemuMonitor *mon, const char *args, void *ud) {
    NesState *s = ud;
    (void)args;
    char buf[1024];
    nes_cart_dump(&s->cart, buf, sizeof(buf));
    gemu_monitor_printf(mon, "%s", buf);
    return GEMU_MON_NONE;
}

/* sendkey <button>[-<button>...] [frames]: hold the buttons (e.g. "right-b-a")
 * on controller 1 for the given number of frames (default 5).  A Super NES
 * pad's buttons go by their own names (its b and y are an NES pad's a and b). */
static GemuMonCmd nes_cmd_sendkey(GemuMonitor *mon, const char *args, void *ud) {
    NesState *s = ud;
    typedef struct { const char *name; uint16_t bit; } Button;
    static const Button nes_buttons[] = {
        { "a", NES_BTN_A }, { "b", NES_BTN_B }, { "select", NES_BTN_SELECT },
        { "start", NES_BTN_START }, { "up", NES_BTN_UP }, { "down", NES_BTN_DOWN },
        { "left", NES_BTN_LEFT }, { "right", NES_BTN_RIGHT }, { NULL, 0 },
    };
    static const Button snes_buttons[] = {
        { "b", SNES_PAD_B }, { "y", SNES_PAD_Y }, { "select", SNES_PAD_SELECT },
        { "start", SNES_PAD_START }, { "up", SNES_PAD_UP }, { "down", SNES_PAD_DOWN },
        { "left", SNES_PAD_LEFT }, { "right", SNES_PAD_RIGHT }, { "a", SNES_PAD_A },
        { "x", SNES_PAD_X }, { "l", SNES_PAD_L }, { "r", SNES_PAD_R }, { NULL, 0 },
    };
    bool snes = s->cfg->ports[0] == NES_DEVICE_SNES_CONTROLLER && !s->cfg->is_arcade;
    const Button *buttons = snes ? snes_buttons : nes_buttons;
    uint16_t mask = 0;
    const char *p = args;
    while (*p && *p != ' ' && *p != '\t') {
        size_t len = strcspn(p, "-+ \t");
        uint16_t bit = 0;
        for (const Button *b = buttons; b->name; b++)
            if (strlen(b->name) == len && strncasecmp(p, b->name, len) == 0)
                bit = b->bit;
        if (bit == NES_BTN_START && s->cfg->is_arcade) bit = VS_BTN_START;
        if (!bit) {
            gemu_monitor_printf(mon, "sendkey: unknown button '%.*s' "
                                "(%s, combine with -)\n", (int)len, p,
                                snes ? "b y a x l r start select up down left right"
                                     : "a b start select up down left right");
            return GEMU_MON_NONE;
        }
        mask |= bit;
        p += len;
        if (*p == '-' || *p == '+') p++;
    }
    if (!mask) {
        gemu_monitor_printf(mon, "usage: sendkey <button>[-<button>...] [frames]\n");
        return GEMU_MON_NONE;
    }
    while (*p == ' ' || *p == '\t') p++;
    int frames = (*p >= '1' && *p <= '9') ? (int)strtol(p, NULL, 10) : 5;
    s->ctrl_inject_mask   = (uint8_t)mask;
    s->ctrl_inject_ext    = (uint8_t)(mask >> 8);
    s->ctrl_inject_frames = frames;
    gemu_monitor_printf(mon, "sendkey: holding 0x%0*X for %d frame(s)\n",
                        snes ? 3 : 2, mask, frames);
    return GEMU_MON_NONE;
}

static GemuMonCmd nes_cmd_ppudump(GemuMonitor *mon, const char *args, void *ud) {
    NesState *s = ud;
    const Rp2c02 *ppu = &s->ppu;
    (void)args;
    gemu_monitor_printf(mon, "PPU: ctrl=%02X mask=%02X status=%02X v=%04X t=%04X x=%d w=%d\n",
                        ppu->ppuctrl, ppu->ppumask, ppu->ppustatus,
                        ppu->v, ppu->t, ppu->x, ppu->w);
    gemu_monitor_printf(mon, "Palette BG:  ");
    for (int i = 0; i < 16; i++) gemu_monitor_printf(mon, "%02X ", ppu->palette[i]);
    gemu_monitor_printf(mon, "\nPalette SPR: ");
    for (int i = 0; i < 16; i++) gemu_monitor_printf(mon, "%02X ", ppu->palette[i + 16]);
    gemu_monitor_printf(mon, "\nSL0 pixels[0..31]: ");
    for (int i = 0; i < 32; i++) gemu_monitor_printf(mon, "%02X ", ppu->pixels[i]);
    gemu_monitor_printf(mon, "\nSL8 pixels[0..31]: ");
    for (int i = 0; i < 32; i++) gemu_monitor_printf(mon, "%02X ", ppu->pixels[256*8 + i]);
    gemu_monitor_printf(mon, "\nNT row0 tiles: ");
    for (int i = 0; i < 32; i++) gemu_monitor_printf(mon, "%02X ", ppu->vram[i]);
    gemu_monitor_printf(mon, "\nNT row1 tiles: ");
    for (int i = 0; i < 32; i++) gemu_monitor_printf(mon, "%02X ", ppu->vram[32 + i]);
    gemu_monitor_printf(mon, "\nNT attr[0..7]: ");
    for (int i = 0; i < 8; i++) gemu_monitor_printf(mon, "%02X ", ppu->vram[0x3C0 + i]);
    gemu_monitor_printf(mon, "\nOAM[0..3]:     ");
    for (int i = 0; i < 16; i++) gemu_monitor_printf(mon, "%02X ", ppu->oam[i]);
    gemu_monitor_printf(mon, "\nOAM visible:   ");
    int shown = 0;
    for (int i = 0; i < 64; i++) {
        uint8_t y = ppu->oam[i * 4 + 0];
        if (y >= 0xEF) continue;
        gemu_monitor_printf(mon, "#%02d:%02X %02X %02X %02X ",
                            i, y, ppu->oam[i * 4 + 1],
                            ppu->oam[i * 4 + 2], ppu->oam[i * 4 + 3]);
        if (++shown == 12) break;
    }
    if (!shown) gemu_monitor_printf(mon, "(none)");
    gemu_monitor_printf(mon, "\n");
    return GEMU_MON_NONE;
}


static GemuMonCmd nes_cmd_cartpin(GemuMonitor *mon, const char *args, void *ud) {
    NesState *s = ud;
    NesPins *p = &s->pins;
    char a[32] = "", b[32] = "";
    int n = sscanf(args, "%31s %31s", a, b);
    if (n <= 0 || !strcmp(a, "list")) {
        static const char *const st[3] = { "good", "OPEN", "flaky" };
        gemu_monitor_printf(mon, "M2 clock %lu Hz (console: %lu), tilt %+.1f deg%s\n",
                            (unsigned long)p->clock_hz, (unsigned long)p->clock_default, p->tilt_deg,
                            nes_pins_dead(nes_pins_open_mask(p)) ? "   cartridge has no power" : "");
        for (int i = 1; i <= NES_PINS_N; i++) {
            NesPinState ps = nes_pins_get(p, i);
            if (n > 0 || ps != NES_PIN_GOOD)
                gemu_monitor_printf(mon, "  %2d %-10s %-6s%s %s\n", i, nes_pin_info[i].label, st[ps],
                                    ps != nes_pins_get_user(p, i) ? "(tilt)" : "      ",
                                    nes_pin_info[i].what);
        }
        if (n <= 0 && !nes_pins_any(p))
            gemu_monitor_printf(mon, "  every contact good ('cartpin list' shows all 60)\n");
    } else if (!strcmp(a, "reinsert")) {
        nes_pins_reinsert(p);
    } else if (!strcmp(a, "tilt")) {
        char *end;
        double d = strtod(b, &end);
        if (!b[0] || *end || fabs(d) > NES_PIN_TILT_MAX) {
            gemu_monitor_printf(mon, "cartpin: tilt -%.0f..%.0f degrees (+ lifts the pin 30 end)\n",
                                NES_PIN_TILT_MAX, NES_PIN_TILT_MAX);
            return GEMU_MON_NONE;
        }
        nes_pins_set_tilt(p, d);
    } else if (!strcmp(a, "clock")) {
        if (!strcmp(b, "default")) p->clock_hz = p->clock_default;
        else {
            unsigned long hz = strtoul(b, NULL, 0);
            if (hz < NES_PIN_CLOCK_MIN || hz > NES_PIN_CLOCK_MAX) {
                gemu_monitor_printf(mon, "cartpin: clock %lu-%lu Hz, or default\n",
                                    (unsigned long)NES_PIN_CLOCK_MIN, (unsigned long)NES_PIN_CLOCK_MAX);
                return GEMU_MON_NONE;
            }
            p->clock_hz = (uint32_t)hz;
        }
    } else {
        int pin = nes_pins_find(a);
        NesPinState ps;
        if (!pin) { gemu_monitor_printf(mon, "cartpin: no pin '%s' (1-60 or a label, e.g. m2, cpu_a3)\n", a); return GEMU_MON_NONE; }
        if (!strcmp(b, "good")) ps = NES_PIN_GOOD;
        else if (!strcmp(b, "open") || !strcmp(b, "bad")) ps = NES_PIN_BROKEN;
        else if (!strcmp(b, "flaky")) ps = NES_PIN_FLAKY;
        else { gemu_monitor_printf(mon, "usage: cartpin <pin> good|open|flaky\n"); return GEMU_MON_NONE; }
        nes_pins_set(p, pin, ps);
    }
    nes_pins_apply(s);
    return GEMU_MON_NONE;
}
#endif

/* ── Run loop ────────────────────────────────────────────────────────────── */

/* Execute one CPU instruction and bring the APU, expansion audio and PPU up
 * to the same cycle. */
void nes_step_insn(NesState *s) {
    s->mon_watch = gemu_monitor_has_mem_breakpoints(s->monitor);
    nes_fast_refresh(s);
    if (s->exec_hook) s->exec_hook(s->exec_hook_ud, s->cpu.PC);
    nes_cpu_step(s);
    nes_sync_ppu_to_cpu(s, nes_cycles(s));
    nes_fast_refresh(s);
}


/* ── The console's front-end interface (nes.h) ───────────────────────────── */

static void nes_monitor_setup(NesState *s) {
    GemuMonitor *mon = s->monitor;
    GemuMonMemory mm;   /* (GEMU16: no compound literals) */
    memset(&mm, 0, sizeof mm);
    mm.read = nes_mon_read;
    mm.write = nes_mon_write;
    mm.ud = s;
    mm.addr_bits = 16;
    mm.big_endian = false;
    gemu_monitor_set_memory(mon, &mm);
    gemu_monitor_set_cpu_state_cb(mon, nes_cpu_state, s);
#ifndef GEMU_LITE
    gemu_monitor_bind(mon, "mapperdump", nes_cmd_mapperdump, s);
    gemu_monitor_bind(mon, "sendkey",    nes_cmd_sendkey,    s);
    gemu_monitor_bind(mon, "ppudump",    nes_cmd_ppudump,    s);
    if (!s->cfg->is_arcade)   /* a VS. board has no cartridge connector */
        gemu_monitor_bind(mon, "cartpin", nes_cmd_cartpin, s);
#endif
    if (s->cfg->is_arcade)
        nes_vs_monitor_setup(s);
}

#ifdef GEMU_CODESEG
#pragma code_seg(GEMU_CODESEG, "CODE")
#endif

/* ── The console on the core (stage N) ──────────────────────────────────────
 *
 *   board    the console's glue: work RAM, the 2A03's DMA unit and its
 *            catch-up counters, the controller ports, the VS. System's
 *            inputs, the data bus
 *   cpu      the 2A03's 6502
 *   ppu      the 2C02 (2C07, 2C04 ...)
 *   apu      the 2A03's sound and frame counter
 *   cart     the cartridge slot (the board inside it)
 *   fds      the Famicom Disk System's RAM adapter, when there is one
 *
 * N1: the parts stay where NesState keeps them - the front end, Lua and
 * netplay read them there - and each device describes (`info`) and saves
 * its part.  The console still runs itself; N2 moves its decode into spaces
 * and lines, N3 its CPU onto the scheduler. */
typedef struct NesCore {
    GemuMachine *machine;
    GemuDevice  *board, *cpu, *ppu, *apu, *cart, *fds;
    /* N2: the buses and the interrupt lines */
    GemuSpace   *bus, *ppu_bus;
    /* (GEMU16: their generations, read in place: a far call to
     * gemu_space_generation() at every access was the dearer part) */
    const uint32_t *bus_gen, *ppu_bus_gen;
    GemuMapping *gg;                     /* the Game Genie's layer */
    GemuMapping *prg_map[4];             /* the board's PRG windows, read-only */
    GemuHuge     prg_ptr[4];             /* (GEMU16: huge, as the cartridge's memory) */
    GemuMapping *chr_map[8], *chr_wmap[8]; /* its CHR windows: reads, RAM writes */
    GemuHuge     chr_ptr[8], chr_wptr[8];
    GemuMapping *nt_map[8];              /* CIRAM, as the board mirrors it, */
    GemuHuge     nt_ptr[8];              /* at $2000-$2FFF and $3000-$3EFF */
    uint8_t     *ppage[2][64];           /* nes_ppu_page(): as page[] for the PPU's bus */
    uint32_t     ppage_gen;              /* (GEMU16: generations are 32-bit) */
    /* N3: the 2A03's 6502 runs the machine (nes_exec_run()) */
    GemuExecutor *exec;
    uint64_t     run_start;              /* cycle_count when this run began */
    bool         stopped;                /* the last run ended at a breakpoint or pause */
    /* N5: the APU's sound (expansion audio mixed in) */
#if APU2A03_SOUND
    GemuStream  *sound;
#endif
    /* N4: the PPU's picture */
    GemuScreen  *screen;
    uint64_t     frame_seen;             /* ppu.frame when the screen last began one */
#ifdef GEMU_REALMODE
    uint32_t     gen;                    /* (no spaces: both buses' generation, nes_maps_sync()) */
#endif
    /* nes_page(): host memory per 256-byte page, [0] reads, [1] writes;
     * NES_PAGE_SLOW = a space access.  Good while the space's generation
     * is page_gen. */
    uint8_t     *page[2][256];
    uint32_t     page_gen;
    const uint8_t *fast_rd[256];         /* page[0] for the CPU's own reads: NULL = slow */
#ifdef GEMU_REALMODE
    uint8_t     *fast_wr[256];           /* page[1], the same for its writes (work RAM) */
#endif
    /* nes_idle_skip(): the last short loop's head and the CPU there */
    struct {
        uint16_t pc;                     /* 0: none */
        uint8_t  a, x, y, sp, p;
        bool     irq, poll[4];
        uint64_t cycle, insn;
    } loop;
    bool         loop_touched;           /* since then: an access a pass can't repeat */
    GemuLine    *nmi, *apu_irq, *cart_irq;
    GemuLineIn  *cpu_nmi, *cpu_irq;
} NesCore;

static GemuMachine *nes_machine(const NesState *s) { return s->core->machine; }
#ifdef GEMU_REALMODE
/* (GEMU16 real mode) The plain memory at the 256-byte page at addr, as the
 * spaces' RAM mappings would give it: work RAM, the board's PRG windows
 * (read-only, under no Game Genie code); the PPU's CHR windows (writes:
 * CHR RAM) and CIRAM.  NULL: the decoder (nes_lite_read()...). */
static uint8_t *nes_lite_page(NesState *s, uint16_t addr, bool write) {
    NesCore *c = s->core;
    if (addr < 0x2000) return s->ram + (addr & 0x0700u);
    if (addr < 0x8000 || write || s->gg_count > 0) return NULL;
    GemuHuge p = c->prg_ptr[(addr >> 13) & 3u];
    return p ? (uint8_t *)(p + (addr & 0x1F00u)) : NULL;
}
static uint8_t *nes_lite_ppu_page(NesState *s, uint16_t addr, bool write) {
    NesCore *c = s->core;
    GemuHuge p;
    if (addr < 0x2000) p = write ? c->chr_wptr[addr >> 10] : c->chr_ptr[addr >> 10];
    else if (addr < 0x3F00) p = c->nt_ptr[(addr >> 10) & 7u];
    else return NULL;
    return p ? (uint8_t *)(p + (addr & 0x0300u)) : NULL;
}
#endif
#ifndef GEMU_REALMODE
static GemuSpace *nes_space_cpu(const NesState *s) { return s->core->bus; }
#endif

static uint8_t nes_page_slow;
#define NES_PAGE_SLOW (&nes_page_slow)

static inline uint8_t *nes_page(NesState *s, uint16_t addr, bool write) {
    NesCore *c = s->core;
    uint32_t gen = *c->bus_gen;
    if (c->page_gen != gen) {
        memset(c->page, 0, sizeof c->page);
        memset(c->fast_rd, 0, sizeof c->fast_rd);
#ifdef GEMU_REALMODE
        memset(c->fast_wr, 0, sizeof c->fast_wr);
#endif
        c->page_gen = gen;
    }
    uint8_t **slot = &c->page[write][addr >> 8];
    if (!*slot) {
#ifdef GEMU_REALMODE
        uint8_t *p = nes_lite_page(s, addr, write);
        *slot = p ? p : NES_PAGE_SLOW;
#else
        uint32_t avail;
        uint8_t *p = gemu_space_ptr(c->bus, addr & 0xFF00u, write, &avail);
        *slot = p && avail >= 256 ? p : NES_PAGE_SLOW;
#endif
        if (!write && *slot != NES_PAGE_SLOW) c->fast_rd[addr >> 8] = p;
#ifdef GEMU_REALMODE
        if (write && *slot != NES_PAGE_SLOW) c->fast_wr[addr >> 8] = p;
#endif
    }
    return *slot == NES_PAGE_SLOW ? NULL : *slot;
}

static inline void nes_loop_touch(NesState *s) {
    if (s->core) s->core->loop_touched = true;
}

/* The CPU's own reads without a call (Mos6502.fast_rd) for as long as
 * nes_fast_page() would give them - until the APU or PPU must catch up -
 * when nothing else is in the way.  Worked out again after whatever can
 * change that: a slow access (catching up, DMA, a mapper write), the PPU
 * caught up between instructions, and the start of a run.  (GEMU16: the
 * 6502's fast_until is 32-bit, its cycle_count's word - off, fast_rd NULL,
 * when it's already here, and at most 2^30 cycles on.) */
static void nes_fast_refresh(NesState *s) {
    NesCore *c = s->core;
    uint64_t until = 0, now = nes_cycles(s);
    if (c && s->cpu.mem_read == nes_cpu_read && !s->dma_halt && !s->mon_watch &&
        !s->pins_bad && s->pins.version == s->pins_seen &&
        c->page_gen == *c->bus_gen) {
        /* nes_fast_page(): cycle <= apu_deadline, cycle < ppu_deadline */
        until = s->apu_deadline == UINT64_MAX ? UINT64_MAX : s->apu_deadline + 1;
        if (s->ppu_deadline < until) until = s->ppu_deadline;
    }
    if (until <= now) {
        s->cpu.fast_rd = NULL;
#ifdef GEMU_REALMODE
        s->cpu.fast_wr = NULL;
#endif
        return;
    }
    if (until - now > 0x40000000uL) until = now + 0x40000000uL;
    s->cpu.fast_rd = c->fast_rd;
#ifdef GEMU_REALMODE
    /* (real mode: the writes too - nes_cpu_write()'s nes_fast_page() path,
     * the idle-loop check told as nes_loop_touch() would) */
    s->cpu.fast_wr = c->fast_wr;
    s->cpu.fast_wr_touch = &c->loop_touched;
#endif
    s->cpu.fast_bus = &s->cpu_bus;
    s->cpu.fast_until = (uint32_t)until;
}

static inline uint8_t *nes_fast_page(NesState *s, uint16_t addr, bool write) {
    NesCore *c = s->core;
    uint64_t cc = nes_cycles(s);
    if (!c || cc > s->apu_deadline || cc >= s->ppu_deadline || s->dma_halt ||
        c->page_gen != *c->bus_gen)
        return NULL;
    uint8_t *p = c->page[write][addr >> 8];
    /* nes_pins_any(), without its four masks: every change bumps the
     * version, and pins_bad is what it was when last applied */
    if (!p || p == NES_PAGE_SLOW || s->pins_bad || s->pins.version != s->pins_seen)
        return NULL;
    return p;
}

static inline uint8_t *nes_ppu_page(NesState *s, uint16_t addr, bool write) {
    NesCore *c = s->core;
    uint32_t gen = *c->ppu_bus_gen;
    if (c->ppage_gen != gen) {
        memset(c->ppage, 0, sizeof c->ppage);
        c->ppage_gen = gen;
    }
    addr &= 0x3FFFu;
    uint8_t **slot = &c->ppage[write][addr >> 8];
    if (!*slot) {
#ifdef GEMU_REALMODE
        uint8_t *p = nes_lite_ppu_page(s, addr, write);
        *slot = p ? p : NES_PAGE_SLOW;
#else
        uint32_t avail;
        uint8_t *p = gemu_space_ptr(c->ppu_bus, addr & 0x3F00u, write, &avail);
        *slot = p && avail >= 256 ? p : NES_PAGE_SLOW;
#endif
    }
    return *slot == NES_PAGE_SLOW ? NULL : *slot;
}

/* One window of host memory in a space: mapped at base (size bytes, with
 * flags) when ptr is set, re-pointed as ptr moves, disabled when it's NULL. */
#ifdef GEMU_REALMODE
/* (GEMU16 real mode: no spaces - the window is its pointer, and moving it
 * is a new generation of both buses) */
static NesCore *nes_window_core;
static void nes_window(GemuSpace *sp, GemuMapping **map, GemuHuge *cur, uint32_t base,
                       uint32_t size, unsigned flags, GemuHuge ptr, const char *name) {
    (void)sp; (void)map; (void)base; (void)size; (void)flags; (void)name;
    if (*cur != ptr) {
        *cur = ptr;
        nes_window_core->gen++;
    }
}
#else
static void nes_window(GemuSpace *sp, GemuMapping **map, GemuHuge *cur, uint32_t base,
                       uint32_t size, unsigned flags, GemuHuge ptr, const char *name) {
    if (!ptr) {
        if (*map && *cur) gemu_mapping_enable(*map, false);
        *cur = NULL;
        return;
    }
    if (!*map) {
        *map = gemu_space_map_ram(sp, base, size, ptr, flags, 1);
        if (*map) gemu_mapping_set_name(*map, name);
    } else if (!*cur) {
        gemu_mapping_set_ptr(*map, ptr);
        gemu_mapping_enable(*map, true);
    } else if (*cur != ptr) {
        gemu_mapping_set_ptr(*map, ptr);
    }
    *cur = *map ? ptr : NULL;
}
#endif

/* The board's windows as plain memory in the spaces, where the board reads
 * them plainly: PRG ROM read-only (no prg_read hook, as MMC5's RAM windows
 * need; writes reach the board's handler underneath), CHR read-only plus
 * writes where it's RAM (no chr_read hook, as MMC2's latches need), and
 * CIRAM as the board's mirroring arranges it (unless it maps the nametables
 * itself).  After anything that can move them: a write to the board, $4016
 * (the VS. System's CHR bank), the Disk System's mirroring, a reset, a load,
 * another cartridge. */
static void nes_maps_sync(NesState *s) {
    NesCore *c = s->core;
    if (!c || !c->bus_gen) return;
#ifdef GEMU_REALMODE
    nes_window_core = c;
#endif
    NesCart *k = &s->cart;
    bool board = k->ops != NULL;
    bool prg = board && k->prg && !k->ops->prg_read && !s->fds_enabled;
    for (int i = 0; i < 4; i++)
        nes_window(c->bus, &c->prg_map[i], &c->prg_ptr[i], 0x8000u + 0x2000u * (unsigned)i,
                   0x2000, GEMU_MAP_READONLY, prg ? k->prg + k->prg_off[i] : NULL, "PRG window");
    bool chr = board && k->chr && !k->ops->chr_read;
    for (int i = 0; i < 8; i++) {
        GemuHuge p = chr ? k->chr + k->chr_off[i] : NULL;
        nes_window(c->ppu_bus, &c->chr_map[i], &c->chr_ptr[i], 0x400u * (unsigned)i, 0x400,
                   GEMU_MAP_READONLY, p, "CHR window");
        nes_window(c->ppu_bus, &c->chr_wmap[i], &c->chr_wptr[i], 0x400u * (unsigned)i, 0x400,
                   GEMU_MAP_WRITEONLY, (k->chr_wmask >> i) & 1u ? p : NULL, "CHR RAM window");
    }
    bool ciram = !(board && nes_cart_wants_nt(k));
    for (int i = 0; i < 8; i++)
        nes_window(c->ppu_bus, &c->nt_map[i], &c->nt_ptr[i], 0x2000u + 0x400u * (unsigned)i,
                   i == 7 ? 0x300 : 0x400,
                   0, ciram ? (GemuHuge)(s->ppu.vram + rp2c02_ciram_index(&s->ppu, (uint16_t)(0x2000u + 0x400u * (unsigned)i)))
                            : NULL, "CIRAM");
}
#ifndef GEMU_REALMODE
static GemuSpace *nes_space_ppu(const NesState *s) { return s->core->ppu_bus; }
#endif

/* The PPU's direct reads (rp2c02.h): its bus's plain-memory pages, as
 * nes_ppu_space_r() reads them, refilled when its map has changed since. */
static void nes_ppu_pages(NesState *s) {
    NesCore *c = s->core;
    if (!c || !c->ppu_bus_gen) return;
    const uint32_t *gen = c->ppu_bus_gen;
    if (s->ppu.rd_gen == gen && s->ppu.rd_gen_ok == *gen) return;
    for (unsigned i = 0; i < 63; i++) {
        s->ppu.rd_page[i] = nes_ppu_page(s, (uint16_t)(i << 8), false);
    }
    s->ppu.rd_page[63] = NULL;      /* the palette: the PPU's own */
    s->ppu.rd_gen_ok = *gen;
    s->ppu.rd_gen = gen;
}

/* The 2A03's /NMI (an edge: the PPU's vblank) and /IRQ (level, wired-OR). */
static void cpu_nmi_in(void *ud, int idx, bool level) {
    (void)idx;
    if (level) ((NesState *)ud)->cpu.nmi = true;
}
static void cpu_irq_in(void *ud, int idx, bool level) {
    (void)idx;
    ((NesState *)ud)->cpu.irq = level;
}
static void nes_lines_irq(NesState *s, bool apu, bool cart) {
    if (!s->core) { s->cpu.irq = apu || cart; return; }
    gemu_line_set(s->core->apu_irq, apu);
    gemu_line_set(s->core->cart_irq, cart);
}
static void nes_lines_nmi(NesState *s) {
    if (s->core) gemu_line_pulse(s->core->nmi);
    else s->cpu.nmi = true;
}

/* The Game Genie's codes changed (the front end rebuilt gg_patches). */
void nes_gg_changed(NesState *s) {
#ifdef GEMU_REALMODE
    if (s->core) s->core->gen++;       /* (nes_lite_page(): $8000 up) */
#endif
    if (s->core && s->core->gg)
        gemu_mapping_enable(s->core->gg, s->gg_count > 0);
}

/* The spaces' mappings for this console (see "The CPU's bus"). */
static bool nes_bus_build(NesState *s) {
    NesCore *c = s->core;
#ifdef GEMU_REALMODE
    c->gen = 1;
    c->bus_gen = c->ppu_bus_gen = &c->gen;
    return true;
#else
    GemuMachine *m = c->machine;
    if (!(c->bus = gemu_space_new(m, "program", 16, 8, GEMU_LITTLE_ENDIAN)) ||
        !(c->ppu_bus = gemu_space_new(m, "ppu", 14, 8, GEMU_LITTLE_ENDIAN)))
        return false;
    c->bus_gen = gemu_space_generation_ptr(c->bus);
    c->ppu_bus_gen = gemu_space_generation_ptr(c->ppu_bus);
    bool ok = gemu_space_map_ram(c->bus, 0x0000, 0x800, s->ram, 0, 0) &&
              gemu_space_mirror(c->bus, 0x0000, 0x2000, 0x07FF) &&
              gemu_space_map(c->bus, 0x2000, 8, &nes_bus_ppu, s, 0, 0) &&
              gemu_space_mirror(c->bus, 0x2000, 0x2000, 0x2007) &&
              gemu_space_map(c->bus, 0x4000, 0x20, &nes_bus_io, s, 0, 0) &&
              gemu_space_map(c->bus, 0x4020, 0x10000 - 0x4020, &nes_bus_cart, s, 0, 0);
    if (ok && s->cfg->is_arcade)
        ok = gemu_space_map(c->bus, 0x4020, 0x6000 - 0x4020, nes_vs_bus_handlers(), s, 2, 0);
    if (ok && s->fds_enabled)
        ok = gemu_space_map(c->bus, 0x4020, 0x70, &nes_bus_fds_reg, s, 2, 0) &&
             gemu_space_map(c->bus, 0x6000, 0xA000, &nes_bus_fds_mem, s, 2, 0);
    if (ok && (c->gg = gemu_space_map(c->bus, 0x8000, 0x8000, &nes_bus_gg, s, 3, 0)))
        gemu_mapping_enable(c->gg, false);
    ok = ok && c->gg &&
         gemu_space_map(c->ppu_bus, 0x0000, 0x2000, &nes_ppu_chr, s, 0, 0) &&
         gemu_space_map(c->ppu_bus, 0x2000, 0x1F00, &nes_ppu_nt, s, 0, 0);
    return ok;
#endif
}

/* NMI from the PPU, /IRQ from the APU and the cartridge (wired-OR). */
static bool nes_lines_build(NesState *s) {
    NesCore *c = s->core;
    return (c->cpu_nmi = gemu_line_in(c->cpu, "nmi", cpu_nmi_in, s, 0)) &&
           (c->cpu_irq = gemu_line_in(c->cpu, "irq", cpu_irq_in, s, 0)) &&
           (c->nmi = gemu_line_out(c->ppu, "nmi")) &&
           (c->apu_irq = gemu_line_out(c->apu, "irq")) &&
           (c->cart_irq = gemu_line_out(c->cart, "irq")) &&
           gemu_line_connect_in(c->nmi, c->cpu_nmi, 0) &&
           gemu_line_connect_in(c->apu_irq, c->cpu_irq, 0) &&
           gemu_line_connect_in(c->cart_irq, c->cpu_irq, 0);
}

/* The 6502 as the machine's executor, at the console's CPU clock (the pin
 * window's clock).  A run executes instructions until its budget is spent,
 * the PPU finishes a frame, or the monitor stops it; the PPU and APU still
 * catch up to the CPU's cycle - the executor's time - at a register access,
 * a DMA or the end of the frame. */
/* Idle loops.  Games wait for the NMI in a loop like "jmp *" or "lda flag /
 * beq": when a pass of a short backward loop starts where the last one did,
 * with the same registers and interrupt lines, having written nothing,
 * read only memory (nes_fast_page()) and had no DMA, every further pass is
 * the same until something outside the CPU changes - and that happens no
 * sooner than the PPU's or the APU's next event (their deadlines).  So the
 * passes up to just before then, and before the run's end, are skipped:
 * their cycles and instructions are counted, and the PPU and APU catch up
 * as they would have.  (GEMU for Wii's skip_idle_loop.) */
static void nes_loop_mark(NesState *s, uint16_t pc) {
    NesCore *c = s->core;
    const Mos6502 *u = &s->cpu;
    c->loop.pc = pc;
    c->loop.a = u->A; c->loop.x = u->X; c->loop.y = u->Y; c->loop.sp = u->SP; c->loop.p = u->P;
    c->loop.irq = u->irq;
    c->loop.poll[0] = u->poll_nmi[0]; c->loop.poll[1] = u->poll_nmi[1];
    c->loop.poll[2] = u->poll_irq[0]; c->loop.poll[3] = u->poll_irq[1];
    c->loop.cycle = nes_cycles(s);
    c->loop.insn = mos6502_insns(u);
    c->loop_touched = false;
}

static void nes_idle_skip(NesState *s, uint64_t end) {
    NesCore *c = s->core;
    Mos6502 *u = &s->cpu;
    uint64_t len = nes_cycles(s) - c->loop.cycle;
    if (!c->loop_touched && !u->nmi && !s->dma_halt && len && len <= 32 &&
        u->A == c->loop.a && u->X == c->loop.x && u->Y == c->loop.y && u->SP == c->loop.sp &&
        u->P == c->loop.p && u->irq == c->loop.irq &&
        u->poll_nmi[0] == c->loop.poll[0] && u->poll_nmi[1] == c->loop.poll[1] &&
        u->poll_irq[0] == c->loop.poll[2] && u->poll_irq[1] == c->loop.poll[3] &&
        !nes_apu_eager(s) && !nes_ppu_eager(s)) {
        uint64_t limit = s->apu_deadline + 1u;
        if (s->ppu_deadline < limit) limit = s->ppu_deadline;
        if (end < limit) limit = end;
        uint64_t now = nes_cycles(s);
        if (limit > now + 2u * len) {
            uint64_t passes = (limit - now - 2u * len) / len;
            uint64_t insns = mos6502_insns(u);
            nes_set_insns(s, insns + passes * (insns - c->loop.insn));
            nes_set_cycles(s, now + passes * len);
        }
    }
    nes_loop_mark(s, u->PC);
}

static uint32_t nes_exec_run(void *ud, uint32_t budget) {   /* (GEMU16: 32-bit budgets) */
    NesState *s = ud;
    NesCore *c = s->core;
    uint64_t start = c->run_start = nes_cycles(s);
    (void)budget;
    /* asked once a run (not a call per instruction and access): breakpoints
     * set meanwhile count from the next run */
    const bool exec_bp = gemu_monitor_has_exec_breakpoints(s->monitor);
    s->mon_watch = gemu_monitor_has_mem_breakpoints(s->monitor);
    /* idle loops skipped unless something watches each instruction or access */
    const bool idle = !exec_bp && !s->mon_watch && !s->exec_hook;
    c->loop.pc = 0;
    nes_fast_refresh(s);
    uint32_t budget_now;
#ifdef GEMU_REALMODE
    /* (GEMU16 real mode: between instructions nes_cycles()'s low word is
     * the 6502's own cycle_count - its 32 bits will do for the budget and
     * the PPU's deadline, never more than a frame or so away) */
    const uint32_t start32 = s->cpu.cycle_count;
#define NES_RUN_CYCLES()   (s->cpu.cycle_count - start32)
#define NES_PPU_DUE()      (s->ppu_deadline == 0 || \
                            (int32_t)(s->cpu.cycle_count - (uint32_t)s->ppu_deadline) >= 0)
#else
#define NES_RUN_CYCLES()   (nes_cycles(s) - start)
#define NES_PPU_DUE()      (nes_cycles(s) >= s->ppu_deadline)
#endif
    while (NES_RUN_CYCLES() < (budget_now = gemu_executor_budget(c->exec))) {
        if (exec_bp && gemu_monitor_check_exec(s->monitor, s->cpu.PC)) { c->stopped = true; break; }
        /* nes_step_insn(), the PPU as far as it must be (nes_sync_all()) */
        if (s->exec_hook) s->exec_hook(s->exec_hook_ud, s->cpu.PC);
        uint16_t pc0 = s->cpu.PC;
        nes_cpu_step(s);
        /* (an eager PPU's deadline is 0: nes_ppu_deadline_update(), and
         * whatever makes it eager zeroes the deadline) */
        if (NES_PPU_DUE()) {
            nes_sync_ppu_to_cpu(s, nes_cycles(s));
            nes_fast_refresh(s);
        }
#ifndef GEMU_LITE   /* (GEMU Lite: the monitor pauses only between frames) */
        if (gemu_monitor_is_paused(s->monitor)) { c->stopped = true; break; }
#endif
        if (s->ppu.dirty) break;
        if (idle) {
            uint16_t pc = s->cpu.PC;
            if (pc == c->loop.pc)                  nes_idle_skip(s, start + budget_now);
            else if (pc <= pc0 && pc0 - pc <= 16)  nes_loop_mark(s, pc);   /* a short loop's head */
        }
    }
#undef NES_RUN_CYCLES
#undef NES_PPU_DUE
    nes_sync_ppu_to_cpu(s, nes_cycles(s));   /* all caught up between runs */
    s->cpu.fast_rd = NULL;                   /* until the next run looks again */
#ifdef GEMU_REALMODE
    s->cpu.fast_wr = NULL;
#endif
    if (c->stopped || s->ppu.dirty)
        gemu_machine_stop(c->machine);
    return (uint32_t)(nes_cycles(s) - start);
}

static void nes_screen_timing(NesState *s, uint32_t hz);
static void nes_exec_clock(NesState *s, uint32_t hz) {
    if (s->core && s->core->exec) {
        gemu_executor_set_clock(s->core->exec, hz);
        nes_screen_timing(s, hz);
    }
}

/* ── The PPU's screen (stage N4) ─────────────────────────────────────────────
 * Device-timed: a frame begins when the PPU starts line 0 (ppu.frame moves,
 * nes_sync_ppu_to_cpu()); the raw timing describes its beam (341 dots a
 * line, the region's lines, three dots per CPU cycle) for vpos/hpos.
 * (GEMU16: the bitmap is the PPU's palette-index frame, the screen's
 * colours its palette - GEMU's ARGB frame is that, coloured.) */
static void nes_screen_update(void *ud, GemuBitmap *bmp, const GemuRect *clip) {
    const NesState *s = ud;
    if (bmp->pix == s->ppu.pixels)   /* (GEMU16 real mode: the PPU's own frame) */
        return;
    for (int y = clip->y0; y < clip->y1; y++) {
        const uint8_t *in = s->ppu.pixels + (size_t)y * RP2C02_WIDTH;
        uint8_t *out = bmp->rows[y];
        for (int x = 0; x < RP2C02_WIDTH; x++) out[x] = (uint8_t)(in[x] & 0x3Fu);
    }
}

static void nes_screen_timing(NesState *s, uint32_t hz) {
    if (s->core->screen)
        gemu_screen_set_raw(s->core->screen,
                            (uint32_t)((uint64_t)hz * s->dots_num / s->dots_den),
                            RP2C02_DOTS_PER_LINE, 0,
                            RP2C02_WIDTH, (int)s->ppu.lines_total, 0, RP2C02_HEIGHT, false);
}

static void nes_screen_frame(NesState *s) {
    NesCore *c = s->core;
    if (!c || !c->screen) return;
    c->frame_seen = s->ppu.frame;
    gemu_screen_frame_begin(c->screen);
}

static bool nes_screen_build(NesState *s) {
    NesCore *c = s->core;
    if (!(c->screen = gemu_screen_new(c->ppu, "screen")))
        return false;
#ifdef GEMU_REALMODE
    /* (GEMU16 real mode: the screen's bitmap is the PPU's band of lines,
     * 61 KB saved; the palette's mask drops the emphasis bits) */
    if (!gemu_screen_set_size_shared(c->screen, RP2C02_WIDTH, RP2C02_HEIGHT, s->ppu.pixels,
                                     RP2C02_BAND))
        return false;
#else
    if (!gemu_screen_set_size(c->screen, RP2C02_WIDTH, RP2C02_HEIGHT))
        return false;
#endif
    gemu_screen_set_update(c->screen, nes_screen_update, s);
    gemu_screen_set_palette(c->screen, rp2c02_rgb(&s->ppu), 64);
    nes_screen_timing(s, s->pins.clock_hz);
    return true;
}

GemuScreen *nes_screen(NesState *s) { return s->core ? s->core->screen : NULL; }

/* ── The APU's stream (stage N5) ─────────────────────────────────────────────
 * The APU makes its samples as it catches up (resampled to 44.1 kHz, the
 * cartridge's or Disk System's expansion audio already mixed in, the pin
 * window's cuts applied) into apu.frame_buf.  Its stream hands them on as
 * the mixer asks, in order, none lost: a request for more than there are
 * (the two clocks round differently by a sample now and then) repeats the
 * last; what's left over waits for the next.  The mixer runs at the end of
 * each frame (nes_run_frame()) and sends the result to the host audio
 * device; a slow clock that fills the APU's buffer mid-frame brings the
 * stream up to date then (nes_sound_drain()).  MIDI out (-soundhw
 * 2a03,output=midi) taps the APU's register writes; its built-in synth,
 * if it has one, plays here in the APU's place, each note at the sample
 * its register write came in on. */
#if APU2A03_SOUND
static void nes_sound_update(void *ud, float *const *out, unsigned n) {
    NesState *s = ud;
    Apu2a03 *a = &s->apu;
    unsigned have = (unsigned)a->frame_n, take = n < have ? n : have;
    {   /* (GEMU16: no MIDI synth) */
        memcpy(out[0], a->frame_buf, take * sizeof(float));
        float last = take ? out[0][take - 1] : (have ? a->frame_buf[0] : 0.0f);
        for (unsigned i = take; i < n; i++) out[0][i] = last;
    }
    if (take < have)
        memmove(a->frame_buf, a->frame_buf + take, (have - take) * sizeof(float));
    a->frame_n = (int)(have - take);
}

static void nes_sound_drain(NesState *s) {
    if (s->core && s->core->sound) gemu_stream_update(s->core->sound);
    else s->apu.frame_n = 0;
}

static void nes_sound_out(void *ud, const float *samples, size_t frames) {
    gemu_audio_queue(ud, samples, frames);
}

static bool nes_sound_build(NesState *s) {
    NesCore *c = s->core;
    if (!(c->sound = gemu_stream_new(c->apu, "sound", 1, APU2A03_SAMPLE_RATE,
                                     nes_sound_update, s)))
        return false;
    gemu_mixer_set_output(c->machine, APU2A03_SAMPLE_RATE, 1,
                          s->apu.audio_dev ? nes_sound_out : NULL, s->apu.audio_dev);
    return true;
}
#endif

static uint32_t nes_exec_elapsed(void *ud) {
    NesState *s = ud;
    return (uint32_t)(nes_cycles(s) - s->core->run_start);
}

/* (GEMU16: GEMU's nes_lines_resync(), which nothing calls, is left out) */
static NesState *nes_of(GemuDevice *d) { return *(NesState **)d->priv; }

#ifdef GEMU_CODESEG
#pragma code_seg("machine_nes_COLD", "CODE")   /* (GEMU16 real mode: see below) */
#endif
static void nes_board_describe(GemuDevice *d, char *buf, size_t len) {
    const NesState *s = nes_of(d);
    snprintf(buf, len,
             "data bus %02X, cartridge /IRQ %s\n"
             "PPU synced to cycle %" PRIu64 ", APU to %" PRIu64 "\n"
             "DMA: %s%s%s\n"
             "controller strobe %s, shift registers %02X %02X",
             s->cpu_bus, s->cart_irq ? "low" : "high",
             s->ppu_synced_cpu_cycle, s->apu_synced_cpu_cycle,
             s->dma_halt ? "waiting" : "idle", s->oam_dma ? ", OAM" : "",
             s->dmc_dma ? ", DMC" : "",
             s->ctrl_strobe ? "high" : "low", s->ctrl_shift[0], s->ctrl_shift[1]);
}

static void nes_cpu_describe(GemuDevice *d, char *buf, size_t len) {
    const Mos6502 *c = &nes_of(d)->cpu;
    snprintf(buf, len, "PC %04X  A %02X  X %02X  Y %02X  SP %02X  P %02X\n"
             "cycle %" PRIu64 ", instruction %" PRIu64 "%s%s",
             c->PC, c->A, c->X, c->Y, c->SP, c->P, mos6502_cycles(c), mos6502_insns(c),
             c->nmi ? ", NMI pending" : "", c->irq ? ", /IRQ low" : "");
}

static void nes_ppu_describe(GemuDevice *d, char *buf, size_t len) {
    const Rp2c02 *p = &nes_of(d)->ppu;
    snprintf(buf, len, "frame %" PRIu64 ", scanline %ld, dot %ld (%ld lines)\n"
             "CTRL %02X  MASK %02X  STATUS %02X  OAMADDR %02X  v %04X  t %04X  x %u",
             p->frame, (long)p->scanline, (long)p->dot, (long)p->lines_total,
             p->ppuctrl, p->ppumask, p->ppustatus, p->oamaddr, p->v, p->t, p->x);
}

static void nes_apu_describe(GemuDevice *d, char *buf, size_t len) {
    const Apu2a03 *a = &nes_of(d)->apu;
    snprintf(buf, len, "channels %s%s%s%s%s, frame counter %u-step step %u%s%s\n"
             "cycle %" PRIu64,
             a->ch_en[0] ? "P1 " : "", a->ch_en[1] ? "P2 " : "", a->ch_en[2] ? "T " : "",
             a->ch_en[3] ? "N " : "", a->ch_en[4] ? "DMC" : "",
             a->fc_mode ? 5 : 4, a->fc_step, a->fc_irq ? ", frame IRQ" : "",
             a->fc_irq_inhibit ? " (inhibited)" : "", a->cycle);
}

static void nes_cart_describe(GemuDevice *d, char *buf, size_t len) {
    const NesCart *c = &nes_of(d)->cart;
    if (!c->prg) {
        snprintf(buf, len, "empty");
        return;
    }
    snprintf(buf, len, "mapper %u, %u x 16 KB PRG, %u x 8 KB CHR%s\n"
             "PRG windows %05lX %05lX %05lX %05lX\n"
             "CHR windows %05lX %05lX %05lX %05lX %05lX %05lX %05lX %05lX%s",
             (unsigned)c->info.mapper, (unsigned)c->info.prg_banks, (unsigned)c->info.chr_banks,
             c->chr_is_ram ? " (RAM)" : "",
             (unsigned long)c->prg_off[0], (unsigned long)c->prg_off[1],
             (unsigned long)c->prg_off[2], (unsigned long)c->prg_off[3],
             (unsigned long)c->chr_off[0], (unsigned long)c->chr_off[1],
             (unsigned long)c->chr_off[2], (unsigned long)c->chr_off[3],
             (unsigned long)c->chr_off[4], (unsigned long)c->chr_off[5],
             (unsigned long)c->chr_off[6], (unsigned long)c->chr_off[7],
             c->irq ? "\n/IRQ low" : "");
}

static void nes_fds_describe(GemuDevice *d, char *buf, size_t len) {
    const FdsState *f = &nes_of(d)->fds;
    snprintf(buf, len, "%s BIOS, %s%s", f->hle_mode ? "built-in" : "ROM",
             f->raw_disk ? "a disk in the drive" : "no disk", f->dirty ? " (changed)" : "");
}

#define NES_TYPE(var, tname, tdesc, describe_fn) \
    static const GemuDeviceType var = { .name = tname, .desc = tdesc, \
        .size = sizeof(NesState *), .describe = describe_fn }
/* After a load: what follows from the board registers and the codes. */
static void nes_board_post_load(GemuDevice *d) {
    NesState *s = nes_of(d);
    nes_maps_sync(s);
    nes_gg_changed(s);
    s->apu_deadline = s->ppu_deadline = 0;
}
/* The machine's settings (stage N7): -M nes,-frame_irq and the like go to
 * whichever of these devices has the option (gemu_opts_route()). */
static const GemuOptionDef nes_board_opts[] = {
    { "dips", "VS. System DIP switches SW1 1-8, as a byte", GEMU_OPT_INT, "0", 0, 255, NULL },
    { "nwc_dips", "Nintendo World Championships 1990's timer DIP switches 4-1 "
      "(5:00 + n x 18.75 s at NTSC speed; the contest's 4 = 6:15)", GEMU_OPT_INT, "4", 0, 15, NULL },
    { NULL, NULL, 0, NULL, 0, 0, NULL },
};
static const GemuOptionDef nes_apu_opts[] = {
    { "sweep_registers", "APU sweep units", GEMU_OPT_BOOL, "on", 0, 0, NULL },
    { "dmc_channel", "APU DMC (sample) channel", GEMU_OPT_BOOL, "on", 0, 0, NULL },
    { "frame_irq", "APU frame counter IRQ", GEMU_OPT_BOOL, "on", 0, 0, NULL },
    { NULL, NULL, 0, NULL, 0, 0, NULL },
};
static const GemuOptionDef nes_ppu_opts[] = {
    { "odd_frame_skip", "PPU skips a dot on odd frames", GEMU_OPT_BOOL, "on", 0, 0, NULL },
    { NULL, NULL, 0, NULL, 0, 0, NULL },
};

const GemuDeviceType nes_board_type = {
    .name = "nes-board", .desc = "NES/Famicom console board", .size = sizeof(NesState *),
    .describe = nes_board_describe, .post_load = nes_board_post_load, .options = nes_board_opts,
};
NES_TYPE(nes_cpu_type, "rp2a03-cpu", "Ricoh 2A03/2A07 CPU (6502)", nes_cpu_describe);
const GemuDeviceType nes_ppu_type = {
    .name = "rp2c02", .desc = "Ricoh 2C02/2C07 PPU", .size = sizeof(NesState *),
    .describe = nes_ppu_describe, .options = nes_ppu_opts,
};
const GemuDeviceType nes_apu_type = {
    .name = "rp2a03-apu", .desc = "Ricoh 2A03/2A07 APU", .size = sizeof(NesState *),
    .describe = nes_apu_describe, .options = nes_apu_opts,
};
NES_TYPE(nes_cart_type, "nes-cart-slot", "NES/Famicom cartridge slot", nes_cart_describe);
NES_TYPE(nes_fds_type, "fds-adapter", "Famicom Disk System RAM adapter", nes_fds_describe);

#define BOARD(field) ok &= GEMU_STATE_MEMBER(d, "", s, field)
/* The board's own state.  Not saved: the configuration (cfg, fds_enabled),
 * host input the front end sets each frame (ctrl_state, zapper_*, mic_noise,
 * ctrl_inject_*, port2_controller is netplay's), the Game Genie codes (the
 * front end applies its own after a load), the pin window's settings and
 * what follows from them (pins, pins_seen, clock_seen), the VS. palette
 * (from the ROM set), the monitor and hooks, and apu_deadline and
 * ppu_deadline (caches, cleared by a load). */
static bool nes_board_state(NesState *s, GemuDevice *d) {
    bool ok = true;
    BOARD(ram);
    BOARD(dma_pending);
    BOARD(dma_page);
    BOARD(ctrl_shift);
    BOARD(ctrl_strobe);
    BOARD(ppu_synced_cpu_cycle);
    BOARD(apu_synced_cpu_cycle);
    BOARD(apu_syncing);
    BOARD(dma_halt);
    BOARD(dmc_dma);
    BOARD(dmc_dummy);
    BOARD(dmc_abort);
    BOARD(oam_dma);
    BOARD(oam_page);
    BOARD(in_dma);
    BOARD(vs_dip);
    BOARD(vs_coin_counter);
    BOARD(vs_coin_latch);
    BOARD(vs_coin_prev);
    BOARD(vs_service);
    BOARD(cart_irq);
    BOARD(cpu_bus);
    if (s->cfg->ports[0] == NES_DEVICE_SNES_CONTROLLER ||   /* likewise */
        s->cfg->ports[1] == NES_DEVICE_SNES_CONTROLLER)
        BOARD(snes_pad);
    if (s->cfg->famicom_keyboard) {     /* only with it: other states unchanged */
        BOARD(kb_row);
        BOARD(kb_col);
        BOARD(kb_enabled);
    }
    return ok;
}
#undef BOARD

static GemuDevice *nes_part_opts(NesState *s, const GemuDeviceType *t, const char *name,
                                 const char *opts);
static GemuDevice *nes_part(NesState *s, const GemuDeviceType *t, const char *name) {
    return nes_part_opts(s, t, name, NULL);
}

static GemuDevice *nes_part_opts(NesState *s, const GemuDeviceType *t, const char *name,
                                 const char *opts) {
    GemuDevice *d = gemu_device_add(s->core->machine, t, name, NULL, opts && *opts ? opts : NULL);
    if (d)
        *(NesState **)d->priv = s;
    return d;
}

static bool nes_core_build(NesState *s) {
    NesCore *c = s->core = calloc(1, sizeof *c);
    if (!c || !(c->machine = gemu_machine_new(s->cfg->machine_name ? s->cfg->machine_name : "nes")))
        return false;
    /* -M settings: to the parts the XML marks settings="yes" (stage H2;
     * GEMU16: gemu_opts_route()) */
    static const GemuDeviceType *const set_types[] = { &nes_board_type, &nes_ppu_type, &nes_apu_type };
    static char set[3][GEMU_OPTS_ROUTE_LEN], why[512];
    if (!gemu_opts_route(s->cfg->machine_opts, set_types, 3, set, why, sizeof why)) {
        gemu_err("nes: core machine: %s\n", why);
        return false;
    }
    bool ok = (c->board = nes_part_opts(s, &nes_board_type, "board", set[0])) &&
              nes_board_state(s, c->board);
    ok = ok && (c->cpu = nes_part(s, &nes_cpu_type, "cpu")) &&
         mos6502_state_add(c->cpu, "", &s->cpu);
    ok = ok && (c->ppu = nes_part_opts(s, &nes_ppu_type, "ppu", set[1])) &&
         rp2c02_state_add(c->ppu, "", &s->ppu);
    ok = ok && (c->apu = nes_part_opts(s, &nes_apu_type, "apu", set[2])) &&
         apu2a03_state_add(c->apu, "", &s->apu);
    ok = ok && (c->cart = nes_part(s, &nes_cart_type, "cart")) &&
         nes_cart_state_add(c->cart, "", &s->cart);
    if (ok && s->fds_enabled)
        ok = (c->fds = nes_part(s, &nes_fds_type, "fds")) && fds_state_add(c->fds, "", &s->fds);
    if (ok) {
        /* the settings, into the chips */
        s->apu.sweep_enabled = gemu_opt_bool(c->apu, "sweep_registers");
        s->apu.dmc_enabled = gemu_opt_bool(c->apu, "dmc_channel");
        s->apu.frame_irq_enabled = gemu_opt_bool(c->apu, "frame_irq");
        if (!gemu_opt_bool(c->ppu, "odd_frame_skip")) s->ppu.no_odd_skip = true;
        if (s->cfg->is_arcade) s->vs_dip = (uint8_t)gemu_opt_int(c->board, "dips");
        g_nwc_dips = (uint8_t)gemu_opt_int(c->board, "nwc_dips");
    }
    if (!ok) {   /* before init, which clears the reason (a bad setting, say) */
        gemu_err("nes: core machine: %s\n", gemu_machine_error(c->machine)[0]
                ? gemu_machine_error(c->machine) : "a device couldn't be added");
        return false;
    }
    bool inited = gemu_machine_init(c->machine);
    static const GemuExecutorOps exec_ops = { nes_exec_run, nes_exec_elapsed };
    ok = ok && inited && nes_bus_build(s) && nes_lines_build(s) &&
         (c->exec = gemu_executor_new(c->cpu, s->pins.clock_hz, &exec_ops, s)) &&
         nes_screen_build(s)
#if APU2A03_SOUND
         && nes_sound_build(s)
#endif
         ;
    if (!inited || !ok || !gemu_machine_start(c->machine)) {
        gemu_err("nes: core machine: %s\n", gemu_machine_error(c->machine)[0]
                ? gemu_machine_error(c->machine) : "a device couldn't be added");
        return false;
    }
    gemu_monitor_attach_machine(s->monitor, c->machine, "program");
    nes_install_mapper_hooks(s);       /* the PPU onto its space */
    nes_maps_sync(s);
    return true;
}

static void nes_core_free(NesState *s) {
    if (!s->core)
        return;
    gemu_machine_free(s->core->machine);
    free(s->core);
    s->core = NULL;
}

/* (GEMU16) A console nes_core_create() gave up on, before its core. */
static void nes_parts_free(NesState *s) {
    nes_cart_free(&s->cart);
    fds_free(&s->fds);
    rp2c02_free(&s->ppu);
    free(s);
}

NesState *nes_core_create(const MosConfig *cfg) {
    NesState *s = calloc(1, sizeof(*s));
    if (!s) return NULL;

    s->cfg         = cfg;
    s->fds_enabled = cfg->fds_enabled;
    nes_cart_wire(s);

    /* (GEMU16: the PPU's frame, and the Disk System's BIOS and RAM, are
     * blocks of their own) */
    if (!rp2c02_alloc(&s->ppu) || (s->fds_enabled && !fds_alloc(&s->fds))) {
        gemu_err("nes: out of memory\n");
        nes_parts_free(s); return NULL;
    }

    if (s->fds_enabled) {
        /* 8 KB CHR RAM for PPU (needed before HLE boot so CHR files can load) */
        if (!nes_cart_init_chr_ram(&s->cart)) { nes_parts_free(s); return NULL; }

        /* BIOS: use real ROM if provided, otherwise install HLE stub */
        const char *bios_path = NULL;
        for (int i = 0; i < cfg->n_roms; i++) {
            if (cfg->roms[i].addr == 0xE000u) { bios_path = cfg->roms[i].path; break; }
        }
        if (!bios_path && cfg->n_roms > 0)
            bios_path = cfg->roms[0].path;

        if (bios_path) {
            if (!fds_bios_load(&s->fds, bios_path)) { nes_parts_free(s); return NULL; }
        } else {
            fds_hle_build_rom(&s->fds);
            s->fds.hle_mode = true;
        }

        /* the disk's save data and the HLE boot: the front end
         * (nes_fds_disk_inserted) */
        if (cfg->fda_path && !fds_disk_load(&s->fds, cfg->fda_path)) {
            nes_parts_free(s); return NULL;
        }
    } else {
        if (!cfg->cart_path) {
            if (cfg->is_arcade && cfg->n_roms > 0) {
                if (!nes_vs_assemble(s, cfg)) { nes_parts_free(s); return NULL; }
            } else {
                gemu_err("nes: no cartridge specified - use -cartridge FILE.nes\n");
                nes_parts_free(s); return NULL;
            }
        } else {
            if (!nes_cart_insert(s, cfg->cart_path)) { nes_parts_free(s); return NULL; }
        }
    }

    s->region = nes_region_of(cfg);
    nes_clocks_setup(s, cfg->cpu);
    nes_pins_init(&s->pins, s->cpu_hz);
    s->clock_seen = s->pins.clock_hz;

    /* Wire up PPU CHR bus */
    rp2c02_init(&s->ppu, s->region->ppu);
    if (cfg->is_arcade && s->vs_palette_rgb[0])    /* 2C04 palette present */
        s->ppu.alt_palette_rgb = s->vs_palette_rgb;
    s->ppu.chr_read  = nes_cart_chr_read;
    s->ppu.chr_write = nes_cart_chr_write;
    s->ppu.chr_ud    = &s->cart;
    s->ppu.mirror    = s->cart.info.mirror;

    mos6502_init(&s->cpu);
    s->cpu.mem_read        = nes_cpu_read;
    s->cpu.mem_write       = nes_cpu_write;
    s->cpu.mem_ud          = s;
    mos_cpu_apply(&s->cpu, cfg->cpu);
    s->cpu.dummy_cycles = true;   /* page-crossing and branch dummy reads hit registers */
#ifdef GEMU_REALMODE
    /* (GEMU16 real mode: interrupts taken between instructions, as they
     * come - up to an instruction late, which games don't see; sampling
     * them every cycle cost a tenth of the CPU's time) */
    s->cpu.cycle_polling = false;
#else
    s->cpu.cycle_polling = true;  /* interrupts polled on each instruction's penultimate cycle */
#endif

    s->apu.sweep_enabled = true;
    s->apu.dmc_enabled = true;
    s->apu.frame_irq_enabled = true;

    /* APU - only initialise when sound is enabled.  It runs either way
     * (its registers and IRQ), at its output rate either way: without one
     * it would make a sample every cycle (and tick by tick). */
    uint32_t apu_clock = s->cpu_hz;
#if APU2A03_SOUND
    s->apu.clock_pps = (double)apu_clock / (double)APU2A03_SAMPLE_RATE;
#endif
    if (cfg->sound == MOS_SOUND_2A03) {
        if (!apu2a03_init(&s->apu, apu_clock))
            gemu_err("nes: APU audio init failed (continuing silently)\n");
        s->apu.mem_read = nes_cpu_read;
        s->apu.mem_ud   = s;
    }   /* (GEMU16: no MIDI out yet) */
    s->apu.pal = cfg->cpu == MOS_CPU_2A07;   /* after apu2a03_init: the 2A07's tables */
    s->apu.dma_external = true;   /* the DMC's fetches are DMAs that halt the CPU */

    s->monitor = gemu_monitor_create();
    nes_monitor_setup(s);
    nes_install_mapper_hooks(s);
    if (!nes_core_build(s)) {
        nes_core_destroy(s);
        return NULL;
    }
    return s;
}

void nes_core_destroy(NesState *s) {
    nes_core_free(s);
    apu2a03_destroy(&s->apu);
    gemu_monitor_destroy(s->monitor);
    nes_parts_free(s);   /* (GEMU16: the cartridge, the FDS's blocks and disk, the frame) */
}

/* A disk went in (or was there at power-on): the HLE BIOS loads its boot
 * files now. */
void nes_fds_disk_inserted(NesState *s) {
    if (s->fds.hle_mode)
        fds_hle_boot(&s->fds, s->cart.chr);
}

bool nes_insert_cartridge(NesState *s, const char *path) {
    if (!nes_cart_insert(s, path)) return false;
    nes_install_mapper_hooks(s);
    nes_maps_sync(s);
    return true;
}

void nes_eject_cartridge(NesState *s) {
    nes_cart_free(&s->cart);
    nes_maps_sync(s);
    s->cart_path_buf[0] = '\0';
}

#ifdef GEMU_CODESEG
#pragma code_seg(GEMU_CODESEG, "CODE")
#endif

void nes_apply_pins(NesState *s) { nes_pins_apply(s); }

/* Real time: wait until the host catches up with the machine's time (the
 * CPU's cycles at its clock); after a pause or a wait, start over. */
void nes_pace(NesState *s, bool hold) {
    if (hold) gemu_machine_pace_reset(s->core->machine);
    else gemu_machine_pace(s->core->machine, 0);
}

void nes_sync(NesState *s) {
    nes_sync_ppu_to_cpu(s, nes_cycles(s));
    nes_sync_apu_to_cpu(s, nes_cycles(s));
}

void nes_run_frame(NesState *s) {
    NesCore *c = s->core;
    s->ppu.dirty = false;
    c->stopped = false;
    /* a frame's worth at a time, until the PPU has finished one */
    uint32_t cycles = (uint32_t)s->ppu.lines_total * RP2C02_DOTS_PER_LINE *
                      s->dots_den / s->dots_num + 1;
    while (!s->ppu.dirty && !c->stopped)
        gemu_machine_run_until(c->machine, gemu_machine_time(c->machine) +
                               gemu_clocks(s->pins.clock_hz, cycles));
    VS_DEBUG(s, "frame=%llu pc=%04X a=%02X x=%02X y=%02X p=%02X sp=%02X "
                "ctrl=%02X mask=%02X status=%02X chr=%05lX/%05lX nmi=%d irq=%d\n",
             (unsigned long long)s->ppu.frame, s->cpu.PC,
             s->cpu.A, s->cpu.X, s->cpu.Y, s->cpu.P, s->cpu.SP,
             s->ppu.ppuctrl, s->ppu.ppumask, s->ppu.ppustatus,
             (unsigned long)s->cart.chr_off[0], (unsigned long)s->cart.chr_off[4],
             s->cpu.nmi ? 1 : 0, s->cpu.irq ? 1 : 0);
    /* the frame's audio out to the host: the APU's stream, through the mixer */
    nes_sync_apu_to_cpu(s, nes_cycles(s));
#if APU2A03_SOUND
    gemu_mixer_run(s->core->machine);
#endif
}
