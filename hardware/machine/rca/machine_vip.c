#include "vip.h"
#include "cdp1802_dev.h"
#include "cdp1861_dev.h"
#include "cdp1869_dev.h"
#include "input/rca_keyboard.h"
#include "audio/tone.h"
#include "gemu/beeper.h"
#include "gemu/console.h"
#include "gemu/dev/device.h"
#include "gemu/dev/scheduler.h"
#include "gemu/dev/screen.h"
#include "gemu/dev/space.h"
#include "gemu/dev/space_cache.h"
#include "gemu/dev/state.h"
#include "gemu/gemu_display.h"
#include "gemu/memory.h"
#include "gemu/monitor.h"
#include "gemu/screendump.h"
#include "gemu/util.h"
#include <i86.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── The core machine ────────────────────────────────────────────────────────
 * board (vip-board): the 64 KB of memory, the CDP1861's frame, the keys,
 * the tape's position; cpu (cdp1802): the machine's executor at 220,000
 * machine cycles a second; vdc (cdp1861) or vis (cdp1869, with a VP-590).
 * The beeper (-soundhw pcspk) is Q's 250 Hz tone.
 * The bus, "program": the memory, and with a CDP1869 its character RAM
 * ($F400) and page RAM ($F800) over it.  With a CDP1861 it is all memory,
 * so the CPU reads it directly.
 * The board's "screen" is the CDP1861's 64x128 frame, or the CDP1869's
 * 240x216 bitmap.
 *
 * GEMU goes a machine cycle at a time.  Here vip_run() goes from one change
 * of the CPU's inputs to the next: the tape's here, the video chip's in
 * cdp1861_run() / cdp1869_run(). */
typedef struct RcaVipCore {
    GemuMachine   *machine;
    GemuDevice    *board, *cpu, *vdc, *vis, *tone;
    FILE          *wav;         /* wavcapture: GEMU's mixer, a frame at a time */
    uint32_t       wav_samples;
    uint64_t       mix_pos;     /* the next sample to mix */
    bool           mix_synced;
    GemuSpace     *bus;
    GemuSpaceCache cache;
    GemuScreen    *screen;

    GemuBeeper     beeper;
    uint32_t       q_since;     /* the cycle Q went on, or the frame's first */
    unsigned       q_cycles;    /* Q was on for in this frame, before that */
    unsigned       tone_ms;     /* what's left of the tone's first length */
} RcaVipCore;

#define VIP_MCYCLE_HZ CDP1802_MCYCLES_PER_SEC
#define VIP_TONE_HZ   250
#define VIP_TONE_MS   1000u

static const uint32_t vip_vdc_palette[2] = { 0xFF100080UL, 0xFFFFFFFFUL };
static const uint32_t vip_vis_palette[8] = {
    0xFF000000UL, 0xFF00FF00UL, 0xFF0000FFUL, 0xFF00FFFFUL,
    0xFFFF0000UL, 0xFFFFFF00UL, 0xFFFF00FFUL, 0xFFFFFFFFUL,
};

static void vip_cpu_panic(Cdp1802 *cpu, const char *reason, void *ud) {
    (void)ud;
    char state[256];
    gemu_device_describe(((RcaVipState *)ud)->core->cpu, state, sizeof(state));
    gemu_err("gemu-rca: %s at %04X\n%s\n", reason, (uint16_t)(cpu->R[cpu->P] - 1), state);
    gemu_exit(1);
}

/* ── DMA: CDP1861 → vram ─────────────────────────────────────────────────── */

static void vip_dma_out(const uint8_t *data, unsigned n, void *ud) {
    RcaVipState *s = ud;
    unsigned     at = s->vdc->display_addr;

    for (; n; n--, data++, at++) {
        uint8_t *to = &s->vram[at % sizeof s->vram];
        if (*to != *data) {
            *to = *data;
            s->draw_flag = true;
        }
    }
    s->vdc->display_addr = at % sizeof s->vram;
}

/* ── CPU callbacks ───────────────────────────────────────────────────────── */

/* Q: the beeper's gate. */
static void vip_q_out(uint8_t q, void *ud) {
    RcaVipState *s = ud;
    RcaVipCore  *c = s->core;
    uint32_t now = s->cpu->cycle_count;
    if (q && !c->q_since) c->q_since = now ? now : 1;
    if (!q && c->q_since) {
        c->q_cycles += (unsigned)(now - c->q_since);
        c->q_since = 0;
    }
    if (s->vis) s->vis->q = q & 1u;
    if (c->tone) gemu_tone_set_gate(c->tone, q != 0);
}

/* EF2 the front panel, EF3 the tape or the VP-601's data-ready, EF4 a key;
 * the real ones are vip_monitor_rom()'s.  (vip_run() has the tape's.) */
static void vip_key_flags(RcaVipState *s) {
    bool ascii = rca_vip_has_vp601(s->cfg) && s->ascii_key >= 0;
    if (s->real_wiring) {
        if (!s->tape.playing) s->cpu->EF[1] = !s->ef2_down;
        s->cpu->EF[2] = !(s->hold_c && s->key_latch == 0xC) &&
                        (!rca_vip_has_keypad(s->cfg) || !s->keys[s->key_latch]);
        s->cpu->EF[3] = !ascii;
        return;
    }
    s->cpu->EF[1] = !s->ef2_down;
    if (!s->tape.playing) s->cpu->EF[2] = !ascii;
    s->cpu->EF[3] = !ascii && (!rca_vip_has_keypad(s->cfg) || s->key_down < 0);
}

static uint8_t vip_io_in(uint8_t port, void *ud) {
    RcaVipState *s = ud;
    if (port == 1) {
        /*
         * IN 1 on the COSMAC VIP: the SC lines from the 1802 assert the CDP1861
         * display-enable pin.  The instruction simultaneously reads the hex keypad
         * value off the bus (0x0-0xF, or 0xFF if no key is pressed).
         */
        if (s->vdc && !s->vdc->display_on) {
            cdp1861_set_display(s->vdc, true);
            cdp1802_yield(s->cpu);
        }
        if (!rca_vip_has_keypad(s->cfg))
            return 0xFF;
        return (s->key_down >= 0) ? (uint8_t)s->key_down : 0xFF;
    }
    if (port == 3 && rca_vip_has_vp601(s->cfg) && s->ascii_key >= 0) {
        /* IN 3: ASCII keyboard (for BASIC/text programs).
         * EF4 is the active-low strobe; reading the port consumes the key. */
        uint8_t key = (uint8_t)s->ascii_key;
        s->ascii_key = -1;
        vip_key_flags(s);
        return key;
    }
    return 0xFF;
}

static void vip_map(RcaVipState *s);

static void vip_io_out(uint8_t port, uint8_t val, void *ud) {
    RcaVipState *s = ud;
    if (s->real_wiring && port == 2) {
        s->key_latch = val & 0x0Fu;
        vip_key_flags(s);
    }
    if (s->boot && port == 4) {
        s->boot = false;
        vip_map(s);
    }
    if (port == 1) {
        /* OUT 1 on the COSMAC VIP disables the CDP1861 display. */
        if (s->vdc) {
            cdp1861_set_display(s->vdc, false);
            cdp1802_yield(s->cpu);
        }
    } else if (s->vis && port >= 3) {
        cdp1869_out(s->vis, port, s->cpu->memory_addr, val);
    }
}

/* (With a CDP1869.  Below its RAM the bus is all memory: straight there.) */
#define VIS_RAM_BASE 0xF400u
static uint8_t vip_bus_read(uint16_t addr, void *ud) {
    if (addr < VIS_RAM_BASE) return ((RcaVipState *)ud)->mem[addr];
    return gemu_space_cache_read8(&((RcaVipState *)ud)->core->cache, addr);
}
static void vip_bus_write(uint16_t addr, uint8_t val, void *ud) {
    if (addr < VIS_RAM_BASE) { ((RcaVipState *)ud)->mem[addr] = val; return; }
    gemu_space_cache_write8(&((RcaVipState *)ud)->core->cache, addr, val);
}
/* After a reset, until OUT 4: the ROM everywhere. */
static uint8_t vip_boot_read(uint16_t addr, void *ud) {
    return ((RcaVipState *)ud)->mem[0x8000u | (addr & 0x1FFu)];
}
static void vip_boot_write(uint16_t addr, uint8_t val, void *ud) {
    (void)addr; (void)val; (void)ud;
}

/* What the CPU reads and writes: the VIS's RAM is on the bus; without one
 * it's all plain memory. */
static void vip_map(RcaVipState *s) {
    s->cpu->mem_read  = s->boot ? vip_boot_read  : s->vis ? vip_bus_read  : NULL;
    s->cpu->mem_write = s->boot ? vip_boot_write : s->vis ? vip_bus_write : NULL;
}

static uint8_t vis_char_r(void *ud, uint32_t off) {
    return cdp1869_char_read(((RcaVipState *)ud)->vis, (uint16_t)off);
}
static void vis_char_w(void *ud, uint32_t off, uint8_t v) {
    cdp1869_char_write(((RcaVipState *)ud)->vis, (uint16_t)off, v);
}
static uint8_t vis_page_r(void *ud, uint32_t off) {
    return cdp1869_page_read(((RcaVipState *)ud)->vis, (uint16_t)off);
}
static void vis_page_w(void *ud, uint32_t off, uint8_t v) {
    cdp1869_page_write(((RcaVipState *)ud)->vis, (uint16_t)off, v);
}
static const GemuHandlers vis_char_handlers = { .r8 = vis_char_r, .w8 = vis_char_w };
static const GemuHandlers vis_page_handlers = { .r8 = vis_page_r, .w8 = vis_page_w };

/* The executor's run: as far as the tape's next change. */
static unsigned vip_run_span(RcaVipState *s, unsigned n) {
    vip_key_flags(s);
    if (s->tape.playing) {
        uint8_t level = (uint8_t)vip_tape_ef3(&s->tape, s->cpu->cycle_count);
        if (s->real_wiring) s->cpu->EF[1] = level && !s->ef2_down;
        else                s->cpu->EF[2] = level;
        uint32_t k = s->tape.playing ? s->tape.next_toggle - s->cpu->cycle_count : 1;
        if (k < n) n = (unsigned)k;
    }
    return s->vdc ? cdp1861_run(s->vdc, s->cpu, n) : cdp1869_run(s->vis, s->cpu, n);
}

/* With breakpoints, a machine cycle at a time, as GEMU's always goes, to
 * stop before an instruction at one. */
static unsigned vip_run(void *ud, unsigned n) {
    RcaVipState *s = ud;
    if (!gemu_monitor_has_exec_breakpoints(s->monitor))
        return vip_run_span(s, n);
    unsigned done = 0;
    while (done < n) {
        if (s->cpu->state == CDP1802_S_FETCH &&
            gemu_monitor_check_exec(s->monitor, s->cpu->R[s->cpu->P])) {
            gemu_machine_stop(s->core->machine);
            break;
        }
        done += vip_run_span(s, 1);
    }
    return done;
}

/* The monitor's step: to the next instruction's fetch. */
static void vip_step_instruction(RcaVipState *s) {
    uint32_t start = s->cpu->insn_count;
    for (int i = 0; i < 1024 && s->cpu->insn_count == start; i++)
        vip_run_span(s, 1);
}

/* ── Where a program starts ──────────────────────────────────────────────── */

static bool vip_fpb_basic_loaded(const RcaVipState *s) {
    static const char marker[] = "BASIC-REL V2.2";
    return memcmp(&s->mem[0x1025], marker, sizeof(marker) - 1) == 0;
}

/* The VIP's monitor: a program for the ROM at 8000h that starts by loading
 * its page into a register's high byte (LDI 80h, PHI Rn), to leave the
 * addresses the reset put it at, and soon gives those back to the RAM
 * (OUT 4).  With it the board works as the real one:
 *   - after a reset the ROM is read at 0000h too, until OUT 4, and the CPU
 *     starts there.  With nothing but the monitor's C key held it goes on
 *     to the program in RAM at 0000h; with none there, C is held for it;
 *   - OUT 2 picks a key of the hex keypad, EF3 says whether it's held; EF2
 *     is the tape, EF4 the VP-601 alone;
 *   - the CDP1861 doesn't interrupt while the display is off.
 * Not when something says where to start instead: -start, or floating-point
 * BASIC. */
static bool vip_monitor_rom(const RcaVipState *s) {
    const RcaConfig *cfg = s->cfg;
    const uint8_t *rom = &s->mem[0x8000];
    return rom[0] == 0xF8 && rom[1] == 0x80 && (rom[2] & 0xF0) == 0xB0 &&
           memchr(rom, 0x64, 16) && !vip_fpb_basic_loaded(s) &&
           (!cfg->has_start_addr || cfg->start_addr == 0x8000);
}

static bool vip_start_addr(const RcaVipState *s, uint16_t *addr) {
    if (s->cfg->has_start_addr) {
        *addr = s->cfg->start_addr;
        return true;
    }
    if (vip_fpb_basic_loaded(s)) {
        *addr = 0x1000;
        return true;
    }
    return false;
}

static void vip_apply_start_addr(RcaVipState *s) {
    uint16_t addr;
    if (s->real_wiring) {       /* the CPU's own reset: R0 = 0000h */
        s->boot = true;
        s->key_latch = 0;
        vip_map(s);
        return;
    }
    if (!vip_start_addr(s, &addr))
        return;

    s->cpu->X = 0;
    s->cpu->P = 0;
    s->cpu->R[0] = addr;
    s->cpu->state = CDP1802_S_FETCH;
    s->cpu->exec_left = 0;
    s->cpu->idle = false;
    s->cpu->init_pending = false;
}

static bool vip_load_roms(RcaVipState *s, bool say) {
    GemuMemory tmp;
    tmp.data = s->mem;
    tmp.size = VIP_MEM_SIZE;
    for (int i = 0; i < s->cfg->n_roms; i++) {
        const RcaRomLoad *r = &s->cfg->roms[i];
        uint32_t len = 0;
        if (!gemu_mem_load_file(&tmp, r->addr, r->path, &len)) {
            if (say) gemu_err("gemu-rca: failed to load '%s'\n", r->path);
            return false;
        }
        if (say) {
            gemu_log("gemu-rca: %lu bytes @ 0x%04lX  <- %s\n",
                     (unsigned long)len, (unsigned long)r->addr, r->path);
            gemu_monitor_register_rom(s->monitor, r->addr, len, r->path);
        }
    }
    return true;
}

/* ── The board ───────────────────────────────────────────────────────────── */

static void vip_board_describe(GemuDevice *d, char *buf, size_t len) {
    const RcaVipState *s = *(RcaVipState **)d->priv;
    snprintf(buf, len, "%s%s, keyboard %s; key %d, ASCII key %d%s; tape %s",
             s->vis ? "VP-590 colour (CDP1869)" : "CDP1861",
             s->real_wiring ? (s->boot ? ", monitor ROM (reset)" : ", monitor ROM") : "",
             rca_vip_keyboard_name(s->cfg->keyboard),
             s->key_down, s->ascii_key, s->ef2_down ? ", EF2 held" : "",
             s->tape.n_bits ? (s->tape.playing ? "playing" : "stopped") : "none");
}

/* After a load: the mapping again, and the mixer goes on from the loaded
 * moment (GEMU's gemu_streams_after_load). */
static void vip_board_post_load(GemuDevice *d) {
    RcaVipState *s = *(RcaVipState **)d->priv;
    vip_map(s);
    s->core->mix_synced = true;
    s->core->mix_pos = gemu_cycles_in((uint32_t)GEMU_TONE_RATE, gemu_now(d->machine));
}

static const GemuDeviceType vip_board_type = {
    .name = "vip-board", .desc = "COSMAC VIP board (memory, keypad, tape)",
    .size = sizeof(RcaVipState *), .describe = vip_board_describe,
    .post_load = vip_board_post_load,
};

/* The memory in a save state: the pages that aren't all zero (a whole state
 * has to fit a segment, and most programs use a few KB). */
static bool page_used(const uint8_t *p) {
    for (unsigned i = 0; i < 256; i++)
        if (p[i]) return true;
    return false;
}
static void mem_save(void *ud, GemuStateWriter *w) {
    const uint8_t *mem = ((RcaVipState *)ud)->mem;
    uint8_t map[32];
    memset(map, 0, sizeof map);
    for (unsigned p = 0; p < 256; p++)
        if (page_used(mem + (p << 8))) map[p >> 3] |= 1u << (p & 7);
    gemu_state_write(w, map, sizeof map);
    for (unsigned p = 0; p < 256; p++)
        if (map[p >> 3] >> (p & 7) & 1) gemu_state_write(w, mem + (p << 8), 256);
}
static bool mem_check(void *ud, GemuStateReader *r) {
    uint8_t map[32];
    uint32_t n = 0;
    (void)ud;
    if (!gemu_state_read(r, map, sizeof map)) return false;
    for (unsigned p = 0; p < 256; p++) n += map[p >> 3] >> (p & 7) & 1;
    return gemu_state_left(r) == n * 256;
}
static bool mem_load(void *ud, GemuStateReader *r) {
    uint8_t *mem = ((RcaVipState *)ud)->mem, map[32];
    if (!gemu_state_read(r, map, sizeof map)) return false;
    for (unsigned p = 0; p < 256; p++) {
        if (!(map[p >> 3] >> (p & 7) & 1)) memset(mem + (p << 8), 0, 256);
        else if (!gemu_state_read(r, mem + (p << 8), 256)) return false;
    }
    return true;
}

/* The board's state: the memory, the CDP1861's frame, the pending ASCII
 * key, the tape's position.  Not saved: the host's keys (keys, key_down,
 * ef2_down: set from the input each frame), the tape's bytes (media). */
static bool vip_board_state(RcaVipState *s, GemuDevice *d) {
    return gemu_state_add_custom(d, "mem", mem_save, mem_check, mem_load, s) &&
           GEMU_STATE_MEMBER(d, "", s, vram) &&
           GEMU_STATE_MEMBER(d, "", s, ascii_key) &&
           (!s->real_wiring || (GEMU_STATE_MEMBER(d, "", s, boot) &&
                                GEMU_STATE_MEMBER(d, "", s, key_latch))) &&
           GEMU_STATE_MEMBER(d, "tape.", &s->tape, bit_pos) &&
           GEMU_STATE_MEMBER(d, "tape.", &s->tape, phase) &&
           GEMU_STATE_MEMBER(d, "tape.", &s->tape, ef3) &&
           GEMU_STATE_MEMBER(d, "tape.", &s->tape, next_toggle) &&
           GEMU_STATE_MEMBER(d, "tape.", &s->tape, playing);
}

static void vip_screen_update(void *ud, GemuBitmap *bmp, const GemuRect *clip) {
    RcaVipState *s = ud;
    if (s->vis) {
        cdp1869_render(s->vis, bmp->pix);
        return;
    }
    const uint8_t *from = &s->vram[clip->y0 * CDP1861_BYTES_PER_LINE];
    uint8_t *to = &bmp->pix[clip->y0 * CDP1861_DISPLAY_W];
    for (int n = (clip->y1 - clip->y0) * CDP1861_BYTES_PER_LINE; n; n--) {
        uint8_t b = *from++;
        for (int i = 0; i < 8; i++, b <<= 1) *to++ = b >> 7;
    }
}

static bool vip_core_build(RcaVipState *s) {
    const RcaConfig *cfg = s->cfg;
    RcaVipCore *c = s->core = calloc(1, sizeof *c);
    if (!c || !(c->machine = gemu_machine_new("vip"))) {
        gemu_err("gemu-rca: out of memory\n");
        return false;
    }
    bool vis = cfg->vga == RCA_VGA_CDP1869;
    bool ok = (c->board = gemu_device_add(c->machine, &vip_board_type, "board", NULL, NULL)) != NULL &&
              (c->cpu = gemu_device_add(c->machine, &gemu_cdp1802_type, "cpu", NULL, NULL)) != NULL;
    if (ok && !vis) ok = (c->vdc = gemu_device_add(c->machine, &gemu_cdp1861_type, "vdc", NULL, NULL)) != NULL;
    if (ok && vis)  ok = (c->vis = gemu_device_add(c->machine, &gemu_cdp1869_type, "vis", NULL, NULL)) != NULL;
    if (ok && cfg->sound_hw == RCA_SOUND_PCSPK)
        ok = (c->tone = gemu_device_add(c->machine, &gemu_tone_type, "tone", NULL, "freq=250")) != NULL;
    if (ok) {
        *(RcaVipState **)c->board->priv = s;
        ok = vip_board_state(s, c->board) && gemu_machine_init(c->machine);
    }
    if (ok) {
        s->cpu = gemu_cdp1802(c->cpu);
        s->vdc = c->vdc ? gemu_cdp1861(c->vdc) : NULL;
        s->vis = c->vis ? gemu_cdp1869(c->vis) : NULL;
        Cdp1802 *cpu = s->cpu;
        cpu->mem      = s->mem;
        cpu->q_out    = vip_q_out;
        cpu->io_in    = vip_io_in;
        cpu->io_out   = vip_io_out;
        if (!vis) {
            cpu->dma_out   = vip_dma_out;
            s->vdc->int_with_display = s->real_wiring;
        }
        vip_map(s);
        cpu->io_ud    = cpu->dma_ud = cpu->panic_ud = s;
        cpu->panic    = vip_cpu_panic;
        ok = (c->bus = gemu_space_new(c->machine, "program", 16, 8, GEMU_BIG_ENDIAN)) != NULL &&
             gemu_space_map_ram(c->bus, 0, VIP_MEM_SIZE, s->mem, 0, 0) != NULL &&
             (!vis || (gemu_space_map(c->bus, VIS_RAM_BASE, 0x400, &vis_char_handlers, s, 1, 0) != NULL &&
                       gemu_space_map(c->bus, 0xF800, 0x800, &vis_page_handlers, s, 1, 0) != NULL)) &&
             gemu_cdp1802_exec(c->cpu, VIP_MCYCLE_HZ, vip_run, s) != NULL &&
             (c->screen = gemu_screen_new(c->board, "screen")) != NULL &&
             gemu_screen_set_size(c->screen, vis ? CDP1869_VISIBLE_W : CDP1861_DISPLAY_W,
                                  vis ? CDP1869_VISIBLE_H : CDP1861_DISPLAY_H);
    }
    if (ok) {
        c->cache.space = c->bus;
        gemu_screen_set_update(c->screen, vip_screen_update, s);
        if (vis) gemu_screen_set_palette(c->screen, vip_vis_palette, 8);
        else     gemu_screen_set_palette(c->screen, vip_vdc_palette, 2);
        ok = gemu_machine_start(c->machine);
    }
    if (!ok)
        gemu_err("gemu-rca: core machine: %s\n", gemu_machine_error(c->machine)[0]
                 ? gemu_machine_error(c->machine) : "a device couldn't be added");
    else
        gemu_monitor_attach_machine(s->monitor, c->machine, "program");
    return ok;
}

/* ── The monitor ─────────────────────────────────────────────────────────────
 * x / peek / poke / memsave see the CPU's memory (with a CDP1869 its page
 * RAM at F800h; its character RAM can't be read without side effects);
 * pokes are the CPU's writes.  info cpu, screendump (the picture in black
 * and white, as GEMU's), the tape drive, the keypad's and the keyboard's
 * sockets. */

static bool vip_mon_read(void *ud, uint64_t addr, uint8_t *val) {
    RcaVipState *s = ud;
    if (addr > 0xffffu) return false;
    if (s->vis) {
        if (addr >= 0xf400 && addr <= 0xf7ff)
            return false;
        if (addr >= 0xf800) {
            *val = cdp1869_page_read(s->vis, (uint16_t)(addr - 0xf800));
            return true;
        }
    }
    *val = s->mem[(uint16_t)addr];
    return true;
}

static bool vip_mon_write(void *ud, uint64_t addr, uint8_t val) {
    RcaVipState *s = ud;
    if (addr > 0xffffu) return false;
    gemu_space_write8(s->core->bus, (uint16_t)addr, val);     /* same as a CPU write */
    s->draw_flag = true;
    return true;
}

static void vip_mon_cpu_state(void *ud, char *buf, size_t len) {
    cdp1802_format_state(((const RcaVipState *)ud)->cpu, buf, len);
}

static bool vip_screendump(void *ud, const char *path) {
    RcaVipState *s = ud;
    const GemuBitmap *b = gemu_screen_render(s->core->screen);
    return gemu_screendump_mono(path, b->pix, b->width, b->height);
}

static GemuMediaResult vip_media_change_tape(void *ud, const char *arg, char *err, size_t err_len) {
    RcaVipState *s = ud;
    if (!arg || !arg[0]) {
        snprintf(err, err_len, "missing tape path");
        return GEMU_MEDIA_ERR;
    }
    uint16_t addr = 0x0000;
    const char *file = arg;
    const char *colon = strchr(arg, ':');
    if (colon && colon != arg && colon - arg != 1) {     /* (C:\..., a drive) */
        char addr_buf[32];
        size_t alen = (size_t)(colon - arg);
        if (alen < sizeof(addr_buf)) {
            memcpy(addr_buf, arg, alen);
            addr_buf[alen] = 0;
            addr = (uint16_t)strtoul(addr_buf, NULL, 0);
            file = colon + 1;
        }
    }
    if (!vip_tape_load(&s->tape, file, addr, s->cpu->cycle_count)) {
        snprintf(err, err_len, "failed to load tape '%s'", file);
        return GEMU_MEDIA_ERR;
    }
    return GEMU_MEDIA_OK;
}

static GemuMediaResult vip_media_eject_tape(void *ud, char *err, size_t err_len) {
    (void)err; (void)err_len;
    vip_tape_eject(&((RcaVipState *)ud)->tape);
    gemu_log("tape: ejected\n");
    return GEMU_MEDIA_OK;
}

static void vip_media_status_tape(void *ud, char *buf, size_t buf_len) {
    const RcaVipState *s = ud;
    if (s->tape.path[0])
        snprintf(buf, buf_len, "%s%s", s->tape.path, s->tape.playing ? " (playing)" : "");
    else
        snprintf(buf, buf_len, "empty");
}

/* wavcapture: what GEMU's mixer records, 44.1 kHz mono - the tone's
 * stream, or silence without one - written at the end of each frame. */
static void vip_put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static bool vip_wav_header(FILE *f, uint32_t samples) {
    static const uint8_t fmt[44] = {
        'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0,
        1, 0, 1, 0, 0x44, 0xAC, 0, 0, 0x88, 0x58, 0x01, 0, 2, 0, 16, 0, 'd', 'a', 't', 'a', 0, 0, 0, 0 };
    uint8_t h[44];
    memcpy(h, fmt, sizeof h);
    vip_put32(h + 4, 36 + samples * 2);
    vip_put32(h + 40, samples * 2);
    return fwrite(h, 1, sizeof h, f) == sizeof h;
}

/* The frame's sound into the recording (GEMU's gemu_mixer_run: its first
 * run, time going back or a second's gap start again from now). */
static void vip_mix(RcaVipState *s) {
    RcaVipCore *c = s->core;
    const int16_t *kept = NULL;
    unsigned n_kept = 0;
    if (c->tone) {
        gemu_tone_sync(c->tone);
        kept = gemu_tone_take(c->tone, &n_kept);
    }
    uint64_t target = gemu_cycles_in((uint32_t)GEMU_TONE_RATE, gemu_now(c->machine));
    if (!c->mix_synced || target < c->mix_pos || target - c->mix_pos > GEMU_TONE_RATE) {
        c->mix_pos = target;
        c->mix_synced = true;
        return;
    }
    uint32_t n = (uint32_t)(target - c->mix_pos);
    c->mix_pos = target;
    if (!c->wav) return;
    static uint8_t buf[512];
    unsigned k = 0;
    for (uint32_t i = 0; i < n; i++) {
        int v = i < n_kept ? kept[i] : n_kept ? kept[n_kept - 1] : 0;   /* past the end: held */
        buf[k++] = (uint8_t)v;
        buf[k++] = (uint8_t)((unsigned)v >> 8);
        if (k == sizeof buf || i + 1 == n) {
            fwrite(buf, 1, k, c->wav);
            k = 0;
        }
    }
    c->wav_samples += n;
}

static bool vip_wav_running(void *ud) {
    const RcaVipState *s = ud;
    return s->core && s->core->wav;
}

static bool vip_wav_start(void *ud, const char *path) {
    RcaVipState *s = ud;
    RcaVipCore *c = s->core;
    if (!c || c->wav || !(c->wav = fopen(path, "wb"))) return false;
    vip_wav_header(c->wav, 0);
    c->wav_samples = 0;
    if (c->tone) gemu_tone_keep(c->tone, true);
    return true;
}

static bool vip_wav_stop(void *ud) {
    RcaVipState *s = ud;
    RcaVipCore *c = s->core;
    if (!vip_wav_running(s)) return false;
    if (c->tone) gemu_tone_keep(c->tone, false);
    bool ok = fseek(c->wav, 0, SEEK_SET) == 0 && vip_wav_header(c->wav, c->wav_samples);
    ok = fclose(c->wav) == 0 && ok;
    c->wav = NULL;
    return ok;
}

static void vip_monitor_create(RcaVipState *s) {
    GemuMonitor *mon = s->monitor = gemu_monitor_create();
    if (!mon) return;
    gemu_monitor_set_screendump_cb(mon, vip_screendump, s);
    GemuMonMemory mem;
    memset(&mem, 0, sizeof(mem));
    mem.read = vip_mon_read;
    mem.write = vip_mon_write;
    mem.ud = s;
    mem.addr_bits = 16;
    mem.big_endian = true;
    gemu_monitor_set_memory(mon, &mem);
    gemu_monitor_set_cpu_state_cb(mon, vip_mon_cpu_state, s);
    GemuMediaDevice tape;
    memset(&tape, 0, sizeof(tape));
    tape.name   = "tape";
    tape.kind   = "tape";
    tape.ud     = s;
    tape.change = vip_media_change_tape;
    tape.eject  = vip_media_eject_tape;
    tape.status = vip_media_status_tape;
    if (s->cfg->tape_path) snprintf(tape.file, sizeof(tape.file), "%s", s->cfg->tape_path);
    gemu_monitor_register_media(mon, &tape);
    GemuMonWav wav;
    wav.start = vip_wav_start;
    wav.stop = vip_wav_stop;
    wav.running = vip_wav_running;
    wav.ud = s;
    gemu_monitor_set_wav(mon, &wav);
}

/* ── Machine lifecycle ───────────────────────────────────────────────────── */

static void vip_sockets_register(RcaVipState *s);

RcaVipState *rca_vip_create(RcaConfig *cfg) {
    RcaVipState *s = calloc(1, sizeof(*s));
    if (!s) return NULL;

    s->cfg = cfg;
    s->key_down = -1;
    s->ascii_key = -1;
    s->draw_flag = true;
    vip_tape_init(&s->tape);

    /* (the CPU's addresses are offsets into it) */
    s->mem = halloc((long)VIP_MEM_SIZE, 1);
    if (!s->mem || FP_OFF(s->mem)) {
        gemu_err("gemu-rca: out of memory\n");
        rca_vip_destroy(s);
        return NULL;
    }
    for (unsigned p = 0; p < 256; p++) memset(s->mem + (p << 8), 0, 256);

    vip_monitor_create(s);
    bool ok = s->monitor && vip_load_roms(s, true);
    if (ok && (s->real_wiring = vip_monitor_rom(s)) == true)     /* decides what the core machine has */
        gemu_log("gemu-rca: monitor ROM at 0x8000: reset, keypad and tape wired as on the VIP\n");
    if (!ok || !vip_core_build(s) ||
        (cfg->tape_path && !vip_tape_load(&s->tape, cfg->tape_path, cfg->tape_addr, 0))) {
        rca_vip_destroy(s);
        return NULL;
    }
    vip_apply_start_addr(s);
    vip_sockets_register(s);
    return s;
}

static void rca_vip_reset(RcaVipState *s) {
    cdp1802_reset(s->cpu);
    if (s->vdc) cdp1861_reset(s->vdc);
    if (s->vis) cdp1869_reset(s->vis);
    if (s->core->tone) gemu_tone_set_gate(s->core->tone, false);
    memset(s->vram, 0, sizeof(s->vram));
    s->draw_flag = true;
    s->key_down  = -1;
    s->ascii_key = -1;
    s->ef2_down  = false;
    memset(s->keys, 0, sizeof(s->keys));
    vip_tape_rewind(&s->tape, s->cpu->cycle_count);
    vip_load_roms(s, false);
    vip_apply_start_addr(s);
}

void rca_vip_destroy(RcaVipState *s) {
    if (!s) return;
    if (s->core) {
        gemu_beeper_off(&s->core->beeper);
        vip_wav_stop(s);
        if (s->core->machine) gemu_machine_free(s->core->machine);
        free(s->core);
    }
    vip_tape_destroy(&s->tape);
    gemu_monitor_destroy(s->monitor);
    if (s->mem) hfree(s->mem);
    free(s);
}

/* ── A frame ─────────────────────────────────────────────────────────────── */

/* The frame's sound: a tone if Q was on for half of it or more.  (GEMU's
 * starts and stops on the sample; this can't be streamed, see
 * gemu/tone_out.h.)  Nobody knows how long Q will stay on: the beeper hears
 * of a second, and then of a little more each frame. */
static void vip_sound(RcaVipState *s, unsigned frame) {
    RcaVipCore *c = s->core;
    uint32_t now = s->cpu->cycle_count;
    if (c->q_since) {
        c->q_cycles += (unsigned)(now - c->q_since);
        c->q_since = now ? now : 1;
    }
    bool on = c->q_cycles >= frame / 2;
    c->q_cycles = 0;
    if (s->cfg->sound_hw != RCA_SOUND_PCSPK) return;
    unsigned ms = (unsigned)(frame * 1000UL / VIP_MCYCLE_HZ);
    if (!on || !c->beeper.sounding)    c->tone_ms = VIP_TONE_MS;
    else if (c->tone_ms > 200u + ms)   c->tone_ms -= ms;
    gemu_beeper_frame(&c->beeper, "gemu-rca", VIP_TONE_HZ, on ? c->tone_ms : 0);
}

/* One frame (the CDP1861's 262 lines, or the CDP1869's 312, of 14 machine
 * cycles): the key held now, the machine run for the frame's time. */
static void vip_frame(RcaVipState *s) {
    RcaVipCore *c = s->core;
    s->key_down = -1;
    if (rca_vip_has_keypad(s->cfg))
        for (int k = 0; k < 16; k++) if (s->keys[k]) { s->key_down = k; break; }
    s->hold_c = s->boot && !s->mem[0];
    unsigned n = s->vis ? CDP1869_MCYCLES_PER_FRAME : CDP1861_MCYCLES_PER_FRAME;
    gemu_machine_run_until(c->machine, gemu_machine_time(c->machine) + gemu_clocks(VIP_MCYCLE_HZ, n));
    vip_sound(s, n);
    vip_mix(s);
    gemu_screen_frame_begin(c->screen);
}

/* ── VIP action table ────────────────────────────────────────────────────── */
/*
 * Bits 0-15: hex keypad keys 0-F
 * Bit 16: EF2 (active-high; mapped to Tab)
 * Default key layout matches CHIP-8 convention.
 */
static const GemuActionDef vip_actions[] = {
    { "EF2", GEMU_ACTION(16), "Tab" },
    { "0",   GEMU_ACTION(0),  "x"   }, { "1",   GEMU_ACTION(1),  "1"   },
    { "2",   GEMU_ACTION(2),  "2"   }, { "3",   GEMU_ACTION(3),  "3"   },
    { "4",   GEMU_ACTION(4),  "q"   }, { "5",   GEMU_ACTION(5),  "w"   },
    { "6",   GEMU_ACTION(6),  "e"   }, { "7",   GEMU_ACTION(7),  "a"   },
    { "8",   GEMU_ACTION(8),  "s"   }, { "9",   GEMU_ACTION(9),  "d"   },
    { "A",   GEMU_ACTION(10), "z"   }, { "B",   GEMU_ACTION(11), "c"   },
    { "C",   GEMU_ACTION(12), "4"   }, { "D",   GEMU_ACTION(13), "r"   },
    { "E",   GEMU_ACTION(14), "f"   }, { "F",   GEMU_ACTION(15), "v"   },
};
#define VIP_N_ACTIONS ((int)(sizeof(vip_actions)/sizeof(vip_actions[0])))

/* The window's actions for what's plugged in, all in [rca-vip]: the front
 * panel's EF2, then the keypad's on a page named as its device (Input > Hex
 * keypad > Controls...).  Sets in's actions, n_actions, ini_section, pages
 * and n_pages. */
static void vip_input_cfg(const RcaConfig *cfg, GemuDisplayConfig *in) {
    static const GemuInputPage pages[] = { { "front-panel", 1 }, { "vip-keypad", 16 } };
    bool keypad = rca_vip_has_keypad(cfg);
    in->actions     = vip_actions;
    in->n_actions   = keypad ? VIP_N_ACTIONS : 1;
    in->ini_section = "rca-vip";
    in->pages       = pages;
    in->n_pages     = keypad ? 2 : 1;
}

static void vip_input(RcaVipState *s, GemuDisplay *display, uint32_t held) {
    s->ef2_down = (held >> 16) & 1;

    /* VP-601 ASCII keyboard: drain raw key queue */
    uint32_t raw;
    while ((raw = gemu_display_pop_raw_key(display)) != 0) {
        int ascii = (int)raw;
        if (!rca_vip_has_vp601(s->cfg)) continue;
        if (ascii >= 'a' && ascii <= 'z') ascii -= 32;  /* uppercase */
        if (ascii == 0x7f) ascii = '\b';                /* Del → BS  */
        if ((ascii >= 0x20 && ascii <= 0x7e) ||
            ascii == '\r' || ascii == '\b' || ascii == 0x1B)
            s->ascii_key = ascii;
    }

    if (rca_vip_has_keypad(s->cfg))
        for (int k = 0; k < 16; k++)
            s->keys[k] = (uint8_t)(held >> k & 1);
}

/* ── Input ports: device_add / device_del and Input > Hex keypad / ASCII
 * keyboard.  The hex keypad and the VP-601 ASCII keyboard each have their
 * own socket; the machine reads cfg->keyboard as it goes
 * (rca_vip_has_keypad/_vp601). */

enum { VIP_SOCKET_KEYPAD, VIP_SOCKET_KEYBOARD };

static bool vip_socket_plug(void *ud, int socket, const char *driver, char *err, size_t err_len) {
    RcaVipState *s = ud;
    bool keypad = rca_vip_has_keypad(s->cfg), vp601 = rca_vip_has_vp601(s->cfg);
    (void)err; (void)err_len;
    if (socket == VIP_SOCKET_KEYPAD) keypad = driver != NULL;
    else                             vp601  = driver != NULL;
    s->cfg->keyboard = keypad && vp601 ? RCA_KEYBOARD_BOTH
                     : keypad          ? RCA_KEYBOARD_KEYPAD
                     : vp601           ? RCA_KEYBOARD_VP601 : RCA_KEYBOARD_NONE;
    memset(s->keys, 0, sizeof s->keys);    /* nothing held on what came out */
    s->key_down = -1;
    s->ascii_key = -1;
    if (s->display) {
        GemuDisplayConfig in;
        memset(&in, 0, sizeof(in));
        vip_input_cfg(s->cfg, &in);
        gemu_display_set_input(s->display, &in);
    }
    return true;
}

static void vip_sockets_register(RcaVipState *s) {
    static const GemuDevDesc keypads[] = {
        { "vip-keypad", "COSMAC VIP 16-key hexadecimal keypad" }, { NULL, NULL } };
    static const GemuDevDesc keyboards[] = {
        { "vp601", "RCA COSMAC VIP VP601 ASCII/QWERTY keyboard" }, { NULL, NULL } };
    GemuInputPort port;
    memset(&port, 0, sizeof(port));
    port.name = "keypad";
    port.label = "Hex keypad";
    port.drivers = keypads;
    port.ud = s;
    port.arg = VIP_SOCKET_KEYPAD;
    port.plug = vip_socket_plug;
    strcpy(port.driver, rca_vip_has_keypad(s->cfg) ? "vip-keypad" : "");
    gemu_monitor_register_input_port(s->monitor, &port);
    port.name = "keyboard";
    port.label = "ASCII keyboard";
    port.drivers = keyboards;
    port.arg = VIP_SOCKET_KEYBOARD;
    strcpy(port.driver, rca_vip_has_vp601(s->cfg) ? "vp601" : "");
    gemu_monitor_register_input_port(s->monitor, &port);
}

/* ── Run loop ─────────────────────────────────────────────────────────────── */

/* The board's screen to the window, if it has changed since the last time. */
static void vip_present(RcaVipState *s, GemuDisplay *display) {
    if (s->vis ? !s->vis->dirty : !s->draw_flag) return;
    s->draw_flag = false;
    const GemuBitmap *b = gemu_screen_render(s->core->screen);
    gemu_display_render_indexed(display, b->pix, b->pal, b->mask, b->width, b->height);
}

/* The monitor's commands for the run loop; true: quit. */
static bool vip_monitor_poll(RcaVipState *s) {
    GemuMonCmd cmd;
    while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
        if (cmd == GEMU_MON_QUIT) {
            if (!s->cfg->no_shutdown) return true;
            gemu_monitor_shutdown_or_pause(s->monitor, true);
        } else if (cmd == GEMU_MON_RESET) {
            rca_vip_reset(s);
        } else if (cmd == GEMU_MON_STEP) {
            uint32_t n = gemu_monitor_step_count(s->monitor);
            for (uint32_t i = 0; i < n; i++) vip_step_instruction(s);
        }
    }
    return false;
}

void rca_machine_run(RcaVipState *s) {
    GemuDisplayConfig dc;
    memset(&dc, 0, sizeof(dc));
    dc.fb_width    = s->vis ? CDP1869_VISIBLE_W : CDP1861_DISPLAY_W;
    dc.fb_height   = s->vis ? CDP1869_VISIBLE_H : CDP1861_DISPLAY_H;
    dc.scale       = s->cfg->display_scale;
    vip_input_cfg(s->cfg, &dc);
    GemuDisplay *display = gemu_display_create(s->cfg->display_type, &dc);
    if (!display) {
        gemu_err("gemu-rca: failed to create display\n");
        return;
    }
    s->display = display;
    gemu_display_set_monitor(display, s->monitor);
    gemu_monitor_set_input_reset_cb(s->monitor, gemu_display_reset_input_bindings_ud, display);
    gemu_monitor_start(s->monitor);

    GemuMachine *m = s->core->machine;
    uint32_t frames = 0, t0 = gemu_host_ms();
    while (true) {
        uint32_t held = gemu_display_poll(display);
        if (gemu_display_should_quit(display)) break;
        if (gemu_display_reset_requested(display)) {
            gemu_display_clear_flags(display);
            rca_vip_reset(s);
        }
        vip_input(s, display, held);
        if (vip_monitor_poll(s)) break;
        bool paused = gemu_monitor_is_paused(s->monitor);
        gemu_display_set_paused(display, paused);

        if (!paused) {
            vip_frame(s);
            frames++;
            vip_present(s, display);
            gemu_machine_pace(m, 0);
        } else {
            vip_present(s, display);       /* (show monitor steps) */
            gemu_machine_pace_reset(m);
            gemu_beeper_off(&s->core->beeper);
            gemu_display_wait(display);
        }
    }

    gemu_log("gemu-rca: %lu machine cycles, %lu instructions\n",
             (unsigned long)s->cpu->cycle_count, (unsigned long)s->cpu->insn_count);
    gemu_log("gemu-rca: %lu frames in %lu ms\n",
             (unsigned long)frames, (unsigned long)(gemu_host_ms() - t0));
    gemu_monitor_stop(s->monitor);
    s->display = NULL;
    gemu_display_destroy(display);
}
